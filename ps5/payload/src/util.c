#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

int gs_mkdir_p(const char *path) {
    if (!path || !path[0]) {
        return -1;
    }
    char buf[2048];
    size_t n = strlen(path);
    if (n >= sizeof buf) {
        return -1;
    }
    memcpy(buf, path, n + 1);
    while (n > 1 && buf[n - 1] == '/') {
        buf[--n] = '\0';
    }
    for (size_t i = 1; i < n; i++) {
        if (buf[i] != '/') {
            continue;
        }
        buf[i] = '\0';
        if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
            return -1;
        }
        buf[i] = '/';
    }
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
        return -1;
    }
    struct stat st;
    if (stat(buf, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return -1;
    }
    return 0;
}

int gs_rmtree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) {
        return 0;
    }
    if (!S_ISDIR(st.st_mode)) {
        return unlink(path) == 0 ? 0 : -1;
    }
    DIR *d = opendir(path);
    if (!d) {
        return -1;
    }
    struct dirent *ent;
    int rc = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char child[2048];
        if (snprintf(child, sizeof child, "%s/%s", path, ent->d_name) >= (int)sizeof child) {
            rc = -1;
            continue;
        }
        if (gs_rmtree(child) != 0) {
            rc = -1;
        }
    }
    closedir(d);
    if (rmdir(path) != 0) {
        rc = -1;
    }
    return rc;
}

int gs_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int gs_file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

char *gs_read_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[got] = '\0';
    if (len_out) {
        *len_out = got;
    }
    return buf;
}

int gs_write_file_atomic(const char *path, const void *data, size_t len) {
    char tmp[2048];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        return -1;
    }
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        return -1;
    }
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        unlink(tmp);
        return -1;
    }
    if (fclose(f) != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

uint64_t gs_now(void) {
    time_t t = time(NULL);
    return t > 0 ? (uint64_t)t : 0;
}

void gs_safe_name(const char *in, char *out, size_t outsz) {
    size_t j = 0;
    if (outsz == 0) {
        return;
    }
    for (const char *p = in ? in : ""; *p && j + 1 < outsz; p++) {
        unsigned char c = (unsigned char)*p;
        int keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        out[j++] = keep ? (char)c : '_';
    }
    out[j] = '\0';
}

int gs_hex_encode(const uint8_t *in, size_t n, char *out, size_t outsz) {
    static const char HEX[] = "0123456789abcdef";
    if (outsz < n * 2 + 1 || !out) {
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = HEX[in[i] >> 4];
        out[i * 2 + 1] = HEX[in[i] & 0x0f];
    }
    out[n * 2] = '\0';
    return 0;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int gs_hex_decode(const char *in, size_t in_len, uint8_t *out, size_t outsz) {
    if (!in || in_len % 2 != 0 || outsz < in_len / 2) {
        return -1;
    }
    for (size_t i = 0; i < in_len / 2; i++) {
        int hi = hex_val(in[i * 2]);
        int lo = hex_val(in[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return -1;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(in_len / 2);
}

void gs_join_path(char *out, size_t outsz, const char *a, const char *b) {
    size_t n = strlen(a);
    if (n > 0 && a[n - 1] == '/') {
        snprintf(out, outsz, "%s%s", a, b);
    } else {
        snprintf(out, outsz, "%s/%s", a, b);
    }
}

int gs_listen_port(const char *listen) {
    if (!listen) {
        return 0;
    }
    const char *colon = strrchr(listen, ':');
    if (!colon || !colon[1]) {
        return 0;
    }
    int port = atoi(colon + 1);
    return port > 0 && port <= 65535 ? port : 0;
}

int gs_thread_start(void *(*fn)(void *), void *arg) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    // PS5 默认线程栈偏小（约 64KB），显式给到 512KB 以容纳配置快照等结构。
    pthread_attr_setstacksize(&attr, 512 * 1024);
    pthread_t th;
    int rc = pthread_create(&th, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    if (rc == 0) {
        pthread_detach(th);
    }
    return rc;
}
