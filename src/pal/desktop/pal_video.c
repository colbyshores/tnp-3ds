/*
 * pal_video.c — desktop framebuffer backend (SDL2).
 *
 * The engine is a software rasteriser that writes 8-bit palette indices straight
 * into the surface (renderer.md §4). SDL2 models this exactly with an INDEX8
 * SDL_Surface plus an SDL_Palette: the rasteriser writes surface->pixels at
 * surface->pitch, and present blits the indexed surface to the window (SDL
 * applies the palette during the blit). When no display is available the backend
 * runs offscreen (SDL_CreateRGBSurfaceWithFormat needs no window), so the
 * rasteriser still has a real surface to write into in a headless build.
 *
 * Provenance: GPL-derived names and roles (hexen2, see src/pal/README.md); original code.
 */
#include "pal.h"
#include "pal_video.h"

#include <stdlib.h>
#include <string.h>

#ifdef PAL_HAVE_SDL2
#include <SDL.h>
#endif

typedef struct {
    int width, height, stride;
    uint8_t *pixels;      /* 8-bit indexed pixels the engine writes directly */
#ifdef PAL_HAVE_SDL2
    SDL_Surface *surface; /* INDEX8 surface owning `pixels` */
    SDL_Window  *window;  /* NULL when offscreen */
    SDL_Surface *scratch;               /* the frame in the window's pixel format */
    SDL_Palette *palette;
#endif
    pal_mode modes[32];
    int nmodes;
    int inited;
} pal_video_state;

static pal_video_state vid;

/*
 * Presentation flip/blit gate — the retail DAT_0051b830 analogue (see pal.h for
 * the full evidence map). Retail init is 1 (FUN_004a4200 :134282); the value is
 * 0 (plain blit) or 1 (flip the overlay surface). On SDL both present
 * identically (SDL has no page-flip), so this is stored state read by
 * PAL_Video_Update to keep the seam traced, not an invented visual.
 */
static int g_present_blit_gate = 1;

void PAL_Present_SetBlitGate(int gate)
{
    /* Retail reads DAT_0051b830 as `!= 0`; normalize to a clean 0/1. */
    g_present_blit_gate = gate ? 1 : 0;
}

int PAL_Present_GetBlitGate(void)
{
    return g_present_blit_gate;
}

/*
 * The retail DAT_00692724 auto-detect ("does this mode support overlay blits").
 * Pinned to 1 for this backend: the SDL desktop path is the software path (no
 * Direct3D device, no overlay surface), and the software branches of the video
 * init set DAT_00692724 = 1 (FUN_004a4200 :134283, FUN_004a4310 :134372). The
 * accelerated branch (FUN_004a4310 :134378-134382) clears it to 0 only when the
 * D3D device caps byte reports both bit3 and bit7 (FUN_00403f30) — a query with
 * no SDL equivalent, so it is not reachable here. See pal.h.
 */
int PAL_Video_SupportsOverlayBlits(void)
{
    return 1;
}

/* A neutral grayscale ramp so an unset palette still shows something. */
#ifdef PAL_HAVE_SDL2
static void default_palette(uint8_t *rgb)
{
    for (int i = 0; i < 256; i++) {
        rgb[i * 3 + 0] = (uint8_t)i;
        rgb[i * 3 + 1] = (uint8_t)i;
        rgb[i * 3 + 2] = (uint8_t)i;
    }
}

static void video_apply_palette(const uint8_t *rgb)
{
    if (!vid.palette)
        return;
    SDL_Color colors[256];
    for (int i = 0; i < 256; i++) {
        colors[i].r = rgb[i * 3 + 0];
        colors[i].g = rgb[i * 3 + 1];
        colors[i].b = rgb[i * 3 + 2];
        colors[i].a = 255;
    }
    SDL_SetPaletteColors(vid.palette, colors, 0, 256);
}

