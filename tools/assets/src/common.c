/* common.c — see common.h.
 * Provenance: original. */
#include "common.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int tool_fail(tool_err err, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, sizeof(tool_err), fmt, ap);
    va_end(ap);
    return -1;
}

void ob_free(outbuf_t *b)
{
    free(b->p);
    memset(b, 0, sizeof *b);
}

static uint8_t *ob_grow(outbuf_t *b, size_t len)
{
    uint8_t *at;
    if (b->oom) return NULL;
    if (len > b->cap - b->n) {
        size_t cap = b->cap ? b->cap : 256;
        uint8_t *np;
        while (cap - b->n < len) {
            if (cap > SIZE_MAX / 2) { b->oom = 1; return NULL; }
            cap *= 2;
        }
        np = (uint8_t *)realloc(b->p, cap);
        if (np == NULL) { b->oom = 1; return NULL; }
        b->p = np;
        b->cap = cap;
    }
    at = b->p + b->n;
    b->n += len;
    return at;
}

void ob_put(outbuf_t *b, const void *data, size_t len)
{
    uint8_t *at;
    if (len == 0) return;
    at = ob_grow(b, len);
    if (at) memcpy(at, data, len);
}

void ob_u8(outbuf_t *b, uint32_t v)
{ uint8_t c = (uint8_t)v; ob_put(b, &c, 1); }

