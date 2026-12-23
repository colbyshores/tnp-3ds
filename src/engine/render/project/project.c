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

#include <limits.h>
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
    else if (x > -4503599627370496.0 && x < 4503599627370496.0)
        i = (double)(long long)x;
    else
        return x;                         /* beyond 2^52 every double is whole; NaN, inf */
    return (x < i) ? i - 1.0 : i;
}

/* ceil(x) as an int, for screen coordinates: held within +-1e9, NaN gives -1e9. */
static int proj_ceil_i(double x)
{
    int i;

    if (!(x > -1.0e9))
        return -1000000000;
    if (x > 1.0e9)
        return 1000000000;
    i = (int)x;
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

/* Chop to int32, truncating toward zero, saturating (see Ren_FixedFromWorld); NaN: the least. */
static int32_t proj_chop(double q)
{
    if (q >= 2147483648.0)
        return 0x7fffffff;
    if (!(q > -2147483648.0))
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
static float g_nearest;

/* `_DAT_00691590`, which 0x48d890 (decomp 119887, 120803) compares with the mip distances. */
float Proj_NearestDepth(void) { return g_nearest; }

/* The corners of the last face seen from the eye, for Proj_FaceAgain. */
static struct {
    const MapFace *face;
    unsigned       any;
    ProjViewVert   at[PROJ_MAX_FACE_VERTS];
} g_seen;

enum { SHAPE, WHOLE, AGAIN };             /* AGAIN = WHOLE for the last face, which was in view */
static int proj_face(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut,
                     int want)
{
    ProjViewVert *const src = g_seen.at;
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

    if (want == AGAIN) {
        all = 0u;
        any = g_seen.any;
    }
    g_seen.face = NULL;
    for (i = 0; i < n && want != AGAIN; i++) {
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
    g_seen.face = f;
    g_seen.any = any;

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
    if (want != SHAPE) {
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
     * Near-plane clip: the polygon is cut at w >= PROJ_NEAR_W, as 0x48fc10 does.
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

        g_nearest = poly[0].w;
        for (i = 0; i < m; i++) {
            const float inv_w = 1.0f / poly[i].w;   /* true perspective divide */
            float       x = cx + fx * (poly[i].rx * inv_w);
            float       y = cy - fy * (poly[i].ry * inv_w);

            if (poly[i].w < g_nearest)
                g_nearest = poly[i].w;
            /* Engine clamps each projected vertex to [-0.5, dim-0.5]
             * (R_TransformPoly :125243-125258); span clipping also ran, but keep
             * the per-vertex clamp to match the transform exactly. */
            if (x < -0.5f) x = -0.5f;
            else if (x > xMax) x = xMax;
            if (y < -0.5f) y = -0.5f;
            else if (y > yMax) y = yMax;
            out[i].x = x;
            out[i].y = y;
            out[i].u = want != SHAPE ? proj_chop(poly[i].u) : 0;
            out[i].v = want != SHAPE ? proj_chop(poly[i].v) : 0;
            out[i].w = inv_w;                        /* r3d.h: w is 1/depth */
        }
    }
    return m;
}

int Proj_Face(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut)
{
    return proj_face(v, f, out, maxOut, WHOLE);
}

int Proj_FaceAgain(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut)
{
    return proj_face(v, f, out, maxOut, f != NULL && g_seen.face == f ? AGAIN : WHOLE);
}

int Proj_FaceShape(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut)
{
    return proj_face(v, f, out, maxOut, SHAPE);
}

/* ------------------------------------------------------------------ */
/* Proj_DrawFace: convex polygon -> horizontal spans                   */
/* ------------------------------------------------------------------ */

/* ---- coverage ----------------------------------------------------------- *
 * Per row, the still-open pixel intervals in ascending order. Drawing near-to-far and
 * taking intervals as they are filled leaves the same picture as painting far-to-near,
 * without touching hidden pixels (retail keeps equivalent span lists, 0x499700). */
int Proj_CoverInit(ProjCover *c, int width, int height)
{
    int y;

    c->rows = c->openRows = 0;
    c->far = NULL;
    c->later = NULL;
    if (width <= 0 || height <= 0 || width > PROJ_COVER_WIDTH || height > PROJ_COVER_ROWS)
        return 0;
    c->rows = height;
    c->openRows = c->rows;
    for (y = 0; y < c->rows; y++) {
        c->n[y] = 1;
        c->iv[y][0].a = 0;
        c->iv[y][0].b = (int16_t)(width - 1);
        c->first[y] = 0;
        c->last[y]  = (int16_t)(width - 1);
    }
    return 1;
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

/* Claim the first open run inside [x0, x1]; 0 when nothing is open there. A row never runs
 * out of intervals: two of them have a closed pixel between them, so there are at most
 * (width + 1) / 2, which is what `iv` holds. */
static inline int cover_take(ProjCover *c, int y, int x0, int x1, int *a, int *b)
{
    ProjInterval *v = c->iv[y];
    const int     n = c->n[y];
    int           i, k, s, e;

    for (i = 0; i < n; i++) {
        if (v[i].b < x0)
            continue;
        if (v[i].a > x1)
            return 0;
        s = v[i].a > x0 ? v[i].a : x0;
        e = v[i].b < x1 ? v[i].b : x1;
        if (s > v[i].a && e < v[i].b) {
            for (k = n; k > i + 1; k--) v[k] = v[k - 1];
            v[i + 1].a = (int16_t)(e + 1); v[i + 1].b = v[i].b;
            v[i].b = (int16_t)(s - 1);
            c->n[y]++;
        } else if (s > v[i].a) {
            v[i].b = (int16_t)(s - 1);
        } else if (e < v[i].b) {
            v[i].a = (int16_t)(e + 1);
        } else {
            for (k = i + 1; k < n; k++) v[k - 1] = v[k];
            if (--c->n[y] == 0) c->openRows--;
        }
        cover_extent(c, y);
        *a = s; *b = e;
        return 1;
    }
    return 0;
}

int Proj_CoverTake(ProjCover *c, int y, int x0, int x1, int *a, int *b)
{
    return y >= 0 && y < c->rows && cover_take(c, y, x0, x1, a, b);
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
 * Ren_DrawTexturedSpan can do it (a Z stage, an odd texture); `wrap`: the texture repeats,
 * and the masks do that. */
typedef struct {
    const uint8_t *pixels;
    uint32_t       stride, uMax, vMax, uMask, vMask;
    int            plain, wrap;
    int            tame;        /* every corner has 1/w > 1e-9 and |u|, |v| < 2^29 */
} PieceTex;

static void piece_setup(PieceTex *p, const Ren_DrawState *ds, const Ren_Texture *tex)
{
    uint32_t uLast, vLast;

    p->plain = 0;
    /* (the last test: every index below fits 32 bits) */
    if (tex == NULL || tex->pixels == NULL || tex->stride < tex->width ||
        tex->width <= 0 || tex->height <= 0 || tex->width > 0x4000 || tex->height > 0x4000 ||
        (ds->zbuf != NULL && (ds->zTest || ds->zWrite)) ||
        (uint64_t)(uint32_t)tex->stride * (uint32_t)tex->height > UINT32_MAX)
        return;
    /* the clamp range of Ren_DrawTexturedSpan */
    uLast = ((uint32_t)tex->width << 16) - 1u;
    vLast = ((uint32_t)tex->height << 16) - 1u;
    p->uMax = tex->uClampMax > 0 && (uint32_t)tex->uClampMax < uLast ? (uint32_t)tex->uClampMax : uLast;
    p->vMax = tex->vClampMax > 0 && (uint32_t)tex->vClampMax < vLast ? (uint32_t)tex->vClampMax : vLast;
    p->pixels = tex->pixels;
    p->stride = (uint32_t)tex->stride;
    p->uMask = (uint32_t)tex->width - 1u;
    p->vMask = (uint32_t)tex->height - 1u;
    p->wrap = tex->wrap;
    p->plain = !tex->wrap || ((p->uMask & (uint32_t)tex->width) == 0u &&
                              (p->vMask & (uint32_t)tex->height) == 0u);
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

/* The same for a repeating texture; nothing can leave it. */
static void piece_wrap(const PieceTex *p, uint8_t *dst, int n, uint32_t u, uint32_t v,
                       uint32_t du, uint32_t dv)
{
    const uint8_t *const src = p->pixels;
    const uint32_t       stride = p->stride, uMask = p->uMask, vMask = p->vMask;

    for (; n > 0; n--, u += du, v += dv)
        *dst++ = src[((v >> 16) & vMask) * stride + ((u >> 16) & uMask)];
}

/* proj_round_i for |x| < 2^30. */
static inline int32_t round_small(double x)
{
    int32_t i;

    x += 0.5;
    i = (int32_t)x;
    return (double)i > x ? i - 1 : i;
}

/*
 * draw_piece for a tame polygon and a plain texture: the same numbers, minus the tests such a
 * polygon does not need. Between its corners nothing can be out of range. Only the end of the
 * span's last cell, hi + 1, can lie past the edge, by less than a pixel, and is looked at.
 * Returns the first pixel not drawn: a cell may leave the texture, or end in a wild place.
 */
static int draw_tame(const PieceTex *pt, const SpanGrad *g, uint8_t *row, int x0, int x1)
{
    /* 1.0 / n */
    static const double part[PROJ_SUBDIV + 1] = {
        0.0, 1.0, 1.0 / 2, 1.0 / 3, 1.0 / 4, 1.0 / 5, 1.0 / 6, 1.0 / 7, 1.0 / 8, 1.0 / 9,
        1.0 / 10, 1.0 / 11, 1.0 / 12, 1.0 / 13, 1.0 / 14, 1.0 / 15, 1.0 / 16 };
    const uint8_t *const src = pt->pixels;
    const uint32_t       stride = pt->stride, uMax = pt->uMax, vMax = pt->vMax;
    const double         xl = g->xl, ul = g->ul, vl = g->vl, zl = g->zl;
    const double         gu = g->du, gv = g->dv, gz = g->dz;
    const int            hi = g->hi;
    int                  from = x0 & ~(PROJ_SUBDIV - 1), to, a = x0;
    double               t, z, u0, v0, u1, v1;

    if (from < g->lo)
        from = g->lo;
    t = (double)from - xl;
    z = 1.0 / (zl + t * gz);
    u0 = (ul + t * gu) * z;
    v0 = (vl + t * gv) * z;
    for (; a <= x1; from = to, u0 = u1, v0 = v1) {
        uint32_t iu, iv, u, v;
        uint8_t *dst = row + a;
        int      n;

        to = (from & ~(PROJ_SUBDIV - 1)) + PROJ_SUBDIV;
        if (to > hi) {
            if (to > hi + 1)
                to = hi + 1;
            t = (double)to - xl;
            z = zl + t * gz;
            if (!(z > 1.0e-9))
                return a;
            z = 1.0 / z;
            u1 = (ul + t * gu) * z;
            v1 = (vl + t * gv) * z;
            if (!(u1 < 536870912.0 && u1 > -536870912.0 && v1 < 536870912.0 && v1 > -536870912.0))
                return a;
        } else {
            t = (double)to - xl;
            z = 1.0 / (zl + t * gz);
            u1 = (ul + t * gu) * z;
            v1 = (vl + t * gv) * z;
        }
        iu = (uint32_t)round_small((u1 - u0) * part[to - from]);
        iv = (uint32_t)round_small((v1 - v0) * part[to - from]);
        u = (uint32_t)(int32_t)u0 + iu * (uint32_t)(a - from);
        v = (uint32_t)(int32_t)v0 + iv * (uint32_t)(a - from);
        n = (x1 < to ? x1 + 1 : to) - a;
        if (u > uMax || v > vMax || u + iu * (uint32_t)(n - 1) > uMax ||
            v + iv * (uint32_t)(n - 1) > vMax)
            return a;
        a += n;
#define TEXEL(i) dst[i] = src[(v >> 16) * stride + (u >> 16)]; u += iu; v += iv
        if (n == PROJ_SUBDIV) {
            TEXEL(0);  TEXEL(1);  TEXEL(2);  TEXEL(3);  TEXEL(4);  TEXEL(5);  TEXEL(6);
            TEXEL(7);  TEXEL(8);  TEXEL(9);  TEXEL(10); TEXEL(11); TEXEL(12); TEXEL(13);
            TEXEL(14); TEXEL(15);
            continue;
        }
        for (; n >= 4; n -= 4, dst += 4) {
            TEXEL(0); TEXEL(1); TEXEL(2); TEXEL(3);
        }
        for (; n > 0; n--, dst++) {
            TEXEL(0);
        }
#undef TEXEL
    }
    return a;
}

static void draw_piece(Ren_DrawState *ds, const Ren_Texture *tex, const PieceTex *pt,
                       const SpanGrad *g, int y, int x0, int x1)
{
    uint8_t *row = ds->fb->pixels + (size_t)y * (size_t)ds->fb->stride;
    int      cell;
    double   u0, v0, u1, v1;

    if (pt->tame && (x0 = draw_tame(pt, g, row, x0, x1)) > x1)
        return;
    cell = x0 & ~(PROJ_SUBDIV - 1);
    grad_at(g, cell, &u0, &v0);
    while (cell <= x1) {
        int from, to, a, b;

        from = cell < g->lo ? g->lo : cell;
        to = cell + PROJ_SUBDIV > g->hi + 1 ? g->hi + 1 : cell + PROJ_SUBDIV;
        a = x0 > from ? x0 : from;
        b = x1 < to - 1 ? x1 : to - 1;

        grad_at(g, to, &u1, &v1);
        if (a <= b) {
            const double   k = (to - from == PROJ_SUBDIV) ? 1.0 / PROJ_SUBDIV
                                                          : 1.0 / (double)(to - from);
            const int32_t  iu = proj_round_i((u1 - u0) * k), iv = proj_round_i((v1 - v0) * k);
            /* step from the cell start in the same integer increments either way */
            const uint32_t u = (uint32_t)proj_chop(u0) + (uint32_t)iu * (uint32_t)(a - from);
            const uint32_t v = (uint32_t)proj_chop(v0) + (uint32_t)iv * (uint32_t)(a - from);

            if (pt->plain && pt->wrap)
                piece_wrap(pt, row + a, b - a + 1, u, v, (uint32_t)iu, (uint32_t)iv);
            else if (!pt->plain || !piece_plain(pt, row + a, b - a + 1, u, v, iu, iv))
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

/* Pixels a..b of row y were just drawn with the span `g`, which ends at xr. One that is too
 * close to the end of the span is not to be relied on (PROJ_FAR_EDGE); that can only be the
 * first or the last of the whole span. */
static void far_note(ProjFar *f, const SpanGrad *g, int y, int a, int b, double xr)
{
    const float z0 = (float)(g->zl + ((double)a - g->xl) * g->dz);
    const float z1 = (float)(g->zl + ((double)b - g->xl) * g->dz);
    const float most = z0 > z1 ? z0 : z1;
    float       least = z0 < z1 ? z0 : z1;
    const int   row = y * f->tiles;
    int         t;

    if (least < f->all) f->all = least;
    if (f->most != NULL)
        for (t = a / PROJ_FAR_TILE; t <= b / PROJ_FAR_TILE; t++)
            if (most > f->most[row + t])
                f->most[row + t] = most;
    if ((a == g->lo && (double)a < g->xl + PROJ_FAR_EDGE) ||
        (b == g->hi && (double)b >= xr - PROJ_FAR_EDGE)) {
        float e0, e1;

        if (a == g->lo && (double)a < g->xl + PROJ_FAR_EDGE) a++;
        if (b == g->hi && (double)b >= xr - PROJ_FAR_EDGE) b--;
        if (a > b)
            return;
        e0 = (float)(g->zl + ((double)a - g->xl) * g->dz);
        e1 = (float)(g->zl + ((double)b - g->xl) * g->dz);
        least = e0 < e1 ? e0 : e1;
    }
    for (t = a / PROJ_FAR_TILE; a <= b; t++) {
        const int at = row + t, end = (t + 1) * PROJ_FAR_TILE;
        const int left = f->open[at] - ((b < end ? b + 1 : end) - a);

        if (least < f->least[at])
            f->least[at] = least;
        f->open[at] = (uint8_t)left;
        if (left == 0)
            f->tile[at] = f->least[at];
        a = end;
    }
}

void Proj_DrawFace(Ren_DrawState *ds, const Ren_Texture *tex,
                   const Ren_ScreenVert *verts, int n)
{
    Proj_DrawFaceCovered(ds, tex, verts, n, NULL);
}

/* What a row needs of a polygon. */
typedef struct {
    ProjEdge    edge[PROJ_MAX_SCREEN_VERTS];
    ProjEdgeTex et[PROJ_MAX_SCREEN_VERTS];
    PieceTex    pt;
} Poly;

static void poly_texture(Poly *p, const Ren_DrawState *ds, const Ren_Texture *tex,
                         const Ren_ScreenVert *verts, int n)
{
    int i;

    piece_setup(&p->pt, ds, tex);
    p->pt.tame = p->pt.plain && !p->pt.wrap;
    for (i = 0; i < n; i++) {
        const Ren_ScreenVert *a = &verts[i], *b = &verts[i + 1 < n ? i + 1 : 0];
        ProjEdgeTex          *t = &p->et[i];

        p->pt.tame = p->pt.tame && a->w > 1.0e-9f && a->u < 1 << 29 && a->u > -(1 << 29) &&
                     a->v < 1 << 29 && a->v > -(1 << 29);
        t->z  = a->w;
        t->dz = (double)b->w - (double)a->w;
        t->u  = (double)a->u * a->w;
        t->du = (double)b->u * b->w - t->u;
        t->v  = (double)a->v * a->w;
        t->dv = (double)b->v * b->w - t->v;
    }
}

/* Where a row enters and leaves the polygon: x, the edge, and how far along it. */
typedef struct { double xl, xr, tl, tr; int el, er; } Crossing;

/* Among the edges live[0..lives - 1]. 0 = the row crosses fewer than two. */
static int row_cross(const Poly *p, const int *live, int lives, int y, Crossing *c)
{
    const double sample = (double)y;
    int          k, crossings = 0;

    if (lives == 2) {                       /* nearly always: which of them is on the left? */
        const ProjEdge *e = &p->edge[live[0]], *f = &p->edge[live[1]];
        const double    te = (sample - e->y0) / e->dy, xe = e->x + te * e->dx;
        const double    tf = (sample - f->y0) / f->dy, xf = f->x + tf * f->dx;
        const int       swap = xf < xe;

        c->xl = swap ? xf : xe;  c->xr = swap ? xe : xf;
        c->tl = swap ? tf : te;  c->tr = swap ? te : tf;
        c->el = live[swap];      c->er = live[!swap];
        return 1;
    }
    for (k = 0; k < lives; k++) {
        const int       i = live[k];
        const ProjEdge *e = &p->edge[i];
        const double    t = (sample - e->y0) / e->dy, xx = e->x + t * e->dx;

        if (crossings == 0) {
            c->xl = c->xr = xx; c->tl = c->tr = t; c->el = c->er = i;
        } else if (xx < c->xl) {
            c->xl = xx; c->tl = t; c->el = i;
        } else if (xx > c->xr) {
            c->xr = xx; c->tr = t; c->er = i;
        }
        crossings++;
    }
    return crossings >= 2;
}

/* The columns that the pixels of rows y..until can lie in, the same edges crossing them all.
 * Every step of row_cross's arithmetic only rises or only falls with y, so the ends tell. */
static void run_columns(const Poly *p, const int *live, int lives, int y, int until,
                        int *from, int *to)
{
    double lo = 1.0e9, hi = -1.0e9;
    int    k, end;

    for (k = 0; k < lives; k++) {
        const ProjEdge *e = &p->edge[live[k]];

        for (end = 0; end < 2; end++) {
            const double xx = e->x + ((double)(end ? until : y) - e->y0) / e->dy * e->dx;

            if (xx < lo) lo = xx;
            if (xx > hi) hi = xx;
        }
    }
    *from = proj_ceil_i(lo);
    *to   = proj_ceil_i(hi) - 1;
}

/* The row's lines. Edge crossings carry u/z, v/z and 1/z, which ARE linear in screen space. */
static void row_depth(const Poly *p, const Crossing *c, SpanGrad *g, double inv)
{
    g->xl = c->xl;
    g->zl = p->et[c->el].z + c->tl * p->et[c->el].dz;
    g->dz = (p->et[c->er].z + c->tr * p->et[c->er].dz - g->zl) * inv;
}

static void row_uv(const Poly *p, const Crossing *c, SpanGrad *g, double inv)
{
    g->ul = p->et[c->el].u + c->tl * p->et[c->el].du;
    g->vl = p->et[c->el].v + c->tl * p->et[c->el].dv;
    g->du = (p->et[c->er].u + c->tr * p->et[c->er].du - g->ul) * inv;
    g->dv = (p->et[c->er].v + c->tr * p->et[c->er].dv - g->vl) * inv;
}

/* The row's pixels inside the clip. 0 = none. proj_ceil_i holds them within the range of an int. */
static int row_bounds(const Ren_DrawState *ds, const Crossing *c, SpanGrad *g)
{
    g->lo = proj_ceil_i(c->xl);
    g->hi = proj_ceil_i(c->xr) - 1;
    if (g->lo < ds->clipX0) g->lo = ds->clipX0;
    if (g->hi > ds->clipX1) g->hi = ds->clipX1;
    return g->lo <= g->hi;
}

/* PINNED cadence (renderer.md span drawers): u and v are re-derived through 1/z every 16 pixels
 * and stepped linearly in between. The 16-pixel cells are aligned to the SCREEN, so a span gives
 * the same pixels whether it is drawn whole or in the pieces the coverage buffer leaves open. */
void Proj_DrawFaceCovered(Ren_DrawState *ds, const Ren_Texture *tex,
                          const Ren_ScreenVert *verts, int n, ProjCover *cov)
{
    Poly     p;
    int      live[PROJ_MAX_SCREEN_VERTS];   /* the edges crossed by rows up to `until` */
    double yMin, yMax;
    ProjPieces *later = cov != NULL ? cov->later : NULL;
    int y, yFirst, yLast, i, lives = 0, until = -1;
    int from = 0, to = 0;                   /* the columns those rows can reach */

    if (!ds || !ds->fb || !ds->fb->pixels || !verts || n < 3)
        return;
    if (ds->clipX1 < ds->clipX0 || ds->clipY1 < ds->clipY0)
        return;

    yMin = yMax = verts[0].y;
    for (i = 0; i < n; i++) {
        if (!proj_finite((double)verts[i].x) || !proj_finite((double)verts[i].y) ||
            !proj_finite((double)verts[i].w))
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
    edges_build(p.edge, verts, n, yFirst, yLast);
    if (tex != NULL)
        poly_texture(&p, ds, tex, verts, n);

    for (y = yFirst; y <= yLast; y++) {
        Crossing c;
        SpanGrad g;
        double   inv;
        int      x, a, b;

        if (cov != NULL && y < cov->rows && cov->n[y] == 0)
            continue;                                       /* row already complete */
        if (y > until) {                    /* an edge begins or ends: which ones cross now? */
            for (i = 0, lives = 0, until = yLast; i < n; i++) {
                if (y >= p.edge[i].first && y <= p.edge[i].last) {
                    live[lives++] = i;
                    if (p.edge[i].last < until) until = p.edge[i].last;
                } else if (p.edge[i].first > y && p.edge[i].first <= until) {
                    until = p.edge[i].first - 1;
                }
            }
            if (cov != NULL)
                run_columns(&p, live, lives, y, until, &from, &to);
        }
        if (cov != NULL && (y >= cov->rows || cov->first[y] > to || cov->last[y] < from))
            continue;                                       /* nothing left here */
        if (!row_cross(&p, live, lives, y, &c) || !row_bounds(ds, &c, &g))
            continue;
        if (tex == NULL) {
            Ren_DrawSolidSpan(ds, g.lo, g.hi, y, (uint8_t)PROJ_SOLID_COLOR);
            continue;
        }
        if (cov != NULL && !cover_take(cov, y, g.lo, g.hi, &a, &b))
            continue;
        inv = c.xr > c.xl ? 1.0 / (c.xr - c.xl) : 0.0;
        row_depth(&p, &c, &g, inv);
        if (later == NULL)
            row_uv(&p, &c, &g, inv);
        if (cov == NULL) {
            draw_piece(ds, tex, &p.pt, &g, y, g.lo, g.hi);
            continue;
        }
        do {
            if (later == NULL) {
                draw_piece(ds, tex, &p.pt, &g, y, a, b);
            } else if (later->n < later->cap) {
                ProjPiece *to = &later->at[later->n++];

                to->y = (int16_t)y;
                to->a = (int16_t)a;
                to->b = (int16_t)b;
            } else {
                row_uv(&p, &c, &g, inv);
                draw_piece(ds, tex, &p.pt, &g, y, a, b);
            }
            if (cov->far != NULL)
                far_note(cov->far, &g, y, a, b, c.xr);
            x = b + 1;
        } while (x <= g.hi && cover_take(cov, y, x, g.hi, &a, &b));
    }
}

void Proj_DrawPieces(Ren_DrawState *ds, const Ren_Texture *tex, const Ren_ScreenVert *verts, int n,
                     const ProjPiece *piece, int count)
{
    Poly     p;
    Crossing c;
    SpanGrad g;
    int      live[PROJ_MAX_SCREEN_VERTS], lives, i, y = INT_MIN, ok = 0;

    if (n < 3 || n > PROJ_MAX_SCREEN_VERTS)
        return;
    edges_build(p.edge, verts, n, ds->clipY0, ds->clipY1);
    poly_texture(&p, ds, tex, verts, n);
    for (; count > 0; count--, piece++) {
        if (piece->y != y) {
            y = piece->y;
            for (i = 0, lives = 0; i < n; i++)
                if (y >= p.edge[i].first && y <= p.edge[i].last)
                    live[lives++] = i;
            ok = row_cross(&p, live, lives, y, &c) && row_bounds(ds, &c, &g);
            if (ok) {
                const double inv = c.xr > c.xl ? 1.0 / (c.xr - c.xl) : 0.0;

                row_depth(&p, &c, &g, inv);
                row_uv(&p, &c, &g, inv);
            }
        }
        if (ok)
            draw_piece(ds, tex, &p.pt, &g, y, piece->a, piece->b);
    }
}

/* ------------------------------------------------------------------ */
/* Proj_DrawFaceBlended                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    const uint8_t *pixels, *trans;
    size_t         stride;
    int            mode, holes, wrap;
    uint32_t       uMask, vMask;            /* wrap */
    uint32_t       shift;                   /* 16 - log2 of the width */
    int32_t        uMax, vMax;              /* clamp */
} Blend;

/* Retail's depth of a pixel, one step nearer: the depth buffer comes from another rasteriser,
 * and a crack or a poster lies exactly in the plane of its wall, where retail always passes. */
static double blend_depth(const SpanGrad *g, int x)
{
    const double r = g->zl + ((double)x - g->xl) * g->dz;
    const double d = (r * (double)REN_Z_SCALE - (double)REN_Z_OFFSET) * (1.0 / 65536.0) + 1.0;

    return d > 0.0 ? d < 65535.0 ? d : 65535.0 : 0.0;
}

/* n pixels from (u, v) and depth d, all in 16.16. BLEND_RUN is the loop for one kind of face;
 * the coordinates are masked, which clamped ones do not need while they stay inside. */
#define BLEND_RUN(INDEX, HOLE, DRAW)                                                                  \
    for (; n > 0; n--, dst++, zb++, u += du, v += dv, d += dd) {                               \
        unsigned t;                                                                            \
        if ((d >> 16) + *zb < 65535u)                                                          \
            continue;                       /* behind */                                       \
        t = pixels[INDEX];                                                                     \
        if (HOLE)                                                                              \
            continue;                                                                          \
        DRAW;                                                                                  \
    }

#define ANYHOW ((v >> 16) & vMask) * stride + ((u >> 16) & uMask)
#define PACKED (((v >> shift) & vRow) | ((u >> 16) & uMask))     /* stride is a power of two */

static void blend_run(const Blend *b, uint8_t *dst, uint16_t *zb, int n, uint32_t u, uint32_t v,
                      uint32_t du, uint32_t dv, uint32_t d, uint32_t dd)
{
    const uint8_t *pixels = b->pixels, *trans = b->trans;
    const size_t   stride = b->stride;
    const uint32_t uMask = b->uMask, vMask = b->vMask;

    if (!b->wrap) {
        const int64_t ue = (int64_t)(int32_t)u + (int64_t)(int32_t)du * (n - 1);
        const int64_t ve = (int64_t)(int32_t)v + (int64_t)(int32_t)dv * (n - 1);

        if ((int32_t)u < 0 || (int32_t)v < 0 || (int32_t)u > b->uMax || (int32_t)v > b->vMax ||
            ue < 0 || ve < 0 || ue > b->uMax || ve > b->vMax) {
            for (; n > 0; n--, dst++, zb++, u += du, v += dv, d += dd) {   /* one at a time */
                Blend          one = *b;
                const int32_t  cu = (int32_t)u, cv = (int32_t)v;
                const uint32_t iu = (uint32_t)(cu < 0 ? 0 : cu > b->uMax ? b->uMax : cu);
                const uint32_t iv = (uint32_t)(cv < 0 ? 0 : cv > b->vMax ? b->vMax : cv);

                blend_run(&one, dst, zb, 1, iu, iv, 0u, 0u, d, 0u);
            }
            return;
        }
    }
    if (b->wrap && !b->holes && stride == (size_t)uMask + 1u) {
        /* glass, light shafts, liquids: most of what there is */
        const uint32_t shift = b->shift, vRow = vMask * (uMask + 1u);

        if (b->mode == PROJ_OVER) { BLEND_RUN(PACKED, 0, *dst = trans[t << 8 | *dst]) }
        else                      { BLEND_RUN(PACKED, 0, *dst = trans[(unsigned)*dst << 8 | t]) }
    } else if (b->mode == PROJ_CUT) {
        BLEND_RUN(ANYHOW, t == 0u, (*dst = (uint8_t)t, *zb = (uint16_t)(65535u - (d >> 16))))
    } else if (b->mode == PROJ_OVER) {
        if (b->holes) { BLEND_RUN(ANYHOW, t == 0u, *dst = trans[t << 8 | *dst]) }
        else          { BLEND_RUN(ANYHOW, 0, *dst = trans[t << 8 | *dst]) }
    } else {
        if (b->holes) { BLEND_RUN(ANYHOW, t == 0u, *dst = trans[(unsigned)*dst << 8 | t]) }
        else          { BLEND_RUN(ANYHOW, 0, *dst = trans[(unsigned)*dst << 8 | t]) }
    }
}

void Proj_DrawFaceBlended(Ren_DrawState *ds, const Ren_Texture *tex,
                          const Ren_ScreenVert *verts, int n, int mode, int holes,
                          const uint8_t *trans)
{
    ProjEdge    edge[PROJ_MAX_SCREEN_VERTS];
    ProjEdgeTex et[PROJ_MAX_SCREEN_VERTS];
    uint16_t    open[2 * PROJ_SUBDIV];
    Blend       bl;
    float       yMin, yMax;
    int         y, yFirst, yLast, i;

    if (ds == NULL || ds->fb == NULL || ds->fb->pixels == NULL || verts == NULL || n < 3 ||
        n > PROJ_MAX_SCREEN_VERTS || tex == NULL || tex->pixels == NULL || tex->width <= 0 ||
        tex->height <= 0 || tex->width > 0x4000 || tex->height > 0x4000 ||
        tex->stride < tex->width || (mode != PROJ_CUT && trans == NULL))
        return;
    bl.pixels = tex->pixels;
    bl.trans  = trans;
    bl.stride = (size_t)tex->stride;
    bl.mode   = mode;
    bl.holes  = holes || mode == PROJ_CUT;
    bl.wrap   = tex->wrap && (tex->width & (tex->width - 1)) == 0 &&
                (tex->height & (tex->height - 1)) == 0;
    bl.uMask  = bl.wrap ? (uint32_t)tex->width - 1u : 0xffffu;
    bl.vMask  = bl.wrap ? (uint32_t)tex->height - 1u : 0xffffu;
    for (bl.shift = 16u; bl.shift > 0u && (uint32_t)tex->width >> (17u - bl.shift) != 0u;)
        bl.shift--;
    bl.uMax   = tex->width * REN_FIXED_ONE - 1;
    bl.vMax   = tex->height * REN_FIXED_ONE - 1;

    yMin = yMax = verts[0].y;
    for (i = 0; i < n; i++) {
        const Ren_ScreenVert *a = &verts[i], *b = &verts[i + 1 < n ? i + 1 : 0];

        if (!proj_finite((double)a->x) || !proj_finite((double)a->y) || !proj_finite((double)a->w))
            return;
        if (a->y < yMin) yMin = a->y;
        if (a->y > yMax) yMax = a->y;
        et[i].z = a->w;               et[i].dz = (double)b->w - (double)a->w;
        et[i].u = (double)a->u * a->w; et[i].du = (double)b->u * b->w - et[i].u;
        et[i].v = (double)a->v * a->w; et[i].dv = (double)b->v * b->w - et[i].v;
    }
    yFirst = row_from(yMin, ds->clipY0, ds->clipY1);
    yLast  = row_from(yMax, ds->clipY0, ds->clipY1) - 1;
    if (yFirst > yLast)
        return;
    edges_build(edge, verts, n, yFirst, yLast);

    for (y = yFirst; y <= yLast; y++) {
        const double sample = (double)y;
        uint8_t     *row = ds->fb->pixels + (size_t)y * (size_t)ds->fb->stride;
        uint16_t    *zrow = ds->zbuf != NULL ? ds->zbuf + (size_t)y * (size_t)ds->zstride : NULL;
        double       xl = 0.0, xr = 0.0, tl = 0.0, tr = 0.0, inv, sx0, sx1, u0, v0, u1, v1;
        double       dl, dh, ds1;               /* depth at the ends, and its step */
        SpanGrad     g;
        uint32_t     slope;
        int          crossings = 0, el = 0, er = 0, cell, even;

        for (i = 0; i < n; i++) {
            const ProjEdge *e = &edge[i];
            double          t, xx;

            if (y < e->first || y > e->last)
                continue;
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
        sx0 = proj_ceil(xl);
        sx1 = proj_ceil(xr) - 1.0;
        if (sx0 < (double)ds->clipX0) sx0 = (double)ds->clipX0;
        if (sx1 > (double)ds->clipX1) sx1 = (double)ds->clipX1;
        if (!(sx0 <= sx1))
            continue;
        inv  = xr > xl ? 1.0 / (xr - xl) : 0.0;
        g.xl = xl;
        g.ul = et[el].u + tl * et[el].du;
        g.vl = et[el].v + tl * et[el].dv;
        g.zl = et[el].z + tl * et[el].dz;
        g.du = (et[er].u + tr * et[er].du - g.ul) * inv;
        g.dv = (et[er].v + tr * et[er].dv - g.vl) * inv;
        g.dz = (et[er].z + tr * et[er].dz - g.zl) * inv;
        g.lo = (int)sx0;
        g.hi = (int)sx1;
        /* Depth is linear along the row, unless an end of it is off the scale. */
        dl = blend_depth(&g, g.lo) * 65536.0;
        dh = blend_depth(&g, g.hi) * 65536.0;
        even = dl > 65536.0 && dh > 65536.0 && dl < 65534.0 * 65536.0 && dh < 65534.0 * 65536.0;
        ds1 = g.hi > g.lo ? (dh - dl) / (double)(g.hi - g.lo) : 0.0;
        slope = even ? (uint32_t)(int32_t)ds1 : 0u;
        /* the 16-pixel cadence of draw_piece */
        cell = g.lo & ~(PROJ_SUBDIV - 1);
        grad_at(&g, cell, &u0, &v0);
        for (; cell <= g.hi; cell += PROJ_SUBDIV, u0 = u1, v0 = v1) {
            const int from = cell < g.lo ? g.lo : cell;
            const int to = cell + PROJ_SUBDIV > g.hi + 1 ? g.hi + 1 : cell + PROJ_SUBDIV;
            const int count = to - from;
            const double k = count == PROJ_SUBDIV ? 1.0 / PROJ_SUBDIV : 1.0 / (double)count;
            uint32_t  d0, dd = slope;

            grad_at(&g, to, &u1, &v1);
            if (even) {
                d0 = (uint32_t)(dl + ds1 * (double)(from - g.lo));
            } else {
                d0 = (uint32_t)(blend_depth(&g, from) * 65536.0);
                dd = count > 1 ? (uint32_t)(int32_t)((blend_depth(&g, to - 1) * 65536.0 - (double)d0) /
                                                     (double)(count - 1)) : 0u;
            }
            if (zrow == NULL)
                memset(open, 0xff, sizeof open);
            blend_run(&bl, row + from, zrow != NULL ? zrow + from : open, count,
                      (uint32_t)proj_chop(u0), (uint32_t)proj_chop(v0),
                      (uint32_t)proj_round_i((u1 - u0) * k), (uint32_t)proj_round_i((v1 - v0) * k),
                      d0, dd);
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
