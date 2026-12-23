/* level.c — see level.h.
 * Provenance: spec-derived, see level.h. */
#include "level.h"

#include "formats.h"
#include "tri.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VBM_HEADER 108
#define IDX_MAX    32767          /* indices are 16-bit in the file */
#define FLOOR_DOT  0.98f

#define NEW(lv, n, T) ((T *)arena_alloc(&(lv)->mem, (size_t)(n), sizeof(T)))
#define NOMEM(err)    tool_fail(err, "out of memory")

void level_free(level_t *lv)
{
    arena_free(&lv->mem);
    memset(lv, 0, sizeof *lv);
}

void level_floor_flag(const level_t *lv, lv_face_t *f)
{
    float z = lv->plane[f->plane].n[2];
    if (f->flags & LV_FF_DISAGREE) z = -z;
    f->flags &= ~LV_FF_FLOOR;
    if (z > FLOOR_DOT) f->flags |= LV_FF_FLOOR;
}

/* --- consistency ---------------------------------------------------------- */

static int bad_name(const char *s, int limit)
{
    int i;
    for (i = 0; i < limit; i++) if (s[i] == '\0') return i == 0;
    return 1;
}

int level_check(const level_t *lv, tool_err err)
{
    int i, j;

    if (lv->ntex < 1 || lv->nvert < 1 || lv->nplane < 1 || lv->ntexsys < 1 || lv->nface < 1 || lv->nnode < 1)
        return tool_fail(err, "a level needs textures, vertices, planes, texture systems, faces and nodes");
    if (lv->nvert > IDX_MAX + 1 || lv->nplane > IDX_MAX + 1 || lv->ntexsys > IDX_MAX + 1 ||
        lv->nface > IDX_MAX + 1 || lv->nnode > IDX_MAX + 1 || lv->ntex > IDX_MAX + 1 || lv->ndimmap > IDX_MAX + 1)
        return tool_fail(err, "too large: %d vertices, %d planes, %d texture systems, %d faces, %d nodes; "
                         "the file holds %d of each", lv->nvert, lv->nplane, lv->ntexsys, lv->nface,
                         lv->nnode, IDX_MAX + 1);
    for (i = 0; i < lv->ntex; i++)
        if (bad_name(lv->tex[i], LV_NAME - 1) || !text_clean(lv->tex[i]))
            return tool_fail(err, "texture %d needs a name of 1 to %d plain characters", i, LV_NAME - 2);
    for (i = 0; i < lv->ndimmer; i++)
        if (bad_name(lv->dimmer[i].name, LV_NAME - 1) || !text_clean(lv->dimmer[i].name))
            return tool_fail(err, "dimmer %d needs a name of 1 to %d plain characters", i, LV_NAME - 2);
    for (i = 0; i < lv->nkv; i++)
        if (!text_clean(lv->kv[i].key) || !text_clean(lv->kv[i].value))
            return tool_fail(err, "key/value pair %d holds a quote or a control character", i);
    for (i = 0; i < lv->nface; i++) {
        const lv_face_t *f = &lv->face[i];
        if (f->plane < 0 || f->plane >= lv->nplane || f->texsys < 0 || f->texsys >= lv->ntexsys ||
            f->texture < 0 || f->texture >= lv->ntex)
            return tool_fail(err, "face %d: plane %d, texture system %d or texture %d does not exist",
                             i, f->plane, f->texsys, f->texture);
        if (f->nv < 3 || f->nv > IDX_MAX) return tool_fail(err, "face %d has %d vertices", i, f->nv);
        for (j = 0; j < f->nv; j++)
            if (f->v[j] < 0 || f->v[j] >= lv->nvert) return tool_fail(err, "face %d: no vertex %d", i, f->v[j]);
        if (f->su < 0 || f->sv < 0 || f->su > IDX_MAX || f->sv > IDX_MAX || (f->su * f->sv > 0 && f->light == NULL))
            return tool_fail(err, "face %d: bad light map %dx%d", i, f->su, f->sv);
        if (f->nd < 0 || f->nd > IDX_MAX) return tool_fail(err, "face %d: %d dimmers", i, f->nd);
    }
    for (i = 0; i < lv->nnode; i++) {
        const lv_node_t *k = &lv->node[i];
        const int *set[4] = { k->front, k->back, k->agree, k->disagree };
        if (k->pos < -1 || k->pos >= lv->nnode || k->neg < -1 || k->neg >= lv->nnode ||
            k->plane < -1 || k->plane >= lv->nplane)
            return tool_fail(err, "node %d: child %d, %d or plane %d does not exist", i, k->pos, k->neg, k->plane);
        for (j = 0; j < 4; j++)
            if (set[j][1] < 0 || (set[j][1] > 0 && (set[j][0] < 0 || set[j][0] > lv->nface - set[j][1])))
                return tool_fail(err, "node %d: faces %d+%d do not exist", i, set[j][0], set[j][1]);
    }
    for (i = 0; i < lv->nactor; i++) {
        const lv_actor_t *a = &lv->actor[i];
        if (a->poly < -1 || a->poly >= lv->npoly) return tool_fail(err, "actor %d: no polyentity %d", i, a->poly);
        for (j = 0; j < a->nkv; j++)
            if (a->kv[j] < 0 || a->kv[j] >= lv->nkv) return tool_fail(err, "actor %d: no key/value pair %d", i, a->kv[j]);
    }
    for (i = 0; i < lv->npoly; i++)
        if (lv->poly[i].count < 0 || lv->poly[i].first < 0 || lv->poly[i].first > lv->nface - lv->poly[i].count)
            return tool_fail(err, "polyentity %d: faces %d+%d do not exist", i, lv->poly[i].first, lv->poly[i].count);
    for (i = 0; i < lv->ndimmer; i++)
        if (lv->dimmer[i].count < 0 || lv->dimmer[i].first < 0 || lv->dimmer[i].first > lv->ndimmap - lv->dimmer[i].count)
            return tool_fail(err, "dimmer %d: maps %d+%d do not exist", i, lv->dimmer[i].first, lv->dimmer[i].count);
    for (i = 0; i < lv->ndimmap; i++)
        if (lv->dimmap[i].face < 0 || lv->dimmap[i].face >= lv->nface || lv->dimmap[i].dimmer < 0 ||
            lv->dimmap[i].dimmer >= lv->ndimmer)
            return tool_fail(err, "dimmer map %d: face %d or dimmer %d does not exist", i, lv->dimmap[i].face, lv->dimmap[i].dimmer);
    return 0;
}

