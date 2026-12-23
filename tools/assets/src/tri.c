/* tri.c — see tri.h.
 * Provenance: spec-derived, see tri.h. */
#include "tri.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* The text is copied once and cut into strings in place. */
typedef struct {
    char *p, *end;
    int   line;
    char **tok;
    int   n, cap;
} scan_t;

static int scan_line(scan_t *s, tool_err err)
{
    while (s->p < s->end) {
        char *p = s->p, *e = memchr(p, '\n', (size_t)(s->end - p));
        if (e == NULL) e = s->end;
        s->p = e < s->end ? e + 1 : e;
        s->line++;
        s->n = 0;
        while (p < e) {
            int   q;
            char *start;
            while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\0')) p++;
            if (p == e) break;
            q = *p == '"';
            if (q) p++;
            start = p;
            while (p < e && (q ? *p != '"' : (*p != ' ' && *p != '\t' && *p != '\r'))) p++;
            if (q && p == e) return tool_fail(err, "line %d: missing closing quote", s->line);
            if (array_room((void **)&s->tok, s->n, &s->cap, sizeof *s->tok) != 0)
                return tool_fail(err, "out of memory");
            s->tok[s->n++] = start;
            *p = '\0';                         /* the buffer has a spare byte */
            p++;
        }
        if (s->n > 0) return 1;
    }
    return 0;
}

static int is(const scan_t *s, const char *what)
{ return s->n == 1 && strcmp(s->tok[0], what) == 0; }

static int parse_table(scan_t *s, tri_t *t, tri_entity_t *e, tool_err err)
{
    tri_table_t *tab = (tri_table_t *)arena_alloc(&t->mem, 1, sizeof *tab), **at;
    const char **cell = NULL;
    int         *row = NULL, ncell = 0, capc = 0, capr = 0, i, r, declared, cols;

    if (tab == NULL) return tool_fail(err, "out of memory");
    r = scan_line(s, err);
    if (r < 0) return -1;
    if (r == 0 || s->n < 4) return tool_fail(err, "line %d: a table starts with type, title, rows, columns", s->line);
    tab->type = s->tok[0];
    tab->title = s->tok[1];
    if (parse_i32(s->tok[2], -1, INT32_MAX, &declared) != 0 || parse_i32(s->tok[3], -1, 100000, &cols) != 0)
        return tool_fail(err, "line %d: bad table size", s->line);
    if (cols == -1) cols = s->n - 4;
    if (cols != s->n - 4)
        return tool_fail(err, "line %d: table %.60s declares %d columns and names %d", s->line, tab->title, cols, s->n - 4);
    tab->cols = cols;
    tab->col = (const char **)arena_alloc(&t->mem, (size_t)cols, sizeof *tab->col);
    if (tab->col == NULL) return tool_fail(err, "out of memory");
    for (i = 0; i < cols; i++) tab->col[i] = s->tok[4 + i];
    for (;;) {
        r = scan_line(s, err);
        if (r == 0) r = tool_fail(err, "table %.60s is not closed", tab->title);
        if (r < 0) break;
        if (array_room((void **)&row, tab->rows, &capr, sizeof *row) != 0) { r = tool_fail(err, "out of memory"); break; }
        row[tab->rows] = ncell;
        if (is(s, "}")) { r = 0; break; }
        for (i = 0; i < s->n; i++) {
            if (array_room((void **)&cell, ncell, &capc, sizeof *cell) != 0) { r = tool_fail(err, "out of memory"); break; }
            cell[ncell++] = s->tok[i];
        }
        if (r < 0) break;
        tab->rows++;
    }
    if (r == 0 && declared != -1 && declared != tab->rows)
        r = tool_fail(err, "line %d: table %.60s declares %d rows and has %d", s->line, tab->title, declared, tab->rows);
    if (r == 0) {
        tab->cell = (const char **)arena_alloc(&t->mem, (size_t)ncell, sizeof *cell);
        tab->row = (int *)arena_alloc(&t->mem, (size_t)tab->rows + 1, sizeof *row);
        if (tab->cell == NULL || tab->row == NULL) {
            r = tool_fail(err, "out of memory");
        } else {
            if (ncell) memcpy(tab->cell, cell, (size_t)ncell * sizeof *cell);
            memcpy(tab->row, row, ((size_t)tab->rows + 1) * sizeof *row);
            for (at = &e->table; *at; at = &(*at)->next) {}
            *at = tab;
        }
    }
    free(cell);
    free(row);
    return r;
}

