/* bsp.c — see bsp.h.
 * Provenance: spec-derived, see bsp.h. */
#include "bsp.h"

#include "geom.h"
#include "tri.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

#define COORD_MAX   60000.0       /* the compiled file keeps boxes in 16 bits */
#define AREA_MAX    36000000.0
#define DOWN_Z      (-0.708)      /* world faces steeper than this are dropped */
#define TRI_MAX     1000000
#define TEXEL       (1.0 / 64.0)  /* scale of a mapping that had to be made up */

typedef struct { double at[3], n[3], uv[2]; } corner_t;

typedef struct {
    corner_t c[3];                /* clockwise seen from the visible side */
    double   normal[3], area;     /* towards the visible side */
    float    ambient[3];
    uint32_t smooth;
    int      plane, agree, tex, entity, hint, cast, receive, trans, lit;
} btri_t;

typedef struct { double n[3], d; int hint, touched, out; } bplane_t;

typedef struct {
    int    plane, pos, neg, first[2], num[2];       /* agree, disagree */
    int    parent, below, depth;
    double box[10];
} bnode_t;

typedef struct { int *t, n, parent, side; } job_t;

typedef struct {
    btri_t      *tri;
    int          ntri, captri;
    bplane_t    *plane;
    int          nplane, capplane;
    bnode_t     *node;
    int          nnode, capnode;
    int         *order;           /* triangles as they leave the tree */
    int          norder, caporder;
    const char **tex;
    int          ntex, captex;
    const char **ent;
    int          nent, capent;
    const tri_entity_t **pass;    /* entities copied to the output */
    int         *pass_index;      /* polyentityindex to add, or -1 */
    int          npass, cappass, cappass2;
    const bsp_opts_t *opt;
    bsp_stats_t *st;
} bsp_t;

static int nomem(tool_err err) { return tool_fail(err, "out of memory"); }

int texture_axes(double at[3][3], double uv[3][2], const double normal[3],
                 double m[3], double n[3], double p[3])
{
    double e1[3], e2[3], b[3];
    v_sub(at[1], at[0], e1);
    v_sub(at[2], at[0], e2);
    b[0] = uv[1][0] - uv[0][0]; b[1] = uv[2][0] - uv[0][0]; b[2] = 0.0;
    if (!solve3(e1, e2, normal, b, m)) return 0;
    b[0] = uv[1][1] - uv[0][1]; b[1] = uv[2][1] - uv[0][1];
    if (!solve3(e1, e2, normal, b, n)) return 0;
    b[0] = v_dot(m, at[0]) - uv[0][0];
    b[1] = v_dot(n, at[0]) - uv[0][1];
    b[2] = v_dot(normal, at[0]);
    return solve3(m, n, normal, b, p);
}

/* --- reading -------------------------------------------------------------- */

static int intern(const char ***list, int *n, int *cap, const char *s)
{
    int i;
    for (i = 0; i < *n; i++) if (str_ieq((*list)[i], s)) return i;
    if (array_room((void **)list, *n, cap, sizeof **list) != 0) return -1;
    (*list)[*n] = s;
    return (*n)++;
}

/* The value of an optional whole-number key. */
static int key_int(const tri_entity_t *e, const char *key, int absent, int *out, tool_err err)
{
    const char *v = tri_value(e, key);
    int32_t     x;
    *out = absent;
    if (v == NULL) return 0;
    if (parse_i32(v, INT32_MIN, INT32_MAX, &x) != 0)
        return tool_fail(err, "line %d: \"%.40s\" \"%.60s\" is not a whole number", e->line, key, v);
    *out = x;
    return 0;
}

