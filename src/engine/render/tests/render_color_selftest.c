/*
 * render_color_selftest.c — unit tests for the deterministic particle colour / software
 * box-fill half (particle_color.h): the FUN_0048cfc0 colour-kind classification, the
 * deterministic palette-index resolver, the FUN_00482920 palette->RGB format, the
 * FUN_0048d230 software box geometry, and the opaque box fill through Ren_DrawSolidSpan.
 *
 * Pure unit test: links particle_color.c + particle.c + span.c against the test only (no
 * PAL, no fb.c — the Ren_Framebuffer struct is filled directly). Every assertion is
 * pinned to the decomp cited in particle_color.h; nothing asserts an invented colour.
 *
 *   make colorcheck   build and run (no arguments, no assets, headless)
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <string.h>

#include "particle_color.h"
#include "particle.h"

static int failures;
static int checks;

#define CHECK(cond, name) \
    do { \
        checks++; \
        if (!(cond)) { failures++; printf("FAIL: %s\n", (name)); } \
    } while (0)

static int nearly(float a, float b)
{
    float d = a - b;
    if (d < 0.0f) d = -d;
    return d < 1e-4f;
}

/* A hand-built view (no view.c linked). width 640 / height 480 -> centreX 320, centreY
 * 240; vpFov 1.5, aspect 1.0 so fx = fy = 640/1.5 = 426.6667. Basis forward=+X, right=+Y,
 * up=+Z (orthonormal; the projection only uses dot products). */
static void make_view(Ren_View *v)
{
    v->width = 640; v->height = 480;
    v->centreX = 320.0f; v->centreY = 240.0f;
    v->xScale = 320.0f; v->yScale = 240.0f;
    v->aspect = 1.0f;
    v->vpFov = 1.5f;
    v->origin = Ren_V3(0.0f, 0.0f, 0.0f);
    v->forward = Ren_V3(1.0f, 0.0f, 0.0f);
    v->right   = Ren_V3(0.0f, 1.0f, 0.0f);
    v->up      = Ren_V3(0.0f, 0.0f, 1.0f);
}

/* ------------------------------------------------------------------ */
/* Colour kind classification (FUN_0048cfc0 switch)                    */
/* ------------------------------------------------------------------ */

/* The 25 deterministic (DEFAULT) effect bytes: index = sprite byte. */
static const int DET_BYTES[] = {
    0x00,0x02,0x03,0x05,0x0a,0x0b,0x0c,0x0e,0x12,0x13,
    0x14,0x15,0x16,0x18,0x1a,0x1c,0x1d,0x1f,0x20,0x22,
    0x23,0x2b,0x2d,0x2f,0x30
};
/* The 24 RNG bytes (23 full/4-bit + the 4-bit set), excluding the conditional 0x27. */
static const int RNG4_BYTES[] = { 0x0d,0x0f,0x11,0x1b,0x1e,0x21,0x29,0x2a,0x2c };
static const int RNGFULL_BYTES[] = {
    0x01,0x04,0x06,0x07,0x08,0x09,0x10,0x17,0x19,0x24,
    0x25,0x26,0x28,0x2e,0x31
};

static void test_color_kind(void)
{
    size_t i;
    int nDet = 0, nRng = 0;

    for (i = 0; i < sizeof DET_BYTES / sizeof DET_BYTES[0]; i++) {
        CHECK(Ren_ParticleColorKind(DET_BYTES[i]) == REN_PARTICLE_COLOR_INDEX,
              "colour kind: deterministic byte -> INDEX");
        CHECK(Ren_ParticleColorIsPinned(DET_BYTES[i]) == 1,
              "colour kind: deterministic byte is pinned");
        nDet++;
    }
    for (i = 0; i < sizeof RNG4_BYTES / sizeof RNG4_BYTES[0]; i++) {
        CHECK(Ren_ParticleColorKind(RNG4_BYTES[i]) == REN_PARTICLE_COLOR_RNG4,
              "colour kind: 4-bit RNG byte -> RNG4");
        CHECK(Ren_ParticleColorIsPinned(RNG4_BYTES[i]) == 0,
              "colour kind: RNG byte not pinned");
        nRng++;
    }
    for (i = 0; i < sizeof RNGFULL_BYTES / sizeof RNGFULL_BYTES[0]; i++) {
        CHECK(Ren_ParticleColorKind(RNGFULL_BYTES[i]) == REN_PARTICLE_COLOR_RNGFULL,
              "colour kind: full RNG byte -> RNGFULL");
        nRng++;
    }
    /* 0x27 is its own conditional kind. */
    CHECK(Ren_ParticleColorKind(0x27) == REN_PARTICLE_COLOR_RNGCOND, "colour kind 0x27 -> RNGCOND");
    CHECK(Ren_ParticleColorIsPinned(0x27) == 0, "colour kind 0x27 not pinned");

    /* The three groups partition 0..0x31 exactly: 25 + 24 + 1 = 50. */
    CHECK(nDet == 25, "colour kind: 25 deterministic bytes");
    CHECK(nRng == 24, "colour kind: 24 RNG bytes");

    /* Bytes above the dispatcher range fall to the DEFAULT arm -> deterministic. */
    CHECK(Ren_ParticleColorKind(0x32) == REN_PARTICLE_COLOR_INDEX, "colour kind 0x32 -> INDEX");
    CHECK(Ren_ParticleColorKind(0xff) == REN_PARTICLE_COLOR_INDEX, "colour kind 0xff -> INDEX");
    /* The switch masks to a byte: 0x100 == 0x00. */
    CHECK(Ren_ParticleColorKind(0x100) == REN_PARTICLE_COLOR_INDEX, "colour kind masks to byte");
}

