#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jsonx.h"
#include "util.h"

static void game_dir(const char *state, const char *game, char *out, size_t outsz) {
    char safe[130];
    gs_safe_name(game, safe, sizeof safe);
    snprintf(out, outsz, "%s/games/%s", state, safe);
}

static void versions_file(const char *state, const char *game, char *out, size_t outsz) {
    char dir[1024];
    game_dir(state, game, dir, sizeof dir);
    snprintf(out, outsz, "%s/versions.json", dir);
}

static void manifest_file(const char *state, const char *game, const char *root, char *out,
                          size_t outsz) {
    char dir[1024];
    char hex[65];
    game_dir(state, game, dir, sizeof dir);
    if (gs_key_hex(root, hex) != 0) {
        hex[0] = '\0';
    }
    snprintf(out, outsz, "%s/manifest/%s.json", dir, hex);
}

/* ------------------------------------------------------------------------- */
/* 版本记录                                                                  */
/* ------------------------------------------------------------------------- */

void gs_versions_init(gs_versions_t *v) {
    memset(v, 0, sizeof *v);
    gs_vv_init(&v->vv);
}

void gs_versions_free(gs_versions_t *v) {
    free(v->versions);
    v->versions = NULL;
    v->n = 0;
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

int gs_versions_load(const char *state, const char *game, gs_versions_t *out) {
    gs_versions_init(out);
    char path[1200];
    versions_file(state, game, path, sizeof path);
    size_t len = 0;
    char *text = gs_read_file(path, &len);
    if (!text) {
        return 0;
    }
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(text, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        free(text);
        gs_json_free(t);
        return -1;
    }
    int tok = gs_js_obj_get(text, t, 0, "vv");
    if (tok >= 0) {
        parse_vv_obj(text, t, tok, &out->vv);
    }
    int arr = gs_js_obj_get(text, t, 0, "versions");
    int n = arr >= 0 ? gs_js_arr_len(t, arr) : 0;
    if (n > 0) {
        out->versions = calloc((size_t)n, sizeof *out->versions);
        if (!out->versions) {
            free(text);
            gs_json_free(t);
            return -1;
        }
        gs_version_t *v = out->versions;
        for (int i = 0; i < n; i++) {
            int at = gs_js_arr_at(t, arr, i);
            if (at < 0) {
                continue;
            }
            gs_vv_init(&v[i].vv);
            int rt = gs_js_obj_get(text, t, at, "root");
            int vt = gs_js_obj_get(text, t, at, "vv");
            int tt = gs_js_obj_get(text, t, at, "ts");
            int dt = gs_js_obj_get(text, t, at, "device");
            if (rt >= 0) {
                gs_js_str(text, &t[rt], v[i].root, sizeof v[i].root);
            }
            if (vt >= 0) {
                parse_vv_obj(text, t, vt, &v[i].vv);
            }
            if (tt >= 0) {
                gs_js_u64(text, &t[tt], &v[i].ts);
            }
            if (dt >= 0) {
                gs_js_str(text, &t[dt], v[i].device, sizeof v[i].device);
            }
        }
        out->n = n;
    }
    free(text);
    gs_json_free(t);
    return 0;
}

int gs_versions_save(const char *state, const char *game, const gs_versions_t *v) {
    char path[1200];
    versions_file(state, game, path, sizeof path);
    char dir[1024];
    game_dir(state, game, dir, sizeof dir);
    if (gs_mkdir_p(dir) != 0) {
        return -1;
    }
    sb_t b;
    sb_init(&b);
    sb_append(&b, "{\"vv\":");
    gs_vv_json(&v->vv, &b);
    sb_append(&b, ",\"versions\":[");
    for (int i = 0; i < v->n; i++) {
        if (i > 0) {
            sb_append(&b, ",");
        }
        sb_append(&b, "{\"root\":");
        sb_json_str(&b, v->versions[i].root);
        sb_append(&b, ",\"vv\":");
        gs_vv_json(&v->versions[i].vv, &b);
        sb_printf(&b, ",\"ts\":%llu,\"device\":",
                  (unsigned long long)v->versions[i].ts);
        sb_json_str(&b, v->versions[i].device);
        sb_append(&b, "}");
    }
    sb_append(&b, "]}");
    int rc = gs_write_file_atomic(path, b.buf ? b.buf : "", b.len);
    sb_free(&b);
    return rc;
}

void gs_versions_append(gs_versions_t *v, const char *root, const gs_vv_t *vv,
                        uint64_t ts, const char *device, int retain) {
    gs_version_t *next = realloc(v->versions, (size_t)(v->n + 1) * sizeof *next);
    if (!next) {
        return;
    }
    v->versions = next;
    gs_version_t *rec = &v->versions[v->n];
    memset(rec, 0, sizeof *rec);
    snprintf(rec->root, sizeof rec->root, "%s", root);
    rec->vv = *vv;
    rec->ts = ts;
    snprintf(rec->device, sizeof rec->device, "%s", device);
    v->n++;

    if (retain < 1) {
        retain = 1;
    }
    if (v->n > retain) {
        int drop = v->n - retain;
        memmove(v->versions, v->versions + drop, (size_t)retain * sizeof *v->versions);
        v->n = retain;
    }
}

int gs_store_manifest_save(const char *state, const gs_manifest_t *m) {
    char path[1200];
    manifest_file(state, m->game, m->root, path, sizeof path);
    char dir[1024];
    game_dir(state, m->game, dir, sizeof dir);
    char mdir[1200];
    snprintf(mdir, sizeof mdir, "%s/manifest", dir);
    if (gs_mkdir_p(mdir) != 0) {
        return -1;
    }
    sb_t b;
    sb_init(&b);
    gs_manifest_to_json(m, &b);
    int rc = gs_write_file_atomic(path, b.buf ? b.buf : "", b.len);
    sb_free(&b);
    return rc;
}

int gs_store_manifest_load(const char *state, const char *game, const char *root,
                           gs_manifest_t *out) {
    char path[1200];
    manifest_file(state, game, root, path, sizeof path);
    size_t len = 0;
    char *text = gs_read_file(path, &len);
    if (!text) {
        return -1;
    }
    int rc = gs_manifest_from_json(text, out);
    free(text);
    return rc;
}

/* ------------------------------------------------------------------------- */
/* 冲突                                                                      */
/* ------------------------------------------------------------------------- */

static void conflict_file(const char *state, const char *game, char *out, size_t outsz) {
    char dir[1024];
    game_dir(state, game, dir, sizeof dir);
    snprintf(out, outsz, "%s/conflicts.json", dir);
}

static void resolution_file(const char *state, const char *game, char *out, size_t outsz) {
    char dir[1024];
    game_dir(state, game, dir, sizeof dir);
    snprintf(out, outsz, "%s/resolution.json", dir);
}

void gs_conflict_free(gs_conflict_t *c) {
    free(c->c);
    c->c = NULL;
    c->n = 0;
}

int gs_conflict_load(const char *state, const char *game, gs_conflict_t *out) {
    memset(out, 0, sizeof *out);
    char path[1200];
    conflict_file(state, game, path, sizeof path);
    size_t len = 0;
    char *text = gs_read_file(path, &len);
    if (!text) {
        return 1; /* 没有冲突 */
    }
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(text, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        free(text);
        gs_json_free(t);
        return -1;
    }
    int gt = gs_js_obj_get(text, t, 0, "game");
    if (gt >= 0) {
        gs_js_str(text, &t[gt], out->game, sizeof out->game);
    }
    int dt = gs_js_obj_get(text, t, 0, "detected_at");
    if (dt >= 0) {
        gs_js_u64(text, &t[dt], &out->detected_at);
    }
    int arr = gs_js_obj_get(text, t, 0, "candidates");
    int n = arr >= 0 ? gs_js_arr_len(t, arr) : 0;
    if (n > 0) {
        out->c = calloc((size_t)n, sizeof *out->c);
        if (!out->c) {
            free(text);
            gs_json_free(t);
            return -1;
        }
        for (int i = 0; i < n; i++) {
            int at = gs_js_arr_at(t, arr, i);
            if (at < 0) {
                continue;
            }
            gs_candidate_t *c = &out->c[out->n];
            gs_vv_init(&c->vv);
            int f = gs_js_obj_get(text, t, at, "device");
            if (f >= 0) gs_js_str(text, &t[f], c->device, sizeof c->device);
            f = gs_js_obj_get(text, t, at, "label");
            if (f >= 0) gs_js_str(text, &t[f], c->label, sizeof c->label);
            f = gs_js_obj_get(text, t, at, "addr");
            if (f >= 0) gs_js_str(text, &t[f], c->addr, sizeof c->addr);
            f = gs_js_obj_get(text, t, at, "root");
            if (f >= 0) gs_js_str(text, &t[f], c->root, sizeof c->root);
            f = gs_js_obj_get(text, t, at, "vv");
            if (f >= 0) parse_vv_obj(text, t, f, &c->vv);
            f = gs_js_obj_get(text, t, at, "ts");
            if (f >= 0) gs_js_u64(text, &t[f], &c->ts);
            f = gs_js_obj_get(text, t, at, "files");
            if (f >= 0) gs_js_u64(text, &t[f], &c->files);
            f = gs_js_obj_get(text, t, at, "bytes");
            if (f >= 0) gs_js_u64(text, &t[f], &c->bytes);
            f = gs_js_obj_get(text, t, at, "added");
            if (f >= 0) gs_js_u64(text, &t[f], &c->added);
            f = gs_js_obj_get(text, t, at, "removed");
            if (f >= 0) gs_js_u64(text, &t[f], &c->removed);
            f = gs_js_obj_get(text, t, at, "changed");
            if (f >= 0) gs_js_u64(text, &t[f], &c->changed);
            out->n++;
        }
    }
    free(text);
    gs_json_free(t);
    return 0;
}

void gs_conflict_json(const gs_conflict_t *c, sb_t *out) {
    sb_append(out, "{\"game\":");
    sb_json_str(out, c->game);
    sb_printf(out, ",\"detected_at\":%llu,\"candidates\":[",
              (unsigned long long)c->detected_at);
    for (int i = 0; i < c->n; i++) {
        const gs_candidate_t *x = &c->c[i];
        if (i > 0) {
            sb_append(out, ",");
        }
        sb_append(out, "{\"device\":");
        sb_json_str(out, x->device);
        sb_append(out, ",\"label\":");
        sb_json_str(out, x->label);
        sb_append(out, ",\"addr\":");
        sb_json_str(out, x->addr);
        sb_append(out, ",\"root\":");
        sb_json_str(out, x->root);
        sb_append(out, ",\"vv\":");
        gs_vv_json(&x->vv, out);
        sb_printf(out,
                  ",\"ts\":%llu,\"files\":%llu,\"bytes\":%llu,\"added\":%llu,"
                  "\"removed\":%llu,\"changed\":%llu}",
                  (unsigned long long)x->ts, (unsigned long long)x->files,
                  (unsigned long long)x->bytes, (unsigned long long)x->added,
                  (unsigned long long)x->removed, (unsigned long long)x->changed);
    }
    sb_append(out, "]}");
}

int gs_conflict_save(const char *state, const gs_conflict_t *c) {
    char path[1200];
    conflict_file(state, c->game, path, sizeof path);
    char dir[1024];
    game_dir(state, c->game, dir, sizeof dir);
    if (gs_mkdir_p(dir) != 0) {
        return -1;
    }
    sb_t b;
    sb_init(&b);
    gs_conflict_json(c, &b);
    int rc = gs_write_file_atomic(path, b.buf ? b.buf : "", b.len);
    sb_free(&b);
    return rc;
}

void gs_conflict_clear(const char *state, const char *game) {
    char path[1200];
    conflict_file(state, game, path, sizeof path);
    remove(path);
}

/* ------------------------------------------------------------------------- */
/* 人工选择                                                                  */
/* ------------------------------------------------------------------------- */

int gs_resolution_load(const char *state, const char *game, gs_resolution_t *out) {
    memset(out, 0, sizeof *out);
    gs_vv_init(&out->vv);
    char path[1200];
    resolution_file(state, game, path, sizeof path);
    size_t len = 0;
    char *text = gs_read_file(path, &len);
    if (!text) {
        return 1;
    }
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(text, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        free(text);
        gs_json_free(t);
        return -1;
    }
    int f = gs_js_obj_get(text, t, 0, "game");
    if (f >= 0) gs_js_str(text, &t[f], out->game, sizeof out->game);
    f = gs_js_obj_get(text, t, 0, "choose");
    if (f >= 0) gs_js_str(text, &t[f], out->choose, sizeof out->choose);
    f = gs_js_obj_get(text, t, 0, "root");
    if (f >= 0) gs_js_str(text, &t[f], out->root, sizeof out->root);
    f = gs_js_obj_get(text, t, 0, "vv");
    if (f >= 0) parse_vv_obj(text, t, f, &out->vv);
    f = gs_js_obj_get(text, t, 0, "decided_at");
    if (f >= 0) gs_js_u64(text, &t[f], &out->decided_at);
    free(text);
    gs_json_free(t);
    return 0;
}

int gs_resolution_save(const char *state, const gs_resolution_t *r) {
    char path[1200];
    resolution_file(state, r->game, path, sizeof path);
    char dir[1024];
    game_dir(state, r->game, dir, sizeof dir);
    if (gs_mkdir_p(dir) != 0) {
        return -1;
    }
    sb_t b;
    sb_init(&b);
    sb_append(&b, "{\"game\":");
    sb_json_str(&b, r->game);
    sb_append(&b, ",\"choose\":");
    sb_json_str(&b, r->choose);
    sb_append(&b, ",\"root\":");
    sb_json_str(&b, r->root);
    sb_append(&b, ",\"vv\":");
    gs_vv_json(&r->vv, &b);
    sb_printf(&b, ",\"decided_at\":%llu}", (unsigned long long)r->decided_at);
    int rc = gs_write_file_atomic(path, b.buf ? b.buf : "", b.len);
    sb_free(&b);
    return rc;
}

void gs_resolution_clear(const char *state, const char *game) {
    char path[1200];
    resolution_file(state, game, path, sizeof path);
    remove(path);
}

/* ------------------------------------------------------------------------- */
/* 远程存档提示                                                              */
/* ------------------------------------------------------------------------- */

typedef struct {
    char id[65];
    char name[129];
    char devices[8][129];
    int ndev;
    uint64_t ts;
} gs_tip_t;

typedef struct {
    gs_tip_t items[64];
    int n;
} gs_tips_t;

static void tips_file(const char *state, char *out, size_t outsz) {
    snprintf(out, outsz, "%s/remote_games.json", state);
}

static void tips_load(const char *state, gs_tips_t *tips) {
    memset(tips, 0, sizeof *tips);
    char path[1024];
    tips_file(state, path, sizeof path);
    size_t len = 0;
    char *text = gs_read_file(path, &len);
    if (!text) {
        return;
    }
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(text, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        free(text);
        gs_json_free(t);
        return;
    }
    int i = 1;
    for (int k = 0; k < t[0].size && tips->n < 64; k++) {
        int key_tok = i;
        int val_tok = i + 1;
        gs_tip_t *tip = &tips->items[tips->n];
        if (gs_js_str(text, &t[key_tok], tip->id, sizeof tip->id) == 0 &&
            t[val_tok].type == JSMN_OBJECT) {
            int nf = gs_js_obj_get(text, t, val_tok, "name");
            if (nf >= 0) gs_js_str(text, &t[nf], tip->name, sizeof tip->name);
            nf = gs_js_obj_get(text, t, val_tok, "ts");
            if (nf >= 0) gs_js_u64(text, &t[nf], &tip->ts);
            int da = gs_js_obj_get(text, t, val_tok, "devices");
            int dn = da >= 0 ? gs_js_arr_len(t, da) : 0;
            for (int j = 0; j < dn && tip->ndev < 8; j++) {
                int at = gs_js_arr_at(t, da, j);
                if (at >= 0 &&
                    gs_js_str(text, &t[at], tip->devices[tip->ndev],
                              sizeof tip->devices[0]) == 0) {
                    tip->ndev++;
                }
            }
            tips->n++;
        }
        i = gs_js_skip(t, val_tok);
    }
    free(text);
    gs_json_free(t);
}

static void tips_save(const char *state, const gs_tips_t *tips) {
    char path[1024];
    tips_file(state, path, sizeof path);
    sb_t b;
    sb_init(&b);
    sb_append(&b, "{");
    for (int i = 0; i < tips->n; i++) {
        const gs_tip_t *tip = &tips->items[i];
        if (i > 0) {
            sb_append(&b, ",");
        }
        sb_json_str(&b, tip->id);
        sb_append(&b, ":{\"name\":");
        sb_json_str(&b, tip->name);
        sb_append(&b, ",\"devices\":[");
        for (int k = 0; k < tip->ndev; k++) {
            if (k > 0) {
                sb_append(&b, ",");
            }
            sb_json_str(&b, tip->devices[k]);
        }
        sb_printf(&b, "],\"ts\":%llu}}", (unsigned long long)tip->ts);
    }
    sb_append(&b, "}");
    gs_write_file_atomic(path, b.buf ? b.buf : "", b.len);
    sb_free(&b);
}

int gs_tips_record(const char *state, const char *id, const char *name, const char *peer,
                   uint64_t ts) {
    gs_tips_t tips;
    tips_load(state, &tips);
    gs_tip_t *tip = NULL;
    for (int i = 0; i < tips.n; i++) {
        if (strcmp(tips.items[i].id, id) == 0) {
            tip = &tips.items[i];
            break;
        }
    }
    if (!tip) {
        if (tips.n >= 64) {
            return -1;
        }
        tip = &tips.items[tips.n++];
        memset(tip, 0, sizeof *tip);
        snprintf(tip->id, sizeof tip->id, "%s", id);
    }
    if (name && name[0]) {
        snprintf(tip->name, sizeof tip->name, "%s", name);
    }
    tip->ts = ts;
    if (peer && peer[0]) {
        int found = 0;
        for (int i = 0; i < tip->ndev; i++) {
            if (strcmp(tip->devices[i], peer) == 0) {
                found = 1;
            }
        }
        if (!found && tip->ndev < 8) {
            snprintf(tip->devices[tip->ndev], sizeof tip->devices[0], "%s", peer);
            tip->ndev++;
        }
    }
    tips_save(state, &tips);
    return 0;
}

void gs_tips_json(const char *state, const gs_config_t *cfg, sb_t *out) {
    gs_tips_t tips;
    tips_load(state, &tips);
    sb_append(out, "[");
    int first = 1;
    for (int i = 0; i < tips.n; i++) {
        const gs_tip_t *tip = &tips.items[i];
        if (gs_config_find_game((gs_config_t *)cfg, tip->id)) {
            continue;
        }
        if (!first) {
            sb_append(out, ",");
        }
        first = 0;
        sb_append(out, "{\"id\":");
        sb_json_str(out, tip->id);
        sb_append(out, ",\"name\":");
        sb_json_str(out, tip->name[0] ? tip->name : tip->id);
        sb_append(out, ",\"devices\":[");
        for (int k = 0; k < tip->ndev; k++) {
            if (k > 0) {
                sb_append(out, ",");
            }
            sb_json_str(out, tip->devices[k]);
        }
        sb_printf(out, "],\"ts\":%llu}", (unsigned long long)tip->ts);
    }
    sb_append(out, "]");
}
