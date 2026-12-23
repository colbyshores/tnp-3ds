/* tri.h — the text format of the level tools, .ra1/.ra2/.ra3
 * (research/notes/formats/tri-ra.md).
 * Provenance: spec-derived (tri-ra.md). */
#ifndef TNP_TOOL_TRI_H
#define TNP_TOOL_TRI_H

#include "common.h"

typedef struct tri_kv {
    const char    *key, *value;
    struct tri_kv *next;
} tri_kv_t;

typedef struct tri_table {
    const char  *type, *title;
    int          rows, cols;
    const char **col;                 /* column names */
    const char **cell;                /* the cells of every row, end to end */
    int         *row;                 /* rows + 1 indices into cell */
    struct tri_table *next;
} tri_table_t;

typedef struct tri_entity {
    tri_kv_t          *kv;            /* in file order */
    tri_table_t       *table;
    int                line;
    struct tri_entity *next;
} tri_entity_t;

typedef struct {
    arena_t       mem;
    tri_entity_t *first;
} tri_t;

int  tri_parse(const char *text, size_t len, tri_t *t, tool_err err);
void tri_free(tri_t *t);

const char        *tri_value(const tri_entity_t *e, const char *key);  /* or NULL */
const tri_table_t *tri_table(const tri_entity_t *e, const char *title);
int                tri_column(const tri_table_t *t, const char *name); /* or -1 */

/* Cell access. A cell that is absent or not a number is an error, reported with
 * table, row and column. `extra` counts on from the named column, for the
 * columns whose name ends in "...". */
int tri_int(const tri_table_t *t, int row, int col, int extra, int *out, tool_err err);
int tri_flt(const tri_table_t *t, int row, int col, int extra, float *out, tool_err err);

#endif /* TNP_TOOL_TRI_H */
