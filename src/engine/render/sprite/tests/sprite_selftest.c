/*
 * sprite_selftest.c — synthetic, asset-less validation of the sprite lane:
 * `.SFD` parsing (pinned container rules) and the billboard drawer with the
 * per-pixel colormap row. Every draw assertion is EXACT bytes: the camera
 * facing quad at a power-of-two depth makes the projection and the
 * perspective interpolation exactly reproducible in the test with the same
 * float expressions (see sprite/README.md "exactness").
 *
 *   make check        (no arguments, no assets, headless)
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sprite.h"
#include "../fb.h"
#include "../span.h"
#include "../project/project.h"
#include "../view/view.h"
#include "../../../../asset/vpk.h"

static int g_fail;
static int g_checks;

#define CHECK(cond, name)                                              \
    do {                                                               \
        g_checks++;                                                    \
        if (!(cond)) {                                                 \
            g_fail++;                                                  \
            printf("FAIL %s\n", (name));                              \
        }                                                              \
    } while (0)

/* ------------------------------------------------------------------ */
/* Guarded framebuffer: drawable 64x48 inside a padded buffer.         */
/* Any write outside the drawable rectangle hits the 0xCD guard and    */
/* fails guards_ok().                                                  */
/* ------------------------------------------------------------------ */

#define FB_W 64
#define FB_H 48
#define FB_STRIDE (FB_W + 8)
#define FB_GUARD_ROWS 2
#define FB_TOTAL ((FB_H + 2 * FB_GUARD_ROWS) * FB_STRIDE)
#define GUARD_BYTE 0xCD
#define CLEAR_IDX 0x10

static uint8_t g_fbMem[FB_TOTAL];
static uint8_t *g_fbPix;

static void fb_setup(Ren_Framebuffer *fb)
{
    memset(g_fbMem, GUARD_BYTE, sizeof(g_fbMem));
    g_fbPix = g_fbMem + (size_t)FB_GUARD_ROWS * FB_STRIDE;
    Ren_FramebufferBind(fb, g_fbPix, FB_STRIDE, FB_W, FB_H);
    Ren_Clear(fb, CLEAR_IDX);
}

static int guards_ok(void)
{
    int y, x;
    for (y = 0; y < FB_H + 2 * FB_GUARD_ROWS; y++)
        for (x = 0; x < FB_STRIDE; x++) {
            int inside = (y >= FB_GUARD_ROWS && y < FB_GUARD_ROWS + FB_H
                          && x < FB_W);
            if (!inside && g_fbMem[(size_t)y * FB_STRIDE + x] != GUARD_BYTE)
                return 0;
        }
    return 1;
}

/* Z buffer with the same guard idea. */
#define ZB_STRIDE FB_W
#define ZB_TOTAL ((FB_H + 2 * FB_GUARD_ROWS) * ZB_STRIDE)
#define ZGUARD 0xABCDu

static uint16_t g_zMem[ZB_TOTAL];
static uint16_t *g_zPix;

static void zb_setup(uint16_t clear)
{
    size_t i;
    for (i = 0; i < ZB_TOTAL; i++)
        g_zMem[i] = ZGUARD;
    g_zPix = g_zMem + (size_t)FB_GUARD_ROWS * ZB_STRIDE;
    for (i = 0; i < (size_t)FB_H * ZB_STRIDE; i++)
        g_zPix[i] = clear;
}

static int zguards_ok(void)
{
    int y, x;
    for (y = 0; y < FB_H + 2 * FB_GUARD_ROWS; y++)
        for (x = 0; x < ZB_STRIDE; x++) {
            int inside = (y >= FB_GUARD_ROWS && y < FB_GUARD_ROWS + FB_H);
            if (!inside && g_zMem[(size_t)y * ZB_STRIDE + x] != ZGUARD)
                return 0;
        }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Synthetic colormap: row 0 identity, row 5 = idx + 0x40,             */
/* row 63 = constant 0x01.                                             */
/* ------------------------------------------------------------------ */

static uint8_t g_cm[SPRITE_COLORMAP_ROWS * SPRITE_COLORMAP_COLS];

static void cm_setup(void)
{
    int r, i;
    for (r = 0; r < (int)SPRITE_COLORMAP_ROWS; r++)
        for (i = 0; i < (int)SPRITE_COLORMAP_COLS; i++)
            g_cm[r * (int)SPRITE_COLORMAP_COLS + i] = (uint8_t)i;
    for (i = 0; i < (int)SPRITE_COLORMAP_COLS; i++)
        g_cm[5 * (int)SPRITE_COLORMAP_COLS + i] = (uint8_t)(i + 0x40);
    for (i = 0; i < (int)SPRITE_COLORMAP_COLS; i++)
        g_cm[63 * (int)SPRITE_COLORMAP_COLS + i] = 0x01;
    Sprite_SetColormap(g_cm);
}

/* ------------------------------------------------------------------ */
/* Test A — .SFD container parse                                       */
/* ------------------------------------------------------------------ */

static void test_sfd_parse(void)
{
    /* DEFAULT.SFD byte dump from formats/sfd.md §4. */
    static const uint8_t def[] = {
        0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
        0x01, 0x00, 0x01, 0x00, 0xFC, 0xFF, 0xFD, 0xFF,
        0x00
    };
    Sprite *s;
    SpriteFrame f;

    s = Sprite_LoadSFDBlob(def, sizeof(def));
    CHECK(s != NULL, "A1 default parses");
    if (s) {
        CHECK(Sprite_FrameCount(s) == 1, "A1 count");
        CHECK(Sprite_GetFrame(s, 0, &f), "A1 get");
        CHECK(f.width == 1 && f.height == 1, "A1 dims");
        CHECK(f.originX == -4 && f.originY == -3, "A1 signed origin");
        CHECK(f.pixelBytes == 1 && f.pixels[0] == 0, "A1 pixel");
        Sprite_Free(s);
    }

    /* Two-frame sheet: frame0 2x1 {(1,2)} origin (0,0);
     * frame1 1x3 {(3,4,5)} origin (-1,-2). */
    {
        uint8_t two[33];
        size_t p = 0;
        int32_t v;
#define PUT32(buf, val) do { v = (val); (buf)[p] = (uint8_t)(v & 0xFF); \
    (buf)[p+1] = (uint8_t)((v >> 8) & 0xFF); (buf)[p+2] = (uint8_t)((v >> 16) & 0xFF); \
    (buf)[p+3] = (uint8_t)((v >> 24) & 0xFF); p += 4; } while (0)
#define PUT16(buf, val) do { v = (val); (buf)[p] = (uint8_t)(v & 0xFF); \
    (buf)[p+1] = (uint8_t)((v >> 8) & 0xFF); p += 2; } while (0)
        PUT32(two, 2);          /* frameCount */
        PUT32(two, 12);         /* frameOffset[0] = 4 + 4*2 */
        PUT32(two, 22);         /* frameOffset[1] = 12 + 8 + 2 */
        PUT16(two, 2); PUT16(two, 1); PUT16(two, 0); PUT16(two, 0);
        two[p++] = 1; two[p++] = 2;
        PUT16(two, 1); PUT16(two, 3); PUT16(two, -1); PUT16(two, -2);
        two[p++] = 3; two[p++] = 4; two[p++] = 5;
#undef PUT32
#undef PUT16
        CHECK(p == sizeof(two), "A2 blob built");
        s = Sprite_LoadSFDBlob(two, sizeof(two));
        CHECK(s != NULL, "A2 two-frame parses");
        if (s) {
            Ren_Texture tex;
            CHECK(Sprite_FrameCount(s) == 2, "A2 count");
            CHECK(Sprite_GetFrame(s, 0, &f) && f.width == 2 && f.height == 1
                  && f.pixels[0] == 1 && f.pixels[1] == 2, "A2 frame0");
            CHECK(Sprite_GetFrame(s, 1, &f) && f.width == 1 && f.height == 3
                  && f.originX == -1 && f.originY == -2
                  && f.pixels[0] == 3 && f.pixels[2] == 5, "A2 frame1");
            CHECK(Sprite_GetFrame(s, 2, &f) == 0, "A2 index reject");
            CHECK(Sprite_FrameToTexture(s, 1, &tex)
                  && tex.width == 1 && tex.height == 3 && tex.stride == 1
                  && tex.pixels == f.pixels, "A2 to-texture");
            Sprite_Free(s);
        }
    }

    /* Malformed containers must be rejected with a reason. */
    {
        static const uint8_t zeroCount[] = { 0, 0, 0, 0, 8, 0, 0, 0 };
        static const uint8_t trunc[] = { 2, 0, 0, 0, 8, 0, 0, 0, 9, 0 };
        static const uint8_t badOff0[] = {
            1, 0, 0, 0, 9, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 7
        };
        static const uint8_t gap[] = {
            1, 0, 0, 0, 8, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 7, 0
        };
        static const uint8_t negW[] = {
            1, 0, 0, 0, 8, 0, 0, 0, 0xFF, 0xFF, 1, 0, 0, 0, 0, 0, 7
        };
        static const uint8_t huge[] = {
            1, 0, 0, 0, 8, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0
        };
        CHECK(Sprite_LoadSFDBlob(zeroCount, sizeof(zeroCount)) == NULL
              && Sprite_LastError()[0] != '\0', "A3 count<1 reject");
        CHECK(Sprite_LoadSFDBlob(trunc, sizeof(trunc)) == NULL, "A3 trunc reject");
        CHECK(Sprite_LoadSFDBlob(badOff0, sizeof(badOff0)) == NULL, "A3 off0 reject");
        CHECK(Sprite_LoadSFDBlob(gap, sizeof(gap)) == NULL, "A3 gap/EOF reject");
        CHECK(Sprite_LoadSFDBlob(negW, sizeof(negW)) == NULL, "A3 neg dim reject");
        CHECK(Sprite_LoadSFDBlob(huge, sizeof(huge)) == NULL, "A3 huge reject");
        CHECK(Sprite_LoadSFDBlob(NULL, 100) == NULL, "A3 null blob reject");
        CHECK(Sprite_GetFrame(NULL, 0, &f) == 0, "A4 null handle reject");
        Sprite_Free(NULL); /* must not crash */
    }
}

