#include "manifest.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "blake3.h"
#include "chunker.h"
#include "jsonx.h"
#include "util.h"

/* ------------------------------------------------------------------------- */
/* 版本向量                                                                  */
/* ------------------------------------------------------------------------- */

void gs_vv_init(gs_vv_t *vv) {
    vv->n = 0;
}

uint64_t gs_vv_get(const gs_vv_t *vv, const char *key) {
    for (int i = 0; i < vv->n; i++) {
        if (strcmp(vv->e[i].key, key) == 0) {
            return vv->e[i].val;
        }
    }
    return 0;
}

void gs_vv_set(gs_vv_t *vv, const char *key, uint64_t val) {
    for (int i = 0; i < vv->n; i++) {
        if (strcmp(vv->e[i].key, key) == 0) {
            vv->e[i].val = val;
            return;
        }
    }
    if (vv->n < GS_MAX_VV) {
        snprintf(vv->e[vv->n].key, sizeof vv->e[vv->n].key, "%s", key);
        vv->e[vv->n].val = val;
        vv->n++;
    }
}

void gs_vv_merge(gs_vv_t *dst, const gs_vv_t *src) {
    for (int i = 0; i < src->n; i++) {
        uint64_t cur = gs_vv_get(dst, src->e[i].key);
        if (src->e[i].val > cur) {
            gs_vv_set(dst, src->e[i].key, src->e[i].val);
        }
    }
}

int gs_vv_equal(const gs_vv_t *a, const gs_vv_t *b) {
    if (a->n != b->n) {
        return 0;
    }
    for (int i = 0; i < a->n; i++) {
        if (gs_vv_get(b, a->e[i].key) != a->e[i].val) {
            return 0;
        }
    }
    return 1;
}

void gs_vv_json(const gs_vv_t *vv, sb_t *out) {
    sb_append(out, "{");
    for (int i = 0; i < vv->n; i++) {
        if (i > 0) {
            sb_append(out, ",");
        }
        sb_json_str(out, vv->e[i].key);
        sb_printf(out, ":%llu", (unsigned long long)vv->e[i].val);
    }
    sb_append(out, "}");
}

int gs_vv_relate(const gs_vv_t *a, const gs_vv_t *b) {
    int a_gt = 0;
    int b_gt = 0;
    for (int i = 0; i < a->n; i++) {
        uint64_t bv = gs_vv_get(b, a->e[i].key);
        if (a->e[i].val > bv) {
            a_gt = 1;
        } else if (a->e[i].val < bv) {
            b_gt = 1;
        }
    }
    for (int i = 0; i < b->n; i++) {
        /* 只看 b 里存在而 a 里缺失、且值大于 0 的维度 */
        int found = 0;
        for (int k = 0; k < a->n; k++) {
            if (strcmp(a->e[k].key, b->e[i].key) == 0) {
                found = 1;
                break;
            }
        }
        if (!found && b->e[i].val > 0) {
            b_gt = 1;
        }
    }
    if (a_gt && b_gt) {
        return GS_REL_CONCURRENT;
    }
    if (a_gt) {
        return GS_REL_DOMINATES;
    }
    if (b_gt) {
        return GS_REL_DOMINATED;
    }
    return GS_REL_EQUAL;
}

/* ------------------------------------------------------------------------- */
/* 清单构建                                                                  */
/* ------------------------------------------------------------------------- */

typedef struct {
    char (*keys)[GS_KEY_LEN];
    int n;
    int cap;
    gs_cas_t *cas;
    int failed;
} chunk_ctx_t;

static int on_chunk(const uint8_t *data, size_t len, void *ud) {
    chunk_ctx_t *c = (chunk_ctx_t *)ud;
    if (c->n >= c->cap) {
        int cap = c->cap ? c->cap * 2 : 8;
        char (*next)[GS_KEY_LEN] = realloc(c->keys, (size_t)cap * GS_KEY_LEN);
        if (!next) {
            c->failed = 1;
            return -1;
        }
        c->keys = next;
        c->cap = cap;
    }
    if (gs_cas_put(c->cas, data, len, c->keys[c->n]) != 0) {
        c->failed = 1;
        return -1;
    }
    c->n++;
    return 0;
}