static int read_faces(bsp_t *b, const tri_entity_t *e, const btri_t *proto, tool_err err)
{
    static const char *const names[19] = { "vert0", "vert1", "vert2", "texture", "nx", "ny", "nz",
        "u0", "v0", "u1", "v1", "u2", "v2", "smoothing_group", "ambient_r", "ambient_g", "ambient_b" };
    const tri_table_t *vt = tri_table(e, "vertices"), *ft = tri_table(e, "faces");
    int     c[17], x[3], first = 0, i, j, k;

    if (vt == NULL || ft == NULL || ft->rows == 0) return 0;
    x[0] = tri_column(vt, "x"); x[1] = tri_column(vt, "y"); x[2] = tri_column(vt, "z");
    if (x[0] < 0 || x[1] < 0 || x[2] < 0) return tool_fail(err, "line %d: the vertices table needs x, y and z", e->line);
    if (vt->rows > 0 && (i = tri_column(vt, "index")) >= 0 && tri_int(vt, 0, i, 0, &first, err) != 0) return -1;
    for (i = 0; i < 17; i++) c[i] = tri_column(ft, names[i]);
    for (i = 0; i < 7; i++) if (c[i] < 0) return tool_fail(err, "line %d: the faces table has no column %s", e->line, names[i]);
    for (i = 0; i < ft->rows; i++) {
        btri_t *t;
        float   f[3], uv[3][2] = { { 0 } };
        double  e1[3], e2[3], given[3];
        int     v[3], col = c[3], sg = 0;
        int64_t row;
        const char *name;

        if (b->ntri >= TRI_MAX) return tool_fail(err, "more than %d triangles", TRI_MAX);
        if (array_room((void **)&b->tri, b->ntri, &b->captri, sizeof *b->tri) != 0) return nomem(err);
        t = &b->tri[b->ntri];
        *t = *proto;
        for (j = 0; j < 3; j++) {
            if (tri_int(ft, i, c[j], 0, &v[j], err) != 0) return -1;
            row = (int64_t)v[j] - first;
            if (row < 0 || row >= vt->rows)
                return tool_fail(err, "line %d: face %d uses vertex %d, which is not in the entity", e->line, i, v[j]);
            for (k = 0; k < 3; k++) {
                if (tri_flt(vt, (int)row, x[k], 0, &f[k], err) != 0) return -1;
                if (fabs(f[k]) > COORD_MAX) return tool_fail(err, "line %d: vertex %d is out of range", e->line, v[j]);
                t->c[j].at[k] = f[k];
            }
            if (tri_flt(ft, i, c[4 + j], 0, &f[0], err) != 0) return -1;
            given[j] = f[0];
        }
        if (col >= ft->row[i + 1] - ft->row[i]) return tool_fail(err, "line %d: face %d has no texture", e->line, i);
        name = ft->cell[ft->row[i] + col];
        if (name[0] == '\0' || strlen(name) > 30 || strchr(name, ' ') || !text_clean(name))
            return tool_fail(err, "line %d: face %d: bad texture name \"%.40s\"", e->line, i, name);
        if (str_ieq(name, "bsphint")) t->hint = 1;
        if ((t->tex = intern(&b->tex, &b->ntex, &b->captex, name)) < 0) return nomem(err);
        /* Untextured faces come as rows without the six coordinates. */
        if (c[7] >= 0 && c[12] >= 0 && c[12] < ft->row[i + 1] - ft->row[i])
            for (j = 0; j < 3; j++)
                if (tri_flt(ft, i, c[7 + 2 * j], 0, &uv[j][0], err) != 0 ||
                    tri_flt(ft, i, c[8 + 2 * j], 0, &uv[j][1], err) != 0) return -1;
        for (j = 0; j < 3; j++) {                  /* the exporter counts v upwards */
            t->c[j].uv[0] = uv[j][0];
            t->c[j].uv[1] = 1.0 - (double)uv[j][1];
        }
        if (c[13] >= 0 && tri_int(ft, i, c[13], 0, &sg, err) != 0) return -1;
        t->smooth = (uint32_t)sg;
        for (j = 0; j < 3 && c[14] >= 0; j++) if (tri_flt(ft, i, c[14 + j], 0, &t->ambient[j], err) != 0) return -1;
        v_sub(t->c[1].at, t->c[0].at, e1);
        v_sub(t->c[2].at, t->c[0].at, e2);
        v_cross(e1, e2, t->normal);
        t->area = v_unit(t->normal) / 2.0;
        if (v_dot(t->normal, given) < 0.0) b->st->misnamed++;
        { corner_t s = t->c[0]; t->c[0] = t->c[1]; t->c[1] = s; }
        b->ntri++;
    }
    return 0;
}

