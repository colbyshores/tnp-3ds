/*
 * glyphs_stubs.c — extra link stubs for hud_glyphs_test.
 *
 * The real sprite.c references Resource_StatusText (its load-error text) and
 * Ren_TextureInit (the Sprite_FrameToTexture path). hud_glyphs_test does not
 * exercise either, so they are stubbed here rather than dragging in resource.c /
 * span.c (and their zone/vpk dependencies). PAL + Resource_LoadFile/Free come
 * from frames_stubs.c.
 *
 * Provenance: original.
 */
#include "resource.h"   /* resource_result */
#include "span.h"       /* Ren_Texture     */

const char *Resource_StatusText(resource_result r)
{
    (void)r;
    return "stub";
}

void Ren_TextureInit(Ren_Texture *tex, const uint8_t *pixels,
                     int width, int height, int stride)
{
    (void)tex; (void)pixels; (void)width; (void)height; (void)stride;
}
