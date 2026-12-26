/*
 * pal_avi.c — desktop movies: file access and sound output for common/avi_play.c, which
 * implements PAL_AVI_*.
 *
 * Provenance: original.
 */
#include "pal.h"
#include "../common/avi_play.h"

#ifdef PAL_HAVE_SDL2
#include <SDL.h>
#endif

#define AHEAD_NUM  3                    /* sound kept queued: 3/4 second */
#define AHEAD_DEN  4
#define DEVICE_BUF 512

static pal_file f_movie = PAL_FILE_NONE;

static int movie_open(const char *path, uint32_t *size)
{
    size_t n = 0;

    if (PAL_FS_Open(path, &f_movie, &n) != PAL_OK)
        return 0;
    *size = n > 0xffffffffu ? 0xffffffffu : (uint32_t)n;
    return 1;
}
static size_t movie_read(void *user, uint32_t offset, void *dst, size_t n)
{
    (void)user;
    return PAL_FS_Seek(f_movie, (long)offset) == PAL_OK ? PAL_FS_Read(f_movie, dst, n) : 0;
}
static void movie_close(void)
{
    PAL_FS_Close(f_movie);
    f_movie = PAL_FILE_NONE;
}

#ifdef PAL_HAVE_SDL2
static SDL_AudioDeviceID dev;
static uint32_t          put, ahead, each;      /* each: bytes of a sample */

static int sound_open(int rate, int wide)
{
    SDL_AudioSpec want, have;

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
        return 0;
    SDL_zero(want);
    want.freq = rate; want.format = wide ? AUDIO_S16SYS : AUDIO_U8; want.channels = 1; want.samples = DEVICE_BUF;
    dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (dev == 0) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return 0;
    }
    put = 0;
    each = wide ? 2u : 1u;
    ahead = (uint32_t)rate * AHEAD_NUM / AHEAD_DEN;
    return 1;                           /* a new device is paused */
}
static void sound_play(void) { SDL_PauseAudioDevice(dev, 0); }
static size_t sound_room(void)
{
    const uint32_t q = SDL_GetQueuedAudioSize(dev) / each;
    return q < ahead ? ahead - q : 0;
}
static int sound_put(const void *pcm, size_t n)
{
    if (SDL_QueueAudio(dev, pcm, (Uint32)n * each) != 0)
        return 0;
    put += (uint32_t)n;
    return 1;
}
/* What left the queue is in the device's buffer: it is heard one buffer later. */
static uint32_t sound_heard(void)
{
    const uint32_t q = SDL_GetQueuedAudioSize(dev) / each, gone = put - (q < put ? q : put);
    return q == 0 ? put : gone > DEVICE_BUF ? gone - DEVICE_BUF : 0;
}
static void sound_stop(void)
{
    SDL_CloseAudioDevice(dev);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    dev = 0;
}
#else
static int      sound_open(int rate, int wide) { (void)rate; (void)wide; return 0; }
static void     sound_play(void) {}
static size_t   sound_room(void) { return 0; }
static int      sound_put(const void *pcm, size_t n) { (void)pcm; (void)n; return 0; }
static uint32_t sound_heard(void) { return 0; }
static void     sound_stop(void) {}
#endif

const AviBackend g_aviBackend = { movie_open, movie_read, movie_close,
                                  sound_open, sound_play, sound_room, sound_put, sound_heard, sound_stop, NULL, NULL };
