/*
 * fb.c — INDEX8 framebuffer abstraction (see fb.h).
 *
 * No libc beyond the headers included through fb.h; the clear is an explicit
 * byte loop so this object emits no memcpy/memset (engine boundary rule,
 * src/engine/Makefile `boundary`).
 *
 * Provenance: spec-derived (GPL v2 posture), see fb.h.
 */
#include "fb.h"

void Ren_FramebufferBind(Ren_Framebuffer *fb, uint8_t *pixels,
                         int stride, int width, int height)
{
    if (!fb)
        return;
    fb->pixels = pixels;
    fb->stride = stride;
    fb->width  = width;
    fb->height = height;
}

pal_result Ren_FramebufferFromPal(Ren_Framebuffer *fb)
{
    uint8_t *pixels = 0;
    int stride = 0;
    int height = 0;
    pal_result r;

    if (!fb)
        return PAL_ERROR;
    r = PAL_Video_GetFramebuffer(&pixels, &stride, &height);
    if (r != PAL_OK) {
        fb->pixels = 0;
        fb->stride = 0;
        fb->width  = 0;
        fb->height = 0;
        return r;
    }
    fb->pixels = pixels;
    fb->stride = stride;
    fb->width  = stride;   /* the PAL surface has no letterbox sub-rect yet */
    fb->height = height;
    return PAL_OK;
}

void Ren_Clear(const Ren_Framebuffer *fb, uint8_t index)
{
    int y, x;

    if (!fb || !fb->pixels)
        return;
    for (y = 0; y < fb->height; y++) {
        uint8_t *row = fb->pixels + (size_t)y * (size_t)fb->stride;
        for (x = 0; x < fb->width; x++)
            row[x] = index;
    }
}
