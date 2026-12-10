/* BLAKE3 封装与内容寻址键格式 */
#ifndef GSYNC_HASH_H
#define GSYNC_HASH_H

#include <stddef.h>
#include <stdint.h>

#define GS_KEY_LEN 72 /* "blake3:" + 64 hex + '\0' */

void gs_blake3(const void *data, size_t len, uint8_t out[32]);
void gs_key_from_raw(const uint8_t raw[32], char out[GS_KEY_LEN]);
/* 解析 "blake3:<hex>" 或裸 hex，成功返回 0 */
int gs_key_raw(const char *key, uint8_t out[32]);
/* 取键的十六进制部分，成功返回 0 */
int gs_key_hex(const char *key, char out[65]);

#endif
