/*
 * hud_glyphs_test.c — the default HUD glyph provider (sprite/SFD lane).
 *
 * Links hud_glyphs.c + the real sprite.c over the PAL/Resource stubs in
 * frames_stubs.c. The frame->glyph mapping is exercised against a blob-loaded
 * Sprite (Sprite_LoadSFDBlob) so it needs no mounted pack; the provider's
 * "sheet unavailable" path is exercised with no data directory set (every
 * Resource_LoadFile fails), which is exactly what the caller sees when a frame's
 * `.sfd` is missing — it must return nonzero so Hud_DrawIcon draws the placeholder.
 *
 * Provenance: original.
 */
#include "hud_glyphs.h"

#include "render/sprite/sprite.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *g_frames_data_dir;   /* frames_stubs.c */
extern const void *g_stub_blob;
extern size_t      g_stub_size;
extern int         g_stub_loads;

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static void put_le32(uint8_t *p, int v)
{
    p[0] = (uint8_t)(v); p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put_le16(uint8_t *p, int v)
{
    p[0] = (uint8_t)(v); p[1] = (uint8_t)(v >> 8);
}

/*
 * A two-frame sheet: frame 0 = 4x4 (all index 5), frame 1 = 2x3 (all index 6).
 * Layout (formats/sfd.md §1): {count; off[2]; frame0; frame1}, offsets absolute.
 */
static uint8_t *make_sheet(size_t *out_size)
{
    /* off0 = 4 + 4*2 = 12; frame0 = 8 + 16 = 24 -> off1 = 36; frame1 = 8 + 6 = 14 -> 50 */
    size_t size = 50;
    uint8_t *b = (uint8_t *)calloc(size, 1);
    size_t i;
    put_le32(b + 0, 2);          /* frameCount */
    put_le32(b + 4, 12);         /* frameOffset[0] */
    put_le32(b + 8, 36);         /* frameOffset[1] */
    put_le16(b + 12, 4); put_le16(b + 14, 4); put_le16(b + 16, 0); put_le16(b + 18, 0);
    for (i = 0; i < 16; i++) b[20 + i] = 5;
    put_le16(b + 36, 2); put_le16(b + 38, 3); put_le16(b + 40, 1); put_le16(b + 42, 2);
    for (i = 0; i < 6; i++) b[44 + i] = 6;
    *out_size = size;
    return b;
}

static void test_glyph_from_sprite(void)
{
    size_t size = 0;
    uint8_t *blob = make_sheet(&size);
    Sprite *s = Sprite_LoadSFDBlob(blob, size);
    Hud_Glyph g;

    printf("hud_glyphs: frame->glyph mapping (blob-loaded sheet)\n");
    check(s != NULL, "Sprite_LoadSFDBlob parses the synthetic sheet");
    if (s == NULL) { free(blob); return; }

    check(Hud_GlyphFromSprite(s, 0, &g) && g.width == 4 && g.height == 4 &&
          g.pixels != NULL && g.pixels[0] == 5,
          "frame 0 -> 4x4 glyph, own pixel value preserved");
    check(Hud_GlyphFromSprite(s, 1, &g) && g.width == 2 && g.height == 3 &&
          g.pixels[0] == 6,
          "frame 1 -> 2x3 glyph");
    /* The provider carries the frame's signed anchor through to the glyph so the
     * draw path can subtract it (formats/sfd.md §1.5). Frame 1 has origin (1,2). */
    check(Hud_GlyphFromSprite(s, 1, &g) && g.originX == 1 && g.originY == 2,
          "frame 1 -> glyph carries origin (1,2)");
    check(Hud_GlyphFromSprite(s, 0, &g) && g.originX == 0 && g.originY == 0,
          "frame 0 -> glyph origin (0,0)");
    check(Hud_GlyphFromSprite(s, 2, &g) == 0 && g.pixels == NULL,
          "out-of-range frame -> failure, glyph cleared");
    check(Hud_GlyphFromSprite(NULL, 0, &g) == 0, "NULL sprite -> failure");
    check(Hud_GlyphFromSprite(s, 0, NULL) == 0, "NULL out -> failure (no crash)");

    Sprite_Free(s);
    free(blob);
}

static void test_provider_unavailable(void)
{
    Hud_IconFrame fr;
    Hud_Glyph g;

    printf("hud_glyphs: provider unavailable paths (no pack)\n");
    g_frames_data_dir = NULL;   /* every Resource_LoadFile fails */

    /* Valid frame but the sheet cannot be loaded -> nonzero, glyph untouched. */
    memset(&fr, 0, sizeof fr);
    fr.valid = 1; fr.sfdFrameIndex = 0; strcpy(fr.sfd, "NoSuchSheet");
    g.pixels = NULL; g.width = 0; g.height = 0;
    check(Hud_DefaultGlyphProvider(NULL, &fr, &g) != 0 && g.pixels == NULL,
          "missing .sfd -> provider fails, glyph left empty");

    /* Invalid frame -> nonzero without touching the sprite lane. */
    memset(&fr, 0, sizeof fr);
    fr.valid = 0;
    check(Hud_DefaultGlyphProvider(NULL, &fr, &g) != 0, "invalid frame -> provider fails");

    /* NULL frame / NULL out are safe. */
    check(Hud_DefaultGlyphProvider(NULL, NULL, &g) != 0, "NULL frame -> provider fails");
    check(Hud_DefaultGlyphProvider(NULL, &fr, NULL) != 0, "NULL out -> provider fails");

    Hud_Glyphs_Reset();   /* idempotent, frees nothing loaded */
    check(1, "Hud_Glyphs_Reset is safe with an empty cache");
}

/* The build sets SPRITE_CACHE_BYTES to 120: two 50-byte sheets fit, a third does not. */
static void test_sheet_cache(void)
{
    size_t        size = 0;
    uint8_t      *blob = make_sheet(&size);
    const Sprite *a, *hit;

    printf("hud_glyphs: sheet cache (budget %u bytes)\n", (unsigned)SPRITE_CACHE_BYTES);
    Sprite_FlushCache();
    g_stub_loads = 0;

    check(Sprite_Acquire(7, "missing") == NULL && Sprite_Acquire(7, "missing") == NULL &&
          g_stub_loads == 1, "a failed load is remembered");
    check(Sprite_Cached(7, &hit) == 1 && hit == NULL, "known-bad key reports NULL");
    Sprite_FlushCache();
    check(Sprite_Cached(7, &hit) == 0, "flush forgets failures");

    g_stub_blob = blob; g_stub_size = size; g_stub_loads = 0;
    a = Sprite_Acquire(-1, "default");
    check(a != NULL && Sprite_Acquire(-1, "default") == a && g_stub_loads == 1,
          "second acquire of a key loads nothing");
    check(Sprite_Acquire(1, "one") != NULL && Sprite_CacheBytes() == 100, "two sheets held");
    (void)Sprite_Cached(-1, &hit);                 /* -1 is now the most recent */
    check(Sprite_Acquire(2, "two") != NULL && Sprite_CacheBytes() == 100,
          "third sheet stays inside the budget");
    check(Sprite_Cached(-1, &hit) == 1 && hit == a, "recently used sheet survives");
    check(Sprite_Cached(1, &hit) == 0, "least recently used sheet was evicted");
    check(Sprite_Acquire(SPRITE_SHEET_KEYS, "x") == NULL && g_stub_loads == 3,
          "out-of-range key is refused without a load");
    Sprite_FlushCache();
    check(Sprite_CacheBytes() == 0, "flush releases everything");
    g_stub_blob = NULL;
    free(blob);
}

int main(void)
{
    test_glyph_from_sprite();
    test_provider_unavailable();
    test_sheet_cache();
    printf("\nhud_glyphs: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