static int read_ra1(bsp_t *b, const tri_t *in, tool_err err)
{
    const tri_entity_t *e = in->first;
    const char *c = tri_value(e, "classname"), *v = tri_value(e, "version");

    if (c == NULL || strcmp(c, "maxexport") != 0) return tool_fail(err, "the first entity is not maxexport: not a .ra1 file");
    if (v == NULL || strcmp(v, "3") != 0) return tool_fail(err, "version is %.40s, 3 is needed", v ? v : "missing");
    for (e = e->next; e; e = e->next) {
        int world, poly, index = -1, pass = 1;
        c = tri_value(e, "classname");
        world = c && strcmp(c, "world") == 0;
        poly = c && strcmp(c, "polyentity") == 0;
        if (world || poly) {
            btri_t t;
            int    keep, nodraw;
            memset(&t, 0, sizeof t);
            t.entity = -1;
            pass = 0;
            if (poly) {
                /* Pieces with one name are one object; the first one's keys count. */
                const char *name = tri_value(e, "name");
                int before = b->nent;
                if (name == NULL) name = "";
                if (name[0] != '\0') {
                    t.entity = intern(&b->ent, &b->nent, &b->capent, name);
                } else if (array_room((void **)&b->ent, b->nent, &b->capent, sizeof *b->ent) == 0) {
                    b->ent[b->nent] = "\n";                 /* equal to no name */
                    t.entity = b->nent++;
                }
                if (t.entity < 0) return nomem(err);
                if (b->nent > before) { pass = 1; index = t.entity; }
            }
            v = tri_value(e, "type");
            t.hint = v != NULL && strcmp(v, "bsphint") == 0;
            if (key_int(e, "cast_shadows", 1, &t.cast, err) != 0 || key_int(e, "rcv_shadows", 1, &t.receive, err) != 0 ||
                key_int(e, "transparency", 0, &t.trans, err) != 0 || key_int(e, "keep_down_faces", 0, &keep, err) != 0 ||
                key_int(e, "lightmap", 1, &t.lit, err) != 0 || key_int(e, "nodraw", 0, &nodraw, err) != 0) return -1;
            if (nodraw) t.trans |= 1024;
            if (t.trans & 1024) t.cast = t.receive = t.lit = 0;
            t.agree = keep || poly || b->opt->keep_down;    /* until planes exist */
            if (read_faces(b, e, &t, err) != 0) return -1;
        }
        if (pass) {
            const tri_kv_t *kv;
            for (kv = e->kv; kv; kv = kv->next)
                if (!text_clean(kv->key) || !text_clean(kv->value))
                    return tool_fail(err, "line %d: a key or value holds a quote or a control character", e->line);
            if (array_room((void **)&b->pass, b->npass, &b->cappass, sizeof *b->pass) != 0 ||
                array_room((void **)&b->pass_index, b->npass, &b->cappass2, sizeof *b->pass_index) != 0) return nomem(err);
            b->pass[b->npass] = e;
            b->pass_index[b->npass++] = index;
        }
    }
    b->st->read = b->ntri;
    b->st->polyentities = b->nent;
    return b->ntri ? 0 : tool_fail(err, "the file holds no triangle");
}

/* --- filtering, planes, normals ------------------------------------------- */

/* Too small or too thin to survive welding at one unit. */
static int is_bad(const corner_t c[3])
{
    double mn = DBL_MAX, mx = 0.0, peri = 0.0, a[3], b[3], n[3], area;
    int    i;
    for (i = 0; i < 3; i++) {
        double e[3], l;
        v_sub(c[(i + 1) % 3].at, c[i].at, e);
        l = v_len(e);
        if (l < mn) mn = l;
        if (l > mx) mx = l;
        peri += l;
    }
    if (mn < EPS_WORLD || mn < mx / 1000.0) return 1;
    v_sub(c[1].at, c[0].at, a);
    v_sub(c[2].at, c[0].at, b);
    v_cross(a, b, n);
    area = v_len(n) / 2.0;
    return area < 1.0 || peri > 10.0 * area;
}

static int find_plane(bsp_t *b, btri_t *t, tool_err err)
{
    double d = v_dot(t->normal, t->c[0].at);
    int    i;
    for (i = 0; i < b->nplane; i++) {
        double c = v_dot(b->plane[i].n, t->normal);
        if (1.0 - fabs(c) > 1e-6 || fabs((c < 0 ? -d : d) - b->plane[i].d) >= EPS_WORLD / 2.0) continue;
        break;
    }
    if (i == b->nplane) {
        if (array_room((void **)&b->plane, i, &b->capplane, sizeof *b->plane) != 0) return nomem(err);
        memset(&b->plane[i], 0, sizeof b->plane[i]);
        memcpy(b->plane[i].n, t->normal, sizeof t->normal);
        b->plane[i].d = d;
        b->nplane++;
    }
    if (t->hint) b->plane[i].hint = 1;
    t->plane = i;
    t->agree = v_dot(b->plane[i].n, t->normal) > 0.0;
    return 0;
}

/* A face whose coordinates do not give two usable axes gets a plain mapping
 * along the level axes, one texel of a 64-texel texture per unit. */
static void repair_mapping(bsp_t *b, btri_t *t)
{
    double at[3][3], uv[3][2], m[3], n[3], p[3], a[3] = { 0, 0, 0 }, c[3] = { 0, 0, 0 };
    int    i, k = 0;

    for (i = 0; i < 3; i++) { memcpy(at[i], t->c[i].at, sizeof at[i]); memcpy(uv[i], t->c[i].uv, sizeof uv[i]); }
    if (texture_axes(at, uv, b->plane[t->plane].n, m, n, p) &&
        v_unit(m) > 6e-5 && v_unit(n) > 6e-5 && v_dot(m, n) <= 0.1) return;
    for (i = 1; i < 3; i++) if (fabs(t->normal[i]) > fabs(t->normal[k])) k = i;
    a[k == 2 ? 1 : 2] = 1.0;                       /* m before turning it */
    c[k == 0 ? 1 : 0] = 1.0;
    v_cross(a, t->normal, m);
    v_cross(c, t->normal, n);
    v_unit(m);
    v_unit(n);
    for (i = 0; i < 3; i++) {
        t->c[i].uv[0] = v_dot(t->c[i].at, m) * TEXEL;
        t->c[i].uv[1] = v_dot(t->c[i].at, n) * TEXEL;
    }
    b->st->repaired++;
}