static void test_color_index(void)
{
    size_t i;
    int idx;

    /* Deterministic bytes resolve the index to the sprite byte (masked). */
    for (i = 0; i < sizeof DET_BYTES / sizeof DET_BYTES[0]; i++) {
        idx = -999;
        CHECK(Ren_ParticleColorIndex(DET_BYTES[i], 0x5a, &idx) == 1 && idx == 0x5a,
              "colour index: deterministic -> sprite byte");
    }
    /* Sprite byte is masked to 0..255. */
    idx = -1;
    CHECK(Ren_ParticleColorIndex(0x00, 0x1ff, &idx) == 1 && idx == 0xff,
          "colour index: sprite masked to byte");
    CHECK(Ren_ParticleColorIndex(0x00, -1, &idx) == 1 && idx == 0xff,
          "colour index: negative sprite masked to 0xff");

    /* RNG bytes are a seam: return 0, leave *index untouched. */
    idx = 0x77;
    CHECK(Ren_ParticleColorIndex(0x0d, 0x5a, &idx) == 0 && idx == 0x77,
          "colour index: RNG4 byte -> seam, index untouched");
    idx = 0x77;
    CHECK(Ren_ParticleColorIndex(0x17, 0x5a, &idx) == 0 && idx == 0x77,
          "colour index: RNGFULL byte -> seam, index untouched");
    idx = 0x77;
    CHECK(Ren_ParticleColorIndex(0x27, 0x5a, &idx) == 0 && idx == 0x77,
          "colour index: RNGCOND byte -> seam, index untouched");

    /* NULL out is an error. */
    CHECK(Ren_ParticleColorIndex(0x00, 0x5a, NULL) < 0, "colour index: NULL out -> error");
}

/* ------------------------------------------------------------------ */
/* Palette -> RGB (FUN_00482920 format)                                */
/* ------------------------------------------------------------------ */
static uint8_t g_remap[768];
static uint8_t g_rgb[256];

