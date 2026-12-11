#include "discover.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "util.h"

static const uint8_t MAGIC[7] = {'G', 'S', 'Y', 'N', 'C', '1', '\0'};

static int discovery_port(void) {
    const char *env = getenv("GSYNC_DISCOVER_PORT");
    if (env && env[0]) {
        int p = atoi(env);
        if (p > 0 && p <= 65535) {
            return p;
        }
    }
    return GS_DISCOVERY_PORT;
}

static size_t make_packet(char *out, size_t outsz, const char *device, int port,
                          const char *label, const char *platform) {
    if (outsz < 28) {
        return 0;
    }
    memcpy(out, MAGIC, 7);
    memset(out + 7, '?', 16);
    size_t devlen = strlen(device);
    if (devlen > 16) {
        devlen = 16;
    }
    memcpy(out + 7, device, devlen);
    int i = 23;
    out[i++] = 1; /* proto */
    out[i++] = (char)(port & 0xff);
    out[i++] = (char)((port >> 8) & 0xff);
    out[i++] = (char)((port >> 16) & 0xff);
    out[i++] = (char)((port >> 24) & 0xff);
    size_t lb = strlen(label);
    if (lb > 48) {
        lb = 48;
    }
    out[i++] = (char)lb;
    memcpy(out + i, label, lb);
    i += (int)lb;
    size_t pb = strlen(platform);
    if (pb > 16) {
        pb = 16;
    }
    out[i++] = (char)pb;
    memcpy(out + i, platform, pb);
    i += (int)pb;
    return (size_t)i;
}

static int parse_packet(const char *buf, size_t len, char *device, size_t devsz, int *port,
                        char *label, size_t labelsz, char *platform, size_t platformsz) {
    if (len < 28 || memcmp(buf, MAGIC, 7) != 0 || (uint8_t)buf[23] != 1) {
        return 0;
    }
    size_t n = 0;
    while (n < 16 && buf[7 + n] != '?' && n + 1 < devsz) {
        device[n] = buf[7 + n];
        n++;
    }
    device[n] = '\0';
    int p = (uint8_t)buf[24] | ((uint8_t)buf[25] << 8) |
            ((uint8_t)buf[26] << 16) | ((uint8_t)buf[27] << 24);
    if (n == 0 || p <= 0 || p > 65535) {
        return 0;
    }
    *port = p;

    label[0] = '\0';
    platform[0] = '\0';
    size_t i = 28;
    for (int slot = 0; slot < 2; slot++) {
        if (i >= len) {
            break;
        }
        size_t slen = (uint8_t)buf[i++];
        size_t max = slot == 0 ? 48 : 16;
        if (slen > max || i + slen > len) {
            break;
        }
        char *dst = slot == 0 ? label : platform;
        size_t dstsz = slot == 0 ? labelsz : platformsz;
        size_t copy = slen < dstsz - 1 ? slen : dstsz - 1;
        memcpy(dst, buf + i, copy);
        dst[copy] = '\0';
        i += slen;
    }
    return 1;
}

typedef struct {
    struct in_addr ip;
    struct in_addr mask;
} v4_if_t;

static int local_v4(v4_if_t *out, int max) {
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) != 0) {
        return 0;
    }
    int n = 0;
    for (struct ifaddrs *it = ifs; it && n < max; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        if (!(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) {
            continue;
        }
        struct sockaddr_in *sin = (struct sockaddr_in *)it->ifa_addr;
        if (sin->sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
            continue;
        }
        out[n].ip = sin->sin_addr;
        out[n].mask.s_addr = 0;
        if (it->ifa_netmask && it->ifa_netmask->sa_family == AF_INET) {
            out[n].mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr;
        }
        n++;
    }
    freeifaddrs(ifs);
    return n;
}

static int send_to(int sock, const char *pkt, size_t len, struct in_addr ip, int port) {
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_addr = ip;
    dst.sin_port = htons((unsigned short)port);
    return sendto(sock, pkt, len, 0, (struct sockaddr *)&dst, sizeof dst) == (ssize_t)len ? 0
                                                                                          : -1;
}

static void send_broadcasts(int sock, const char *pkt, size_t len, int port) {
    struct in_addr all;
    all.s_addr = htonl(INADDR_BROADCAST);
    send_to(sock, pkt, len, all, port);
    struct in_addr lo;
    lo.s_addr = htonl(INADDR_LOOPBACK);
    send_to(sock, pkt, len, lo, port);

    v4_if_t ifs[16];
    int n = local_v4(ifs, 16);
    for (int i = 0; i < n; i++) {
        uint32_t ip = ntohl(ifs[i].ip.s_addr);
        uint32_t mask = ntohl(ifs[i].mask.s_addr);
        uint32_t bc = ip | ~mask;
        if (bc == 0xffffffffu) {
            continue;
        }
        struct in_addr dst;
        dst.s_addr = htonl(bc);
        send_to(sock, pkt, len, dst, port);
    }
}

static void sweep_subnets(int sock, const char *pkt, size_t len, int port) {
    v4_if_t ifs[16];
    int n = local_v4(ifs, 16);
    for (int i = 0; i < n; i++) {
        if (ntohl(ifs[i].mask.s_addr) != 0xffffff00u) {
            continue;
        }
        uint32_t base = ntohl(ifs[i].ip.s_addr) & 0xffffff00u;
        for (uint32_t h = 1; h <= 254; h++) {
            uint32_t host = base | h;
            if (host == ntohl(ifs[i].ip.s_addr)) {
                continue;
            }
            struct in_addr dst;
            dst.s_addr = htonl(host);
            send_to(sock, pkt, len, dst, port);
        }
    }
}

