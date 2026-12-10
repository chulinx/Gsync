/* 运行上下文：配置 + 互斥锁 + CAS + 同步状态 */
#ifndef GSYNC_CTX_H
#define GSYNC_CTX_H

#include <pthread.h>

#include "cas.h"
#include "config.h"

typedef struct {
    gs_config_t cfg;
    pthread_mutex_t lock;
    volatile int syncing;
    gs_cas_t cas;
    char config_path[700];
} gs_ctx_t;

void gs_ctx_init(gs_ctx_t *ctx);
void gs_ctx_snapshot(gs_ctx_t *ctx, gs_config_t *out);
/* 尝试进入同步；已在同步中返回 0 */
int gs_ctx_begin_sync(gs_ctx_t *ctx);
void gs_ctx_end_sync(gs_ctx_t *ctx);

#endif