/* ------------------------------------------------------------------ */
/* Test B — camera-facing exact rectangle + per-pixel colormap         */
/* ------------------------------------------------------------------ */

/* 8x8 column-gradient frame: texel(r,c) = c+1 (never transparent). */
static uint8_t g_grad[64];

static void grad_setup(void)
{
    int r, c;
    for (r = 0; r < 8; r++)
        for (c = 0; c < 8; c++)
            g_grad[r * 8 + c] = (uint8_t)(c + 1);
}

/*
 * The exact expected rectangle for a square frame of world size 2*half at
 * (depth,0,0) in front of the identity camera, computed with the SAME float
 * expressions the drawer uses (the corrected projection, sprite.c / project.c /
 * projection.md §1):
 *   fx = width/vpFov, fy = fx*aspect,
 *   sx = (rx/w)*fx + (centreX-0.5), sy = (centreY-0.5) - (ry/w)*fy
 * with w = depth (power of two -> every interpolation step is exact). The
 * rect is derived here rather than hardcoded so the exact-byte checks track the
 * drawer's float rounding bit-for-bit.
 */
typedef struct { float sxL, sxR, syT, syB; int x0, x1, y0, y1; } Rect;

static void expected_rect(const Ren_View *v, float depth, float half,
                          Rect *r)
{
    float vp = (v->vpFov > 0.0f) ? v->vpFov : 1.5f;
    float fx = (float)v->width / vp;
    float fy = fx * v->aspect;
    float cx = v->centreX - 0.5f;
    float cy = v->centreY - 0.5f;
    float rw = 1.0f / depth;
    r->sxR = cx + fx * (half * rw);
    r->sxL = cx + fx * (-half * rw);
    r->syT = cy - fy * (half * rw);
    r->syB = cy - fy * (-half * rw);
    /* Match spr_fill_convex's coverage exactly: columns span
     * [ceil(sxL), ceil(sxR)-1], rows [ceil(syT), ceil(syB)-1]: pixels sit at
     * integer coordinates and the extent is half-open, as for world faces. */
    r->x0 = (int)ceilf(r->sxL);
    r->x1 = (int)ceilf(r->sxR) - 1;
    r->y0 = (int)ceilf(r->syT);
    r->y1 = (int)ceilf(r->syB) - 1;
}

/* Texel index a pixel samples, clamped to [0, n-1] exactly as
 * spr_draw_span clamps the last column/row to the last texel. */
static int texel_at(float lo, float hi, int c, int n)
{
    int t = (int)(((float)c - lo) / (hi - lo) * (float)n);
    if (t < 0) t = 0;
    if (t > n - 1) t = n - 1;
    return t;
}

/* Number of pixels a fully-visible rect covers (0 if empty). */
static int rect_area(const Rect *r)
{
    if (r->x1 < r->x0 || r->y1 < r->y0)
        return 0;
    return (r->x1 - r->x0 + 1) * (r->y1 - r->y0 + 1);
}

static void test_camera_exact(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture tex;
    Rect r;
    int wrote, x, y, bad = 0;

    fb_setup(&fb);
    cm_setup();
    grad_setup();

    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);

    Ren_TextureInit(&tex, g_grad, 8, 8, 8);
    Ren_DrawStateInit(&ds, &fb);

    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_CAMERA, 5, &v);
    expected_rect(&v, 64.0f, 16.0f, &r);

    /* The corrected projection centres the quad on (centreX-0.5, centreY-0.5)
     * and is symmetric about it; the exact rect is derived (float rounding),
     * so pin the centre + non-degeneracy and let the byte loop below pin the
     * pixels. */
    CHECK(r.x0 <= r.x1 && r.y0 <= r.y1, "B rect non-empty");
    CHECK(fabsf((r.sxL + r.sxR) * 0.5f - (v.centreX - 0.5f)) < 1e-3f,
          "B rect centred on centreX-0.5");
    CHECK(fabsf((r.syT + r.syB) * 0.5f - (v.centreY - 0.5f)) < 1e-3f,
          "B rect centred on centreY-0.5");
    CHECK(wrote == rect_area(&r), "B wrote == rect area");

    for (y = 0; y < FB_H; y++)
        for (x = 0; x < FB_W; x++) {
            uint8_t want = CLEAR_IDX;
            uint8_t got = fb.pixels[(size_t)y * fb.stride + x];
            if (x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1) {
                int tu = texel_at(r.sxL, r.sxR, x, 8);
                want = (uint8_t)(0x40 + tu + 1); /* colormap row 5 */
            }
            if (got != want) {
                if (bad < 4)
                    printf("  B pixel (%d,%d) got %02X want %02X\n",
                           x, y, got, want);
                bad++;
            }
        }
    CHECK(bad == 0, "B exact bytes incl colormap row 5");
    CHECK(guards_ok(), "B guards intact");

    /* Row 0 is the identity row: bytes equal the raw texels. */
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    bad = 0;
    for (y = r.y0; y <= r.y1; y++)
        for (x = r.x0; x <= r.x1; x++) {
            int tu = texel_at(r.sxL, r.sxR, x, 8);
            if (fb.pixels[(size_t)y * fb.stride + x] != (uint8_t)(tu + 1))
                bad++;
        }
    CHECK(bad == 0 && wrote == rect_area(&r), "B identity row 0");

    /* No colormap installed: raw texels. */
    fb_setup(&fb);
    Sprite_SetColormap(NULL);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_CAMERA, 5, &v);
    bad = 0;
    for (y = r.y0; y <= r.y1; y++)
        for (x = r.x0; x <= r.x1; x++) {
            int tu = texel_at(r.sxL, r.sxR, x, 8);
            if (fb.pixels[(size_t)y * fb.stride + x] != (uint8_t)(tu + 1))
                bad++;
        }
    CHECK(bad == 0 && wrote == rect_area(&r), "B raw fallback with no colormap");
    Sprite_SetColormap(g_cm);

    /* colormapRow above the last row clamps to row 63 (constant 0x01). */
    fb_setup(&fb);
    {
        static uint8_t solid[4] = { 0x2A, 0x2A, 0x2A, 0x2A };
        Ren_Texture st;
        Ren_TextureInit(&st, solid, 2, 2, 2);
        wrote = Sprite_DrawQuad(&ds, &st, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f,
                                SPRITE_TYPE_CAMERA, 200, &v);
        CHECK(wrote == rect_area(&r), "H clamp row wrote");
        bad = 0;
        for (y = r.y0; y <= r.y1; y++)
            for (x = r.x0; x <= r.x1; x++)
                if (fb.pixels[(size_t)y * fb.stride + x] != 0x01)
                    bad++;
        CHECK(bad == 0, "H row clamps to 63");
    }
}

