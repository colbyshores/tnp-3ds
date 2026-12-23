/*
 * project.c — face projection and polygon span emission (see project.h for the
 * evidence map and the pinned-vs-port-decision split, mirrored in
 * project/README.md).
 *
 * No libc beyond <stdint.h>: floor/ceil/finiteness are three lines each, so this
 * object adds no libm symbol to the engine boundary check (span.c keeps the same
 * discipline). Rounding is done with floor(), which is exact and therefore
 * independent of the x87 rounding direction — the world pass runs under
 * 24-bit/chop (renderer.md §3, §13.1), where a rounding-mode-dependent
 * conversion such as lrintf() would silently change behaviour between a
 * headless test and a live frame.
 *
 * Provenance: spec-derived (GPL v2 posture), see project.h.
 */
#include "project.h"

#include <string.h>

#define PROJ_SUBDIV 16      /* pixels per perspective correction */


/* ------------------------------------------------------------------ */
/* Camera EYE is DAT_006b8090..98 (renderer.md §5 was WRONG that it was 0x6b8270;
 * 0x6b8270..78 is the normalized forward vector). Ren_View.origin carries the eye. */
/* ------------------------------------------------------------------ */

static Ren_Vec3 g_projEye;

void Proj_SetCameraOrigin(Ren_Vec3 origin)
{
    g_projEye = origin;
}

const Ren_Vec3 *Proj_CameraOrigin(void)
{
    return &g_projEye;
}

/* ------------------------------------------------------------------ */
/* Small numeric helpers (no libm)                                     */
/* ------------------------------------------------------------------ */

/* floor() for the finite, bounded range the rasteriser works in. The int path is the
 * common one: a console FPU converts to 32 bits in hardware, to 64 bits in software. */
static double proj_floor(double x)
{
    double i;

    if (x > -2147483648.0 && x < 2147483647.0)
        i = (double)(int32_t)x;           /* truncation toward zero */
    else
        i = (double)(long long)x;
    return (x < i) ? i - 1.0 : i;
}

/* ceil(x) as an int, for |x| already known to be small (screen coordinates). */
static int proj_ceil_i(double x)
{
    int i = (int)x;

    return ((double)i < x) ? i + 1 : i;
}

static double proj_ceil(double x)
{
    return -proj_floor(-x);
}

/*
 * Finiteness without <math.h>: NaN fails x == x, and +-inf (and anything
 * absurd) fails the magnitude test. Screen coordinates beyond 1e18 are
 * meaningless anyway and every use clamps to the clip rectangle first.
 */
static int proj_finite(double x)
{
    return (x == x) && (x > -1.0e18) && (x < 1.0e18);
}

/* Chop to int32, truncating toward zero, saturating (see Ren_FixedFromWorld). */
static int32_t proj_chop(double q)
{
    if (q >= 2147483648.0)
        return 0x7fffffff;
    if (q <= -2147483648.0)
        return (int32_t)-2147483647LL - 1;
    return (int32_t)q;
}

/* Round half up to int32, saturating. */
static int32_t proj_round_i(double q)
{
    q += 0.5;
    if (q > -2147483648.0 && q < 2147483647.0) {
        const int32_t i = (int32_t)q;

        return (double)i > q ? i - 1 : i;     /* floor */
    }
    return proj_chop(proj_floor(q));
}

/* ------------------------------------------------------------------ */
/* Proj_Face: world -> view -> screen                                  */
/* ------------------------------------------------------------------ */

/*
 * View-space staging. rx/ry/w are float, matching the original's float
 * transform under the 24-bit/chop bracket (§3, §13.1). u/v are double in 16.16
 * units: they stand in for the original's 16.16 fixed-point edge walk (§7,
 * VP_InsertSpan appends `{u_fp >> 16, v_fp >> 16, y}`), which is exact, and
 * double is the closest portable stand-in.
 */
typedef struct {
    float  rx, ry, w;
    double u, v;
} ProjViewVert;

