#include "hash.h"

#include <string.h>

#include "blake3.h"
#include "util.h"

void gs_blake3(const void *data, size_t len, uint8_t out[32]) {
    blake3_hasher h;
    blake3_hasher_init(&h);
    if (len > 0) {
        blake3_hasher_update(&h, data, len);
    }
    blake3_hasher_finalize(&h, out, 32);
}

void gs_key_from_raw(const uint8_t raw[32], char out[GS_KEY_LEN]) {
    memcpy(out, "blake3:", 7);
    gs_hex_encode(raw, 32, out + 7, GS_KEY_LEN - 7);
}

int gs_key_hex(const char *key, char out[65]) {
    const char *hex = key;
    if (strncmp(key, "blake3:", 7) == 0) {
        hex = key + 7;
    }
    size_t n = strlen(hex);
    if (n != 64) {
        return -1;
    }
    memcpy(out, hex, 65);
    return 0;
}

int gs_key_raw(const char *key, uint8_t out[32]) {
    char hex[65];
    if (gs_key_hex(key, hex) != 0) {
        return -1;
    }
    if (gs_hex_decode(hex, 64, out, 32) != 32) {
        return -1;
    }
    return 0;
}
