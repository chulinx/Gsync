#include "api.h"

#include <stdio.h>
#include <string.h>

#include "json.h"
#include "manifest.h"
#include "store.h"
#include "sync.h"
#include "ui_html.h"
#include "util.h"

static void error_json(gs_resp_t *resp, int code, const char *msg) {
    resp->code = code;
    sb_append(&resp->body, "{\"error\":");
    sb_json_str(&resp->body, msg);
    sb_append(&resp->body, "}");
}

static void ok_json(gs_resp_t *resp) {
    resp->code = 200;
    sb_append(&resp->body, "{\"ok\":true}");
}

static int valid_id(const char *id) {
    size_t len = strlen(id);
    if (len == 0 || len > 64) {
        return 0;
    }
    for (const char *p = id; *p; p++) {
        int ok = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                 (*p >= '0' && *p <= '9') || *p == '-' || *p == '_';
        if (!ok) {
            return 0;
        }
    }
    return 1;
}

static int valid_addr(const char *addr) {
    int colon = 0;
    if (!addr[0]) {
        return 0;
    }
    for (const char *p = addr; *p; p++) {
        if (*p == ':') {
            colon = 1;
        } else if (*p == ' ' || *p == '\t') {
            return 0;
        }
    }
    return colon;
}

static void append_game_json(gs_ctx_t *ctx, const gs_config_t *cfg, sb_t *b,
                             const gs_game_t *g) {
    gs_versions_t v;
    gs_versions_load(cfg->state_dir, g->id, &v);
    const gs_version_t *last = v.n > 0 ? &v.versions[v.n - 1] : NULL;

    gs_manifest_t man;
    int has_man = 0;
    if (last && last->root[0]) {
        has_man = gs_store_manifest_load(cfg->state_dir, g->id, last->root, &man) == 0;
    }
    gs_conflict_t conflict;
    int has_conflict = gs_conflict_load(cfg->state_dir, g->id, &conflict) == 0;

    int is_dir = gs_is_dir(g->path);
    const char *status;
    const char *hint;
    if (!is_dir) {
        status = "error";
        hint = "存档目录不存在或不可访问";
    } else if (has_conflict) {
        status = "warn";
        hint = "存在并发版本，需要选择以哪一份为准";
    } else {
        status = "ok";
        hint = "同步正常";
    }

    sb_append(b, "{\"id\":");
    sb_json_str(b, g->id);
    sb_append(b, ",\"name\":");
    sb_json_str(b, g->name[0] ? g->name : g->id);
    sb_append(b, ",\"path\":");
    sb_json_str(b, g->path);
    sb_printf(b, ",\"enabled\":%s", g->enabled ? "true" : "false");
    sb_append(b, ",\"root\":");
    sb_json_str(b, last ? last->root : "");
    sb_printf(b, ",\"ts\":%llu", (unsigned long long)(last ? last->ts : 0));
    sb_printf(b, ",\"files\":%d", has_man ? man.n : 0);

    uint64_t bytes = 0;
    if (has_man) {
        for (int i = 0; i < man.n; i++) {
            bytes += man.entries[i].s;
        }
    }
    sb_printf(b, ",\"bytes\":%llu", (unsigned long long)bytes);
    sb_append(b, ",\"status\":");
    sb_json_str(b, status);
    sb_append(b, ",\"status_hint\":");
    sb_json_str(b, hint);
    sb_append(b, ",\"conflict\":");
    if (has_conflict) {
        gs_conflict_json(&conflict, b);
    } else {
        sb_append(b, "null");
    }
    sb_append(b, "}");

    if (has_man) {
        gs_manifest_free(&man);
    }
    if (has_conflict) {
        gs_conflict_free(&conflict);
    }
    gs_versions_free(&v);
    (void)ctx;
}

void gs_api_state_json(gs_ctx_t *ctx, sb_t *out) {
    pthread_mutex_lock(&ctx->lock);
    gs_config_t *cfg = &ctx->cfg;

    sb_append(out, "{\"device\":{\"id\":");
    sb_json_str(out, cfg->id);
    sb_append(out, ",\"label\":");
    sb_json_str(out, cfg->label);
    sb_append(out, ",\"platform\":\"ps5\",\"listen\":");
    sb_json_str(out, cfg->listen);
    sb_append(out, "},\"remote_games\":");
    gs_tips_json(cfg->state_dir, cfg, out);

    sb_append(out, ",\"peers\":[");
    for (int i = 0; i < cfg->peer_count; i++) {
        const gs_peer_t *p = &cfg->peers[i];
        if (i > 0) {
            sb_append(out, ",");
        }
        sb_append(out, "{\"id\":");
        sb_json_str(out, p->id);
        sb_append(out, ",\"label\":");
        sb_json_str(out, p->label);
        sb_append(out, ",\"platform\":");
        sb_json_str(out, p->platform);
        sb_append(out, ",\"addr\":");
        sb_json_str(out, p->addr);
        sb_printf(out, ",\"auto\":%s}", p->auto_add ? "true" : "false");
    }

    sb_append(out, "],\"config_path\":");
    sb_json_str(out, ctx->config_path);
    sb_append(out, ",\"state_dir\":");
    sb_json_str(out, cfg->state_dir);
    sb_printf(out, ",\"syncing\":%s,\"paused\":%s,\"games\":[", ctx->syncing ? "true" : "false",
              cfg->paused ? "true" : "false");

    for (int i = 0; i < cfg->game_count; i++) {
        if (i > 0) {
            sb_append(out, ",");
        }
        append_game_json(ctx, cfg, out, &cfg->games[i]);
    }
    sb_append(out, "]}");

    pthread_mutex_unlock(&ctx->lock);
}

