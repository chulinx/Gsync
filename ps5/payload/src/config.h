/* Gsync PS5 payload 的配置模型：设备信息、游戏列表、手动设备 */
#ifndef GSYNC_CONFIG_H
#define GSYNC_CONFIG_H

#include <stddef.h>

#define GS_MAX_GAMES 64
#define GS_MAX_PEERS 32

typedef struct {
    char id[65];
    char name[129];
    char path[1024];
    int enabled;
} gs_game_t;

typedef struct {
    char id[65];
    char label[65];
    char platform[17];
    char addr[64];
    int auto_add;
} gs_peer_t;

typedef struct {
    char id[33];
    char label[65];
    char listen[64];
    int paused;
    gs_game_t games[GS_MAX_GAMES];
    int game_count;
    gs_peer_t peers[GS_MAX_PEERS];
    int peer_count;
    char ignored[32][65];
    int ignored_count;
    char data_dir[512];
    char state_dir[600];
} gs_config_t;

void gs_config_init(gs_config_t *cfg);
int gs_config_load(gs_config_t *cfg);
int gs_config_save(const gs_config_t *cfg);
const char *gs_config_path(const gs_config_t *cfg);

gs_game_t *gs_config_find_game(gs_config_t *cfg, const char *id);
int gs_game_upsert(gs_config_t *cfg, const char *id, const char *name, const char *path);
int gs_game_remove(gs_config_t *cfg, const char *id);
int gs_peer_add(gs_config_t *cfg, const char *label, const char *addr);
int gs_peer_remove(gs_config_t *cfg, const char *addr);

#endif
