/*
 * text.h — zero-copy SFD text fonts and indexed-8 bitmap string drawing.
 *
 * The HUD lane's Hud_DigitFont is deliberately digit-only. Menus, the console
 * overlay and any in-world text need the same `.sfd` sheet rules for an
 * arbitrary glyph range (fonts/scifnt.sfd, fonts/console.sfd), so this lane
 * parses a whole sheet and draws strings. Container rules are formats/sfd.md
 * §1/§5, the same ones Hud_DigitFontFromSFD uses:
 *
 *   { int32 count; int32 offset[count]; frames }
 *   frame = { int16 w, h, originX, originY; byte pixels[w*h] }
 *
 * Offsets are absolute from the blob start; pixel 0 is transparent (sfd.md
 * §1.4). The advance is the frame width, as DR_DrawFont uses (formats/sfd.md
 * §3). Glyph descriptors point into the blob (zero copy). A font carries an
 * `ownsBlob` flag: Text_FontLoad owns and frees its blob; a font parsed by the
 * caller with Text_FontFromSFD never frees the caller's memory.
 *
 * TEXT_MAX_GLYPHS is 256: a sheet with more glyphs exposes only the first 256
 * (the headers of the retail text fonts are within this).
 *
 * Provenance: spec-derived (GPL v2 posture), from sfd.md.
 */
#ifndef TNP_TEXT_H
#define TNP_TEXT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TEXT_MAX_GLYPHS 256

typedef struct TextGlyph {
    const uint8_t *pixels;   /* width*height, 0 = transparent */
    int            width;
    int            height;
    int            originX;
    int            originY;
} TextGlyph;

typedef struct TextFont {
    const void *blob;        /* owned when loaded by Text_FontLoad */
    size_t      size;
    int         count;
    int         firstChar;   /* code point of glyphs[0] */
    int         lineHeight;  /* max glyph height */
    int         ownsBlob;    /* 1 only when Text_FontLoad allocated it */
    TextGlyph   glyphs[TEXT_MAX_GLYPHS];
} TextFont;

/* Parse an uncompressed .sfd sheet. `firstChar` is the sheet's first glyph
 * (0x20 for a text font, '0' for a digit font). Returns 1 on success. */
int  Text_FontFromSFD(const void *blob, size_t size, int firstChar,
                      TextFont *out);

/* Load a font through the resource layer (RLE already decompressed) and parse
 * it. The font owns the blob until Text_FontFree. `out` must be zeroed before
 * the first load; do not load into a font that already owns a blob without
 * freeing it first (the loader replaces the struct). Returns 1 on success. */
int  Text_FontLoad(const char *resourceName, int firstChar, TextFont *out);
void Text_FontFree(TextFont *font);

/* Width of `s` in pixels (advance = glyph width; '\n' resets). */
int  Text_Measure(const char *s, const TextFont *font);

/* Draw `s` with its top-left at (x,y). Glyph pixels are written as their own
 * value when ink < 0, else as `ink`. Never writes outside [0,w) x [0,h).
 * Newlines reset x and advance y by the font line height. Returns pixels
 * written. An unknown glyph advances by one pixel and draws nothing. */
int  Text_Draw(uint8_t *fb, int w, int h, int x, int y, const char *s,
               const TextFont *font, int ink);

#ifdef __cplusplus
}
#endif

#endif /* TNP_TEXT_H */
