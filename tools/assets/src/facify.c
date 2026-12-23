/* facify.c — see facify.h.
 * Provenance: spec-derived, see facify.h. */
#include "facify.h"

#include "bsp.h"
#include "geom.h"
#include "tri.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

#define FACE_MAX    32768         /* 16-bit indices in the compiled file       */
#define GRID        16.0          /* level units between light samples        */
#define CORNER_MAX  32            /* corners of a merged face                 */
#define VERT_MAX    61            /* the renderer skips faces with more       */
#define ASPECT_MAX  20            /* a longer light map is cut                */
#define UV_TOL      (1.0 / 128.0) /* half a texel of a 64-texel texture       */
#define SHADE_NEAR  6.0           /* a caster closer than this is ignored     */
#define AREA_MIN    0.1           /* a smaller face covers no pixel           */
#define EDGE_TOL    0.01          /* distance of a vertex that lies on an edge */
#define COLOR_REACH 250.0         /* samples that count for a vertex colour   */
#define CHANNEL_MAX 240.0f

typedef struct { double at[3], n[3], uv[2]; int v; } pt_t;

typedef struct {
    double m[3], n[3], p[3];      /* gradients per repeat, and where u = v = 0 */
    double mu[3], nu[3], ml, nl;  /* the same as unit vectors and lengths */
    int    plane, tex, next;      /* next system on this plane */
    float  ambient[3];
} sys_t;

typedef struct {
    pt_t   *pt;                   /* corners, clockwise from the visible side */
    int     npt;
    int    *v, nv;                /* the same with vertices added on edges */
    int     plane, agree, sys, ent, cast, receive, trans, lit;
    double  normal[3], centre[3], radius;
    int     su, sv;
    double  s0, t0;               /* light map corner in unit coordinates */
    float  *sum;                  /* su * sv * 3 for the plain lights */
    float **dim;                  /* one of the same per dimmer, or NULL */
} face_t;

typedef struct {
    double at[3], dir[3], up[3], other[3], start, end, intensity, hot, fall, aspect;
    double color[3];
    int    omni, rect, dimmer;
} light_t;

typedef struct { int first, num; } span_t;

typedef struct {
    level_t       *lv;
    const facify_opts_t *opt;
    facify_stats_t *st;
    arena_t        mem;
    double       (*vert)[3];      /* welded world vertices */
    int            nvert, capvert;
    int           *hash, *hnext, caphnext;  /* cell -> vertex chains */
    sys_t         *sys;
    int            nsys, capsys;
    int           *sys_of_plane;
    face_t        *face;
    int            nface, capface;
    light_t       *light;
    int            nlight, caplight;
    char         (*dimmer)[LV_NAME];
    int            ndimmer, capdimmer;
    span_t        *node_faces;    /* faces on the plane of each node */
    struct { int node; double t0, t1; } *stack;
} fac_t;

#define HASH_SIZE 65536

static int nomem(tool_err err) { return tool_fail(err, "out of memory"); }

/* --- welding -------------------------------------------------------------- */

static uint32_t cell_hash(int x, int y, int z)
{
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    return (h ^ h >> 16) & (HASH_SIZE - 1);
}

/* The first vertex within one unit, else a new one. -1 = no memory. */
static int weld(fac_t *f, const double at[3])
{
    int      c[3], i, j, k, best = -1;
    uint32_t h;
    for (i = 0; i < 3; i++) c[i] = (int)floor(at[i]);
    for (i = -1; i <= 1; i++)
        for (j = -1; j <= 1; j++)
            for (k = -1; k <= 1; k++) {
                int v;
                for (v = f->hash[cell_hash(c[0] + i, c[1] + j, c[2] + k)]; v >= 0; v = f->hnext[v]) {
                    double d[3];
                    v_sub(f->vert[v], at, d);
                    if (v_dot(d, d) <= EPS_WORLD * EPS_WORLD && (best < 0 || v < best)) best = v;
                }
            }
    if (best >= 0) return best;
    if (array_room((void **)&f->vert, f->nvert, &f->capvert, sizeof *f->vert) != 0 ||
        array_room((void **)&f->hnext, f->nvert, &f->caphnext, sizeof *f->hnext) != 0) return -1;
    h = cell_hash(c[0], c[1], c[2]);
    memcpy(f->vert[f->nvert], at, 3 * sizeof *at);
    f->hnext[f->nvert] = f->hash[h];
    f->hash[h] = f->nvert;
    return f->nvert++;
}

/* --- texture systems ------------------------------------------------------ */

/* System 0 stands for "no usable mapping"; its faces get no light map. */
static int find_sys(fac_t *f, const pt_t c[3], int plane, int tex, const float ambient[3])
{
    double at[3][3], uv[3][2];
    sys_t  s;
    int    i, k;

    memset(&s, 0, sizeof s);
    for (i = 0; i < 3; i++) { memcpy(at[i], c[i].at, sizeof at[i]); memcpy(uv[i], c[i].uv, sizeof uv[i]); }
    for (i = f->sys_of_plane[plane]; i > 0; i = f->sys[i].next) {
        const sys_t *o = &f->sys[i];
        if (o->tex != tex || memcmp(o->ambient, ambient, sizeof o->ambient) != 0) continue;
        for (k = 0; k < 3; k++) {
            double d[3];
            v_sub(at[k], o->p, d);
            if (fabs(v_dot(d, o->m) - uv[k][0]) > UV_TOL || fabs(v_dot(d, o->n) - uv[k][1]) > UV_TOL) break;
        }
        if (k == 3) return i;
    }
    {
        const float *n = f->lv->plane[plane].n;
        double       normal[3] = { n[0], n[1], n[2] };
        if (!texture_axes(at, uv, normal, s.m, s.n, s.p)) return 0;
    }
    memcpy(s.mu, s.m, sizeof s.mu);
    memcpy(s.nu, s.n, sizeof s.nu);
    s.ml = v_unit(s.mu);
    s.nl = v_unit(s.nu);
    if (s.ml < 6e-5 || s.nl < 6e-5) return 0;
    if (array_room((void **)&f->sys, f->nsys, &f->capsys, sizeof *f->sys) != 0) return -1;
    s.plane = plane;
    s.tex = tex;
    memcpy(s.ambient, ambient, sizeof s.ambient);
    s.next = f->sys_of_plane[plane];
    f->sys_of_plane[plane] = f->nsys;
    f->sys[f->nsys] = s;
    return f->nsys++;
}

/* --- merging triangles ---------------------------------------------------- */

typedef struct { pt_t c[3]; int plane, tex, agree, ent, cast, receive, trans, lit, sys, used; } ftri_t;

static int same_kind(const ftri_t *a, const ftri_t *b)
{
    return a->sys == b->sys && a->tex == b->tex && a->agree == b->agree && a->ent == b->ent && a->cast == b->cast &&
           a->receive == b->receive && a->trans == b->trans && a->lit == b->lit && a->plane == b->plane;
}

