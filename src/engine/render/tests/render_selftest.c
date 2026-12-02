/*
 * render_selftest.c — exact-byte unit tests for the span rasteriser core and
 * the frame structure (src/engine/render).
 *
 * No reference framebuffer exists for this slice (task constraint), so every
 * case asserts the complete byte content of the target after one operation on
 * a known-clean buffer: which pixels changed, which neighbours did not.
 *
 *   make check        build and run (no arguments, no assets, headless)
 *
 * The frame test additionally proves the x87 bracket placement on x86 targets:
 * inside the registered passes the control word must read 24-bit/chop
 * (PC|RC field == 0x0C00) and after the frame 64-bit/nearest (== 0x0300),
 * matching VID_BeginFrame 0x47e360 / VID_EndFrame 0x47e380 (renderer.md §3).
 */
#include <stdio.h>
#include <string.h>

#include "render.h"

static int failures;
static int checks;

#define CHECK(cond, name) \
    do { \
        checks++; \
        if (!(cond)) { failures++; printf("FAIL: %s\n", (name)); } \
    } while (0)

static void dump(const char *label, const uint8_t *p, int n)
{
    int i;
    printf("  %-10s", label);
    for (i = 0; i < n; i++)
        printf(" %02X", p[i]);
    printf("\n");
}

static int eq(const void *a, const void *b, size_t n)
{
    return memcmp(a, b, n) == 0;
}

static unsigned short fpu_cw(void)
{
#if defined(__i386__) || defined(__x86_64__)
    unsigned short cw = 0;
    __asm__ __volatile__("fnstcw %0" : "=m"(cw));
    return cw;
#else
    return 0;
#endif
}

/* ------------------------------------------------------------------ */
/* span core: solid                                                    */
/* ------------------------------------------------------------------ */

static void test_solid_midrow(void)
{
    uint8_t fb[8 * 4];
    const uint8_t want[8 * 4] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xAB, 0xAB, 0xAB, 0xAB, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    Ren_Framebuffer f;
    Ren_DrawState ds;

    memset(fb, 0, sizeof(fb));
    Ren_FramebufferBind(&f, fb, 8, 8, 4);
    Ren_DrawStateInit(&ds, &f);
    Ren_DrawSolidSpan(&ds, 2, 5, 1, 0xAB);

    printf("solid mid-row (x2..5,y1,color AB) on 8x4:\n");
    dump("got", fb, (int)sizeof(fb));
    dump("want", want, (int)sizeof(want));
    CHECK(eq(fb, want, sizeof(fb)), "solid mid-row exact bytes");
}

