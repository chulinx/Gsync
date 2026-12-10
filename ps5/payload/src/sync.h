/* 同步协议：TCP 监听/拉取、周期同步 */
#ifndef GSYNC_SYNC_H
#define GSYNC_SYNC_H

#include "ctx.h"

#define GS_SYNC_PORT 47110

/* 执行一轮：应用人工选择 -> 提交本地 -> 连接所有对端拉取 */
int gs_sync_run_once(gs_ctx_t *ctx);
/* 后台线程执行一轮（已在同步中则直接返回） */
void gs_sync_spawn(gs_ctx_t *ctx);
/* 启动 TCP 监听线程 */
void gs_sync_start_server(gs_ctx_t *ctx);
/* 启动周期同步线程 */
void gs_sync_start_periodic(gs_ctx_t *ctx, int interval_secs);

#endif
