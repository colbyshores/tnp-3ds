/*
 * pal_desktop.c — desktop backend: lifecycle, system services, timing, RNG.
 *
 * Backend choice rationale (see README): SDL2 for window/framebuffer/audio/input,
 * POSIX for file I/O and BSD sockets for the transport. When built without SDL2
 * (PAL_HAVE_SDL2 undefined) every SDL-backed path degrades to a headless no-op
 * so the library still compiles and links as a static archive — the interface
 * stays real, only the platform effect is absent.
 *
 * Provenance: GPL-derived name of the clock (hexen2, see src/pal/README.md); original code.
 */
#include "pal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#ifdef PAL_HAVE_SDL2
#include <SDL.h>
#endif

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

pal_result PAL_Init(void)
{
#ifdef PAL_HAVE_SDL2
    /* Video/audio are brought up by their own Init calls; only the video
     * subsystem needs SDL_Init here because SDL_OpenAudioDevice and the event
     * pump both assume the video/timer subsystems exist. */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0)
        return PAL_ERROR;
#endif
    return PAL_OK;
}

void PAL_Shutdown(void)
{
#ifdef PAL_HAVE_SDL2
    SDL_Quit();
#endif
}

/* ------------------------------------------------------------------ */
/* System services                                                     */
/* ------------------------------------------------------------------ */

/*
 * PAL_FatalError — platform half of Sys_Error (resource-layer.md §1.4). The
 * original flushed, showed a modal MessageBoxA and exit(1). On the desktop we
 * print to stderr and abort; a GUI dialog is deliberately not shown because a
 * headless/CI build must not block. The engine never expects a return.
 */
void PAL_FatalError(const char *msg)
{
    fflush(stdout);
    fprintf(stderr, "Fatal Error...Shutting down\n%s\n", msg ? msg : "(null)");
    fflush(stderr);
    abort();
}

/* PAL_Log — platform half of Sys_Log (resource-layer.md §1.4). */
void PAL_Log(const char *msg)
{
    if (!msg)
        return;
#ifdef PAL_HAVE_SDL2
    SDL_Log("%s", msg);
#else
    fputs(msg, stderr);
    fputc('\n', stderr);
#endif
}

/* ------------------------------------------------------------------ */
/* Timing                                                              */
/* ------------------------------------------------------------------ */

#ifdef PAL_HAVE_SDL2
static double pal_time_base_ticks = 0.0;
static double pal_tick_freq = 0.0;
#endif

double PAL_Time_Seconds(void)
{
#ifdef PAL_HAVE_SDL2
    if (pal_tick_freq == 0.0) {
        pal_tick_freq = (double)SDL_GetPerformanceFrequency();
        pal_time_base_ticks = (double)SDL_GetPerformanceCounter();
    }
    return ((double)SDL_GetPerformanceCounter() - pal_time_base_ticks) / pal_tick_freq;
#else
    /* Headless fallback: SDL_GetTicks-free monotonic clock via clock(). */
    return (double)clock() / (double)CLOCKS_PER_SEC;
#endif
}

int PAL_Time_Milliseconds(void)
{
#ifdef PAL_HAVE_SDL2
    return (int)SDL_GetTicks();
#else
    return (int)(PAL_Time_Seconds() * 1000.0);
#endif
}

void PAL_Time_Sleep(unsigned int milliseconds)
{
#ifdef PAL_HAVE_SDL2
    SDL_Delay(milliseconds);
#else
    (void)milliseconds; /* headless: no-op */
#endif
}

/* ------------------------------------------------------------------ */
/* Deterministic RNG (MSVC CRT rand replacement)                       */
/* ------------------------------------------------------------------ */

/*
 * The MSVC CRT linear congruential generator the original linked
 * (renderer.md §13.8 FUN_004aed40, animation.md §6.2). Reproduced exactly so
 * view jitter, light flicker, surface colour jitter and animation
 * desynchronisation stay bit-identical across platforms. glibc rand() differs,
 * which is why the engine core must call PAL_Rand() and never libc rand().
 */
static unsigned int pal_rand_seed = 1u;

int PAL_Rand(void)
{
    pal_rand_seed = pal_rand_seed * 0x343fdU + 0x269ec3U;
    return (int)((pal_rand_seed >> 16) & 0x7fffU);
}

void PAL_Srand(unsigned int seed)
{
    pal_rand_seed = seed;
}