/* Sutherland-Hodgman against one plane through the eye. Returns the vertex count. */
static int clip_plane(ProjViewVert *out, int cap, const ProjViewVert *in, int n,
                      const float p[3])
{
    const ProjViewVert *a = &in[0];
    double              da = (double)p[0] * a->rx + (double)p[1] * a->ry + (double)p[2] * a->w;
    const double        first = da;
    int                 i, m = 0;

    for (i = 0; i < n; i++) {
        const ProjViewVert *b = &in[i + 1 < n ? i + 1 : 0];
        const double        db = i + 1 < n ? (double)p[0] * b->rx + (double)p[1] * b->ry +
                                             (double)p[2] * b->w : first;

        if (da >= 0.0 && m < cap)
            out[m++] = *a;
        if ((da >= 0.0) != (db >= 0.0) && m < cap) {
            const double t = da / (da - db);
            ProjViewVert *o = &out[m++];
            o->rx = (float)(a->rx + t * ((double)b->rx - a->rx));
            o->ry = (float)(a->ry + t * ((double)b->ry - a->ry));
            o->w  = (float)(a->w  + t * ((double)b->w  - a->w));
            o->u  = a->u + t * (b->u - a->u);
            o->v  = a->v + t * (b->v - a->v);
        }
        a = b;
        da = db;
    }
    return m;
}

/*
 * Sutherland-Hodgman against the single half-space w >= nearW. Returns the
 * clipped count (0 when the polygon is entirely behind the near plane).
 */
static int clip_near(ProjViewVert *dst, int cap,
                     const ProjViewVert *src, int n, float nearW)
{
    int m = 0;
    int i;

    for (i = 0; i < n; i++) {
        const ProjViewVert *a = &src[i];
        const ProjViewVert *b = &src[i + 1 < n ? i + 1 : 0];
        int aIn = (a->w >= nearW) ? 1 : 0;
        int bIn = (b->w >= nearW) ? 1 : 0;

        if (aIn) {
            if (m >= cap)
                return m;
            dst[m++] = *a;
        }
        if (aIn != bIn) {
            /* aIn != bIn guarantees b->w != a->w. */
            float t = (nearW - a->w) / (b->w - a->w);
            if (m >= cap)
                return m;
            dst[m].rx = (float)(a->rx + t * (b->rx - a->rx));
            dst[m].ry = (float)(a->ry + t * (b->ry - a->ry));
            dst[m].w  = nearW;      /* exact: never a hair below the plane */
            dst[m].u  = a->u + (double)t * (b->u - a->u);
            dst[m].v  = a->v + (double)t * (b->v - a->v);
            m++;
        }
    }
    return m;
}

/* The numbers of a view that every face needs, kept until the view changes. */
static struct {
    int    width, height;
    float  vpFov, aspect, centreX, centreY;
    float  fx, fy, cx, cy;          /* focal lengths; centre - 0.5              */
    float  plane[4][3];             /* a*rx + b*ry + c*w >= 0: the screen edges  */
} g_scr;

static void screen_setup(const Ren_View *v)
{
    float vp, fx, fy, cx, cy;
    int   k;

    if (g_scr.width == v->width && g_scr.height == v->height && g_scr.vpFov == v->vpFov &&
        g_scr.aspect == v->aspect && g_scr.centreX == v->centreX &&
        g_scr.centreY == v->centreY)
        return;
    vp = (v->vpFov > 0.0f) ? v->vpFov : 1.5f;
    fx = (float)v->width / vp;
    fy = fx * v->aspect;
    cx = v->centreX - 0.5f;
    cy = v->centreY - 0.5f;
    {
        const float plane[4][3] = {
            {  fx, 0.0f, cx + 0.5f }, { -fx, 0.0f, (float)v->width - 0.5f - cx },
            { 0.0f, -fy, cy + 0.5f }, { 0.0f,  fy, (float)v->height - 0.5f - cy }
        };
        for (k = 0; k < 4; k++)
            memcpy(g_scr.plane[k], plane[k], sizeof plane[k]);
    }
    g_scr.width = v->width;     g_scr.height = v->height;
    g_scr.vpFov = v->vpFov;     g_scr.aspect = v->aspect;
    g_scr.centreX = v->centreX; g_scr.centreY = v->centreY;
    g_scr.fx = fx; g_scr.fy = fy; g_scr.cx = cx; g_scr.cy = cy;
}

/*
 * World -> view -> screen. Nearly every face the BSP hands over is hidden behind others,
 * and needs its outline only to find that out, so the texture coordinates are optional.
 */
