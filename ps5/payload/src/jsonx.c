#include "jsonx.h"

#include <stdlib.h>
#include <string.h>

int gs_json_parse(const char *json, jsmntok_t **tokens, int *count) {
    if (!json) {
        return -1;
    }
    size_t len = strlen(json);
    int cap = 64;
    jsmntok_t *tok = malloc((size_t)cap * sizeof *tok);
    if (!tok) {
        return -1;
    }
    for (;;) {
        jsmn_parser p;
        jsmn_init(&p);
        int n = jsmn_parse(&p, json, len, tok, (unsigned)cap);
        if (n >= 0) {
            *tokens = tok;
            *count = n;
            return 0;
        }
        if (n != JSMN_ERROR_NOMEM || cap >= (1 << 20)) {
            free(tok);
            return -1;
        }
        cap *= 2;
        jsmntok_t *next = realloc(tok, (size_t)cap * sizeof *tok);
        if (!next) {
            free(tok);
            return -1;
        }
        tok = next;
    }
}

void gs_json_free(jsmntok_t *tokens) {
    free(tokens);
}

int gs_js_skip(const jsmntok_t *t, int i) {
    int j = i + 1;
    if (t[i].type == JSMN_OBJECT) {
        for (int k = 0; k < t[i].size; k++) {
            j = gs_js_skip(t, j);
            j = gs_js_skip(t, j);
        }
    } else if (t[i].type == JSMN_ARRAY) {
        for (int k = 0; k < t[i].size; k++) {
            j = gs_js_skip(t, j);
        }
    }
    return j;
}

int gs_js_obj_get(const char *json, const jsmntok_t *t, int obj, const char *key) {
    if (obj < 0 || t[obj].type != JSMN_OBJECT) {
        return -1;
    }
    int i = obj + 1;
    for (int k = 0; k < t[obj].size; k++) {
        int key_tok = i;
        int val_tok = i + 1;
        if (gs_js_eq(json, &t[key_tok], key)) {
            return val_tok;
        }
        i = gs_js_skip(t, val_tok);
    }
    return -1;
}

int gs_js_arr_len(const jsmntok_t *t, int arr) {
    if (arr < 0 || t[arr].type != JSMN_ARRAY) {
        return 0;
    }
    return t[arr].size;
}

int gs_js_arr_at(const jsmntok_t *t, int arr, int idx) {
    if (arr < 0 || t[arr].type != JSMN_ARRAY || idx < 0 || idx >= t[arr].size) {
        return -1;
    }
    int i = arr + 1;
    for (int k = 0; k < idx; k++) {
        i = gs_js_skip(t, i);
    }
    return i;
}

int gs_js_eq(const char *json, const jsmntok_t *t, const char *s) {
    int n = t->end - t->start;
    size_t m = strlen(s);
    return n == (int)m && memcmp(json + t->start, s, m) == 0;
}

static int utf8_put(char *out, size_t outsz, size_t *j, unsigned int cp) {
    if (cp < 0x80) {
        if (*j + 1 >= outsz) {
            return -1;
        }
        out[(*j)++] = (char)cp;
    } else if (cp < 0x800) {
        if (*j + 2 >= outsz) {
            return -1;
        }
        out[(*j)++] = (char)(0xc0 | (cp >> 6));
        out[(*j)++] = (char)(0x80 | (cp & 0x3f));
    } else {
        if (*j + 3 >= outsz) {
            return -1;
        }
        out[(*j)++] = (char)(0xe0 | (cp >> 12));
        out[(*j)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[(*j)++] = (char)(0x80 | (cp & 0x3f));
    }
    return 0;
}

int gs_js_str(const char *json, const jsmntok_t *t, char *out, size_t outsz) {
    if (!out || outsz == 0 || t->type != JSMN_STRING) {
        return -1;
    }
    size_t j = 0;
    const char *p = json + t->start;
    const char *end = json + t->end;
    while (p < end) {
        char c = *p++;
        if (c == '\\' && p < end) {
            char e = *p++;
            switch (e) {
                case '"':
                case '\\':
                case '/':
                    c = e;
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
                    unsigned int cp = 0;
                    for (int k = 0; k < 4 && p < end; k++) {
                        char h = *p++;
                        cp <<= 4;
                        if (h >= '0' && h <= '9') {
                            cp |= (unsigned int)(h - '0');
                        } else if (h >= 'a' && h <= 'f') {
                            cp |= (unsigned int)(h - 'a' + 10);
                        } else if (h >= 'A' && h <= 'F') {
                            cp |= (unsigned int)(h - 'A' + 10);
                        }
                    }
                    if (utf8_put(out, outsz, &j, cp) != 0) {
                        return -1;
                    }
                    continue;
                }
                default:
                    c = e;
                    break;
            }
        }
        if (j + 1 >= outsz) {
            return -1;
        }
        out[j++] = c;
    }
    out[j] = '\0';
    return 0;
}

int gs_js_u64(const char *json, const jsmntok_t *t, uint64_t *out) {
    if (t->type != JSMN_PRIMITIVE) {
        return -1;
    }
    char buf[32];
    int n = t->end - t->start;
    if (n <= 0 || n >= (int)sizeof buf) {
        return -1;
    }
    memcpy(buf, json + t->start, (size_t)n);
    buf[n] = '\0';
    char *end = NULL;
    unsigned long long v = strtoull(buf, &end, 10);
    if (end == buf) {
        return -1;
    }
    *out = (uint64_t)v;
    return 0;
}

int gs_js_bool(const char *json, const jsmntok_t *t, int defval) {
    if (gs_js_eq(json, t, "true")) {
        return 1;
    }
    if (gs_js_eq(json, t, "false")) {
        return 0;
    }
    return defval;
}