static uint32_t cell_of(const double at[3], int dx, int dy, int dz)
{
    uint32_t h = (uint32_t)((int)floor(at[0]) + dx) * 73856093u ^ (uint32_t)((int)floor(at[1]) + dy) * 19349663u ^
                 (uint32_t)((int)floor(at[2]) + dz) * 83492791u;
    return h ^ h >> 16;
}

/* Corner normals: the mean over the corners at the same place whose faces share
 * a smoothing group (or both have none) and differ by less than about 60 deg.
 * Corners are found through a hash of one-unit cells. */
static int smooth_normals(bsp_t *b, tool_err err)
{
    uint32_t mask = 1;
    int      n = b->ntri * 3, i, j, x;
    int     *head, *next;

    while (mask < (uint32_t)n) mask *= 2;
    head = (int *)malloc((size_t)mask * sizeof *head);
    next = (int *)malloc((size_t)n * sizeof *next);
    if (head == NULL || next == NULL) { free(head); free(next); return nomem(err); }
    for (i = 0; i < (int)mask; i++) head[i] = -1;
    mask--;
    for (i = n - 1; i >= 0; i--) {
        uint32_t h = cell_of(b->tri[i / 3].c[i % 3].at, 0, 0, 0) & mask;
        next[i] = head[h];
        head[h] = i;
    }
    for (i = 0; i < n; i++) {
        btri_t  *t = &b->tri[i / 3];
        double   sum[3] = { 0, 0, 0 };
        uint32_t seen[27];
        int      ns = 0;
        for (x = 0; x < 27; x++) {
            uint32_t h = cell_of(t->c[i % 3].at, x % 3 - 1, x / 3 % 3 - 1, x / 9 - 1) & mask;
            for (j = 0; j < ns && seen[j] != h; j++) {}
            if (j < ns) continue;                  /* two cells, one chain */
            seen[ns++] = h;
            for (j = head[h]; j >= 0; j = next[j]) {
                const btri_t *o = &b->tri[j / 3];
                double e[3];
                v_sub(o->c[j % 3].at, t->c[i % 3].at, e);
                if (v_dot(e, e) > EPS_WORLD * EPS_WORLD) continue;
                if ((t->smooth | o->smooth) != 0 && (t->smooth & o->smooth) == 0) continue;
                if (v_dot(t->normal, o->normal) < 0.49) continue;
                v_mad(sum, 1.0, o->normal, sum);
            }
        }
        if (v_unit(sum) < 1e-4) memcpy(sum, t->normal, sizeof sum);
        memcpy(t->c[i % 3].n, sum, sizeof sum);
    }
    free(head);
    free(next);
    return 0;
}

static int prepare(bsp_t *b, tool_err err)
{
    int i, n = 0;
    for (i = 0; i < b->ntri; i++) {
        btri_t t = b->tri[i];
        if (is_bad(t.c) || (t.area > AREA_MAX && t.lit)) { b->st->bad++; continue; }
        if (t.normal[2] < DOWN_Z && !t.agree && !t.hint) { b->st->down++; continue; }
        if (find_plane(b, &t, err) != 0) return -1;
        if (!t.hint) repair_mapping(b, &t);
        b->tri[n++] = t;
    }
    b->ntri = n;
    if (n == 0) return tool_fail(err, "no usable triangle is left: %d too small, large or thin, %d facing down",
                                 b->st->bad, b->st->down);
    return smooth_normals(b, err);
}

/* --- the tree ------------------------------------------------------------- */

enum { S_ON, S_POS, S_NEG, S_SPLIT };

static int side_of(const bsp_t *b, int pi, const btri_t *t)
{
    const bplane_t *p = &b->plane[pi];
    int    i, pos = 0, neg = 0;
    double sum = 0.0;
    if (t->plane == pi) return S_ON;
    for (i = 0; i < 3; i++) {
        double d = v_dot(t->c[i].at, p->n) - p->d;
        sum += d;
        if (d > EPS_WORLD) pos = 1;
        else if (d < -EPS_WORLD) neg = 1;
    }
    if (pos && neg) return S_SPLIT;
    if (pos) return S_POS;
    if (neg) return S_NEG;
    /* Within one unit everywhere: the same surface if it also faces the same
     * way, else a sliver that has to go to one side. */
    if (fabs(v_dot(t->normal, p->n)) > 0.9) return S_ON;
    return sum >= 0.0 ? S_POS : S_NEG;
}

/* The plane of the next node, or -1 when only hint triangles are left; -2 = no
 * memory. */