void ob_u16(outbuf_t *b, uint32_t v)
{ uint8_t c[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; ob_put(b, c, 2); }

void ob_u32(outbuf_t *b, uint32_t v)
{
    uint8_t c[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    ob_put(b, c, 4);
}

void ob_f32(outbuf_t *b, float v)
{ uint32_t u; memcpy(&u, &v, 4); ob_u32(b, u); }

float rdf32(const uint8_t *p)
{ uint32_t u = rd32(p); float v; memcpy(&v, &u, 4); return v; }

void ob_printf(outbuf_t *b, const char *fmt, ...)
{
    char    tmp[512];
    va_list ap;
    int     n;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) { b->oom = 1; return; }
    if ((size_t)n < sizeof tmp) {
        ob_put(b, tmp, (size_t)n);
    } else {
        char *at = (char *)ob_grow(b, (size_t)n + 1);
        if (at == NULL) return;
        va_start(ap, fmt);
        vsnprintf(at, (size_t)n + 1, fmt, ap);
        va_end(ap);
        b->n--;                                  /* drop the NUL */
    }
}

void ob_patch32(outbuf_t *b, size_t off, uint32_t v)
{
    if (b->oom || b->n < 4 || off > b->n - 4) return;
    b->p[off] = (uint8_t)v;
    b->p[off + 1] = (uint8_t)(v >> 8);
    b->p[off + 2] = (uint8_t)(v >> 16);
    b->p[off + 3] = (uint8_t)(v >> 24);
}

void ob_name(outbuf_t *b, const char *s, size_t width)
{
    size_t   len = strlen(s);
    uint8_t *at = ob_grow(b, width);
    if (at == NULL || width == 0) return;
    if (len > width - 1) len = width - 1;
    memset(at, 0, width);
    memcpy(at, s, len);
}

/* --- arena ---------------------------------------------------------------- */

struct arena_block {
    arena_block_t *next;
    size_t         used, cap;
    union { max_align_t align; uint8_t b[1]; } data;
};

void *arena_alloc(arena_t *a, size_t count, size_t size)
{
    arena_block_t *k = a->head;
    size_t         need;
    void          *p;

    if (size != 0 && count > (SIZE_MAX / 4) / size) return NULL;
    need = (count * size + 15) & ~(size_t)15;
    if (need == 0) need = 16;
    if (k == NULL || k->cap - k->used < need) {
        size_t cap = need > 65536 ? need : 65536;
        k = (arena_block_t *)calloc(1, sizeof *k + cap);
        if (k == NULL) return NULL;
        k->cap = cap;
        if (a->head != NULL && cap == need) {     /* a big block goes second */
            k->next = a->head->next;
            a->head->next = k;
        } else {
            k->next = a->head;
            a->head = k;
        }
    }
    p = k->data.b + k->used;
    k->used += need;
    return p;
}

char *arena_strdup(arena_t *a, const char *s)
{
    size_t n = strlen(s) + 1;
    char  *p = (char *)arena_alloc(a, n, 1);
    if (p) memcpy(p, s, n);
    return p;
}

void arena_free(arena_t *a)
{
    while (a->head) {
        arena_block_t *k = a->head;
        a->head = k->next;
        free(k);
    }
}

int array_room(void **items, int n, int *cap, size_t size)
{
    int   nc;
    void *p;
    if (n < *cap) return 0;
    if (*cap > INT32_MAX / 2) return -1;
    nc = *cap ? *cap * 2 : 64;
    p = realloc(*items, (size_t)nc * size);
    if (p == NULL) return -1;
    *items = p;
    *cap = nc;
    return 0;
}

int file_read(const char *path, uint8_t **out, size_t *len, tool_err err)
{
    FILE    *f = fopen(path, "rb");
    uint8_t *p = NULL;
    size_t   n = 0, cap = 0, got;

    *out = NULL;
    *len = 0;
    if (f == NULL) return tool_fail(err, "%.180s: %s", path, strerror(errno));
    for (;;) {
        if (cap - n < 65537) {
            uint8_t *np = (uint8_t *)realloc(p, cap = cap ? cap * 2 : 131072);
            if (np == NULL) { free(p); fclose(f); return tool_fail(err, "out of memory"); }
            p = np;
        }
        got = fread(p + n, 1, cap - n - 1, f);
        n += got;
        if (got == 0) break;
    }
    if (ferror(f)) { free(p); fclose(f); return tool_fail(err, "%.180s: read error", path); }
    fclose(f);
    p[n] = 0;
    *out = p;
    *len = n;
    return 0;
}

int file_write(const char *path, const void *data, size_t len, tool_err err)
{
    FILE *f = fopen(path, "wb");
    int   bad;
    if (f == NULL) return tool_fail(err, "%.180s: %s", path, strerror(errno));
    bad = len != 0 && fwrite(data, 1, len, f) != len;
    if (fclose(f) != 0) bad = 1;
    return bad ? tool_fail(err, "%.180s: write error", path) : 0;
}

/* --- text ----------------------------------------------------------------- */

void lex_init(lexer_t *lx, const char *text, size_t len)
{
    memset(lx, 0, sizeof *lx);
    lx->p = text;
    lx->end = text + len;
}

int lex_line(lexer_t *lx, tool_err err)
{
    while (lx->p < lx->end) {
        const char *p = lx->p, *e = memchr(p, '\n', (size_t)(lx->end - p));
        size_t      used = 0;

        lx->line++;
        lx->p = e ? e + 1 : lx->end;
        if (e == NULL) e = lx->end;
        if (e > p && e[-1] == '\r') e--;
        lx->n = 0;
        while (p < e) {
            int q;
            if (*p == '\0') return tool_fail(err, "line %d: NUL byte in text", lx->line);
            if (*p == ' ' || *p == '\t' || *p == '\r') { p++; continue; }
            if (*p == '#') break;
            if (lx->n == TOK_MAX) return tool_fail(err, "line %d: too many fields", lx->line);
            q = *p == '"';
            if (q) p++;
            lx->quoted[lx->n] = (uint8_t)q;
            lx->tok[lx->n++] = lx->store + used;
            while (p < e && (q ? *p != '"' : (*p != ' ' && *p != '\t' && *p != '\r'))) {
                if (*p == '\0') return tool_fail(err, "line %d: NUL byte in text", lx->line);
                if (used + 2 > sizeof lx->store)
                    return tool_fail(err, "line %d: line too long", lx->line);
                lx->store[used++] = *p++;
            }
            if (q) {
                if (p == e) return tool_fail(err, "line %d: missing closing quote", lx->line);
                p++;
            }
            if (used + 1 > sizeof lx->store)
                return tool_fail(err, "line %d: line too long", lx->line);
            lx->store[used++] = '\0';
        }
        if (lx->n > 0) return 1;
    }
    return 0;
}

int parse_i32(const char *s, int32_t lo, int32_t hi, int32_t *out)
{
    char *end;
    long  v;
    errno = 0;
    v = strtol(s, &end, 0);
    if (end == s || *end != '\0' || errno != 0 || v < lo || v > hi) return -1;
    *out = (int32_t)v;
    return 0;
}

int parse_f32(const char *s, float *out)
{
    char *end;
    float v = strtof(s, &end);
    if (end == s || *end != '\0' || !isfinite(v)) return -1;
    *out = v;
    return 0;
}

int parse_floats(const char *s, float *out, int n)
{
    char *end;
    for (; n > 0; n--, s = end, out++) {
        *out = strtof(s, &end);
        if (end == s || !isfinite(*out) || (*end != '\0' && *end != ' ' && *end != '\t')) return -1;
    }
    while (*s == ' ' || *s == '\t') s++;
    return *s == '\0' ? 0 : -1;
}

int text_clean(const char *s)
{
    for (; *s; s++) if ((unsigned char)*s < 32 || *s == 127 || *s == '"') return 0;
    return 1;
}

int str_ieq(const char *a, const char *b)
{
    for (; *a || *b; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
    }
    return 1;
}