static int proj_face(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut,
                     int wantUv)
{
    ProjViewVert src[PROJ_MAX_FACE_VERTS];
    ProjViewVert buf[2][2 * PROJ_MAX_FACE_VERTS];
    const ProjViewVert *poly = src;
    unsigned all = 0x1fu, any = 0u;       /* outside near / left / right / top / bottom */
    int n, i, m, sameX, sameY;

    if (!v || !f || !out || maxOut < 3)
        return PROJ_ERR_ARG;

    n = (int)f->vertexCount;
    if (!f->vertices || n < 3)
        return PROJ_REJECT;
    if (n > PROJ_MAX_FACE_VERTS)
        return PROJ_ERR_TOOMANY;          /* §6: vertexCount > 61 -> return */
    screen_setup(v);
    sameX = g_scr.plane[0][2] == g_scr.plane[1][2];
    sameY = g_scr.plane[2][2] == g_scr.plane[3][2];

    for (i = 0; i < n; i++) {
        const MapVertex *mv = f->vertices[i];
        ProjViewVert    *s = &src[i];
        Ren_Vec3         d;
        unsigned         code = 0u;
        double           a, c;

        if (!mv)
            return PROJ_ERR_ARG;
        d = Ren_V3Sub(Ren_V3(mv->x, mv->y, mv->z), v->origin);
        s->rx = Ren_V3Dot(d, v->right);
        s->ry = Ren_V3Dot(d, v->up);
        s->w  = Ren_V3Dot(d, v->forward);
        /* The signs of the sums clip_plane forms. The products of two floats are exact in
         * a double, so comparing them says the same as adding them, and one look at |a|
         * settles both edges of the usual vertex. */
        if (!(s->w >= PROJ_NEAR_W))
            code |= 1u;
        a = (double)g_scr.plane[1][0] * s->rx;
        c = (double)g_scr.plane[0][2] * s->w;
        if (!(c >= (a < 0.0 ? -a : a)) || !sameX) {
            if (!(c >= a)) code |= 2u;
            if (!((double)g_scr.plane[1][2] * s->w >= -a)) code |= 4u;
        }
        a = (double)g_scr.plane[3][1] * s->ry;
        c = (double)g_scr.plane[2][2] * s->w;
        if (!(c >= (a < 0.0 ? -a : a)) || !sameY) {
            if (!(c >= a)) code |= 8u;
            if (!((double)g_scr.plane[3][2] * s->w >= -a)) code |= 16u;
        }
        all &= code;
        any |= code;
    }
    if (all != 0u)
        return PROJ_REJECT;               /* wholly beyond one edge, or behind the eye */

    /*
     * uv -> vertex mapping. The face record carries no per-vertex texture
     * coordinates; u/v come from the texture-system basis (map-geometry.md §2).
     *
     * 16.16 through the pinned span-start chop (renderer.md §3, span.h
     * Ren_FixedFromWorld) with w = 1.
     *
     * Surface texels: PINNED basis (texsys S/T) taken relative to the face's
     * surface origin (+0x48..+0x50). On the shipped maps 99.9% of lit faces land
     * in [0, 16*(lightWidth-1)] x [0, 16*(lightHeight-1)], i.e. inside their own
     * baked surface. originU/V (+0x40) is a fraction of the TEXTURE size and is
     * applied by whoever knows that size (the bake, or the unlit path).
     */
    if (wantUv) {
        double sx = 0.0, sy = 0.0, sz = 0.0;
        double tx = 0.0, ty = 0.0, tz = 0.0;

        if (f->texSys) {
            sx = f->texSys->uv[0]; sy = f->texSys->uv[1]; sz = f->texSys->uv[2];
            tx = f->texSys->uv[3]; ty = f->texSys->uv[4]; tz = f->texSys->uv[5];
        }
        for (i = 0; i < n; i++) {
            const MapVertex *mv = f->vertices[i];
            const double     x = (double)mv->x - f->uv[2], y = (double)mv->y - f->uv[3];
            const double     z = (double)mv->z - f->f50;

            src[i].u = (double)Ren_FixedFromWorld(x * sx + y * sy + z * sz, 1.0);
            src[i].v = (double)Ren_FixedFromWorld(x * tx + y * ty + z * tz, 1.0);
        }
    } else {
        for (i = 0; i < n; i++)
            src[i].u = src[i].v = 0.0;
    }

    m = n;
    /*
     * Near-plane clip (port decision, PD-3): §6 is silent and §14.5 leaves the
     * clipped rasteriser FUN_0048e520 unresolved, so the polygon is clipped
     * against w >= PROJ_NEAR_W to keep the divisor away from zero and the result
     * at >= 3 vertices.
     */
    if ((any & 1u) != 0u) {
        m = clip_near(buf[0], (int)(sizeof(buf[0]) / sizeof(buf[0][0])), src, n, PROJ_NEAR_W);
        if (m < 3)
            return PROJ_REJECT;
        poly = buf[0];
        any = 0x1fu;                      /* the cut has new corners: try every edge */
    }
    /* Then against the screen edges some vertex is beyond, still in view space where u/v are
     * linear. Without this the per-vertex clamp below moved a vertex but kept its u/v, which
     * smeared the texture of every face that crosses the screen border. */
    for (i = 0; i < 4; i++) {
        ProjViewVert *to = poly == buf[0] ? buf[1] : buf[0];

        if ((any & (2u << i)) == 0u)
            continue;
        m = clip_plane(to, 2 * PROJ_MAX_FACE_VERTS, poly, m, g_scr.plane[i]);
        if (m < 3)
            return PROJ_REJECT;
        poly = to;
    }
    if (m > maxOut)
        return PROJ_ERR_SMALL;

    /*
     * Screen mapping (projection.md §1/§4). R_TransformPoly (FUN_0048f250,
     * decomp :125240-125241) projects
     *     sx = (rx/w)*fx + (centreX - 0.5)
     *     sy = (centreY - 0.5) - (ry/w)*fy
     * with fx = width/vp_fov and fy = fx*aspect — the 4:3 factor lands on the
     * Y focal, not the X focal as the previous port formula had it. vp_fov is
     * threaded on the view (engine default 1.5 -> hFOV 73.74 / vFOV 58.72 deg);
     * a non-positive divisor falls back to that default. Float arithmetic, to
     * match the original's float transform under the 24-bit/chop bracket.
     */
    {
        const float fx = g_scr.fx, fy = g_scr.fy, cx = g_scr.cx, cy = g_scr.cy;
        const float xMax = (float)v->width - 0.5f, yMax = (float)v->height - 0.5f;

        for (i = 0; i < m; i++) {
            const float inv_w = 1.0f / poly[i].w;   /* true perspective divide */
            float       x = cx + fx * (poly[i].rx * inv_w);
            float       y = cy - fy * (poly[i].ry * inv_w);

            /* Engine clamps each projected vertex to [-0.5, dim-0.5]
             * (R_TransformPoly :125243-125258); span clipping also ran, but keep
             * the per-vertex clamp to match the transform exactly. */
            if (x < -0.5f) x = -0.5f;
            else if (x > xMax) x = xMax;
            if (y < -0.5f) y = -0.5f;
            else if (y > yMax) y = yMax;
            out[i].x = x;
            out[i].y = y;
            out[i].u = wantUv ? proj_chop(poly[i].u) : 0;
            out[i].v = wantUv ? proj_chop(poly[i].v) : 0;
            out[i].w = inv_w;                        /* r3d.h: w is 1/depth */
        }
    }
    return m;
}

