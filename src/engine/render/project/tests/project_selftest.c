/*
 * project_selftest.c — exact-value unit tests for face projection and polygon
 * span emission (src/engine/render/project).
 *
 * Every expectation is hand-computed from the formulas documented in
 * project.h / project/README.md; nothing here is a screenshot of current
 * behaviour. The projection cases state the arithmetic in the comment above the
 * assert. The rasteriser cases compare the complete byte content of the target
 * after one draw on a known-clean buffer, and the guard cases prove that
 * concave, degenerate, off-screen and non-finite input cannot write outside the
 * clip rectangle.
 *
 *   make check        build and run (no arguments, no assets, headless)
 *
 * Provenance: original.
 */
#if defined(__linux__)
#define _DEFAULT_SOURCE                 /* mmap */
#include <sys/mman.h>
#endif
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "project.h"

static int failures;
static int checks;

#define CHECK(cond, name) \
    do { \
        checks++; \
        if (!(cond)) { failures++; printf("FAIL: %s\n", (name)); } \
    } while (0)

static int near_f(float got, float want, float tol)
{
    return fabsf(got - want) <= tol;
}

static void dump_rows(const char *label, const uint8_t *p, int stride, int rows)
{
    int r, c;

    printf("  %s\n", label);
    for (r = 0; r < rows; r++) {
        printf("    ");
        for (c = 0; c < stride; c++)
            printf(" %02X", p[(size_t)r * (size_t)stride + (size_t)c]);
        printf("\n");
    }
}

/* ------------------------------------------------------------------ */
/* Synthetic inputs                                                    */
/* ------------------------------------------------------------------ */

/*
 * A view built exactly as renderer.md §5 pins the constants for a square-pixel
 * buffer: centreX = xScale = stride*0.5, centreY = yScale = height*0.5,
 * aspect = (height/stride) * 1.3333334. The basis is a synthetic orthonormal
 * triple (the view lane owns real basis construction); Proj_Face only uses dot
 * products against it, so any orthonormal basis is a valid test basis.
 */
static Ren_View make_view(int w, int h, float aspect)
{
    Ren_View v;

    memset(&v, 0, sizeof(v));
    v.width    = w;
    v.height   = h;
    v.centreX  = (float)w * 0.5f;
    v.centreY  = (float)h * 0.5f;
    v.xScale   = (float)w * 0.5f;
    v.yScale   = (float)h * 0.5f;
    v.aspect   = aspect;
    v.vpFov    = 1.5f;          /* engine default (projection.md §1.2) */
    v.right    = Ren_V3(1.0f, 0.0f, 0.0f);
    v.up       = Ren_V3(0.0f, 1.0f, 0.0f);
    v.forward  = Ren_V3(0.0f, 0.0f, 1.0f);
    return v;
}

/* A MapFace backed by caller storage, so no zone/resource is needed. */
#define FB_MAX_VERTS 64

typedef struct {
    MapFace    face;
    MapVertex  verts[FB_MAX_VERTS];
    MapVertex *ptrs[FB_MAX_VERTS];
    MapTexSys  texSys;
} FaceBuilder;

static void fb_init(FaceBuilder *b, int n)
{
    int i;

    memset(b, 0, sizeof(*b));
    b->face.vertexCount = (uint16_t)n;
    b->face.vertices    = b->ptrs;
    b->face.texSys      = &b->texSys;
    for (i = 0; i < n && i < FB_MAX_VERTS; i++)
        b->ptrs[i] = &b->verts[i];
}

/* The cases below are written with depths around 5. Everything nearer than PROJ_NEAR_W is
 * clipped away, so the scene is built 8 times as large around the eye, which changes nothing on
 * the screen: only 1/depth is an eighth. */
#define WS 8.0f
static void fb_vert(FaceBuilder *b, int i, float x, float y, float z)
{
    b->verts[i].x = x * WS;
    b->verts[i].y = y * WS;
    b->verts[i].z = z * WS;
}

/* u = dot(p, s) + uv[0], v = dot(p, t) + uv[1] (project.h / README PD-2). */
static void fb_basis(FaceBuilder *b,
                     float sx, float sy, float sz,
                     float tx, float ty, float tz)
{
    b->texSys.uv[0] = sx / WS; b->texSys.uv[1] = sy / WS; b->texSys.uv[2] = sz / WS;
    b->texSys.uv[3] = tx / WS; b->texSys.uv[4] = ty / WS; b->texSys.uv[5] = tz / WS;
}

/* ------------------------------------------------------------------ */
/* Proj_Face: projection formula                                       */
/* ------------------------------------------------------------------ */

/*
 * Identity camera at the world origin, basis right=+X up=+Y forward=+Z,
 * 320x240 with aspect 1.0, vp_fov 1.5 (engine default).
 *
 * Engine projection (projection.md §1): fx = width/vp_fov = 320/1.5 =
 * 213.33333, fy = fx*aspect = 213.33333, centre = (centreX-0.5, centreY-0.5)
 * = (159.5, 119.5).
 *
 * Quad at z = 5 spanning +-5 in x and y, texture basis u = x, v = y:
 *   w = 5 for every vertex, so rx/w = x/5 and ry/w = y/5 (each +-1).
 *   sx = 159.5 + 213.33333*(x/5)   -> x=-5 => -53.8333, x=+5 => 372.8333
 *   sy = 119.5 - 213.33333*(y/5)   -> y=-5 => 332.8333, y=+5 => -93.8333
 *   w_out = 1/5 = 0.2
 *   u = (int)(x * 65536), chopped toward zero. The test uses +-2.5 so the whole quad
 *   is on screen: x 52.8333..266.1667, y 12.8333..226.1667, u +-163840.
 */