static void handle_game_post(gs_ctx_t *ctx, const gs_req_t *req, gs_resp_t *resp) {
    char id[65] = {0};
    char name[129] = {0};
    char path[1024] = {0};

    if (!json_get_str(req->body, "id", id, sizeof id)) {
        error_json(resp, 400, "缺少 id");
        return;
    }
    json_get_str(req->body, "name", name, sizeof name);
    if (!json_get_str(req->body, "path", path, sizeof path) || !path[0]) {
        error_json(resp, 400, "缺少 path");
        return;
    }
    if (!valid_id(id)) {
        error_json(resp, 400, "游戏 id 只能包含字母、数字、- 和 _，长度 1-64");
        return;
    }
    if (path[0] != '/') {
        error_json(resp, 400, "存档路径必须是绝对路径");
        return;
    }

    pthread_mutex_lock(&ctx->lock);
    int rc = gs_game_upsert(&ctx->cfg, id, name, path);
    if (rc == 0) {
        rc = gs_config_save(&ctx->cfg);
    }
    pthread_mutex_unlock(&ctx->lock);

    if (rc != 0) {
        error_json(resp, 400, "保存失败");
        return;
    }
    ok_json(resp);
}

static void handle_game_delete(gs_ctx_t *ctx, const gs_req_t *req, gs_resp_t *resp) {
    char id[65] = {0};
    if (!json_get_str(req->body, "id", id, sizeof id)) {
        error_json(resp, 400, "缺少 id");
        return;
    }
    pthread_mutex_lock(&ctx->lock);
    int rc = gs_game_remove(&ctx->cfg, id);
    if (rc == 0) {
        gs_config_save(&ctx->cfg);
    }
    pthread_mutex_unlock(&ctx->lock);
    if (rc != 0) {
        error_json(resp, 400, "游戏不存在");
        return;
    }
    ok_json(resp);
}

static void handle_game_pause(gs_ctx_t *ctx, const gs_req_t *req, gs_resp_t *resp) {
    char id[65] = {0};
    if (!json_get_str(req->body, "id", id, sizeof id)) {
        error_json(resp, 400, "缺少 id");
        return;
    }
    int paused = json_get_bool(req->body, "paused", -1);
    if (paused < 0) {
        error_json(resp, 400, "缺少 paused");
        return;
    }
    pthread_mutex_lock(&ctx->lock);
    gs_game_t *game = gs_config_find_game(&ctx->cfg, id);
    if (!game) {
        pthread_mutex_unlock(&ctx->lock);
        error_json(resp, 400, "未知游戏");
        return;
    }
    game->enabled = !paused;
    int rc = gs_config_save(&ctx->cfg);
    pthread_mutex_unlock(&ctx->lock);
    if (rc != 0) {
        error_json(resp, 400, "保存失败");
        return;
    }
    // 恢复单个游戏后立刻补一次同步。
    if (!paused) {
        gs_sync_spawn(ctx);
    }
    ok_json(resp);
}

static void handle_peer_add(gs_ctx_t *ctx, const gs_req_t *req, gs_resp_t *resp) {
    char label[65] = {0};
    char addr[64] = {0};
    if (!json_get_str(req->body, "addr", addr, sizeof addr) || !valid_addr(addr)) {
        error_json(resp, 400, "地址格式应为 ip:port，例如 192.168.1.20:47110");
        return;
    }
    json_get_str(req->body, "label", label, sizeof label);
    pthread_mutex_lock(&ctx->lock);
    int rc = gs_peer_add(&ctx->cfg, label, addr);
    if (rc == 0) {
        rc = gs_config_save(&ctx->cfg);
    }
    pthread_mutex_unlock(&ctx->lock);
    if (rc != 0) {
        error_json(resp, 400, "添加失败");
        return;
    }
    ok_json(resp);
}

static void handle_peer_delete(gs_ctx_t *ctx, const gs_req_t *req, gs_resp_t *resp) {
    char addr[64] = {0};
    if (!json_get_str(req->body, "addr", addr, sizeof addr)) {
        error_json(resp, 400, "缺少 addr");
        return;
    }
    pthread_mutex_lock(&ctx->lock);
    int rc = gs_peer_remove(&ctx->cfg, addr);
    if (rc == 0) {
        gs_config_save(&ctx->cfg);
    }
    pthread_mutex_unlock(&ctx->lock);
    if (rc != 0) {
        error_json(resp, 400, "设备不存在");
        return;
    }
    ok_json(resp);
}