int Proj_Face(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut)
{
    return proj_face(v, f, out, maxOut, 1);
}

int Proj_FaceShape(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut)
{
    return proj_face(v, f, out, maxOut, 0);
}

/* ------------------------------------------------------------------ */
/* Proj_DrawFace: convex polygon -> horizontal spans                   */
/* ------------------------------------------------------------------ */

/* ---- coverage ----------------------------------------------------------- *
 * Per row, the still-open pixel intervals in ascending order. Drawing near-to-far and
 * taking intervals as they are filled leaves the same picture as painting far-to-near,
 * without touching hidden pixels (retail keeps equivalent span lists, 0x499700). */
void Proj_CoverInit(ProjCover *c, int width, int height)
{
    int y;

    c->rows = height < PROJ_COVER_ROWS ? height : PROJ_COVER_ROWS;
    c->openRows = c->rows;
    c->far = NULL;
    for (y = 0; y < c->rows; y++) {
        c->n[y] = 1;
        c->iv[y][0].a = 0;
        c->iv[y][0].b = (int16_t)(width - 1);
        c->first[y] = 0;
        c->last[y]  = (int16_t)(width - 1);
    }
}

static void cover_extent(ProjCover *c, int y)
{
    c->first[y] = c->n[y] != 0 ? c->iv[y][0].a : INT16_MAX;
    c->last[y]  = c->n[y] != 0 ? c->iv[y][c->n[y] - 1].b : INT16_MIN;
}

int Proj_CoverOpen(const ProjCover *c, int y, int x0, int x1)
{
    int i;
    if (y < 0 || y >= c->rows)
        return 0;
    for (i = 0; i < c->n[y]; i++)
        if (c->iv[y][i].a <= x1 && c->iv[y][i].b >= x0)
            return 1;
    return 0;
}

