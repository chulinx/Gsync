/* 极简 HTTP 服务器：只处理短连接、单线程、请求体上限 1MB */
#ifndef GSYNC_HTTPD_H
#define GSYNC_HTTPD_H

#include <stddef.h>

#include "json.h"

typedef struct {
    char method[8];
    char path[256];
    const char *body;
    size_t body_len;
} gs_req_t;

typedef struct {
    int code;
    char ctype[64];
    sb_t body;
} gs_resp_t;

typedef void (*gs_handler_t)(const gs_req_t *req, gs_resp_t *resp, void *ud);

/* 阻塞运行；监听失败返回 -1，正常情况不会返回 */
int gs_http_run(int port, gs_handler_t handler, void *ud);

#endif