static void test_palette_rgb(void)
{
    Ren_ParticlePalette pal;
    uint8_t r, g, b;
    int i;

    /* A synthetic two-level palette: index 5 -> remap bytes 10,20,30 -> rgb values. */
    for (i = 0; i < 768; i++) g_remap[i] = 0;
    for (i = 0; i < 256; i++) g_rgb[i] = (uint8_t)(i ^ 0x5c);   /* deterministic fill */
    g_remap[3 * 5 + 0] = 10;
    g_remap[3 * 5 + 1] = 20;
    g_remap[3 * 5 + 2] = 30;
    g_rgb[10] = 0xAA; g_rgb[20] = 0xBB; g_rgb[30] = 0xCC;

    pal.remap = g_remap; pal.rgb = g_rgb; pal.active = 1;
    r = g = b = 0;
    Ren_ParticlePaletteRGB(&pal, 5, &r, &g, &b);
    CHECK(r == 0xAA && g == 0xBB && b == 0xCC, "palette: two-level lookup r,g,b");

    /* Index is masked to a byte: 5 and 5+256 give the same result. */
    r = g = b = 0;
    Ren_ParticlePaletteRGB(&pal, 5 + 256, &r, &g, &b);
    CHECK(r == 0xAA && g == 0xBB && b == 0xCC, "palette: index masked to byte");

    /* A remap byte indexes rgb directly (0..255). */
    g_remap[3 * 7 + 0] = 0xff; g_rgb[0xff] = 0x11;
    r = 0; Ren_ParticlePaletteRGB(&pal, 7, &r, NULL, NULL);
    CHECK(r == 0x11, "palette: remap byte indexes rgb (0xff)");

    /* Inactive palette -> zeros (retail guard). */
    pal.active = 0;
    r = g = b = 0xff;
    Ren_ParticlePaletteRGB(&pal, 5, &r, &g, &b);
    CHECK(r == 0 && g == 0 && b == 0, "palette: inactive -> zeros");
    pal.active = 1;

    /* NULL tables / NULL palette -> zeros, no read. */
    r = g = b = 0xff;
    Ren_ParticlePaletteRGB(NULL, 5, &r, &g, &b);
    CHECK(r == 0 && g == 0 && b == 0, "palette: NULL palette -> zeros");
    pal.remap = NULL;
    r = g = b = 0xff;
    Ren_ParticlePaletteRGB(&pal, 5, &r, &g, &b);
    CHECK(r == 0 && g == 0 && b == 0, "palette: NULL remap -> zeros");
    pal.remap = g_remap; pal.rgb = NULL;
    r = g = b = 0xff;
    Ren_ParticlePaletteRGB(&pal, 5, &r, &g, &b);
    CHECK(r == 0 && g == 0 && b == 0, "palette: NULL rgb -> zeros");
    pal.rgb = g_rgb;

    /* NULL channel pointers are skipped, not dereferenced. */
    r = 0; g = 0; b = 0;
    Ren_ParticlePaletteRGB(&pal, 5, NULL, &g, NULL);
    CHECK(g == 0xBB && r == 0 && b == 0, "palette: NULL channel skipped");
}

/* ------------------------------------------------------------------ */
/* Software box geometry (FUN_0048d230)                                */
/* ------------------------------------------------------------------ */
static void test_box_centre(void)
{
    Ren_View v;
    Ren_ParticleBox bx;
    float pos[3] = {100.0f, 0.0f, 0.0f};   /* straight ahead, w = 100 */

    make_view(&v);
    /* stride 640 -> minX 1.0, maxX 8.0; fbHeight 480 -> minY 1.2, maxY 9.6. */
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, pos, 0x00, &bx) == 1 && bx.visible == 1,
          "box centre: visible");
    CHECK(nearly(bx.depth, 100.0f), "box centre: depth = w");
    CHECK(nearly(bx.invDepth, 0.01f), "box centre: invDepth = 1/w");
    /* effect 0x00 -> opaque, base = width*0.25 = 160, half = 160*0.01 = 1.6.
     * sx = 319.5, sy = 239.5 -> box [317.9,321.1)x[237.9,241.1) -> ints [317,321)x[237,241). */
    CHECK(bx.blend == 0xff && bx.sizeClass == REN_PARTICLE_SIZE_SCREEN,
          "box centre: opaque/screen class");
    CHECK(bx.left == 317 && bx.right == 321 && bx.top == 237 && bx.bottom == 241,
          "box centre: integer box");
}

static void test_box_offaxis(void)
{
    Ren_View v;
    Ren_ParticleBox bx;
    float pos[3] = {100.0f, 50.0f, 30.0f};  /* rx=50, ry=30, w=100 */
    float fx = 640.0f / 1.5f;
    float sx = 50.0f * 0.01f * fx + 319.5f;
    float sy = 239.5f - 30.0f * 0.01f * fx;

    make_view(&v);
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, pos, 0x00, &bx) == 1, "box offaxis: visible");
    /* base 160 -> half 1.6 (within [1,8] and [1.2,9.6]). */
    CHECK(bx.left == (int)(sx - 1.6f) && bx.right == (int)(sx + 1.6f),
          "box offaxis: horizontal box from sx");
    CHECK(bx.top == (int)(sy - 1.6f) && bx.bottom == (int)(sy + 1.6f),
          "box offaxis: vertical box from sy");
}

