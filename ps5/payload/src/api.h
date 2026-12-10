#ifndef GSYNC_API_H
#define GSYNC_API_H

#include "ctx.h"
#include "httpd.h"

/* HTTP 路由入口 */
void gs_api_handle(const gs_req_t *req, gs_resp_t *resp, void *ud);

/* 生成 /api/state 的 JSON，供 HTTP 与 --check 自检共用 */
void gs_api_state_json(gs_ctx_t *ctx, sb_t *out);

#endif