static int video_make_surface(int w, int h)
{
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 8, SDL_PIXELFORMAT_INDEX8);
    if (!s)
        return 0;
    vid.palette = SDL_AllocPalette(256);
    if (vid.palette) {
        SDL_SetSurfacePalette(s, vid.palette);
        uint8_t rgb[768];
        default_palette(rgb);
        video_apply_palette(rgb);
    }
    vid.surface = s;
    vid.pixels = (uint8_t *)s->pixels;
    vid.stride = s->pitch;
    vid.width = w;
    vid.height = h;
    return 1;
}
#endif /* PAL_HAVE_SDL2 */

#ifdef PAL_HAVE_SDL2
/* PORT DECISION: the picture is shown 4:3, as monitors of 1997 showed 320x200, and the
 * window opens at the largest whole multiple of 320x240 that leaves a margin on the desktop.
 * It can be resized; Alt+Enter switches to the full desktop and back. */
static void window_size(int *w, int *h)
{
    SDL_Rect r;
    int      k = 1;

    if (SDL_GetDisplayUsableBounds(0, &r) == 0)
        while (320 * (k + 1) <= r.w * 9 / 10 && 240 * (k + 1) <= r.h * 9 / 10)
            k++;
    *w = 320 * k;
    *h = 240 * k;
}

/* The largest 4:3 rectangle in the middle of a w*h window. */
static SDL_Rect picture_rect(int w, int h)
{
    SDL_Rect r;

    r.w = (w * 3 > h * 4) ? h * 4 / 3 : w;
    r.h = (w * 3 > h * 4) ? h : w * 3 / 4;
    r.w = r.w < 1 ? 1 : r.w;            /* a window one pixel wide or high */
    r.h = r.h < 1 ? 1 : r.h;
    r.x = (w - r.w) / 2;
    r.y = (h - r.h) / 2;
    return r;
}

struct SDL_Window *pal_video_window(void) { return vid.window; }

void pal_video_picture_size(int *w, int *h)
{
    SDL_Rect r;

    *w = 640;
    *h = 480;
    if (vid.window != NULL && (SDL_GetWindowFlags(vid.window) & SDL_WINDOW_OPENGL))
        SDL_GL_GetDrawableSize(vid.window, w, h);
    r = picture_rect(*w, *h);
    *w = r.w;
    *h = r.h;
}

struct SDL_Window *pal_video_window_for_gl(int gl)
{
    Uint32 flags;
    int    x, y, w, h;

    if (vid.window == NULL)
        return NULL;
    flags = SDL_GetWindowFlags(vid.window);
    if (!(flags & SDL_WINDOW_OPENGL) == !gl)
        return vid.window;
    SDL_GetWindowPosition(vid.window, &x, &y);
    SDL_GetWindowSize(vid.window, &w, &h);
    SDL_DestroyWindow(vid.window);
    vid.window = SDL_CreateWindow("Take No Prisoners", x, y, w, h,
                                  (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) |
                                      SDL_WINDOW_RESIZABLE | (gl ? SDL_WINDOW_OPENGL : 0u));
    if (vid.window == NULL && gl)                      /* no OpenGL here: as it was */
        vid.window = SDL_CreateWindow("Take No Prisoners", x, y, w, h,
                                      (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) |
                                          SDL_WINDOW_RESIZABLE);
    return vid.window;
}