static void test_box_depth_gate(void)
{
    Ren_View v;
    Ren_ParticleBox bx;
    float near[3] = {10.0f, 0.0f, 0.0f};    /* w = 10, not > 20 */
    float edge[3] = {20.0f, 0.0f, 0.0f};    /* w = 20, not > 20 (strict) */
    float past[3] = {20.0001f, 0.0f, 0.0f}; /* just over 20 */
    float back[3] = {-50.0f, 0.0f, 0.0f};   /* behind camera */

    make_view(&v);
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, near, 0x00, &bx) == 0 && bx.visible == 0,
          "box gate: w=10 culled");
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, edge, 0x00, &bx) == 0 && bx.visible == 0,
          "box gate: w=20 culled (strict >)");
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, past, 0x00, &bx) == 1 && bx.visible == 1,
          "box gate: w just over 20 drawn");
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, back, 0x00, &bx) == 0,
          "box gate: behind camera culled");
}

static void test_box_half_clamp(void)
{
    Ren_View v;
    Ren_ParticleBox bx;
    /* Far: half tiny -> halfX floors to minX (1.0), halfY floors to minY (1.2). */
    float farp[3] = {100000.0f, 0.0f, 0.0f};
    /* Close (w just over 20), effect 0x1c (base width*1.5=960) -> half huge -> ceilings. */
    float close[3] = {20.0001f, 0.0f, 0.0f};

    make_view(&v);
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, farp, 0x00, &bx) == 1, "box clamp: far visible");
    /* halfX = 1.0 -> box width 2; halfY = 1.2 -> box height 2 (2*1.2=2.4 -> 2 ints). */
    CHECK(bx.right - bx.left == 2, "box clamp: far halfX floors to minX (width 2)");
    CHECK(bx.bottom - bx.top >= 2, "box clamp: far halfY floors to minY");

    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, close, 0x1c, &bx) == 1, "box clamp: close visible");
    /* halfX ceilings to maxX (8.0) -> width 16; halfY ceilings to maxY (9.6) -> height ~19.2.
     * (An unclamped halfY of 48 would give height ~96, so this proves the ceiling.) */
    CHECK(bx.right - bx.left == 16, "box clamp: close halfX ceilings to maxX (width 16)");
    CHECK(bx.bottom - bx.top >= 19 && bx.bottom - bx.top <= 20,
          "box clamp: close halfY ceilings to maxY (height ~19)");
}

static void test_box_reject(void)
{
    Ren_View v;
    Ren_ParticleBox bx;
    /* Far off to the side: sx enormous -> left >= renderWidth -> reject. */
    float side[3] = {100.0f, 100000.0f, 0.0f};
    /* Far above: sy very negative -> bottom <= 0 -> reject. */
    float above[3] = {100.0f, 0.0f, 100000.0f};

    make_view(&v);
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, side, 0x00, &bx) == 0 && bx.visible == 0,
          "box reject: far right culled");
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, above, 0x00, &bx) == 0 && bx.visible == 0,
          "box reject: far up culled");
}

static void test_box_clamp(void)
{
    Ren_View v;
    Ren_ParticleBox bx;
    /* A particle just below the top edge: sy small so top < 0 -> clamped to 0. */
    float top_edge[3] = {100.0f, 0.0f, 236.0f};  /* sy = 239.5 - 236*0.01*426.67 ~= -764 -> reject */
    /* Use a particle whose sy is near 0 so top clamps to 0 but bottom stays positive. */
    float near_top[3] = {100.0f, 0.0f, 239.0f};

    make_view(&v);
    /* sy = 239.5 - 239*0.01*426.667 = 239.5 - 1019.7 = -780.2 -> bottom <= 0 -> reject. */
    Ren_ParticleSoftwareBox(&v, 640, 480, top_edge, 0x00, &bx);
    CHECK(bx.visible == 0, "box clamp: far above top rejected");

    /* sy = 239.5 - 239*0.01*426.667 (same) -> reject; instead pick ry so sy ~ 1.0.
     * sy = 239.5 - ry*0.01*426.667 = 1.0 -> ry = 238.5/(0.01*426.667) = 55.9. */
    near_top[2] = 55.9f;
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, near_top, 0x00, &bx) == 1,
          "box clamp: near-top visible");
    CHECK(bx.top == 0, "box clamp: top clamped to 0");
    CHECK(bx.bottom > 0, "box clamp: bottom positive after clamp");
}

static void test_box_null(void)
{
    Ren_View v;
    Ren_ParticleBox bx;
    float pos[3] = {100.0f, 0.0f, 0.0f};
    make_view(&v);
    CHECK(Ren_ParticleSoftwareBox(NULL, 640, 480, pos, 0, &bx) < 0, "box NULL view");
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, NULL, 0, &bx) < 0, "box NULL pos");
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, pos, 0, NULL) < 0, "box NULL out");
    /* Zero vpFov is culled, not drawn. */
    v.vpFov = 0.0f;
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, pos, 0, &bx) == 0, "box zero vpFov culled");
}