typedef struct {
    gs_entry_t *items;
    int n;
    int cap;
} entry_vec_t;

static int push_entry(entry_vec_t *v, gs_entry_t *e) {
    if (v->n >= v->cap) {
        int cap = v->cap ? v->cap * 2 : 16;
        gs_entry_t *next = realloc(v->items, (size_t)cap * sizeof *next);
        if (!next) {
            return -1;
        }
        v->items = next;
        v->cap = cap;
    }
    v->items[v->n++] = *e;
    return 0;
}

static int add_file(const char *rel, const char *full, gs_cas_t *cas, entry_vec_t *v) {
    size_t len = 0;
    uint8_t *data = (uint8_t *)gs_read_file(full, &len);
    if (!data) {
        return -1;
    }
    chunk_ctx_t cc;
    memset(&cc, 0, sizeof cc);
    cc.cas = cas;
    int rc = gs_chunk_data(data, len, on_chunk, &cc);
    free(data);
    if (rc != 0 || cc.failed) {
        free(cc.keys);
        return -1;
    }

    gs_entry_t e;
    memset(&e, 0, sizeof e);
    snprintf(e.p, sizeof e.p, "%s", rel);
    e.s = len;
    e.c = cc.keys;
    e.nc = cc.n;
    if (push_entry(v, &e) != 0) {
        free(cc.keys);
        return -1;
    }
    return 0;
}

static int walk_dir(const char *full, const char *rel, gs_cas_t *cas, entry_vec_t *v) {
    DIR *d = opendir(full);
    if (!d) {
        return -1;
    }
    struct dirent *ent;
    int rc = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char child_full[2048];
        char child_rel[1024];
        if (snprintf(child_full, sizeof child_full, "%s/%s", full, ent->d_name) >=
            (int)sizeof child_full) {
            rc = -1;
            continue;
        }
        if (rel[0]) {
            snprintf(child_rel, sizeof child_rel, "%s/%s", rel, ent->d_name);
        } else {
            snprintf(child_rel, sizeof child_rel, "%s", ent->d_name);
        }
        struct stat st;
        if (lstat(child_full, &st) != 0) {
            rc = -1;
            continue;
        }
        if (S_ISLNK(st.st_mode)) {
            printf("跳过符号链接: %s\n", child_full);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (walk_dir(child_full, child_rel, cas, v) != 0) {
                rc = -1;
            }
        } else if (S_ISREG(st.st_mode)) {
            if (add_file(child_rel, child_full, cas, v) != 0) {
                rc = -1;
            }
        }
    }
    closedir(d);
    return rc;
}

static int entry_cmp(const void *a, const void *b) {
    const gs_entry_t *x = (const gs_entry_t *)a;
    const gs_entry_t *y = (const gs_entry_t *)b;
    return strcmp(x->p, y->p);
}

int gs_manifest_root(const gs_entry_t *entries, int n, char out[GS_KEY_LEN]) {
    blake3_hasher h;
    blake3_hasher_init(&h);
    for (int i = 0; i < n; i++) {
        const gs_entry_t *e = &entries[i];
        blake3_hasher_update(&h, e->p, strlen(e->p));
        uint8_t zero = 0;
        blake3_hasher_update(&h, &zero, 1);
        uint8_t size_le[8];
        for (int k = 0; k < 8; k++) {
            size_le[k] = (uint8_t)((e->s >> (8 * k)) & 0xff);
        }
        blake3_hasher_update(&h, size_le, 8);
        for (int k = 0; k < e->nc; k++) {
            uint8_t raw[32];
            if (gs_key_raw(e->c[k], raw) != 0) {
                return -1;
            }
            blake3_hasher_update(&h, raw, 32);
        }
        uint8_t nl = 0x0a;
        blake3_hasher_update(&h, &nl, 1);
    }
    uint8_t raw[32];
    blake3_hasher_finalize(&h, raw, 32);
    gs_key_from_raw(raw, out);
    return 0;
}

void gs_entries_free(gs_entry_t *entries, int n) {
    if (!entries) {
        return;
    }
    for (int i = 0; i < n; i++) {
        free(entries[i].c);
    }
    free(entries);
}

