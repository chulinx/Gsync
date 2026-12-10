/* 内容寻址存储：objects/ab/<hex>，键形如 blake3:<hex> */
#ifndef GSYNC_CAS_H
#define GSYNC_CAS_H

#include <stddef.h>
#include <stdint.h>

#include "hash.h"

typedef struct {
    char root[600];
} gs_cas_t;

void gs_cas_init(gs_cas_t *cas, const char *state_dir);
int gs_cas_has(const gs_cas_t *cas, const char *key);
/* 计算哈希并写入，返回内容键 */
int gs_cas_put(gs_cas_t *cas, const uint8_t *data, size_t len, char key_out[GS_KEY_LEN]);
int gs_cas_put_raw(gs_cas_t *cas, const char *key, const uint8_t *data, size_t len);
/* 读取并校验哈希；返回 malloc 缓冲区，失败 NULL */
uint8_t *gs_cas_get(const gs_cas_t *cas, const char *key, size_t *len_out);

#endif