static int choose_plane(bsp_t *b, const int *set, int n)
{
    int   *cand, nc = 0, i, k, best = -1, cut_best = INT32_MAX, hints = 0, solid = 0;
    double score_best = -1.0;

    cand = (int *)malloc((size_t)n * sizeof *cand);
    if (cand == NULL) return -2;
    for (i = 0; i < n; i++) {
        const btri_t *t = &b->tri[set[i]];
        bplane_t     *p = &b->plane[t->plane];
        solid |= !t->hint;
        if (p->touched) continue;
        p->touched = 1;
        cand[nc++] = t->plane;
        hints |= p->hint;
    }
    for (i = 0; i < nc; i++) b->plane[cand[i]].touched = 0;
    if (!solid) { free(cand); return -1; }
    /* A hint plane goes first, the largest hint first, while it parts or holds
     * anything. */
    for (i = 0; hints && i < nc; i++) {
        double area = 0.0;
        int    on = 0, cut = 0, pos = 0, neg = 0;
        if (!b->plane[cand[i]].hint) continue;
        for (k = 0; k < n; k++) {
            const btri_t *t = &b->tri[set[k]];
            int s = side_of(b, cand[i], t);
            if (t->hint) { if (s == S_ON) area += t->area; continue; }
            on += s == S_ON; cut += s == S_SPLIT; pos += s == S_POS; neg += s == S_NEG;
        }
        if (area > 0.0 && (on || cut || (pos && neg)) && area > score_best) { score_best = area; best = cand[i]; }
    }
    if (best >= 0) { free(cand); return best; }
    /* Otherwise the fewest cuts, then the largest area on the plane. */
    score_best = -1.0;
    for (i = 0; i < nc; i++) {
        double area = 0.0, half, score;
        int    cut = 0, pos = 0, neg = 0;
        for (k = 0; k < n && cut <= cut_best; k++) {
            const btri_t *t = &b->tri[set[k]];
            int s = side_of(b, cand[i], t);
            if (s == S_ON) { if (!t->hint) area += t->area; }
            else if (s == S_POS) pos++;
            else if (s == S_NEG) neg++;
            else cut++;
        }
        if (cut > cut_best || area == 0.0) continue;
        half = (1.0 + pos + neg) / 2.0;
        score = 10.0 * ((double)pos * neg) / (half * half) + (b->opt->balance ? 0.0 : area);
        if (cut < cut_best || score > score_best) { cut_best = cut; score_best = score; best = cand[i]; }
    }
    free(cand);
    return best;
}

static void between(const corner_t *a, const corner_t *c, double t, corner_t *r)
{
    int i;
    for (i = 0; i < 3; i++) {
        r->at[i] = a->at[i] + t * (c->at[i] - a->at[i]);
        r->n[i] = a->n[i] + t * (c->n[i] - a->n[i]);
    }
    for (i = 0; i < 2; i++) r->uv[i] = a->uv[i] + t * (c->uv[i] - a->uv[i]);
    v_unit(r->n);
}

/* The part of `t` on one side of a plane as one or two triangles. Returns their
 * number, 0 when nothing large enough is left. */
static int clip(const btri_t *t, const bplane_t *p, double sign, btri_t out[2])
{
    corner_t v[4];
    int      n = 0, i, good = 0;
    for (i = 0; i < 3; i++) {
        const corner_t *a = &t->c[i], *c = &t->c[(i + 1) % 3];
        double da = sign * (v_dot(a->at, p->n) - p->d), dc = sign * (v_dot(c->at, p->n) - p->d);
        if (da >= -EPS_WORLD) v[n++] = *a;
        if ((da > EPS_WORLD && dc < -EPS_WORLD) || (da < -EPS_WORLD && dc > EPS_WORLD))
            between(a, c, da / (da - dc), &v[n++]);
    }
    if (n < 3) return 0;
    out[0] = out[1] = *t;
    if (n == 4) {                                   /* along the shorter diagonal */
        double d[3], e[3];
        int    s;
        v_sub(v[2].at, v[0].at, d);
        v_sub(v[3].at, v[1].at, e);
        s = v_dot(e, e) < v_dot(d, d);
        for (i = 0; i < 3; i++) {
            out[0].c[i] = v[(s + i) % 4];
            out[1].c[i] = v[(s + (i ? i + 1 : 0)) % 4];
        }
    } else {
        memcpy(out[0].c, v, sizeof out[0].c);
    }
    for (i = 0; i < n - 2; i++) {
        double a[3], c[3], x[3];
        v_sub(out[i].c[1].at, out[i].c[0].at, a);
        v_sub(out[i].c[2].at, out[i].c[0].at, c);
        v_cross(a, c, x);
        out[i].area = v_len(x) / 2.0;
        good |= !is_bad(out[i].c);
    }
    return good ? n - 2 : 0;
}