static void test_solid_clips(void)
{
    uint8_t fb[8 * 4];
    const uint8_t want[8 * 4] = {
        0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    Ren_Framebuffer f;
    Ren_DrawState ds;

    memset(fb, 0, sizeof(fb));
    Ren_FramebufferBind(&f, fb, 8, 8, 4);
    Ren_DrawStateInit(&ds, &f);
    Ren_DrawSolidSpan(&ds, -3, 20, 0, 0xCD);   /* clipped both edges */
    Ren_DrawSolidSpan(&ds, 0, 7, -1, 0xFF);    /* above: no-op       */
    Ren_DrawSolidSpan(&ds, 0, 7, 4, 0xFF);     /* below: no-op       */
    Ren_DrawSolidSpan(&ds, 5, 4, 2, 0xFF);     /* empty: no-op       */

    printf("solid clipped x=-3..20 row0, off-rows and empty spans no-op:\n");
    dump("got", fb, (int)sizeof(fb));
    dump("want", want, (int)sizeof(want));
    CHECK(eq(fb, want, sizeof(fb)), "solid clip exact bytes");
}

/* ------------------------------------------------------------------ */
/* span core: affine textured                                          */
/* ------------------------------------------------------------------ */

static void test_tex_1x1(void)
{
    uint8_t fb[8 * 4];
    const uint8_t want[8 * 4] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    const uint8_t tex1[1] = { 0x5A };
    Ren_Texture t;
    Ren_Framebuffer f;
    Ren_DrawState ds;

    memset(fb, 0, sizeof(fb));
    Ren_FramebufferBind(&f, fb, 8, 8, 4);
    Ren_DrawStateInit(&ds, &f);
    Ren_TextureInit(&t, tex1, 1, 1, 1);
    Ren_DrawTexturedSpan(&ds, 1, 5, 2, &t, 0, 0, 0, 0);

    printf("1x1 texture (5A), zero step, x1..5 y2:\n");
    dump("got", fb, (int)sizeof(fb));
    dump("want", want, (int)sizeof(want));
    CHECK(eq(fb, want, sizeof(fb)), "1x1 texture fills span with texel");
}

static void test_tex_2x2_patterns(void)
{
    /* tex = { A B / C D } = { 11 22 / 33 44 }, stride 2. */
    const uint8_t tex4[4] = { 0x11, 0x22, 0x33, 0x44 };
    Ren_Texture t;
    Ren_Framebuffer f;
    Ren_DrawState ds;
    uint8_t fb[8];
    const uint8_t want_half[4]  = { 0x11, 0x11, 0x22, 0x22 };
    const uint8_t want_full[4]  = { 0x11, 0x22, 0x22, 0x22 };
    const uint8_t want_vstep[3] = { 0x11, 0x33, 0x33 };

    Ren_FramebufferBind(&f, fb, 8, 8, 1);
    Ren_DrawStateInit(&ds, &f);
    Ren_TextureInit(&t, tex4, 2, 2, 2);

    /* half-texel step: each texel repeats twice (repeating pattern). */
    memset(fb, 0, sizeof(fb));
    Ren_DrawTexturedSpan(&ds, 0, 3, 0, &t, 0, 0, 0x8000, 0);
    printf("2x2 texture, du=0.5 texel: repeating pattern A A B B:\n");
    dump("got", fb, 4);
    dump("want", want_half, 4);
    CHECK(eq(fb, want_half, 4), "2x2 half-texel step A A B B");

    /* full-texel step: pinned clamp holds the sample on the last column. */
    memset(fb, 0, sizeof(fb));
    Ren_DrawTexturedSpan(&ds, 0, 3, 0, &t, 0, 0, 0x10000, 0);
    printf("2x2 texture, du=1 texel, clamp at last column: A B B B:\n");
    dump("got", fb, 4);
    dump("want", want_full, 4);
    CHECK(eq(fb, want_full, 4), "2x2 full-texel step clamps A B B B");

    /* V stepping at u=0: rows 0,1,1(clamped). */
    memset(fb, 0, sizeof(fb));
    Ren_DrawTexturedSpan(&ds, 0, 2, 0, &t, 0, 0, 0, 0x10000);
    printf("2x2 texture, dv=1 texel, u=0: A C C (clamp last row):\n");
    dump("got", fb, 3);
    dump("want", want_vstep, 3);
    CHECK(eq(fb, want_vstep, 3), "2x2 v-step clamps A C C");
}

static void test_tex_clipped_edges(void)
{
    /* Span x=-2..9 on a width-8 target, quarter-texel step: the first two
     * source pixels are clipped away and u must advance as if they drew. */
    const uint8_t tex4[4] = { 0x11, 0x22, 0x33, 0x44 };
    uint8_t fb[8];
    const uint8_t want[8] = { 0x11, 0x11, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22 };
    Ren_Texture t;
    Ren_Framebuffer f;
    Ren_DrawState ds;

    Ren_FramebufferBind(&f, fb, 8, 8, 1);
    Ren_DrawStateInit(&ds, &f);
    Ren_TextureInit(&t, tex4, 2, 2, 2);
    memset(fb, 0, sizeof(fb));
    Ren_DrawTexturedSpan(&ds, -2, 9, 0, &t, 0, 0, 0x4000, 0);

    printf("2x2 texture clipped x=-2..9, du=0.25 texel (coords advance with clip):\n");
    dump("got", fb, 8);
    dump("want", want, 8);
    CHECK(eq(fb, want, 8), "textured clip both edges exact");
}

/* ------------------------------------------------------------------ */
/* span core: Z stage                                                  */
/* ------------------------------------------------------------------ */

static void test_z_solid(void)
{
    uint8_t fb[4];
    uint16_t zbuf[4] = { 10, 5, 20, 1 };
    const uint16_t want_z[4] = { 10, 5, 10, 1 };
    const uint8_t want_fb[4] = { 0x00, 0x00, 0xEE, 0x00 };
    Ren_Framebuffer f;
    Ren_DrawState ds;

    memset(fb, 0, sizeof(fb));
    Ren_FramebufferBind(&f, fb, 4, 4, 1);
    Ren_DrawStateInit(&ds, &f);
    ds.zbuf = zbuf;
    ds.zstride = 4;
    ds.z = 10;
    ds.zTest = 1;
    ds.zWrite = 1;
    Ren_DrawSolidSpan(&ds, 0, 3, 0, 0xEE);

    printf("solid z=10 vs zbuf {10,5,20,1}: strict z<zbuf passes col2 only:\n");
    dump("fb got", fb, 4);
    dump("fb want", want_fb, 4);
    printf("  zbuf got ");
    { int i; for (i = 0; i < 4; i++) printf(" %04X", zbuf[i]); printf("\n"); }
    printf("  zbuf want");
    { int i; for (i = 0; i < 4; i++) printf(" %04X", want_z[i]); printf("\n"); }
    CHECK(eq(fb, want_fb, 4), "z-test rejects occluded pixels (fb)");
    CHECK(memcmp(zbuf, want_z, sizeof(zbuf)) == 0, "z-write stores only on pass");
}

static void test_z_textured(void)
{
    const uint8_t tex1[1] = { 0x77 };
    uint8_t fb[4];
    uint16_t zbuf[4] = { 10, 5, 20, 1 };
    const uint16_t want_z[4] = { 10, 5, 10, 1 };
    const uint8_t want_fb[4] = { 0x00, 0x00, 0x77, 0x00 };
    Ren_Texture t;
    Ren_Framebuffer f;
    Ren_DrawState ds;

    memset(fb, 0, sizeof(fb));
    Ren_FramebufferBind(&f, fb, 4, 4, 1);
    Ren_DrawStateInit(&ds, &f);
    ds.zbuf = zbuf;
    ds.zstride = 4;
    ds.z = 10;
    ds.zTest = 1;
    ds.zWrite = 1;
    Ren_TextureInit(&t, tex1, 1, 1, 1);
    Ren_DrawTexturedSpan(&ds, 0, 3, 0, &t, 0, 0, 0, 0);

    printf("textured z=10 vs zbuf {10,5,20,1}: col2 only:\n");
    dump("fb got", fb, 4);
    dump("fb want", want_fb, 4);
    CHECK(eq(fb, want_fb, 4), "textured z-test exact bytes");
    CHECK(memcmp(zbuf, want_z, sizeof(zbuf)) == 0, "textured z-write exact");
}

/* ------------------------------------------------------------------ */
/* fixed point helpers                                                 */
/* ------------------------------------------------------------------ */

static void test_fixed(void)
{
    printf("Ren_FixedFromWorld (chop, truncation toward zero):\n");
    printf("  1.5/1 -> %d (want 98304)\n", Ren_FixedFromWorld(1.5, 1.0));
    printf("  -1.5/1 -> %d (want -98304)\n", Ren_FixedFromWorld(-1.5, 1.0));
    printf("  1/3 -> %d (want 21845)\n", Ren_FixedFromWorld(1.0, 3.0));
    printf("  -1/3 -> %d (want -21845)\n", Ren_FixedFromWorld(-1.0, 3.0));
    CHECK(Ren_FixedFromWorld(1.5, 1.0) == 98304, "fixed 1.5 -> 0x18000");
    CHECK(Ren_FixedFromWorld(-1.5, 1.0) == -98304, "fixed -1.5 chops toward zero");
    CHECK(Ren_FixedFromWorld(1.0, 3.0) == 21845, "fixed 1/3 truncates");
    CHECK(Ren_FixedFromWorld(-1.0, 3.0) == -21845, "fixed -1/3 chops toward zero");
    CHECK(Ren_FixedFromWorld(1e9, 1.0) == 0x7fffffff, "fixed saturates high");
    CHECK(Ren_FixedFromWorld(1.0, 0.0) == 0, "fixed w=0 guard");
}

static void test_clampmax(void)
{
    printf("Ren_MipClampMax pinned formula (dim-1)*scale*0x10000-0x10000:\n");
    printf("  (64,16) -> %d (want %d)\n", Ren_MipClampMax(64, 16), 63 * 16 * 65536 - 65536);
    printf("  (64,1)  -> %d (want %d)\n", Ren_MipClampMax(64, 1), 62 * 65536);
    printf("  (1,1)   -> %d (want 0, degenerate guard)\n", Ren_MipClampMax(1, 1));
    CHECK(Ren_MipClampMax(64, 16) == 63 * 16 * 65536 - 65536, "clampmax mip0 64");
    CHECK(Ren_MipClampMax(64, 2) == 63 * 2 * 65536 - 65536, "clampmax mip3 64");
    CHECK(Ren_MipClampMax(64, 1) == 62 * 65536, "clampmax scale1 64");
    CHECK(Ren_MipClampMax(1, 1) == 0, "clampmax degenerate -> 0");
    CHECK(Ren_MipClampMax(0, 16) == 0, "clampmax dim0 -> 0");
}

static void test_headless_pal(void)
{
    Ren_Framebuffer f;
    pal_result r = Ren_FramebufferFromPal(&f);

    printf("Ren_FramebufferFromPal with PAL video uninitialised:\n");
    printf("  result=%d (want != PAL_OK), pixels=%p\n", (int)r, (void *)f.pixels);
    CHECK(r != PAL_OK, "FromPal headless returns not-OK");
    CHECK(f.pixels == 0, "FromPal headless leaves fb unbound");
}

/* ------------------------------------------------------------------ */
/* frame structure                                                     */
/* ------------------------------------------------------------------ */

static int world_ran, overlay_ran, world_saw_clear;
static unsigned short cw_in_world, cw_in_overlay, cw_after_frame;

static void world_pass(Ren_DrawState *ds, void *user)
{
    Ren_Framebuffer *expect = (Ren_Framebuffer *)user;
    int i, all = 1;

    world_ran = 1;
    cw_in_world = fpu_cw();
    for (i = 0; i < expect->width * expect->height; i++)
        if (expect->pixels[i] != 0x7F)
            all = 0;
    world_saw_clear = all;
    Ren_DrawSolidSpan(ds, 1, 4, 0, 0x11);   /* world pass draws via span core */
}

static void overlay_pass(Ren_DrawState *ds, void *user)
{
    (void)user;
    overlay_ran = 1;
    cw_in_overlay = fpu_cw();
    /* Overlaps the world span: overlay-last must win on the overlap. */
    Ren_DrawSolidSpan(ds, 3, 5, 0, 0x22);
}

static void test_frame(void)
{
    uint8_t fb[8 * 2];
    uint16_t zbuf[8 * 2];
    const uint8_t want[8 * 2] = {
        0x7F, 0x11, 0x11, 0x22, 0x22, 0x22, 0x7F, 0x7F,
        0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F,
    };
    Ren_Framebuffer f;
    int i;

    memset(fb, 0, sizeof(fb));
    memset(zbuf, 0, sizeof(zbuf));
    Ren_FramebufferBind(&f, fb, 8, 8, 2);
    Ren_Init();
    Ren_SetWorldPass(world_pass, &f);
    Ren_SetOverlayPass(overlay_pass, 0);
    world_ran = overlay_ran = world_saw_clear = 0;

    Ren_RenderFrame(&f, zbuf, 8, 0x7F);
    cw_after_frame = fpu_cw();

    printf("frame: clear 7F, world solid x1..4=11, overlay solid x3..5=22 (overlay last):\n");
    dump("got", fb, (int)sizeof(fb));
    dump("want", want, (int)sizeof(want));
    CHECK(eq(fb, want, sizeof(fb)), "frame clear + world + overlay-last exact bytes");
    CHECK(world_ran && overlay_ran, "both passes ran");
    CHECK(world_saw_clear, "world pass sees cleared framebuffer");
    CHECK(Ren_FrameCount() == 1, "frame counter increments once");
    for (i = 0; i < 16; i++)
        if (zbuf[i] != REN_Z_FAR) break;
    CHECK(i == 16, "Z buffer cleared to far value");

#if defined(__i386__) || defined(__x86_64__)
    printf("x87 control word (mask 0x0F00): in-world=0x%04X in-overlay=0x%04X after=0x%04X\n",
           cw_in_world & 0x0F00, cw_in_overlay & 0x0F00, cw_after_frame & 0x0F00);
    CHECK((cw_in_world & 0x0F00) == 0x0C00, "bracket open: 24-bit/chop inside world pass");
    CHECK((cw_in_overlay & 0x0F00) == 0x0C00, "bracket open: 24-bit/chop inside overlay pass");
    CHECK((cw_after_frame & 0x0F00) == 0x0300, "bracket closed: 64-bit/nearest after frame");
#endif
}

/* ------------------------------------------------------------------ */

static void test_tex_guards(void)
{
    uint8_t fb[8 * 4];
    uint8_t before[8 * 4];
    const uint8_t tex2x2[4] = { 0x11, 0x22, 0x33, 0x44 }; /* A B / C D */
    Ren_Texture t;
    Ren_Framebuffer f;
    Ren_DrawState ds;

    /* stride < width is a malformed surface and must be rejected (no write). */
    memset(fb, 0xEE, sizeof fb);
    memcpy(before, fb, sizeof fb);
    Ren_FramebufferBind(&f, fb, 8, 8, 4);
    Ren_DrawStateInit(&ds, &f);
    Ren_TextureInit(&t, tex2x2, 2, 2, 1);   /* stride 1 < width 2 */
    Ren_DrawTexturedSpan(&ds, 1, 4, 2, &t, 0, 0, 0, 0);
    CHECK(eq(fb, before, sizeof fb), "stride < width is rejected (no draw)");

    /* uClampMax <= 0 falls back to the texture's last-texel clamp, so a full
     * one-texel U step reaches B rather than sticking on A (the silently
     * defeated-clamp defect the audit flagged). */
    memset(fb, 0, sizeof fb);
    Ren_FramebufferBind(&f, fb, 8, 8, 4);
    Ren_DrawStateInit(&ds, &f);
    Ren_TextureInit(&t, tex2x2, 2, 2, 2);
    t.uClampMax = 0;
    t.vClampMax = 0;
    Ren_DrawTexturedSpan(&ds, 0, 3, 0, &t, 0, 0, 0x10000, 0);
    CHECK(fb[0] == 0x11 && fb[1] == 0x22 && fb[2] == 0x22 && fb[3] == 0x22,
          "uClampMax<=0 defaults to full extent (A B B B)");
}

int main(void)
{
    printf("=== render_selftest: span core + frame structure ===\n\n");

    test_solid_midrow();      printf("\n");
    test_solid_clips();       printf("\n");
    test_tex_1x1();           printf("\n");
    test_tex_2x2_patterns();  printf("\n");
    test_tex_clipped_edges(); printf("\n");
    test_z_solid();           printf("\n");
    test_z_textured();        printf("\n");
    test_fixed();             printf("\n");
    test_clampmax();          printf("\n");
    test_headless_pal();      printf("\n");
    test_frame();             printf("\n");
    test_tex_guards();        printf("\n");

    printf("=== %d checks, %d failures ===\n", checks, failures);
    return failures ? 1 : 0;
}
