/* 版本向量与清单：生成、校验、应用，格式与 Rust 端一致 */
#ifndef GSYNC_MANIFEST_H
#define GSYNC_MANIFEST_H

#include <stddef.h>
#include <stdint.h>

#include "cas.h"
#include "json.h"

#define GS_MAX_VV 128

typedef struct {
    char key[65];
    uint64_t val;
} gs_vv_entry_t;

typedef struct {
    gs_vv_entry_t e[GS_MAX_VV];
    int n;
} gs_vv_t;

void gs_vv_init(gs_vv_t *vv);
uint64_t gs_vv_get(const gs_vv_t *vv, const char *key);
void gs_vv_set(gs_vv_t *vv, const char *key, uint64_t val);
void gs_vv_merge(gs_vv_t *dst, const gs_vv_t *src);
int gs_vv_equal(const gs_vv_t *a, const gs_vv_t *b);
void gs_vv_json(const gs_vv_t *vv, sb_t *out);

enum {
    GS_REL_EQUAL = 0,
    GS_REL_DOMINATES = 1,
    GS_REL_DOMINATED = 2,
    GS_REL_CONCURRENT = 3,
};
int gs_vv_relate(const gs_vv_t *a, const gs_vv_t *b);

typedef struct {
    char p[1024];
    uint64_t s;
    char (*c)[GS_KEY_LEN];
    int nc;
} gs_entry_t;

typedef struct {
    char game[65];
    char root[GS_KEY_LEN];
    gs_vv_t vv;
    gs_entry_t *entries;
    int n;
} gs_manifest_t;

/* 扫描路径并写入 CAS，返回排序后的条目与 root */
int gs_manifest_build(const char *path, gs_cas_t *cas, gs_entry_t **entries_out,
                      int *n_out, char root_out[GS_KEY_LEN]);
int gs_manifest_root(const gs_entry_t *entries, int n, char out[GS_KEY_LEN]);

void gs_entries_free(gs_entry_t *entries, int n);
void gs_manifest_free(gs_manifest_t *m);

void gs_manifest_to_json(const gs_manifest_t *m, sb_t *out);
int gs_manifest_from_json(const char *json, gs_manifest_t *out);

/* 从 CAS 还原到 dest（先写 staging 再原子替换） */
int gs_manifest_apply(const gs_manifest_t *m, gs_cas_t *cas, const char *dest,
                      const char *game);

#endif