/* --- .VBM ----------------------------------------------------------------- */

/* The original leaves byte 31 of texture and dimmer names unset, and its heap
 * fill made it 0xcd in every shipped map. Kept, so files compare equal; the
 * name ends at the NUL before it. */
static void put_name(outbuf_t *o, const char *s)
{
    ob_name(o, s, LV_NAME - 1);
    ob_u8(o, 0xcd);
}

int vbm_encode(const level_t *lv, outbuf_t *o, tool_err err)
{
    size_t  base = o->n, *at_light, *at_dim = NULL;
    int     i, j, r = 0;
    enum { H_TEX = 16, H_KV = 24, H_VERT = 32, H_PLANE = 40, H_LIGHT = 48, H_FACE = 52, H_TS = 60,
           H_NODE = 68, H_ACTOR = 76, H_POLY = 84, H_DIMMER = 92, H_DIMMAP = 100 };

    if (level_check(lv, err) != 0) return -1;
    at_light = (size_t *)malloc((size_t)lv->nface * sizeof *at_light);
    at_dim = (size_t *)malloc(((size_t)lv->ndimmap + 1) * sizeof *at_dim);
    if (at_light == NULL || at_dim == NULL) { free(at_light); free(at_dim); return NOMEM(err); }

#define HERE(field) ob_patch32(o, base + (field), (uint32_t)(o->n - base))
    ob_put(o, "VBM ", 4);
    ob_u16(o, 10); ob_u16(o, 5);
    ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->ntex); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->nkv); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->nvert); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->nplane); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->nface); ob_u32(o, 0); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->ntexsys); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->nnode); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->nactor); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->npoly); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->ndimmer); ob_u32(o, 0);
    ob_u32(o, (uint32_t)lv->ndimmap); ob_u32(o, 0);
    ob_u32(o, 0xffffffffu);

    HERE(H_TEX);
    for (i = 0; i < lv->ntex; i++) put_name(o, lv->tex[i]);
    HERE(H_KV);
    for (i = 0; i < lv->nkv; i++) { ob_name(o, lv->kv[i].key, LV_NAME); ob_name(o, lv->kv[i].value, LV_NAME); }
    HERE(H_VERT);
    for (i = 0; i < lv->nvert; i++) for (j = 0; j < 3; j++) ob_f32(o, lv->vert[i][j]);
    HERE(H_PLANE);
    for (i = 0; i < lv->nplane; i++) {
        for (j = 0; j < 3; j++) ob_f32(o, lv->plane[i].n[j]);
        ob_f32(o, lv->plane[i].d);
    }
    HERE(H_TS);
    for (i = 0; i < lv->ntexsys; i++) {
        for (j = 0; j < 3; j++) ob_f32(o, lv->texsys[i].m[j]);
        for (j = 0; j < 3; j++) ob_f32(o, lv->texsys[i].n[j]);
    }
    HERE(H_FACE);
    for (i = 0; i < lv->nface; i++) {
        const lv_face_t *f = &lv->face[i];
        ob_u16(o, (uint32_t)f->plane);
        ob_u32(o, f->flags);
        ob_u16(o, (uint32_t)f->texsys);
        ob_u16(o, (uint32_t)f->nv);
        for (j = 0; j < f->nv; j++) ob_u16(o, (uint32_t)f->v[j]);
        ob_put(o, f->color, (size_t)f->nv * 3);
        ob_u16(o, (uint32_t)-f->nd);
        ob_put(o, f->dim_color, (size_t)f->nd * (size_t)f->nv * 3);
        ob_u16(o, (uint32_t)f->texture);
        ob_u16(o, (uint32_t)f->su);
        ob_u16(o, (uint32_t)f->sv);
        ob_f32(o, f->ou);
        ob_f32(o, f->ov);
        for (j = 0; j < 3; j++) ob_f32(o, f->origin[j]);
        at_light[i] = o->n;
        ob_u32(o, 0);
    }
    HERE(H_NODE);
    for (i = 0; i < lv->nnode; i++) {
        const lv_node_t *k = &lv->node[i];
        ob_u16(o, (uint32_t)k->pos); ob_u16(o, (uint32_t)k->neg);
        ob_u16(o, (uint32_t)k->plane); ob_u16(o, (uint32_t)k->faces_below);
        ob_u16(o, (uint32_t)k->front[0]); ob_u16(o, (uint32_t)k->front[1]);
        ob_u16(o, (uint32_t)k->back[0]); ob_u16(o, (uint32_t)k->back[1]);
        ob_u16(o, (uint32_t)k->agree[0]); ob_u16(o, (uint32_t)k->agree[1]);
        ob_u16(o, (uint32_t)k->disagree[0]); ob_u16(o, (uint32_t)k->disagree[1]);
        for (j = 0; j < 10; j++) ob_u16(o, (uint32_t)k->box[j]);
    }
    HERE(H_ACTOR);
    for (i = 0; i < lv->nactor; i++) {
        const lv_actor_t *a = &lv->actor[i];
        ob_u32(o, (uint32_t)a->poly);
        for (j = 0; j < 3; j++) ob_f32(o, a->origin[j]);
        ob_u32(o, (uint32_t)a->nkv);
        for (j = 0; j < a->nkv; j++) ob_u32(o, (uint32_t)a->kv[j]);
    }
    HERE(H_POLY);
    for (i = 0; i < lv->npoly; i++) { ob_u16(o, (uint32_t)lv->poly[i].first); ob_u16(o, (uint32_t)lv->poly[i].count); }
    HERE(H_DIMMER);
    for (i = 0; i < lv->ndimmer; i++) {
        ob_u16(o, (uint32_t)lv->dimmer[i].first);
        ob_u16(o, (uint32_t)lv->dimmer[i].count);
        put_name(o, lv->dimmer[i].name);
    }
    HERE(H_DIMMAP);
    for (i = 0; i < lv->ndimmap; i++) {
        ob_u16(o, (uint32_t)lv->dimmap[i].face);
        ob_u16(o, (uint32_t)lv->dimmap[i].dimmer);
        at_dim[i] = o->n;
        ob_u32(o, 0);
    }
    HERE(H_LIGHT);
    for (i = 0; i < lv->nface; i++) {
        const lv_face_t *f = &lv->face[i];
        ob_patch32(o, at_light[i], (uint32_t)(o->n - base));
        ob_put(o, f->light, (size_t)f->su * (size_t)f->sv);
    }
    for (i = 0; i < lv->ndimmap; i++) {
        const lv_face_t *f = &lv->face[lv->dimmap[i].face];
        ob_patch32(o, at_dim[i], (uint32_t)(o->n - base));
        ob_put(o, lv->dimmap[i].light, (size_t)f->su * (size_t)f->sv);
    }
    ob_patch32(o, base + 8, (uint32_t)(o->n - base));
