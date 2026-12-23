/*
 * pal_midi.c — desktop MIDI (software synth over an SDL audio device) and CD (stub).
 *
 * The game's music is .MDS, Microsoft's mid2strm stream container, which SDL_mixer
 * cannot load (the earlier version handed it to Mix_LoadMUS_RW, which always failed).
 * common/mds_synth.c sequences and renders it; this file only owns the device.
 *
 * Provenance: GPL-derived names of the CD entry points (hexen2, see src/pal/README.md);
 * original code.
 */
#include "pal.h"
#include "../common/mds_synth.h"

#include <stdlib.h>
#include <string.h>

#ifdef PAL_HAVE_SDL2
#include <SDL.h>
#endif

#define MIDI_RATE 22050

/* ------------------------------------------------------------------ */
/* MIDI                                                                */
/* ------------------------------------------------------------------ */

static struct {
    int      inited, paused, gain;
    uint8_t *file;                 /* owned copy: the synth borrows it */
    MdsSynth syn;
#ifdef PAL_HAVE_SDL2
    SDL_AudioDeviceID dev;
#endif
} midi;

static void midi_lock(void)
{
#ifdef PAL_HAVE_SDL2
    if (midi.dev) SDL_LockAudioDevice(midi.dev);
#endif
}
static void midi_unlock(void)
{
#ifdef PAL_HAVE_SDL2
    if (midi.dev) SDL_UnlockAudioDevice(midi.dev);
#endif
}

#ifdef PAL_HAVE_SDL2
static void midi_callback(void *user, Uint8 *stream, int len)
{
    static int32_t mix[2 * 1024];
    int16_t *out = (int16_t *)stream;
    int frames = len / 4;

    (void)user;
    while (frames > 0) {
        int n = frames > 1024 ? 1024 : frames, i;
        memset(mix, 0, (size_t)n * 2 * sizeof mix[0]);
        if (!midi.paused)
            Mds_Mix(&midi.syn, mix, n, midi.gain);
        for (i = 0; i < 2 * n; i++)
            out[i] = (int16_t)(mix[i] > 32767 ? 32767 : mix[i] < -32768 ? -32768 : mix[i]);
        out += 2 * n;
        frames -= n;
    }
}
#endif

pal_result PAL_MIDI_Init(void)
{
    if (midi.inited)
        return PAL_OK;
    memset(&midi, 0, sizeof midi);
    midi.gain = 256;
#ifdef PAL_HAVE_SDL2
    {
        SDL_AudioSpec want, have;
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
            return PAL_NOTAVAILABLE;
        memset(&want, 0, sizeof want);
        want.freq = MIDI_RATE; want.format = AUDIO_S16SYS; want.channels = 2;
        want.samples = 1024; want.callback = midi_callback;
        midi.dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (midi.dev == 0) {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            return PAL_NOTAVAILABLE;
        }
        SDL_PauseAudioDevice(midi.dev, 0);
    }
    midi.inited = 1;
    return PAL_OK;
#else
    return PAL_NOTAVAILABLE;
#endif
}

void PAL_MIDI_Shutdown(void)
{
#ifdef PAL_HAVE_SDL2
    if (midi.dev) {
        SDL_CloseAudioDevice(midi.dev);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
#endif
    free(midi.file);
    memset(&midi, 0, sizeof midi);
}

pal_result PAL_MIDI_Play(const uint8_t *mds, size_t len)
{
    uint8_t *copy, *old;
    int      ok;

    if (!midi.inited || mds == NULL || len == 0)
        return PAL_NOTREADY;
    copy = (uint8_t *)malloc(len);
    if (copy == NULL)
        return PAL_ERROR;
    memcpy(copy, mds, len);
    midi_lock();
    old = midi.file;
    ok = Mds_Start(&midi.syn, copy, len, MIDI_RATE, 1);   /* loops, as retail requeues */
    midi.file = ok ? copy : NULL;
    midi.paused = 0;
    midi_unlock();
    free(old);
    if (!ok)
        free(copy);
    return ok ? PAL_OK : PAL_ERROR;
}

void PAL_MIDI_Stop(void)
{
    uint8_t *old;
    midi_lock();
    Mds_Stop(&midi.syn);
    old = midi.file;
    midi.file = NULL;
    midi_unlock();
    free(old);
}

void PAL_MIDI_Pause(int on) { midi_lock(); midi.paused = on ? 1 : 0; midi_unlock(); }

void PAL_MIDI_SetVolume(float scalar)
{
    if (!(scalar > 0.0f)) scalar = 0.0f;
    if (scalar > 1.0f) scalar = 1.0f;
    midi_lock();
    midi.gain = (int)(scalar * 256.0f);
    midi_unlock();
}

int PAL_MIDI_IsPlaying(void)
{
    return midi.inited && midi.syn.playing && !midi.paused;
}

/* ------------------------------------------------------------------ */
/* CD audio (stubbed — SDL2_mixer 2.x has no CD, 3DS drops it)         */
/* ------------------------------------------------------------------ */

pal_result PAL_CD_Init(void)
{
    /* No CD path on this backend: report unavailable so the engine plays MIDI
     * (audio §10 "the hard-drive-install case falls through to MIDI"). */
    return PAL_NOTAVAILABLE;
}

void PAL_CD_Shutdown(void) {}
int  PAL_CD_TrackCount(void) { return 0; }

pal_result PAL_CD_Play(int track) { (void)track; return PAL_NOTAVAILABLE; }
void PAL_CD_Stop(void) {}
void PAL_CD_Pause(int on) { (void)on; }
void PAL_CD_Next(void) {}
void PAL_CD_SetVolume(float scalar) { (void)scalar; }
int  PAL_CD_IsPlaying(void) { return 0; }
