/* 局域网设备发现：UDP 广播 + 定向广播 + /24 单播扫描 */
#ifndef GSYNC_DISCOVER_H
#define GSYNC_DISCOVER_H

#include "ctx.h"

#define GS_DISCOVERY_PORT 47111

/* 启动广播与监听后台线程 */
void gs_discover_start(gs_ctx_t *ctx);

#endif
