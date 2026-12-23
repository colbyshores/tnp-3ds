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
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <string.h>

#include "render.h"
#include "video_sink.h"
#include "pal.h"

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

/* A zbuf that is filled when asked for: the span drawers must ask before they look. */
static int need_calls, need_answer;
static int fill_on_demand(Ren_DrawState *ds, int x0, int y0, int x1, int y1, float near,
                          float least)
{
    int x;

    need_calls++;
    (void)near;
    (void)least;
    if (!need_answer)
        return 0;
    for (; y0 <= y1; y0++)
        for (x = x0; x <= x1; x++)
            ds->zbuf[y0 * ds->zstride + x] = (uint16_t)(x & 1 ? 5 : 20);
    return 1;
}

static void test_z_on_demand(void)
{
    static const uint8_t one[1] = { 0x77 };
    const uint8_t        want[6] = { 0, 0, 0x77, 0, 0x77, 0 };
    Ren_Texture          t;
    Ren_Framebuffer      f;
    Ren_DrawState        ds;
    int                  i;

    Ren_TextureInit(&t, one, 1, 1, 1);
    for (i = 0; i < 2; i++) {
        uint8_t  fb[6] = { 0 };
        uint16_t zbuf[6] = { 0 };               /* unasked for: hides everything */

        Ren_FramebufferBind(&f, fb, 6, 6, 1);
        Ren_DrawStateInit(&ds, &f);
        ds.zbuf = zbuf;
        ds.zstride = 6;
        ds.z = 10;
        ds.zTest = 1;
        ds.zNeed = fill_on_demand;
        need_calls = 0;
        need_answer = 1;
        if (i) Ren_DrawTexturedSpan(&ds, 1, 4, 0, &t, 0, 0, 0, 0);
        else   Ren_DrawSolidSpan(&ds, 1, 4, 0, 0x77);
        CHECK(need_calls == 1 && eq(fb, want, 6) && zbuf[0] == 0 && zbuf[5] == 0,
              i ? "textured span asks for its depth first" : "solid span asks for its depth first");
        need_answer = 0;
        memset(fb, 0, sizeof fb);
        memset(zbuf, 0xff, sizeof zbuf);
        Ren_DrawSolidSpan(&ds, 1, 4, 0, 0x77);
        CHECK(fb[1] == 0 && fb[4] == 0, "and draws nothing when all of it is hidden");
    }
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

/* ------------------------------------------------------------------ */
/* Video sinks: Blit Overlays gate (pinned rule :134383 / :134560)     */
/* ------------------------------------------------------------------ */

static int gate_overlay_ran;

static void gate_overlay_pass(Ren_DrawState *ds, void *user)
{
    (void)ds; (void)user;
    gate_overlay_ran = 1;
}

static void test_blit_gate(void)
{
    uint8_t fb[8 * 2];
    Ren_Framebuffer f;

    printf("Blit Overlays gate (decision 1=ON 0=OFF -1=AUTO; auto-detect arg):\n");
    /* ON forces on regardless of auto-detect; OFF forces off regardless. */
    CHECK(Ren_BlitOverlayGate(1, 0) == 1, "ON forces on even when auto-detect off");
    CHECK(Ren_BlitOverlayGate(1, 1) == 1, "ON forces on when auto-detect on");
    CHECK(Ren_BlitOverlayGate(0, 1) == 0, "OFF forces off even when auto-detect on");
    CHECK(Ren_BlitOverlayGate(0, 0) == 0, "OFF forces off when auto-detect off");
    /* AUTO defers to the auto-detect value (DAT_00692724). */
    CHECK(Ren_BlitOverlayGate(-1, 1) == 1, "AUTO defers to auto-detect on");
    CHECK(Ren_BlitOverlayGate(-1, 0) == 0, "AUTO defers to auto-detect off");
    /* An out-of-range decision is treated as AUTO (safe default). */
    CHECK(Ren_BlitOverlayGate(5, 1) == 1, "out-of-range decision behaves as AUTO");

    /* Stored state (DAT_0051b830 analogue). */
    Ren_Init();
    CHECK(Ren_BlitOverlaysEnabled() == 0, "gate resets off on Ren_Init");
    Ren_SetBlitOverlays(1, 0);
    CHECK(Ren_BlitOverlaysEnabled() == 1, "SetBlitOverlays ON -> enabled");
    Ren_SetBlitOverlays(0, 1);
    CHECK(Ren_BlitOverlaysEnabled() == 0, "SetBlitOverlays OFF -> disabled");
    Ren_SetBlitOverlays(-1, 1);
    CHECK(Ren_BlitOverlaysEnabled() == 1, "SetBlitOverlays AUTO+auto -> enabled");
    Ren_SetBlitOverlays(-1, 0);
    CHECK(Ren_BlitOverlaysEnabled() == 0, "SetBlitOverlays AUTO+!auto -> disabled");

    /*
     * Overlay-pass behavior: the gate does NOT suppress the player overlay pass
     * (evidence: DAT_0051b830 gates the presentation flip/blit, not the in-frame
     * Vp_main.c overlay). The overlay runs whether the gate is on or off.
     */
    memset(fb, 0, sizeof(fb));
    Ren_FramebufferBind(&f, fb, 8, 8, 2);
    Ren_Init();
    Ren_SetOverlayPass(gate_overlay_pass, 0);
    Ren_SetBlitOverlays(0, 0);                 /* gate OFF */
    gate_overlay_ran = 0;
    Ren_RenderFrame(&f, 0, 0, 0x00);
    CHECK(gate_overlay_ran == 1, "overlay pass runs with blit gate OFF");
    Ren_SetBlitOverlays(1, 0);                 /* gate ON */
    gate_overlay_ran = 0;
    Ren_RenderFrame(&f, 0, 0, 0x00);
    CHECK(gate_overlay_ran == 1, "overlay pass runs with blit gate ON");
}

/* ------------------------------------------------------------------ */
/* Presentation gate bridge: render gate -> PAL present seam           */
/* ------------------------------------------------------------------ */

static void test_present_gate_bridge(void)
{
    printf("Presentation gate bridge (Ren_Present_* -> PAL_Present_*):\n");

    /*
     * Default before any push: the PAL gate is retail init 1 (FUN_004a4200
     * :134282) and the render gate resets to 0 (port default). Nothing before
     * this test touches the PAL gate, so it is still at its retail-init default.
     */
    CHECK(PAL_Present_GetBlitGate() == 1, "PAL present gate default = retail init 1");
    Ren_Init();
    CHECK(Ren_BlitOverlaysEnabled() == 0, "render gate default off after Ren_Init");
    CHECK(Ren_Present_SyncBlitGate() == -1 && PAL_Present_GetBlitGate() == 1,
          "sync before any decision is a no-op (PAL stays retail 1)");

    /* ON forces the flip path (gate 1) regardless of auto-detect. */
    CHECK(Ren_Present_PushBlitGate(1, 0) == 1, "push ON -> gate 1");
    CHECK(PAL_Present_GetBlitGate() == 1, "push ON -> PAL gate 1");
    CHECK(Ren_BlitOverlaysEnabled() == 1, "push ON -> render gate 1");

    /* OFF forces the blit path (gate 0) regardless of auto-detect. */
    CHECK(Ren_Present_PushBlitGate(0, 1) == 0, "push OFF -> gate 0");
    CHECK(PAL_Present_GetBlitGate() == 0, "push OFF -> PAL gate 0");
    CHECK(Ren_BlitOverlaysEnabled() == 0, "push OFF -> render gate 0");

    /* AUTO defers to auto-detect: AUTO+auto -> 1, AUTO+!auto -> 0. */
    CHECK(Ren_Present_PushBlitGate(-1, 1) == 1, "push AUTO+auto -> gate 1");
    CHECK(PAL_Present_GetBlitGate() == 1, "push AUTO+auto -> PAL gate 1");
    CHECK(Ren_Present_PushBlitGate(-1, 0) == 0, "push AUTO+!auto -> gate 0");
    CHECK(PAL_Present_GetBlitGate() == 0, "push AUTO+!auto -> PAL gate 0");

    /* Sync forwards a real decision, not the reset placeholder. */
    Ren_Init();
    Ren_Present_PushBlitGate(1, 0);
    CHECK(Ren_Present_SyncBlitGate() == 1, "sync ON -> returns 1");
    CHECK(PAL_Present_GetBlitGate() == 1, "sync ON -> PAL gate 1");
    Ren_Present_PushBlitGate(0, 0);
    CHECK(Ren_Present_SyncBlitGate() == 0, "sync OFF -> returns 0");
    CHECK(PAL_Present_GetBlitGate() == 0, "sync OFF -> PAL gate 0");

    /* A push then Ren_Init re-defers the sync: the reset must clear the flag. */
    PAL_Present_SetBlitGate(1);
    Ren_Init();
    Ren_Present_PushBlitGate(1, 0);            /* arms forwarding, PAL 1 */
    Ren_Init();                                 /* render gate 0, flag cleared */
    PAL_Present_SetBlitGate(1);                 /* distinguish a forward */
    CHECK(Ren_Present_SyncBlitGate() == -1 && PAL_Present_GetBlitGate() == 1,
          "push -> Ren_Init re-defers sync (no placeholder forward)");

    /* After a push the render gate and the PAL gate are reconciled. */
    Ren_Init();
    Ren_Present_PushBlitGate(-1, 1);
    CHECK(Ren_BlitOverlaysEnabled() == PAL_Present_GetBlitGate(),
          "render gate == PAL gate after push");

    /* Restore the retail-init default so the seam is left clean. */
    PAL_Present_SetBlitGate(1);
}

/* ------------------------------------------------------------------ */
/* Video sinks: Screen Size sub-rect (pinned centring :116321-116330)  */
/* ------------------------------------------------------------------ */

static void test_screen_subrect(void)
{
    /* Pinned scale table from callback 0x444f20 (:59100), indices 0..6. */
    static const float k_scale[7] = { 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f, 1.0f };
    const int W = 8, H = 4;
    Ren_Rect r;
    int i, prev_w = 0, prev_h = 0;

    printf("Screen Size sub-rect on 8x4, scale table {0.5..1.0}:\n");
    for (i = 0; i < 7; i++) {
        Ren_ScreenSubRect(W, H, k_scale[i], &r);
        printf("  idx %d scale %.1f -> {x=%d y=%d w=%d h=%d}\n",
               i, (double)k_scale[i], r.x, r.y, r.w, r.h);
        /* Centring relation holds for every index (the pinned /2 centring). */
        CHECK(r.x == (W - r.w) / 2 && r.y == (H - r.h) / 2,
              "sub-rect is centred (x=(W-w)/2, y=(H-h)/2)");
        CHECK(r.w >= 1 && r.w <= W && r.h >= 1 && r.h <= H,
              "sub-rect within surface bounds");
        /* Monotonic non-decreasing across the (non-decreasing) scale table. */
        CHECK(r.w >= prev_w && r.h >= prev_h, "sub-rect grows with scale");
        prev_w = r.w; prev_h = r.h;
    }

    /* Exact endpoints (unambiguous rounding). */
    Ren_ScreenSubRect(W, H, 0.5f, &r);
    CHECK(r.x == 2 && r.y == 1 && r.w == 4 && r.h == 2, "scale 0.5 -> centred {2,1,4,2}");
    Ren_ScreenSubRect(W, H, 1.0f, &r);
    CHECK(r.x == 0 && r.y == 0 && r.w == 8 && r.h == 4, "scale 1.0 -> full frame");

    /* Out-of-range scale clamps to the pinned [0.5,1.0] bounds. */
    Ren_ScreenSubRect(W, H, 0.3f, &r);
    CHECK(r.w == 4 && r.h == 2, "scale below 0.5 clamps to 0.5");
    Ren_ScreenSubRect(W, H, 1.5f, &r);
    CHECK(r.w == 8 && r.h == 4, "scale above 1.0 clamps to 1.0");

    /* NULL out is a no-op (must not crash). */
    Ren_ScreenSubRect(W, H, 0.7f, 0);
    CHECK(1, "NULL sub-rect out is a safe no-op");
}

static void test_screen_ease(void)
{
    float n;

    printf("Screen Size animated-scale easing (:116309-116318):\n");
    /* nudge == 0: original skips the step; animated and nudge unchanged. */
    CHECK(nearly(Ren_ScreenScaleEase(1.0f, 0.5f, 0.0f, 0.016f, &n), 1.0f) && nearly(n, 0.0f),
          "nudge 0 leaves animated unchanged");

    /* Rising (+0.8) overshoot snaps to target and clears nudge. */
    CHECK(nearly(Ren_ScreenScaleEase(0.5f, 1.0f, 0.8f, 1.0f, &n), 1.0f) && nearly(n, 0.0f),
          "rising overshoot snaps to target, clears nudge");
    /* Rising partial step keeps easing. */
    CHECK(nearly(Ren_ScreenScaleEase(0.5f, 1.0f, 0.8f, 0.3f, &n), 0.74f) && nearly(n, 0.8f),
          "rising partial step eases, nudge retained");

    /* Falling (-0.8) undershoot snaps to target and clears nudge. */
    CHECK(nearly(Ren_ScreenScaleEase(1.0f, 0.5f, -0.8f, 1.0f, &n), 0.5f) && nearly(n, 0.0f),
          "falling undershoot snaps to target, clears nudge");
    /* Falling partial step keeps easing. */
    CHECK(nearly(Ren_ScreenScaleEase(1.0f, 0.5f, -0.8f, 0.3f, &n), 0.76f) && nearly(n, -0.8f),
          "falling partial step eases, nudge retained");
}

static void test_screen_flags(void)
{
    printf("0x41d8c0 statbar request recording (Scene_ScreenSizeFlags mirror):\n");
    Ren_Init();
    CHECK(Ren_ScreenSizeFlags() == -1, "no request before any set (reset)");
    Ren_SetScreenSizeFlags(1);
    CHECK(Ren_ScreenSizeFlags() == 1, "records index-5 request (1)");
    Ren_SetScreenSizeFlags(0);
    CHECK(Ren_ScreenSizeFlags() == 0, "records index-6 request (0)");
}

/* ------------------------------------------------------------------ */
/* Screen Size consumer wired into the frame (centred letterbox)       */
/* ------------------------------------------------------------------ */

static void fill_pass(Ren_DrawState *ds, void *user)
{
    int y;
    (void)user;
    for (y = ds->clipY0; y <= ds->clipY1; y++)
        Ren_DrawSolidSpan(ds, ds->clipX0, ds->clipX1, y, 0xAA);
}

static void test_letterbox_frame(void)
{
    uint8_t fb[8 * 4];
    const uint8_t want[8 * 4] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xAA, 0xAA, 0xAA, 0xAA, 0x00, 0x00,
        0x00, 0x00, 0xAA, 0xAA, 0xAA, 0xAA, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    Ren_Framebuffer f;

    memset(fb, 0, sizeof(fb));
    Ren_FramebufferBind(&f, fb, 8, 8, 4);
    Ren_Init();
    Ren_SetWorldPass(fill_pass, 0);
    Ren_SetScreenScale(0.5f);                  /* centred half-size sub-rect */
    Ren_RenderFrame(&f, 0, 0, 0x00);

    printf("frame at scale 0.5: world fills centred sub-rect, border stays clear:\n");
    dump("got", fb, (int)sizeof(fb));
    dump("want", want, (int)sizeof(want));
    CHECK(eq(fb, want, sizeof(fb)), "letterbox frame: centred sub-rect, clear border");

    /* Full-surface Z contract: only the sub-rect is cleared, at its offset. */
    {
        uint16_t zb[8 * 4];
        int x, y, ok = 1;
        memset(zb, 0, sizeof(zb));
        Ren_Init();
        Ren_SetWorldPass(fill_pass, 0);
        Ren_SetScreenScale(0.5f);
        Ren_RenderFrame(&f, zb, 8, 0x00);
        for (y = 0; y < 4; y++)
            for (x = 0; x < 8; x++) {
                int interior = (y >= 1 && y <= 2 && x >= 2 && x <= 5);
                uint16_t want_z = interior ? REN_Z_FAR : 0;
                if (zb[y * 8 + x] != want_z) ok = 0;
            }
        CHECK(ok, "letterbox Z: sub-rect cleared at offset, border untouched");
    }

    /* Stride != width: horizontal centring uses the pitch (DAT_006bc608). */
    {
        uint8_t fb2[8 * 4];
        const uint8_t want2[8 * 4] = {
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0xAA, 0xAA, 0xAA, 0xAA, 0x00, 0x00,
            0x00, 0x00, 0xAA, 0xAA, 0xAA, 0xAA, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        };
        Ren_Framebuffer g;
        memset(fb2, 0, sizeof(fb2));
        Ren_FramebufferBind(&g, fb2, 8, 6, 4);   /* stride 8, drawable width 6 */
        Ren_Init();
        Ren_SetWorldPass(fill_pass, 0);
        Ren_SetScreenScale(0.5f);
        Ren_RenderFrame(&g, 0, 0, 0x00);
        CHECK(eq(fb2, want2, sizeof(fb2)),
              "stride!=width: centring uses stride, drawable sub-rect stays in width");
    }

    /* scale 1.0 restores the full-frame frame (existing behaviour). */
    Ren_Init();
    Ren_SetWorldPass(fill_pass, 0);
    memset(fb, 0, sizeof(fb));
    Ren_RenderFrame(&f, 0, 0, 0x00);
    {
        int i, all_aa = 1;
        for (i = 0; i < (int)sizeof(fb); i++)
            if (fb[i] != 0xAA) all_aa = 0;
        CHECK(all_aa, "scale 1.0 (reset) fills the whole frame");
    }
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
    test_z_on_demand();
    test_fixed();             printf("\n");
    test_clampmax();          printf("\n");
    test_headless_pal();      printf("\n");
    test_frame();             printf("\n");
    test_tex_guards();        printf("\n");
    test_blit_gate();         printf("\n");
    test_present_gate_bridge(); printf("\n");
    test_screen_subrect();    printf("\n");
    test_screen_ease();       printf("\n");
    test_screen_flags();      printf("\n");
    test_letterbox_frame();   printf("\n");

    printf("=== %d checks, %d failures ===\n", checks, failures);
    return failures ? 1 : 0;
}