static int add_tri(bsp_t *b, const btri_t *t)
{
    btri_t copy = *t;
    if (b->ntri >= TRI_MAX || array_room((void **)&b->tri, b->ntri, &b->captri, sizeof *b->tri) != 0) return -1;
    b->tri[b->ntri] = copy;
    return b->ntri++;
}

typedef struct { int *v, n, cap; } list_t;

static int push(list_t *l, int i)
{
    if (array_room((void **)&l->v, l->n, &l->cap, sizeof *l->v) != 0) return -1;
    l->v[l->n++] = i;
    return 0;
}

static void node_box(const bsp_t *b, const int *set, int n, double box[10])
{
    double r = 0.0;
    int    i, j, k;
    for (k = 0; k < 3; k++) { box[k] = DBL_MAX; box[3 + k] = -DBL_MAX; box[6 + k] = 0.0; }
    for (i = 0; i < n; i++)
        for (j = 0; j < 3; j++) {
            const double *at = b->tri[set[i]].c[j].at;
            for (k = 0; k < 3; k++) {
                if (at[k] < box[k]) box[k] = at[k];
                if (at[k] > box[3 + k]) box[3 + k] = at[k];
                box[6 + k] += at[k] / (3.0 * n);
            }
        }
    for (i = 0; i < n; i++)
        for (j = 0; j < 3; j++) {
            double d[3], l;
            v_sub(b->tri[set[i]].c[j].at, box + 6, d);
            l = v_len(d);
            if (l > r) r = l;
        }
    box[9] = r;
}

/* One node: takes the triangles on its plane, hands the rest to two jobs. */
static int split_node(bsp_t *b, job_t *j, list_t child[2], tool_err err)
{
    bnode_t *k;
    list_t   on[2] = { { 0 } };
    int      pi, i, s, r = 0, self = b->nnode;

    pi = choose_plane(b, j->t, j->n);
    if (pi == -2) return nomem(err);
    if (pi == -1) return 0;
    if (array_room((void **)&b->node, self, &b->capnode, sizeof *b->node) != 0) return nomem(err);
    k = &b->node[self];
    memset(k, 0, sizeof *k);
    k->plane = pi;
    k->pos = k->neg = -1;
    k->parent = j->parent;
    k->depth = j->parent >= 0 ? b->node[j->parent].depth + 1 : 1;
    if (k->depth > b->st->depth) b->st->depth = k->depth;
    node_box(b, j->t, j->n, k->box);
    if (j->parent >= 0) *(j->side ? &b->node[j->parent].neg : &b->node[j->parent].pos) = self;
    b->nnode++;

    for (i = 0; i < j->n && r == 0; i++) {
        int     ti = j->t[i];
        btri_t *t = &b->tri[ti];
        s = side_of(b, pi, t);
        if (s == S_POS || s == S_NEG) {
            r = push(&child[s == S_NEG], ti);
        } else if (s == S_ON) {
            if (t->hint) continue;
            if (t->plane != pi) {
                t->agree = v_dot(t->normal, b->plane[pi].n) > 0.0;
                t->plane = pi;
            }
            r = push(&on[!t->agree], ti);
        } else {
            btri_t part[2][2];
            int    n[2], m, w, slot = ti;
            n[0] = clip(t, &b->plane[pi], 1.0, part[0]);
            n[1] = clip(t, &b->plane[pi], -1.0, part[1]);
            if (n[0] == 0 || n[1] == 0) { r = push(&child[n[0] == 0], ti); continue; }
            b->st->splits++;
            for (w = 0; w < 2 && r == 0; w++)
                for (m = 0; m < n[w] && r == 0; m++) {
                    if (slot >= 0) b->tri[slot] = part[w][m];
                    else if ((slot = add_tri(b, &part[w][m])) < 0) { r = -1; break; }
                    r = push(&child[w], slot);
                    slot = -1;
                }
        }
    }
    for (s = 0; s < 2 && r == 0; s++) {
        b->node[self].first[s] = on[s].n ? b->norder : 0;
        b->node[self].num[s] = on[s].n;
        for (i = 0; i < on[s].n && r == 0; i++) {
            r = array_room((void **)&b->order, b->norder, &b->caporder, sizeof *b->order);
            if (r == 0) b->order[b->norder++] = on[s].v[i];
        }
    }
    free(on[0].v);
    free(on[1].v);
    return r ? nomem(err) : 0;
}

/* Nodes and triangles come out in the order the original numbers them: a node,
 * all below its positive side, all below its negative side. */