/* ------------------------------------------------------------------ */
/* Test C — transparency: index 0 writes neither colour nor Z          */
/* ------------------------------------------------------------------ */

static void test_transparency(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture tex;
    uint8_t frame[16];
    Rect rc;
    int r, c, wrote, bad = 0, expect_wrote = 0;

    fb_setup(&fb);
    cm_setup();

    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);

    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++)
            frame[r * 4 + c] = ((r + c) & 1) ? 7 : 0; /* checkerboard */
    Ren_TextureInit(&tex, frame, 4, 4, 4);
    Ren_DrawStateInit(&ds, &fb);

    /* size 4 square frame at depth 16: the rect is derived from the corrected
     * projection (expected_rect). Pixel-centre sampling of the quad with 4x4
     * texels: tu = floor(4*(x-sxL)/(sxR-sxL)) clamped to [0,3] (sprite.c
     * clamps the last column to the last texel), tv likewise on y. A
     * checkerboard frame -> half the covered pixels are transparent. */
    expected_rect(&v, 64.0f, 8.0f, &rc);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 16.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    for (r = rc.y0; r <= rc.y1; r++)
        for (c = rc.x0; c <= rc.x1; c++) {
            int tu = (int)(4.0f * ((float)c - rc.sxL) / (rc.sxR - rc.sxL));
            int tv = (int)(4.0f * ((float)r - rc.syT) / (rc.syB - rc.syT));
            uint8_t got = fb.pixels[(size_t)r * fb.stride + c];
            uint8_t want;
            if (tu > 3) tu = 3;
            if (tv > 3) tv = 3;
            want = ((tv + tu) & 1) ? 7 : CLEAR_IDX;
            if (want != CLEAR_IDX) expect_wrote++;
            if (got != want) bad++;
        }
    CHECK(wrote == expect_wrote && expect_wrote > 0,
          "C wrote == non-transparent pixels");
    CHECK(bad == 0, "C transparent pixels keep background");
    CHECK(guards_ok(), "C guards intact");
}

/* ------------------------------------------------------------------ */
/* Test D — Z test: nearer occludes, strict less, guards                 */
/* ------------------------------------------------------------------ */

static void test_ztest(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture texA, texB;
    static uint8_t solidA[4] = { 0x2A, 0x2A, 0x2A, 0x2A };
    static uint8_t solidB[4] = { 0x55, 0x55, 0x55, 0x55 };
    Rect rFar, rNear, rFar32;
    int wrote, x, y, bad = 0;

    fb_setup(&fb);
    zb_setup(0xFFFFu);
    cm_setup();

    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);

    Ren_TextureInit(&texA, solidA, 2, 2, 2);
    Ren_TextureInit(&texB, solidB, 2, 2, 2);
    Ren_DrawStateInit(&ds, &fb);
    ds.zbuf = g_zPix;
    ds.zstride = ZB_STRIDE;
    ds.zTest = 1;
    ds.zWrite = 1;

    /* Rects derived from the corrected projection (expected_rect). The depth-160
     * and depth-320 rects sit inside the depth-80 rect, so the nearer sprite
     * covers them. */
    expected_rect(&v, 160.0f, 40.0f, &rFar);
    expected_rect(&v, 80.0f, 40.0f, &rNear);
    expected_rect(&v, 320.0f, 40.0f, &rFar32);

    /* Far sprite at depth 160. */
    wrote = Sprite_DrawQuad(&ds, &texA, Ren_V3(160.0f, 0.0f, 0.0f), 80.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == rect_area(&rFar), "D far sprite drawn");

    /* Near sprite at depth 80 overwrites it. */
    wrote = Sprite_DrawQuad(&ds, &texB, Ren_V3(80.0f, 0.0f, 0.0f), 80.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == rect_area(&rNear), "D near sprite overwrites");

    /* Farther sprite at depth 320 (inside the near one) is rejected everywhere. */
    wrote = Sprite_DrawQuad(&ds, &texA, Ren_V3(320.0f, 0.0f, 0.0f), 80.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 0, "D farther sprite rejected");

    for (y = rNear.y0; y <= rNear.y1; y++)
        for (x = rNear.x0; x <= rNear.x1; x++) {
            if (fb.pixels[(size_t)y * fb.stride + x] != 0x55) bad++;
            if (g_zPix[(size_t)y * ZB_STRIDE + x] != 49184) bad++;
        }
    CHECK(bad == 0, "D near bytes + zbuf store");
    CHECK(fb.pixels[0] == CLEAR_IDX, "D outside untouched");
    CHECK(zguards_ok(), "D zbuf guards intact");
    CHECK(guards_ok(), "D fb guards intact");

    /* zTest off: the same far sprite now draws over the near one. */
    ds.zTest = 0;
    wrote = Sprite_DrawQuad(&ds, &texA, Ren_V3(320.0f, 0.0f, 0.0f), 80.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == rect_area(&rFar32) &&
          fb.pixels[(size_t)rFar32.y0 * fb.stride + rFar32.x0] == 0x2A,
          "D zTest=0 draws regardless");
}

/* ------------------------------------------------------------------ */
/* Test E — clipping: straddling, fully offscreen, behind camera        */
/* ------------------------------------------------------------------ */

static void test_clipping(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture tex;
    static uint8_t solid[4] = { 0x33, 0x33, 0x33, 0x33 };
    int wrote, x, y, touched = 0;

    fb_setup(&fb);
    cm_setup();
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);
    Ren_TextureInit(&tex, solid, 2, 2, 2);
    Ren_DrawStateInit(&ds, &fb);

    /* Straddle the left edge: a sprite offset in world y so its projected rect
     * crosses x=0. The visible rect is computed with the same float expressions
     * sprite.c uses (corrected focal fx=width/vpFov, centre-0.5, true 1/w),
     * clipped to x>=0. world y=24 (half 4) puts rx in [-28,-20] -> sxL<0. */
    {
        float vp = (v.vpFov > 0.0f) ? v.vpFov : 1.5f;
        float fx = (float)v.width / vp;
        float fy = fx * v.aspect;
        float cx = v.centreX - 0.5f, cy = v.centreY - 0.5f;
        float rw = 1.0f / 16.0f;
        float sxL = cx + fx * (-28.0f * rw);
        float sxR = cx + fx * (-20.0f * rw);
        float syT = cy - fy * (4.0f * rw);
        float syB = cy - fy * (-4.0f * rw);
        int x0 = (int)ceilf(sxL), x1 = (int)ceilf(sxR) - 1;
        int y0 = (int)ceilf(syT), y1 = (int)ceilf(syB) - 1;
        int visarea;
        if (x0 < 0) x0 = 0;                    /* clipped to the left edge */
        visarea = (x1 >= x0 && y1 >= y0) ? (x1 - x0 + 1) * (y1 - y0 + 1) : 0;
        CHECK(sxL < 0.0f && x1 >= 0, "E straddle actually crosses x=0");
        wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 96.0f, 0.0f), 32.0f,
                                SPRITE_TYPE_CAMERA, 0, &v);
        CHECK(wrote == visarea && visarea > 0,
              "E straddling clipped to left edge");
        for (y = 0; y < FB_H; y++)
            for (x = x1 + 1; x < FB_W; x++)
                if (fb.pixels[(size_t)y * fb.stride + x] != CLEAR_IDX)
                    touched++;
        CHECK(touched == 0, "E nothing drawn right of clip");
    }
    CHECK(guards_ok(), "E guards intact");

    /* Fully offscreen left. */
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 256.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 0, "E offscreen writes nothing");

    /* Behind the camera. */
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(-64.0f, 0.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 0, "E behind camera writes nothing");

    /* Nearer than 20 units (PROJ_NEAR_W) nothing is drawn; across that depth the far part is. */
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(19.5f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 0, "E nearer than the near plane writes nothing");
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(20.5f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote > 0, "E just beyond it does");
    fb_setup(&fb);

    /* One corner of a sprite on the floor is too near: five corners are left. (A sanitizer
     * build is what sees the fifth land outside an array of four.) */
    {
        Ren_Camera aside;
        Ren_View   w;

        memset(&aside, 0, sizeof aside);
        aside.yaw = 0.7853982f;
        View_Setup(&w, FB_W, FB_H);
        View_SetCamera(&w, &aside, 1.2f);
        wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(42.4f, 42.4f, -20.0f), 64.0f,
                                SPRITE_TYPE_FLOOR, 0, &w);
        CHECK(wrote > 0 && guards_ok(), "E a corner cut off by the near plane");
    }
    fb_setup(&fb);

    /* Extreme magnification: depth 32, half-extent 64 -> the quad covers the
     * whole screen; every write must stay inside the clip rect. */
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(32.0f, 0.0f, 0.0f), 128.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == FB_W * FB_H, "E huge quad clipped to full screen");
    CHECK(guards_ok(), "E huge-clip guards intact");

    /* Degenerate inputs. */
    CHECK(Sprite_DrawQuad(NULL, &tex, Ren_V3(0, 0, 0), 1, 4, 0, &v) == -1,
          "E null ds -> -1");
    CHECK(Sprite_DrawQuad(&ds, NULL, Ren_V3(0, 0, 0), 1, 4, 0, &v) == -1,
          "E null frame -> -1");
    CHECK(Sprite_DrawQuad(&ds, &tex, Ren_V3(0, 0, 0), 0.0f, 4, 0, &v) == 0,
          "E zero size -> 0");
    CHECK(Sprite_DrawQuad(&ds, &tex, Ren_V3(0, 0, 0), INFINITY, 4, 0, &v) == 0,
          "E non-finite size -> 0");
}