#undef HERE
    if (o->oom) r = NOMEM(err);
    else if (o->n - base > 0x7fffffff) r = tool_fail(err, "the level passes 2 GB");
    free(at_light);
    free(at_dim);
    return r;
}

static void get_name(char out[LV_NAME], const uint8_t *q)
{
    memcpy(out, q, LV_NAME);
    out[LV_NAME - 1] = '\0';
}

static void *copy(level_t *lv, const uint8_t *d, size_t n)
{
    void *p = arena_alloc(&lv->mem, n, 1);
    if (p && n) memcpy(p, d, n);
    return p;
}

int vbm_decode(const uint8_t *d, size_t n, level_t *lv, tool_err err)
{
    fmt_result_t r;
    const uint8_t *q;
    int i, j;

    memset(lv, 0, sizeof *lv);
    /* Checks the section arithmetic and every record's length. */
    if (vbm_validate(d, n, &r) != 0) return tool_fail(err, "%.250s", r.msg);
    lv->ntex = rds32(d + 12); lv->nkv = rds32(d + 20); lv->nvert = rds32(d + 28);
    lv->nplane = rds32(d + 36); lv->nface = rds32(d + 44); lv->ntexsys = rds32(d + 56);
    lv->nnode = rds32(d + 64); lv->nactor = rds32(d + 72); lv->npoly = rds32(d + 80);
    lv->ndimmer = rds32(d + 88); lv->ndimmap = rds32(d + 96);
    lv->tex = arena_alloc(&lv->mem, (size_t)lv->ntex, LV_NAME);
    lv->kv = NEW(lv, lv->nkv, lv_kv_t);
    lv->vert = arena_alloc(&lv->mem, (size_t)lv->nvert, 12);
    lv->plane = NEW(lv, lv->nplane, lv_plane_t);
    lv->texsys = NEW(lv, lv->ntexsys, lv_texsys_t);
    lv->face = NEW(lv, lv->nface, lv_face_t);
    lv->node = NEW(lv, lv->nnode, lv_node_t);
    lv->actor = NEW(lv, lv->nactor, lv_actor_t);
    lv->poly = NEW(lv, lv->npoly, lv_poly_t);
    lv->dimmer = NEW(lv, lv->ndimmer, lv_dimmer_t);
    lv->dimmap = NEW(lv, lv->ndimmap, lv_dimmap_t);
    if (!lv->tex || !lv->kv || !lv->vert || !lv->plane || !lv->texsys || !lv->face || !lv->node ||
        !lv->actor || !lv->poly || !lv->dimmer || !lv->dimmap) goto nomem;

    q = d + VBM_HEADER;
    for (i = 0; i < lv->ntex; i++, q += 32) get_name(lv->tex[i], q);
    for (i = 0; i < lv->nkv; i++, q += 64) { get_name(lv->kv[i].key, q); get_name(lv->kv[i].value, q + 32); }
    for (i = 0; i < lv->nvert; i++, q += 12) for (j = 0; j < 3; j++) lv->vert[i][j] = rdf32(q + 4 * j);
    for (i = 0; i < lv->nplane; i++, q += 16) {
        for (j = 0; j < 3; j++) lv->plane[i].n[j] = rdf32(q + 4 * j);
        lv->plane[i].d = rdf32(q + 12);
    }
    for (i = 0; i < lv->ntexsys; i++, q += 24)
        for (j = 0; j < 3; j++) { lv->texsys[i].m[j] = rdf32(q + 4 * j); lv->texsys[i].n[j] = rdf32(q + 12 + 4 * j); }
    for (i = 0; i < lv->nface; i++) {
        lv_face_t *f = &lv->face[i];
        size_t     px, off;
        f->plane = rds16(q); f->flags = rd32(q + 2); f->texsys = rds16(q + 6); f->nv = rds16(q + 8);
        q += 10;
        if ((f->v = NEW(lv, f->nv, int)) == NULL) goto nomem;
        for (j = 0; j < f->nv; j++, q += 2) f->v[j] = rds16(q);
        if ((f->color = copy(lv, q, (size_t)f->nv * 3)) == NULL) goto nomem;
        q += f->nv * 3;
        f->nd = -rds16(q);
        q += 2;
        if ((f->dim_color = copy(lv, q, (size_t)f->nd * (size_t)f->nv * 3)) == NULL) goto nomem;
        q += (size_t)f->nd * (size_t)f->nv * 3;
        f->texture = rds16(q); f->su = rds16(q + 2); f->sv = rds16(q + 4);
        f->ou = rdf32(q + 6); f->ov = rdf32(q + 10);
        for (j = 0; j < 3; j++) f->origin[j] = rdf32(q + 14 + 4 * j);
        off = rd32(q + 26);
        q += 30;
        px = (size_t)f->su * (size_t)f->sv;
        if (px != 0 && (off > n || px > n - off)) {
            tool_fail(err, "face %d: light map at %zu is outside the file", i, off);
            goto fail;
        }
        if ((f->light = copy(lv, px ? d + off : d, px)) == NULL) goto nomem;
    }
    for (i = 0; i < lv->nnode; i++, q += 44) {
        lv_node_t *k = &lv->node[i];
        int *const to[12] = { &k->pos, &k->neg, &k->plane, &k->faces_below, &k->front[0], &k->front[1],
                              &k->back[0], &k->back[1], &k->agree[0], &k->agree[1], &k->disagree[0], &k->disagree[1] };
        for (j = 0; j < 12; j++) *to[j] = rds16(q + 2 * j);
        for (j = 0; j < 10; j++) k->box[j] = rds16(q + 24 + 2 * j);
    }
    for (i = 0; i < lv->nactor; i++) {
        lv_actor_t *a = &lv->actor[i];
        a->poly = rds32(q);
        for (j = 0; j < 3; j++) a->origin[j] = rdf32(q + 4 + 4 * j);
        a->nkv = rds32(q + 16);
        q += 20;
        if ((a->kv = NEW(lv, a->nkv, int)) == NULL) goto nomem;
        for (j = 0; j < a->nkv; j++, q += 4) a->kv[j] = rds32(q);
    }
    for (i = 0; i < lv->npoly; i++, q += 4) { lv->poly[i].first = rds16(q); lv->poly[i].count = rds16(q + 2); }
    for (i = 0; i < lv->ndimmer; i++, q += 36) {
        lv->dimmer[i].first = rds16(q); lv->dimmer[i].count = rds16(q + 2); get_name(lv->dimmer[i].name, q + 4);
    }
    for (i = 0; i < lv->ndimmap; i++, q += 8) {
        lv_dimmap_t *m = &lv->dimmap[i];
        size_t off = rd32(q + 4), px;
        m->face = rds16(q); m->dimmer = rds16(q + 2);
        px = (size_t)lv->face[m->face].su * (size_t)lv->face[m->face].sv;
        if (px != 0 && (off > n || px > n - off)) {
            tool_fail(err, "dimmer map %d at %zu is outside the file", i, off);
            goto fail;
        }
        if ((m->light = copy(lv, px ? d + off : d, px)) == NULL) goto nomem;
    }
    if (level_check(lv, err) != 0) goto fail;
    return 0;
nomem:
    NOMEM(err);
fail:
    level_free(lv);
    return -1;
}

