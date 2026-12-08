/*
 * hud_glyphs.c — the default HUD icon glyph provider: turn a resolved
 * Hud_IconFrame (`.sfd` base name + frame index) into drawable pixels through the
 * existing sprite/SFD lane. No new asset format — the frame comes from
 * Sprite_LoadSFD + Sprite_GetFrame, exactly the chain the SEQ lane documents
 * (actor-defs.md §2: SEQ frame -> "sprites\<name>.sfd" -> frame record -> pixels).
 *
 * This unit is NOT platform-free: it links the sprite lane (Resource + PAL). It is
 * therefore compiled into the engine (the engine Makefile globs the hud C sources)
 * but NOT into the platform-free HUD selftest. The HUD lane reaches it only through the
 * Hud_IconGlyphProvider seam (hud_frames.h), so hud.c / hud_icons.c stay free of
 * the renderer.
 *
 * LIFETIME. Sprite_GetFrame hands back pixels that are owned by the Sprite (or by
 * the blob a blob-load borrowed). The provider must keep the Sprite alive at least
 * until the caller has blitted the glyph, so loaded sheets are cached here and
 * released only by Hud_Glyphs_Reset (process teardown / level change). The cache
 * is bounded; once full a new sheet is refused (the caller then draws the disclosed
 * placeholder) rather than evicting a sheet whose pixels a live draw may still
 * borrow.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only.
 */
#include "hud_glyphs.h"

#include "render/sprite/sprite.h"

#include <stddef.h>
#include <string.h>

/* The SEQ loader's own `.sfd` path construction (actor-defs.md §2,
 * tnp_decompiled.c:106907): "sprites\<name>.sfd". */
#define HUD_GLYPH_SFD_DIR "sprites\\"
#define HUD_GLYPH_SFD_EXT ".sfd"

#define HUD_GLYPH_CACHE 32

typedef struct Hud_GlyphCacheSlot {
    char    name[32];   /* the `.sfd` base name it was loaded under ("" = empty) */
    Sprite *sprite;     /* the loaded sheet (NULL = empty)                       */
} Hud_GlyphCacheSlot;

static Hud_GlyphCacheSlot g_cache[HUD_GLYPH_CACHE];

/*
 * Hud_GlyphFromSprite — fill *out from frame `frameIndex` of a loaded sheet.
 * Split out of the provider so the frame->glyph mapping (dimensions, pixel
 * pointer, index-0 transparency) is testable against a blob-loaded Sprite with no
 * mounted pack. Returns 1 on success, 0 on a bad handle/index/arg. The pixels
 * borrow the sheet and must not outlive it.
 */
int Hud_GlyphFromSprite(const Sprite *s, int frameIndex, Hud_Glyph *out)
{
    SpriteFrame sf;

    if (out == NULL) {
        return 0;
    }
    out->pixels = NULL;
    out->width  = 0;
    out->height = 0;
    out->originX = 0;
    out->originY = 0;
    if (s == NULL || frameIndex < 0) {
        return 0;
    }
    if (!Sprite_GetFrame(s, frameIndex, &sf)) {
        return 0;
    }
    if (sf.pixels == NULL || sf.width <= 0 || sf.height <= 0) {
        return 0;
    }
    out->pixels = sf.pixels;
    out->width  = sf.width;
    out->height = sf.height;
    /*
     * Carry the frame's signed anchor through to the glyph. The retail blitter
     * DR_Blit (FUN_00434510) places the frame top-left at (drawX - originX,
     * drawY - originY); Hud_DrawGlyph applies that subtraction, so the provider
     * only has to hand the anchor along (formats/sfd.md §1.5).
     */
    out->originX = sf.originX;
    out->originY = sf.originY;
    return 1;
}

/* Append src to dst at *pos, staying within cap. Hand-rolled so this unit adds no
 * libc string dependency beyond the allowlisted strcmp (matches the lane style). */
static void glyph_append(char *dst, size_t cap, size_t *pos, const char *src)
{
    size_t i = 0;
    while (src[i] != '\0' && *pos + 1 < cap) {
        dst[(*pos)++] = src[i++];
    }
    dst[*pos] = '\0';
}

/* Find a cached sheet by base name, or load and cache it. NULL on miss+failure. */
static Sprite *glyph_cache_get(const char *name)
{
    char path[128];
    size_t i, n, pos = 0;
    Sprite *s;

    if (name == NULL || name[0] == '\0') {
        return NULL;
    }
    for (i = 0; i < HUD_GLYPH_CACHE; i++) {
        if (g_cache[i].sprite != NULL && strcmp(g_cache[i].name, name) == 0) {
            return g_cache[i].sprite;
        }
    }

    /* Build "sprites\<name>.sfd" and load it through the resource layer. */
    n = strlen(name);
    if (sizeof path < 16 + n + 4 + 1) {   /* dir + name + ext + NUL headroom */
        return NULL;
    }
    path[0] = '\0';
    glyph_append(path, sizeof path, &pos, HUD_GLYPH_SFD_DIR);
    glyph_append(path, sizeof path, &pos, name);
    glyph_append(path, sizeof path, &pos, HUD_GLYPH_SFD_EXT);

    s = Sprite_LoadSFD(path);
    if (s == NULL) {
        return NULL;
    }
    /* Cache in the first free slot; if full, refuse (do not evict live pixels). */
    for (i = 0; i < HUD_GLYPH_CACHE; i++) {
        if (g_cache[i].sprite == NULL) {
            size_t copy = n;
            if (copy >= sizeof g_cache[i].name) {
                copy = sizeof g_cache[i].name - 1;
            }
            memcpy(g_cache[i].name, name, copy);
            g_cache[i].name[copy] = '\0';
            g_cache[i].sprite = s;
            return s;
        }
    }
    Sprite_Free(s);   /* cache full: release and report failure (placeholder) */
    return NULL;
}

int Hud_DefaultGlyphProvider(void *user, const Hud_IconFrame *frame, Hud_Glyph *out)
{
    Sprite *s;

    (void)user;
    if (out == NULL) {
        return 1;
    }
    out->pixels = NULL;
    out->width  = 0;
    out->height = 0;
    if (frame == NULL || !frame->valid || frame->sfd[0] == '\0') {
        return 1;
    }
    s = glyph_cache_get(frame->sfd);
    if (s == NULL) {
        return 1;   /* sheet missing / no pack / cache full -> caller placeholder */
    }
    if (!Hud_GlyphFromSprite(s, frame->sfdFrameIndex, out)) {
        return 1;   /* frame index out of range -> caller placeholder */
    }
    return 0;
}

void Hud_Glyphs_Reset(void)
{
    size_t i;
    for (i = 0; i < HUD_GLYPH_CACHE; i++) {
        if (g_cache[i].sprite != NULL) {
            Sprite_Free(g_cache[i].sprite);
            g_cache[i].sprite = NULL;
            g_cache[i].name[0] = '\0';
        }
    }
}