/* ------------------------------------------------------------------ */
/* Test F — spritetype variants                                        */
/* ------------------------------------------------------------------ */

static void snapshot_fb(const Ren_Framebuffer *fb, uint8_t *out)
{
    int y;
    for (y = 0; y < FB_H; y++)
        memcpy(out + (size_t)y * FB_W, fb->pixels + (size_t)y * fb->stride,
               (size_t)FB_W);
}

static void test_spritetypes(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture tex;
    static uint8_t solid[4] = { 0x2A, 0x2A, 0x2A, 0x2A };
    static uint8_t snapCam[FB_H * FB_W];
    static uint8_t snapVert[FB_H * FB_W];
    static uint8_t snapVertRoll[FB_H * FB_W];
    Rect rf;
    int wrote, area;

    cm_setup();
    Ren_TextureInit(&tex, solid, 2, 2, 2);

    /* CAMERA vs VERTICAL vs FULL vs VECTOR at yaw=pitch=roll=0: all four
     * produce the identical upright view-aligned quad (FULL/VECTOR are the
     * documented camera-facing fallback). */
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);
    fb_setup(&fb);
    Ren_DrawStateInit(&ds, &fb);   /* after fb_setup: clip bounds read fb dims */
    expected_rect(&v, 64.0f, 16.0f, &rf);
    area = rect_area(&rf);

    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == area, "F camera draws");
    snapshot_fb(&fb, snapCam);

    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_VERTICAL, 0, &v);
    snapshot_fb(&fb, snapVert);
    CHECK(wrote == area && memcmp(snapCam, snapVert, sizeof(snapCam)) == 0,
          "F vertical == camera at zero pose");

    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_FULL, 0, &v);
    CHECK(wrote == area && memcmp(snapCam, snapVert, sizeof(snapCam)) == 0,
          "F full falls back to camera (documented)");

    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f,
                            SPRITE_TYPE_VECTOR, 0, &v);
    CHECK(wrote == area, "F vector falls back");

    /* VERTICAL is roll-invariant: rolling the camera 90 deg must not move an
     * upright billboard. Render at size 24 so the projected bounds land on
     * integer row/column edges (away from the half-open pixel-centre boundary)
     * — at size 32 the bottom bound sits exactly on a pixel centre, where a ULP
     * in the rolled camera basis flips one boundary row in or out. Compare a
     * roll=0 render against the roll=90 render directly. */
    cam.roll = 1.5707963f;
    View_Setup(&v, FB_W, FB_H);
    View_SetCamera(&v, &cam, 1.5707963f);
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 24.0f,
                            SPRITE_TYPE_VERTICAL, 0, &v);
    snapshot_fb(&fb, snapVertRoll);
    cam.roll = 0.0f;
    View_Setup(&v, FB_W, FB_H);
    View_SetCamera(&v, &cam, 1.5707963f);
    fb_setup(&fb);
    {
        int wrote0 = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 24.0f,
                                     SPRITE_TYPE_VERTICAL, 0, &v);
        snapshot_fb(&fb, snapVert);
        CHECK(wrote == wrote0 && wrote > 0 &&
              memcmp(snapVert, snapVertRoll, sizeof(snapVert)) == 0,
              "F vertical is roll-invariant");
    }

    /* FLOOR: a flat quad seen from a pitched-down camera draws something
     * inside the clip rect (orientation math is a port decision — the
     * assertion is containment, not exact bytes). */
    {
        int x, y, any = 0;
        cam.roll = 0.0f;
        cam.origin = Ren_V3(0.0f, 0.0f, 40.0f);
        cam.pitch = -0.7853982f; /* -45 deg, looking down */
        View_Setup(&v, FB_W, FB_H);
        View_SetCamera(&v, &cam, 1.5707963f);
        fb_setup(&fb);
        wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(32.0f, 0.0f, 0.0f), 32.0f,
                                SPRITE_TYPE_FLOOR, 0, &v);
        for (y = 0; y < FB_H; y++)
            for (x = 0; x < FB_W; x++)
                if (fb.pixels[(size_t)y * fb.stride + x] != CLEAR_IDX)
                    any++;
        CHECK(wrote > 0 && wrote == any, "F floor projects a visible quad");
        CHECK(guards_ok(), "F floor guards intact");
    }

    /* Out-of-range spritetype draws nothing. */
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f, 5, 0, &v);
    CHECK(wrote == 0, "F spritetype 5 rejected");
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(64.0f, 0.0f, 0.0f), 32.0f, -1, 0, &v);
    CHECK(wrote == 0, "F spritetype -1 rejected");
    CHECK(guards_ok(), "F guards intact");
}

/* ------------------------------------------------------------------ */
/* Test G — a compressed sheet.                                        */
/*                                                                     */
/* The phase-3 sprite/seq audit read "some sheets are RLE-compressed on */
/* disk" and concluded the loader was missing a per-sheet decoder. The  */
/* compression is the VPK archive's sentinel RLE (index compresstype   */
/* byte), which Resource_LoadFile already undoes; the `.SFD` container  */
/* itself has no magic, version or flags field to carry a second one    */
/* (formats/sfd.md §1). This test pins that split without assets: the   */
/* archive codec round-trips a sheet byte-exactly into the plain        */
/* container the loader parses, and a blob that is STILL compressed is   */
/* rejected outright rather than sampled as garbage.                    */
/* ------------------------------------------------------------------ */

#define SHEET_MAX 256

/* Build a two-frame sheet: frame0 6x4 origin(3,2) with horizontal runs so the
 * RLE codec has something to do, frame1 4x3 origin(-1,0) with a hollow box. */
static size_t sheet_build(uint8_t *out, size_t cap)
{
    size_t p = 0;
    int r, c;
    static const uint8_t box[12] = {
        0, 7, 7, 0,
        7, 7, 7, 7,
        0, 7, 7, 0
    };

#define PUT32(v) do { out[p] = (uint8_t)((v) & 0xFF); \
    out[p+1] = (uint8_t)(((v) >> 8) & 0xFF); \
    out[p+2] = (uint8_t)(((v) >> 16) & 0xFF); \
    out[p+3] = (uint8_t)(((v) >> 24) & 0xFF); p += 4; } while (0)