/* --- .ra3 / .rb3 ---------------------------------------------------------- */

/* The `transparency` bits of the text files and the face flags they become. */
static const uint32_t trans_flag[11] = {
    0x00000002, 0x00000004, 0x00080000, 0x00000800, 0x00100000, 0x00010000,
    0x00000080, 0x02000000, 0x04000000, 0x08000000, 0x00001000,
};

uint32_t level_face_flags(int transparency)
{
    uint32_t f = 0;
    int      i;
    for (i = 0; i < 11; i++) if (transparency >> i & 1) f |= trans_flag[i];
    return f;
}

static void open_table(outbuf_t *o, const char *title, int rows, int cols, const char *names)
{ ob_printf(o, "{\ntable %s %d %d %s\n", title, rows, cols, names); }

static int add_bin(outbuf_t *bin, outbuf_t *index, int *count, const uint8_t *d, size_t n)
{
    if (n == 0) return -1;
    ob_printf(index, " %d %zu %zu\n", *count, bin->n, n);
    ob_put(bin, d, n);
    return (*count)++;
}

int ra3_encode(const level_t *lv, const char *bin_name, outbuf_t *o, outbuf_t *bin, tool_err err)
{
    outbuf_t index = { 0 };
    int      i, j, k, blobs = 0, *used;

    if (level_check(lv, err) != 0) return -1;
    if (!text_clean(bin_name)) return tool_fail(err, "the file name holds a quote or a control character");
    used = (int *)calloc((size_t)lv->nface, sizeof *used);
    if (used == NULL) return NOMEM(err);
    ob_printf(o, "{\n    \"classname\" \"bsp-faces-light\"\n    \"version\" \"3\"\n");
    open_table(o, "textures", lv->ntex, 4, "index name transparent bin");
    for (i = 0; i < lv->ntex; i++) ob_printf(o, " %d \"%s\" 0 -1\n", i, lv->tex[i]);
    ob_printf(o, "}\n");
    open_table(o, "world_vertices", lv->nvert, 4, "index x y z");
    for (i = 0; i < lv->nvert; i++)
        ob_printf(o, " %d %.9g %.9g %.9g\n", i, (double)lv->vert[i][0], (double)lv->vert[i][1], (double)lv->vert[i][2]);
    ob_printf(o, "}\n");
    open_table(o, "planes", lv->nplane, 5, "index nx ny nz nDotp");
    for (i = 0; i < lv->nplane; i++) {
        const lv_plane_t *p = &lv->plane[i];
        ob_printf(o, " %d %.9g %.9g %.9g %.9g\n", i, (double)p->n[0], (double)p->n[1], (double)p->n[2], (double)p->d);
    }
    ob_printf(o, "}\n");
    /* The vectors are unit length already; `bad` keeps BSPBIN from scaling them
     * once more, which would change the last bit of some. P is not stored in
     * a .VBM and BSPBIN does not write it. */
    open_table(o, "texture_systems", lv->ntexsys, 16, "index bad texture orientation matches_orientation "
               "is_standard_scale is_standard_offset Mx My Mz Nx Ny Nz Px Py Pz");
    for (i = 0; i < lv->ntexsys; i++) {
        const lv_texsys_t *t = &lv->texsys[i];
        ob_printf(o, " %d 1 0 0 0 0 0 %.9g %.9g %.9g %.9g %.9g %.9g 0 0 0\n", i, (double)t->m[0], (double)t->m[1],
                  (double)t->m[2], (double)t->n[0], (double)t->n[1], (double)t->n[2]);
    }
    ob_printf(o, "}\n");
    open_table(o, "faces", lv->nface, 10, "index plane normal_agree texture texture_system light_map transparency "
               "nverts wverts... colors...");
    for (i = 0; i < lv->nface; i++) {
        const lv_face_t *f = &lv->face[i];
        int tr = 0;
        for (j = 0; j < 11; j++) if (f->flags & trans_flag[j]) tr |= 1 << j;
        if (level_face_flags(tr) != (f->flags & ~(LV_FF_FLOOR | LV_FF_DISAGREE))) {
            free(used);
            return tool_fail(err, "face %d: flags %08x have no text form", i, f->flags);
        }
        ob_printf(o, " %d %d %d %d %d %d %d %d", i, f->plane, !(f->flags & LV_FF_DISAGREE), f->texture,
                  f->texsys, i, tr, f->nv);
        for (j = 0; j < f->nv; j++) ob_printf(o, " %d", f->v[j]);
        for (j = 0; j < 3 * f->nv; j++) ob_printf(o, " %d", f->color[j]);
        ob_printf(o, "\n");
    }
    ob_printf(o, "}\n");
    open_table(o, "light_maps", lv->nface, 10, "index bad origin_u origin_v origin_x origin_y origin_z "
               "samples_u samples_v vamp_bin");
    for (i = 0; i < lv->nface; i++) {
        const lv_face_t *f = &lv->face[i];
        int b = add_bin(bin, &index, &blobs, f->light, (size_t)f->su * (size_t)f->sv);
        ob_printf(o, " %d %d %.9g %.9g %.9g %.9g %.9g %d %d %d\n", i, b < 0, (double)f->ou, (double)f->ov,
                  (double)f->origin[0], (double)f->origin[1], (double)f->origin[2], f->su, f->sv, b);
    }
    ob_printf(o, "}\n");
    open_table(o, "BspNodes", lv->nnode, 23, "index pos_child neg_child plane face_start_front face_num_front "
               "face_start_agree face_num_agree face_start_disagree face_num_disagree face_start_back "
               "face_num_back face_num_children bb_min_x bb_min_y bb_min_z bb_max_x bb_max_y bb_max_z "
               "bs_center_x bs_center_y bs_center_z bs_radius");
    for (i = 0; i < lv->nnode; i++) {
        const lv_node_t *n = &lv->node[i];
        ob_printf(o, " %d %d %d %d %d %d %d %d %d %d %d %d %d", i, n->pos, n->neg, n->plane, n->front[0], n->front[1],
                  n->agree[0], n->agree[1], n->disagree[0], n->disagree[1], n->back[0], n->back[1], n->faces_below);
        for (j = 0; j < 10; j++) ob_printf(o, " %d", n->box[j]);
        ob_printf(o, "\n");
    }
    ob_printf(o, "}\n");
    if (lv->npoly) {
        open_table(o, "PolyEntities", lv->npoly, 3, "index start_face num_face");
        for (i = 0; i < lv->npoly; i++) ob_printf(o, " %d %d %d\n", i, lv->poly[i].first, lv->poly[i].count);
        ob_printf(o, "}\n");
    }
    if (lv->ndimmer) {
        open_table(o, "Dimmers", lv->ndimmer, 4, "index start_dimmer_map num_dimmer_map name");
        for (i = 0; i < lv->ndimmer; i++)
            ob_printf(o, " %d %d %d \"%s\"\n", i, lv->dimmer[i].first, lv->dimmer[i].count, lv->dimmer[i].name);
        ob_printf(o, "}\n");
        open_table(o, "DimmerMaps", lv->ndimmap, 6, "index dimmer light_map bin_index ncolors colors...");
        for (i = 0; i < lv->ndimmap; i++) {
            const lv_dimmap_t *m = &lv->dimmap[i];
            const lv_face_t   *f = &lv->face[m->face];
            if (used[m->face] >= f->nd) {
                free(used);
                ob_free(&index);
                return tool_fail(err, "face %d has %d dimmer colour sets and more dimmer maps", m->face, f->nd);
            }
            k = 3 * f->nv * used[m->face]++;
            ob_printf(o, " %d %d %d %d %d", i, m->dimmer, m->face,
                      add_bin(bin, &index, &blobs, m->light, (size_t)f->su * (size_t)f->sv), f->nv);
            for (j = 0; j < 3 * f->nv; j++) ob_printf(o, " %d", f->dim_color[k + j]);
            ob_printf(o, "\n");
        }
        ob_printf(o, "}\n");
    }
    for (i = 0; i < lv->nface; i++)
        if (used[i] != lv->face[i].nd) {
            j = used[i];
            free(used);
            ob_free(&index);
            return tool_fail(err, "face %d has %d dimmer colour sets and %d dimmer maps", i, lv->face[i].nd, j);
        }
    free(used);
    ob_printf(o, "{\ntable \"!%s\" %d 3 index start length\n", bin_name, blobs);
    ob_put(o, index.p, index.n);
    ob_printf(o, "}\n}\n");
    if (index.oom) o->oom = 1;
    ob_free(&index);
    for (i = 0; i < lv->nactor; i++) {
        const lv_actor_t *a = &lv->actor[i];
        ob_printf(o, "{\n    \"classname\" \"%s\"\n    \"origin\" \"%.9g %.9g %.9g\"\n", a->poly >= 0 ? "polyentity" : "actor",
                  (double)a->origin[0], (double)a->origin[1], (double)a->origin[2]);
        if (a->poly >= 0) ob_printf(o, "    \"polyentityindex\" \"%d\"\n", a->poly);
        for (j = 0; j < a->nkv; j++) {
            const lv_kv_t *kv = &lv->kv[a->kv[j]];
            ob_printf(o, "    \"%s\" \"%s\"\n", kv->key, kv->value);
        }
        ob_printf(o, "}\n");
    }
    return o->oom || bin->oom ? NOMEM(err) : 0;
}

