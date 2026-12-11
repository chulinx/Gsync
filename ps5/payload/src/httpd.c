#include "httpd.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_HEAD 8192
#define MAX_BODY (1024 * 1024)

static int ci_prefix(const char *s, const char *prefix) {
    while (*prefix) {
        char a = *s++;
        char b = *prefix++;
        if (a >= 'A' && a <= 'Z') {
            a = (char)(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = (char)(b - 'A' + 'a');
        }
        if (a != b) {
            return 0;
        }
    }
    return 1;
}

static void send_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, 0);
        if (n <= 0) {
            return;
        }
        off += (size_t)n;
    }
}

static const char *reason_of(int code) {
    switch (code) {
        case 200:
            return "OK";
        case 400:
            return "Bad Request";
        case 404:
            return "Not Found";
        default:
            return "Internal Server Error";
    }
}

static void respond(int fd, const gs_resp_t *resp) {
    char head[512];
    int n = snprintf(
        head,
        sizeof head,
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        resp->code,
        reason_of(resp->code),
        resp->ctype[0] ? resp->ctype : "application/json",
        resp->body.len);
    if (n > 0) {
        send_all(fd, head, (size_t)n);
    }
    if (resp->body.len > 0 && resp->body.buf) {
        send_all(fd, resp->body.buf, resp->body.len);
    }
}

/* 读取完整请求；成功返回 1，body 由调用方 free */
static int read_request(int fd, gs_req_t *req, char **body_out) {
    char head[MAX_HEAD + 1];
    size_t got = 0;
    char *sep = NULL;

    while (got < MAX_HEAD) {
        ssize_t n = recv(fd, head + got, MAX_HEAD - got, 0);
        if (n <= 0) {
            return 0;
        }
        got += (size_t)n;
        head[got] = '\0';
        sep = strstr(head, "\r\n\r\n");
        if (sep) {
            break;
        }
    }
    if (!sep) {
        return 0;
    }

    size_t head_len = (size_t)(sep - head) + 4;
    size_t rest = got - head_len;
    *sep = '\0';

    char *line_end = strstr(head, "\r\n");
    if (line_end) {
        *line_end = '\0';
    }
    if (sscanf(head, "%7s %255s", req->method, req->path) != 2) {
        return 0;
    }
    char *q = strchr(req->path, '?');
    if (q) {
        *q = '\0';
    }

    size_t content_len = 0;
    char *cursor = line_end ? line_end + 2 : NULL;
    while (cursor && *cursor) {
        char *eol = strstr(cursor, "\r\n");
        if (eol) {
            *eol = '\0';
        }
        if (ci_prefix(cursor, "content-length:")) {
            content_len = (size_t)strtoul(cursor + 15, NULL, 10);
        }
        if (!eol) {
            break;
        }
        cursor = eol + 2;
    }
    if (content_len > MAX_BODY) {
        return 0;
    }

    char *body = malloc(content_len + 1);
    if (!body) {
        return 0;
    }
    size_t copied = rest < content_len ? rest : content_len;
    if (copied > 0) {
        memcpy(body, head + head_len, copied);
    }
    size_t have = copied;
    while (have < content_len) {
        ssize_t n = recv(fd, body + have, content_len - have, 0);
        if (n <= 0) {
            free(body);
            return 0;
        }
        have += (size_t)n;
    }
    body[content_len] = '\0';
    *body_out = body;
    return 1;
}

int gs_http_run(int port, gs_handler_t handler, void *ud) {
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        perror("socket");
        return -1;
    }
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((unsigned short)port);

    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind");
        close(srv);
        return -1;
    }
    if (listen(srv, 16) < 0) {
        perror("listen");
        close(srv);
        return -1;
    }

    printf("[http] 配置页: http://0.0.0.0:%d\n", port);
    fflush(stdout);

    for (;;) {
        int cli = accept(srv, NULL, NULL);
        if (cli < 0) {
            continue;
        }

        gs_req_t req;
        memset(&req, 0, sizeof req);
        char *body = NULL;
        if (!read_request(cli, &req, &body)) {
            close(cli);
            continue;
        }
        req.body = body ? body : "";
        req.body_len = body ? strlen(body) : 0;

        gs_resp_t resp;
        memset(&resp, 0, sizeof resp);
        resp.code = 200;
        snprintf(resp.ctype, sizeof resp.ctype, "application/json");
        sb_init(&resp.body);

        handler(&req, &resp, ud);
        respond(cli, &resp);

        sb_free(&resp.body);
        free(body);
        close(cli);
    }
}