/* Is the clockwise corner a, b, c not bent inwards? */
static int convex(const pt_t *a, const pt_t *b, const pt_t *c, const double normal[3])
{
    double e[3], g[3], x[3];
    v_sub(b->at, a->at, e);
    v_sub(c->at, b->at, g);
    v_unit(e);
    v_unit(g);
    v_cross(e, g, x);
    return v_dot(x, normal) <= 1e-3;
}

static face_t *new_face(fac_t *f)
{
    if (array_room((void **)&f->face, f->nface, &f->capface, sizeof *f->face) != 0) return NULL;
    memset(&f->face[f->nface], 0, sizeof *f->face);
    return &f->face[f->nface++];
}

static void face_bounds(face_t *a)
{
    int i, k;
    memset(a->centre, 0, sizeof a->centre);
    a->radius = 0.0;
    for (i = 0; i < a->npt; i++) for (k = 0; k < 3; k++) a->centre[k] += a->pt[i].at[k] / a->npt;
    for (i = 0; i < a->npt; i++) {
        double d[3], l;
        v_sub(a->pt[i].at, a->centre, d);
        l = v_len(d);
        if (l > a->radius) a->radius = l;
    }
}

static int store_face(fac_t *f, const face_t *proto, const pt_t *p, int n)
{
    face_t *a = f->nface > FACE_MAX ? NULL : new_face(f);
    if (a == NULL) return -1;
    *a = *proto;
    a->pt = (pt_t *)arena_alloc(&f->mem, (size_t)n, sizeof *a->pt);
    if (a->pt == NULL) return -1;
    memcpy(a->pt, p, (size_t)n * sizeof *p);
    a->npt = n;
    face_bounds(a);
    return 0;
}

/* Area by the fan from the first corner. */
static double face_area(const pt_t *p, int n)
{
    double sum[3] = { 0, 0, 0 };
    int    i;
    for (i = 1; i + 1 < n; i++) {
        double a[3], b[3], x[3];
        v_sub(p[i].at, p[0].at, a);
        v_sub(p[i + 1].at, p[0].at, b);
        v_cross(a, b, x);
        v_mad(sum, 0.5, x, sum);
    }
    return v_len(sum);
}

static void light_grid(const fac_t *f, face_t *a);

/* Remove corners that coincide after welding. */
static int tidy(pt_t *p, int n)
{
    int i, m = 0;
    for (i = 0; i < n; i++) if (p[i].v != p[(i + 1) % n].v) p[m++] = p[i];
    return m;
}

/* Cut a face until its light map is within the limits; the cuts run along the
 * sample grid, so the parts read the same samples at the seam. */
static int emit_face(fac_t *f, const face_t *proto, const pt_t *p, int n, int depth)
{
    face_t       a = *proto;
    const sys_t *s = &f->sys[a.sys];
    int          limit, side, i, w;
    double       axis[3], cut;

    if (n < 3 || face_area(p, n) < AREA_MIN) { f->st->dropped++; return 0; }
    a.pt = (pt_t *)(uintptr_t)p;                    /* read only from here on */
    a.npt = n;
    light_grid(f, &a);
    limit = fabs((double)f->lv->plane[a.plane].n[2]) > 0.9 && f->opt->max_floor > 0 ? f->opt->max_floor
                                                                                  : f->opt->max_samples;
    if (a.su == 0 || depth > 24 ||
        ((long)a.su * a.sv <= limit && a.su <= ASPECT_MAX * a.sv && a.sv <= ASPECT_MAX * a.su) ||
        (a.su <= 5 && a.sv <= 5))
        return store_face(f, proto, p, n);
    side = a.su >= a.sv;
    memcpy(axis, side ? s->mu : s->nu, sizeof axis);
    cut = side ? a.s0 + GRID * (a.su / 2) : a.t0 + GRID * (a.sv / 2);
    for (w = 0; w < 2; w++) {
        pt_t   q[CORNER_MAX * 2 + 64];
        int    m = 0;
        double sign = w ? 1.0 : -1.0;
        for (i = 0; i < n; i++) {
            const pt_t *b = &p[i], *c = &p[(i + 1) % n];
            double db = sign * (v_dot(b->at, axis) - cut), dc = sign * (v_dot(c->at, axis) - cut);
            if (m > CORNER_MAX * 2 + 60) break;
            if (db >= -EPS_WORLD) q[m++] = *b;
            if ((db > EPS_WORLD && dc < -EPS_WORLD) || (db < -EPS_WORLD && dc > EPS_WORLD)) {
                double t = db / (db - dc);
                int    k;
                for (k = 0; k < 3; k++) {
                    q[m].at[k] = b->at[k] + t * (c->at[k] - b->at[k]);
                    q[m].n[k] = b->n[k] + t * (c->n[k] - b->n[k]);
                }
                for (k = 0; k < 2; k++) q[m].uv[k] = b->uv[k] + t * (c->uv[k] - b->uv[k]);
                v_unit(q[m].n);
                if ((q[m].v = weld(f, q[m].at)) < 0) return -1;
                m++;
            }
        }
        if (emit_face(f, proto, q, tidy(q, m), depth + 1) != 0) return -1;
    }
    return 0;
}

/* Merge the triangles set[0..n) into convex faces. */
static int merge(fac_t *f, ftri_t *tri, const int *set, int n, tool_err err)
{
    int i, j, e, k, changed;
    for (i = 0; i < n; i++) {
        ftri_t *t = &tri[set[i]];
        face_t  a;
        pt_t    p[CORNER_MAX + 1];
        int     np = 3;
        if (t->used) continue;
        t->used = 1;
        memset(&a, 0, sizeof a);
        a.plane = t->plane; a.agree = t->agree; a.sys = t->sys; a.ent = t->ent; a.cast = t->cast;
        a.receive = t->receive; a.trans = t->trans; a.lit = t->lit;
        for (k = 0; k < 3; k++) a.normal[k] = (double)f->lv->plane[t->plane].n[k] * (t->agree ? 1.0 : -1.0);
        memcpy(p, t->c, sizeof t->c);
        do {
            changed = 0;
            for (j = i + 1; j < n && np < CORNER_MAX; j++) {
                ftri_t *o = &tri[set[j]];
                if (o->used || !same_kind(t, o)) continue;
                for (e = 0; e < 3 * np; e++) {
                    int at = e / 3, s = e % 3;
                    const pt_t *third = &o->c[(s + 2) % 3];
                    if (p[at].v != o->c[(s + 1) % 3].v || p[(at + 1) % np].v != o->c[s].v) continue;
                    for (k = 0; k < np; k++) if (p[k].v == third->v) break;
                    if (k < np || !convex(&p[(at + np - 1) % np], &p[at], third, a.normal) ||
                        !convex(third, &p[(at + 1) % np], &p[(at + 2) % np], a.normal)) continue;
                    memmove(&p[at + 2], &p[at + 1], (size_t)(np - at - 1) * sizeof *p);
                    p[at + 1] = *third;
                    np++;
                    o->used = 1;
                    changed = 1;
                    break;
                }
            }
        } while (changed);
        f->st->merged++;
        if (emit_face(f, &a, p, np, 0) != 0)
            return f->nface > FACE_MAX ? tool_fail(err, "more than %d faces", FACE_MAX) : nomem(err);
    }
    return 0;
}