/* Column numbers of `names` (blank separated); a missing one is an error. */
static int columns(const tri_table_t *t, const char *names, int *out, tool_err err)
{
    char        one[40];
    size_t      n;
    for (; *names; names += n + (names[n] != '\0'), out++) {
        n = strcspn(names, " ");
        snprintf(one, sizeof one, "%.*s", (int)n, names);
        *out = tri_column(t, one);
        if (*out < 0) return tool_fail(err, "table %.60s has no column %s", t->title, one);
    }
    return 0;
}

static int ints(const tri_table_t *t, int row, const int *col, int n, int *out, tool_err err)
{
    int i;
    for (i = 0; i < n; i++) if (tri_int(t, row, col[i], 0, &out[i], err) != 0) return -1;
    return 0;
}

static int flts(const tri_table_t *t, int row, const int *col, int n, float *out, tool_err err)
{
    int i;
    for (i = 0; i < n; i++) if (tri_flt(t, row, col[i], 0, &out[i], err) != 0) return -1;
    return 0;
}

static int bytes(const tri_table_t *t, int row, int col, int first, int n, uint8_t *out, tool_err err)
{
    int i, v;
    for (i = 0; i < n; i++) {
        if (tri_int(t, row, col, first + i, &v, err) != 0) return -1;
        out[i] = (uint8_t)v;
    }
    return 0;
}

