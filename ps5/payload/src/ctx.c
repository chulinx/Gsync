#include "ctx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chunker.h"
#include "util.h"

void gs_ctx_init(gs_ctx_t *ctx) {
    memset(ctx, 0, sizeof *ctx);
    pthread_mutex_init(&ctx->lock, NULL);

    gs_config_init(&ctx->cfg);
    gs_config_load(&ctx->cfg);

    int changed = 0;
    const char *port = getenv("GSYNC_SYNC_PORT");
    if (port && port[0]) {
        snprintf(ctx->cfg.listen, sizeof ctx->cfg.listen, "0.0.0.0:%s", port);
    } else if (!ctx->cfg.listen[0]) {
        snprintf(ctx->cfg.listen, sizeof ctx->cfg.listen, "0.0.0.0:47110");
        changed = 1;
    }

    snprintf(ctx->config_path, sizeof ctx->config_path, "%s", gs_config_path(&ctx->cfg));

    if (gs_mkdir_p(ctx->cfg.state_dir) != 0) {
        printf("创建状态目录失败: %s\n", ctx->cfg.state_dir);
    }
    gs_cas_init(&ctx->cas, ctx->cfg.state_dir);
    gs_chunker_init();

    if (changed) {
        gs_config_save(&ctx->cfg);
    }
}

void gs_ctx_snapshot(gs_ctx_t *ctx, gs_config_t *out) {
    pthread_mutex_lock(&ctx->lock);
    *out = ctx->cfg;
    pthread_mutex_unlock(&ctx->lock);
}

gs_config_t *gs_ctx_snapshot_alloc(gs_ctx_t *ctx) {
    gs_config_t *out = malloc(sizeof *out);
    if (!out) {
        return NULL;
    }
    gs_ctx_snapshot(ctx, out);
    return out;
}

int gs_ctx_begin_sync(gs_ctx_t *ctx) {
    int ok = 0;
    pthread_mutex_lock(&ctx->lock);
    if (!ctx->syncing) {
        ctx->syncing = 1;
        ok = 1;
    }
    pthread_mutex_unlock(&ctx->lock);
    return ok;
}

void gs_ctx_end_sync(gs_ctx_t *ctx) {
    pthread_mutex_lock(&ctx->lock);
    ctx->syncing = 0;
    pthread_mutex_unlock(&ctx->lock);
}