/* --- light maps ----------------------------------------------------------- */

/* Samples stand every 16 units on a grid fixed to the texture system, one step
 * beyond the face at each low side. */
static void light_grid(const fac_t *f, face_t *a)
{
    const sys_t *s = &f->sys[a->sys];
    double lo[2] = { DBL_MAX, DBL_MAX }, hi[2] = { -DBL_MAX, -DBL_MAX };
    int    i;
    a->su = a->sv = 0;
    if (a->sys == 0 || !a->lit) return;
    for (i = 0; i < a->npt; i++) {
        double x = v_dot(a->pt[i].at, s->mu), y = v_dot(a->pt[i].at, s->nu);
        if (x < lo[0]) lo[0] = x;
        if (y < lo[1]) lo[1] = y;
        if (x > hi[0]) hi[0] = x;
        if (y > hi[1]) hi[1] = y;
    }
    a->s0 = GRID * floor(lo[0] / GRID) - GRID;
    a->t0 = GRID * floor(lo[1] / GRID) - GRID;
    a->su = 1 + (int)ceil((hi[0] - a->s0) / GRID);
    a->sv = 1 + (int)ceil((hi[1] - a->t0) / GRID);
}

/* The point of the face's plane with these unit coordinates. */
static int on_plane(const fac_t *f, const face_t *a, double s, double t, double r[3])
{
    const lv_plane_t *p = &f->lv->plane[a->plane];
    double n[3] = { p->n[0], p->n[1], p->n[2] }, b[3];
    b[0] = s; b[1] = t; b[2] = p->d;
    return solve3(f->sys[a->sys].mu, f->sys[a->sys].nu, n, b, r);
}

/* Move a point of the plane to the nearest one inside the face. */
static void clamp_to_face(const face_t *a, double q[3])
{
    double best = DBL_MAX, r[3];
    int    i, outside = 0;
    for (i = 0; i < a->npt; i++) {
        const double *b = a->pt[i].at, *c = a->pt[(i + 1) % a->npt].at;
        double e[3], d[3], x[3], t, l;
        v_sub(c, b, e);
        v_sub(q, b, d);
        v_cross(e, d, x);
        if (v_dot(x, a->normal) > 0.0) outside = 1;           /* clockwise faces */
        l = v_dot(e, e);
        t = l > 0.0 ? v_dot(d, e) / l : 0.0;
        t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
        v_mad(b, t, e, x);
        v_sub(q, x, d);
        l = v_dot(d, d);
        if (l < best) { best = l; memcpy(r, x, sizeof r); }
    }
    if (outside) memcpy(q, r, sizeof r);
}

/* Corner normals blended over the fan triangle that holds the point. */
static void blend_normal(const face_t *a, const double q[3], double r[3])
{
    int i, k;
    for (i = 1; i + 1 < a->npt; i++) {
        double e1[3], e2[3], d[3], x[3], w1, w2, area;
        v_sub(a->pt[i].at, a->pt[0].at, e1);
        v_sub(a->pt[i + 1].at, a->pt[0].at, e2);
        v_sub(q, a->pt[0].at, d);
        v_cross(e1, e2, x);
        area = v_dot(x, a->normal);
        if (fabs(area) < 1e-9) continue;
        v_cross(d, e2, x);
        w1 = v_dot(x, a->normal) / area;
        v_cross(e1, d, x);
        w2 = v_dot(x, a->normal) / area;
        if (w1 < -1e-3 || w2 < -1e-3 || w1 + w2 > 1.001) continue;
        for (k = 0; k < 3; k++)
            r[k] = (1.0 - w1 - w2) * a->pt[0].n[k] + w1 * a->pt[i].n[k] + w2 * a->pt[i + 1].n[k];
        if (v_unit(r) > 0.1) return;
        break;
    }
    memcpy(r, a->normal, 3 * sizeof *r);
}

/* Does the face stop the way from `from` along the unit vector `dir`? Only a
 * face whose visible side looks at the light does. */
static int face_blocks(const face_t *c, const double plane_d, const double from[3], const double dir[3], double dist)
{
    double slope = v_dot(dir, c->normal), t, q[3];
    int    i;
    if (slope < 1e-3) return 0;
    t = ((c->agree ? plane_d : -plane_d) - v_dot(c->normal, from)) / slope;
    if (t < SHADE_NEAR || t > dist) return 0;
    v_mad(from, t, dir, q);
    v_sub(q, c->centre, q);
    if (v_dot(q, q) > (c->radius + 1.0) * (c->radius + 1.0)) return 0;
    v_mad(from, t, dir, q);
    for (i = 0; i < c->npt; i++) {
        double e[3], d[3], x[3], l;
        v_sub(c->pt[(i + 1) % c->npt].at, c->pt[i].at, e);
        l = v_len(e);
        if (l < 1e-6) continue;
        v_sub(q, c->pt[i].at, d);
        v_cross(e, d, x);
        if (v_dot(x, c->normal) > EPS_WORLD * l) return 0;
    }
    return 1;
}

typedef struct { const int *ent; int nent; } movers_t;

static int blocked(fac_t *f, const movers_t *mv, const face_t *a, const double from[3], const double dir[3], double dist)
{
    const level_t *lv = f->lv;
    int n = 0, i;

    for (i = 0; i < mv->nent; i++) {
        const face_t *c = &f->face[mv->ent[i]];
        if (c->plane != a->plane && face_blocks(c, lv->plane[c->plane].d, from, dir, dist)) return 1;
    }
    f->stack[n].node = 0; f->stack[n].t0 = 0.0; f->stack[n++].t1 = dist;
    while (n > 0) {
        int    ni = f->stack[--n].node;
        double t0 = f->stack[n].t0, t1 = f->stack[n].t1;
        const lv_node_t  *k = &lv->node[ni];
        const lv_plane_t *p = &lv->plane[k->plane];
        double pn[3] = { p->n[0], p->n[1], p->n[2] };
        double d = v_dot(from, pn) - p->d, s = v_dot(dir, pn), a0 = d + s * t0, a1 = d + s * t1;
        int    lo = a0 < 1.5 || a1 < 1.5, hi = a0 > -1.5 || a1 > -1.5;    /* faces lie up to 1 off */
        if (lo && hi && fabs(s) > 1e-9) {
            double at = -d / s, slack = 1.5 / fabs(s);
            if (at >= t0 - slack && at <= t1 + slack && k->plane != a->plane)
                for (i = f->node_faces[ni].first; i < f->node_faces[ni].first + f->node_faces[ni].num; i++)
                    if (f->face[i].cast && face_blocks(&f->face[i], lv->plane[f->face[i].plane].d, from, dir, dist)) return 1;
            /* Below the plane before `at` when the way climbs, after it when
             * it falls. */
            if (k->pos >= 0) {
                f->stack[n].node = k->pos;
                f->stack[n].t0 = s > 0 && at - slack > t0 ? at - slack : t0;
                f->stack[n++].t1 = s < 0 && at + slack < t1 ? at + slack : t1;
            }
            if (k->neg >= 0) {
                f->stack[n].node = k->neg;
                f->stack[n].t0 = s < 0 && at - slack > t0 ? at - slack : t0;
                f->stack[n++].t1 = s > 0 && at + slack < t1 ? at + slack : t1;
            }
            continue;
        }
        if (hi && k->pos >= 0) { f->stack[n].node = k->pos; f->stack[n].t0 = t0; f->stack[n++].t1 = t1; }
        if (lo && k->neg >= 0) { f->stack[n].node = k->neg; f->stack[n].t0 = t0; f->stack[n++].t1 = t1; }
    }
    return 0;
}

