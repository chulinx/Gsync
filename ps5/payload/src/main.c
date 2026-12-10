/*
 * Gsync PS5 payload 入口。
 *
 * 启动顺序：加载配置 -> 同步 TCP 监听 -> 局域网发现 -> 周期同步 ->
 * 配置页 HTTP 服务（默认 47120）。配置文件与状态保存在 /data/gsync。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"
#include "config.h"
#include "ctx.h"
#include "discover.h"
#include "httpd.h"
#include "sync.h"

#ifdef GSYNC_PS5
typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);

static void notify(const char *text) {
    notify_request_t req;
    memset(&req, 0, sizeof req);
    strncpy(req.message, text, sizeof req.message - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}
#else
static void notify(const char *text) {
    printf("[notify] %s\n", text);
}
#endif

int main(int argc, char **argv) {
    int port = 0;
    int check = 0;
    int once = 0;
    setvbuf(stdout, NULL, _IONBF, 0);

    const char *env_port = getenv("GSYNC_UI_PORT");
    if (env_port && env_port[0]) {
        port = atoi(env_port);
    }
    if (port <= 0) {
        port = 47120;
    }

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--check") == 0) {
            check = 1;
        } else if (strcmp(argv[i], "--once") == 0) {
            once = 1;
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        }
    }

    static gs_ctx_t ctx;
    gs_ctx_init(&ctx);

    printf("Gsync PS5 payload 0.2.0\n");
    printf("数据目录: %s\n", ctx.cfg.data_dir);
    printf("配置文件: %s\n", ctx.config_path);
    printf("游戏数量: %d\n", ctx.cfg.game_count);
    printf("同步监听: %s\n", ctx.cfg.listen);
    fflush(stdout);

    if (check) {
        sb_t out;
        sb_init(&out);
        gs_api_state_json(&ctx, &out);
        printf("%s\n", out.buf ? out.buf : "{}");
        sb_free(&out);
        return 0;
    }

    if (once) {
        return gs_sync_run_once(&ctx) == 0 ? 0 : 1;
    }

    notify("Gsync 存档同步服务已启动");

    gs_sync_start_server(&ctx);
    gs_discover_start(&ctx);
    gs_sync_start_periodic(&ctx, 30);

    gs_http_run(port, gs_api_handle, &ctx);
    return 0;
}