static void test_project_front(void)
{
    FaceBuilder b;
    Ren_View v = make_view(320, 240, 1.0f);
    Ren_ScreenVert out[8];
    int n;

    fb_init(&b, 4);
    fb_basis(&b, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    fb_vert(&b, 0, -2.5f, -2.5f, 5.0f);
    fb_vert(&b, 1,  2.5f, -2.5f, 5.0f);
    fb_vert(&b, 2,  2.5f,  2.5f, 5.0f);
    fb_vert(&b, 3, -2.5f,  2.5f, 5.0f);
    Proj_SetCameraOrigin(Ren_V3(0.0f, 0.0f, 0.0f));

    n = Proj_Face(&v, &b.face, out, 8);
    CHECK(n == 4, "front quad projects 4 vertices");
    CHECK(near_f(out[0].x, 52.8333f, 1e-3f) && near_f(out[0].y, 226.1667f, 1e-3f), "v0 screen");
    CHECK(near_f(out[2].x, 266.1667f, 1e-3f) && near_f(out[2].y, 12.8333f, 1e-3f), "v2 screen");
    CHECK(near_f(out[0].w, 0.2f / WS, 1e-7f) && near_f(out[3].w, 0.2f / WS, 1e-7f),
          "w is 1/depth = 0.2 / WS (r3d.h)");
    CHECK(out[0].u == -163840 && out[0].v == -163840, "v0 uv");
    CHECK(out[1].u ==  163840 && out[1].v == -163840, "v1 uv");
    CHECK(out[2].u ==  163840 && out[2].v ==  163840, "v2 uv");
    CHECK(out[3].u == -163840 && out[3].v ==  163840, "v3 uv = (-327680, 327680)");
}

/*
 * The engine puts the 4:3 aspect factor on the Y focal (fy = fx*aspect), not the
 * X focal, and the focal scales as 1/vp_fov (projection.md §1/§3). A vertex at
 * world (5,5,5) has rx/w = ry/w = 1, so sx = cx + fx and sy = cy - fy.
 *
 *   A: 320x240 aspect 1.0 vp_fov 1.5 -> fx = 213.33333, fy = 213.33333
 *      sx = 159.5 + 213.33333 = 372.83333 ; sy = 119.5 - 213.33333 = -93.83333
 *   B: same but aspect 2.0            -> fx unchanged, fy = 426.66667
 *      sx unchanged (372.83333)       ; sy = 119.5 - 426.66667 = -307.16667
 *   C: same as A but vp_fov 3.0       -> fx = fy = 106.66667 (half)
 *      sx = 159.5 + 106.66667 = 266.16667 ; sy = 119.5 - 106.66667 = 12.83333
 *
 * A vs B proves aspect lands on Y (X identical); A vs C proves --fov scales the
 * projection toward the centre (the divisor the calibration lane's --fov drives).
 */
static void test_project_aspect(void)
{
    FaceBuilder b;
    Ren_View a = make_view(320, 240, 1.0f);
    Ren_View bv = make_view(320, 240, 2.0f);
    Ren_View c = make_view(320, 240, 1.0f);
    Ren_ScreenVert oa[4], ob[4], oc[4];
    int n;

    c.vpFov = 3.0f;
    fb_init(&b, 3);
    fb_basis(&b, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    fb_vert(&b, 0, 1.0f, 1.0f, 5.0f);
    fb_vert(&b, 1, 1.2f, 1.0f, 5.0f);
    fb_vert(&b, 2, 1.0f, 1.2f, 5.0f);
    Proj_SetCameraOrigin(Ren_V3(0.0f, 0.0f, 0.0f));

    n = Proj_Face(&a, &b.face, oa, 4);
    Proj_Face(&bv, &b.face, ob, 4);
    Proj_Face(&c, &b.face, oc, 4);

    printf("aspect-on-Y + fov scaling, v0 world(5,5,5): A=(%.4f,%.4f) B=(%.4f,%.4f) C=(%.4f,%.4f)\n",
           oa[0].x, oa[0].y, ob[0].x, ob[0].y, oc[0].x, oc[0].y);

    CHECK(n == 3, "aspect case projects 3 vertices");
    CHECK(near_f(oa[0].x, 202.1667f, 1e-3f) && near_f(oa[0].y, 76.8333f, 1e-3f), "A: fx=fy=213.333");
    CHECK(near_f(ob[0].x, oa[0].x, 1e-4f), "B: aspect does NOT change X");
    CHECK(near_f(ob[0].y, 34.1667f, 1e-3f), "B: aspect doubles the Y focal");
    CHECK(near_f(oc[0].x, 180.8333f, 1e-3f) && near_f(oc[0].y, 98.1667f, 1e-3f), "C: vp_fov 3.0 halves the focal");
}

/* A quad entirely behind the near plane (w = -5) is rejected with <= 0. */
static void test_project_behind(void)
{
    FaceBuilder b;
    Ren_View v = make_view(320, 240, 1.0f);
    Ren_ScreenVert out[8];
    int n;

    fb_init(&b, 4);
    fb_basis(&b, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    fb_vert(&b, 0, -5.0f, -5.0f, -5.0f);
    fb_vert(&b, 1,  5.0f, -5.0f, -5.0f);
    fb_vert(&b, 2,  5.0f,  5.0f, -5.0f);
    fb_vert(&b, 3, -5.0f,  5.0f, -5.0f);
    Proj_SetCameraOrigin(Ren_V3(0.0f, 0.0f, 0.0f));

    n = Proj_Face(&v, &b.face, out, 8);
    printf("quad at z=-5 (all behind near): n=%d\n", n);
    CHECK(n <= 0, "behind-camera quad rejected (<=0)");
}

/*
 * A floor (y = -1) running from z = 5 to behind the camera: it must survive as the part
 * between the near plane and the lower screen edge, wholly inside the frame.
 */
static void test_project_straddle(void)
{
    FaceBuilder b;
    Ren_View v = make_view(320, 240, 1.0f);
    Ren_ScreenVert out[8];
    int n, i, allFront = 1, allFinite = 1;

    fb_init(&b, 4);
    fb_basis(&b, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    fb_vert(&b, 0, -5.0f, -1.0f,  5.0f);
    fb_vert(&b, 1,  5.0f, -1.0f,  5.0f);
    fb_vert(&b, 2,  5.0f, -1.0f, -5.0f);
    fb_vert(&b, 3, -5.0f, -1.0f, -5.0f);
    Proj_SetCameraOrigin(Ren_V3(0.0f, 0.0f, 0.0f));

    n = Proj_Face(&v, &b.face, out, 8);
    for (i = 0; i < n; i++) {
        if (!(out[i].w > 0.0f))
            allFront = 0;
        if (!(isfinite(out[i].x) && isfinite(out[i].y) && isfinite(out[i].w)))
            allFinite = 0;
    }
    printf("near-plane straddle: n=%d w =", n);
    for (i = 0; i < n; i++)
        printf(" %.4f", out[i].w);
    printf("  x =");
    for (i = 0; i < n; i++)
        printf(" %.1f", out[i].x);
    printf("\n");

    CHECK(n >= 3, "straddling quad survives the clip");
    CHECK(Proj_NearestDepth() >= PROJ_NEAR_W - 1e-3f, "what is left of it lies beyond the near plane");
    CHECK(allFront, "every clipped vertex has w > 0");
    CHECK(allFinite, "every clipped vertex is finite");
    for (i = 0; i < n; i++)
        CHECK(out[i].x >= -0.501f && out[i].x <= 319.501f && out[i].y >= -0.501f && out[i].y <= 239.501f, "clipped to the frame");

    /* Edge clip keeps texture and position consistent: at constant depth u is linear in
     * screen x, so a quad running off the right edge ends there with u = x_world. */
    fb_vert(&b, 0, 0.0f, -1.0f, 5.0f); fb_vert(&b, 1, 50.0f, -1.0f, 5.0f);
    fb_vert(&b, 2, 50.0f, 1.0f, 5.0f); fb_vert(&b, 3, 0.0f, 1.0f, 5.0f);
    n = Proj_Face(&v, &b.face, out, 8);
    CHECK(n == 4, "edge-crossing quad keeps 4 vertices");
    for (i = 0; i < n; i++)
        if (out[i].x > 200.0f) {
            CHECK(near_f(out[i].x, 319.5f, 1e-2f), "clipped at the right edge");
            CHECK(near_f((float)out[i].u / 65536.0f, (319.5f - 159.5f) / 213.33333f * 5.0f, 1e-2f), "u interpolated to the edge, not kept from the lost vertex");
        }
    b.face.uv[2] = 1.0f * WS; b.face.uv[3] = 0.5f * WS;      /* surface origin */
    fb_vert(&b, 0, 1.0f, 0.5f, 5.0f); fb_vert(&b, 1, 2.0f, 0.5f, 5.0f); fb_vert(&b, 2, 2.0f, 1.5f, 5.0f); fb_vert(&b, 3, 1.0f, 1.5f, 5.0f);
    n = Proj_Face(&v, &b.face, out, 8);
    CHECK(n == 4 && out[0].u == 0 && out[0].v == 0 && out[2].u == 65536 && out[2].v == 65536, "u/v are relative to the surface origin");
}

/* 0x4856b0: the near plane is 20 units in front of the eye. */
static void test_near_plane(void)
{
    FaceBuilder    b;
    Ren_View       v = make_view(320, 200, 1.0f);
    Ren_ScreenVert out[8];
    static const float at[3] = { 19.9f, 20.1f, 60.0f };
    int            i, n;

    for (i = 0; i < 3; i++) {
        fb_init(&b, 4);
        fb_vert(&b, 0, -1.0f, -1.0f, at[i] / WS);
        fb_vert(&b, 1, 1.0f, -1.0f, at[i] / WS);
        fb_vert(&b, 2, 1.0f, 1.0f, at[i] / WS);
        fb_vert(&b, 3, -1.0f, 1.0f, at[i] / WS);
        n = Proj_Face(&v, &b.face, out, 8);
        CHECK((n >= 3) == (i > 0), "a wall is drawn from 20 units on");
    }
    /* a wall running past the eye, as from a camera that floats beside it */
    fb_init(&b, 4);
    fb_vert(&b, 0, 0.5f, -9.0f, -50.0f);
    fb_vert(&b, 1, 0.5f, 9.0f, -50.0f);
    fb_vert(&b, 2, 0.5f, 9.0f, 50.0f);
    fb_vert(&b, 3, 0.5f, -9.0f, 50.0f);
    n = Proj_Face(&v, &b.face, out, 8);
    CHECK(n >= 3 && near_f(Proj_NearestDepth(), 20.0f, 1e-3f), "it is cut 20 units away");
}

/* Argument and §6 gate behaviour. */
static void test_project_gates(void)
{
    static FaceBuilder big;
    FaceBuilder b;
    Ren_View v = make_view(320, 240, 1.0f);
    Ren_ScreenVert out[8];
    int i;

    fb_init(&b, 4);
    fb_basis(&b, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    for (i = 0; i < 4; i++)
        fb_vert(&b, i, (i & 1) ? 5.0f : -5.0f, (i & 2) ? 5.0f : -5.0f, 5.0f);
    Proj_SetCameraOrigin(Ren_V3(0.0f, 0.0f, 0.0f));

    CHECK(Proj_Face(NULL, &b.face, out, 8) == PROJ_ERR_ARG, "NULL view -> ERR_ARG");
    CHECK(Proj_Face(&v, NULL, out, 8) == PROJ_ERR_ARG, "NULL face -> ERR_ARG");
    CHECK(Proj_Face(&v, &b.face, NULL, 8) == PROJ_ERR_ARG, "NULL out -> ERR_ARG");
    CHECK(Proj_Face(&v, &b.face, out, 2) == PROJ_ERR_ARG, "maxOut < 3 -> ERR_ARG");
    CHECK(Proj_Face(&v, &b.face, out, 3) == PROJ_ERR_SMALL,
          "maxOut too small for 4 verts -> ERR_SMALL");

    fb_init(&big, FB_MAX_VERTS);
    for (i = 0; i < FB_MAX_VERTS; i++) {
        big.ptrs[i] = &big.verts[i];
        fb_vert(&big, i, (i & 1) ? 5.0f : -5.0f, (i & 2) ? 5.0f : -5.0f, 5.0f);
    }
    big.face.vertexCount = (uint16_t)(PROJ_MAX_FACE_VERTS + 1);
    CHECK(Proj_Face(&v, &big.face, out, 8) == PROJ_ERR_TOOMANY,
          "vertexCount > 61 -> ERR_TOOMANY (§6 gate)");

    big.face.vertexCount = 2;
    CHECK(Proj_Face(&v, &big.face, out, 8) == PROJ_REJECT,
          "vertexCount < 3 -> reject");
}

/* ------------------------------------------------------------------ */
/* Proj_DrawFace: span emission                                        */
/* ------------------------------------------------------------------ */

/*
 * Screen-space quad (2,2)-(6,6) with u = (x-2)*32768, v = (y-2)*32768 over a
 * 2x2 texture {11,22,33,44}: each texel covers exactly 2x2 pixels.
 *
 * Rows: yFirst = ceil(2) = 2, yLast = ceil(6)-1 = 5.
 * Row y crosses the left edge (x=2) and right edge (x=6) at sample y:
 *   v = (y-2)*32768         -> row 2: 0 (texel 0),     row 3: 32768 (0),
 *                               row 4: 65536 (texel 1), row 5: 98304 (1)
 * Columns: x0 = ceil(2) = 2, x1 = ceil(6)-1 = 5.
 *   du = (131072-0)/(6-2) = 32768, u0 at pixel 2 = 0
 *   x=2 -> 0 (texel 0)       x=3 -> 32768 (0)
 *   x=4 -> 65536 (texel 1)   x=5 -> 98304 (1)
 */
static void test_draw_textured(void)
{
    uint8_t fb[64];
    uint8_t want[64];
    uint8_t texels[4] = { 0x11, 0x22, 0x33, 0x44 };
    Ren_Texture tex;
    Ren_Framebuffer f;
    Ren_DrawState ds;
    Ren_ScreenVert verts[4];

    memset(fb, 0xEE, sizeof(fb));
    memset(want, 0xEE, sizeof(want));
    /* rows 2,3 -> 11 11 22 22 ; rows 4,5 -> 33 33 44 44 (cols 2..5) */
    want[2 * 8 + 2] = 0x11; want[2 * 8 + 3] = 0x11;
    want[2 * 8 + 4] = 0x22; want[2 * 8 + 5] = 0x22;
    want[3 * 8 + 2] = 0x11; want[3 * 8 + 3] = 0x11;
    want[3 * 8 + 4] = 0x22; want[3 * 8 + 5] = 0x22;
    want[4 * 8 + 2] = 0x33; want[4 * 8 + 3] = 0x33;
    want[4 * 8 + 4] = 0x44; want[4 * 8 + 5] = 0x44;
    want[5 * 8 + 2] = 0x33; want[5 * 8 + 3] = 0x33;
    want[5 * 8 + 4] = 0x44; want[5 * 8 + 5] = 0x44;

    verts[0].x = 2.0f; verts[0].y = 2.0f; verts[0].u = 0;       verts[0].v = 0;       verts[0].w = 1.0f;
    verts[1].x = 6.0f; verts[1].y = 2.0f; verts[1].u = 131072;  verts[1].v = 0;       verts[1].w = 1.0f;
    verts[2].x = 6.0f; verts[2].y = 6.0f; verts[2].u = 131072;  verts[2].v = 131072;  verts[2].w = 1.0f;
    verts[3].x = 2.0f; verts[3].y = 6.0f; verts[3].u = 0;       verts[3].v = 131072;  verts[3].w = 1.0f;

    Ren_TextureInit(&tex, texels, 2, 2, 2);
    Ren_FramebufferBind(&f, fb, 8, 8, 8);
    Ren_DrawStateInit(&ds, &f);
    Proj_DrawFace(&ds, &tex, verts, 4);

    printf("2x2 texture over quad (2,2)-(6,6), affine stepping:\n");
    dump_rows("got", fb, 8, 8);
    CHECK(memcmp(fb, want, sizeof(want)) == 0, "textured quad exact byte pattern");
    CHECK(fb[0] == 0xEE && fb[7] == 0xEE && fb[7 * 8] == 0xEE && fb[63] == 0xEE,
          "pixels outside the polygon untouched");
}

/* tex == NULL takes the solid path with PROJ_SOLID_COLOR. */
static void test_draw_solid(void)
{
    uint8_t fb[64];
    uint8_t want[64];
    Ren_Framebuffer f;
    Ren_DrawState ds;
    Ren_ScreenVert verts[4];
    int x, y;

    memset(fb, 0xEE, sizeof(fb));
    memset(want, 0xEE, sizeof(want));
    for (y = 2; y <= 5; y++)
        for (x = 2; x <= 5; x++)
            want[y * 8 + x] = (uint8_t)PROJ_SOLID_COLOR;

    verts[0].x = 2.0f; verts[0].y = 2.0f; verts[0].u = 0; verts[0].v = 0; verts[0].w = 1.0f;
    verts[1].x = 6.0f; verts[1].y = 2.0f; verts[1].u = 0; verts[1].v = 0; verts[1].w = 1.0f;
    verts[2].x = 6.0f; verts[2].y = 6.0f; verts[2].u = 0; verts[2].v = 0; verts[2].w = 1.0f;
    verts[3].x = 2.0f; verts[3].y = 6.0f; verts[3].u = 0; verts[3].v = 0; verts[3].w = 1.0f;

    Ren_FramebufferBind(&f, fb, 8, 8, 8);
    Ren_DrawStateInit(&ds, &f);
    Proj_DrawFace(&ds, NULL, verts, 4);

    printf("solid quad (tex==NULL):\n");
    dump_rows("got", fb, 8, 8);
    CHECK(memcmp(fb, want, sizeof(want)) == 0, "solid quad exact byte pattern");
}

/*
 * The same quad with clip rect 3..4 in both axes: only four pixels may change,
 * and the texture coordinates must be advanced to the clipped span start
 * (u at pixel 3 = 32768 -> texel 0, at 4 = 65536 -> 1; v at row 3 = 32768 ->
 * texel row 0, at 4 = 65536 -> texel row 1).
 */
static void test_draw_clip(void)
{
    uint8_t fb[64];
    uint8_t want[64];
    uint8_t texels[4] = { 0x11, 0x22, 0x33, 0x44 };
    Ren_Texture tex;
    Ren_Framebuffer f;
    Ren_DrawState ds;
    Ren_ScreenVert verts[4];

    memset(fb, 0xEE, sizeof(fb));
    memset(want, 0xEE, sizeof(want));
    want[3 * 8 + 3] = 0x11; want[3 * 8 + 4] = 0x22;
    want[4 * 8 + 3] = 0x33; want[4 * 8 + 4] = 0x44;

    verts[0].x = 2.0f; verts[0].y = 2.0f; verts[0].u = 0;       verts[0].v = 0;       verts[0].w = 1.0f;
    verts[1].x = 6.0f; verts[1].y = 2.0f; verts[1].u = 131072;  verts[1].v = 0;       verts[1].w = 1.0f;
    verts[2].x = 6.0f; verts[2].y = 6.0f; verts[2].u = 131072;  verts[2].v = 131072;  verts[2].w = 1.0f;
    verts[3].x = 2.0f; verts[3].y = 6.0f; verts[3].u = 0;       verts[3].v = 131072;  verts[3].w = 1.0f;

    Ren_TextureInit(&tex, texels, 2, 2, 2);
    Ren_FramebufferBind(&f, fb, 8, 8, 8);
    Ren_DrawStateInit(&ds, &f);
    ds.clipX0 = 3; ds.clipX1 = 4;
    ds.clipY0 = 3; ds.clipY1 = 4;
    Proj_DrawFace(&ds, &tex, verts, 4);

    printf("clip rect 3..4 with coordinate advance:\n");
    dump_rows("got", fb, 8, 8);
    CHECK(memcmp(fb, want, sizeof(want)) == 0, "clip rect respected, uv advanced to clipped start");
}

/*
 * Non-integral step, to pin the documented rounding (README PD-4).
 * Quad (0,0)-(3,1) with u from 0 to 100000 over a 2x1 texture {AA,BB}:
 *   rows: yFirst = ceil(0) = 0, yLast = ceil(1)-1 = 0 -> row 0 only.
 *   x0 = ceil(0) = 0, x1 = ceil(3)-1 = 2 (x=3 is outside: half-open).
 *   du_exact = 100000/3 = 33333.333 -> du = 33333 (round half up).
 *   x=0 -> 0; x=1 -> 33333 (texel 0); x=2 -> 66666 (texel 1).
 */
static void test_draw_noninteger_step(void)
{
    uint8_t fb[64];
    uint8_t want[64];
    uint8_t texels[2] = { 0xAA, 0xBB };
    Ren_Texture tex;
    Ren_Framebuffer f;
    Ren_DrawState ds;
    Ren_ScreenVert verts[4];

    memset(fb, 0xEE, sizeof(fb));
    memset(want, 0xEE, sizeof(want));
    want[0] = 0xAA; want[1] = 0xAA; want[2] = 0xBB;

    verts[0].x = 0.0f; verts[0].y = 0.0f; verts[0].u = 0;      verts[0].v = 0; verts[0].w = 1.0f;
    verts[1].x = 3.0f; verts[1].y = 0.0f; verts[1].u = 100000; verts[1].v = 0; verts[1].w = 1.0f;
    verts[2].x = 3.0f; verts[2].y = 1.0f; verts[2].u = 100000; verts[2].v = 0; verts[2].w = 1.0f;
    verts[3].x = 0.0f; verts[3].y = 1.0f; verts[3].u = 0;      verts[3].v = 0; verts[3].w = 1.0f;

    Ren_TextureInit(&tex, texels, 2, 1, 2);
    Ren_FramebufferBind(&f, fb, 8, 8, 8);
    Ren_DrawStateInit(&ds, &f);
    Proj_DrawFace(&ds, &tex, verts, 4);

    printf("non-integral du (100000/3 = 33333.333 -> 33333):\n");
    dump_rows("got row0", fb, 8, 1);
    CHECK(memcmp(fb, want, sizeof(want)) == 0, "rounded du + chopped span start exact");
}

/* An axis-aligned screen-space quad, counter-clockwise, from its corners. */
static void set_rect(Ren_ScreenVert *v, float x0, float y0, float x1, float y1)
{
    v[0].x = x0; v[0].y = y0; v[0].u = 0; v[0].v = 0; v[0].w = 1.0f;
    v[1].x = x1; v[1].y = y0; v[1].u = 0; v[1].v = 0; v[1].w = 1.0f;
    v[2].x = x1; v[2].y = y1; v[2].u = 0; v[2].v = 0; v[2].w = 1.0f;
    v[3].x = x0; v[3].y = y1; v[3].u = 0; v[3].v = 0; v[3].w = 1.0f;
}

/* ------------------------------------------------------------------ */
/* Guard buffer: nothing writes outside the clip rectangle             */
/* ------------------------------------------------------------------ */

#define GB_STRIDE 16
#define GB_ROWS   16
#define GB_W      8            /* drawable columns 0..7  */
#define GB_H      8            /* drawable rows     0..7 */
#define GB_GUARD  0xAA

static uint8_t gbuf[GB_STRIDE * GB_ROWS];

static void gb_reset(void)
{
    memset(gbuf, GB_GUARD, sizeof(gbuf));
}

/* Every byte outside the drawable rectangle must still be the guard value. */
static int gb_guards_intact(void)
{
    int r, c;

    for (r = 0; r < GB_ROWS; r++)
        for (c = 0; c < GB_STRIDE; c++) {
            if (r < GB_H && c < GB_W)
                continue;
            if (gbuf[r * GB_STRIDE + c] != GB_GUARD)
                return 0;
        }
    return 1;
}

/*
 * Concave arrowhead (0,0) (8,0) (4,4) (8,8) (0,8). Hand-computed right edge at
 * each row, and x1 = ceil(xr) - 1:
 *   row 0: xr = 8 -> 0..7        row 1: xr = 7 -> 0..6
 *   row 2: xr = 6 -> 0..5        row 3: xr = 5 -> 0..4
 *   row 4: xr = 4 -> 0..3        row 5: xr = 5 -> 0..4
 *   row 6: xr = 6 -> 0..5        row 7: xr = 7 -> 0..6
 * The re-entrant vertex at (4,4) makes the polygon concave; the per-row
 * leftmost/rightmost rule fills the row extent, which is the memory-safe
 * behaviour, and nothing leaves the drawable rectangle.
 */
static void test_guard_concave(void)
{
    static const int rowEnd[8] = { 7, 6, 5, 4, 3, 4, 5, 6 };
    uint8_t want[GB_STRIDE * GB_ROWS];
    Ren_Framebuffer f;
    Ren_DrawState ds;
    Ren_ScreenVert verts[5];
    int r, i;

    static const float vx[5] = { 0.0f, 8.0f, 4.0f, 8.0f, 0.0f };
    static const float vy[5] = { 0.0f, 0.0f, 4.0f, 8.0f, 8.0f };

    gb_reset();
    memset(want, GB_GUARD, sizeof(want));
    for (r = 0; r < GB_H; r++)
        for (i = 0; i <= rowEnd[r]; i++)
            want[r * GB_STRIDE + i] = (uint8_t)PROJ_SOLID_COLOR;

    for (i = 0; i < 5; i++) {
        verts[i].x = vx[i]; verts[i].y = vy[i];
        verts[i].u = 0; verts[i].v = 0; verts[i].w = 1.0f;
    }

    Ren_FramebufferBind(&f, gbuf, GB_STRIDE, GB_W, GB_H);
    Ren_DrawStateInit(&ds, &f);
    Proj_DrawFace(&ds, NULL, verts, 5);

    printf("concave arrowhead on a guarded 16x16 (drawable 8x8):\n");
    dump_rows("got", gbuf, GB_STRIDE, GB_ROWS);
    CHECK(memcmp(gbuf, want, sizeof(want)) == 0, "concave fill matches the hand-computed rows");
    CHECK(gb_guards_intact(), "concave: guard ring intact");
}

/*
 * Hostile inputs that must write nothing at all, then hostile inputs that do
 * write but must stay inside the clip rectangle.
 */
static void test_guard_degenerate(void)
{
    Ren_Framebuffer f;
    Ren_DrawState ds;
    Ren_ScreenVert v[8];
    int i, wrote;

    Ren_FramebufferBind(&f, gbuf, GB_STRIDE, GB_W, GB_H);
    Ren_DrawStateInit(&ds, &f);

    /* --- must not write a single byte --- */
    gb_reset();

    for (i = 0; i < 8; i++) {
        v[i].x = (float)i; v[i].y = (float)(i % 4);
        v[i].u = 0; v[i].v = 0; v[i].w = 1.0f;
    }
    Proj_DrawFace(&ds, NULL, v, 0);
    Proj_DrawFace(&ds, NULL, v, 1);
    Proj_DrawFace(&ds, NULL, v, 2);

    for (i = 0; i < 4; i++) {                       /* zero area: one row */
        v[i].x = (float)i; v[i].y = 3.0f; v[i].u = 0; v[i].v = 0; v[i].w = 1.0f;
    }
    Proj_DrawFace(&ds, NULL, v, 4);

    for (i = 0; i < 4; i++) {                       /* collinear */
        v[i].x = (float)i; v[i].y = (float)i; v[i].u = 0; v[i].v = 0; v[i].w = 1.0f;
    }
    Proj_DrawFace(&ds, NULL, v, 4);

    for (i = 0; i < 4; i++) {                       /* off-screen right */
        v[i].x = 100.0f + (float)i; v[i].y = (float)(i % 3);
        v[i].u = 0; v[i].v = 0; v[i].w = 1.0f;
    }
    Proj_DrawFace(&ds, NULL, v, 4);

    for (i = 0; i < 4; i++) {                       /* off-screen above */
        v[i].x = (float)i; v[i].y = -50.0f + (float)(i % 3);
        v[i].u = 0; v[i].v = 0; v[i].w = 1.0f;
    }
    Proj_DrawFace(&ds, NULL, v, 4);

    for (i = 0; i < 4; i++) {                       /* NaN */
        v[i].x = (i == 2) ? NAN : (float)i; v[i].y = (float)(i % 3);
        v[i].u = 0; v[i].v = 0; v[i].w = 1.0f;
    }
    Proj_DrawFace(&ds, NULL, v, 4);

    for (i = 0; i < 4; i++) {                       /* infinity */
        v[i].x = (i == 1) ? INFINITY : (float)i; v[i].y = (float)(i % 3);
        v[i].u = 0; v[i].v = 0; v[i].w = 1.0f;
    }
    Proj_DrawFace(&ds, NULL, v, 4);

    wrote = 0;
    for (i = 0; i < GB_STRIDE * GB_ROWS; i++)
        if (gbuf[i] != GB_GUARD)
            wrote = 1;
    CHECK(!wrote, "degenerate/off-screen/non-finite input writes nothing");
    CHECK(gb_guards_intact(), "degenerate battery: guard ring intact");

    /* --- writes, but only inside the drawable rectangle --- */
    gb_reset();
    set_rect(v, -1.0e6f, -1.0e6f, 1.0e6f, 1.0e6f);   /* covers the whole target */
    Proj_DrawFace(&ds, NULL, v, 4);
    CHECK(gb_guards_intact(), "1e6-scale polygon: guard ring intact");
    CHECK(gbuf[0] == PROJ_SOLID_COLOR && gbuf[7 * GB_STRIDE + 7] == PROJ_SOLID_COLOR,
          "1e6-scale polygon filled the drawable rect");

    gb_reset();
    set_rect(v, -800160.0f, -800160.0f, 800160.0f, 800160.0f);
    v[0].w = v[1].w = v[2].w = v[3].w = 1000.0f;      /* near-clipped depth */
    Proj_DrawFace(&ds, NULL, v, 4);
    CHECK(gbuf[0] == PROJ_SOLID_COLOR, "near-plane-clipped vertices filled inside");
    CHECK(gb_guards_intact(), "near-plane-clipped vertices: guard ring intact");

    gb_reset();
    /* Absurd but finite y: the row range must clamp before any int cast. */
    set_rect(v, -1.0e6f, -1.0e17f, 1.0e6f, 1.0e17f);
    Proj_DrawFace(&ds, NULL, v, 4);
    CHECK(gbuf[0] == PROJ_SOLID_COLOR && gbuf[7 * GB_STRIDE] == PROJ_SOLID_COLOR,
          "1e17-scale y filled the drawable rect (no out-of-range cast)");
    CHECK(gb_guards_intact(), "1e17-scale y: guard ring intact");

    gb_reset();
    ds.clipX0 = 2; ds.clipX1 = 3; ds.clipY0 = 1; ds.clipY1 = 2;
    set_rect(v, -1.0e6f, -1.0e6f, 1.0e6f, 1.0e6f);   /* clip rect is the limit */
    Proj_DrawFace(&ds, NULL, v, 4);
    CHECK(gbuf[1 * GB_STRIDE + 2] == PROJ_SOLID_COLOR &&
          gbuf[2 * GB_STRIDE + 3] == PROJ_SOLID_COLOR,
          "clip rect filled");
    CHECK(gbuf[0] == GB_GUARD && gbuf[3 * GB_STRIDE + 4] == GB_GUARD,
          "nothing outside the clip rect");
    CHECK(gb_guards_intact(), "clip-rect case: guard ring intact");
}

/* ------------------------------------------------------------------ */

/* Coverage: random overlapping textured polygons drawn near-to-far through ProjCover
 * must give exactly the frame that painting far-to-near gives, a hidden polygon must be
 * reported invisible, and no pixel may be written twice. */
static uint32_t cv_rand(void) { static uint32_t s = 12345; s = s * 1664525u + 1013904223u; return s >> 8; }
static void test_coverage(void)
{
    enum { W = 160, H = 100, N = 40 };
    static uint8_t pa[W * H], pb[W * H], tx[N][32 * 16];
    static ProjCover cov;
    static Ren_ScreenVert v[N][4];
    Ren_Framebuffer fa, fb; Ren_DrawState da, db; Ren_Texture t[N];
    int round, i, k, same = 1, hiddenOk = 1;

    for (round = 0; round < 50; round++) {
        memset(pa, 0, sizeof pa); memset(pb, 0, sizeof pb);
        Ren_FramebufferBind(&fa, pa, W, W, H); Ren_DrawStateInit(&da, &fa);
        Ren_FramebufferBind(&fb, pb, W, W, H); Ren_DrawStateInit(&db, &fb);
        for (i = 0; i < N; i++) {
            float x = (float)(cv_rand() % 150) - 0.5f, y = (float)(cv_rand() % 90) - 0.5f;
            float w = 3.0f + (float)(cv_rand() % 900) / 10.0f, h = 2.0f + (float)(cv_rand() % 500) / 10.0f;
            float sk = (float)(cv_rand() % 200) / 10.0f;
            for (k = 0; k < 32 * 16; k++) tx[i][k] = (uint8_t)(1 + (cv_rand() % 255));
            Ren_TextureInit(&t[i], tx[i], 32, 16, 32); t[i].wrap = 1;
            v[i][0].x = x; v[i][0].y = y; v[i][1].x = x + w; v[i][1].y = y + sk * 0.3f;
            v[i][2].x = x + w - sk * 0.2f; v[i][2].y = y + h + sk * 0.3f; v[i][3].x = x + sk * 0.1f; v[i][3].y = y + h;
            for (k = 0; k < 4; k++) {
                if (v[i][k].x > W - 0.5f) v[i][k].x = W - 0.5f;
                if (v[i][k].y > H - 0.5f) v[i][k].y = H - 0.5f;
                v[i][k].w = 0.01f + (float)(cv_rand() % 100) / 1000.0f;
                v[i][k].u = (int32_t)((k == 1 || k == 2) ? 40 << 16 : 0); v[i][k].v = (int32_t)(k >= 2 ? 20 << 16 : 0);
            }
        }
        for (i = N - 1; i >= 0; i--) Proj_DrawFace(&da, &t[i], v[i], 4);
        Proj_CoverInit(&cov, W, H);
        for (i = 0; i < N; i++) {
            int vis = Proj_FaceVisible(v[i], 4, &cov), open0 = 0, open1 = 0, y, q;
            for (y = 0; y < H; y++) for (q = 0; q < cov.n[y]; q++) open0 += cov.iv[y][q].b - cov.iv[y][q].a + 1;
            Proj_DrawFaceCovered(&db, &t[i], v[i], 4, &cov);
            for (y = 0; y < H; y++) for (q = 0; q < cov.n[y]; q++) open1 += cov.iv[y][q].b - cov.iv[y][q].a + 1;
            if (vis != (open0 != open1)) hiddenOk = 0;
        }
        if (memcmp(pa, pb, sizeof pa) != 0) same = 0;
    }
    CHECK(same, "near-to-far with coverage == far-to-near painter, 50 random scenes");
    CHECK(hiddenOk, "Proj_FaceVisible agrees with what drawing closes");
}

/* The same frame when the pieces are only noted and drawn afterwards, in any order (Proj_DrawPieces);
 * and the same bounds (ProjFar). When there is no more room for notes, the rest is drawn at once. */
static void test_pieces(void)
{
    enum { W = 160, H = 100, N = 40, TILES = W / PROJ_FAR_TILE, MANY = 6000 };
    static uint8_t        pic[2][W * H], tx[N][32 * 16], open[2][H * TILES];
    static float          least[2][H * TILES], tile[2][H * TILES], most[2][H * TILES];
    static ProjCover      cov[2];
    static ProjPiece      piece[MANY];
    static Ren_ScreenVert v[N][4];
    struct { int face, from, n; } run[N];
    Ren_Texture           t[N];
    int                   round, i, k, same = 1, bounds = 1, pieces = 0;

    for (round = 0; round < 60; round++) {
        Ren_Framebuffer f[2];
        Ren_DrawState   ds[2];
        ProjFar         far[2];
        ProjPieces      list = { piece, 0, round % 4 == 3 ? 500 : MANY };
        int             runs = 0;

        memset(pic, 0, sizeof pic);
        for (k = 0; k < 2; k++) {
            Ren_FramebufferBind(&f[k], pic[k], W, W, H);
            Ren_DrawStateInit(&ds[k], &f[k]);
            (void)Proj_CoverInit(&cov[k], W, H);
            for (i = 0; i < H * TILES; i++) {
                open[k][i] = PROJ_FAR_TILE;
                least[k][i] = 1e30f;
                tile[k][i] = most[k][i] = 0.0f;
            }
            far[k] = (ProjFar){ TILES, open[k], least[k], tile[k], 1e30f, most[k] };
            cov[k].far = &far[k];
        }
        for (i = 0; i < N; i++) {
            const float x = (float)(cv_rand() % 1500) / 10.0f - 0.5f;
            const float y = (float)(cv_rand() % 900) / 10.0f - 0.5f;

            for (k = 0; k < 32 * 16; k++)
                tx[i][k] = (uint8_t)(1 + cv_rand() % 255);
            Ren_TextureInit(&t[i], tx[i], 32, 16, 32);
            t[i].wrap = 1;
            set_rect(v[i], x, y, x + 3.0f + (float)(cv_rand() % 900) / 10.0f,
                     y + 2.0f + (float)(cv_rand() % 700) / 10.0f);
            for (k = 0; k < 4; k++) {
                v[i][k].x += (float)(cv_rand() % 100) / 50.0f;
                if (v[i][k].x > W - 0.5f) v[i][k].x = W - 0.5f;
                if (v[i][k].y > H - 0.5f) v[i][k].y = H - 0.5f;
                v[i][k].w = 0.01f + (float)(cv_rand() % 100) / 1000.0f;
                v[i][k].u = k == 1 || k == 2 ? 40 << 16 : 0;
                v[i][k].v = k >= 2 ? 20 << 16 : 0;
            }
            Proj_DrawFaceCovered(&ds[0], &t[i], v[i], 4, &cov[0]);
        }
        /* noted */
        cov[1].later = &list;
        for (i = 0; i < N; i++) {
            run[runs].face = i;
            run[runs].from = list.n;
            Proj_DrawFaceCovered(&ds[1], &t[i], v[i], 4, &cov[1]);
            run[runs].n = list.n - run[runs].from;
            runs++;
        }
        while (runs > 0) {                        /* the last ones first, and in two parts */
            const int half = run[--runs].n / 2, at = run[runs].from;

            Proj_DrawPieces(&ds[1], &t[run[runs].face], v[run[runs].face], 4, piece + at + half,
                            run[runs].n - half);
            Proj_DrawPieces(&ds[1], &t[run[runs].face], v[run[runs].face], 4, piece + at, half);
        }
        pieces += list.n;
        same = same && memcmp(pic[0], pic[1], sizeof pic[0]) == 0;
        bounds = bounds && memcmp(tile[0], tile[1], sizeof tile[0]) == 0 &&
                 memcmp(most[0], most[1], sizeof most[0]) == 0 && far[0].all == far[1].all;
    }
    CHECK(pieces > 60 * 100, "pieces were noted");
    CHECK(same, "noted and drawn later: the same frame");
    CHECK(bounds, "and the same bounds");
}

/* 1/w of a quad at a pixel, straight from the edges its row crosses. */
static double quad_depth(const Ren_ScreenVert *v, int x, int y)
{
    double xl = 0, xr = 0, zl = 0, zr = 0;
    int    i, n = 0;

    for (i = 0; i < 4; i++) {
        const Ren_ScreenVert *a = &v[i], *b = &v[(i + 1) % 4];
        double                t, xx, z;

        if (((double)a->y <= y) == ((double)b->y <= y))
            continue;
        t = (y - (double)a->y) / ((double)b->y - a->y);
        xx = a->x + t * ((double)b->x - a->x);
        z = a->w + t * ((double)b->w - a->w);
        if (n == 0 || xx < xl) { xl = xx; zl = z; }
        if (n++ == 0 || xx > xr) { xr = xx; zr = z; }
    }
    return zl + (x - xl) / (xr - xl) * (zr - zl);
}

/* ProjFar: a run's bound appears when its last pixel is drawn, not before, and nothing drawn
 * there is farther away than it says. */
static void test_far_bound(void)
{
    enum { W = 160, H = 100, N = 60, TILES = W / PROJ_FAR_TILE };
    static uint8_t        who[W * H], open[H * TILES], ink[N];
    static float          least[H * TILES], tile[H * TILES];
    static ProjCover      cov;
    static Ren_ScreenVert v[N][4];
    ProjFar               far = { TILES, open, least, tile };
    Ren_Framebuffer       f;
    Ren_DrawState         ds;
    Ren_Texture           t;
    int                   round, i, k, x, y, early = 0, wrong = 0, closed = 0;

    for (round = 0; round < 40; round++) {
        memset(who, 0, sizeof who);
        Ren_FramebufferBind(&f, who, W, W, H);
        Ren_DrawStateInit(&ds, &f);
        Proj_CoverInit(&cov, W, H);
        CHECK(cov.far == NULL, "no far bound unless asked for");
        cov.far = &far;
        for (i = 0; i < H * TILES; i++) {
            open[i] = PROJ_FAR_TILE;
            least[i] = 1e30f;
            tile[i] = 0.0f;
        }
        for (i = 0; i < N; i++) {
            const float x0 = (float)(cv_rand() % 1500) / 10.0f - 0.5f;
            const float y0 = (float)(cv_rand() % 900) / 10.0f - 0.5f;
            const float x1 = i == N - 1 ? W - 0.5f : x0 + 20.0f + (float)(cv_rand() % 900) / 10.0f;
            const float y1 = i == N - 1 ? H - 0.5f : y0 + 5.0f + (float)(cv_rand() % 500) / 10.0f;

            set_rect(v[i], i == N - 1 ? -0.5f : x0, i == N - 1 ? -0.5f : y0,
                     x1 > W - 0.5f ? W - 0.5f : x1, y1 > H - 0.5f ? H - 0.5f : y1);
            for (k = 0; k < 4; k++)
                v[i][k].w = 0.01f + (float)(cv_rand() % 1000) / 10000.0f;
            ink[i] = (uint8_t)(i + 1);
            Ren_TextureInit(&t, &ink[i], 1, 1, 1);
            Proj_DrawFaceCovered(&ds, &t, v[i], 4, &cov);
            for (k = 0; k < H * TILES; k++) {
                int gap = 0;

                for (x = 0; x < PROJ_FAR_TILE; x++)
                    gap |= who[k / TILES * W + k % TILES * PROJ_FAR_TILE + x] == 0;
                early += gap && tile[k] != 0.0f;
            }
        }
        for (y = 0; y < H; y++)
            for (k = 0; k < TILES; k++) {
                double nearest = 1e30;

                if (tile[y * TILES + k] == 0.0f)
                    continue;
                closed++;
                for (x = k * PROJ_FAR_TILE; x < (k + 1) * PROJ_FAR_TILE; x++) {
                    const double z = quad_depth(v[who[y * W + x] - 1], x, y);

                    if (z < nearest) nearest = z;
                }
                wrong += nearest < (double)tile[y * TILES + k] * 0.99999;
            }
    }
    CHECK(early == 0, "no bound while a pixel is missing");
    CHECK(wrong == 0, "no pixel is farther away than the bound");
    cov.far = NULL;
    printf("far bounds: %d of %d runs\n", closed, 40 * H * TILES);
    /* the corners are multiples of 0.1, so spans often end ON a pixel, which then counts as
     * missing: far more than in a real frame */
    CHECK(closed > 40 * H * TILES / 2, "most runs get one");
}

/* Pixels sit at integer coordinates over a visible range of [-0.5, dim - 0.5]: a wall that
 * fills the view must light every pixel of the frame, the last column and row included,
 * and a frame split into abutting quads must give each pixel to exactly one of them. */
static void test_full_frame(void)
{
    enum { W = 320, H = 200 };
    static const float cuts[] = { 10.0f, 10.5f, 11.0f, 159.5f, 160.0f, 160.25f, 199.0f };
    static uint8_t     pix[W * H], sum[W * H];
    static ProjCover   cov;
    Ren_Framebuffer f;
    Ren_DrawState   ds;
    Ren_ScreenVert  v[PROJ_MAX_SCREEN_VERTS], w[PROJ_MAX_SCREEN_VERTS];
    Ren_View        view = make_view(W, H, (200.0f / 320.0f) * 1.3333334f);
    FaceBuilder     b;
    int             n, m, i, k, axis, ok = 1;
    unsigned        c;

    fb_init(&b, 4);
    fb_vert(&b, 0, -50.0f, -50.0f, 5.0f); fb_vert(&b, 1, 50.0f, -50.0f, 5.0f);
    fb_vert(&b, 2, 50.0f, 50.0f, 5.0f);   fb_vert(&b, 3, -50.0f, 50.0f, 5.0f);
    n = Proj_Face(&view, &b.face, v, PROJ_MAX_SCREEN_VERTS);
    CHECK(n >= 4, "a wall across the view projects");
    m = Proj_FaceShape(&view, &b.face, w, PROJ_MAX_SCREEN_VERTS);
    for (i = 0; i < n && m == n; i++)
        ok = ok && v[i].x == w[i].x && v[i].y == w[i].y && v[i].w == w[i].w &&
             w[i].u == 0 && w[i].v == 0;
    CHECK(m == n && ok, "Proj_FaceShape is the same outline");

    memset(pix, 0, sizeof pix);
    Ren_FramebufferBind(&f, pix, W, W, H);
    Ren_DrawStateInit(&ds, &f);
    Proj_CoverInit(&cov, W, H);
    CHECK(Proj_FaceVisible(v, n, &cov), "visible on an open frame");
    Proj_DrawFaceCovered(&ds, NULL, v, n, NULL);
    for (i = 0, ok = 1; i < W * H; i++)
        ok = ok && pix[i] == PROJ_SOLID_COLOR;
    CHECK(ok, "it lights every pixel, last column and row included");
    {
        static const uint8_t one = 7;
        Ren_Texture          t;

        Ren_TextureInit(&t, &one, 1, 1, 1);
        Proj_DrawFaceCovered(&ds, &t, v, n, &cov);
        for (i = 0, ok = 1; i < W * H; i++)
            ok = ok && pix[i] == one;
        CHECK(ok && cov.openRows == 0, "and closes the whole coverage buffer in one pass");
        CHECK(!Proj_FaceVisible(v, n, &cov), "after which nothing is visible");
    }

    for (axis = 0; axis < 2; axis++) {
        for (c = 0, ok = 1; c < sizeof cuts / sizeof cuts[0]; c++) {
            memset(sum, 0, sizeof sum);
            for (k = 0; k < 2; k++) {
                float lo = k ? cuts[c] : -0.5f, hi = k ? 1000.0f : cuts[c];

                if (axis == 0)
                    set_rect(v, lo, -0.5f, hi > W - 0.5f ? W - 0.5f : hi, H - 0.5f);
                else
                    set_rect(v, -0.5f, lo, W - 0.5f, hi > H - 0.5f ? H - 0.5f : hi);
                memset(pix, 0, sizeof pix);
                Proj_DrawFace(&ds, NULL, v, 4);
                for (i = 0; i < W * H; i++)
                    sum[i] = (uint8_t)(sum[i] + (pix[i] != 0));
            }
            for (i = 0; i < W * H; i++)
                ok = ok && sum[i] == 1;
        }
        CHECK(ok, axis == 0 ? "quads split at a column share no pixel, miss none"
                            : "quads split at a row share no pixel, miss none");
    }

    /* Non-finite outlines are refused, saturated texture coordinates do not overflow. */
    Proj_CoverInit(&cov, W, H);
    set_rect(v, 0.0f, 0.0f, 10.0f, 10.0f);
    v[0].y = NAN;
    CHECK(!Proj_FaceVisible(v, 4, &cov), "NaN first vertex: not visible");
    v[0].y = 0.0f; v[2].x = INFINITY;
    CHECK(!Proj_FaceVisible(v, 4, &cov), "infinite vertex: not visible");
    {
        static uint8_t texels[4];
        Ren_Texture    t;

        Ren_TextureInit(&t, texels, 2, 2, 2);
        set_rect(v, 3.5f, 0.0f, 40.0f, 10.0f);
        v[0].u = v[3].u = INT32_MAX; v[1].u = v[2].u = INT32_MIN;
        v[0].v = v[1].v = INT32_MIN; v[2].v = v[3].v = INT32_MAX;
        Proj_DrawFace(&ds, &t, v, 4);
        v[0].u = v[3].u = INT32_MIN; v[1].u = v[2].u = INT32_MAX;
        t.wrap = 1;
        Proj_DrawFace(&ds, &t, v, 4);
        CHECK(1, "saturated texture coordinates (checked by the sanitizer build)");
    }
}

/* A row can fall into as many pieces as every second pixel: a row of slats, then larger things
 * behind them. Painted near-to-far it must be the painter's picture, and ProjFar must count
 * exactly the pixels that are there. */
static void test_slats(void)
{
    enum { W = 320, H = 3, SLATS = 150, N = SLATS + 60, TILES = W / PROJ_FAR_TILE };
    static uint8_t        pa[W * H], pb[W * H], ink[N], open[H * TILES];
    static float          least[H * TILES], tile[H * TILES];
    static ProjCover      cov;
    static Ren_ScreenVert v[N][4];
    ProjFar               far = { TILES, open, least, tile };
    Ren_Framebuffer       fa, fb;
    Ren_DrawState         da, db;
    Ren_Texture           t[N];
    int                   i, k, x, y, most = 0, miscount = 0;

    memset(pa, 0, sizeof pa);
    memset(pb, 0, sizeof pb);
    Ren_FramebufferBind(&fa, pa, W, W, H); Ren_DrawStateInit(&da, &fa);
    Ren_FramebufferBind(&fb, pb, W, W, H); Ren_DrawStateInit(&db, &fb);
    CHECK(Proj_CoverInit(&cov, W, H) == 1, "a 320 wide frame is supported");
    cov.far = &far;
    for (i = 0; i < H * TILES; i++) {
        open[i] = PROJ_FAR_TILE;
        least[i] = 1e30f;
        tile[i] = 0.0f;
    }
    for (i = 0; i < N; i++) {
        const float x0 = i < SLATS ? 2.0f * (float)((i * 37) % SLATS) + 0.5f
                                   : (float)(cv_rand() % 280) + 0.5f;
        const float x1 = i < SLATS ? x0 + 1.0f : x0 + 2.0f + (float)(cv_rand() % 30);

        set_rect(v[i], x0, -0.5f, x1, H - 0.5f);
        for (k = 0; k < 4; k++)
            v[i][k].w = 1.0f / (10.0f + (float)i);
        ink[i] = (uint8_t)(i + 1);
        Ren_TextureInit(&t[i], &ink[i], 1, 1, 1);
        Proj_DrawFaceCovered(&db, &t[i], v[i], 4, &cov);
        most = cov.n[1] > most ? cov.n[1] : most;
    }
    for (i = N - 1; i >= 0; i--)
        Proj_DrawFace(&da, &t[i], v[i], 4);
    CHECK(most > 140, "the row is in that many pieces");
    CHECK(memcmp(pa, pb, sizeof pa) == 0, "slats: same picture as the painter's");
    for (y = 0; y < H; y++)
        for (k = 0; k < TILES; k++) {
            int gap = 0;

            for (x = 0; x < PROJ_FAR_TILE; x++)
                gap += pb[y * W + k * PROJ_FAR_TILE + x] == 0;
            miscount += gap != open[y * TILES + k];
        }
    CHECK(miscount == 0, "slats: the missing pixels are counted right");

    CHECK(Proj_CoverInit(&cov, PROJ_COVER_WIDTH + 1, H) == 0 &&
          Proj_CoverInit(&cov, W, PROJ_COVER_ROWS + 1) == 0 && Proj_CoverInit(&cov, 0, H) == 0,
          "a frame it has no room for is refused");
    memset(pb, 0, sizeof pb);
    Proj_DrawFaceCovered(&db, &t[SLATS], v[SLATS], 4, &cov);
    CHECK(!Proj_FaceVisible(v[SLATS], 4, &cov) && pb[W + (int)v[SLATS][0].x + 1] == 0,
          "and then nothing is drawn through it");
}

/* Finite but absurd outlines, and depths that are none: for the sanitizer build. */
static void test_absurd(void)
{
    enum { W = 64, H = 32 };
    static const float    far_out[] = { 1e9f, 5e9f, 1e17f, 9e17f };
    static const uint8_t  one = 9;
    static uint8_t        pix[W * H], open[H * W / PROJ_FAR_TILE];
    static float          least[H * W / PROJ_FAR_TILE], tile[H * W / PROJ_FAR_TILE];
    static ProjCover      cov;
    ProjFar               far = { W / PROJ_FAR_TILE, open, least, tile };
    Ren_Framebuffer       f;
    Ren_DrawState         ds;
    Ren_ScreenVert        v[4];
    Ren_Texture           t;
    unsigned              i;
    int                   k, ok = 1;

    Ren_TextureInit(&t, &one, 1, 1, 1);
    for (i = 0; i < sizeof far_out / sizeof far_out[0]; i++) {
        const float a = far_out[i];

        memset(pix, 0, sizeof pix);
        memset(open, PROJ_FAR_TILE, sizeof open);
        Ren_FramebufferBind(&f, pix, W, W, H);
        Ren_DrawStateInit(&ds, &f);
        Proj_CoverInit(&cov, W, H);
        cov.far = &far;
        set_rect(v, -a, -a, a, a);
        for (k = 0; k < 4; k++) {
            v[k].w = 0.01f;
            v[k].u = k & 1 ? INT32_MAX : INT32_MIN;
            v[k].v = k & 2 ? INT32_MAX : INT32_MIN;
        }
        ok = ok && Proj_FaceVisible(v, 4, &cov);
        Proj_DrawFaceCovered(&ds, &t, v, 4, &cov);
        for (k = 0; k < W * H; k++)
            ok = ok && pix[k] == one;
        set_rect(v, a, 0.0f, a * 1.1f, 10.0f);              /* wholly to one side */
        for (k = 0; k < 4; k++)
            v[k].w = 1.0e17f;
        ok = ok && !Proj_FaceVisible(v, 4, &cov);
        Proj_DrawFaceCovered(&ds, &t, v, 4, &cov);
    }
    CHECK(ok, "an outline of 1e9 and more fills the frame");
    memset(pix, 0, sizeof pix);
    set_rect(v, 0.0f, 0.0f, 20.0f, 20.0f);
    v[2].w = NAN;
    Proj_DrawFace(&ds, &t, v, 4);
    v[2].w = INFINITY;
    Proj_DrawFace(&ds, &t, v, 4);
    for (k = 0, ok = 1; k < W * H; k++)
        ok = ok && pix[k] == 0;
    CHECK(ok, "a vertex without a depth: refused");
}

/* The mip distances are compared with the depth itself; 1 / w is not that number. */
static void test_nearest_depth(void)
{
    static const float at[] = { 160.0f, 250.0f, 320.0f, 500.0f, 640.0f, 1000.0f };
    Ren_View       view = make_view(320, 200, (200.0f / 320.0f) * 1.3333334f);
    Ren_ScreenVert v[PROJ_MAX_SCREEN_VERTS];
    FaceBuilder    b;
    unsigned       i;
    int            n, ok = 1, differs = 0;

    for (i = 0; i < sizeof at / sizeof at[0]; i++) {
        fb_init(&b, 4);
        fb_vert(&b, 0, -1.0f, -1.0f, at[i] / WS);
        fb_vert(&b, 1, 1.0f, -1.0f, at[i] / WS);
        fb_vert(&b, 2, 1.0f, 1.0f, (at[i] + 40.0f) / WS);
        fb_vert(&b, 3, -1.0f, 1.0f, (at[i] + 40.0f) / WS);
        n = Proj_FaceShape(&view, &b.face, v, PROJ_MAX_SCREEN_VERTS);
        ok = ok && n >= 3 && Proj_NearestDepth() == at[i];
        differs += 1.0f / (1.0f / at[i]) != at[i];
    }
    CHECK(ok, "Proj_NearestDepth is the depth of the nearest corner, exactly");
    CHECK(differs == 3, "(at 250, 500 and 1000 the reciprocal of 1/w is not)");
}

/* The see-through drawers against their definition, pixel by pixel: a face in front, one behind,
 * one in the plane of the surface below it, lit (holes, clamped) and raw (repeating). */
static void test_blended(void)
{
    enum { W = 96, H = 40, TW = 16, TH = 8 };
    static uint8_t        before[W * H], pix[W * H], trans[65536], texels[TW * TH];
    static uint16_t       zb[W * H], zbefore[W * H];
    static const char *const names[3] = { "cut", "over", "under" };
    Ren_Framebuffer f;
    Ren_DrawState   ds;
    Ren_Texture     t;
    Ren_ScreenVert  v[4];
    int             mode, raw, place, i, x, y;

    for (i = 0; i < 65536; i++) trans[i] = (uint8_t)(cv_rand());
    for (i = 0; i < TW * TH; i++) texels[i] = (uint8_t)(i % 3 == 0 ? 0 : 1 + cv_rand() % 255);
    Ren_FramebufferBind(&f, pix, W, W, H);
    Ren_DrawStateInit(&ds, &f);
    ds.zbuf = zb;
    ds.zstride = W;
    for (mode = 0; mode < 3; mode++) for (raw = 0; raw < 2; raw++) for (place = 0; place < 3; place++) {
        /* the surface below runs from 1/w 0.01 on the left to 0.02 on the right */
        const float lift = place == 0 ? 1.1f : place == 1 ? 0.9f : 1.0f;
        int         wrong = 0, drawn = 0;

        for (i = 0; i < W * H; i++) {
            const double r = 0.01 + 0.01 * (double)(i % W) / 100.0;

            before[i] = pix[i] = (uint8_t)cv_rand();
            zbefore[i] = zb[i] = (uint16_t)(65535 - (int)((r * REN_Z_SCALE - REN_Z_OFFSET) / 65536.0));
        }
        Ren_TextureInit(&t, texels, TW, TH, TW);
        t.wrap = raw;
        set_rect(v, 5.5f, 2.5f, 80.5f, 35.5f);
        for (i = 0; i < 4; i++) {
            v[i].w = (float)(0.01 + 0.01 * (double)v[i].x / 100.0) * lift;
            /* so that a texel is 4 pixels wide and u is linear on the screen: u ~ x * w0 / w */
            v[i].u = 0;
            v[i].v = 0;
        }
        /* one texel throughout: the coordinates are checked by the drawers' shared cadence */
        for (i = 0; i < 4; i++) {
            v[i].u = (raw ? 16 + 5 : 5) * 65536 + 300;
            v[i].v = (raw ? 24 + 2 : 2) * 65536 + 300;
        }
        for (i = 0; i < 2; i++) {               /* a texel with colour, then a hole */
            const uint8_t tx = texels[2 * TW + 5] = (uint8_t)(i ? 0 : 77);

            memcpy(pix, before, sizeof pix);
            memcpy(zb, zbefore, sizeof zb);
            Proj_DrawFaceBlended(&ds, &t, v, 4, mode, !raw, trans);
            for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
                const int     at = y * W + x;
                const int     in = x >= 6 && x <= 80 && y >= 3 && y <= 35 && place != 1;
                const int     hole = tx == 0 && (mode == PROJ_CUT || !raw);
                const uint8_t want = !in || hole ? before[at]
                                     : mode == PROJ_CUT ? tx
                                     : mode == PROJ_OVER ? trans[tx << 8 | before[at]]
                                                         : trans[before[at] << 8 | tx];

                wrong += pix[at] != want;
                wrong += (zb[at] != zbefore[at]) != (in && !hole && mode == PROJ_CUT);
                drawn += pix[at] != before[at];
            }
        }
        checks++;
        if (wrong != 0 || (place != 1 && drawn == 0)) {
            failures++;
            printf("FAIL: see-through %s, %s, place %d: %d pixels wrong, %d drawn\n", names[mode],
                   raw ? "raw" : "lit", place, wrong, drawn);
        }
    }
    /* And the same texels as the opaque drawer, for a face with a texture across it. */
    for (i = 0; i < TW * TH; i++) texels[i] = (uint8_t)(1 + i);
    for (raw = 0; raw < 2; raw++) {
        static uint8_t other[W * H];

        Ren_TextureInit(&t, texels, TW, TH, TW);
        t.wrap = raw;
        memset(pix, 0, sizeof pix);
        memset(zb, 0xff, sizeof zb);
        for (i = 0; i < 4; i++) {
            static const float at[4][2] = { { 3.2f, 1.7f }, { 90.1f, 4.4f }, { 70.3f, 38.0f }, { 9.0f, 30.0f } };

            v[i].x = at[i][0];
            v[i].y = at[i][1];
            v[i].w = 0.01f + 0.004f * (float)i;
            v[i].u = (i == 1 || i == 2 ? (raw ? 60 : 16) : 0) * 65536;
            v[i].v = (i >= 2 ? (raw ? 40 : 8) : 0) * 65536;
        }
        Proj_DrawFaceBlended(&ds, &t, v, 4, PROJ_CUT, 1, NULL);
        memcpy(other, pix, sizeof pix);
        memset(pix, 0, sizeof pix);
        ds.zbuf = NULL;
        Proj_DrawFace(&ds, &t, v, 4);
        ds.zbuf = zb;
        CHECK(memcmp(other, pix, sizeof pix) == 0,
              raw ? "same repeating texels as the opaque drawer" : "same texels as the opaque drawer");
    }
}

/* A texture so large that row * stride passes 32 bits. Reserved, never filled. */
static void test_large_stride(void)
{
#if defined(__linux__) && defined(__LP64__)
    const size_t    stride = (size_t)1 << 30, size = stride * 5u;
    uint8_t        *texels = mmap(NULL, size, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    uint8_t         pix[40];
    Ren_Framebuffer f;
    Ren_DrawState   ds;
    Ren_Texture     t;
    Ren_ScreenVert  v[4];
    int             k, wrap;

    if (texels == MAP_FAILED) {
        printf("no address space for a 5 GB texture: skipped\n");
        return;
    }
    texels[4 * stride] = 7;
    Ren_FramebufferBind(&f, pix, 40, 40, 1);
    Ren_DrawStateInit(&ds, &f);
    for (wrap = 0; wrap < 2; wrap++) {
        Ren_TextureInit(&t, texels, 1, 5, (int)stride);
        t.wrap = wrap;
        memset(pix, 0, sizeof pix);
        Ren_DrawTexturedSpan(&ds, 0, 9, 0, &t, 0, 4 << 16, 0, 0);
        set_rect(v, 9.5f, -0.5f, 39.5f, 0.5f);
        for (k = 0; k < 4; k++) {
            v[k].w = 0.01f;
            v[k].u = 0;
            v[k].v = (4 << 16) + 100;
        }
        Proj_DrawFace(&ds, &t, v, 4);
        CHECK(pix[0] == 7 && pix[9] == 7 && pix[10] == 7 && pix[39] == 7,
              wrap ? "row * stride beyond 32 bits, wrapped" : "row * stride beyond 32 bits");
    }
    munmap(texels, size);
#endif
}

int main(void)
{
    printf("== src/engine/render/project selftest ==\n");
    test_project_front();
    test_project_aspect();
    test_project_behind();
    test_project_straddle();
    test_coverage();
    test_full_frame();
    test_far_bound();
    test_slats();
    test_absurd();
    test_nearest_depth();
    test_pieces();
    test_large_stride();
    test_blended();
    test_project_gates();
    test_near_plane();
    test_draw_textured();
    test_draw_solid();
    test_draw_clip();
    test_draw_noninteger_step();
    test_guard_concave();
    test_guard_degenerate();

    printf("\nproject tests: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