/* Claim the first open run inside [x0, x1]; 0 when nothing is open there. */
int Proj_CoverTake(ProjCover *c, int y, int x0, int x1, int *a, int *b)
{
    ProjInterval *v;
    int           i, k, s, e;

    if (y < 0 || y >= c->rows)
        return 0;
    v = c->iv[y];
    for (i = 0; i < c->n[y]; i++) {
        if (v[i].b < x0)
            continue;
        if (v[i].a > x1)
            return 0;
        s = v[i].a > x0 ? v[i].a : x0;
        e = v[i].b < x1 ? v[i].b : x1;
        if (s > v[i].a && e < v[i].b && c->n[y] < PROJ_COVER_SPANS) {
            for (k = c->n[y]; k > i + 1; k--) v[k] = v[k - 1];
            v[i + 1].a = (int16_t)(e + 1); v[i + 1].b = v[i].b;
            v[i].b = (int16_t)(s - 1);
            c->n[y]++;
        } else if (s > v[i].a && e < v[i].b) {
            e = v[i].b;                 /* list full: give up the tail (never seen) */
            v[i].b = (int16_t)(s - 1);
        } else if (s > v[i].a) {
            v[i].b = (int16_t)(s - 1);
        } else if (e < v[i].b) {
            v[i].a = (int16_t)(e + 1);
        } else {
            for (k = i + 1; k < c->n[y]; k++) v[k - 1] = v[k];
            if (--c->n[y] == 0) c->openRows--;
        }
        cover_extent(c, y);
        *a = s; *b = e;
        return 1;
    }
    return 0;
}

/* One row's u/z, v/z, 1/z lines, valid for pixel centres lo..hi. */
typedef struct { double xl, ul, vl, zl, du, dv, dz; int lo, hi; } SpanGrad;

static void grad_at(const SpanGrad *g, int x, double *u, double *v)
{
    /* a cell edge outside the span is clamped to its end pixel, so nothing is ever
     * extrapolated beyond the polygon */
    double t, z;
    if (x < g->lo) x = g->lo;
    if (x > g->hi + 1) x = g->hi + 1;
    t = (double)x - g->xl;
    z = g->zl + t * g->dz;
    if (!(z > 1e-12)) z = 1e-12;
    z = 1.0 / z;
    *u = (g->ul + t * g->du) * z;
    *v = (g->vl + t * g->dv) * z;
}

/* What the pixel loop needs of a texture, settled once per polygon. `plain` is 0 when only
 * Ren_DrawTexturedSpan can do it (wrapping, a Z stage, an odd texture). */
typedef struct {
    const uint8_t *pixels;
    uint32_t       stride, uMax, vMax;
    int            plain;
} PieceTex;

static void piece_setup(PieceTex *p, const Ren_DrawState *ds, const Ren_Texture *tex)
{
    uint32_t uLast, vLast;

    p->plain = 0;
    if (tex == NULL || tex->pixels == NULL || tex->wrap || tex->stride < tex->width ||
        tex->width <= 0 || tex->height <= 0 || tex->width > 0x4000 || tex->height > 0x4000 ||
        (ds->zbuf != NULL && (ds->zTest || ds->zWrite)))
        return;
    /* the clamp range of Ren_DrawTexturedSpan */
    uLast = ((uint32_t)tex->width << 16) - 1u;
    vLast = ((uint32_t)tex->height << 16) - 1u;
    p->uMax = tex->uClampMax > 0 && (uint32_t)tex->uClampMax < uLast ? (uint32_t)tex->uClampMax : uLast;
    p->vMax = tex->vClampMax > 0 && (uint32_t)tex->vClampMax < vLast ? (uint32_t)tex->vClampMax : vLast;
    p->pixels = tex->pixels;
    p->stride = (uint32_t)tex->stride;
    p->plain = 1;
}

/* Up to PROJ_SUBDIV pixels from (u, v). 0 = the coordinates may leave the clamp range. */
static inline int piece_plain(const PieceTex *p, uint8_t *dst, int n, uint32_t u, uint32_t v,
                              int32_t du, int32_t dv)
{
    const uint8_t *const src = p->pixels;
    const uint32_t       stride = p->stride;
    const int32_t        lim = 1 << 26;         /* so that 15 steps cannot wrap around */

    if (du >= lim || du <= -lim || dv >= lim || dv <= -lim ||
        u > p->uMax || v > p->vMax ||
        u + (uint32_t)du * (uint32_t)(n - 1) > p->uMax ||
        v + (uint32_t)dv * (uint32_t)(n - 1) > p->vMax)
        return 0;
    for (; n >= 4; n -= 4, dst += 4) {
        dst[0] = src[(v >> 16) * stride + (u >> 16)]; u += (uint32_t)du; v += (uint32_t)dv;
        dst[1] = src[(v >> 16) * stride + (u >> 16)]; u += (uint32_t)du; v += (uint32_t)dv;
        dst[2] = src[(v >> 16) * stride + (u >> 16)]; u += (uint32_t)du; v += (uint32_t)dv;
        dst[3] = src[(v >> 16) * stride + (u >> 16)]; u += (uint32_t)du; v += (uint32_t)dv;
    }
    for (; n > 0; n--) {
        *dst++ = src[(v >> 16) * stride + (u >> 16)];
        u += (uint32_t)du;
        v += (uint32_t)dv;
    }
    return 1;
}