void PAL_Desktop_ToggleFullscreen(void)
{
    if (vid.window != NULL)
        SDL_SetWindowFullscreen(vid.window, (SDL_GetWindowFlags(vid.window) & SDL_WINDOW_FULLSCREEN_DESKTOP)
                                                ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
}
#endif

pal_result PAL_Video_Init(int width, int height, int fullscreen)
{
    memset(&vid, 0, sizeof(vid));
#ifdef PAL_HAVE_SDL2
    Uint32 flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE;
    int    winW, winH;

    window_size(&winW, &winH);
    if (fullscreen)
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    /* A window is best-effort: a headless host has no display, in which case we
     * still create an offscreen INDEX8 surface so the rasteriser works. */
    vid.window = SDL_CreateWindow("Take No Prisoners",
                                  SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  winW, winH, flags);
    if (!video_make_surface(width, height)) {
        if (vid.window) SDL_DestroyWindow(vid.window);
        vid.window = NULL;
        return PAL_ERROR;
    }
#else
    (void)fullscreen;
    vid.width = width;
    vid.height = height;
    vid.stride = width;
    vid.pixels = (uint8_t *)calloc((size_t)width * (size_t)height, 1);
    if (!vid.pixels)
        return PAL_ERROR;
#endif
    vid.inited = 1;
    return PAL_OK;
}

void PAL_Video_Shutdown(void)
{
    if (!vid.inited)
        return;
#ifdef PAL_HAVE_SDL2
    PAL_Gpu_Close();
    if (vid.surface) SDL_FreeSurface(vid.surface);
    if (vid.palette) SDL_FreePalette(vid.palette);
    if (vid.window)  SDL_DestroyWindow(vid.window);
    if (vid.scratch) SDL_FreeSurface(vid.scratch);
    vid.scratch = NULL;
    vid.surface = NULL; vid.palette = NULL; vid.window = NULL;
    vid.pixels = NULL;
#else
    free(vid.pixels);
    vid.pixels = NULL;
#endif
    vid.inited = 0;
}

void PAL_Video_Show(int visible)
{
    if (!vid.inited)
        return;
#ifdef PAL_HAVE_SDL2
    if (!vid.window)
        return; /* offscreen/headless: nothing to show */
    if (visible)
        SDL_ShowWindow(vid.window);
    else
        SDL_HideWindow(vid.window);
#else
    (void)visible;
#endif
}

int PAL_Video_ListModes(pal_mode *out, int max)
{
    if (!vid.inited || !out || max <= 0)
        return 0;
#ifdef PAL_HAVE_SDL2
    int n = SDL_GetNumDisplayModes(0);
    int count = 0;
    for (int i = 0; i < n && count < max; i++) {
        SDL_DisplayMode dm;
        if (SDL_GetDisplayMode(0, i, &dm) != 0)
            continue;
        /* The engine is 8-bit indexed regardless of the desktop's native depth. */
        out[count].width = dm.w;
        out[count].height = dm.h;
        out[count].bpp = 8;
        /* remember the mode so SetMode can rebuild the surface */
        if (vid.nmodes < (int)(sizeof(vid.modes) / sizeof(vid.modes[0])))
            vid.modes[vid.nmodes++] = out[count];
        count++;
    }
    return count;
#else
    /* Headless: expose the original's canonical mode set (PROJECT-SPEC §4.1). */
    static const pal_mode base[] = {
        {320, 200, 8}, {320, 400, 8}, {640, 400, 8}, {640, 480, 8}, {800, 600, 8}
    };
    int count = 0;
    for (int i = 0; i < (int)(sizeof(base) / sizeof(base[0])) && count < max; i++) {
        out[count++] = base[i];
        if (vid.nmodes < (int)(sizeof(vid.modes) / sizeof(vid.modes[0])))
            vid.modes[vid.nmodes++] = base[i];
    }
    return count;
#endif
}

pal_result PAL_Video_SetMode(int modeIndex)
{
    if (!vid.inited)
        return PAL_NOTREADY;
    if (modeIndex < 0 || modeIndex >= vid.nmodes)
        return PAL_ERROR;
    int w = vid.modes[modeIndex].width;
    int h = vid.modes[modeIndex].height;
#ifdef PAL_HAVE_SDL2
    uint8_t saved[768];
    /* preserve the current palette across the surface rebuild */
    if (vid.palette) {
        for (int i = 0; i < 256; i++) {
            saved[i * 3 + 0] = vid.palette->colors[i].r;
            saved[i * 3 + 1] = vid.palette->colors[i].g;
            saved[i * 3 + 2] = vid.palette->colors[i].b;
        }
    } else {
        default_palette(saved);
    }
    if (vid.surface) SDL_FreeSurface(vid.surface);
    if (vid.palette) SDL_FreePalette(vid.palette);
    vid.surface = NULL; vid.palette = NULL;
    if (!video_make_surface(w, h))
        return PAL_ERROR;
    video_apply_palette(saved);
    /* the window keeps its size: a mode changes the resolution of the picture */
#else
    free(vid.pixels);
    vid.stride = w;
    vid.width = w;
    vid.height = h;
    vid.pixels = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
    if (!vid.pixels)
        return PAL_ERROR;
#endif
    return PAL_OK;
}

pal_result PAL_Video_GetFramebuffer(uint8_t **pixels, int *stride, int *height)
{
    if (!vid.inited || !vid.pixels)
        return PAL_NOTREADY;
    if (pixels) *pixels = vid.pixels;
    if (stride) *stride = vid.stride;
    if (height) *height = vid.height;
    return PAL_OK;
}

/*
 * Screen Size letterbox present (FUN_00486670 :116321-116330 centring). Clear the
 * whole framebuffer to `bg` (the letterbox border), then copy the packed source
 * 1:1 into the framebuffer at (x,y). No resampling — the source is a 1:1 window
 * of the surface, exactly as the retail /2 centring implies. At scale 1.0 the
 * caller passes the full surface, so the clear is fully overwritten (identical to
 * a plain full present). See pal.h.
 */
pal_result PAL_Video_PresentSubRect(const uint8_t *src, int srcW, int srcH,
                                    int x, int y, uint8_t bg)
{
    int row, col;

    if (!vid.inited || !vid.pixels)
        return PAL_NOTREADY;
    if (!src)
        return PAL_NOTREADY;

    /* Letterbox border: clear the full surface, then overwrite the sub-rect. */
    for (row = 0; row < vid.height; row++)
        memset(vid.pixels + (size_t)row * (size_t)vid.stride, bg,
               (size_t)vid.width);

    for (row = 0; row < srcH; row++) {
        int dy = y + row;
        if (dy < 0 || dy >= vid.height)
            continue;
        for (col = 0; col < srcW; col++) {
            int dx = x + col;
            if (dx < 0 || dx >= vid.width)
                continue;
            vid.pixels[(size_t)dy * (size_t)vid.stride + (size_t)dx] =
                src[(size_t)row * (size_t)srcW + (size_t)col];
        }
    }
    return PAL_OK;
}

pal_result PAL_Video_SetPalette(const uint8_t *rgb)
{
    if (!vid.inited || !rgb)
        return PAL_NOTREADY;
#ifdef PAL_HAVE_SDL2
    video_apply_palette(rgb);
#endif
    return PAL_OK;
}

void PAL_Video_Update(void)
{
    if (!vid.inited)
        return;
    /*
     * Retail DAT_0051b830 selects flip (1) vs blit (0) here (FUN_00403d30/d80/da0 plus
     * the FUN_004a4680 presentation read). SDL's window-surface present is always a blit, so both gate values
     * take this identical path; the read keeps the seam traced for a flip-capable
     * backend (see pal.h). No visual difference is invented on SDL.
     */
    (void)PAL_Present_GetBlitGate();
#ifdef PAL_HAVE_SDL2
    if (vid.surface && vid.palette) {
        uint8_t rgb[768];
        int     i;

        for (i = 0; i < 256; i++) {
            rgb[i * 3 + 0] = vid.palette->colors[i].r;
            rgb[i * 3 + 1] = vid.palette->colors[i].g;
            rgb[i * 3 + 2] = vid.palette->colors[i].b;
        }
        if (pal_gpu_show_plain(vid.pixels, vid.width, vid.height, vid.stride, rgb))
            return;
    }
    if (!vid.window || !vid.surface || (SDL_GetWindowFlags(vid.window) & SDL_WINDOW_HIDDEN))
        return; /* offscreen: nothing to present */
    {   /* asked for each time: a resize replaces the window's surface */
        SDL_Surface *win = SDL_GetWindowSurface(vid.window);
        SDL_Rect     r;

        if (win == NULL)
            return;
        if (vid.scratch == NULL || vid.scratch->format->format != win->format->format ||
            vid.scratch->w != vid.width || vid.scratch->h != vid.height) {
            SDL_FreeSurface(vid.scratch);          /* INDEX8 cannot be scaled directly */
            vid.scratch = SDL_CreateRGBSurfaceWithFormat(0, vid.width, vid.height,
                                                         win->format->BitsPerPixel, win->format->format);
        }
        if (vid.scratch == NULL || SDL_BlitSurface(vid.surface, NULL, vid.scratch, NULL) != 0)
            return;
        r = picture_rect(win->w, win->h);
        if (r.w != win->w || r.h != win->h)
            SDL_FillRect(win, NULL, 0);
        if (SDL_BlitScaled(vid.scratch, NULL, win, &r) == 0)
            SDL_UpdateWindowSurface(vid.window);
    }
#endif
}

void PAL_Video_SetPace(int refreshes) { (void)refreshes; }      /* SDL and the desktop pace it */
int PAL_Video_SecondScreen(int *width, int *height) { (void)width; (void)height; return 0; }
pal_result PAL_Video_PresentSecond(const uint8_t *src, int w, int h, int from, int to)
{ (void)src; (void)w; (void)h; (void)from; (void)to; return PAL_NOTAVAILABLE; }
void PAL_Video_SecondWait(void) { }

pal_result PAL_Video_ReadPixels(uint8_t *dst, int dstStride)
{
    if (!vid.inited || !vid.pixels || !dst)
        return PAL_NOTREADY;
    int rowbytes = vid.width < dstStride ? vid.width : dstStride;
    for (int y = 0; y < vid.height; y++)
        memcpy(dst + (size_t)y * (size_t)dstStride,
               vid.pixels + (size_t)y * (size_t)vid.stride,
               (size_t)rowbytes);
    return PAL_OK;
}

/* ------------------------------------------------------------------ */
/* x87 control-word bracket (renderer.md §3, §13.1)                    */
/* ------------------------------------------------------------------ */

/*
 * On x86 the original set 24-bit precision + round-chop for the render span and
 * restored 64-bit/nearest after (VID_BeginFrame/VID_EndFrame). On a non-x86
 * target there is no 24-bit precision mode and this is a documented no-op; the
 * rasteriser's float->int error budget must then be re-derived in integer
 * arithmetic (renderer.md §13.1). The engine calls these around the span either
 * way; only the effect differs.
 *
 * The fields that matter are the 16-bit x87 control-word fields fnstcw/fldcw
 * actually move (NOT the 32-bit _control87 abstract constants):
 *   Precision Control  bits 8-9   (mask 0x0300): 00=24-bit, 10=53-bit, 11=64-bit
 *   Rounding Control   bits 10-11 (mask 0x0C00): 00=nearest, 11=chop
 * Combined mask 0x0F00. The renderer's entry word is 0x037F (PC=11 64-bit,
 * RC=00 nearest, all exception masks set). Note raw 0x27F is 53-bit (PC=10),
 * NOT 64-bit; the 64-bit word is 0x37F.
 *   Begin: (0x037F & ~0x0F00) | 0x0C00 = 0x007F | 0x0C00 = 0x0C7F  (24-bit/chop)
 *   End:   (0x037F & ~0x0F00) | 0x0300 = 0x007F | 0x0300 = 0x037F  (64-bit/nearest)
 * Every other bit (the exception masks in bits 0-5) is preserved.
 */
#if defined(__i386__) || defined(__x86_64__)
static unsigned short pal_saved_cw;
void PAL_FpuBeginRender(void)
{
    /* PC=00 (24-bit), RC=11 (chop): from 0x037F -> 0x0C7F (renderer.md §3). */
    __asm__ __volatile__("fnstcw %0" : "=m"(pal_saved_cw));
    unsigned short cw = (unsigned short)((pal_saved_cw & ~0x0F00) | 0x0C00);
    __asm__ __volatile__("fldcw %0" : : "m"(cw));
}
void PAL_FpuEndRender(void)
{
    /* The original restored 64-bit/nearest (renderer.md §3), not the prior word;
     * rebuild that mode from the saved word so the exception masks survive.
     * From 0x037F -> 0x037F (PC=11 64-bit, RC=00 nearest). */
    unsigned short cw = (unsigned short)((pal_saved_cw & ~0x0F00) | 0x0300);
    __asm__ __volatile__("fldcw %0" : : "m"(cw));
}
#else
void PAL_FpuBeginRender(void) { /* no 24-bit precision mode on this arch */ }
void PAL_FpuEndRender(void)    { /* see README: re-derive fixed point in integers */ }
#endif