static double cone(const light_t *l, double c)
{
    if (c < l->fall) return 0.0;
    if (c >= l->hot) return 1.0;
    return l->hot - l->fall > 1e-3 ? (c - l->fall) / (l->hot - l->fall) : 0.0;
}

/* Brightness of a spot light towards the unit vector `to` (lit point to light). */
static double spot(const light_t *l, const double to[3])
{
    double r[3], c, w = 1.0;
    int    i;
    if (l->omni) return 1.0;
    if (!l->rect) return cone(l, -v_dot(to, l->dir));
    /* A rectangle: the angle seen in each of the two planes through its axes. */
    for (i = 0; i < 2; i++) {
        const double *off = i ? l->up : l->other;
        v_mad(to, -v_dot(to, off), off, r);
        if (v_unit(r) < 1e-6) return 0.0;
        c = -v_dot(r, l->dir);
        w *= cone(l, i ? c : c / l->aspect);
    }
    return w;
}

/* Add what `l` gives a point; 1 when it reaches it. */
static int light_point(fac_t *f, const movers_t *mv, const face_t *a, const light_t *l, const double at[3],
                       const double n[3], float sum[3])
{
    double to[3], dist, w, slope;
    int    k;
    v_sub(l->at, at, to);
    dist = v_unit(to);
    if (dist > l->end) return 0;
    slope = v_dot(to, n);
    if (slope <= 0.0) return 0;
    w = l->intensity * slope * spot(l, to);
    if (dist > l->start && l->end > l->start) w *= (l->end - dist) / (l->end - l->start);
    if (w <= 0.0) return 0;
    if (a->receive && blocked(f, mv, a, at, to, dist)) return 0;
    for (k = 0; k < 3; k++) sum[k] += (float)(w * l->color[k]);
    return 1;
}

static int light_face(fac_t *f, const movers_t *mv, face_t *a, tool_err err)
{
    const sys_t *s = &f->sys[a->sys];
    size_t  px = (size_t)a->su * (size_t)a->sv, i;
    int     li, k;
    double (*at)[3], (*n)[3];

    if (px == 0) return 0;
    a->sum = (float *)arena_alloc(&f->mem, px * 3, sizeof *a->sum);
    a->dim = (float **)arena_alloc(&f->mem, (size_t)f->ndimmer + 1, sizeof *a->dim);
    at = (double (*)[3])malloc(px * 2 * sizeof *at);
    if (a->sum == NULL || a->dim == NULL || at == NULL) { free(at); return nomem(err); }
    n = at + px;
    for (i = 0; i < px; i++) {
        if (!on_plane(f, a, a->s0 + GRID * (double)(i % (size_t)a->su), a->t0 + GRID * (double)(i / (size_t)a->su), at[i]))
            memcpy(at[i], a->centre, sizeof at[i]);
        clamp_to_face(a, at[i]);
        if (f->opt->smooth) blend_normal(a, at[i], n[i]);
        else memcpy(n[i], a->normal, sizeof n[i]);
        for (k = 0; k < 3; k++) a->sum[3 * i + (size_t)k] = s->ambient[k];
    }
    for (li = 0; li < f->nlight; li++) {
        const light_t *l = &f->light[li];
        double d[3], h;
        float *to = a->sum;
        int    hit = 0;
        v_sub(l->at, a->centre, d);
        h = v_dot(d, a->normal);
        if (v_len(d) - a->radius > l->end || fabs(h) > l->end + 1.0 || fabs(h) < EPS_WORLD) continue;
        if (l->dimmer >= 0) {
            if (a->dim[l->dimmer] == NULL) {
                a->dim[l->dimmer] = (float *)arena_alloc(&f->mem, px * 3, sizeof(float));
                if (a->dim[l->dimmer] == NULL) { free(at); return nomem(err); }
                a->dim[l->dimmer][0] = -1.0f;                 /* nothing yet */
            }
            to = a->dim[l->dimmer];
            if (to[0] < 0.0f) { to[0] = 0.0f; hit = 2; }
        }
        for (i = 0; i < px; i++) hit |= light_point(f, mv, a, l, at[i], n[i], to + 3 * i);
        if (hit == 2) to[0] = -1.0f;
    }
    for (li = 0; li < f->ndimmer; li++) if (a->dim[li] && a->dim[li][0] < 0.0f) a->dim[li] = NULL;
    for (i = 0; i < px * 3; i++) {
        float top = CHANNEL_MAX / f->opt->scale;
        if (a->sum[i] > top) a->sum[i] = top;
        if (a->sum[i] < 0.0f) a->sum[i] = 0.0f;
    }
    free(at);
    f->st->lit_faces++;
    f->st->samples += (long)px;
    return 0;
}

static uint8_t *to_bytes(level_t *lv, const float *c, size_t px, float scale)
{
    uint8_t *b = (uint8_t *)arena_alloc(&lv->mem, px, 1);
    size_t   i;
    for (i = 0; b && i < px; i++) {
        float v = scale * sqrtf(c[3 * i] * c[3 * i] + c[3 * i + 1] * c[3 * i + 1] + c[3 * i + 2] * c[3 * i + 2]);
        b[i] = v > 255.0f ? 255 : v < 1.0f ? 1 : (uint8_t)v;
    }
    return b;
}

static void to_color(const double sum[3], double count, float scale, uint8_t out[3])
{
    double c[3], top = 0.0, m = scale;
    int    k;
    for (k = 0; k < 3; k++) { c[k] = count > 0 ? sum[k] / count : 0.0; if (c[k] > top) top = c[k]; }
    if (top * m > 255.0) m = 254.0 / top;                     /* keep the hue */
    for (k = 0; k < 3; k++) out[k] = c[k] * m < 1.0 ? 1 : (uint8_t)(c[k] * m);
}

/* --- vertices on edges, vertex colours ------------------------------------ */

typedef struct { int plane, ent, v, face; } use_t;

static int by_use(const void *a, const void *b)
{
    const use_t *p = a, *q = b;
    if (p->plane != q->plane) return p->plane < q->plane ? -1 : 1;
    if (p->ent != q->ent) return p->ent < q->ent ? -1 : 1;
    if (p->v != q->v) return p->v < q->v ? -1 : 1;
    return p->face < q->face ? -1 : p->face > q->face;
}