static int build_tree(bsp_t *b, tool_err err)
{
    job_t *stack = NULL;
    int    n = 0, cap = 0, i, r = 0;
    list_t all = { 0 };

    for (i = 0; i < b->ntri; i++)
        if (b->tri[i].entity < 0 && push(&all, i) != 0) { free(all.v); return nomem(err); }
    if (all.n == 0) return tool_fail(err, "no world triangle is left to build a tree from");
    if (array_room((void **)&stack, 0, &cap, sizeof *stack) != 0) { free(all.v); return nomem(err); }
    stack[n].t = all.v; stack[n].n = all.n; stack[n].parent = -1; stack[n++].side = 0;
    while (n > 0 && r == 0) {
        job_t  j = stack[--n];
        list_t child[2] = { { 0 } };
        int    self = b->nnode, s;
        r = split_node(b, &j, child, err);
        free(j.t);
        for (s = 1; s >= 0; s--) {
            if (child[s].n == 0 || r != 0) { free(child[s].v); continue; }
            if (array_room((void **)&stack, n, &cap, sizeof *stack) != 0) { free(child[s].v); r = nomem(err); continue; }
            stack[n].t = child[s].v; stack[n].n = child[s].n; stack[n].parent = self; stack[n++].side = s;
        }
    }
    while (n > 0) free(stack[--n].t);
    free(stack);
    if (r == 0 && b->nnode == 0) r = tool_fail(err, "the world holds nothing but bsphint faces");
    for (i = b->nnode - 1; r == 0 && i >= 0; i--) {
        bnode_t *k = &b->node[i];
        k->below += k->num[0] + k->num[1];
        if (k->parent >= 0) b->node[k->parent].below += k->below;
    }
    return r;
}

/* --- writing -------------------------------------------------------------- */

typedef struct { float f[8]; int tex; } vkey_t;

static uint32_t vkey_hash(const vkey_t *k)
{
    const uint8_t *p = (const uint8_t *)k;
    uint32_t h = 2166136261u;
    size_t   i;
    for (i = 0; i < sizeof *k; i++) h = (h ^ p[i]) * 16777619u;
    return h ^ h >> 15;
}