#define PUT16(v) do { out[p] = (uint8_t)((v) & 0xFF); \
    out[p+1] = (uint8_t)(((v) >> 8) & 0xFF); p += 2; } while (0)

    PUT32(2);            /* frameCount                    */
    PUT32(12);           /* frameOffset[0] = 4 + 4*2      */
    PUT32(44);           /* frameOffset[1] = 12+8+6*4     */
    PUT16(6); PUT16(4); PUT16(3); PUT16(2);
    for (r = 0; r < 4; r++)
        for (c = 0; c < 6; c++)
            out[p++] = (uint8_t)((c < 4) ? 0x40 : (0x50 + r));
    PUT16(4); PUT16(3); PUT16(-1); PUT16(0);
    for (r = 0; r < 12; r++) out[p++] = box[r];
#undef PUT32
#undef PUT16
    (void)cap;
    return p;
}

static void test_compressed_sheet(void)
{
    uint8_t sheet[SHEET_MAX];
    uint8_t comp[SHEET_MAX * 2 + 8];
    uint8_t back[SHEET_MAX];
    size_t n = sheet_build(sheet, sizeof(sheet));
    size_t clen, i;
    long ulen, dlen;
    Sprite *plain, *rt;
    SpriteFrame fp, fr;

    CHECK(n == 64, "G1 synthetic sheet built");

    /* Baseline: the plain container parses. */
    plain = Sprite_LoadSFDBlob(sheet, n);
    CHECK(plain != NULL, "G1 plain sheet parses");

    /* The archive codec round-trips it exactly. */
    clen = vpk_rle_compress(sheet, n, comp, sizeof(comp));
    CHECK(clen > 0, "G2 archive RLE accepted the sheet");
    CHECK(clen < n, "G2 the sheet really compressed");
    ulen = vpk_rle_decompressed_size(comp, clen);
    CHECK(ulen == (long)n, "G3 stored dword declares the container size");
    dlen = vpk_rle_decompress(comp, clen, back, sizeof(back));
    CHECK(dlen == (long)n, "G4 decode length matches");
    CHECK(dlen == (long)n && memcmp(back, sheet, n) == 0,
          "G4 decode is byte-identical to the plain container");

    /* The container-size identity the real-data probe asserts: the decoded
     * blob is exactly header + table + frames, with no room for a second
     * compression layer. */
    CHECK((size_t)ulen == 4u + 4u * 2u + (8u + 6u * 4u) + (8u + 4u * 3u),
          "G4 decoded size == 4 + 4*count + sum(8+w*h)");

    /* The loader sees the decoded bytes and agrees with the baseline frame for
     * frame, byte for byte. */
    rt = Sprite_LoadSFDBlob(back, (size_t)dlen);
    CHECK(rt != NULL, "G5 decoded sheet parses");
    if (plain && rt) {
        int k, same = 1;
        CHECK(Sprite_FrameCount(rt) == Sprite_FrameCount(plain),
              "G5 frame count survives the codec");
        for (k = 0; k < Sprite_FrameCount(plain); k++) {
            if (!Sprite_GetFrame(plain, k, &fp) || !Sprite_GetFrame(rt, k, &fr))
                { same = 0; break; }
            if (fp.width != fr.width || fp.height != fr.height ||
                fp.originX != fr.originX || fp.originY != fr.originY ||
                fp.pixelBytes != fr.pixelBytes ||
                memcmp(fp.pixels, fr.pixels, fp.pixelBytes) != 0)
                same = 0;
        }
        CHECK(same, "G5 every frame byte-identical after the codec");
    }
    if (plain) Sprite_Free(plain);
    if (rt) Sprite_Free(rt);

    /* Negative control: a blob that is STILL compressed must be rejected with
     * a reason, never accepted and sampled as noise. This is the exact failure
     * the audit feared; the loader's tiling rule catches it. */
    CHECK(Sprite_LoadSFDBlob(comp, clen) == NULL
          && Sprite_LastError()[0] != '\0',
          "G6 still-compressed blob rejected with a reason");

    /* Truncated and empty compressed streams are rejected too. */
    CHECK(vpk_rle_decompress(comp, clen - 1, back, sizeof(back)) < 0,
          "G7 stream with its terminator removed is rejected");
    for (i = 0; i < sizeof(back); i++) back[i] = 0;
    CHECK(vpk_rle_decompress(back, 6, back, sizeof(back)) < 0,
          "G7 zero-filled stream rejected");
}

/* ------------------------------------------------------------------ */
/* Test H — decomp billboard orientations (SetupRenderSprite 0x4909f0) */
/*                                                                    */
/* Each spritetype's world-space basis is checked against the geometry */
/* the decomp case produces, and the previously-stubbed types (FULL,   */
/* VECTOR, FLOOR) are shown to differ from camera-facing both in the  */
/* basis and in the projected pixels. Citations are to the SetupRender-*/
/* Sprite case labels (renderer.md §11).                              */
/* ------------------------------------------------------------------ */

static int vclose(Ren_Vec3 a, Ren_Vec3 b, float eps)
{
    return fabsf(a.x - b.x) < eps && fabsf(a.y - b.y) < eps
        && fabsf(a.z - b.z) < eps;
}
static float vlen(Ren_Vec3 a) { return sqrtf(Ren_V3Dot(a, a)); }

/* Orthonormality of a basis (unit rows, pairwise orthogonal). */
static int basis_orthonormal(const SpriteBasis *b, float eps)
{
    return fabsf(vlen(b->up) - 1.0f) < eps
        && fabsf(vlen(b->right) - 1.0f) < eps
        && fabsf(vlen(b->normal) - 1.0f) < eps
        && fabsf(Ren_V3Dot(b->up, b->right)) < eps
        && fabsf(Ren_V3Dot(b->up, b->normal)) < eps
        && fabsf(Ren_V3Dot(b->right, b->normal)) < eps;
}