static void *announce_thread(void *arg) {
    gs_ctx_t *ctx = (gs_ctx_t *)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        printf("发现广播初始化失败\n");
        return NULL;
    }
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    int port = discovery_port();
    uint64_t round = 0;
    for (;;) {
        gs_config_t *cfg = gs_ctx_snapshot_alloc(ctx);
        if (!cfg) {
            sleep(5);
            continue;
        }
        int sync_port = gs_listen_port(cfg->listen);
        if (sync_port > 0) {
            char pkt[128];
            size_t len = make_packet(pkt, sizeof pkt, cfg->id, sync_port, cfg->label, "ps5");
            if (len > 0) {
                send_broadcasts(sock, pkt, len, port);
                if (round % 2 == 1) {
                    sweep_subnets(sock, pkt, len, port);
                }
            }
        }
        free(cfg);
        round++;
        sleep(5);
    }
    return NULL;
}

static int peer_changed(gs_ctx_t *ctx, const char *device, const char *addr,
                        const char *label, const char *platform) {
    int changed = 0;
    pthread_mutex_lock(&ctx->lock);
    gs_peer_t *found = NULL;
    for (int i = 0; i < ctx->cfg.peer_count; i++) {
        gs_peer_t *p = &ctx->cfg.peers[i];
        if ((p->id[0] && strcmp(p->id, device) == 0) || strcmp(p->addr, addr) == 0) {
            found = p;
            break;
        }
    }
    if (found) {
        if (found->auto_add) {
            if (label[0] && strcmp(found->label, label) != 0) {
                snprintf(found->label, sizeof found->label, "%s", label);
                changed = 1;
            }
            if (platform[0] && strcmp(found->platform, platform) != 0) {
                snprintf(found->platform, sizeof found->platform, "%s", platform);
                changed = 1;
            }
        } else {
            if (!found->label[0] && label[0]) {
                snprintf(found->label, sizeof found->label, "%s", label);
                changed = 1;
            }
            if (!found->platform[0] && platform[0]) {
                snprintf(found->platform, sizeof found->platform, "%s", platform);
                changed = 1;
            }
        }
        if (!found->id[0] && device[0]) {
            snprintf(found->id, sizeof found->id, "%s", device);
            changed = 1;
        }
    } else if (ctx->cfg.peer_count < GS_MAX_PEERS) {
        gs_peer_t *p = &ctx->cfg.peers[ctx->cfg.peer_count++];
        memset(p, 0, sizeof *p);
        snprintf(p->id, sizeof p->id, "%s", device);
        snprintf(p->label, sizeof p->label, "%s", label);
        snprintf(p->platform, sizeof p->platform, "%s", platform);
        snprintf(p->addr, sizeof p->addr, "%s", addr);
        p->auto_add = 1;
        changed = 1;
        printf("自动发现设备 %s (%s) @ %s\n", device, label, addr);
    }
    if (changed) {
        gs_config_save(&ctx->cfg);
    }
    pthread_mutex_unlock(&ctx->lock);
    return changed;
}

static void *listen_thread(void *arg) {
    gs_ctx_t *ctx = (gs_ctx_t *)arg;
    int port = discovery_port();
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        printf("发现监听初始化失败\n");
        return NULL;
    }
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((unsigned short)port);
    if (bind(sock, (struct sockaddr *)&addr, sizeof addr) < 0) {
        printf("设备发现端口 %d 监听失败\n", port);
        close(sock);
        return NULL;
    }
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 500000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    char buf[256];
    for (;;) {
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        ssize_t n = recvfrom(sock, buf, sizeof buf, 0, (struct sockaddr *)&from, &flen);
        if (n <= 0) {
            continue;
        }
        char device[65];
        char label[65];
        char platform[17];
        int sync_port = 0;
        if (!parse_packet(buf, (size_t)n, device, sizeof device, &sync_port, label,
                          sizeof label, platform, sizeof platform)) {
            continue;
        }

        gs_config_t *cfg = gs_ctx_snapshot_alloc(ctx);
        if (!cfg) {
            continue;
        }
        if (strncmp(device, cfg->id, 16) == 0) {
            free(cfg);
            continue;
        }

        char from_ip[64];
        snprintf(from_ip, sizeof from_ip, "%s", inet_ntoa(from.sin_addr));
        char addr[64];
        snprintf(addr, sizeof addr, "%s:%d", from_ip, sync_port);

        if (sync_port > 0) {
            char reply[128];
            size_t rlen = make_packet(reply, sizeof reply, cfg->id, gs_listen_port(cfg->listen),
                                      cfg->label, "ps5");
            if (rlen > 0) {
                send_to(sock, reply, rlen, from.sin_addr, port);
            }
        }
        free(cfg);

        peer_changed(ctx, device, addr, label, platform);
    }
    return NULL;
}

void gs_discover_start(gs_ctx_t *ctx) {
    gs_thread_start(announce_thread, ctx);
    gs_thread_start(listen_thread, ctx);
}
