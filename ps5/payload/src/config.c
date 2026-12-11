#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static void copy_str(char *dst, size_t dstsz, const char *src) {
    if (!src) {
        src = "";
    }
    snprintf(dst, dstsz, "%s", src);
}

static int mkdir_p(const char *path) {
    char buf[600];
    copy_str(buf, sizeof buf, path);
    size_t len = strlen(buf);
    for (size_t i = 1; i < len; i++) {
        if (buf[i] != '/') {
            continue;
        }
        buf[i] = '\0';
        mkdir(buf, 0755);
        buf[i] = '/';
    }
    if (mkdir(buf, 0755) != 0) {
        struct stat st;
        if (stat(buf, &st) != 0 || !S_ISDIR(st.st_mode)) {
            return -1;
        }
    }
    return 0;
}

static void resolve_data_dir(char *out, size_t outsz) {
    const char *env = getenv("GSYNC_DATA_DIR");
    if (env && env[0]) {
        copy_str(out, outsz, env);
        return;
    }
    if (access("/data", W_OK) == 0) {
        copy_str(out, outsz, "/data/gsync");
        return;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, outsz, "%s/.local/share/gsync", home);
        return;
    }
    copy_str(out, outsz, "./gsync-data");
}

static void gen_id(char out[33]) {
    unsigned char b[16];
    size_t n = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        n = fread(b, 1, sizeof b, f);
        fclose(f);
    }
    if (n != sizeof b) {
        unsigned int seed = (unsigned int)time(NULL) ^ ((unsigned int)getpid() << 16);
        srand(seed);
        for (size_t i = 0; i < sizeof b; i++) {
            b[i] = (unsigned char)(rand() & 0xff);
        }
    }
    for (size_t i = 0; i < sizeof b; i++) {
        snprintf(out + i * 2, 3, "%02x", b[i]);
    }
    out[32] = '\0';
}

const char *gs_config_path(const gs_config_t *cfg) {
    static char path[700];
    snprintf(path, sizeof path, "%s/config.ini", cfg->data_dir);
    return path;
}

void gs_config_init(gs_config_t *cfg) {
    memset(cfg, 0, sizeof *cfg);
    resolve_data_dir(cfg->data_dir, sizeof cfg->data_dir);
    snprintf(cfg->state_dir, sizeof cfg->state_dir, "%s/state", cfg->data_dir);
    copy_str(cfg->label, sizeof cfg->label, "PS5");
    mkdir_p(cfg->data_dir);
    mkdir_p(cfg->state_dir);
    gen_id(cfg->id);
}

/* 字段里 | 和 \ 用反斜杠转义，避免破坏行格式 */
static void field_encode(const char *in, char *out, size_t outsz) {
    size_t j = 0;
    for (const char *p = in; *p && j + 2 < outsz; p++) {
        if (*p == '\\' || *p == '|') {
            out[j++] = '\\';
        }
        out[j++] = *p;
    }
    out[j] = '\0';
}

static void field_decode(const char *in, char *out, size_t outsz) {
    size_t j = 0;
    for (const char *p = in; *p && j + 1 < outsz; p++) {
        if (*p == '\\' && p[1]) {
            p++;
        }
        out[j++] = *p;
    }
    out[j] = '\0';
}

/* 按未转义的 | 切分，返回字段数 */
static int split_fields(char *line, char *fields[], int max) {
    int n = 0;
    char *start = line;
    for (char *p = line;; p++) {
        if (*p == '|' && (p == line || p[-1] != '\\')) {
            *p = '\0';
            if (n < max) {
                fields[n++] = start;
            }
            start = p + 1;
            continue;
        }
        if (*p == '\0') {
            if (n < max) {
                fields[n++] = start;
            }
            break;
        }
    }
    return n;
}

static void trim_newline(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) {
        s[--len] = '\0';
    }
}