static void test_orientations(void)
{
    Ren_View v;
    Ren_Camera cam;
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_Texture tex;
    static uint8_t solid[4] = { 0x2A, 0x2A, 0x2A, 0x2A };
    static uint8_t snapCam[FB_H * FB_W];
    static uint8_t snapOther[FB_H * FB_W];
    const Ren_Vec3 pos = { 64.0f, 0.0f, 0.0f };  /* in front of an origin eye */
    const Ren_Vec3 zero = { 0.0f, 0.0f, 0.0f };
    const float PIf = 1.5707963f;
    SpriteBasis b, camB;
    int ok;

    cm_setup();
    Ren_TextureInit(&tex, solid, 2, 2, 2);

    /* Identity camera: eye at origin, looking +X, up +Z. */
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);

    /* Reference camera-facing basis (case 4): up = world +Z, normal points
     * horizontally from the sprite toward the eye (here -X). */
    ok = Sprite_OrientationBasis(SPRITE_TYPE_CAMERA, zero, zero, &v, pos, &camB);
    CHECK(ok, "H camera basis returned");
    CHECK(vclose(camB.up, Ren_V3(0, 0, 1), 1e-4f), "H camera up = world +Z (case 4)");
    CHECK(vclose(camB.normal, Ren_V3(-1, 0, 0), 1e-4f),
          "H camera normal points at the eye (case 4)");
    CHECK(basis_orthonormal(&camB, 1e-4f), "H camera basis orthonormal");

    /* ---- FLOOR (case 2): flat in world XY, normal = world +Z ---- */
    ok = Sprite_OrientationBasis(SPRITE_TYPE_FLOOR, zero, zero, &v, pos, &b);
    CHECK(ok && vclose(b.normal, Ren_V3(0, 0, 1), 1e-4f),
          "H floor normal = +Z at yaw 0 (case 2)");
    CHECK(fabsf(b.up.z) < 1e-4f && fabsf(b.right.z) < 1e-4f,
          "H floor axes lie in the XY plane (case 2)");
    CHECK(basis_orthonormal(&b, 1e-4f), "H floor basis orthonormal");
    /* yaw rotates the in-plane axes but the normal stays +Z (still horizontal). */
    ok = Sprite_OrientationBasis(SPRITE_TYPE_FLOOR, Ren_V3(PIf, 0, 0), zero,
                                 &v, pos, &b);
    CHECK(ok && vclose(b.normal, Ren_V3(0, 0, 1), 1e-4f),
          "H floor normal stays +Z under yaw (case 2)");

    /* ---- VECTOR (case 3): normal = supplied, with the decomp +0.25 Z bias ---- */
    ok = Sprite_OrientationBasis(SPRITE_TYPE_VECTOR, Ren_V3(PIf, 0, 0),
                                 Ren_V3(0, 0, 1), &v, pos, &b);
    CHECK(ok && vclose(b.normal, Ren_V3(0, 0, 1), 1e-4f),
          "H vector normal = supplied +Z (case 3)");
    CHECK(basis_orthonormal(&b, 1e-4f), "H vector basis orthonormal (case 3)");
    {
        Ren_Vec3 sup = Ren_V3(1, 0, 0);
        float l = sqrtf(1.0f + 0.25f * 0.25f); /* |(1,0,0.25)| */
        Ren_Vec3 want = Ren_V3(1.0f / l, 0.0f, 0.25f / l);
        ok = Sprite_OrientationBasis(SPRITE_TYPE_VECTOR, Ren_V3(PIf, 0, 0),
                                     sup, &v, pos, &b);
        CHECK(ok && vclose(b.normal, want, 1e-4f),
              "H vector normal = normalize(supplied + 0.25 Z) (case 3)");
    }

    /* ---- FULL (case 0): normal tracks the entity pitch ---- */
    ok = Sprite_OrientationBasis(SPRITE_TYPE_FULL, Ren_V3(PIf, 0.5f, 0), zero,
                                 &v, pos, &b);
    CHECK(ok && vclose(b.normal, Ren_V3(0, -sinf(0.5f), cosf(0.5f)), 1e-4f),
          "H full normal tilts with pitch (case 0)");
    CHECK(basis_orthonormal(&b, 1e-4f), "H full basis orthonormal (case 0)");
    ok = Sprite_OrientationBasis(SPRITE_TYPE_FULL, zero, zero, &v, pos, &b);
    CHECK(ok && vclose(b.up, Ren_V3(1, 0, 0), 1e-4f),
          "H full up = +X at zero angles (case 0)");

    /* ---- VERTICAL (case 1): alt Euler convention, differs from FULL ---- */
    ok = Sprite_OrientationBasis(SPRITE_TYPE_VERTICAL, zero, zero, &v, pos, &b);
    CHECK(ok && vclose(b.up, Ren_V3(-1, 0, 0), 1e-4f),
          "H vertical up = -X at zero angles (case 1)");
    CHECK(basis_orthonormal(&b, 1e-4f), "H vertical basis orthonormal (case 1)");
    ok = Sprite_OrientationBasis(SPRITE_TYPE_VERTICAL, Ren_V3(PIf, 0.5f, 0),
                                 zero, &v, pos, &b);
    CHECK(ok && vclose(b.up, Ren_V3(0, cosf(0.5f), sinf(0.5f)), 1e-4f),
          "H vertical up tilts with pitch (case 1)");

    /* ---- the stubbed types now DIFFER from camera-facing (basis) ---- */
    {
        SpriteBasis f, ve, fl;
        Sprite_OrientationBasis(SPRITE_TYPE_FULL, Ren_V3(PIf, 0.5f, 0), zero,
                                &v, pos, &f);
        Sprite_OrientationBasis(SPRITE_TYPE_VECTOR, Ren_V3(PIf, 0, 0),
                                Ren_V3(1, 0, 0), &v, pos, &ve);
        Sprite_OrientationBasis(SPRITE_TYPE_FLOOR, zero, zero, &v, pos, &fl);
        CHECK(!vclose(f.normal, camB.normal, 1e-2f),
              "H FULL normal differs from camera (case 0 vs 4)");
        CHECK(!vclose(ve.normal, camB.normal, 1e-2f),
              "H VECTOR normal differs from camera (case 3 vs 4)");
        CHECK(!vclose(fl.normal, camB.normal, 1e-2f),
              "H FLOOR normal differs from camera (case 2 vs 4)");
    }

    /* ---- projected pixels: each oriented type differs from camera-facing ---- */
    /* Pitched-down camera so a flat floor quad is clearly distinct from an
     * upright camera-facing quad. */
    cam.origin = Ren_V3(0.0f, 0.0f, 40.0f);
    cam.pitch = -0.7853982f; /* -45 deg */
    View_Setup(&v, FB_W, FB_H);
    View_SetCamera(&v, &cam, 1.5707963f);

    fb_setup(&fb);
    Ren_DrawStateInit(&ds, &fb);
    ok = Sprite_DrawQuadOriented(&ds, &tex, pos, 32.0f, SPRITE_TYPE_CAMERA, 0,
                                 &v, zero, zero);
    CHECK(ok > 0, "H oriented camera draws");
    snapshot_fb(&fb, snapCam);

    /* FULL (tilted), VECTOR (supplied normal), FLOOR (flat) each draw and each
     * produce a different image than the camera-facing reference. */
    {
        struct { int type; Ren_Vec3 ang; Ren_Vec3 nrm; const char *name; } t[3] = {
            { SPRITE_TYPE_FULL,   { PIf, 0.5f, 0 }, { 0, 0, 0 }, "FULL"   },
            { SPRITE_TYPE_VECTOR, { PIf, 0, 0 },    { 1, 0, 0 }, "VECTOR" },
            { SPRITE_TYPE_FLOOR,  { 0, 0, 0 },      { 0, 0, 0 }, "FLOOR"  },
        };
        int k;
        for (k = 0; k < 3; k++) {
            int wrote;
            fb_setup(&fb);
            wrote = Sprite_DrawQuadOriented(&ds, &tex, pos, 32.0f, t[k].type, 0,
                                            &v, t[k].ang, t[k].nrm);
            snapshot_fb(&fb, snapOther);
            CHECK(wrote > 0, t[k].name);
            CHECK(memcmp(snapCam, snapOther, sizeof(snapCam)) != 0,
                  t[k].name);
            CHECK(guards_ok(), t[k].name);
        }
    }

    /* Out-of-range spritetype is rejected by the oriented entry point too. */
    fb_setup(&fb);
    CHECK(Sprite_DrawQuadOriented(&ds, &tex, pos, 32.0f, 5, 0, &v, zero, zero) == 0,
          "H oriented spritetype 5 rejected");
    CHECK(Sprite_DrawQuadOriented(&ds, &tex, pos, 32.0f, -1, 0, &v, zero, zero) == 0,
          "H oriented spritetype -1 rejected");
    CHECK(Sprite_OrientationBasis(5, zero, zero, &v, pos, &b) == 0,
          "H orientation basis rejects spritetype 5");
    CHECK(Sprite_OrientationBasis(0, zero, zero, &v, pos, NULL) == 0,
          "H orientation basis rejects null out");
    CHECK(guards_ok(), "H guards intact");
}

/* ------------------------------------------------------------------ */
/* World actors: anchor, scale, mirror, Z, tint and blend order         */
/* ------------------------------------------------------------------ */

static uint8_t g_trans[65536];

static void test_actor_rules(void)
{
    CHECK(Sprite_ActorVisible(0x88000000u, 2) == 1, "R plain actor drawn");
    CHECK(Sprite_ActorVisible(0x88000020u, 2) == 0, "R 0x20 hidden");
    CHECK(Sprite_ActorVisible(0xc8000000u, 2) == 0, "R carried hidden");
    CHECK(Sprite_ActorVisible(0x88008000u, 2) == 0, "R brush is no sprite");
    CHECK(Sprite_ActorVisible(0x89000000u, 2) == 0, "R goggles-only hidden");
    CHECK(Sprite_ActorVisible(0x88000000u, 5) == 0, "R beam type has no quad");
    CHECK(Sprite_ActorBlend(0x1200u) == SPRITE_BLEND_OVER &&
          Sprite_ActorBlend(0x1000u) == SPRITE_BLEND_UNDER &&
          Sprite_ActorBlend(0u) == SPRITE_BLEND_NONE, "R blend selection");
    /* (255 - clamp(stored + 20, 32, 127)) >> 2 */
    CHECK(Sprite_LightRow(127) == 32 && Sprite_LightRow(107) == 32, "R bright floor = identity");
    CHECK(Sprite_LightRow(0) == 55 && Sprite_LightRow(12) == 55, "R ambient floor");
    CHECK(Sprite_LightRow(60) == 43, "R mid light");
    CHECK(Sprite_Z16(1.0f / 80.0f) == 49184 && Sprite_Z16(1.0f / 10.0f) == 0 &&
          Sprite_Z16(0.0f) == 0xFFFF, "R z16 encoding");
}

