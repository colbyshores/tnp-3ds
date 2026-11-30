/*
 * pal_midi.c — desktop MIDI (SDL2_mixer) and CD (stubbed) backends.
 *
 * MIDI replaces the WinMM midiStream* path (MID_* layer, audio-subsystem.md §9).
 * CD replaces the MCI "cdaudio" path (CD_* layer, audio §10). SDL2_mixer 2.x
 * removed CD-ROM audio entirely, and 3DS drops CD anyway (PROJECT-SPEC §4.1),
 * so the CD backend reports PAL_NOTAVAILABLE and the engine falls through to
 * MIDI — exactly the original's hard-drive-install behaviour (audio §10).
 */
#include "pal.h"

#include <stdlib.h>
#include <string.h>

#ifdef PAL_HAVE_SDL2_MIXER
#include <SDL_mixer.h>
#endif

/* ------------------------------------------------------------------ */
/* MIDI                                                                */
/* ------------------------------------------------------------------ */

static struct {
    int inited;
    int playing;
    int paused;
    float volume;
#ifdef PAL_HAVE_SDL2_MIXER
    Mix_Music *music;
#endif
} midi;

pal_result PAL_MIDI_Init(void)
{
    memset(&midi, 0, sizeof(midi));
    midi.volume = 1.0f;
#ifdef PAL_HAVE_SDL2_MIXER
    if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 2048) != 0)
        return PAL_NOTAVAILABLE;
#endif
    midi.inited = 1;
    return PAL_OK;
}

void PAL_MIDI_Shutdown(void)
{
#ifdef PAL_HAVE_SDL2_MIXER
    if (midi.music) {
        Mix_HaltMusic();
        Mix_FreeMusic(midi.music);
        midi.music = NULL;
    }
    if (midi.inited)
        Mix_CloseAudio();
#endif
    midi.inited = 0;
    midi.playing = 0;
}

/*
 * PAL_MIDI_Play — the original streamed a .MDS (RIFF/MIDS) container whose
 * `data` chunk holds a raw MIDI event stream (audio §9). SDL2_mixer plays
 * standard MIDI (MThd/MTrk) via its timidity/fluidsynth backend, so the raw
 * event stream inside .MDS is not directly loadable. This is a Phase 2 open item
 * (PROJECT-SPEC "Status / Queued": the .MDS record is not a flat struct). The
 * backend attempts a direct load and reports PAL_ERROR if the container is not
 * a loadable MIDI; the container extraction is left as the documented open
 * question rather than invented here. See README.
 */
pal_result PAL_MIDI_Play(const uint8_t *mds, size_t len)
{
    if (!midi.inited || !mds || len == 0)
        return PAL_NOTREADY;
#ifdef PAL_HAVE_SDL2_MIXER
    if (midi.playing) {
        Mix_HaltMusic();
        midi.playing = 0;
    }
    if (midi.music) {
        Mix_FreeMusic(midi.music);
        midi.music = NULL;
    }
    SDL_RWops *rw = SDL_RWFromConstMem(mds, (int)len);
    if (!rw)
        return PAL_ERROR;
    midi.music = Mix_LoadMUS_RW(rw, 0);
    SDL_RWclose(rw);
    if (!midi.music)
        return PAL_ERROR; /* container not a loadable MIDI (see header note) */
    Mix_VolumeMusic((int)(midi.volume * MIX_MAX_VOLUME));
    if (Mix_PlayMusic(midi.music, -1) == -1) { /* -1 = loop, like MOM_STREAMDONE requeue */
        Mix_FreeMusic(midi.music);
        midi.music = NULL;
        return PAL_ERROR;
    }
    midi.playing = 1;
    midi.paused = 0;
    return PAL_OK;
#else
    (void)mds; (void)len;
    return PAL_NOTAVAILABLE; /* no MIDI synth compiled in */
#endif
}

void PAL_MIDI_Stop(void)
{
#ifdef PAL_HAVE_SDL2_MIXER
    if (midi.music)
        Mix_HaltMusic();
#endif
    midi.playing = 0;
    midi.paused = 0;
}

void PAL_MIDI_Pause(int on)
{
#ifdef PAL_HAVE_SDL2_MIXER
    if (midi.music) {
        if (on)
            Mix_PauseMusic();
        else
            Mix_ResumeMusic();
    }
#endif
    midi.paused = on ? 1 : 0;
}

void PAL_MIDI_SetVolume(float scalar)
{
    if (scalar < 0.0f) scalar = 0.0f;
    if (scalar > 1.0f) scalar = 1.0f;
    midi.volume = scalar;
#ifdef PAL_HAVE_SDL2_MIXER
    Mix_VolumeMusic((int)(scalar * MIX_MAX_VOLUME));
#endif
}

int PAL_MIDI_IsPlaying(void)
{
#ifdef PAL_HAVE_SDL2_MIXER
    return Mix_PlayingMusic() ? 1 : 0;
#else
    return midi.playing && !midi.paused ? 1 : 0;
#endif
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
