/* 通用工具：目录、文件、十六进制、时间 */
#ifndef GSYNC_UTIL_H
#define GSYNC_UTIL_H

#include <stddef.h>
#include <stdint.h>

int gs_mkdir_p(const char *path);
int gs_rmtree(const char *path);
int gs_is_dir(const char *path);
int gs_file_exists(const char *path);

/* 读取整个文件，返回 malloc 的缓冲区（末尾补 0），失败返回 NULL */
char *gs_read_file(const char *path, size_t *len_out);
/* 先写 path.tmp 再 rename，保证写入要么完整要么不存在 */
int gs_write_file_atomic(const char *path, const void *data, size_t len);

uint64_t gs_now(void);

/* 与 Rust 端 safe_name 相同的目录名收敛规则 */
void gs_safe_name(const char *in, char *out, size_t outsz);

int gs_hex_encode(const uint8_t *in, size_t n, char *out, size_t outsz);
/* 返回解码字节数，失败返回 -1 */
int gs_hex_decode(const char *in, size_t in_len, uint8_t *out, size_t outsz);

void gs_join_path(char *out, size_t outsz, const char *a, const char *b);
/* 从 "host:port" 中取端口，失败返回 0 */
int gs_listen_port(const char *listen);

/* 以 512KB 栈启动可分离线程；PS5 默认线程栈较小，避免大结构体把栈撑爆 */
int gs_thread_start(void *(*fn)(void *), void *arg);

#endif