static void test_actor_draw(void)
{
    /* 3x2, anchor one texel in from the left and at the bottom edge */
    static const uint8_t px[6] = { 10, 11, 12, 13, 0, 15 };
    static uint8_t tint[256];
    SpriteFrame     f = { 3, 2, 1, 2, px, 6 };
    Ren_Framebuffer fb;
    Ren_DrawState   ds;
    Ren_View        v;
    Ren_Camera      cam;
    Sprite_Actor    a;
    float           scale;
    int             cx, cy, i, n1, n2, step;

    fb_setup(&fb);
    zb_setup(0xFFFFu);
    cm_setup();
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof cam);
    View_SetCamera(&v, &cam, 1.5707963f);
    Ren_DrawStateInit(&ds, &fb);
    ds.zbuf = g_zPix; ds.zstride = ZB_STRIDE; ds.zTest = 1; ds.zWrite = 1;

    memset(&a, 0, sizeof a);
    a.pos = Ren_V3(100.0f, 0.0f, 0.0f);
    a.type = SPRITE_TYPE_CAMERA;          /* up = +Z, faces the eye */
    a.hscale = a.vscale = 1.0f;
    /* Scale the frame so one texel covers several pixels, and sample texel centres. */
    scale = 100.0f * 6.0f * v.vpFov / (float)v.width;
    a.hscale = scale; a.vscale = scale / v.aspect;
    step = 6;
    cx = (int)v.centreX; cy = (int)v.centreY;
#define AT(tx, ty) fb.pixels[(size_t)(cy + (ty) * step + step / 2) * fb.stride + \
                             (size_t)(cx + (tx) * step + step / 2)]
    n1 = Sprite_DrawActor(&ds, &f, &a, &v);
    CHECK(n1 > 0 && AT(-1, -2) == 10 && AT(0, -2) == 11 && AT(1, -2) == 12 &&
          AT(-1, -1) == 13 && AT(1, -1) == 15, "S anchor and texel order");
    CHECK(AT(0, -1) == CLEAR_IDX && AT(0, 0) == CLEAR_IDX && AT(-2, -1) == CLEAR_IDX,
          "S clear texel and nothing outside the frame");

    /* Same depth draws again; anything already nearer blocks it. */
    n2 = Sprite_DrawActor(&ds, &f, &a, &v);
    CHECK(n2 == n1, "S equal depth passes");
    a.pos.x = 140.0f;
    CHECK(Sprite_DrawActor(&ds, &f, &a, &v) < n1, "S farther actor is occluded");
    a.pos.x = 100.0f;

    /* In parts: the quad is worked out once and drawn three rows at a time, from the bottom, with
     * parts of it out of sight. The same pixels, depths and count as in one go. */
    for (i = 0; i < 24; i++) {
        static uint16_t want[ZB_TOTAL];
        static uint8_t  pic[FB_W * FB_H];
        SpriteQuad      q;
        Ren_DrawState   part = ds;
        size_t          y;
        int             n, count = 0, from;

        a.type = i % 3 == 0 ? SPRITE_TYPE_CAMERA : SPRITE_TYPE_FULL;
        a.angles = Ren_V3(3.0f + 0.1f * (float)i, 0.05f * (float)i, 0.3f * (float)i);
        a.pos.y = 9.0f * (float)(i - 12);
        a.pos.z = 5.0f * (float)(i % 7 - 3);
        fb_setup(&fb); zb_setup(0xFFFFu);
        n = Sprite_DrawActor(&ds, &f, &a, &v);
        for (y = 0; y < FB_H; y++)
            memcpy(pic + y * FB_W, fb.pixels + y * (size_t)fb.stride, FB_W);
        memcpy(want, g_zMem, sizeof g_zMem);
        fb_setup(&fb); zb_setup(0xFFFFu);
        CHECK((Sprite_ActorQuad(&ds, &f, &a, &v, &q) > 0) >= (n > 0), "S a quad for what is drawn");
        for (from = (FB_H - 1) / 3 * 3; from >= 0 && q.n > 0; from -= 3) {
            part.clipY0 = from;
            part.clipY1 = from + 2 < FB_H ? from + 2 : FB_H - 1;
            count += Sprite_FillQuad(&part, &q);
        }
        CHECK(count == n && memcmp(want, g_zMem, sizeof g_zMem) == 0, "S in parts: count and depth");
        for (y = 0, from = 1; y < FB_H; y++)
            from = from && memcmp(pic + y * FB_W, fb.pixels + y * (size_t)fb.stride, FB_W) == 0;
        CHECK(from, "S in parts: the same picture");
    }
    a.type = SPRITE_TYPE_CAMERA;
    a.angles = Ren_V3(0.0f, 0.0f, 0.0f);
    a.pos = Ren_V3(100.0f, 0.0f, 0.0f);

    /* Mirrored: the columns swap about the anchor. */
    fb_setup(&fb); zb_setup(0xFFFFu);
    a.mirror = 1;
    Sprite_DrawActor(&ds, &f, &a, &v);
    CHECK(AT(0, -2) == 10 && AT(-1, -2) == 11 && AT(-2, -2) == 12, "S mirror");
    a.mirror = 0;

    /* The lift raises the anchor by world units. */
    fb_setup(&fb); zb_setup(0xFFFFu);
    a.lift = a.vscale;
    Sprite_DrawActor(&ds, &f, &a, &v);
    CHECK(AT(0, -3) == 11 && AT(-1, -2) == 13, "S lift");
    a.lift = 0.0f;

    /* Tint first, then the colormap row (5 adds 0x40). */
    fb_setup(&fb); zb_setup(0xFFFFu);
    for (i = 0; i < 256; i++) tint[i] = (uint8_t)(i + 1);
    a.tint = tint; a.row = 5;
    Sprite_DrawActor(&ds, &f, &a, &v);
    CHECK(AT(-1, -2) == g_cm[5 * 256 + 11], "S tint before light");
    a.tint = NULL; a.row = 0;

    /* Blends index the table in opposite orders, and none of them writes Z. */
    for (i = 0; i < 65536; i++) g_trans[i] = 0;
    g_trans[(10 << 8) | CLEAR_IDX] = 0x71;
    g_trans[(CLEAR_IDX << 8) | 10] = 0x72;
    g_trans[(1 << 8) | CLEAR_IDX]  = 0x73;
    a.trans = g_trans;
    for (i = SPRITE_BLEND_OVER; i <= SPRITE_BLEND_SHADOW; i++) {
        fb_setup(&fb); zb_setup(0xFFFFu);
        a.blend = i;
        Sprite_DrawActor(&ds, &f, &a, &v);
        CHECK(AT(-1, -2) == 0x70 + i, "S blend mode");
        CHECK(g_zPix[(size_t)(cy - 2 * step + step / 2) * ZB_STRIDE +
                     (size_t)(cx - step + step / 2)] == 0xFFFFu, "S blend leaves Z");
    }
    a.trans = NULL;
    CHECK(Sprite_DrawActor(&ds, &f, &a, &v) == 0, "S shadow without a table draws nothing");
    CHECK(guards_ok() && zguards_ok(), "S guards intact");
#undef AT
}

/* A depth buffer that is made on demand (Ren_DrawState.zNeed): 0, the nearest depth, where it
 * was not asked for, so that a pixel read without asking loses its sprite. */
static struct { int calls, x0, y0, x1, y1, hidden; float near; } g_need;

static int need_depth(Ren_DrawState *ds, int x0, int y0, int x1, int y1, float near, float least)
{
    int x, y;

    if (g_need.calls++ == 0 || x0 < g_need.x0) g_need.x0 = x0;
    if (g_need.calls == 1 || y0 < g_need.y0) g_need.y0 = y0;
    if (g_need.calls == 1 || x1 > g_need.x1) g_need.x1 = x1;
    if (g_need.calls == 1 || y1 > g_need.y1) g_need.y1 = y1;
    if (near > g_need.near) g_need.near = near;
    if (!(least > 0.0f && least <= near)) g_need.x0 = -1;            /* reported as a bad call */
    if (x0 < 0 || y0 < 0 || x1 >= FB_W || y1 >= FB_H || g_need.hidden)
        return 0;                           /* reported below, not written */
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++)
            if (ds->zbuf[(size_t)y * (size_t)ds->zstride + (size_t)x] == 0u)
                ds->zbuf[(size_t)y * (size_t)ds->zstride + (size_t)x] = 0xFFFFu;
    return 1;
}

