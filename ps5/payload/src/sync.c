#include "sync.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "hash.h"
#include "json.h"
#include "jsonx.h"
#include "manifest.h"
#include "store.h"
#include "util.h"

#define MAX_FRAME (16u * 1024 * 1024)
#define HEADER_LEN 6u

enum {
    MSG_HELLO = 0x01,
    MSG_HELLO_ACK = 0x02,
    MSG_SYNC_STATE = 0x10,
    MSG_GET_MANIFEST = 0x11,
    MSG_MANIFEST = 0x12,
    MSG_NEED_CHUNKS = 0x13,
    MSG_CHUNK = 0x14,
    MSG_CHUNK_END = 0x15,
    MSG_COMMIT = 0x16,
    MSG_ERROR = 0x20,
    MSG_PING = 0x21,
    MSG_PONG = 0x22,
};

/* ------------------------------------------------------------------------- */
/* 帧                                                                        */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint8_t kind;
    uint8_t flags;
    uint32_t req;
    uint8_t *body;
    size_t len;
} gs_frame_t;

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int recv_all(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = recv(fd, p + off, len - off, 0);
        if (n <= 0) {
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, p + off, len - off, 0);
        if (n <= 0) {
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int frame_read(int fd, gs_frame_t *f) {
    uint8_t len_buf[4];
    if (recv_all(fd, len_buf, 4) != 0) {
        return -1;
    }
    uint32_t len = le32(len_buf);
    if (len < HEADER_LEN || len > MAX_FRAME) {
        return -1;
    }
    uint8_t *buf = malloc(len);
    if (!buf) {
        return -1;
    }
    if (recv_all(fd, buf, len) != 0) {
        free(buf);
        return -1;
    }
    f->kind = buf[0];
    f->flags = buf[1];
    f->req = le32(buf + 2);
    f->len = len - HEADER_LEN;
    f->body = malloc(f->len + 1);
    if (!f->body) {
        free(buf);
        return -1;
    }
    if (f->len > 0) {
        memcpy(f->body, buf + HEADER_LEN, f->len);
    }
    f->body[f->len] = '\0';
    free(buf);
    return 0;
}

static void frame_free(gs_frame_t *f) {
    free(f->body);
    f->body = NULL;
    f->len = 0;
}

static int frame_write(int fd, uint8_t kind, uint32_t req, const void *body, size_t len) {
    if (len + HEADER_LEN > MAX_FRAME) {
        return -1;
    }
    size_t total = 4 + HEADER_LEN + len;
    uint8_t *buf = malloc(total);
    if (!buf) {
        return -1;
    }
    uint32_t flen = (uint32_t)(HEADER_LEN + len);
    buf[0] = (uint8_t)(flen & 0xff);
    buf[1] = (uint8_t)((flen >> 8) & 0xff);
    buf[2] = (uint8_t)((flen >> 16) & 0xff);
    buf[3] = (uint8_t)((flen >> 24) & 0xff);
    buf[4] = kind;
    buf[5] = 0;
    buf[6] = (uint8_t)(req & 0xff);
    buf[7] = (uint8_t)((req >> 8) & 0xff);
    buf[8] = (uint8_t)((req >> 16) & 0xff);
    buf[9] = (uint8_t)((req >> 24) & 0xff);
    if (len > 0) {
        memcpy(buf + 10, body, len);
    }
    int rc = send_all(fd, buf, total);
    free(buf);
    return rc;
}

static int frame_write_json(int fd, uint8_t kind, uint32_t req, const sb_t *b) {
    return frame_write(fd, kind, req, b->buf ? b->buf : "", b->len);
}

/* ------------------------------------------------------------------------- */
/* 报文                                                                      */
/* ------------------------------------------------------------------------- */

static void send_hello(int fd, const gs_config_t *cfg) {
    sb_t b;
    sb_init(&b);
    sb_append(&b, "{\"proto\":1,\"device\":");
    sb_json_str(&b, cfg->id);
    sb_append(&b, ",\"pubkey\":\"\",\"platform\":\"ps5\",\"caps\":[\"b3\",");
    sb_append(&b, "\"fastcdc-v1\",\"dial\",\"listen\"]}");
    frame_write_json(fd, MSG_HELLO, 0, &b);
    sb_free(&b);
}

static void send_error(int fd, uint32_t req, const char *code, const char *msg) {
    sb_t b;
    sb_init(&b);
    sb_append(&b, "{\"code\":");
    sb_json_str(&b, code);
    sb_append(&b, ",\"msg\":");
    sb_json_str(&b, msg);
    sb_append(&b, ",\"retry\":false}");
    frame_write_json(fd, MSG_ERROR, req, &b);
    sb_free(&b);
}

static int parse_hello(const char *json, uint64_t *proto, char *device, size_t devsz) {
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(json, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        gs_json_free(t);
        return -1;
    }
    *proto = 0;
    int tok = gs_js_obj_get(json, t, 0, "proto");
    if (tok >= 0) {
        gs_js_u64(json, &t[tok], proto);
    }
    tok = gs_js_obj_get(json, t, 0, "device");
    if (tok >= 0 && device) {
        gs_js_str(json, &t[tok], device, devsz);
    }
    gs_json_free(t);
    return 0;
}

static int parse_error_msg(const char *json, char *msg, size_t msgsz) {
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(json, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        gs_json_free(t);
        return -1;
    }
    int tok = gs_js_obj_get(json, t, 0, "msg");
    if (tok >= 0) {
        gs_js_str(json, &t[tok], msg, msgsz);
    }
    gs_json_free(t);
    return 0;
}

typedef struct {
    char id[65];
    char name[129];
    gs_vv_t vv;
    char root[GS_KEY_LEN];
    uint64_t ts;
} gs_game_state_t;

static int parse_sync_state(const char *json, gs_game_state_t **out, int *n_out) {
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(json, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        gs_json_free(t);
        return -1;
    }
    int arr = gs_js_obj_get(json, t, 0, "games");
    int n = arr >= 0 ? gs_js_arr_len(t, arr) : 0;
    gs_game_state_t *games = n > 0 ? calloc((size_t)n, sizeof *games) : NULL;
    if (n > 0 && !games) {
        gs_json_free(t);
        return -1;
    }
    int k = 0;
    for (int i = 0; i < n; i++) {
        int at = gs_js_arr_at(t, arr, i);
        if (at < 0) {
            continue;
        }
        gs_game_state_t *g = &games[k];
        gs_vv_init(&g->vv);
        int f = gs_js_obj_get(json, t, at, "id");
        if (f < 0 || gs_js_str(json, &t[f], g->id, sizeof g->id) != 0) {
            continue;
        }
        f = gs_js_obj_get(json, t, at, "name");
        if (f >= 0) {
            gs_js_str(json, &t[f], g->name, sizeof g->name);
        }
        f = gs_js_obj_get(json, t, at, "root");
        if (f >= 0) {
            gs_js_str(json, &t[f], g->root, sizeof g->root);
        }
        f = gs_js_obj_get(json, t, at, "ts");
        if (f >= 0) {
            gs_js_u64(json, &t[f], &g->ts);
        }
        f = gs_js_obj_get(json, t, at, "vv");
        if (f >= 0 && t[f].type == JSMN_OBJECT) {
            int vi = f + 1;
            for (int q = 0; q < t[f].size; q++) {
                int key_tok = vi;
                int val_tok = vi + 1;
                char key[65];
                uint64_t val = 0;
                if (gs_js_str(json, &t[key_tok], key, sizeof key) == 0 &&
                    gs_js_u64(json, &t[val_tok], &val) == 0) {
                    gs_vv_set(&g->vv, key, val);
                }
                vi = gs_js_skip(t, val_tok);
            }
        }
        k++;
    }
    gs_json_free(t);
    *out = games;
    *n_out = k;
    return 0;
}

static int parse_game_root(const char *json, char *game, size_t gamesz, char *root,
                           size_t rootsz) {
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(json, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        gs_json_free(t);
        return -1;
    }
    int f = gs_js_obj_get(json, t, 0, "game");
    if (f < 0 || gs_js_str(json, &t[f], game, gamesz) != 0) {
        gs_json_free(t);
        return -1;
    }
    f = gs_js_obj_get(json, t, 0, "root");
    if (f < 0 || gs_js_str(json, &t[f], root, rootsz) != 0) {
        gs_json_free(t);
        return -1;
    }
    gs_json_free(t);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* 本地状态                                                                  */
/* ------------------------------------------------------------------------- */

static void local_state_of(gs_ctx_t *ctx, const char *id, char root[GS_KEY_LEN],
                           gs_vv_t *vv, uint64_t *ts) {
    gs_vv_init(vv);
    root[0] = '\0';
    *ts = 0;
    gs_versions_t v;
    if (gs_versions_load(ctx->cfg.state_dir, id, &v) != 0) {
        return;
    }
    *vv = v.vv;
    if (v.n > 0) {
        snprintf(root, GS_KEY_LEN, "%s", v.versions[v.n - 1].root);
        *ts = v.versions[v.n - 1].ts;
    }
    gs_versions_free(&v);
}

static void local_states_json(gs_ctx_t *ctx, const gs_config_t *cfg, sb_t *out) {
    sb_append(out, "{\"games\":[");
    int first = 1;
    for (int i = 0; i < cfg->game_count; i++) {
        const gs_game_t *g = &cfg->games[i];
        if (!g->enabled) {
            continue;
        }
        char root[GS_KEY_LEN];
        gs_vv_t vv;
        uint64_t ts = 0;
        local_state_of(ctx, g->id, root, &vv, &ts);
        if (!first) {
            sb_append(out, ",");
        }
        first = 0;
        sb_append(out, "{\"id\":");
        sb_json_str(out, g->id);
        if (g->name[0]) {
            sb_append(out, ",\"name\":");
            sb_json_str(out, g->name);
        }
        sb_append(out, ",\"vv\":");
        gs_vv_json(&vv, out);
        sb_append(out, ",\"root\":");
        sb_json_str(out, root);
        sb_printf(out, ",\"ts\":%llu}", (unsigned long long)ts);
    }
    sb_append(out, "]}");
}

/* ------------------------------------------------------------------------- */
/* 服务端                                                                    */
/* ------------------------------------------------------------------------- */

static void set_timeout(int fd, int secs) {
    struct timeval tv;
    tv.tv_sec = secs;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

typedef struct {
    gs_ctx_t *ctx;
    int fd;
} conn_arg_t;

static void serve_get_manifest(gs_ctx_t *ctx, int fd, uint32_t req, const char *json) {
    char game[65];
    char root[GS_KEY_LEN];
    if (parse_game_root(json, game, sizeof game, root, sizeof root) != 0) {
        send_error(fd, req, "internal", "非法 GET_MANIFEST");
        return;
    }
    gs_manifest_t m;
    if (gs_store_manifest_load(ctx->cfg.state_dir, game, root, &m) != 0) {
        send_error(fd, req, "unknown_game", "manifest 不存在");
        return;
    }
    sb_t b;
    sb_init(&b);
    gs_manifest_to_json(&m, &b);
    frame_write_json(fd, MSG_MANIFEST, req, &b);
    sb_free(&b);
    gs_manifest_free(&m);
}

static void serve_need_chunks(gs_ctx_t *ctx, int fd, uint32_t req, const char *json) {
    jsmntok_t *t = NULL;
    int count = 0;
    if (gs_json_parse(json, &t, &count) != 0 || count == 0 || t[0].type != JSMN_OBJECT) {
        gs_json_free(t);
        send_error(fd, req, "internal", "非法 NEED_CHUNKS");
        return;
    }
    char game[65] = {0};
    int gt = gs_js_obj_get(json, t, 0, "game");
    if (gt >= 0) {
        gs_js_str(json, &t[gt], game, sizeof game);
    }
    int arr = gs_js_obj_get(json, t, 0, "hashes");
    int n = arr >= 0 ? gs_js_arr_len(t, arr) : 0;
    int failed = 0;
    for (int i = 0; i < n && !failed; i++) {
        int at = gs_js_arr_at(t, arr, i);
        char key[GS_KEY_LEN];
        if (at < 0 || gs_js_str(json, &t[at], key, sizeof key) != 0) {
            failed = 1;
            break;
        }
        size_t len = 0;
        uint8_t *data = gs_cas_get(&ctx->cas, key, &len);
        if (!data) {
            failed = 1;
            break;
        }
        uint8_t raw[32];
        if (gs_key_raw(key, raw) != 0) {
            free(data);
            failed = 1;
            break;
        }
        uint8_t *body = malloc(32 + len);
        if (!body) {
            free(data);
            failed = 1;
            break;
        }
        memcpy(body, raw, 32);
        memcpy(body + 32, data, len);
        if (frame_write(fd, MSG_CHUNK, 0, body, 32 + len) != 0) {
            failed = 1;
        }
        free(body);
        free(data);
    }
    gs_json_free(t);
    if (failed) {
        send_error(fd, req, "internal", "读取分块失败");
        return;
    }
    sb_t b;
    sb_init(&b);
    sb_append(&b, "{\"game\":");
    sb_json_str(&b, game);
    sb_append(&b, "}");
    frame_write_json(fd, MSG_CHUNK_END, 0, &b);
    sb_free(&b);
}

static void *conn_thread(void *arg) {
    conn_arg_t *a = (conn_arg_t *)arg;
    gs_ctx_t *ctx = a->ctx;
    int fd = a->fd;
    free(a);

    set_timeout(fd, 60);
    gs_frame_t f;
    if (frame_read(fd, &f) != 0 || f.kind != MSG_HELLO) {
        frame_free(&f);
        close(fd);
        return NULL;
    }
    uint64_t proto = 0;
    char device[65] = {0};
    parse_hello((const char *)f.body, &proto, device, sizeof device);
    frame_free(&f);
    if (proto != 1) {
        send_error(fd, 0, "incompatible_proto", "仅支持 proto=1");
        close(fd);
        return NULL;
    }

    gs_config_t *cfg = gs_ctx_snapshot_alloc(ctx);
    if (!cfg) {
        close(fd);
        return NULL;
    }
    {
        sb_t b;
        sb_init(&b);
        sb_append(&b, "{\"proto\":1,\"device\":");
        sb_json_str(&b, cfg->id);
        sb_append(&b, ",\"pubkey\":\"\",\"platform\":\"ps5\",\"caps\":[\"b3\",");
        sb_append(&b, "\"fastcdc-v1\",\"dial\",\"listen\"]}");
        frame_write_json(fd, MSG_HELLO_ACK, 0, &b);
        sb_free(&b);
    }

    for (;;) {
        if (frame_read(fd, &f) != 0) {
            break;
        }
        const char *json = (const char *)f.body;
        switch (f.kind) {
            case MSG_SYNC_STATE: {
                gs_ctx_snapshot(ctx, cfg);
                sb_t b;
                sb_init(&b);
                local_states_json(ctx, cfg, &b);
                frame_write_json(fd, MSG_SYNC_STATE, f.req, &b);
                sb_free(&b);
                break;
            }
            case MSG_GET_MANIFEST:
                serve_get_manifest(ctx, fd, f.req, json);
                break;
            case MSG_NEED_CHUNKS:
                serve_need_chunks(ctx, fd, f.req, json);
                break;
            case MSG_PING:
                frame_write(fd, MSG_PONG, 0, "", 0);
                break;
            default:
                send_error(fd, f.req, "unsupported", "未知消息类型");
                break;
        }
        frame_free(&f);
    }
    free(cfg);
    close(fd);
    return NULL;
}

static int listen_socket(const char *listen_addr) {
    char host[128];
    char port[16];
    host[0] = '\0';
    snprintf(port, sizeof port, "%d", GS_SYNC_PORT);
    if (listen_addr && listen_addr[0]) {
        const char *colon = strrchr(listen_addr, ':');
        if (colon) {
            size_t hlen = (size_t)(colon - listen_addr);
            if (hlen > 0 && hlen < sizeof host) {
                memcpy(host, listen_addr, hlen);
                host[hlen] = '\0';
            }
            snprintf(port, sizeof port, "%s", colon + 1);
        }
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host[0] ? host : NULL, port, &hints, &res) != 0 || !res) {
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(fd, ai->ai_addr, ai->ai_addrlen) == 0 && listen(fd, 16) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

static void *server_thread(void *arg) {
    gs_ctx_t *ctx = (gs_ctx_t *)arg;
    gs_config_t *cfg = gs_ctx_snapshot_alloc(ctx);
    if (!cfg) {
        return NULL;
    }
    int srv = listen_socket(cfg->listen);
    if (srv < 0) {
        printf("同步端口监听失败: %s\n", cfg->listen);
        free(cfg);
        return NULL;
    }
    printf("[sync] 监听 %s\n", cfg->listen);
    free(cfg);
    fflush(stdout);
    for (;;) {
        int fd = accept(srv, NULL, NULL);
        if (fd < 0) {
            continue;
        }
        conn_arg_t *a = malloc(sizeof *a);
        if (!a) {
            close(fd);
            continue;
        }
        a->ctx = ctx;
        a->fd = fd;
        if (gs_thread_start(conn_thread, a) != 0) {
            free(a);
            close(fd);
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------------- */
/* 客户端                                                                    */
/* ------------------------------------------------------------------------- */

static int connect_peer(const char *addr) {
    const char *colon = strrchr(addr, ':');
    if (!colon || !colon[1]) {
        return -1;
    }
    char host[128];
    size_t hlen = (size_t)(colon - addr);
    if (hlen == 0 || hlen >= sizeof host) {
        return -1;
    }
    memcpy(host, addr, hlen);
    host[hlen] = '\0';
    char port[16];
    snprintf(port, sizeof port, "%s", colon + 1);

    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) {
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            fd_set wf;
            FD_ZERO(&wf);
            FD_SET(fd, &wf);
            struct timeval tv;
            tv.tv_sec = 5;
            tv.tv_usec = 0;
            rc = select(fd + 1, NULL, &wf, NULL, &tv);
            if (rc > 0) {
                int err = 0;
                socklen_t elen = sizeof err;
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen);
                rc = err == 0 ? 0 : -1;
            } else {
                rc = -1;
            }
        }
        if (rc == 0) {
            fcntl(fd, F_SETFL, flags);
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd >= 0) {
        set_timeout(fd, 120);
    }
    return fd;
}

static int handshake_client(gs_ctx_t *ctx, int fd, char *remote_dev, size_t devsz) {
    gs_config_t *cfg = gs_ctx_snapshot_alloc(ctx);
    if (!cfg) {
        return -1;
    }
    send_hello(fd, cfg);
    free(cfg);
    gs_frame_t f;
    if (frame_read(fd, &f) != 0) {
        return -1;
    }
    if (f.kind == MSG_ERROR) {
        char msg[256] = {0};
        parse_error_msg((const char *)f.body, msg, sizeof msg);
        printf("对端拒绝: %s\n", msg);
        frame_free(&f);
        return -1;
    }
    uint64_t proto = 0;
    char device[65] = {0};
    parse_hello((const char *)f.body, &proto, device, sizeof device);
    frame_free(&f);
    if (proto != 1) {
        return -1;
    }
    snprintf(remote_dev, devsz, "%s", device);
    return 0;
}

static int fetch_manifest(int fd, const char *game, const char *root, gs_manifest_t *out) {
    sb_t b;
    sb_init(&b);
    sb_append(&b, "{\"game\":");
    sb_json_str(&b, game);
    sb_append(&b, ",\"root\":");
    sb_json_str(&b, root);
    sb_append(&b, "}");
    int rc = frame_write_json(fd, MSG_GET_MANIFEST, 9, &b);
    sb_free(&b);
    if (rc != 0) {
        return -1;
    }
    gs_frame_t f;
    if (frame_read(fd, &f) != 0) {
        return -1;
    }
    if (f.kind == MSG_ERROR) {
        char msg[256] = {0};
        parse_error_msg((const char *)f.body, msg, sizeof msg);
        printf("获取 manifest 失败: %s\n", msg);
        frame_free(&f);
        return -1;
    }
    int ok = f.kind == MSG_MANIFEST && gs_manifest_from_json((const char *)f.body, out) == 0;
    frame_free(&f);
    return ok ? 0 : -1;
}

static int key_cmp(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static int pull_game(gs_ctx_t *ctx, int fd, const char *game_id, const char *root,
                     const gs_game_t *game) {
    gs_manifest_t man;
    if (fetch_manifest(fd, game_id, root, &man) != 0) {
        return -1;
    }
    char calc[GS_KEY_LEN];
    if (gs_manifest_root(man.entries, man.n, calc) != 0 || strcmp(calc, man.root) != 0) {
        printf("[%s] manifest root 校验失败\n", game_id);
        gs_manifest_free(&man);
        return -1;
    }

    /* 收集缺失分块（可能重复），排序去重后分批请求 */
    int total = 0;
    for (int i = 0; i < man.n; i++) {
        total += man.entries[i].nc;
    }
    char (*keys)[GS_KEY_LEN] = total > 0 ? malloc((size_t)total * GS_KEY_LEN) : NULL;
    if (total > 0 && !keys) {
        gs_manifest_free(&man);
        return -1;
    }
    int nk = 0;
    for (int i = 0; i < man.n; i++) {
        for (int k = 0; k < man.entries[i].nc; k++) {
            if (!gs_cas_has(&ctx->cas, man.entries[i].c[k])) {
                memcpy(keys[nk], man.entries[i].c[k], GS_KEY_LEN);
                nk++;
            }
        }
    }
    if (nk > 1) {
        qsort(keys, (size_t)nk, GS_KEY_LEN, key_cmp);
        int w = 1;
        for (int i = 1; i < nk; i++) {
            if (strcmp(keys[i], keys[w - 1]) != 0) {
                if (w != i) {
                    memcpy(keys[w], keys[i], GS_KEY_LEN);
                }
                w++;
            }
        }
        nk = w;
    }

    int ok = 1;
    for (int start = 0; start < nk && ok; start += 2048) {
        int end = start + 2048 < nk ? start + 2048 : nk;
        sb_t b;
        sb_init(&b);
        sb_append(&b, "{\"game\":");
        sb_json_str(&b, game_id);
        sb_append(&b, ",\"hashes\":[");
        for (int i = start; i < end; i++) {
            if (i > start) {
                sb_append(&b, ",");
            }
            sb_json_str(&b, keys[i]);
        }
        sb_append(&b, "]}");
        if (frame_write_json(fd, MSG_NEED_CHUNKS, 2, &b) != 0) {
            ok = 0;
        }
        sb_free(&b);
        while (ok) {
            gs_frame_t f;
            if (frame_read(fd, &f) != 0) {
                ok = 0;
                break;
            }
            if (f.kind == MSG_CHUNK) {
                if (f.len < 32) {
                    ok = 0;
                    frame_free(&f);
                    break;
                }
                uint8_t want[32];
                gs_blake3(f.body + 32, f.len - 32, want);
                if (memcmp(want, f.body, 32) != 0) {
                    printf("[%s] 分块哈希不匹配\n", game_id);
                    ok = 0;
                    frame_free(&f);
                    break;
                }
                char key[GS_KEY_LEN];
                gs_key_from_raw(f.body, key);
                if (gs_cas_put_raw(&ctx->cas, key, f.body + 32, f.len - 32) != 0) {
                    ok = 0;
                }
                frame_free(&f);
            } else if (f.kind == MSG_CHUNK_END) {
                frame_free(&f);
                break;
            } else if (f.kind == MSG_ERROR) {
                char msg[256] = {0};
                parse_error_msg((const char *)f.body, msg, sizeof msg);
                printf("[%s] 拉取分块失败: %s\n", game_id, msg);
                ok = 0;
                frame_free(&f);
                break;
            } else {
                ok = 0;
                frame_free(&f);
                break;
            }
        }
    }
    free(keys);
    if (!ok) {
        gs_manifest_free(&man);
        return -1;
    }

    if (gs_manifest_apply(&man, &ctx->cas, game->path, game_id) != 0) {
        printf("[%s] 写入存档失败: %s\n", game_id, game->path);
        gs_manifest_free(&man);
        return -1;
    }
    gs_store_manifest_save(ctx->cfg.state_dir, &man);

    gs_versions_t v;
    gs_versions_load(ctx->cfg.state_dir, game_id, &v);
    v.vv = man.vv;
    gs_versions_append(&v, man.root, &man.vv, gs_now(), "remote", 5);
    gs_versions_save(ctx->cfg.state_dir, game_id, &v);
    gs_versions_free(&v);
    printf("[%s] 已应用远端版本 root=%.12s\n", game_id, man.root);
    gs_manifest_free(&man);
    return 0;
}

static void diff_manifest(const gs_manifest_t *local, const gs_manifest_t *remote, int *added,
                          int *removed, int *changed) {
    *added = *removed = *changed = 0;
    for (int i = 0; i < remote->n; i++) {
        const gs_entry_t *r = &remote->entries[i];
        const gs_entry_t *l = NULL;
        for (int k = 0; k < local->n; k++) {
            if (strcmp(local->entries[k].p, r->p) == 0) {
                l = &local->entries[k];
                break;
            }
        }
        if (!l) {
            (*added)++;
        } else {
            int same = l->nc == r->nc;
            for (int q = 0; same && q < r->nc; q++) {
                if (strcmp(l->c[q], r->c[q]) != 0) {
                    same = 0;
                }
            }
            if (!same) {
                (*changed)++;
            }
        }
    }
    for (int i = 0; i < local->n; i++) {
        int found = 0;
        for (int k = 0; k < remote->n; k++) {
            if (strcmp(local->entries[i].p, remote->entries[k].p) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            (*removed)++;
        }
    }
}

static uint64_t manifest_bytes(const gs_manifest_t *m) {
    uint64_t n = 0;
    for (int i = 0; i < m->n; i++) {
        n += m->entries[i].s;
    }
    return n;
}

static void record_conflict(gs_ctx_t *ctx, int fd, const gs_game_state_t *remote,
                            const gs_peer_t *peer, const gs_config_t *cfg,
                            const char *remote_dev) {
    gs_manifest_t remote_man;
    if (fetch_manifest(fd, remote->id, remote->root, &remote_man) != 0) {
        return;
    }
    char local_root[GS_KEY_LEN];
    gs_vv_t local_vv;
    uint64_t local_ts = 0;
    local_state_of(ctx, remote->id, local_root, &local_vv, &local_ts);
    gs_manifest_t local_man;
    int has_local = local_root[0] && gs_store_manifest_load(ctx->cfg.state_dir, remote->id,
                                                           local_root, &local_man) == 0;

    int added = 0;
    int removed = 0;
    int changed = 0;
    if (has_local) {
        diff_manifest(&local_man, &remote_man, &added, &removed, &changed);
    } else {
        added = remote_man.n;
    }

    gs_conflict_t c;
    int rc = gs_conflict_load(ctx->cfg.state_dir, remote->id, &c);
    if (rc != 0) {
        memset(&c, 0, sizeof c);
        snprintf(c.game, sizeof c.game, "%s", remote->id);
    }
    c.detected_at = gs_now();

    /* 去掉本机、同地址和同一远端设备的旧候选 */
    int w = 0;
    for (int i = 0; i < c.n; i++) {
        gs_candidate_t *x = &c.c[i];
        int keep = strcmp(x->device, cfg->id) != 0 && strcmp(x->addr, peer->addr) != 0 &&
                   strcmp(x->device, remote_dev) != 0;
        if (keep) {
            if (w != i) {
                c.c[w] = *x;
            }
            w++;
        }
    }
    c.n = w;

    gs_candidate_t *next = realloc(c.c, (size_t)(c.n + 2) * sizeof *next);
    if (!next) {
        free(c.c);
        gs_manifest_free(&remote_man);
        if (has_local) {
            gs_manifest_free(&local_man);
        }
        return;
    }
    c.c = next;

    gs_candidate_t *self = &c.c[c.n++];
    memset(self, 0, sizeof *self);
    snprintf(self->device, sizeof self->device, "%s", cfg->id);
    snprintf(self->label, sizeof self->label, "%s",
             cfg->label[0] ? cfg->label : cfg->id);
    snprintf(self->root, sizeof self->root, "%s", local_root);
    self->vv = local_vv;
    self->ts = local_ts;
    if (has_local) {
        self->files = (uint64_t)local_man.n;
        self->bytes = manifest_bytes(&local_man);
    }

    gs_candidate_t *other = &c.c[c.n++];
    memset(other, 0, sizeof *other);
    snprintf(other->device, sizeof other->device, "%s", remote_dev);
    snprintf(other->label, sizeof other->label, "%s",
             peer->label[0] ? peer->label : peer->addr);
    snprintf(other->addr, sizeof other->addr, "%s", peer->addr);
    snprintf(other->root, sizeof other->root, "%s", remote->root);
    other->vv = remote->vv;
    other->ts = remote->ts;
    other->files = (uint64_t)remote_man.n;
    other->bytes = manifest_bytes(&remote_man);
    other->added = (uint64_t)added;
    other->removed = (uint64_t)removed;
    other->changed = (uint64_t)changed;

    gs_conflict_save(ctx->cfg.state_dir, &c);
    printf("[%s] 与 %s 存在并发版本，已记录冲突\n", remote->id,
           peer->label[0] ? peer->label : peer->addr);

    free(c.c);
    gs_manifest_free(&remote_man);
    if (has_local) {
        gs_manifest_free(&local_man);
    }
}

static void pull_peer(gs_ctx_t *ctx, const gs_config_t *cfg, const gs_peer_t *peer) {
    int fd = connect_peer(peer->addr);
    if (fd < 0) {
        printf("连接 %s 失败\n", peer->addr);
        return;
    }
    char remote_dev[65] = {0};
    if (handshake_client(ctx, fd, remote_dev, sizeof remote_dev) != 0) {
        close(fd);
        return;
    }

    sb_t b;
    sb_init(&b);
    local_states_json(ctx, cfg, &b);
    int rc = frame_write_json(fd, MSG_SYNC_STATE, 0, &b);
    sb_free(&b);
    if (rc != 0) {
        close(fd);
        return;
    }

    gs_frame_t f;
    if (frame_read(fd, &f) != 0) {
        close(fd);
        return;
    }
    if (f.kind == MSG_ERROR) {
        char msg[256] = {0};
        parse_error_msg((const char *)f.body, msg, sizeof msg);
        printf("对端拒绝: %s\n", msg);
        frame_free(&f);
        close(fd);
        return;
    }
    gs_game_state_t *games = NULL;
    int ngames = 0;
    if (f.kind != MSG_SYNC_STATE ||
        parse_sync_state((const char *)f.body, &games, &ngames) != 0) {
        frame_free(&f);
        close(fd);
        return;
    }
    frame_free(&f);

    const char *peer_name = peer->label[0] ? peer->label : peer->addr;

    for (int i = 0; i < ngames; i++) {
        gs_game_state_t *remote = &games[i];
        gs_game_t *game = gs_config_find_game((gs_config_t *)cfg, remote->id);
        if (!game || !game->enabled) {
            if (!game) {
                gs_tips_record(ctx->cfg.state_dir, remote->id, remote->name, peer_name,
                               remote->ts);
            }
            continue;
        }

        gs_resolution_t res;
        int has_res = gs_resolution_load(ctx->cfg.state_dir, remote->id, &res) == 0;
        if (has_res) {
            continue;
        }

        char local_root[GS_KEY_LEN];
        gs_vv_t local_vv;
        uint64_t local_ts = 0;
        local_state_of(ctx, remote->id, local_root, &local_vv, &local_ts);

        if (remote->root[0] && strcmp(remote->root, local_root) == 0) {
            if (!gs_vv_equal(&remote->vv, &local_vv)) {
                gs_versions_t v;
                gs_versions_load(ctx->cfg.state_dir, remote->id, &v);
                gs_vv_merge(&v.vv, &remote->vv);
                gs_versions_save(ctx->cfg.state_dir, remote->id, &v);
                gs_versions_free(&v);
            }
            continue;
        }

        int rel = gs_vv_relate(&remote->vv, &local_vv);
        if (rel == GS_REL_DOMINATES) {
            printf("拉取 [%s] <- %s\n", remote->id, peer_name);
            pull_game(ctx, fd, remote->id, remote->root, game);
        } else if (rel == GS_REL_CONCURRENT) {
            record_conflict(ctx, fd, remote, peer, cfg, remote_dev);
        }
    }

    free(games);
    close(fd);
}

/* ------------------------------------------------------------------------- */
/* 提交与人工选择                                                            */
/* ------------------------------------------------------------------------- */

static void commit_local(gs_ctx_t *ctx, const gs_config_t *cfg, const gs_game_t *game) {
    gs_resolution_t res;
    if (gs_resolution_load(ctx->cfg.state_dir, game->id, &res) == 0) {
        return;
    }
    if (!gs_is_dir(game->path)) {
        printf("[%s] 路径不存在或不是目录，跳过: %s\n", game->id, game->path);
        return;
    }

    gs_entry_t *entries = NULL;
    int n = 0;
    char root[GS_KEY_LEN];
    if (gs_manifest_build(game->path, &ctx->cas, &entries, &n, root) != 0) {
        printf("[%s] 扫描失败: %s\n", game->id, game->path);
        return;
    }

    gs_versions_t v;
    gs_versions_load(ctx->cfg.state_dir, game->id, &v);
    if (n == 0 && v.n == 0) {
        gs_entries_free(entries, n);
        gs_versions_free(&v);
        return;
    }
    if (v.n > 0 && strcmp(v.versions[v.n - 1].root, root) == 0) {
        gs_entries_free(entries, n);
        gs_versions_free(&v);
        return;
    }

    uint64_t counter = gs_vv_get(&v.vv, cfg->id) + 1;
    gs_vv_set(&v.vv, cfg->id, counter);

    gs_manifest_t m;
    memset(&m, 0, sizeof m);
    snprintf(m.game, sizeof m.game, "%s", game->id);
    snprintf(m.root, sizeof m.root, "%s", root);
    m.vv = v.vv;
    m.entries = entries;
    m.n = n;
    gs_store_manifest_save(ctx->cfg.state_dir, &m);
    gs_versions_append(&v, root, &v.vv, gs_now(), cfg->id, 5);
    gs_versions_save(ctx->cfg.state_dir, game->id, &v);

    printf("[%s] 提交新版本 v%llu root=%.12s (%d 个文件)\n", game->id,
           (unsigned long long)counter, root, n);
    gs_manifest_free(&m);
    gs_versions_free(&v);
}

static void apply_resolutions(gs_ctx_t *ctx, const gs_config_t *cfg) {
    for (int i = 0; i < cfg->game_count; i++) {
        const gs_game_t *game = &cfg->games[i];
        if (!game->enabled) {
            continue;
        }
        gs_resolution_t res;
        if (gs_resolution_load(ctx->cfg.state_dir, game->id, &res) != 0) {
            continue;
        }

        gs_conflict_t conflict;
        int has_conflict = gs_conflict_load(ctx->cfg.state_dir, game->id, &conflict) == 0;

        char local_root[GS_KEY_LEN];
        gs_vv_t local_vv;
        uint64_t local_ts = 0;
        local_state_of(ctx, game->id, local_root, &local_vv, &local_ts);

        gs_vv_t merged = local_vv;
        if (has_conflict) {
            for (int k = 0; k < conflict.n; k++) {
                gs_vv_merge(&merged, &conflict.c[k].vv);
            }
        }
        gs_vv_merge(&merged, &res.vv);

        if (strcmp(res.choose, cfg->id) != 0) {
            char addr[64] = {0};
            for (int k = 0; k < cfg->peer_count; k++) {
                if (cfg->peers[k].id[0] && strcmp(cfg->peers[k].id, res.choose) == 0) {
                    snprintf(addr, sizeof addr, "%s", cfg->peers[k].addr);
                    break;
                }
            }
            if (!addr[0] && has_conflict) {
                for (int k = 0; k < conflict.n; k++) {
                    if (strcmp(conflict.c[k].device, res.choose) == 0) {
                        snprintf(addr, sizeof addr, "%s", conflict.c[k].addr);
                        break;
                    }
                }
            }
            if (!addr[0]) {
                printf("[%s] 找不到设备 %s 的地址，稍后重试\n", game->id, res.choose);
                if (has_conflict) {
                    gs_conflict_free(&conflict);
                }
                continue;
            }
            int fd = connect_peer(addr);
            if (fd < 0) {
                printf("[%s] 应用选择时连接 %s 失败\n", game->id, addr);
                if (has_conflict) {
                    gs_conflict_free(&conflict);
                }
                continue;
            }
            char remote_dev[65] = {0};
            if (handshake_client(ctx, fd, remote_dev, sizeof remote_dev) != 0 ||
                pull_game(ctx, fd, game->id, res.root, game) != 0) {
                close(fd);
                if (has_conflict) {
                    gs_conflict_free(&conflict);
                }
                continue;
            }
            close(fd);
        }

        gs_versions_t v;
        gs_versions_load(ctx->cfg.state_dir, game->id, &v);
        v.vv = merged;
        uint64_t counter = gs_vv_get(&v.vv, cfg->id) + 1;
        gs_vv_set(&v.vv, cfg->id, counter);
        snprintf(local_root, sizeof local_root, "%s",
                 v.n > 0 ? v.versions[v.n - 1].root : "");
        gs_versions_append(&v, local_root, &v.vv, gs_now(), cfg->id, 5);
        gs_versions_save(ctx->cfg.state_dir, game->id, &v);
        gs_versions_free(&v);

        gs_conflict_clear(ctx->cfg.state_dir, game->id);
        gs_resolution_clear(ctx->cfg.state_dir, game->id);
        printf("[%s] 已按选择收敛（%s），冲突已解除\n", game->id, res.choose);

        if (has_conflict) {
            gs_conflict_free(&conflict);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* 入口                                                                      */
/* ------------------------------------------------------------------------- */

int gs_sync_run_once(gs_ctx_t *ctx) {
    if (!gs_ctx_begin_sync(ctx)) {
        printf("同步正在进行，跳过本次触发\n");
        return 0;
    }

    gs_config_t *cfg = malloc(sizeof *cfg);
    if (!cfg) {
        gs_ctx_end_sync(ctx);
        return -1;
    }
    gs_ctx_snapshot(ctx, cfg);

    // 暂停期间不提交也不拉取，等待用户恢复。
    if (cfg->paused) {
        free(cfg);
        gs_ctx_end_sync(ctx);
        return 0;
    }

    apply_resolutions(ctx, cfg);

    for (int i = 0; i < cfg->game_count; i++) {
        if (cfg->games[i].enabled) {
            commit_local(ctx, cfg, &cfg->games[i]);
        }
    }
    for (int i = 0; i < cfg->peer_count; i++) {
        pull_peer(ctx, cfg, &cfg->peers[i]);
    }

    free(cfg);
    gs_ctx_end_sync(ctx);
    return 0;
}

static void *sync_thread(void *arg) {
    gs_sync_run_once((gs_ctx_t *)arg);
    return NULL;
}

void gs_sync_spawn(gs_ctx_t *ctx) {
    gs_thread_start(sync_thread, ctx);
}

void gs_sync_start_server(gs_ctx_t *ctx) {
    gs_thread_start(server_thread, ctx);
}

typedef struct {
    gs_ctx_t *ctx;
    int interval;
} periodic_arg_t;

static void *periodic_thread(void *arg) {
    periodic_arg_t *p = (periodic_arg_t *)arg;
    gs_ctx_t *ctx = p->ctx;
    int interval = p->interval;
    free(p);
    for (;;) {
        gs_sync_run_once(ctx);
        sleep((unsigned)interval);
    }
    return NULL;
}

void gs_sync_start_periodic(gs_ctx_t *ctx, int interval_secs) {
    periodic_arg_t *p = malloc(sizeof *p);
    if (!p) {
        return;
    }
    p->ctx = ctx;
    p->interval = interval_secs > 5 ? interval_secs : 5;
    if (gs_thread_start(periodic_thread, p) != 0) {
        free(p);
    }
}
