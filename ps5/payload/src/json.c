#include "json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void sb_reserve(sb_t *sb, size_t need) {
    if (sb->cap >= need) {
        return;
    }
    size_t cap = sb->cap ? sb->cap : 256;
    while (cap < need) {
        cap *= 2;
    }
    char *p = realloc(sb->buf, cap);
    if (!p) {
        return;
    }
    sb->buf = p;
    sb->cap = cap;
}

void sb_init(sb_t *sb) {
    sb->buf = NULL;
    sb->len = 0;
    sb->cap = 0;
}

void sb_free(sb_t *sb) {
    free(sb->buf);
    sb_init(sb);
}

void sb_append_n(sb_t *sb, const char *text, size_t n) {
    sb_reserve(sb, sb->len + n + 1);
    if (!sb->buf) {
        return;
    }
    memcpy(sb->buf + sb->len, text, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

void sb_append(sb_t *sb, const char *text) {
    sb_append_n(sb, text, strlen(text));
}

void sb_printf(sb_t *sb, const char *fmt, ...) {
    va_list ap;
    va_list ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        sb_reserve(sb, sb->len + (size_t)n + 1);
        if (sb->buf) {
            vsnprintf(sb->buf + sb->len, (size_t)n + 1, fmt, ap2);
            sb->len += (size_t)n;
        }
    }
    va_end(ap2);
}

void sb_json_str(sb_t *sb, const char *s) {
    sb_append_n(sb, "\"", 1);
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            switch (*p) {
                case '"':
                    sb_append(sb, "\\\"");
                    break;
                case '\\':
                    sb_append(sb, "\\\\");
                    break;
                case '\n':
                    sb_append(sb, "\\n");
                    break;
                case '\r':
                    sb_append(sb, "\\r");
                    break;
                case '\t':
                    sb_append(sb, "\\t");
                    break;
                default:
                    if (*p < 0x20) {
                        sb_printf(sb, "\\u%04x", *p);
                    } else {
                        sb_append_n(sb, (const char *)p, 1);
                    }
            }
        }
    }
    sb_append_n(sb, "\"", 1);
}

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
        p++;
    }
    return p;
}

int json_get_str(const char *doc, const char *key, char *out, size_t outsz) {
    if (!doc || !key || !out || outsz == 0) {
        return 0;
    }
    char pat[96];
    int n = snprintf(pat, sizeof pat, "\"%s\"", key);
    if (n <= 0 || n >= (int)sizeof pat) {
        return 0;
    }
    const char *p = doc;
    while ((p = strstr(p, pat)) != NULL) {
        const char *q = skip_ws(p + (size_t)n);
        if (*q != ':') {
            p += (size_t)n;
            continue;
        }
        q = skip_ws(q + 1);
        if (*q != '"') {
            p += (size_t)n;
            continue;
        }
        q++;
        size_t i = 0;
        int closed = 0;
        while (*q) {
            unsigned char c = (unsigned char)*q++;
            if (c == '"') {
                closed = 1;
                break;
            }
            if (c == '\\') {
                char e = *q++;
                switch (e) {
                    case '"':
                        c = '"';
                        break;
                    case '\\':
                        c = '\\';
                        break;
                    case '/':
                        c = '/';
                        break;
                    case 'b':
                        c = '\b';
                        break;
                    case 'f':
                        c = '\f';
                        break;
                    case 'n':
                        c = '\n';
                        break;
                    case 'r':
                        c = '\r';
                        break;
                    case 't':
                        c = '\t';
                        break;
                    case 'u': {
                        unsigned int v = 0;
                        for (int k = 0; k < 4 && q[k]; k++) {
                            char h = q[k];
                            v <<= 4;
                            if (h >= '0' && h <= '9') {
                                v |= (unsigned int)(h - '0');
                            } else if (h >= 'a' && h <= 'f') {
                                v |= (unsigned int)(h - 'a' + 10);
                            } else if (h >= 'A' && h <= 'F') {
                                v |= (unsigned int)(h - 'A' + 10);
                            }
                        }
                        q += 4;
                        c = v < 0x80 ? (unsigned char)v : '?';
                        break;
                    }
                    default:
                        c = (unsigned char)e;
                        break;
                }
            }
            if (i + 1 < outsz) {
                out[i++] = (char)c;
            }
        }
        if (!closed) {
            return 0;
        }
        out[i] = '\0';
        return 1;
    }
    return 0;
}

int json_get_bool(const char *doc, const char *key, int defval) {
    if (!doc || !key) {
        return defval;
    }
    char pat[96];
    int n = snprintf(pat, sizeof pat, "\"%s\"", key);
    if (n <= 0 || n >= (int)sizeof pat) {
        return defval;
    }
    const char *p = strstr(doc, pat);
    if (!p) {
        return defval;
    }
    p = skip_ws(p + (size_t)n);
    if (*p != ':') {
        return defval;
    }
    p = skip_ws(p + 1);
    if (strncmp(p, "true", 4) == 0) {
        return 1;
    }
    if (strncmp(p, "false", 5) == 0) {
        return 0;
    }
    return defval;
}