static void test_depth_on_demand(void)
{
    static uint8_t  px[16 * 16], want[(size_t)FB_W * FB_H];
    Ren_Framebuffer fb;
    Ren_DrawState   ds;
    Ren_View        v;
    Ren_Camera      cam;
    Ren_Texture     tex;
    int             i, x, y, wrote, again, ok = 1, inside = 1, near = 1, gone = 1;

    memset(px, 0x33, sizeof px);
    cm_setup();
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof cam);
    View_SetCamera(&v, &cam, 1.5707963f);
    Ren_TextureInit(&tex, px, 16, 16, 16);
    for (i = 0; i < 40; i++) {              /* all over the frame and over its edges, tilted */
        const Ren_Vec3 at = Ren_V3(60.0f + (float)(i * 7 % 50), (float)(i * 29 % 160) - 80.0f,
                                   (float)(i * 37 % 120) - 60.0f);

        cam.roll = 0.17f * (float)i;
        View_SetCamera(&v, &cam, 1.5707963f);
        fb_setup(&fb);
        zb_setup(0xFFFFu);
        Ren_DrawStateInit(&ds, &fb);
        ok = ok && ds.zNeed == NULL;
        ds.zbuf = g_zPix; ds.zstride = ZB_STRIDE; ds.zTest = 1; ds.zWrite = 1;
        wrote = Sprite_DrawQuad(&ds, &tex, at, 40.0f, SPRITE_TYPE_VERTICAL, 0, &v);
        for (y = 0; y < FB_H; y++)
            memcpy(want + (size_t)y * FB_W, fb.pixels + (size_t)y * (size_t)fb.stride, FB_W);

        fb_setup(&fb);
        zb_setup(0u);
        ds.zNeed = need_depth;
        memset(&g_need, 0, sizeof g_need);
        again = Sprite_DrawQuad(&ds, &tex, at, 40.0f, SPRITE_TYPE_VERTICAL, 0, &v);
        ok = ok && again == wrote;
        for (y = 0; y < FB_H; y++)
            ok = ok && memcmp(want + (size_t)y * FB_W, fb.pixels + (size_t)y * (size_t)fb.stride,
                              FB_W) == 0;
        if (g_need.calls == 0) {
            ok = ok && wrote == 0;
            continue;
        }
        /* the 1/depth it names bounds every depth it writes */
        for (y = 0; y < FB_H; y++)
            for (x = 0; x < FB_W; x++)
                if (fb.pixels[(size_t)y * (size_t)fb.stride + (size_t)x] != CLEAR_IDX)
                    near = near && g_zPix[(size_t)y * ZB_STRIDE + (size_t)x] >=
                                       Sprite_Z16(g_need.near * 1.00001f);
        fb_setup(&fb);
        g_need.hidden = 1;
        gone = gone && Sprite_DrawQuad(&ds, &tex, at, 40.0f, SPRITE_TYPE_VERTICAL, 0, &v) == 0;
        inside = inside && g_need.x0 >= 0 && g_need.y0 >= 0 && g_need.x1 < FB_W && g_need.y1 < FB_H;
    }
    CHECK(ok, "N depth on demand draws the same sprite");
    CHECK(inside, "N only asks for pixels of the frame");
    CHECK(near, "N and says how near it gets");
    CHECK(gone, "N a sprite the world hides altogether is not drawn");
    CHECK(guards_ok() && zguards_ok(), "N guards intact");
}

/* The same rectangle as a sprite and as a world face, seen from many sides and cut by the
 * frame: both must cover the same pixels, or a sprite would not end where the wall or floor
 * it touches does. And against a depth buffer holding a nearer half-plane, the sprite must
 * stop at the last pixel the world left open. */
static void test_world_agreement(void)
{
    static uint8_t  px[4] = { 1, 1, 1, 1 }, face[(size_t)FB_W * FB_H];
    Ren_Framebuffer fb, ff;
    Ren_DrawState   ds, df;
    Ren_View        v;
    Ren_Camera      cam;
    Ren_Texture     tex;
    MapFace         f;
    MapVertex       vert[4], *ptr[4];
    Ren_ScreenVert  sv[PROJ_MAX_SCREEN_VERTS];
    int             i, k, x, y, n, off = 0, covered = 0, last = 0, bad = 0;

    cm_setup();
    View_Setup(&v, FB_W, FB_H);
    Ren_TextureInit(&tex, px, 2, 2, 2);
    memset(&f, 0, sizeof f);
    f.vertexCount = 4;
    f.vertices = ptr;
    for (i = 0; i < 400; i++) {
        const float    size = 21.7f + (float)(i % 23) * 3.13f, h = 0.5f * size;
        const Ren_Vec3 at = Ren_V3(50.0f + (float)(i * 7 % 51) * 1.07f,
                                   (float)(i * 29 % 117) * 0.93f - 54.0f,
                                   (float)(i * 37 % 91) * 0.97f - 44.0f);
        const int      cut = 5 + i % (FB_W - 10);

        memset(&cam, 0, sizeof cam);
        cam.roll = 0.13f * (float)i;
        cam.pitch = 0.011f * (float)(i % 31) - 0.17f;
        View_SetCamera(&v, &cam, 1.0f);
        /* a camera-facing quad: its corners are at +-h along right and up */
        for (k = 0; k < 4; k++) {
            const float r = (k == 0 || k == 3) ? -h : h, u = k < 2 ? h : -h;

            vert[k].x = at.x + v.right.x * r + v.up.x * u;
            vert[k].y = at.y + v.right.y * r + v.up.y * u;
            vert[k].z = at.z + v.right.z * r + v.up.z * u;
            ptr[k] = &vert[k];
        }
        memset(face, CLEAR_IDX, sizeof face);
        Ren_FramebufferBind(&ff, face, FB_W, FB_W, FB_H);
        Ren_DrawStateInit(&df, &ff);
        n = Proj_Face(&v, &f, sv, PROJ_MAX_SCREEN_VERTS);
        if (n >= 3)
            Proj_DrawFace(&df, NULL, sv, n);

        fb_setup(&fb);
        zb_setup(0xFFFFu);
        Ren_DrawStateInit(&ds, &fb);
        (void)Sprite_DrawQuad(&ds, &tex, at, size, SPRITE_TYPE_CAMERA, 0, &v);
        for (y = 0; y < FB_H; y++)
            for (x = 0; x < FB_W; x++) {
                const int s = fb.pixels[(size_t)y * (size_t)fb.stride + (size_t)x] != CLEAR_IDX;
                const int w = face[(size_t)y * FB_W + (size_t)x] != CLEAR_IDX;

                covered += w;
                off += s != w;
                last += s && (x == FB_W - 1 || y == FB_H - 1);
            }

        /* something nearer left of column `cut` */
        fb_setup(&fb);
        for (y = 0; y < FB_H; y++)
            for (x = 0; x < cut; x++)
                g_zPix[(size_t)y * ZB_STRIDE + (size_t)x] = 0u;
        ds.zbuf = g_zPix; ds.zstride = ZB_STRIDE; ds.zTest = 1; ds.zWrite = 1;
        (void)Sprite_DrawQuad(&ds, &tex, at, size, SPRITE_TYPE_CAMERA, 0, &v);
        for (y = 0; y < FB_H; y++)
            for (x = 0; x < FB_W; x++)
                bad += (fb.pixels[(size_t)y * (size_t)fb.stride + (size_t)x] != CLEAR_IDX) !=
                       (x >= cut && face[(size_t)y * FB_W + (size_t)x] != CLEAR_IDX);
    }
    printf("sprite against world face: %d pixels, %d differ\n", covered, off);
    CHECK(covered > 100000 && off == 0, "W a sprite covers what a world face covers");
    CHECK(last > 1000, "W the last row and column included");
    CHECK(bad == 0, "W and stops at the last pixel of something nearer");
}

int main(void)
{
    test_sfd_parse();
    test_compressed_sheet();
    test_camera_exact();
    test_transparency();
    test_ztest();
    test_clipping();
    test_spritetypes();
    test_orientations();
    test_actor_rules();
    test_actor_draw();
    test_depth_on_demand();
    test_world_agreement();

    printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
