/* 与 Rust crates/core/src/chunker.rs 完全一致的 FastCDC 分块 */
#ifndef GSYNC_CHUNKER_H
#define GSYNC_CHUNKER_H

#include <stddef.h>
#include <stdint.h>

#define GS_CHUNK_MIN (16 * 1024)
#define GS_CHUNK_MAX (256 * 1024)

typedef int (*gs_chunk_cb)(const uint8_t *data, size_t len, void *ud);

/* 首次使用前调用；重复调用安全 */
void gs_chunker_init(void);
/* 逐块回调，回调返回非 0 时中止并返回 -1 */
int gs_chunk_data(const uint8_t *data, size_t len, gs_chunk_cb cb, void *ud);

#endif