static void handle_pause(gs_ctx_t *ctx, const gs_req_t *req, gs_resp_t *resp) {
    int paused = json_get_bool(req->body, "paused", -1);
    if (paused < 0) {
        error_json(resp, 400, "缺少 paused");
        return;
    }
    pthread_mutex_lock(&ctx->lock);
    ctx->cfg.paused = paused;
    int rc = gs_config_save(&ctx->cfg);
    pthread_mutex_unlock(&ctx->lock);
    if (rc != 0) {
        error_json(resp, 400, "保存失败");
        return;
    }
    // 恢复后立刻补一次同步，不必等下一个周期。
    if (!paused) {
        gs_sync_spawn(ctx);
    }
    ok_json(resp);
}

static void handle_resolve(gs_ctx_t *ctx, const gs_req_t *req, gs_resp_t *resp) {
    char game[65] = {0};
    char choose[65] = {0};
    if (!json_get_str(req->body, "game", game, sizeof game) ||
        !json_get_str(req->body, "choose", choose, sizeof choose)) {
        error_json(resp, 400, "缺少 game 或 choose");
        return;
    }

    pthread_mutex_lock(&ctx->lock);
    if (!gs_config_find_game(&ctx->cfg, game)) {
        pthread_mutex_unlock(&ctx->lock);
        error_json(resp, 400, "未知游戏");
        return;
    }
    gs_conflict_t conflict;
    if (gs_conflict_load(ctx->cfg.state_dir, game, &conflict) != 0) {
        pthread_mutex_unlock(&ctx->lock);
        error_json(resp, 400, "该游戏当前没有冲突");
        return;
    }
    gs_candidate_t *cand = NULL;
    for (int i = 0; i < conflict.n; i++) {
        if (strcmp(conflict.c[i].device, choose) == 0) {
            cand = &conflict.c[i];
            break;
        }
    }
    if (!cand) {
        gs_conflict_free(&conflict);
        pthread_mutex_unlock(&ctx->lock);
        error_json(resp, 400, "候选设备不存在");
        return;
    }

    gs_resolution_t res;
    memset(&res, 0, sizeof res);
    snprintf(res.game, sizeof res.game, "%s", game);
    snprintf(res.choose, sizeof res.choose, "%s", choose);
    snprintf(res.root, sizeof res.root, "%s", cand->root);
    res.vv = cand->vv;
    res.decided_at = gs_now();
    int rc = gs_resolution_save(ctx->cfg.state_dir, &res);
    gs_conflict_free(&conflict);
    pthread_mutex_unlock(&ctx->lock);

    if (rc != 0) {
        error_json(resp, 400, "保存选择失败");
        return;
    }
    gs_sync_spawn(ctx);
    ok_json(resp);
}

void gs_api_handle(const gs_req_t *req, gs_resp_t *resp, void *ud) {
    gs_ctx_t *ctx = (gs_ctx_t *)ud;

    if (strcmp(req->method, "GET") == 0) {
        if (strcmp(req->path, "/") == 0) {
            resp->code = 200;
            snprintf(resp->ctype, sizeof resp->ctype, "text/html; charset=utf-8");
            sb_append_n(&resp->body, (const char *)gs_ui_html, gs_ui_html_len);
            return;
        }
        if (strcmp(req->path, "/api/state") == 0) {
            resp->code = 200;
            gs_api_state_json(ctx, &resp->body);
            return;
        }
        error_json(resp, 404, "not found");
        return;
    }

    if (strcmp(req->method, "POST") == 0) {
        if (strcmp(req->path, "/api/game") == 0) {
            handle_game_post(ctx, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/game/delete") == 0) {
            handle_game_delete(ctx, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/game/pause") == 0) {
            handle_game_pause(ctx, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/peer") == 0) {
            handle_peer_add(ctx, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/peer/delete") == 0) {
            handle_peer_delete(ctx, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/resolve") == 0) {
            handle_resolve(ctx, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/pause") == 0) {
            handle_pause(ctx, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/pick-folder") == 0) {
            error_json(resp, 400, "当前平台请直接填写路径");
            return;
        }
        if (strcmp(req->path, "/api/sync") == 0) {
            pthread_mutex_lock(&ctx->lock);
            int paused = ctx->cfg.paused;
            pthread_mutex_unlock(&ctx->lock);
            if (paused) {
                error_json(resp, 400, "同步已暂停，请先恢复同步");
                return;
            }
            gs_sync_spawn(ctx);
            ok_json(resp);
            return;
        }
        error_json(resp, 404, "not found");
        return;
    }

    error_json(resp, 404, "not found");
}
