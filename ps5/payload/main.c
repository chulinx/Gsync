/*
 * Gsync PS5 payload（最小可运行骨架）
 *
 * 目标：在已越狱的 PS5 上运行一个常驻进程，
 *   1. 弹出系统通知，表示 payload 已加载；
 *   2. 监听 TCP 47110（与桌面/移动端相同的端口约定），
 *      对每个连接返回一行状态文本，便于确认网络已就绪。
 *
 * 真正的存档同步（协议、存储落盘）需要后续接入 gsync 的线协议实现。
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define GSYNC_PORT 47110
#define BANNER "Gsync PS5 payload 0.1.0\n"

typedef struct notify_request {
  char useless1[45];
  char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);

static void notify(const char *text) {
  notify_request_t req;
  memset(&req, 0, sizeof req);
  strncpy(req.message, text, sizeof req.message - 1);
  sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}

int main(void) {
  printf("%s", BANNER);
  fflush(stdout);
  notify("Gsync 存档同步 payload 已启动");

  int srv = socket(AF_INET, SOCK_STREAM, 0);
  if (srv < 0) {
    perror("socket");
    return 1;
  }

  int one = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof addr);
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(GSYNC_PORT);

  if (bind(srv, (struct sockaddr *)&addr, sizeof addr) < 0) {
    perror("bind");
    close(srv);
    return 1;
  }
  if (listen(srv, 8) < 0) {
    perror("listen");
    close(srv);
    return 1;
  }

  printf("listening on 0.0.0.0:%d\n", GSYNC_PORT);
  fflush(stdout);

  for (;;) {
    int cli = accept(srv, NULL, NULL);
    if (cli < 0) {
      continue;
    }
    ssize_t n = write(cli, BANNER, strlen(BANNER));
    (void)n;
    close(cli);
  }

  return 0;
}
