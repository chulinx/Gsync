/* 基于 jsmn 的只读 JSON 树访问辅助 */
#ifndef GSYNC_JSONX_H
#define GSYNC_JSONX_H

#include <stddef.h>
#include <stdint.h>

/* 每个编译单元各自内联一份 jsmn，避免多个 .c 链接时符号重复 */
#define JSMN_STATIC
#include "jsmn.h"

/* 解析成功返回 0；tokens 由 malloc 分配，需 gs_json_free */
int gs_json_parse(const char *json, jsmntok_t **tokens, int *count);
void gs_json_free(jsmntok_t *tokens);

/* 跳过 tok 及其子树，返回下一个 token 下标 */
int gs_js_skip(const jsmntok_t *t, int i);
/* 对象里按 key 找值 token，找不到返回 -1 */
int gs_js_obj_get(const char *json, const jsmntok_t *t, int obj, const char *key);
int gs_js_arr_len(const jsmntok_t *t, int arr);
int gs_js_arr_at(const jsmntok_t *t, int arr, int idx);

int gs_js_eq(const char *json, const jsmntok_t *t, const char *s);
int gs_js_str(const char *json, const jsmntok_t *t, char *out, size_t outsz);
int gs_js_u64(const char *json, const jsmntok_t *t, uint64_t *out);
int gs_js_bool(const char *json, const jsmntok_t *t, int defval);

#endif
