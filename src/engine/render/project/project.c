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

/* floor() for the finite, bounded range the rasteriser works in. */
static double proj_floor(double x)
{
    double i = (double)(long long)x;      /* truncation toward zero */
    return (x < i) ? i - 1.0 : i;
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
    return proj_chop(proj_floor(q + 0.5));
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
    int i, m = 0;

    for (i = 0; i < n; i++) {
        const ProjViewVert *a = &in[i], *b = &in[(i + 1) % n];
        const double da = (double)p[0] * a->rx + (double)p[1] * a->ry + (double)p[2] * a->w;
        const double db = (double)p[0] * b->rx + (double)p[1] * b->ry + (double)p[2] * b->w;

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
        const ProjViewVert *b = &src[(i + 1) % n];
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

int Proj_Face(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut)
{
    ProjViewVert src[PROJ_MAX_FACE_VERTS];
    ProjViewVert clip[2 * PROJ_MAX_FACE_VERTS];
    double sx = 0.0, sy = 0.0, sz = 0.0;
    double tx = 0.0, ty = 0.0, tz = 0.0;
    int n, i, m;

    if (!v || !f || !out || maxOut < 3)
        return PROJ_ERR_ARG;

    n = (int)f->vertexCount;
    if (!f->vertices || n < 3)
        return PROJ_REJECT;
    if (n > PROJ_MAX_FACE_VERTS)
        return PROJ_ERR_TOOMANY;          /* §6: vertexCount > 61 -> return */

    /*
     * uv -> vertex mapping. The face record carries no per-vertex texture
     * coordinates; u/v come from the texture-system basis (map-geometry.md §2).
     */
    if (f->texSys) {
        sx = f->texSys->uv[0]; sy = f->texSys->uv[1]; sz = f->texSys->uv[2];
        tx = f->texSys->uv[3]; ty = f->texSys->uv[4]; tz = f->texSys->uv[5];
    }

    for (i = 0; i < n; i++) {
        const MapVertex *mv = f->vertices[i];
        Ren_Vec3 p, d;

        if (!mv)
            return PROJ_ERR_ARG;

        p = Ren_V3(mv->x, mv->y, mv->z);
        d = Ren_V3Sub(p, v->origin);

        src[i].rx = Ren_V3Dot(d, v->right);
        src[i].ry = Ren_V3Dot(d, v->up);
        src[i].w  = Ren_V3Dot(d, v->forward);

        /*
         * 16.16 through the pinned span-start chop (renderer.md §3, span.h
         * Ren_FixedFromWorld) with w = 1: this slice is affine, so there is no
         * perspective divisor here — see "affine vs perspective" in the README.
         */
        /* Surface texels: PINNED basis (texsys S/T) taken relative to the face's
         * surface origin (+0x48..+0x50). On the shipped maps 99.9% of lit faces land
         * in [0, 16*(lightWidth-1)] x [0, 16*(lightHeight-1)], i.e. inside their own
         * baked surface. originU/V (+0x40) is a fraction of the TEXTURE size and is
         * applied by whoever knows that size (the bake, or the unlit path). */
        src[i].u = (double)Ren_FixedFromWorld(
            ((double)p.x - f->uv[2]) * sx + ((double)p.y - f->uv[3]) * sy +
            ((double)p.z - f->f50) * sz, 1.0);
        src[i].v = (double)Ren_FixedFromWorld(
            ((double)p.x - f->uv[2]) * tx + ((double)p.y - f->uv[3]) * ty +
            ((double)p.z - f->f50) * tz, 1.0);
    }

    /*
     * Near-plane clip (port decision, PD-3): §6 is silent and §14.5 leaves the
     * clipped rasteriser FUN_0048e520 unresolved, so the polygon is clipped
     * against w >= PROJ_NEAR_W to keep the divisor away from zero and the result
     * at >= 3 vertices.
     */
    m = clip_near(clip, (int)(sizeof(clip) / sizeof(clip[0])), src, n, PROJ_NEAR_W);
    if (m < 3)
        return PROJ_REJECT;
    /* Then against the four screen edges, still in view space where u/v are linear.
     * Without this the per-vertex clamp below moved a vertex but kept its u/v, which
     * smeared the texture of every face that crosses the screen border. */
    {
        const float vp = (v->vpFov > 0.0f) ? v->vpFov : 1.5f;
        const float fx = (float)v->width / vp, fy = fx * v->aspect;
        const float cx = v->centreX - 0.5f, cy = v->centreY - 0.5f;
        const float plane[4][3] = {               /* a*rx + b*ry + c*w >= 0 */
            {  fx, 0.0f, cx + 0.5f }, { -fx, 0.0f, (float)v->width - 0.5f - cx },
            { 0.0f, -fy, cy + 0.5f }, { 0.0f,  fy, (float)v->height - 0.5f - cy }
        };
        ProjViewVert tmp[2 * PROJ_MAX_FACE_VERTS];
        int k;

        for (k = 0; k < 4; k++) {
            m = clip_plane(tmp, 2 * PROJ_MAX_FACE_VERTS, clip, m, plane[k]);
            if (m < 3)
                return PROJ_REJECT;
            memcpy(clip, tmp, (size_t)m * sizeof clip[0]);
        }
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
        const float vp = (v->vpFov > 0.0f) ? v->vpFov : 1.5f;
        const float fx = (float)v->width / vp;
        const float fy = fx * v->aspect;
        const float cx = v->centreX - 0.5f;
        const float cy = v->centreY - 0.5f;

        for (i = 0; i < m; i++) {
            const float inv_w = 1.0f / clip[i].w;   /* true perspective divide */

            out[i].x = cx + fx * (clip[i].rx * inv_w);
            out[i].y = cy - fy * (clip[i].ry * inv_w);
            /* Engine clamps each projected vertex to [-0.5, dim-0.5]
             * (R_TransformPoly :125243-125258); span clipping also ran, but keep
             * the per-vertex clamp to match the transform exactly. */
            if (out[i].x < -0.5f) out[i].x = -0.5f;
            else if (out[i].x > (float)v->width - 0.5f) out[i].x = (float)v->width - 0.5f;
            if (out[i].y < -0.5f) out[i].y = -0.5f;
            else if (out[i].y > (float)v->height - 0.5f) out[i].y = (float)v->height - 0.5f;
            out[i].u = proj_chop(clip[i].u);
            out[i].v = proj_chop(clip[i].v);
            out[i].w = inv_w;                        /* r3d.h: w is 1/depth */
        }
    }
    return m;
}

/* ------------------------------------------------------------------ */
/* Proj_DrawFace: convex polygon -> horizontal spans                   */
/* ---- coverage ----------------------------------------------------------- *
 * Per row, the still-open pixel intervals in ascending order. Drawing near-to-far and
 * taking intervals as they are filled leaves the same picture as painting far-to-near,
 * without touching hidden pixels (retail keeps equivalent span lists, 0x499700). */
void Proj_CoverInit(ProjCover *c, int width, int height)
{
    int y;

    c->rows = height < PROJ_COVER_ROWS ? height : PROJ_COVER_ROWS;
    c->openRows = c->rows;
    for (y = 0; y < c->rows; y++) {
        c->n[y] = 1;
        c->iv[y][0].a = 0;
        c->iv[y][0].b = (int16_t)(width - 1);
    }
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
    t = (double)x + 0.5 - g->xl;
    z = g->zl + t * g->dz;
    if (!(z > 1e-12)) z = 1e-12;
    z = 1.0 / z;
    *u = (g->ul + t * g->du) * z;
    *v = (g->vl + t * g->dv) * z;
}

static void draw_piece(Ren_DrawState *ds, const Ren_Texture *tex, const SpanGrad *g,
                       int y, int x0, int x1)
{
    int    cell = x0 & ~(PROJ_SUBDIV - 1);
    double u0, v0, u1, v1;

    grad_at(g, cell, &u0, &v0);
    while (cell <= x1) {
        int    from = cell < g->lo ? g->lo : cell;
        int    to   = cell + PROJ_SUBDIV > g->hi + 1 ? g->hi + 1 : cell + PROJ_SUBDIV;
        int    a = x0 > from ? x0 : from, b = x1 < to - 1 ? x1 : to - 1;
        double k = 1.0 / (double)(to - from), du, dv;

        grad_at(g, to, &u1, &v1);
        du = (u1 - u0) * k;
        dv = (v1 - v0) * k;
        if (a <= b) {
            const int32_t iu = proj_round_i(du), iv = proj_round_i(dv);
            /* step from the cell start in the same integer increments either way */
            Ren_DrawTexturedSpan(ds, a, b, y, tex,
                                 proj_chop(u0) + (int32_t)((uint32_t)iu * (uint32_t)(a - from)),
                                 proj_chop(v0) + (int32_t)((uint32_t)iv * (uint32_t)(a - from)),
                                 iu, iv);
        }
        cell += PROJ_SUBDIV;
        u0 = u1; v0 = v1;
    }
}

/* ------------------------------------------------------------------ */

void Proj_DrawFace(Ren_DrawState *ds, const Ren_Texture *tex,
                   const Ren_ScreenVert *verts, int n)
{
    Proj_DrawFaceCovered(ds, tex, verts, n, NULL);
}

void Proj_DrawFaceCovered(Ren_DrawState *ds, const Ren_Texture *tex,
                          const Ren_ScreenVert *verts, int n, ProjCover *cov)
{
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
     * Scanline range under the half-open [top, bottom) coverage rule: row y is
     * hit when its centre y + 0.5 lies in [yMin, yMax). ceil(yMin - 0.5) is the
     * first such row, ceil(yMax - 0.5) - 1 the last (a vertex exactly on a
     * centre excludes that row, so a shared vertex is counted once).
     *
     * Clamped in double before the integer cast, exactly like the span bounds: a
     * finite-but-absurd y (proj_finite admits up to 1e18) must not be cast to
     * int out of range.
     */
    {
        double dFirst = proj_ceil(yMin - 0.5);
        double dLast  = proj_ceil(yMax - 0.5) - 1.0;

        if (dFirst < (double)ds->clipY0) dFirst = (double)ds->clipY0;
        if (dLast  > (double)ds->clipY1) dLast  = (double)ds->clipY1;
        if (!(dFirst <= dLast))
            return;
        yFirst = (int)dFirst;
        yLast  = (int)dLast;
    }

    for (y = yFirst; y <= yLast; y++) {
        const double sample = (double)y + 0.5;
        /* Edge crossings carry u/z, v/z and 1/z, which ARE linear in screen space. */
        double xl = 0.0, xr = 0.0, ul = 0.0, vl = 0.0, zl = 0.0, ur = 0.0, vr = 0.0, zr = 0.0;
        double sx0, sx1, inv;
        SpanGrad g;
        int crossings = 0;
        int x0, x1, x;

        for (i = 0; i < n; i++) {
            const Ren_ScreenVert *a = &verts[i];
            const Ren_ScreenVert *b = &verts[(i + 1) % n];
            const double y0 = a->y, y1 = b->y;
            double t, xx, u, vv, z;

            if (y0 == y1)
                continue;                                   /* horizontal edge */
            if (!((sample >= y0 && sample < y1) || (sample >= y1 && sample < y0)))
                continue;                                   /* row not crossed */

            t  = (sample - y0) / (y1 - y0);
            xx = (double)a->x + t * ((double)b->x - (double)a->x);
            z  = (double)a->w + t * ((double)b->w - (double)a->w);
            u  = (double)a->u * a->w + t * ((double)b->u * b->w - (double)a->u * a->w);
            vv = (double)a->v * a->w + t * ((double)b->v * b->w - (double)a->v * a->w);

            if (crossings == 0) {
                xl = xr = xx; ul = ur = u; vl = vr = vv; zl = zr = z;
            } else if (xx < xl) {
                xl = xx; ul = u; vl = vv; zl = z;
            } else if (xx > xr) {
                xr = xx; ur = u; vr = vv; zr = z;
            }
            crossings++;
        }
        if (crossings < 2)
            continue;

        /* Span bounds, clamped to the clip rect in double before any cast. */
        sx0 = proj_ceil(xl - 0.5);
        sx1 = proj_ceil(xr - 0.5) - 1.0;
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
        inv = (xr > xl) ? 1.0 / (xr - xl) : 0.0;
        g.xl = xl; g.ul = ul; g.vl = vl; g.zl = zl;
        g.du = (ur - ul) * inv; g.dv = (vr - vl) * inv; g.dz = (zr - zl) * inv;
        g.lo = x0; g.hi = x1;
        if (cov == NULL) {
            draw_piece(ds, tex, &g, y, x0, x1);
        } else {
            int a, b;
            x = x0;
            while (x <= x1 && Proj_CoverTake(cov, y, x, x1, &a, &b)) {
                draw_piece(ds, tex, &g, y, a, b);
                x = b + 1;
            }
        }
    }
}

int Proj_FaceVisible(const Ren_ScreenVert *verts, int n, const ProjCover *cov)
{
    double yMin, yMax, dFirst, dLast;
    int    y, i;

    if (verts == NULL || cov == NULL || n < 3)
        return 0;
    yMin = yMax = verts[0].y;
    for (i = 1; i < n; i++) {
        if ((double)verts[i].y < yMin) yMin = verts[i].y;
        if ((double)verts[i].y > yMax) yMax = verts[i].y;
    }
    dFirst = proj_ceil(yMin - 0.5);
    dLast  = proj_ceil(yMax - 0.5) - 1.0;
    if (dFirst < 0.0) dFirst = 0.0;
    if (dLast > (double)(cov->rows - 1)) dLast = (double)(cov->rows - 1);
    for (y = (int)dFirst; (double)y <= dLast; y++) {
        const double sample = (double)y + 0.5;
        double       xl = 1e30, xr = -1e30;

        if (cov->n[y] == 0)
            continue;
        for (i = 0; i < n; i++) {           /* same edge rule as the rasteriser */
            const Ren_ScreenVert *a = &verts[i], *b = &verts[(i + 1) % n];
            const double y0 = a->y, y1 = b->y;
            double x;
            if (!((sample >= y0 && sample < y1) || (sample >= y1 && sample < y0)))
                continue;
            x = (double)a->x + (sample - y0) / (y1 - y0) * ((double)b->x - (double)a->x);
            if (x < xl) xl = x;
            if (x > xr) xr = x;
        }
        if (xl <= xr) {
            const int x0 = (int)proj_ceil(xl - 0.5), x1 = (int)proj_ceil(xr - 0.5) - 1;
            if (x0 <= x1 && Proj_CoverOpen(cov, y, x0, x1))
                return 1;
        }
    }
    return 0;
}