int tri_parse(const char *text, size_t len, tri_t *t, tool_err err)
{
    scan_t         s;
    tri_entity_t **tail = &t->first;
    int            r;

    memset(t, 0, sizeof *t);
    memset(&s, 0, sizeof s);
    s.p = (char *)arena_alloc(&t->mem, len + 1, 1);
    if (s.p == NULL) return tool_fail(err, "out of memory");
    memcpy(s.p, text, len);
    s.end = s.p + len;
    while ((r = scan_line(&s, err)) == 1) {
        tri_entity_t *e;
        tri_kv_t    **kt;
        if (!is(&s, "{")) { r = tool_fail(err, "line %d: expected '{'", s.line); break; }
        e = (tri_entity_t *)arena_alloc(&t->mem, 1, sizeof *e);
        if (e == NULL) { r = tool_fail(err, "out of memory"); break; }
        e->line = s.line;
        *tail = e;
        tail = &e->next;
        kt = &e->kv;
        for (;;) {
            tri_kv_t *kv;
            r = scan_line(&s, err);
            if (r == 0) r = tool_fail(err, "the entity at line %d is not closed", e->line);
            if (r < 0) break;
            if (is(&s, "}")) break;
            if (is(&s, "{")) {
                if ((r = parse_table(&s, t, e, err)) != 0) break;
                continue;
            }
            if (s.n != 2) { r = tool_fail(err, "line %d: expected a key and a value", s.line); break; }
            kv = (tri_kv_t *)arena_alloc(&t->mem, 1, sizeof *kv);
            if (kv == NULL) { r = tool_fail(err, "out of memory"); break; }
            kv->key = s.tok[0];
            kv->value = s.tok[1];
            *kt = kv;
            kt = &kv->next;
        }
        if (r < 0) break;
    }
    free(s.tok);
    if (r == 0 && t->first == NULL) r = tool_fail(err, "the file holds no entity");
    if (r < 0) tri_free(t);
    return r;
}

void tri_free(tri_t *t)
{
    arena_free(&t->mem);
    t->first = NULL;
}

const char *tri_value(const tri_entity_t *e, const char *key)
{
    const tri_kv_t *k;
    for (k = e->kv; k; k = k->next) if (strcmp(k->key, key) == 0) return k->value;
    return NULL;
}

const tri_table_t *tri_table(const tri_entity_t *e, const char *title)
{
    const tri_table_t *t;
    for (t = e->table; t; t = t->next) if (strcmp(t->title, title) == 0) return t;
    return NULL;
}

int tri_column(const tri_table_t *t, const char *name)
{
    int i;
    for (i = 0; i < t->cols; i++) if (strcmp(t->col[i], name) == 0) return i;
    return -1;
}

static const char *cell_at(const tri_table_t *t, int row, int col, int extra, tool_err err)
{
    if (row >= 0 && row < t->rows && col >= 0 && extra >= 0 && extra < t->row[row + 1] - t->row[row] - col)
        return t->cell[t->row[row] + col + extra];
    tool_fail(err, "table %.60s, row %d: column %.60s is missing", t->title, row,
              col >= 0 && col < t->cols ? t->col[col] : "?");
    return NULL;
}

int tri_int(const tri_table_t *t, int row, int col, int extra, int *out, tool_err err)
{
    const char *c = cell_at(t, row, col, extra, err);
    char       *end;
    long long   v;
    if (c == NULL) return -1;
    errno = 0;
    v = strtoll(c, &end, 10);                  /* smoothing groups use bit 31 */
    if (end == c || *end != '\0' || errno != 0 || v < INT32_MIN || v > UINT32_MAX)
        return tool_fail(err, "table %.60s, row %d: '%.60s' is not a whole number", t->title, row, c);
    *out = (int)(uint32_t)v;
    return 0;
}

int tri_flt(const tri_table_t *t, int row, int col, int extra, float *out, tool_err err)
{
    const char *c = cell_at(t, row, col, extra, err);
    if (c == NULL) return -1;
    if (parse_f32(c, out) != 0)
        return tool_fail(err, "table %.60s, row %d: '%.60s' is not a number", t->title, row, c);
    return 0;
}
