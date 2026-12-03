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
    double uOrigin, vOrigin;
    int n, i, m;

    if (!v || !f || !out || maxOut < 3)
        return PROJ_ERR_ARG;

    n = (int)f->vertexCount;
    if (!f->vertices || n < 3)
        return PROJ_REJECT;
    if (n > PROJ_MAX_FACE_VERTS)
        return PROJ_ERR_TOOMANY;          /* §6: vertexCount > 61 -> return */

    /*
     * uv -> vertex mapping (port decision, project/README.md PD-2). The face
     * record carries no per-vertex texture coordinates (types/vbm.md: +0x2c is
     * 3 bytes/vertex of colour, +0x30 is fan triangle indices), while §6 pins
     * the S/T basis as the face's texture-system vectors and map-geometry.md §2
     * pins those two vectors at texsys +0x00 and +0x0c. So u/v are derived per
     * vertex from the basis, offset by the face's uv[0]/uv[1] origin (map.h's
     * naming; types/vbm.md marks the meaning of uv[0..3] open).
     */
    if (f->texSys) {
        sx = f->texSys->uv[0]; sy = f->texSys->uv[1]; sz = f->texSys->uv[2];
        tx = f->texSys->uv[3]; ty = f->texSys->uv[4]; tz = f->texSys->uv[5];
    }
    uOrigin = (double)f->uv[0];
    vOrigin = (double)f->uv[1];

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
        src[i].u = (double)Ren_FixedFromWorld(
            (double)p.x * sx + (double)p.y * sy + (double)p.z * sz + uOrigin, 1.0);
        src[i].v = (double)Ren_FixedFromWorld(
            (double)p.x * tx + (double)p.y * ty + (double)p.z * tz + vOrigin, 1.0);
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
/* ------------------------------------------------------------------ */

void Proj_DrawFace(Ren_DrawState *ds, const Ren_Texture *tex,
                   const Ren_ScreenVert *verts, int n)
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
        double xl = 0.0, xr = 0.0, ul = 0.0, vl = 0.0, ur = 0.0, vr = 0.0;
        double sx0, sx1, width, duf, dvf, uAt, vAt;
        int crossings = 0;
        int x0, x1;

        for (i = 0; i < n; i++) {
            const Ren_ScreenVert *a = &verts[i];
            const Ren_ScreenVert *b = &verts[(i + 1) % n];
            const double y0 = a->y, y1 = b->y;
            double t, x, u, vv;

            if (y0 == y1)
                continue;                                   /* horizontal edge */
            if (!((sample >= y0 && sample < y1) || (sample >= y1 && sample < y0)))
                continue;                                   /* row not crossed */

            t = (sample - y0) / (y1 - y0);
            x  = (double)a->x + t * ((double)b->x - (double)a->x);
            u  = (double)a->u + t * ((double)b->u - (double)a->u);
            vv = (double)a->v + t * ((double)b->v - (double)a->v);

            if (crossings == 0) {
                xl = xr = x; ul = ur = u; vl = vr = vv;
            } else if (x < xl) {
                xl = x; ul = u; vl = vv;
            } else if (x > xr) {
                xr = x; ur = u; vr = vv;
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

        /*
         * Affine stepping (PD-4). u/v vary linearly across the span between the
         * two edge crossings; du/dv are the nearest integer 16.16 step and the
         * span start is chopped at the first written pixel's centre, so the
         * span core's contract ("the first written pixel at x uses
         * u0 + (x - x0) * du") samples every pixel at its centre.
         */
        width = xr - xl;
        duf = (width > 0.0) ? (ur - ul) / width : 0.0;
        dvf = (width > 0.0) ? (vr - vl) / width : 0.0;
        uAt = ul + ((double)x0 + 0.5 - xl) * duf;
        vAt = vl + ((double)x0 + 0.5 - xl) * dvf;

        if (tex) {
            Ren_DrawTexturedSpan(ds, x0, x1, y, tex,
                                 proj_chop(uAt), proj_chop(vAt),
                                 proj_round_i(duf), proj_round_i(dvf));
        } else {
            Ren_DrawSolidSpan(ds, x0, x1, y, (uint8_t)PROJ_SOLID_COLOR);
        }
    }
}