static int name_cell(const tri_table_t *t, int row, int col, char out[LV_NAME], tool_err err)
{
    const char *s;
    if (col >= t->row[row + 1] - t->row[row]) return tool_fail(err, "table %.60s, row %d: no name", t->title, row);
    s = t->cell[t->row[row] + col];
    if (strlen(s) > LV_NAME - 2)
        return tool_fail(err, "\"%.60s\" is longer than %d characters", s, LV_NAME - 2);
    memcpy(out, s, strlen(s) + 1);
    return 0;
}

typedef struct { const tri_table_t *t; int col[2]; const uint8_t *d; size_t n; } blobs_t;

/* A bin row as `want` bytes in the arena; -1 means none and gives zeros. */
static uint8_t *blob(level_t *lv, const blobs_t *b, int row, size_t want, tool_err err)
{
    int      v[2];
    uint8_t *p = (uint8_t *)arena_alloc(&lv->mem, want, 1);
    if (p == NULL) { NOMEM(err); return NULL; }
    if (want == 0 || row == -1) return p;
    if (b->t == NULL || row < 0 || row >= b->t->rows) { tool_fail(err, "there is no binary block %d", row); return NULL; }
    if (ints(b->t, row, b->col, 2, v, err) != 0) return NULL;
    if (v[1] < 0 || (size_t)v[1] != want || v[0] < 0 || (size_t)v[0] > b->n || want > b->n - (size_t)v[0]) {
        tool_fail(err, "binary block %d is %d bytes at %d; %zu bytes are needed and the file has %zu",
                  row, v[1], v[0], want, b->n);
        return NULL;
    }
    memcpy(p, b->d + v[0], want);
    return p;
}

int level_actors(level_t *lv, const tri_entity_t *first, tool_err err)
{
    /* Keys the record itself carries, or that only the light compiler reads. */
    static const char *const skip[] = { "cast_shadows", "classname", "origin", "polyentityindex", "rcv_shadows" };
    const tri_entity_t *e;
    const tri_kv_t     *k;
    int     n = 0, pairs = 0, i;

    for (e = first; e; e = e->next) {
        const char *c = tri_value(e, "classname");
        if (c == NULL || (strcmp(c, "polyentity") != 0 && strcmp(c, "actor") != 0)) continue;
        n++;
        for (k = e->kv; k; k = k->next) pairs++;
    }
    lv->nactor = lv->nkv = 0;
    lv->actor = NEW(lv, n, lv_actor_t);
    lv->kv = NEW(lv, pairs, lv_kv_t);
    if (lv->actor == NULL || lv->kv == NULL) return NOMEM(err);
    for (e = first; e; e = e->next) {
        const char *c = tri_value(e, "classname"), *v;
        lv_actor_t *a = &lv->actor[lv->nactor];
        int         count = 0;
        if (c == NULL || (strcmp(c, "polyentity") != 0 && strcmp(c, "actor") != 0)) continue;
        a->poly = -1;
        if (c[0] == 'p') {
            v = tri_value(e, "polyentityindex");
            if (v == NULL || parse_i32(v, 0, lv->npoly - 1, &a->poly) != 0)
                return tool_fail(err, "line %d: polyentity without a valid polyentityindex", e->line);
        }
        v = tri_value(e, "origin");
        if (v == NULL || parse_floats(v, a->origin, 3) != 0)
            return tool_fail(err, "line %d: %s without a valid origin", e->line, c);
        for (k = e->kv; k; k = k->next) count++;
        a->kv = NEW(lv, count, int);
        if (a->kv == NULL) return NOMEM(err);
        for (k = e->kv; k; k = k->next) {
            for (i = 0; i < 5; i++) if (strcmp(k->key, skip[i]) == 0) break;
            if (i < 5) continue;
            if (strlen(k->key) >= LV_NAME || strlen(k->value) >= LV_NAME)
                return tool_fail(err, "line %d: \"%.40s\" \"%.60s\" is over %d characters", e->line, k->key, k->value, LV_NAME - 1);
            for (i = 0; i < lv->nkv; i++)
                if (strcmp(lv->kv[i].key, k->key) == 0 && strcmp(lv->kv[i].value, k->value) == 0) break;
            if (i == lv->nkv) {
                memcpy(lv->kv[i].key, k->key, strlen(k->key));      /* zero-filled block */
                memcpy(lv->kv[i].value, k->value, strlen(k->value));
                lv->nkv++;
            }
            a->kv[a->nkv++] = i;
        }
        lv->nactor++;
    }
    return 0;
}

