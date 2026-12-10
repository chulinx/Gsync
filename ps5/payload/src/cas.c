#include "cas.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

void gs_cas_init(gs_cas_t *cas, const char *state_dir) {
    snprintf(cas->root, sizeof cas->root, "%s/objects", state_dir);
}

static int cas_path(const gs_cas_t *cas, const char *key, char *out, size_t outsz) {
    char hex[65];
    if (gs_key_hex(key, hex) != 0) {
        return -1;
    }
    if (snprintf(out, outsz, "%s/%c%c/%s", cas->root, hex[0], hex[1], hex) >= (int)outsz) {
        return -1;
    }
    return 0;
}

int gs_cas_has(const gs_cas_t *cas, const char *key) {
    char path[1024];
    if (cas_path(cas, key, path, sizeof path) != 0) {
        return 0;
    }
    return gs_file_exists(path);
}

int gs_cas_put_raw(gs_cas_t *cas, const char *key, const uint8_t *data, size_t len) {
    char path[1024];
    if (cas_path(cas, key, path, sizeof path) != 0) {
        return -1;
    }
    if (gs_file_exists(path)) {
        return 0;
    }
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (!slash) {
        return -1;
    }
    *slash = '\0';
    if (gs_mkdir_p(dir) != 0) {
        return -1;
    }
    return gs_write_file_atomic(path, data, len);
}

int gs_cas_put(gs_cas_t *cas, const uint8_t *data, size_t len, char key_out[GS_KEY_LEN]) {
    uint8_t raw[32];
    gs_blake3(data, len, raw);
    gs_key_from_raw(raw, key_out);
    return gs_cas_put_raw(cas, key_out, data, len);
}

uint8_t *gs_cas_get(const gs_cas_t *cas, const char *key, size_t *len_out) {
    char path[1024];
    if (cas_path(cas, key, path, sizeof path) != 0) {
        return NULL;
    }
    size_t len = 0;
    uint8_t *data = (uint8_t *)gs_read_file(path, &len);
    if (!data) {
        return NULL;
    }
    uint8_t raw[32];
    if (gs_key_raw(key, raw) != 0) {
        free(data);
        return NULL;
    }
    uint8_t want[32];
    gs_blake3(data, len, want);
    if (memcmp(raw, want, 32) != 0) {
        free(data);
        return NULL;
    }
    if (len_out) {
        *len_out = len;
    }
    return data;
}
