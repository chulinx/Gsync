/*
 * Gsync PS5 payload 入口。
 *
 * 启动顺序：加载配置 -> 同步 TCP 监听 -> 局域网发现 -> 周期同步 ->
 * 配置页 HTTP 服务（默认 47120）。配置文件与状态保存在 /data/gsync。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "api.h"
#include "config.h"
#include "ctx.h"
#include "discover.h"
#include "httpd.h"
#include "sync.h"
#include "util.h"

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

typedef struct {
    int port;
    gs_ctx_t *ctx;
} http_arg_t;

static void *http_thread(void *arg) {
    http_arg_t *a = (http_arg_t *)arg;
    if (gs_http_run(a->port, gs_api_handle, a->ctx) != 0) {
        printf("配置页启动失败，端口 %d；同步服务继续运行\n", a->port);
        fflush(stdout);
        notify("Gsync 配置页启动失败，同步服务仍在运行");
    }
    return NULL;
}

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

#ifdef GSYNC_PS5
    // PS5 上没有可见的控制台，日志落到数据目录便于排查启动问题。
    if (!check && !once) {
        char log_path[600];
        snprintf(log_path, sizeof log_path, "%s/gsync.log", ctx.cfg.data_dir);
        if (freopen(log_path, "a", stdout) != NULL) {
            setvbuf(stdout, NULL, _IONBF, 0);
        }
        if (freopen(log_path, "a", stderr) != NULL) {
            setvbuf(stderr, NULL, _IONBF, 0);
        }
    }
#endif

    printf("Gsync PS5 payload 0.3.0\n");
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

    // 配置页放到独立的 512KB 栈线程里，避免 payload 主线程栈较小导致 API 处理崩溃。
    static http_arg_t http_arg;
    http_arg.port = port;
    http_arg.ctx = &ctx;
    if (gs_thread_start(http_thread, &http_arg) != 0) {
        printf("配置页线程启动失败；同步服务继续运行\n");
        notify("Gsync 配置页线程启动失败，同步服务仍在运行");
    }

    // payload 不能返回，否则管理器会认为进程结束。
    for (;;) {
        sleep(3600);
    }
    return 0;
}
