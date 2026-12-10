#include "api.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "json.h"
#include "ui_html.h"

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

static void append_game_json(sb_t *b, const gs_game_t *g) {
    struct stat st;
    int exists = stat(g->path, &st) == 0 && S_ISDIR(st.st_mode);

    sb_append(b, "{\"id\":");
    sb_json_str(b, g->id);
    sb_append(b, ",\"name\":");
    sb_json_str(b, g->name[0] ? g->name : g->id);
    sb_append(b, ",\"path\":");
    sb_json_str(b, g->path);
    sb_printf(b, ",\"enabled\":%s", g->enabled ? "true" : "false");
    sb_append(b, ",\"root\":\"\",\"ts\":0,\"files\":0,\"bytes\":0");
    if (exists) {
        sb_append(b, ",\"status\":\"ok\",\"status_hint\":\"同步正常\"");
    } else {
        sb_append(b, ",\"status\":\"error\",\"status_hint\":\"存档目录不存在或不可访问\"");
    }
    sb_append(b, ",\"conflict\":null}");
}

void gs_api_state_json(const gs_config_t *cfg, sb_t *b) {
    sb_append(b, "{\"device\":{\"id\":");
    sb_json_str(b, cfg->id);
    sb_append(b, ",\"label\":");
    sb_json_str(b, cfg->label);
    sb_append(b, ",\"platform\":\"ps5\",\"listen\":");
    sb_json_str(b, cfg->listen);
    sb_append(b, "},\"remote_games\":[],\"peers\":[");

    for (int i = 0; i < cfg->peer_count; i++) {
        const gs_peer_t *p = &cfg->peers[i];
        if (i > 0) {
            sb_append(b, ",");
        }
        sb_append(b, "{\"id\":\"\",\"label\":");
        sb_json_str(b, p->label);
        sb_append(b, ",\"platform\":\"\",\"addr\":");
        sb_json_str(b, p->addr);
        sb_printf(b, ",\"auto\":%s}", p->auto_add ? "true" : "false");
    }

    sb_append(b, "],\"config_path\":");
    sb_json_str(b, gs_config_path(cfg));
    sb_append(b, ",\"state_dir\":");
    sb_json_str(b, cfg->state_dir);
    sb_append(b, ",\"syncing\":false,\"games\":[");

    for (int i = 0; i < cfg->game_count; i++) {
        if (i > 0) {
            sb_append(b, ",");
        }
        append_game_json(b, &cfg->games[i]);
    }
    sb_append(b, "]}");
}

static void handle_game_post(gs_config_t *cfg, const gs_req_t *req, gs_resp_t *resp) {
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
    if (gs_game_upsert(cfg, id, name, path) != 0 || gs_config_save(cfg) != 0) {
        error_json(resp, 400, "保存失败");
        return;
    }
    ok_json(resp);
}

static void handle_game_delete(gs_config_t *cfg, const gs_req_t *req, gs_resp_t *resp) {
    char id[65] = {0};
    if (!json_get_str(req->body, "id", id, sizeof id)) {
        error_json(resp, 400, "缺少 id");
        return;
    }
    if (gs_game_remove(cfg, id) != 0) {
        error_json(resp, 400, "游戏不存在");
        return;
    }
    gs_config_save(cfg);
    ok_json(resp);
}

static void handle_peer_add(gs_config_t *cfg, const gs_req_t *req, gs_resp_t *resp) {
    char label[65] = {0};
    char addr[64] = {0};
    if (!json_get_str(req->body, "addr", addr, sizeof addr) || !valid_addr(addr)) {
        error_json(resp, 400, "地址格式应为 ip:port，例如 192.168.1.20:47110");
        return;
    }
    json_get_str(req->body, "label", label, sizeof label);
    if (gs_peer_add(cfg, label, addr) != 0 || gs_config_save(cfg) != 0) {
        error_json(resp, 400, "添加失败");
        return;
    }
    ok_json(resp);
}

static void handle_peer_delete(gs_config_t *cfg, const gs_req_t *req, gs_resp_t *resp) {
    char addr[64] = {0};
    if (!json_get_str(req->body, "addr", addr, sizeof addr)) {
        error_json(resp, 400, "缺少 addr");
        return;
    }
    if (gs_peer_remove(cfg, addr) != 0) {
        error_json(resp, 400, "设备不存在");
        return;
    }
    gs_config_save(cfg);
    ok_json(resp);
}

void gs_api_handle(const gs_req_t *req, gs_resp_t *resp, void *ud) {
    gs_config_t *cfg = (gs_config_t *)ud;

    if (strcmp(req->method, "GET") == 0) {
        if (strcmp(req->path, "/") == 0) {
            resp->code = 200;
            snprintf(resp->ctype, sizeof resp->ctype, "text/html; charset=utf-8");
            sb_append_n(&resp->body, (const char *)gs_ui_html, gs_ui_html_len);
            return;
        }
        if (strcmp(req->path, "/api/state") == 0) {
            resp->code = 200;
            gs_api_state_json(cfg, &resp->body);
            return;
        }
        error_json(resp, 404, "not found");
        return;
    }

    if (strcmp(req->method, "POST") == 0) {
        if (strcmp(req->path, "/api/game") == 0) {
            handle_game_post(cfg, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/game/delete") == 0) {
            handle_game_delete(cfg, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/peer") == 0) {
            handle_peer_add(cfg, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/peer/delete") == 0) {
            handle_peer_delete(cfg, req, resp);
            return;
        }
        if (strcmp(req->path, "/api/resolve") == 0) {
            error_json(resp, 400, "PS5 端暂不支持版本冲突选择");
            return;
        }
        if (strcmp(req->path, "/api/pick-folder") == 0) {
            error_json(resp, 400, "当前平台请直接填写路径");
            return;
        }
        if (strcmp(req->path, "/api/sync") == 0) {
            error_json(resp, 400, "PS5 端同步功能尚未实现");
            return;
        }
        error_json(resp, 404, "not found");
        return;
    }

    error_json(resp, 404, "not found");
}
