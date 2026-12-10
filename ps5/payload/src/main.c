/*
 * Gsync PS5 payload 入口。
 *
 * 当前阶段：启动 HTTP 服务（默认 47120），在手机/电脑浏览器里使用与
 * macOS / Android 相同的配置页；配置文件与状态保存在 /data/gsync。
 * 同步协议（BLAKE3 分块、版本向量、TCP 47110）在后续阶段接入。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"
#include "config.h"
#include "httpd.h"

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
    int port = 47120;
    int check = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--check") == 0) {
            check = 1;
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        }
    }

    gs_config_t cfg;
    gs_config_init(&cfg);
    gs_config_load(&cfg);

    printf("Gsync PS5 payload 0.1.0\n");
    printf("数据目录: %s\n", cfg.data_dir);
    printf("配置文件: %s\n", gs_config_path(&cfg));
    printf("游戏数量: %d\n", cfg.game_count);
    fflush(stdout);

    if (check) {
        sb_t out;
        sb_init(&out);
        gs_api_state_json(&cfg, &out);
        printf("%s\n", out.buf ? out.buf : "{}");
        sb_free(&out);
        return 0;
    }

    notify("Gsync 存档同步服务已启动");
    gs_http_run(port, gs_api_handle, &cfg);
    return 0;
}