static void draw_piece(Ren_DrawState *ds, const Ren_Texture *tex, const PieceTex *pt,
                       const SpanGrad *g, int y, int x0, int x1)
{
    uint8_t *row = ds->fb->pixels + (size_t)y * (size_t)ds->fb->stride;
    int      cell = x0 & ~(PROJ_SUBDIV - 1);
    double   u0, v0, u1, v1;

    grad_at(g, cell, &u0, &v0);
    while (cell <= x1) {
        int    from = cell < g->lo ? g->lo : cell;
        int    to   = cell + PROJ_SUBDIV > g->hi + 1 ? g->hi + 1 : cell + PROJ_SUBDIV;
        int    a = x0 > from ? x0 : from, b = x1 < to - 1 ? x1 : to - 1;

        grad_at(g, to, &u1, &v1);
        if (a <= b) {
            const double   k = (to - from == PROJ_SUBDIV) ? 1.0 / PROJ_SUBDIV
                                                          : 1.0 / (double)(to - from);
            const int32_t  iu = proj_round_i((u1 - u0) * k), iv = proj_round_i((v1 - v0) * k);
            /* step from the cell start in the same integer increments either way */
            const uint32_t u = (uint32_t)proj_chop(u0) + (uint32_t)iu * (uint32_t)(a - from);
            const uint32_t v = (uint32_t)proj_chop(v0) + (uint32_t)iv * (uint32_t)(a - from);

            if (!pt->plain || !piece_plain(pt, row + a, b - a + 1, u, v, iu, iv))
                Ren_DrawTexturedSpan(ds, a, b, y, tex, (int32_t)u, (int32_t)v, iu, iv);
        }
        cell += PROJ_SUBDIV;
        u0 = u1; v0 = v1;
    }
}

/* One polygon edge as the row loop uses it. Row y is crossed when y lies in
 * [min, max) of the edge's y, i.e. for first <= y <= last; horizontal edges get an
 * empty range. The rest are the constant terms of the interpolation. */
typedef struct {
    int    first, last;
    double y0, dy, x, dx;
} ProjEdge;
typedef struct { double u, du, v, dv, z, dz; } ProjEdgeTex;

/* The first row at or below `y`, held inside lo..hi + 1. */
static int row_from(float y, int lo, int hi)
{
    const double r = proj_ceil((double)y);

    return !(r > (double)lo) ? lo : r > (double)hi ? hi + 1 : (int)r;
}

static void edges_build(ProjEdge *e, const Ren_ScreenVert *verts, int n, int lo, int hi)
{
    int i;

    for (i = 0; i < n; i++, e++) {
        const Ren_ScreenVert *a = &verts[i], *b = &verts[i + 1 < n ? i + 1 : 0];

        e->first = row_from(a->y < b->y ? a->y : b->y, lo, hi);
        e->last  = row_from(a->y < b->y ? b->y : a->y, lo, hi) - 1;
        e->y0 = a->y;
        e->dy = (double)b->y - e->y0;
        e->x  = a->x;
        e->dx = (double)b->x - e->x;
    }
}

/* ------------------------------------------------------------------ */

/* Pixels a..b of row y were just drawn with the span `g`; sure0..sure1 lie well inside it. */
static void far_note(ProjFar *f, const SpanGrad *g, int y, int a, int b, int sure0, int sure1)
{
    float z0, z1, least;
    int   t;

    z0 = (float)(g->zl + ((double)a - g->xl) * g->dz);
    z1 = (float)(g->zl + ((double)b - g->xl) * g->dz);
    if (z0 < f->all) f->all = z0;
    if (z1 < f->all) f->all = z1;
    if (a < sure0) a = sure0;
    if (b > sure1) b = sure1;
    if (a > b)
        return;
    z0 = (float)(g->zl + ((double)a - g->xl) * g->dz);
    z1 = (float)(g->zl + ((double)b - g->xl) * g->dz);
    least = z0 < z1 ? z0 : z1;
    for (t = a / PROJ_FAR_TILE; t <= b / PROJ_FAR_TILE; t++) {
        const int at = y * f->tiles + t;
        const int from = a > t * PROJ_FAR_TILE ? a : t * PROJ_FAR_TILE;
        const int to = b < (t + 1) * PROJ_FAR_TILE - 1 ? b : (t + 1) * PROJ_FAR_TILE - 1;

        if (least < f->least[at])
            f->least[at] = least;
        f->open[at] = (uint8_t)(f->open[at] - (to - from + 1));
        if (f->open[at] == 0u)
            f->tile[at] = f->least[at];
    }
}

