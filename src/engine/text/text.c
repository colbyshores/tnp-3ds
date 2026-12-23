/*
 * text.c — see text.h. Zero-copy .sfd text fonts.
 *
 * Provenance: spec-derived (GPL v2 posture), see text.h.
 */
#include "text.h"

#include "resource.h"
#include <string.h>

static int text_le16s(const uint8_t *p)
{
    return (int)(int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int32_t text_le32(const uint8_t *p)
{
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                     ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

int Text_FontFromSFD(const void *blob, size_t size, int firstChar,
                     TextFont *out)
{
    const uint8_t *b = (const uint8_t *)blob;
    int32_t count, i;

    if (b == NULL || out == NULL || size < 8)
        return 0;
    count = text_le32(b);
    if (count < 1 || count > 4096)
        return 0;
    if ((size_t)(4 + 4 * count) > size)
        return 0;

    out->blob = blob;
    out->size = size;
    out->firstChar = firstChar;
    out->count = 0;
    out->lineHeight = 0;
    out->ownsBlob = 0;               /* caller-owned until FontLoad says otherwise */

    for (i = 0; i < count && i < TEXT_MAX_GLYPHS; i++) {
        int32_t off = text_le32(b + 4 + 4 * i);
        int     gw, gh, ox, oy;

        if (off < 0 || (size_t)off + 8 > size)
            return 0;
        gw = text_le16s(b + off);
        gh = text_le16s(b + off + 2);
        ox = text_le16s(b + off + 4);
        oy = text_le16s(b + off + 6);
        if (gw < 0 || gh < 0)
            return 0;
        if ((size_t)off + 8 + (size_t)gw * (size_t)gh > size)
            return 0;
        out->glyphs[i].pixels  = b + off + 8;
        out->glyphs[i].width   = gw;
        out->glyphs[i].height  = gh;
        out->glyphs[i].originX = ox;
        out->glyphs[i].originY = oy;
        if (gh > out->lineHeight)
            out->lineHeight = gh;
    }
    out->count = (int)(count < TEXT_MAX_GLYPHS ? count : TEXT_MAX_GLYPHS);
    if (out->lineHeight <= 0)
        out->lineHeight = 1;
    return 1;
}

int Text_FontLoad(const char *resourceName, int firstChar, TextFont *out)
{
    void  *buf = NULL;
    size_t len = 0;

    if (out == NULL || resourceName == NULL)
        return 0;
    if (Resource_LoadFile(resourceName, &buf, &len) != RESOURCE_OK || buf == NULL)
        return 0;
    if (!Text_FontFromSFD(buf, len, firstChar, out)) {
        Resource_Free(buf);
        memset(out, 0, sizeof(*out));   /* no dangling blob on failure */
        return 0;
    }
    out->blob = buf;
    out->ownsBlob = 1;
    return 1;
}

void Text_FontFree(TextFont *font)
{
    if (font == NULL)
        return;
    if (font->blob != NULL && font->ownsBlob)
        Resource_Free((void *)font->blob);
    font->blob = NULL;
    font->ownsBlob = 0;
    font->size = 0;
    font->count = 0;
}

int Text_Measure(const char *s, const TextFont *font)
{
    int line = 0, best = 0;

    if (s == NULL || font == NULL)
        return 0;
    for (; *s != '\0'; s++) {
        int idx;
        if (*s == '\n') {
            if (line > best) best = line;
            line = 0;
            continue;
        }
        idx = (unsigned char)*s - font->firstChar;
        if (idx >= 0 && idx < font->count)
            line += font->glyphs[idx].width;
        else
            line += 1;
    }
    return line > best ? line : best;
}

int Text_Draw(uint8_t *fb, int w, int h, int x, int y, const char *s,
              const TextFont *font, int ink)
{
    int drawn = 0, startX = x;

    if (fb == NULL || s == NULL || font == NULL)
        return 0;
    for (; *s != '\0'; s++) {
        const TextGlyph *g;
        int idx, gy, gx;

        if (*s == '\n') {
            x = startX;
            y += font->lineHeight;
            continue;
        }
        idx = (unsigned char)*s - font->firstChar;
        if (idx < 0 || idx >= font->count) {
            x += 1;
            continue;
        }
        g = &font->glyphs[idx];
        for (gy = 0; gy < g->height; gy++) {
            int py = y + gy;
            if (py < 0 || py >= h)
                continue;
            for (gx = 0; gx < g->width; gx++) {
                uint8_t px = g->pixels[gy * g->width + gx];
                int     pxx = x + gx;
                if (px == 0 || pxx < 0 || pxx >= w)
                    continue;
                fb[py * w + pxx] = (uint8_t)(ink >= 0 ? ink : px);
                drawn++;
            }
        }
        x += g->width;
    }
    return drawn;
}
