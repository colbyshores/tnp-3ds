/*
 * hud_glyphs.h — default HUD icon glyph provider (sprite/SFD lane).
 *
 * Implements the Hud_IconGlyphProvider seam (hud_frames.h) with the real sprite
 * path: a resolved Hud_IconFrame is loaded through Sprite_LoadSFD("sprites\<sfd>.sfd")
 * and its frame index decoded with Sprite_GetFrame. This is the "default glyph
 * provider" the HUD icon wiring installs; it is engine-only (links the renderer)
 * and is reached only through the function-pointer seam, so the platform-free HUD
 * compositor never links the sprite lane.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative.
 *
 * Provenance: original glue between hud_frames.h and the sprite reader.
 */
#ifndef TNP_HUD_GLYPHS_H
#define TNP_HUD_GLYPHS_H

#include "hud_frames.h"   /* Hud_IconFrame, Hud_Glyph */

struct Sprite;   /* render/sprite/sprite.h — opaque */

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The default provider. Returns 0 and fills out->pixels/width/height (index-0
 * transparent, pixels borrowed from the sheet cache until the next call) on success; returns nonzero
 * when the sheet cannot be loaded (no pack / unknown name) or the
 * frame index is out of range — the caller then draws the disclosed placeholder.
 * Matches the Hud_IconGlyphProvider signature exactly.
 */
int Hud_DefaultGlyphProvider(void *user, const Hud_IconFrame *frame, Hud_Glyph *out);

/*
 * Fill *out from frame `frameIndex` of an already-loaded sheet. Split out so the
 * frame->glyph mapping is testable with a blob-loaded Sprite (no mounted pack).
 * Returns 1 on success, 0 on a bad handle/index/arg. Pixels borrow the sheet.
 */
int Hud_GlyphFromSprite(const struct Sprite *s, int frameIndex, Hud_Glyph *out);

/* Release the shared sheet cache (Sprite_FlushCache). Idempotent. */
void Hud_Glyphs_Reset(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_GLYPHS_H */