void Proj_DrawFace(Ren_DrawState *ds, const Ren_Texture *tex,
                   const Ren_ScreenVert *verts, int n)
{
    Proj_DrawFaceCovered(ds, tex, verts, n, NULL);
}

void Proj_DrawFaceCovered(Ren_DrawState *ds, const Ren_Texture *tex,
                          const Ren_ScreenVert *verts, int n, ProjCover *cov)
{
    ProjEdge    edge[PROJ_MAX_SCREEN_VERTS];
    ProjEdgeTex et[PROJ_MAX_SCREEN_VERTS];
    PieceTex    pt;
    double yMin, yMax;
    int y, yFirst, yLast, i;

    if (!ds || !ds->fb || !ds->fb->pixels || !verts || n < 3)
        return;
    if (ds->clipX1 < ds->clipX0 || ds->clipY1 < ds->clipY0)
        return;

    yMin = yMax = verts[0].y;
    for (i = 0; i < n; i++) {
        if (!proj_finite((double)verts[i].x) || !proj_finite((double)verts[i].y))
            return;                       /* NaN/inf: reject the whole polygon */
        if ((double)verts[i].y < yMin) yMin = verts[i].y;
        if ((double)verts[i].y > yMax) yMax = verts[i].y;
    }

    /*
     * Pixels sit at INTEGER screen coordinates: the transform maps the view axis to
     * centre - 0.5 and the visible range to [-0.5, dim - 0.5]. Scanline range under
     * the half-open [top, bottom) coverage rule: row y is hit when y lies in
     * [yMin, yMax), so ceil(yMin) is the first such row and ceil(yMax) - 1 the last
     * (a shared vertex on a row is counted once).
     *
     * Clamped in double before the integer cast, exactly like the span bounds: a
     * finite-but-absurd y (proj_finite admits up to 1e18) must not be cast to
     * int out of range.
     */
    if (n > PROJ_MAX_SCREEN_VERTS)
        return;
    yFirst = row_from((float)yMin, ds->clipY0, ds->clipY1);
    yLast  = row_from((float)yMax, ds->clipY0, ds->clipY1) - 1;
    if (yFirst > yLast)
        return;
    edges_build(edge, verts, n, yFirst, yLast);
    if (tex != NULL) {
        piece_setup(&pt, ds, tex);
        for (i = 0; i < n; i++) {
            const Ren_ScreenVert *a = &verts[i], *b = &verts[i + 1 < n ? i + 1 : 0];

            et[i].z  = a->w;
            et[i].dz = (double)b->w - (double)a->w;
            et[i].u  = (double)a->u * a->w;
            et[i].du = (double)b->u * b->w - et[i].u;
            et[i].v  = (double)a->v * a->w;
            et[i].dv = (double)b->v * b->w - et[i].v;
        }
    }

    for (y = yFirst; y <= yLast; y++) {
        const double sample = (double)y;
        double xl = 0.0, xr = 0.0, tl = 0.0, tr = 0.0;
        double ul, vl, zl, ur, vr, zr;
        double sx0, sx1, inv;
        SpanGrad g;
        int crossings = 0, el = 0, er = 0;
        int x0, x1, x;

        if (cov != NULL && y < cov->rows && cov->n[y] == 0)
            continue;                                       /* row already complete */
        for (i = 0; i < n; i++) {
            const ProjEdge *e = &edge[i];
            double          t, xx;

            if (y < e->first || y > e->last)
                continue;                                   /* row not crossed */
            t  = (sample - e->y0) / e->dy;
            xx = e->x + t * e->dx;
            if (crossings == 0) {
                xl = xr = xx; tl = tr = t; el = er = i;
            } else if (xx < xl) {
                xl = xx; tl = t; el = i;
            } else if (xx > xr) {
                xr = xx; tr = t; er = i;
            }
            crossings++;
        }
        if (crossings < 2)
            continue;

        /* Span bounds, clamped to the clip rect in double before any cast. */
        sx0 = proj_ceil(xl);
        sx1 = proj_ceil(xr) - 1.0;
        if (sx0 < (double)ds->clipX0) sx0 = (double)ds->clipX0;
        if (sx1 > (double)ds->clipX1) sx1 = (double)ds->clipX1;
        if (!(sx0 <= sx1))
            continue;
        x0 = (int)sx0;
        x1 = (int)sx1;
        if (!tex) {
            Ren_DrawSolidSpan(ds, x0, x1, y, (uint8_t)PROJ_SOLID_COLOR);
            continue;
        }

        /* PINNED cadence (renderer.md span drawers): u and v are re-derived through
         * 1/z every 16 pixels and stepped linearly in between. The 16-pixel cells are
         * aligned to the SCREEN, so a span gives the same pixels whether it is drawn
         * whole or in the pieces the coverage buffer leaves open. */
        /* Edge crossings carry u/z, v/z and 1/z, which ARE linear in screen space. */
        ul = et[el].u + tl * et[el].du;  ur = et[er].u + tr * et[er].du;
        vl = et[el].v + tl * et[el].dv;  vr = et[er].v + tr * et[er].dv;
        zl = et[el].z + tl * et[el].dz;  zr = et[er].z + tr * et[er].dz;
        inv = (xr > xl) ? 1.0 / (xr - xl) : 0.0;
        g.xl = xl; g.ul = ul; g.vl = vl; g.zl = zl;
        g.du = (ur - ul) * inv; g.dv = (vr - vl) * inv; g.dz = (zr - zl) * inv;
        g.lo = x0; g.hi = x1;
        if (cov == NULL) {
            draw_piece(ds, tex, &pt, &g, y, x0, x1);
        } else {
            int a, b, sure0 = 0, sure1 = 0;
            if (cov->far != NULL) {
                sure0 = proj_ceil_i(xl + PROJ_FAR_EDGE);
                sure1 = proj_ceil_i(xr - PROJ_FAR_EDGE) - 1;
            }
            x = x0;
            while (x <= x1 && Proj_CoverTake(cov, y, x, x1, &a, &b)) {
                draw_piece(ds, tex, &pt, &g, y, a, b);
                if (cov->far != NULL)
                    far_note(cov->far, &g, y, a, b, sure0, sure1);
                x = b + 1;
            }
        }
    }
}