/* The original writes a box as the ceiling of each number, cut to 16 bits. */
static int box_short(float f)
{ return f > 32767.0f ? 32767 : f < -32767.0f ? -32767 : (int)ceilf(f); }

static int unit(float v[3])
{
    double l = sqrt((double)v[0] * v[0] + (double)v[1] * v[1] + (double)v[2] * v[2]);
    int    i;
    if (!(l > 0.0)) return -1;
    for (i = 0; i < 3; i++) v[i] = (float)(v[i] / l);
    return 0;
}

static int need(const tri_entity_t *e, const char *title, const tri_table_t **t, int *n, tool_err err)
{
    *t = tri_table(e, title);
    if (*t == NULL || (*t)->rows < 1) return tool_fail(err, "table %s is missing or empty", title);
    *n = (*t)->rows;
    return 0;
}

static int ra3_tables(level_t *lv, const tri_entity_t *e, const uint8_t *bin, size_t binlen, tool_err err)
{
    const tri_table_t *t, *lm;
    blobs_t b = { 0 };
    int     c[24], lc[9], v[24], i, j, nlm = 0;

    b.d = bin;
    b.n = binlen;
    for (t = e->table; t; t = t->next) if (t->title[0] == '!') { b.t = t; break; }
    if (b.t && columns(b.t, "start length", b.col, err) != 0) return -1;

    if (need(e, "textures", &t, &lv->ntex, err) != 0 || columns(t, "name", c, err) != 0) return -1;
    if ((lv->tex = arena_alloc(&lv->mem, (size_t)lv->ntex, LV_NAME)) == NULL) return NOMEM(err);
    for (i = 0; i < lv->ntex; i++) if (name_cell(t, i, c[0], lv->tex[i], err) != 0) return -1;

    if (need(e, "world_vertices", &t, &lv->nvert, err) != 0 || columns(t, "x y z", c, err) != 0) return -1;
    if ((lv->vert = arena_alloc(&lv->mem, (size_t)lv->nvert, 12)) == NULL) return NOMEM(err);
    for (i = 0; i < lv->nvert; i++) if (flts(t, i, c, 3, lv->vert[i], err) != 0) return -1;

    if (need(e, "planes", &t, &lv->nplane, err) != 0 || columns(t, "nx ny nz nDotp", c, err) != 0) return -1;
    if ((lv->plane = NEW(lv, lv->nplane, lv_plane_t)) == NULL) return NOMEM(err);
    for (i = 0; i < lv->nplane; i++)
        if (flts(t, i, c, 3, lv->plane[i].n, err) != 0 || flts(t, i, c + 3, 1, &lv->plane[i].d, err) != 0) return -1;

    if (need(e, "texture_systems", &t, &lv->ntexsys, err) != 0 ||
        columns(t, "bad Mx My Mz Nx Ny Nz", c, err) != 0) return -1;
    if ((lv->texsys = NEW(lv, lv->ntexsys, lv_texsys_t)) == NULL) return NOMEM(err);
    for (i = 0; i < lv->ntexsys; i++) {
        lv_texsys_t *s = &lv->texsys[i];
        if (ints(t, i, c, 1, v, err) != 0 || flts(t, i, c + 1, 3, s->m, err) != 0 || flts(t, i, c + 4, 3, s->n, err) != 0) return -1;
        if (!v[0] && (unit(s->m) != 0 || unit(s->n) != 0))
            return tool_fail(err, "texture system %d has a zero vector and is not marked bad", i);
    }

    if (need(e, "light_maps", &lm, &nlm, err) != 0 ||
        columns(lm, "origin_u origin_v origin_x origin_y origin_z samples_u samples_v vamp_bin", lc, err) != 0) return -1;
    if (need(e, "faces", &t, &lv->nface, err) != 0 ||
        columns(t, "plane normal_agree texture texture_system light_map nverts wverts...", c, err) != 0) return -1;
    c[7] = tri_column(t, "transparency");                 /* older files lack it */
    if ((lv->face = NEW(lv, lv->nface, lv_face_t)) == NULL) return NOMEM(err);
    for (i = 0; i < lv->nface; i++) {
        lv_face_t *f = &lv->face[i];
        float      o[5];
        int        s[3], tr = 0;
        if (ints(t, i, c, 6, v, err) != 0 || (c[7] >= 0 && ints(t, i, c + 7, 1, &tr, err) != 0)) return -1;
        f->plane = v[0]; f->texture = v[2]; f->texsys = v[3]; f->nv = v[5];
        f->flags = level_face_flags(tr) | (v[1] ? 0 : LV_FF_DISAGREE);
        if (f->nv < 3 || f->nv > IDX_MAX) return tool_fail(err, "face %d has %d vertices", i, f->nv);
        if (v[4] < 0 || v[4] >= nlm) return tool_fail(err, "face %d: no light map %d", i, v[4]);
        if (f->plane < 0 || f->plane >= lv->nplane) return tool_fail(err, "face %d: no plane %d", i, f->plane);
        level_floor_flag(lv, f);
        f->v = NEW(lv, f->nv, int);
        f->color = NEW(lv, f->nv * 3, uint8_t);
        if (f->v == NULL || f->color == NULL) return NOMEM(err);
        for (j = 0; j < f->nv; j++) if (tri_int(t, i, c[6], j, &f->v[j], err) != 0) return -1;
        if (bytes(t, i, c[6], f->nv, 3 * f->nv, f->color, err) != 0) return -1;
        if (flts(lm, v[4], lc, 5, o, err) != 0 || ints(lm, v[4], lc + 5, 3, s, err) != 0) return -1;
        f->ou = o[0]; f->ov = o[1];
        memcpy(f->origin, o + 2, sizeof f->origin);
        f->su = s[0]; f->sv = s[1];
        if (f->su < 0 || f->sv < 0 || f->su > IDX_MAX || f->sv > IDX_MAX)
            return tool_fail(err, "light map %d is %dx%d", v[4], f->su, f->sv);
        if ((size_t)f->su * (size_t)f->sv > binlen && s[2] != -1)
            return tool_fail(err, "light map %d, %dx%d, is larger than the binary file", v[4], f->su, f->sv);
        if ((f->light = blob(lv, &b, s[2], (size_t)f->su * (size_t)f->sv, err)) == NULL) return -1;
    }

    if (need(e, "BspNodes", &t, &lv->nnode, err) != 0 ||
        columns(t, "pos_child neg_child plane face_num_children face_start_front face_num_front "
                "face_start_back face_num_back face_start_agree face_num_agree face_start_disagree "
                "face_num_disagree bb_min_x bb_min_y bb_min_z bb_max_x bb_max_y bb_max_z bs_center_x "
                "bs_center_y bs_center_z bs_radius", c, err) != 0) return -1;
    if ((lv->node = NEW(lv, lv->nnode, lv_node_t)) == NULL) return NOMEM(err);
    for (i = 0; i < lv->nnode; i++) {
        lv_node_t *k = &lv->node[i];
        float      box[10];
        if (ints(t, i, c, 12, v, err) != 0 || flts(t, i, c + 12, 10, box, err) != 0) return -1;
        k->pos = v[0]; k->neg = v[1]; k->plane = v[2]; k->faces_below = v[3];
        for (j = 0; j < 2; j++) {
            k->front[j] = v[4 + j]; k->back[j] = v[6 + j]; k->agree[j] = v[8 + j]; k->disagree[j] = v[10 + j];
        }
        for (j = 0; j < 10; j++) k->box[j] = box_short(box[j]);
    }

    if ((t = tri_table(e, "PolyEntities")) != NULL && t->rows > 0) {
        if (columns(t, "start_face num_face", c, err) != 0) return -1;
        lv->npoly = t->rows;
        if ((lv->poly = NEW(lv, lv->npoly, lv_poly_t)) == NULL) return NOMEM(err);
        for (i = 0; i < lv->npoly; i++) {
            if (ints(t, i, c, 2, v, err) != 0) return -1;
            lv->poly[i].first = v[0]; lv->poly[i].count = v[1];
        }
    }
    if ((t = tri_table(e, "Dimmers")) != NULL && t->rows > 0) {
        if (columns(t, "start_dimmer_map num_dimmer_map name", c, err) != 0) return -1;
        lv->ndimmer = t->rows;
        if ((lv->dimmer = NEW(lv, lv->ndimmer, lv_dimmer_t)) == NULL) return NOMEM(err);
        for (i = 0; i < lv->ndimmer; i++) {
            if (ints(t, i, c, 2, v, err) != 0 || name_cell(t, i, c[2], lv->dimmer[i].name, err) != 0) return -1;
            lv->dimmer[i].first = v[0]; lv->dimmer[i].count = v[1];
        }
    }
    if ((t = tri_table(e, "DimmerMaps")) != NULL && t->rows > 0) {
        int col = tri_column(t, "colors...");
        if (columns(t, "dimmer light_map bin_index", c, err) != 0) return -1;
        c[3] = tri_column(t, "ncolors");
        lv->ndimmap = t->rows;
        if ((lv->dimmap = NEW(lv, lv->ndimmap, lv_dimmap_t)) == NULL) return NOMEM(err);
        for (i = 0; i < lv->ndimmap; i++) {
            if (ints(t, i, c, 2, v, err) != 0) return -1;
            if (v[1] < 0 || v[1] >= lv->nface) return tool_fail(err, "dimmer map %d: no face %d", i, v[1]);
            lv->dimmap[i].dimmer = v[0];
            lv->dimmap[i].face = v[1];
            lv->face[v[1]].nd++;
        }
        for (i = 0; i < lv->nface; i++) {
            lv_face_t *f = &lv->face[i];
            if ((f->dim_color = NEW(lv, (size_t)f->nd * (size_t)f->nv * 3, uint8_t)) == NULL) return NOMEM(err);
            f->nd = 0;
        }
        for (i = 0; i < lv->ndimmap; i++) {
            lv_dimmap_t *m = &lv->dimmap[i];
            lv_face_t   *f = &lv->face[m->face];
            int          nc = 0;
            if (ints(t, i, c + 2, 1, v, err) != 0 || (c[3] >= 0 && ints(t, i, c + 3, 1, &nc, err) != 0)) return -1;
            if ((m->light = blob(lv, &b, v[0], (size_t)f->su * (size_t)f->sv, err)) == NULL) return -1;
            /* A row for another vertex count stays black, as in the original. */
            if (nc == f->nv && col >= 0 &&
                bytes(t, i, col, 0, 3 * nc, f->dim_color + (size_t)f->nd * (size_t)f->nv * 3, err) != 0) return -1;
            f->nd++;
        }
    }
    return 0;
}

int ra3_decode(const char *txt, size_t len, const uint8_t *bin, size_t binlen, level_t *lv, tool_err err)
{
    tri_t               t;
    const tri_entity_t *e;
    const char         *v;
    int                 r;

    memset(lv, 0, sizeof *lv);
    if (tri_parse(txt, len, &t, err) != 0) return -1;
    for (e = t.first; e; e = e->next)
        if ((v = tri_value(e, "classname")) != NULL && strcmp(v, "bsp-faces-light") == 0) break;
    if (e == NULL) {
        r = tool_fail(err, "no bsp-faces-light entity: not a .ra3 file");
    } else if ((v = tri_value(e, "version")) == NULL || strcmp(v, "3") != 0) {
        r = tool_fail(err, "line %d: version is %.40s, 3 is needed", e->line, v ? v : "missing");
    } else {
        r = ra3_tables(lv, e, bin, binlen, err);
        if (r == 0) r = level_actors(lv, t.first, err);
        if (r == 0) r = level_check(lv, err);
    }
    tri_free(&t);
    if (r != 0) level_free(lv);
    return r;
}