static use_t *collect_uses(const fac_t *f, int *count, int edges)
{
    use_t *u;
    int    i, j, n = 0;
    for (i = 0; i < f->nface; i++) n += edges ? f->face[i].nv : f->face[i].npt;
    u = (use_t *)malloc(((size_t)n + 1) * sizeof *u);
    if (u == NULL) return NULL;
    for (n = 0, i = 0; i < f->nface; i++) {
        const face_t *a = &f->face[i];
        for (j = 0; j < (edges ? a->nv : a->npt); j++) {
            u[n].plane = a->plane; u[n].ent = a->ent; u[n].face = i;
            u[n++].v = edges ? a->v[j] : a->pt[j].v;
        }
    }
    qsort(u, (size_t)n, sizeof *u, by_use);
    *count = n;
    return u;
}

/* First use of (plane, ent[, v]) and the end of that run. */
static void find_run(const use_t *u, int n, int plane, int ent, int v, int *from, int *to)
{
    int lo = 0, hi = n;
#define BEFORE(x) (u[x].plane != plane ? u[x].plane < plane : u[x].ent != ent ? u[x].ent < ent : v >= 0 && u[x].v < v)
    while (lo < hi) { int mid = lo + (hi - lo) / 2; if (BEFORE(mid)) lo = mid + 1; else hi = mid; }
#undef BEFORE
    *from = lo;
    while (lo < n && u[lo].plane == plane && u[lo].ent == ent && (v < 0 || u[lo].v == v)) lo++;
    *to = lo;
}

/* A vertex of a neighbour in the same plane that lies on an edge becomes a
 * vertex of this face too, so no crack opens between them. */
static int close_edges(fac_t *f, tool_err err)
{
    int    n, i, j, k, m;
    use_t *u = collect_uses(f, &n, 0);
    if (u == NULL) return nomem(err);
    for (i = 0; i < f->nface; i++) {
        face_t *a = &f->face[i];
        int     from, to, out[VERT_MAX], no = 0, spare = VERT_MAX - a->npt;
        find_run(u, n, a->plane, a->ent, -1, &from, &to);
        for (j = 0; j < a->npt; j++) {
            int          v0 = a->pt[j].v, v1 = a->pt[(j + 1) % a->npt].v, base = no + 1;
            const double *b = f->vert[v0];
            double       e[3], when[VERT_MAX], len2;
            out[no++] = v0;
            v_sub(f->vert[v1], b, e);
            len2 = v_dot(e, e);
            for (k = from; k < to && spare > 0; k++) {
                double d[3], x[3], t;
                if (k > from && u[k].v == u[k - 1].v) continue;
                if (u[k].v == v0 || u[k].v == v1) continue;
                v_sub(f->vert[u[k].v], b, d);
                t = v_dot(d, e) / len2;
                if (!(t > 0.0 && t < 1.0)) continue;
                v_mad(d, -t, e, x);
                if (v_dot(x, x) > EDGE_TOL * EDGE_TOL) continue;
                for (m = 0; m < a->npt; m++) if (a->pt[m].v == u[k].v) break;
                if (m < a->npt) continue;
                for (m = no; m > base && when[m - base - 1] > t; m--) { out[m] = out[m - 1]; when[m - base] = when[m - base - 1]; }
                out[m] = u[k].v;
                when[m - base] = t;
                no++;
                spare--;
                f->st->added_verts++;
            }
        }
        a->v = (int *)arena_alloc(&f->mem, (size_t)no, sizeof *a->v);
        if (a->v == NULL) { free(u); return nomem(err); }
        memcpy(a->v, out, (size_t)no * sizeof *out);
        a->nv = no;
    }
    free(u);
    return 0;
}

/* The mean light of the samples near a vertex on all faces that meet there in
 * the same plane; `d` picks a dimmer, -1 the plain lights. */
static void vertex_color(const fac_t *f, const use_t *u, int n, const face_t *a, int v, int d, uint8_t out[3])
{
    double near_sum[3] = { 0, 0, 0 }, all[3] = { 0, 0, 0 };
    long   nn = 0, na = 0;
    int    from, to, k, c;
    find_run(u, n, a->plane, a->ent, v, &from, &to);
    for (; from < to; from++) {
        const face_t *o = &f->face[u[from].face];
        const float  *sum = d < 0 ? o->sum : o->dim ? o->dim[d] : NULL;
        const sys_t  *s = &f->sys[o->sys];
        double        x = v_dot(f->vert[v], s->mu) - o->s0, y = v_dot(f->vert[v], s->nu) - o->t0;
        if (sum == NULL) continue;
        for (k = 0; k < o->su * o->sv; k++) {
            double dx = GRID * (k % o->su) - x, dy = GRID * (k / o->su) - y;
            int    close = dx * dx + dy * dy < COLOR_REACH * COLOR_REACH;
            for (c = 0; c < 3; c++) { all[c] += sum[3 * k + c]; if (close) near_sum[c] += sum[3 * k + c]; }
            na++;
            nn += close;
        }
    }
    to_color(nn ? near_sum : all, (double)(nn ? nn : na), f->opt->scale, out);
}

/* --- input ---------------------------------------------------------------- */

static int col_of(const tri_table_t *t, const char *name, int *c, tool_err err)
{
    *c = tri_column(t, name);
    return *c < 0 ? tool_fail(err, "table %.40s has no column %s", t->title, name) : 0;
}

static int cols_of(const tri_table_t *t, const char *const *names, int n, int *c, tool_err err)
{
    int i;
    for (i = 0; i < n; i++) if (col_of(t, names[i], &c[i], err) != 0) return -1;
    return 0;
}

static int table_of(const tri_entity_t *e, const char *title, const tri_table_t **t, tool_err err)
{
    *t = tri_table(e, title);
    return *t == NULL || (*t)->rows < 1 ? tool_fail(err, "table %s is missing or empty", title) : 0;
}

static int read_vec(const tri_entity_t *e, const char *key, double v[3])
{
    const char *s = tri_value(e, key);
    float       f[3];
    if (s == NULL || parse_floats(s, f, 3) != 0) return -1;
    v[0] = f[0]; v[1] = f[1]; v[2] = f[2];
    return 0;
}

static int read_num(const tri_entity_t *e, const char *key, double *v)
{
    const char *s = tri_value(e, key);
    float       a;
    if (s == NULL || parse_f32(s, &a) != 0) return -1;
    *v = a;
    return 0;
}

