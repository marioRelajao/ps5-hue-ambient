#include "json.h"

#include <stdlib.h>
#include <string.h>

typedef struct parser {
    const char *p;
    int depth;
} parser;

static void skip_ws(parser *ps)
{
    while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r') ps->p++;
}

static int hex4(const char *s, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return -1;
    }
    *out = v;
    return 0;
}

static size_t put_utf8(char *o, unsigned cp)
{
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | cp >> 6); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | cp >> 12); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F)); return 3;
    }
    o[0] = (char)(0xF0 | cp >> 18); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* At an opening quote; returns a malloc'd UTF-8 string. */
static char *parse_string(parser *ps)
{
    if (*ps->p != '"') return NULL;
    ps->p++;
    const char *start = ps->p;
    size_t raw = 0;
    while (start[raw] && start[raw] != '"') {
        if (start[raw] == '\\' && start[raw + 1]) raw++;
        raw++;
    }
    if (start[raw] != '"') return NULL;
    char *out = malloc(raw + 1);  /* escapes never grow the text */
    if (!out) return NULL;
    size_t n = 0;
    while (*ps->p != '"') {
        char c = *ps->p++;
        if ((unsigned char)c < 0x20) { free(out); return NULL; }
        if (c != '\\') { out[n++] = c; continue; }
        c = *ps->p++;
        switch (c) {
        case '"': out[n++] = '"'; break;
        case '\\': out[n++] = '\\'; break;
        case '/': out[n++] = '/'; break;
        case 'b': out[n++] = '\b'; break;
        case 'f': out[n++] = '\f'; break;
        case 'n': out[n++] = '\n'; break;
        case 'r': out[n++] = '\r'; break;
        case 't': out[n++] = '\t'; break;
        case 'u': {
            unsigned cp, lo;
            if (hex4(ps->p, &cp)) { free(out); return NULL; }
            ps->p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && ps->p[0] == '\\' && ps->p[1] == 'u' &&
                !hex4(ps->p + 2, &lo) && lo >= 0xDC00 && lo < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ps->p += 6;
            }
            n += put_utf8(out + n, cp);
            break;
        }
        default:
            free(out);
            return NULL;
        }
    }
    ps->p++;
    out[n] = 0;
    return out;
}

static int parse_value(parser *ps, jval *v);

static int add_item(jval *v, int *cap)
{
    if (v->count == *cap) {
        int ncap = *cap ? *cap * 2 : 4;
        jval *items = realloc(v->items, sizeof(jval) * (size_t)ncap);
        if (!items) return -1;
        v->items = items;
        if (v->t == J_OBJ) {
            char **keys = realloc(v->keys, sizeof(char *) * (size_t)ncap);
            if (!keys) return -1;
            v->keys = keys;
        }
        *cap = ncap;
    }
    memset(&v->items[v->count], 0, sizeof(jval));
    if (v->t == J_OBJ) v->keys[v->count] = NULL;
    v->count++;
    return 0;
}

static int parse_container(parser *ps, jval *v, char close)
{
    int cap = 0;
    ps->p++;
    skip_ws(ps);
    if (*ps->p == close) { ps->p++; return 0; }
    for (;;) {
        if (add_item(v, &cap)) return -1;
        int i = v->count - 1;
        if (v->t == J_OBJ) {
            skip_ws(ps);
            v->keys[i] = parse_string(ps);
            if (!v->keys[i]) return -1;
            skip_ws(ps);
            if (*ps->p++ != ':') return -1;
        }
        if (parse_value(ps, &v->items[i])) return -1;
        skip_ws(ps);
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == close) { ps->p++; return 0; }
        return -1;
    }
}

static int parse_value(parser *ps, jval *v)
{
    skip_ws(ps);
    memset(v, 0, sizeof(*v));
    char c = *ps->p;
    if (c == '{' || c == '[') {
        if (++ps->depth > 64) return -1;
        v->t = c == '{' ? J_OBJ : J_ARR;
        int rc = parse_container(ps, v, c == '{' ? '}' : ']');
        ps->depth--;
        return rc;
    }
    if (c == '"') {
        v->t = J_STR;
        v->s = parse_string(ps);
        return v->s ? 0 : -1;
    }
    if (!strncmp(ps->p, "true", 4)) { v->t = J_BOOL; v->n = 1; ps->p += 4; return 0; }
    if (!strncmp(ps->p, "false", 5)) { v->t = J_BOOL; v->n = 0; ps->p += 5; return 0; }
    if (!strncmp(ps->p, "null", 4)) { v->t = J_NULL; ps->p += 4; return 0; }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char *end;
        v->t = J_NUM;
        v->n = strtod(ps->p, &end);
        if (end == ps->p) return -1;
        ps->p = end;
        return 0;
    }
    return -1;
}

static void free_inner(jval *v)
{
    for (int i = 0; i < v->count; i++) {
        free_inner(&v->items[i]);
        if (v->keys) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->s);
}

jval *json_parse(const char *text)
{
    if (!text) return NULL;
    jval *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    parser ps = { text, 0 };
    if (parse_value(&ps, v) != 0) {
        free_inner(v);
        free(v);
        return NULL;
    }
    skip_ws(&ps);
    if (*ps.p) {
        free_inner(v);
        free(v);
        return NULL;
    }
    return v;
}

void json_free(jval *v)
{
    if (!v) return;
    free_inner(v);
    free(v);
}

const jval *json_get(const jval *obj, const char *key)
{
    if (!obj || obj->t != J_OBJ) return NULL;
    for (int i = 0; i < obj->count; i++)
        if (obj->keys[i] && !strcmp(obj->keys[i], key)) return &obj->items[i];
    return NULL;
}

const jval *json_at(const jval *arr, int i)
{
    if (!arr || arr->t != J_ARR || i < 0 || i >= arr->count) return NULL;
    return &arr->items[i];
}

int json_len(const jval *arr)
{
    return (arr && arr->t == J_ARR) ? arr->count : 0;
}

const char *json_str(const jval *v, const char *fallback)
{
    return (v && v->t == J_STR) ? v->s : fallback;
}

double json_num(const jval *v, double fallback)
{
    return (v && (v->t == J_NUM || v->t == J_BOOL)) ? v->n : fallback;
}
