/*
 * pal_video.h - what pal_video.c and pal_gpu.c know of each other.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_DESKTOP_VIDEO_H
#define TNP_PAL_DESKTOP_VIDEO_H

#include <stdint.h>

struct SDL_Window;

/* The window, NULL without a display. */
struct SDL_Window *pal_video_window(void);
/* The window made again, with OpenGL or without: SDL cannot change it. */
struct SDL_Window *pal_video_window_for_gl(int gl);
/* The size of the 4:3 picture in it, in pixels. */
void pal_video_picture_size(int *w, int *h);

/* pal_gpu.c: shows the 8 bit picture. 0 = the chip is not in use. */
int pal_gpu_show_plain(const uint8_t *px, int w, int h, int stride, const uint8_t *palette);

#endif /* TNP_PAL_DESKTOP_VIDEO_H */
