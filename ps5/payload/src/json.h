/* 极简 JSON：字符串缓冲 + 扁平字段读取（请求体都是扁平对象） */
#ifndef GSYNC_JSON_H
#define GSYNC_JSON_H

#include <stddef.h>

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} sb_t;

void sb_init(sb_t *sb);
void sb_free(sb_t *sb);
void sb_append_n(sb_t *sb, const char *text, size_t n);
void sb_append(sb_t *sb, const char *text);
void sb_printf(sb_t *sb, const char *fmt, ...);
/* 输出带转义的 JSON 字符串 */
void sb_json_str(sb_t *sb, const char *s);

/* 从扁平 JSON 对象里读取字符串字段，成功返回 1 */
int json_get_str(const char *doc, const char *key, char *out, size_t outsz);
/* 读取布尔字段，缺省返回 defval */
int json_get_bool(const char *doc, const char *key, int defval);

#endif