int gs_config_load(gs_config_t *cfg) {
    FILE *f = fopen(gs_config_path(cfg), "r");
    if (!f) {
        gs_config_save(cfg);
        return 0;
    }
    char line[2048];
    int has_id = 0;
    while (fgets(line, sizeof line, f)) {
        trim_newline(line);
        if (!line[0] || line[0] == '#') {
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;

        if (strcmp(key, "device_id") == 0) {
            copy_str(cfg->id, sizeof cfg->id, val);
            has_id = 1;
        } else if (strcmp(key, "device_label") == 0) {
            if (val[0]) {
                copy_str(cfg->label, sizeof cfg->label, val);
            }
        } else if (strcmp(key, "listen") == 0) {
            copy_str(cfg->listen, sizeof cfg->listen, val);
        } else if (strcmp(key, "paused") == 0) {
            cfg->paused = val[0] == '1';
        } else if ((strcmp(key, "game") == 0) && cfg->game_count < GS_MAX_GAMES) {
            char *fields[4] = {0};
            if (split_fields(val, fields, 4) >= 3) {
                gs_game_t *g = &cfg->games[cfg->game_count];
                field_decode(fields[0], g->id, sizeof g->id);
                field_decode(fields[1], g->name, sizeof g->name);
                field_decode(fields[2], g->path, sizeof g->path);
                g->enabled = fields[3] ? (fields[3][0] == '1') : 1;
                if (g->id[0]) {
                    cfg->game_count++;
                }
            }
        } else if ((strcmp(key, "ignored") == 0) && cfg->ignored_count < 32) {
            field_decode(val, cfg->ignored[cfg->ignored_count], sizeof cfg->ignored[0]);
            if (cfg->ignored[cfg->ignored_count][0]) {
                cfg->ignored_count++;
            }
        } else if ((strcmp(key, "peer") == 0) && cfg->peer_count < GS_MAX_PEERS) {
            char *fields[5] = {0};
            if (split_fields(val, fields, 5) >= 2) {
                gs_peer_t *p = &cfg->peers[cfg->peer_count];
                field_decode(fields[0], p->addr, sizeof p->addr);
                field_decode(fields[1], p->label, sizeof p->label);
                p->auto_add = fields[2] ? (fields[2][0] == '1') : 0;
                if (fields[3]) {
                    field_decode(fields[3], p->id, sizeof p->id);
                }
                if (fields[4]) {
                    field_decode(fields[4], p->platform, sizeof p->platform);
                }
                if (p->addr[0]) {
                    cfg->peer_count++;
                }
            }
        }
    }
    fclose(f);
    if (!has_id) {
        gs_config_save(cfg);
    }
    return 0;
}

int gs_config_save(const gs_config_t *cfg) {
    char tmp[720];
    snprintf(tmp, sizeof tmp, "%s.tmp", gs_config_path(cfg));
    FILE *f = fopen(tmp, "w");
    if (!f) {
        return -1;
    }
    fprintf(f, "# Gsync PS5 配置（自动生成）\n");
    fprintf(f, "device_id=%s\n", cfg->id);
    fprintf(f, "device_label=%s\n", cfg->label);
    fprintf(f, "listen=%s\n", cfg->listen);
    fprintf(f, "paused=%d\n", cfg->paused ? 1 : 0);
    for (int i = 0; i < cfg->game_count; i++) {
        const gs_game_t *g = &cfg->games[i];
        char id[260];
        char name[520];
        char path[2100];
        field_encode(g->id, id, sizeof id);
        field_encode(g->name, name, sizeof name);
        field_encode(g->path, path, sizeof path);
        fprintf(f, "game=%s|%s|%s|%d\n", id, name, path, g->enabled ? 1 : 0);
    }
    for (int i = 0; i < cfg->peer_count; i++) {
        const gs_peer_t *p = &cfg->peers[i];
        char addr[260];
        char label[260];
        char id[140];
        char platform[64];
        field_encode(p->addr, addr, sizeof addr);
        field_encode(p->label, label, sizeof label);
        field_encode(p->id, id, sizeof id);
        field_encode(p->platform, platform, sizeof platform);
        fprintf(f, "peer=%s|%s|%d|%s|%s\n", addr, label, p->auto_add ? 1 : 0, id, platform);
    }
    for (int i = 0; i < cfg->ignored_count; i++) {
        char id[140];
        field_encode(cfg->ignored[i], id, sizeof id);
        fprintf(f, "ignored=%s\n", id);
    }
    fclose(f);
    if (rename(tmp, gs_config_path(cfg)) != 0) {
        return -1;
    }
    return 0;
}

gs_game_t *gs_config_find_game(gs_config_t *cfg, const char *id) {
    for (int i = 0; i < cfg->game_count; i++) {
        if (strcmp(cfg->games[i].id, id) == 0) {
            return &cfg->games[i];
        }
    }
    return NULL;
}

int gs_game_upsert(gs_config_t *cfg, const char *id, const char *name, const char *path) {
    gs_game_t *g = gs_config_find_game(cfg, id);
    if (!g) {
        if (cfg->game_count >= GS_MAX_GAMES) {
            return -1;
        }
        g = &cfg->games[cfg->game_count++];
        memset(g, 0, sizeof *g);
        copy_str(g->id, sizeof g->id, id);
        g->enabled = 1;
    }
    copy_str(g->name, sizeof g->name, name);
    copy_str(g->path, sizeof g->path, path);
    return 0;
}

int gs_game_remove(gs_config_t *cfg, const char *id) {
    for (int i = 0; i < cfg->game_count; i++) {
        if (strcmp(cfg->games[i].id, id) == 0) {
            for (int j = i; j + 1 < cfg->game_count; j++) {
                cfg->games[j] = cfg->games[j + 1];
            }
            cfg->game_count--;
            return 0;
        }
    }
    return -1;
}

int gs_peer_add(gs_config_t *cfg, const char *label, const char *addr) {
    for (int i = 0; i < cfg->peer_count; i++) {
        if (strcmp(cfg->peers[i].addr, addr) == 0) {
            return 0;
        }
    }
    if (cfg->peer_count >= GS_MAX_PEERS) {
        return -1;
    }
    gs_peer_t *p = &cfg->peers[cfg->peer_count++];
    memset(p, 0, sizeof *p);
    copy_str(p->addr, sizeof p->addr, addr);
    copy_str(p->label, sizeof p->label, label);
    return 0;
}

int gs_peer_remove(gs_config_t *cfg, const char *addr) {
    for (int i = 0; i < cfg->peer_count; i++) {
        if (strcmp(cfg->peers[i].addr, addr) != 0) {
            continue;
        }
        gs_peer_t removed = cfg->peers[i];
        if (removed.auto_add && removed.id[0] && cfg->ignored_count < 32) {
            int known = 0;
            for (int k = 0; k < cfg->ignored_count; k++) {
                if (strcmp(cfg->ignored[k], removed.id) == 0) {
                    known = 1;
                    break;
                }
            }
            if (!known) {
                snprintf(cfg->ignored[cfg->ignored_count++], 65, "%s", removed.id);
            }
        }
        for (int j = i; j + 1 < cfg->peer_count; j++) {
            cfg->peers[j] = cfg->peers[j + 1];
        }
        cfg->peer_count--;
        return 0;
    }
    return -1;
}
