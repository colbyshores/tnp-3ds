/* common.h — growable byte buffer, little-endian access, whole-file I/O and
 * error text shared by the authoring tools. Original code. */
#ifndef TNP_TOOL_COMMON_H
#define TNP_TOOL_COMMON_H

#include <stddef.h>
#include <stdint.h>

typedef char tool_err[256];

#if defined(__GNUC__)
#define TOOL_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define TOOL_PRINTF(a, b)
#endif

/* Format into `err` and return -1, so a caller can `return tool_fail(...)`. */
int tool_fail(tool_err err, const char *fmt, ...) TOOL_PRINTF(2, 3);

/* --- output buffer -------------------------------------------------------
 * Append-only; a failed allocation sets `oom`, after which every append is a
 * no-op, so writers check once at the end. */
typedef struct {
    uint8_t *p;
    size_t   n, cap;
    int      oom;
} outbuf_t;

void ob_free(outbuf_t *b);
void ob_put(outbuf_t *b, const void *data, size_t len);
void ob_u8(outbuf_t *b, uint32_t v);
void ob_u16(outbuf_t *b, uint32_t v);
void ob_u32(outbuf_t *b, uint32_t v);
void ob_f32(outbuf_t *b, float v);
void ob_printf(outbuf_t *b, const char *fmt, ...) TOOL_PRINTF(2, 3);
/* Overwrite 4 bytes already written at `off`. */
void ob_patch32(outbuf_t *b, size_t off, uint32_t v);
/* `s` padded with NULs (and cut) to exactly `width` bytes, always terminated. */
void ob_name(outbuf_t *b, const char *s, size_t width);

/* --- arena ----------------------------------------------------------------
 * Zero-filled blocks that are all released together. */
typedef struct arena_block arena_block_t;
typedef struct { arena_block_t *head; } arena_t;

void *arena_alloc(arena_t *a, size_t count, size_t size);  /* NULL = no memory */
char *arena_strdup(arena_t *a, const char *s);
void  arena_free(arena_t *a);

/* Make room for item `n` in a malloc'd array of `*cap` items: 0 / -1. */
int   array_room(void **items, int n, int *cap, size_t size);

/* --- input --------------------------------------------------------------- */
static inline uint16_t rd16(const uint8_t *p)
{ return (uint16_t)(p[0] | (uint16_t)(p[1] << 8)); }
static inline uint32_t rd32(const uint8_t *p)
{ return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline int32_t rds16(const uint8_t *p) { return (int16_t)rd16(p); }
static inline int32_t rds32(const uint8_t *p) { return (int32_t)rd32(p); }
float rdf32(const uint8_t *p);

/* Whole file into a malloc'd buffer with one extra NUL after the last byte. */
int file_read(const char *path, uint8_t **out, size_t *len, tool_err err);
int file_write(const char *path, const void *data, size_t len, tool_err err);

/* --- line-based text ------------------------------------------------------
 * Cuts one line into tokens: blanks separate, "..." quotes, '#' starts a
 * comment outside quotes. A trailing CR is dropped. */
#define TOK_MAX 64
typedef struct {
    const char *p, *end;
    int         line;                 /* 1-based number of the current line */
    int         n;
    char       *tok[TOK_MAX];
    uint8_t     quoted[TOK_MAX];
    char        store[1024];
} lexer_t;

void lex_init(lexer_t *lx, const char *text, size_t len);
/* 1 = a line with at least one token, 0 = end of text, -1 = error. */
int  lex_line(lexer_t *lx, tool_err err);

/* Strict number parsing: the whole token must be consumed. 0 / -1. */
int  parse_i32(const char *s, int32_t lo, int32_t hi, int32_t *out);
int  parse_f32(const char *s, float *out);
/* Exactly n finite numbers with blanks between them. */
int  parse_floats(const char *s, float *out, int n);

/* 1 when `s` can stand between quotes in the text formats: no quote and no
 * control character. */
int  text_clean(const char *s);

int  str_ieq(const char *a, const char *b);

#endif /* TNP_TOOL_COMMON_H */