int gs_manifest_build(const char *path, gs_cas_t *cas, gs_entry_t **entries_out,
                      int *n_out, char root_out[GS_KEY_LEN]) {
    struct stat st;
    if (lstat(path, &st) != 0) {
        return -1;
    }
    if (S_ISLNK(st.st_mode)) {
        printf("顶层路径是符号链接，v1 不支持: %s\n", path);
        return -1;
    }
    entry_vec_t v;
    memset(&v, 0, sizeof v);
    int rc;
    if (S_ISREG(st.st_mode)) {
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
        rc = add_file(base, path, cas, &v);
    } else if (S_ISDIR(st.st_mode)) {
        rc = walk_dir(path, "", cas, &v);
    } else {
        rc = -1;
    }
    if (rc != 0) {
        gs_entries_free(v.items, v.n);
        return -1;
    }
    qsort(v.items, (size_t)v.n, sizeof *v.items, entry_cmp);
    if (gs_manifest_root(v.items, v.n, root_out) != 0) {
        gs_entries_free(v.items, v.n);
        return -1;
    }
    *entries_out = v.items;
    *n_out = v.n;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* JSON                                                                      */
/* ------------------------------------------------------------------------- */

void gs_manifest_free(gs_manifest_t *m) {
    gs_entries_free(m->entries, m->n);
    m->entries = NULL;
    m->n = 0;
}

void gs_manifest_to_json(const gs_manifest_t *m, sb_t *out) {
    sb_append(out, "{\"game\":");
    sb_json_str(out, m->game);
    sb_append(out, ",\"root\":");
    sb_json_str(out, m->root);
    sb_append(out, ",\"vv\":");
    gs_vv_json(&m->vv, out);
    sb_append(out, ",\"entries\":[");
    for (int i = 0; i < m->n; i++) {
        const gs_entry_t *e = &m->entries[i];
        if (i > 0) {
            sb_append(out, ",");
        }
        sb_append(out, "{\"p\":");
        sb_json_str(out, e->p);
        sb_printf(out, ",\"s\":%llu,\"c\":[", (unsigned long long)e->s);
        for (int k = 0; k < e->nc; k++) {
            if (k > 0) {
                sb_append(out, ",");
            }
            sb_json_str(out, e->c[k]);
        }
        sb_append(out, "]}");
    }
    sb_append(out, "]}");
}

static int parse_vv_obj(const char *json, const jsmntok_t *t, int tok, gs_vv_t *vv) {
    if (tok < 0 || t[tok].type != JSMN_OBJECT) {
        return -1;
    }
    int i = tok + 1;
    for (int k = 0; k < t[tok].size; k++) {
        int key_tok = i;
        int val_tok = i + 1;
        char key[65];
        uint64_t val = 0;
        if (gs_js_str(json, &t[key_tok], key, sizeof key) != 0 ||
            gs_js_u64(json, &t[val_tok], &val) != 0) {
            return -1;
        }
        gs_vv_set(vv, key, val);
        i = gs_js_skip(t, val_tok);
    }
    return 0;
}

int gs_manifest_from_json(const char *json, gs_manifest_t *out) {
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(json, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        gs_json_free(t);
        return -1;
    }
    memset(out, 0, sizeof *out);
    gs_vv_init(&out->vv);

    int tok = gs_js_obj_get(json, t, 0, "game");
    if (tok >= 0) {
        gs_js_str(json, &t[tok], out->game, sizeof out->game);
    }
    tok = gs_js_obj_get(json, t, 0, "root");
    if (tok < 0 || gs_js_str(json, &t[tok], out->root, sizeof out->root) != 0) {
        gs_json_free(t);
        return -1;
    }
    tok = gs_js_obj_get(json, t, 0, "vv");
    if (tok >= 0 && parse_vv_obj(json, t, tok, &out->vv) != 0) {
        gs_json_free(t);
        return -1;
    }
    tok = gs_js_obj_get(json, t, 0, "entries");
    if (tok < 0 || t[tok].type != JSMN_ARRAY) {
        gs_json_free(t);
        return -1;
    }
    int n = gs_js_arr_len(t, tok);
    gs_entry_t *entries = n > 0 ? calloc((size_t)n, sizeof *entries) : NULL;
    if (n > 0 && !entries) {
        gs_json_free(t);
        return -1;
    }
    int ok = 1;
    for (int i = 0; i < n && ok; i++) {
        int et = gs_js_arr_at(t, tok, i);
        gs_entry_t *e = &entries[i];
        int p = gs_js_obj_get(json, t, et, "p");
        int s = gs_js_obj_get(json, t, et, "s");
        int c = gs_js_obj_get(json, t, et, "c");
        if (p < 0 || s < 0 || c < 0 || t[c].type != JSMN_ARRAY) {
            ok = 0;
            break;
        }
        if (gs_js_str(json, &t[p], e->p, sizeof e->p) != 0 ||
            gs_js_u64(json, &t[s], &e->s) != 0) {
            ok = 0;
            break;
        }
        int nc = gs_js_arr_len(t, c);
        if (nc > 32768) {
            ok = 0;
            break;
        }
        e->c = nc > 0 ? malloc((size_t)nc * GS_KEY_LEN) : NULL;
        if (nc > 0 && !e->c) {
            ok = 0;
            break;
        }
        e->nc = nc;
        for (int k = 0; k < nc && ok; k++) {
            int kt = gs_js_arr_at(t, c, k);
            if (kt < 0 || gs_js_str(json, &t[kt], e->c[k], GS_KEY_LEN) != 0) {
                ok = 0;
            }
        }
    }
    gs_json_free(t);
    if (!ok) {
        gs_entries_free(entries, n);
        return -1;
    }
    out->entries = entries;
    out->n = n;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* 应用清单                                                                  */
/* ------------------------------------------------------------------------- */

int gs_manifest_apply(const gs_manifest_t *m, gs_cas_t *cas, const char *dest,
                      const char *game) {
    char parent[2048];
    snprintf(parent, sizeof parent, "%s", dest);
    char *slash = strrchr(parent, '/');
    if (!slash) {
        return -1;
    }
    if (slash == parent) {
        parent[1] = '\0';
    } else {
        *slash = '\0';
    }

    char tag[130];
    gs_safe_name(game, tag, sizeof tag);
    char staging[2048];
    char prev[2048];
    snprintf(staging, sizeof staging, "%s/.gsync-staging-%s", parent, tag);
    snprintf(prev, sizeof prev, "%s/.gsync-prev-%s", parent, tag);

    if (gs_file_exists(staging)) {
        gs_rmtree(staging);
    }
    if (gs_mkdir_p(staging) != 0) {
        return -1;
    }

    for (int i = 0; i < m->n; i++) {
        const gs_entry_t *e = &m->entries[i];
        char out_path[2048];
        if (snprintf(out_path, sizeof out_path, "%s/%s", staging, e->p) >=
            (int)sizeof out_path) {
            gs_rmtree(staging);
            return -1;
        }
        char dir[2048];
        snprintf(dir, sizeof dir, "%s", out_path);
        char *dslash = strrchr(dir, '/');
        if (dslash) {
            *dslash = '\0';
            if (gs_mkdir_p(dir) != 0) {
                gs_rmtree(staging);
                return -1;
            }
        }
        FILE *f = fopen(out_path, "wb");
        if (!f) {
            gs_rmtree(staging);
            return -1;
        }
        int ok = 1;
        for (int k = 0; k < e->nc; k++) {
            size_t len = 0;
            uint8_t *data = gs_cas_get(cas, e->c[k], &len);
            if (!data) {
                ok = 0;
                break;
            }
            if (len > 0 && fwrite(data, 1, len, f) != len) {
                ok = 0;
            }
            free(data);
            if (!ok) {
                break;
            }
        }
        if (fclose(f) != 0) {
            ok = 0;
        }
        if (!ok) {
            gs_rmtree(staging);
            return -1;
        }
    }

    if (gs_file_exists(dest)) {
        if (gs_file_exists(prev)) {
            gs_rmtree(prev);
        }
        if (rename(dest, prev) != 0) {
            gs_rmtree(staging);
            return -1;
        }
    }
    if (rename(staging, dest) != 0) {
        if (gs_file_exists(prev)) {
            rename(prev, dest);
        }
        gs_rmtree(staging);
        return -1;
    }
    return 0;
}