/* ------------------------------------------------------------------ */
/* Software box fill through Ren_DrawSolidSpan                         */
/* ------------------------------------------------------------------ */
#define FBW 16
#define FBH 16
static uint8_t g_fb_pixels[FBW * FBH];
static Ren_Framebuffer g_fb;

static void fb_reset(void)
{
    memset(g_fb_pixels, 0, sizeof g_fb_pixels);
    g_fb.pixels = g_fb_pixels;
    g_fb.stride = FBW;
    g_fb.width  = FBW;
    g_fb.height = FBH;
}

static int fb_all_zero(void)
{
    int i;
    for (i = 0; i < FBW * FBH; i++)
        if (g_fb_pixels[i] != 0) return 0;
    return 1;
}

static void test_fill_opaque(void)
{
    Ren_DrawState ds;
    Ren_ParticleBox bx;
    int x, y, rows;

    fb_reset();
    Ren_DrawStateInit(&ds, &g_fb);

    /* A 4x3 opaque box at [4,8)x[2,5). */
    memset(&bx, 0, sizeof bx);
    bx.visible = 1; bx.blend = 0xff;
    bx.left = 4; bx.right = 8; bx.top = 2; bx.bottom = 5;

    rows = Ren_ParticleFillBox(&ds, &bx, 0xAB);
    CHECK(rows == 3, "fill opaque: 3 rows filled");
    for (y = 0; y < FBH; y++) {
        for (x = 0; x < FBW; x++) {
            uint8_t want = (y >= 2 && y < 5 && x >= 4 && x < 8) ? 0xAB : 0x00;
            if (g_fb_pixels[y * FBW + x] != want) {
                CHECK(0, "fill opaque: exact byte pattern");
                return;
            }
        }
    }
    CHECK(1, "fill opaque: exact byte pattern");
}

static void test_fill_blend_seam(void)
{
    Ren_DrawState ds;
    Ren_ParticleBox bx;
    int rows;

    fb_reset();
    Ren_DrawStateInit(&ds, &g_fb);

    /* A blend box (0x80) needs transtbl -> seam, nothing filled. */
    memset(&bx, 0, sizeof bx);
    bx.visible = 1; bx.blend = 0x80;
    bx.left = 2; bx.right = 6; bx.top = 2; bx.bottom = 6;

    rows = Ren_ParticleFillBox(&ds, &bx, 0xCD);
    CHECK(rows == REN_PARTICLE_FILL_SEAM_BLEND, "fill blend: returns seam code");
    CHECK(fb_all_zero(), "fill blend: framebuffer untouched");
}

static void test_fill_culled(void)
{
    Ren_DrawState ds;
    Ren_ParticleBox bx;

    fb_reset();
    Ren_DrawStateInit(&ds, &g_fb);

    memset(&bx, 0, sizeof bx);
    bx.visible = 0; bx.blend = 0xff;
    bx.left = 2; bx.right = 6; bx.top = 2; bx.bottom = 6;
    CHECK(Ren_ParticleFillBox(&ds, &bx, 0xEF) == 0, "fill culled: 0 rows");
    CHECK(fb_all_zero(), "fill culled: framebuffer untouched");

    /* NULL args -> error. */
    CHECK(Ren_ParticleFillBox(NULL, &bx, 0) < 0, "fill NULL ds -> error");
    CHECK(Ren_ParticleFillBox(&ds, NULL, 0) < 0, "fill NULL box -> error");
}

static void test_fill_clip_no_overflow(void)
{
    Ren_DrawState ds;
    Ren_ParticleBox bx;
    int i;

    fb_reset();
    Ren_DrawStateInit(&ds, &g_fb);

    /* An over-wide / over-tall box: the clip rect bounds every write, so the whole fb is
     * filled and nothing lands outside [0,FBW)x[0,FBH). */
    memset(&bx, 0, sizeof bx);
    bx.visible = 1; bx.blend = 0xff;
    bx.left = -50; bx.right = 5000; bx.top = -50; bx.bottom = 5000;

    Ren_ParticleFillBox(&ds, &bx, 0x7e);
    for (i = 0; i < FBW * FBH; i++) {
        if (g_fb_pixels[i] != 0x7e) { CHECK(0, "fill clip: whole fb filled"); return; }
    }
    CHECK(1, "fill clip: whole fb filled, no out-of-bounds write");
}