static int read_light(fac_t *f, const tri_entity_t *e, int omni, tool_err err)
{
    static const char dim[] = "dim_";
    light_t     l;
    const char *s = tri_value(e, "attenuation"), *name = tri_value(e, "name");
    float       reach[2];
    int         i;

    memset(&l, 0, sizeof l);
    l.omni = omni;
    l.dimmer = -1;
    if (read_vec(e, "origin", l.at) != 0 || read_vec(e, "color", l.color) != 0 ||
        read_num(e, "intensity", &l.intensity) != 0 || s == NULL || parse_floats(s, reach, 2) != 0)
        return tool_fail(err, "line %d: a light needs origin, color, intensity and attenuation", e->line);
    l.start = reach[0];
    l.end = reach[1];
    if (!l.omni) {
        /* A spot light without its cone shines all round, as in the original. */
        if (read_vec(e, "direction", l.dir) != 0 || v_unit(l.dir) == 0.0 || read_num(e, "hotspot", &l.hot) != 0 ||
            read_num(e, "falloff", &l.fall) != 0) l.omni = 1;
        l.hot = cos(l.hot * 3.14159265358979 / 360.0);
        l.fall = cos(l.fall * 3.14159265358979 / 360.0);
        if (!l.omni && read_num(e, "aspect", &l.aspect) == 0 && read_vec(e, "normal", l.up) == 0 && v_unit(l.up) > 0.0) {
            if (l.aspect < 1e-3) l.aspect = 1.0;
            v_cross(l.up, l.dir, l.other);
            l.rect = v_unit(l.other) > 1e-6;
        }
    }
    for (i = 0; name && i < 4; i++) if ((name[i] | 32) != (i == 3 ? '_' | 32 : dim[i])) break;
    if (name && i == 4) {
        if (strlen(name) > LV_NAME - 2) return tool_fail(err, "line %d: dimmer name \"%.60s\" is over %d characters", e->line, name, LV_NAME - 2);
        for (i = 0; i < f->ndimmer; i++) if (str_ieq(f->dimmer[i], name)) break;
        if (i == f->ndimmer) {
            if (array_room((void **)&f->dimmer, i, &f->capdimmer, sizeof *f->dimmer) != 0) return nomem(err);
            memset(f->dimmer[i], 0, LV_NAME);
            memcpy(f->dimmer[i], name, strlen(name));
            f->ndimmer++;
        }
        l.dimmer = i;
    }
    if (array_room((void **)&f->light, f->nlight, &f->caplight, sizeof *f->light) != 0) return nomem(err);
    f->light[f->nlight++] = l;
    return 0;
}

static int box_int(float x)
{ return x > 32767.0f ? 32767 : x < -32767.0f ? -32767 : (int)ceilf(x); }

/* Planes, textures and nodes go straight into the level. sets[8 * node] holds
 * first and count of the front, back, agree and disagree triangles. */
static int read_tree(fac_t *f, const tri_entity_t *e, int **sets, tool_err err)
{
    static const char *const pn[4] = { "nx", "ny", "nz", "nDotp" };
    static const char *const bn[21] = { "pos_child", "neg_child", "plane", "start_front", "num_front", "start_back",
        "num_back", "start_agree", "num_agree", "start_disagree", "num_disagree", "bb_min_x", "bb_min_y", "bb_min_z",
        "bb_max_x", "bb_max_y", "bb_max_z", "bs_center_x", "bs_center_y", "bs_center_z", "bs_radius" };
    level_t           *lv = f->lv;
    const tri_table_t *t;
    int c[21], i, j;

    if (table_of(e, "textures", &t, err) != 0 || col_of(t, "name", c, err) != 0) return -1;
    lv->ntex = t->rows;
    lv->tex = arena_alloc(&lv->mem, (size_t)lv->ntex, LV_NAME);
    if (lv->tex == NULL) return nomem(err);
    for (i = 0; i < lv->ntex; i++) {
        const char *s = c[0] < t->row[i + 1] - t->row[i] ? t->cell[t->row[i] + c[0]] : "";
        if (s[0] == '\0' || strlen(s) > LV_NAME - 2) return tool_fail(err, "texture %d has a bad name", i);
        memcpy(lv->tex[i], s, strlen(s));
    }
    if (table_of(e, "planes", &t, err) != 0 || cols_of(t, pn, 4, c, err) != 0) return -1;
    lv->nplane = t->rows;
    lv->plane = (lv_plane_t *)arena_alloc(&lv->mem, (size_t)lv->nplane, sizeof *lv->plane);
    if (lv->plane == NULL) return nomem(err);
    for (i = 0; i < lv->nplane; i++) {
        lv_plane_t *p = &lv->plane[i];
        double      l = 0.0;
        for (j = 0; j < 4; j++) if (tri_flt(t, i, c[j], 0, j < 3 ? &p->n[j] : &p->d, err) != 0) return -1;
        for (j = 0; j < 3; j++) l += (double)p->n[j] * p->n[j];
        if (fabs(l - 1.0) > 0.01) return tool_fail(err, "plane %d has no unit normal", i);
    }
    if (table_of(e, "BspNodes", &t, err) != 0 || cols_of(t, bn, 21, c, err) != 0) return -1;
    lv->nnode = t->rows;
    lv->node = (lv_node_t *)arena_alloc(&lv->mem, (size_t)lv->nnode, sizeof *lv->node);
    *sets = (int *)arena_alloc(&f->mem, (size_t)lv->nnode, 8 * sizeof **sets);
    if (lv->node == NULL || *sets == NULL) return nomem(err);
    for (i = 0; i < lv->nnode; i++) {
        lv_node_t *k = &lv->node[i];
        int        v[3];
        for (j = 0; j < 3; j++) if (tri_int(t, i, c[j], 0, &v[j], err) != 0) return -1;
        for (j = 0; j < 8; j++) if (tri_int(t, i, c[3 + j], 0, &(*sets)[8 * i + j], err) != 0) return -1;
        for (j = 0; j < 10; j++) {
            float x;
            if (tri_flt(t, i, c[11 + j], 0, &x, err) != 0) return -1;
            k->box[j] = box_int(x);
        }
        /* Children after their parent: that is how the tree is written, and it
         * rules out a loop. */
        for (j = 0; j < 2; j++)
            if (v[j] != -1 && (v[j] <= i || v[j] >= lv->nnode)) return tool_fail(err, "node %d has a bad child %d", i, v[j]);
        if (v[2] < 0 || v[2] >= lv->nplane) return tool_fail(err, "node %d: no plane %d", i, v[2]);
        k->pos = v[0]; k->neg = v[1]; k->plane = v[2];
    }
    return 0;
}

