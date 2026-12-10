/* 状态文件：版本记录、清单、冲突、人工选择、远程存档提示 */
#ifndef GSYNC_STORE_H
#define GSYNC_STORE_H

#include <stdint.h>

#include "config.h"
#include "json.h"
#include "manifest.h"

typedef struct {
    char root[GS_KEY_LEN];
    gs_vv_t vv;
    uint64_t ts;
    char device[65];
} gs_version_t;

typedef struct {
    gs_vv_t vv;
    gs_version_t *versions;
    int n;
} gs_versions_t;

void gs_versions_init(gs_versions_t *v);
void gs_versions_free(gs_versions_t *v);
int gs_versions_load(const char *state, const char *game, gs_versions_t *out);
int gs_versions_save(const char *state, const char *game, const gs_versions_t *v);
/* 追加一条版本记录，按 retain 裁剪旧记录 */
void gs_versions_append(gs_versions_t *v, const char *root, const gs_vv_t *vv,
                        uint64_t ts, const char *device, int retain);

int gs_store_manifest_save(const char *state, const gs_manifest_t *m);
int gs_store_manifest_load(const char *state, const char *game, const char *root,
                           gs_manifest_t *out);

typedef struct {
    char device[65];
    char label[129];
    char addr[64];
    char root[GS_KEY_LEN];
    gs_vv_t vv;
    uint64_t ts;
    uint64_t files;
    uint64_t bytes;
    uint64_t added;
    uint64_t removed;
    uint64_t changed;
} gs_candidate_t;

typedef struct {
    char game[65];
    uint64_t detected_at;
    gs_candidate_t *c;
    int n;
} gs_conflict_t;

int gs_conflict_load(const char *state, const char *game, gs_conflict_t *out);
int gs_conflict_save(const char *state, const gs_conflict_t *c);
void gs_conflict_free(gs_conflict_t *c);
void gs_conflict_json(const gs_conflict_t *c, sb_t *out);

typedef struct {
    char game[65];
    char choose[65];
    char root[GS_KEY_LEN];
    gs_vv_t vv;
    uint64_t decided_at;
} gs_resolution_t;

int gs_resolution_load(const char *state, const char *game, gs_resolution_t *out);
int gs_resolution_save(const char *state, const gs_resolution_t *r);
void gs_resolution_clear(const char *state, const char *game);
void gs_conflict_clear(const char *state, const char *game);

int gs_tips_record(const char *state, const char *id, const char *name, const char *peer,
                   uint64_t ts);
void gs_tips_json(const char *state, const gs_config_t *cfg, sb_t *out);

#endif