static void test_fill_z(void)
{
    Ren_DrawState ds;
    Ren_ParticleBox bx;
    uint16_t zbuf[FBW * FBH];
    int x;

    fb_reset();
    for (x = 0; x < FBW * FBH; x++) zbuf[x] = 0xffff;
    Ren_DrawStateInit(&ds, &g_fb);
    ds.zbuf = zbuf; ds.zstride = FBW; ds.z = 10; ds.zTest = 1; ds.zWrite = 1;
    /* Make column 5 of row 3 closer (zbuf 5 < 10) so it is NOT overwritten. */
    zbuf[3 * FBW + 5] = 5;

    memset(&bx, 0, sizeof bx);
    bx.visible = 1; bx.blend = 0xff;
    bx.left = 4; bx.right = 8; bx.top = 3; bx.bottom = 4;
    CHECK(Ren_ParticleFillBox(&ds, &bx, 0x42) == 1, "fill z: 1 row");
    CHECK(g_fb_pixels[3 * FBW + 4] == 0x42, "fill z: passes where z<zbuf");
    CHECK(g_fb_pixels[3 * FBW + 5] == 0x00, "fill z: blocked where zbuf<=z");
    CHECK(zbuf[3 * FBW + 4] == 10, "fill z: z written on pass");
}

/* ------------------------------------------------------------------ */
/* End-to-end: deterministic particle -> index -> palette -> fill      */
/* ------------------------------------------------------------------ */
static uint8_t g_big_pixels[640 * 480];

static void test_integration(void)
{
    Ren_View v;
    Ren_ParticleBox bx;
    Ren_DrawState ds;
    Ren_ParticlePalette pal;
    Ren_Framebuffer fb;
    uint8_t r, g, b;
    int idx, rows;
    float pos[3] = {100.0f, 0.0f, 0.0f};

    /* The projection uses the 640x480 view, so the framebuffer must match it: the box for
     * pos (100,0,0) effect 0x00 is [317,321)x[237,241), centred on pixel (319,239). */
    make_view(&v);
    memset(g_big_pixels, 0, sizeof g_big_pixels);
    fb.pixels = g_big_pixels; fb.stride = 640; fb.width = 640; fb.height = 480;
    Ren_DrawStateInit(&ds, &fb);

    /* A deterministic effect byte (0x00) with sprite 0x05. */
    CHECK(Ren_ParticleSoftwareBox(&v, 640, 480, pos, 0x00, &bx) == 1, "integration: box visible");
    CHECK(Ren_ParticleColorIndex(bx.effect, 0x05, &idx) == 1 && idx == 0x05,
          "integration: deterministic index resolved");

    /* A palette where index 5 -> (0x11,0x22,0x33). */
    memset(g_remap, 0, sizeof g_remap);
    memset(g_rgb, 0, sizeof g_rgb);
    g_remap[3 * 5 + 0] = 1; g_remap[3 * 5 + 1] = 2; g_remap[3 * 5 + 2] = 3;
    g_rgb[1] = 0x11; g_rgb[2] = 0x22; g_rgb[3] = 0x33;
    pal.remap = g_remap; pal.rgb = g_rgb; pal.active = 1;
    Ren_ParticlePaletteRGB(&pal, idx, &r, &g, &b);
    CHECK(r == 0x11 && g == 0x22 && b == 0x33, "integration: palette RGB");

    /* Fill the box with the resolved index (opaque). */
    rows = Ren_ParticleFillBox(&ds, &bx, (uint8_t)idx);
    CHECK(rows == 4, "integration: opaque box filled (4 rows)");
    /* The box centre pixel is filled with the index; a pixel outside the box is not. */
    CHECK(g_big_pixels[239 * 640 + 319] == 0x05, "integration: centre pixel = index");
    CHECK(g_big_pixels[236 * 640 + 319] == 0x00, "integration: pixel above box untouched");
}

int main(void)
{
    test_color_kind();
    test_color_index();
    test_palette_rgb();
    test_box_centre();
    test_box_offaxis();
    test_box_depth_gate();
    test_box_half_clamp();
    test_box_reject();
    test_box_clamp();
    test_box_null();
    test_fill_opaque();
    test_fill_blend_seam();
    test_fill_culled();
    test_fill_clip_no_overflow();
    test_fill_z();
    test_integration();

    printf("\n=== render_color_selftest: %d checks, %d failures ===\n", checks, failures);
    return failures ? 1 : 0;
}
