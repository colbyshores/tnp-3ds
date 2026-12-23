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
 * LIFETIME. Sheets live in the shared sheet cache (sprite.h Sprite_Acquire), so the
 * pixels handed back are good until the next glyph is asked for.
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

/* The frame's sheet. A name with a directory is a complete resource path (the
 * status-bar art and fonts); a SEQ base name becomes "sprites\\<name>.sfd". */
static const Sprite *glyph_sheet(const Hud_IconFrame *frame)
{
    const Sprite *s;
    char          path[128];
    size_t        pos = 0;

    if (Sprite_Cached(frame->sheet, &s))
        return s;
    path[0] = '\0';
    if (strchr(frame->sfd, '\\') != NULL) {
        glyph_append(path, sizeof path, &pos, frame->sfd);
    } else {
        glyph_append(path, sizeof path, &pos, HUD_GLYPH_SFD_DIR);
        glyph_append(path, sizeof path, &pos, frame->sfd);
        glyph_append(path, sizeof path, &pos, HUD_GLYPH_SFD_EXT);
    }
    return Sprite_Acquire(frame->sheet, path);
}

int Hud_DefaultGlyphProvider(void *user, const Hud_IconFrame *frame, Hud_Glyph *out)
{
    const Sprite *s;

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
    s = glyph_sheet(frame);
    if (s == NULL) {
        return 1;   /* sheet missing / no pack -> caller placeholder */
    }
    if (!Hud_GlyphFromSprite(s, frame->sfdFrameIndex, out)) {
        return 1;   /* frame index out of range -> caller placeholder */
    }
    return 0;
}

void Hud_Glyphs_Reset(void)
{
    Sprite_FlushCache();
}