static int read_triangles(fac_t *f, const tri_entity_t *e, ftri_t **out, int *count, tool_err err)
{
    static const char *const vn[8] = { "x", "y", "z", "nx", "ny", "nz", "tu", "tv" };
    static const char *const tn[14] = { "v1", "v2", "v3", "plane", "texture", "normal_agree", "cast_shadows", "rcv_shadows",
        "entity_index", "transparency", "lightmapvalue", "ambient_r", "ambient_g", "ambient_b" };
    const tri_table_t *vt, *tt;
    int     vc[8], tc[14], i, j, k, x[11];
    ftri_t *tri;

    if (table_of(e, "vertices", &vt, err) != 0 || cols_of(vt, vn, 8, vc, err) != 0 ||
        table_of(e, "triangles", &tt, err) != 0 || cols_of(tt, tn, 14, tc, err) != 0) return -1;
    tri = (ftri_t *)arena_alloc(&f->mem, (size_t)tt->rows, sizeof *tri);
    if (tri == NULL) return nomem(err);
    for (i = 0; i < tt->rows; i++) {
        ftri_t *t = &tri[i];
        float   amb[3];
        for (j = 0; j < 11; j++) if (tri_int(tt, i, tc[j], 0, &x[j], err) != 0) return -1;
        for (j = 0; j < 3; j++) if (tri_flt(tt, i, tc[11 + j], 0, &amb[j], err) != 0) return -1;
        if (x[3] < 0 || x[3] >= f->lv->nplane || x[4] < 0 || x[4] >= f->lv->ntex || x[8] < -1 || x[8] >= f->lv->npoly)
            return tool_fail(err, "triangle %d: plane %d, texture %d or entity %d does not exist", i, x[3], x[4], x[8]);
        for (j = 0; j < 3; j++) {
            pt_t *p = &t->c[j];
            float v[8];
            if (x[j] < 0 || x[j] >= vt->rows) return tool_fail(err, "triangle %d: no vertex %d", i, x[j]);
            for (k = 0; k < 8; k++) if (tri_flt(vt, x[j], vc[k], 0, &v[k], err) != 0) return -1;
            for (k = 0; k < 3; k++) {
                if (fabsf(v[k]) > 1e6f) return tool_fail(err, "vertex %d is out of range", x[j]);
                p->at[k] = v[k];
                p->n[k] = v[3 + k];
            }
            p->uv[0] = v[6];
            p->uv[1] = v[7];
            if ((p->v = weld(f, p->at)) < 0) return nomem(err);
        }
        t->plane = x[3]; t->tex = x[4]; t->agree = x[5] != 0; t->cast = x[6]; t->receive = x[7];
        t->ent = x[8]; t->trans = x[9]; t->lit = x[10];
        t->used = t->c[0].v == t->c[1].v || t->c[1].v == t->c[2].v || t->c[0].v == t->c[2].v;
        if (t->used) { f->st->dropped++; continue; }
        t->sys = find_sys(f, t->c, t->plane, t->tex, amb);
        if (t->sys < 0) return nomem(err);
    }
    f->st->triangles = tt->rows;
    *out = tri;
    *count = tt->rows;
    return 0;
}

/* Faces in file order: every node's, node by node, then every polyentity's. */
static int make_faces(fac_t *f, const int *sets, ftri_t *tri, int ntri, tool_err err)
{
    level_t *lv = f->lv;
    int     *pick = (int *)malloc(((size_t)ntri + 1) * sizeof *pick), i, j, k, n, r = 0;

    if (pick == NULL) return nomem(err);
    for (i = 0; i < lv->nnode && r == 0; i++) {
        int *const to[4] = { lv->node[i].front, lv->node[i].back, lv->node[i].agree, lv->node[i].disagree };
        f->node_faces[i].first = f->nface;
        for (j = 0; j < 4 && r == 0; j++) {
            const int *s = &sets[8 * i + 2 * j];
            int        before = f->nface;
            if (s[1] == 0) continue;
            if (s[1] < 0 || s[0] < 0 || s[1] > ntri || s[0] > ntri - s[1]) {
                r = tool_fail(err, "node %d: triangles %d+%d do not exist", i, s[0], s[1]);
                break;
            }
            for (n = 0, k = s[0]; k < s[0] + s[1]; k++) if (tri[k].ent < 0) pick[n++] = k;
            r = merge(f, tri, pick, n, err);
            to[j][1] = f->nface - before;
            to[j][0] = to[j][1] ? before : 0;
        }
        f->node_faces[i].num = f->nface - f->node_faces[i].first;
    }
    for (i = 0; i < lv->npoly && r == 0; i++) {
        int before = f->nface;
        for (n = 0, k = 0; k < ntri; k++) if (tri[k].ent == i) pick[n++] = k;
        r = merge(f, tri, pick, n, err);
        lv->poly[i].count = f->nface - before;
        lv->poly[i].first = lv->poly[i].count ? before : 0;
    }
    free(pick);
    for (i = lv->nnode - 1; i >= 0 && r == 0; i--) {
        lv_node_t *o = &lv->node[i];
        o->faces_below = f->node_faces[i].num;
        if (o->pos >= 0) { o->faces_below += lv->node[o->pos].faces_below; if (lv->node[o->pos].faces_below == 0) o->pos = -1; }
        if (o->neg >= 0) { o->faces_below += lv->node[o->neg].faces_below; if (lv->node[o->neg].faces_below == 0) o->neg = -1; }
    }
    return r;
}

/* --- output --------------------------------------------------------------- */