int Proj_FaceVisible(const Ren_ScreenVert *verts, int n, const ProjCover *cov)
{
    ProjEdge edge[PROJ_MAX_SCREEN_VERTS];
    float    yMin, yMax, xMin, xMax;
    int      y, yLast, bx0, bx1, i, built = 0;

    if (verts == NULL || cov == NULL || n < 3 || n > PROJ_MAX_SCREEN_VERTS)
        return 0;
    yMin = yMax = verts[0].y;
    xMin = xMax = verts[0].x;
    for (i = 1; i < n; i++) {
        if (verts[i].y < yMin) yMin = verts[i].y;
        if (verts[i].y > yMax) yMax = verts[i].y;
        if (verts[i].x < xMin) xMin = verts[i].x;
        if (verts[i].x > xMax) xMax = verts[i].x;
    }
    if (!proj_finite(xMin) || !proj_finite(xMax) || !proj_finite(yMin) || !proj_finite(yMax))
        return 0;
    y     = row_from(yMin, 0, cov->rows - 1);
    yLast = row_from(yMax, 0, cov->rows - 1) - 1;
    /* The columns the outline can reach, one wider than its corners say so that the
     * rounding of a crossing cannot fall outside; -1..32767 is all a row can hold. */
    bx0 = xMin <= 0.0f ? -1 : xMin >= 32767.0f ? 32767 : proj_ceil_i(xMin) - 1;
    bx1 = xMax <= 0.0f ? 1 : xMax >= 32767.0f ? 32767 : proj_ceil_i(xMax);
    for (; y <= yLast; y++) {
        const double sample = (double)y;
        double       xl = 1e30, xr = -1e30;

        if (cov->first[y] > bx1 || cov->last[y] < bx0 || !Proj_CoverOpen(cov, y, bx0, bx1))
            continue;                       /* nothing left to win on this row */
        if (!built) {
            edges_build(edge, verts, n, y, yLast);
            built = 1;
        }
        for (i = 0; i < n; i++) {           /* same edge rule as the rasteriser */
            const ProjEdge *e = &edge[i];
            double          x;

            if (y < e->first || y > e->last)
                continue;
            x = e->x + (sample - e->y0) / e->dy * e->dx;
            if (x < xl) xl = x;
            if (x > xr) xr = x;
        }
        if (xl <= xr) {
            const int x0 = proj_ceil_i(xl), x1 = proj_ceil_i(xr) - 1;
            if (x0 <= x1 && Proj_CoverOpen(cov, y, x0, x1))
                return 1;
        }
    }
    return 0;
}