static int write_ra2(bsp_t *b, outbuf_t *o, tool_err err)
{
    vkey_t  *vert = NULL;
    int     *slot = NULL, *corner = NULL, *texout = NULL, nvert = 0, i, j, k, nt = 0, np = 0;
    uint32_t mask = 1;
    const tri_kv_t *kv;

    for (i = 0; i < b->ntri; i++)                  /* object faces follow the tree's */
        if (b->tri[i].entity >= 0 && !b->tri[i].hint) {
            if (array_room((void **)&b->order, b->norder, &b->caporder, sizeof *b->order) != 0) return nomem(err);
            b->order[b->norder++] = i;
        }
    while (mask < (uint32_t)b->norder * 6u) mask *= 2;
    vert = (vkey_t *)calloc((size_t)b->norder * 3 + 1, sizeof *vert);
    corner = (int *)calloc((size_t)b->norder * 3 + 1, sizeof *corner);
    texout = (int *)calloc((size_t)b->ntex + 1, sizeof *texout);
    slot = (int *)calloc(mask, sizeof *slot);      /* vertex + 1, 0 = free */
    if (vert == NULL || corner == NULL || texout == NULL || slot == NULL) goto nomem;
    mask--;
    for (i = 0; i < b->ntex; i++) texout[i] = -1;
    for (i = 0; i < b->norder; i++) texout[b->tri[b->order[i]].tex] = 0;
    for (i = 0; i < b->ntex; i++) if (texout[i] == 0) texout[i] = nt++;
    for (i = 0; i < b->nplane; i++) b->plane[i].out = -1;
    for (i = 0; i < b->norder; i++) b->plane[b->tri[b->order[i]].plane].out = 0;
    for (i = 0; i < b->nnode; i++) b->plane[b->node[i].plane].out = 0;
    for (i = 0; i < b->nplane; i++) if (b->plane[i].out == 0) b->plane[i].out = np++;
    for (i = 0; i < b->norder; i++) {
        const btri_t *t = &b->tri[b->order[i]];
        for (j = 0; j < 3; j++) {
            vkey_t   key;
            uint32_t h;
            memset(&key, 0, sizeof key);
            for (k = 0; k < 3; k++) {              /* + 0 turns -0 into 0 */
                key.f[k] = (float)t->c[j].at[k] + 0.0f;
                key.f[3 + k] = (float)t->c[j].n[k] + 0.0f;
            }
            key.f[6] = (float)t->c[j].uv[0] + 0.0f;
            key.f[7] = (float)t->c[j].uv[1] + 0.0f;
            key.tex = texout[t->tex];
            for (h = vkey_hash(&key) & mask; slot[h]; h = (h + 1) & mask)
                if (memcmp(&vert[slot[h] - 1], &key, sizeof key) == 0) break;
            if (slot[h] == 0) { vert[nvert] = key; slot[h] = ++nvert; }
            corner[3 * i + j] = slot[h] - 1;
        }
    }

    for (i = 0; i < b->npass; i++) {
        ob_printf(o, "{\n");
        for (kv = b->pass[i]->kv; kv; kv = kv->next) ob_printf(o, "    \"%s\" \"%s\"\n", kv->key, kv->value);
        if (b->pass_index[i] >= 0) ob_printf(o, "    \"polyentityindex\" \"%d\"\n", b->pass_index[i]);
        ob_printf(o, "}\n");
    }
    ob_printf(o, "{\n    \"classname\" \"bsp\"\n    \"version\" \"3\"\n    \"type\" \"full\"\n"
              "    \"NumPolyEntities\" \"%d\"\n    \"NumTextures\" \"%d\"\n    \"NumVertices\" \"%d\"\n"
              "    \"NumPlanes\" \"%d\"\n    \"NumTriangles\" \"%d\"\n    \"NumBspNodes\" \"%d\"\n",
              b->nent, nt, nvert, np, b->norder, b->nnode);
    ob_printf(o, "{\ntable textures %d 3 index name transparent\n", nt);
    for (i = 0; i < b->ntex; i++) if (texout[i] >= 0) ob_printf(o, " %d %s 0\n", texout[i], b->tex[i]);
    ob_printf(o, "}\n{\ntable vertices %d 10 index x y z texture nx ny nz tu tv\n", nvert);
    for (i = 0; i < nvert; i++) {
        const float *f = vert[i].f;
        ob_printf(o, " %d %.9g %.9g %.9g %d %.9g %.9g %.9g %.9g %.9g\n", i, (double)f[0], (double)f[1], (double)f[2],
                  vert[i].tex, (double)f[3], (double)f[4], (double)f[5], (double)f[6], (double)f[7]);
    }
    ob_printf(o, "}\n{\ntable planes %d 5 index nx ny nz nDotp\n", np);
    for (i = 0; i < b->nplane; i++)
        if (b->plane[i].out >= 0)
            ob_printf(o, " %d %.9g %.9g %.9g %.9g\n", b->plane[i].out, b->plane[i].n[0], b->plane[i].n[1],
                      b->plane[i].n[2], b->plane[i].d);
    ob_printf(o, "}\n{\ntable triangles %d 17 index v1 v2 v3 plane texture normal_agree smoothing_group area "
              "ambient_r ambient_g ambient_b cast_shadows rcv_shadows entity_index transparency lightmapvalue\n", b->norder);
    for (i = 0; i < b->norder; i++) {
        const btri_t *t = &b->tri[b->order[i]];
        ob_printf(o, " %d %d %d %d %d %d %d 0 %.6g %.9g %.9g %.9g %d %d %d %d %d\n", i, corner[3 * i], corner[3 * i + 1],
                  corner[3 * i + 2], b->plane[t->plane].out, texout[t->tex], t->agree, t->area, (double)t->ambient[0],
                  (double)t->ambient[1], (double)t->ambient[2], t->cast, t->receive, t->entity, t->trans, t->lit);
    }
    ob_printf(o, "}\n{\ntable BspNodes %d 24 index pos_child neg_child plane solid start_front num_front start_agree "
              "num_agree start_disagree num_disagree start_back num_back num_children bb_min_x bb_min_y bb_min_z "
              "bb_max_x bb_max_y bb_max_z bs_center_x bs_center_y bs_center_z bs_radius\n", b->nnode);
    for (i = 0; i < b->nnode; i++) {
        const bnode_t *n = &b->node[i];
        ob_printf(o, " %d %d %d %d 0 0 0 %d %d %d %d 0 0 %d", i, n->pos, n->neg, b->plane[n->plane].out, n->first[0],
                  n->num[0], n->first[1], n->num[1], n->below);
        for (j = 0; j < 10; j++) ob_printf(o, " %.9g", n->box[j]);
        ob_printf(o, "\n");
    }
    ob_printf(o, "}\n}\n");
    b->st->out = b->norder;
    b->st->nodes = b->nnode;
    b->st->planes = np;
    free(vert); free(corner); free(texout); free(slot);
    return o->oom ? nomem(err) : 0;
nomem:
    free(vert); free(corner); free(texout); free(slot);
    return nomem(err);
}

int bsp_build(const char *ra1, size_t len, const bsp_opts_t *opt, outbuf_t *ra2, bsp_stats_t *st, tool_err err)
{
    tri_t in;
    bsp_t b;
    int   r;

    memset(st, 0, sizeof *st);
    memset(&b, 0, sizeof b);
    b.opt = opt;
    b.st = st;
    if (tri_parse(ra1, len, &in, err) != 0) return -1;
    r = read_ra1(&b, &in, err);
    if (r == 0) r = prepare(&b, err);
    if (r == 0) r = build_tree(&b, err);
    if (r == 0) r = write_ra2(&b, ra2, err);
    free(b.tri); free(b.plane); free(b.node); free(b.order);
    free(b.tex); free(b.ent); free(b.pass); free(b.pass_index);
    tri_free(&in);
    return r;
}