static int fill_level(fac_t *f, tool_err err)
{
    level_t *lv = f->lv;
    int      i, j, k, d, n = 0, maps = 0;
    use_t   *u = collect_uses(f, &n, 1);

    if (u == NULL) return nomem(err);
    lv->nvert = f->nvert;
    lv->ntexsys = f->nsys;
    lv->nface = f->nface;
    lv->vert = arena_alloc(&lv->mem, (size_t)f->nvert, sizeof *lv->vert);
    lv->texsys = (lv_texsys_t *)arena_alloc(&lv->mem, (size_t)f->nsys, sizeof *lv->texsys);
    lv->face = (lv_face_t *)arena_alloc(&lv->mem, (size_t)f->nface, sizeof *lv->face);
    if (lv->vert == NULL || lv->texsys == NULL || lv->face == NULL) goto oom;
    for (i = 0; i < f->nvert; i++) for (k = 0; k < 3; k++) lv->vert[i][k] = (float)f->vert[i][k];
    for (i = 0; i < f->nsys; i++)
        for (k = 0; k < 3; k++) { lv->texsys[i].m[k] = (float)f->sys[i].mu[k]; lv->texsys[i].n[k] = (float)f->sys[i].nu[k]; }
    for (i = 0; i < f->nface; i++) {
        const face_t *a = &f->face[i];
        const sys_t  *s = &f->sys[a->sys];
        lv_face_t    *o = &lv->face[i];
        o->plane = a->plane;
        o->texsys = a->sys;
        o->texture = a->sys ? s->tex : 0;
        o->flags = level_face_flags(a->trans) | (a->agree ? 0 : LV_FF_DISAGREE);
        level_floor_flag(lv, o);
        o->nv = a->nv;
        o->su = a->su;
        o->sv = a->sv;
        o->v = (int *)arena_alloc(&lv->mem, (size_t)a->nv, sizeof *o->v);
        o->color = (uint8_t *)arena_alloc(&lv->mem, (size_t)a->nv, 3);
        if (o->v == NULL || o->color == NULL) goto oom;
        memcpy(o->v, a->v, (size_t)a->nv * sizeof *o->v);
        for (j = 0; j < a->nv; j++) vertex_color(f, u, n, a, a->v[j], -1, o->color + 3 * j);
        for (d = 0; a->dim && d < f->ndimmer; d++) if (a->dim[d]) { o->nd++; maps++; }
        if (a->su) {
            double at[3], rel[3];
            if (!on_plane(f, a, a->s0, a->t0, at)) memcpy(at, a->centre, sizeof at);
            v_sub(at, s->p, rel);
            o->ou = (float)v_dot(rel, s->m);
            o->ov = (float)v_dot(rel, s->n);
            for (k = 0; k < 3; k++) o->origin[k] = (float)at[k];
            o->light = to_bytes(lv, a->sum, (size_t)a->su * (size_t)a->sv, f->opt->scale);
            if (o->light == NULL) goto oom;
        }
        o->dim_color = (uint8_t *)arena_alloc(&lv->mem, (size_t)o->nd * (size_t)o->nv, 3);
        if (o->dim_color == NULL) goto oom;
        for (k = 0, d = 0; a->dim && d < f->ndimmer; d++) {
            if (a->dim[d] == NULL) continue;
            for (j = 0; j < a->nv; j++) vertex_color(f, u, n, a, a->v[j], d, o->dim_color + 3 * (k * a->nv + j));
            k++;
        }
    }
    lv->ndimmer = f->ndimmer;
    lv->dimmer = (lv_dimmer_t *)arena_alloc(&lv->mem, (size_t)f->ndimmer, sizeof *lv->dimmer);
    lv->dimmap = (lv_dimmap_t *)arena_alloc(&lv->mem, (size_t)maps, sizeof *lv->dimmap);
    if (lv->dimmer == NULL || lv->dimmap == NULL) goto oom;
    for (d = 0; d < f->ndimmer; d++) {
        memcpy(lv->dimmer[d].name, f->dimmer[d], LV_NAME);
        lv->dimmer[d].first = lv->ndimmap;
        for (i = 0; i < f->nface; i++) {
            const face_t *a = &f->face[i];
            lv_dimmap_t  *m = &lv->dimmap[lv->ndimmap];
            if (a->dim == NULL || a->dim[d] == NULL) continue;
            m->face = i;
            m->dimmer = d;
            m->light = to_bytes(lv, a->dim[d], (size_t)a->su * (size_t)a->sv, f->opt->scale);
            if (m->light == NULL) goto oom;
            lv->ndimmap++;
        }
        lv->dimmer[d].count = lv->ndimmap - lv->dimmer[d].first;
    }
    free(u);
    return 0;
oom:
    free(u);
    return nomem(err);
}

static int run(fac_t *f, const tri_t *in, tool_err err)
{
    const tri_entity_t *e, *bsp = NULL;
    const char *c, *v;
    movers_t    mv = { NULL, 0 };
    int        *sets = NULL, ntri = 0, i, *ent;
    ftri_t     *tri = NULL;

    for (e = in->first; e; e = e->next) {
        c = tri_value(e, "classname");
        if (c == NULL) continue;
        if (strcmp(c, "bsp") == 0) {
            if (bsp != NULL) return tool_fail(err, "line %d: a second bsp entity", e->line);
            bsp = e;
        } else if (strcmp(c, "thing") == 0 && (v = tri_value(e, "thingtype")) != NULL) {
            int omni = strcmp(v, "OMNILIGHT") == 0;
            if ((omni || strcmp(v, "SPOTLIGHT") == 0) && read_light(f, e, omni, err) != 0) return -1;
        }
    }
    if (bsp == NULL) return tool_fail(err, "no bsp entity: not a .ra2 file");
    if ((v = tri_value(bsp, "version")) == NULL || strcmp(v, "3") != 0)
        return tool_fail(err, "version is %.40s, 3 is needed", v ? v : "missing");
    if ((v = tri_value(bsp, "NumPolyEntities")) != NULL && parse_i32(v, 0, 32767, &f->lv->npoly) != 0)
        return tool_fail(err, "bad NumPolyEntities \"%.40s\"", v);
    f->st->lights = f->nlight;
    f->lv->poly = (lv_poly_t *)arena_alloc(&f->lv->mem, (size_t)f->lv->npoly, sizeof *f->lv->poly);
    f->hash = (int *)malloc(HASH_SIZE * sizeof *f->hash);
    if (f->hash == NULL || f->lv->poly == NULL) return nomem(err);
    for (i = 0; i < HASH_SIZE; i++) f->hash[i] = -1;
    if (read_tree(f, bsp, &sets, err) != 0) return -1;
    f->sys_of_plane = (int *)arena_alloc(&f->mem, (size_t)f->lv->nplane, sizeof *f->sys_of_plane);
    f->node_faces = (span_t *)arena_alloc(&f->mem, (size_t)f->lv->nnode, sizeof *f->node_faces);
    f->stack = arena_alloc(&f->mem, (size_t)f->lv->nnode + 2, sizeof *f->stack);
    if (f->sys_of_plane == NULL || f->node_faces == NULL || f->stack == NULL ||
        array_room((void **)&f->sys, 0, &f->capsys, sizeof *f->sys) != 0) return nomem(err);
    memset(&f->sys[0], 0, sizeof f->sys[0]);
    f->nsys = 1;
    if (read_triangles(f, bsp, &tri, &ntri, err) != 0 || make_faces(f, sets, tri, ntri, err) != 0) return -1;
    if (f->nface == 0) return tool_fail(err, "no face is left");
    f->st->faces = f->nface;
    ent = (int *)arena_alloc(&f->mem, (size_t)f->nface, sizeof *ent);
    if (ent == NULL) return nomem(err);
    for (i = 0; i < f->nface; i++) {
        light_grid(f, &f->face[i]);
        if (f->face[i].ent >= 0 && f->face[i].cast) ent[mv.nent++] = i;
    }
    mv.ent = ent;
    for (i = 0; i < f->nface; i++) if (light_face(f, &mv, &f->face[i], err) != 0) return -1;
    if (close_edges(f, err) != 0 || fill_level(f, err) != 0) return -1;
    return level_actors(f->lv, in->first, err);
}

int facify(const char *ra2, size_t len, const facify_opts_t *opt, level_t *lv, facify_stats_t *st, tool_err err)
{
    tri_t in;
    fac_t f;
    int   r;

    memset(lv, 0, sizeof *lv);
    memset(st, 0, sizeof *st);
    memset(&f, 0, sizeof f);
    f.lv = lv;
    f.opt = opt;
    f.st = st;
    if (opt->max_samples < 64 || (opt->max_floor != 0 && opt->max_floor < 64) || !(opt->scale > 0.0f))
        return tool_fail(err, "the sample limits start at 64 and the scale must be positive");
    if (tri_parse(ra2, len, &in, err) != 0) return -1;
    r = run(&f, &in, err);
    if (r == 0) r = level_check(lv, err);
    tri_free(&in);
    free(f.vert); free(f.hnext); free(f.hash); free(f.sys); free(f.face); free(f.light); free(f.dimmer);
    arena_free(&f.mem);
    if (r != 0) level_free(lv);
    return r;
}
