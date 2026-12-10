#include "chunker.h"

#include <string.h>

#include "blake3.h"

#define MASK_BITS 16u

static uint64_t g_gear[256];
static int g_ready;

void gs_chunker_init(void) {
    if (g_ready) {
        return;
    }
    /* gear[i] = u64le(BLAKE3("gsync-fastcdc-v1" || [i])[0..8]) */
    for (int i = 0; i < 256; i++) {
        blake3_hasher h;
        blake3_hasher_init(&h);
        blake3_hasher_update(&h, "gsync-fastcdc-v1", 16);
        uint8_t seed = (uint8_t)i;
        blake3_hasher_update(&h, &seed, 1);
        uint8_t digest[32];
        blake3_hasher_finalize(&h, digest, 32);
        uint64_t v = 0;
        for (int k = 0; k < 8; k++) {
            v |= (uint64_t)digest[k] << (8 * k);
        }
        g_gear[i] = v;
    }
    g_ready = 1;
}

int gs_chunk_data(const uint8_t *data, size_t len, gs_chunk_cb cb, void *ud) {
    if (!g_ready) {
        gs_chunker_init();
    }
    const uint64_t mask = (1ull << MASK_BITS) - 1;
    size_t start = 0;
    uint64_t h = 0;

    for (size_t i = 0; i < len; i++) {
        if (i - start >= GS_CHUNK_MAX) {
            if (cb(data + start, i - start, ud) != 0) {
                return -1;
            }
            start = i;
            h = 0;
            continue;
        }
        h = (h << 1) + g_gear[data[i]];
        if (i + 1 - start >= GS_CHUNK_MIN && (h & mask) == 0) {
            if (cb(data + start, i + 1 - start, ud) != 0) {
                return -1;
            }
            start = i + 1;
            h = 0;
        }
    }
    if (start < len) {
        if (cb(data + start, len - start, ud) != 0) {
            return -1;
        }
    }
    return 0;
}
