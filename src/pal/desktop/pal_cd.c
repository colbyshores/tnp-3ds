/*
 * pal_cd.c — the game's CD tracks, played from files (SDL2_mixer).
 *
 * TrackNN.ogg in the directory given by PAL_CD_SetSource; pal.h says what the calls stand
 * for. SDL2_mixer opens an output of its own and is used for nothing else in this backend.
 *
 * Provenance: GPL-derived names of the entry points (hexen2, see src/pal/README.md);
 * original code.
 */
#include "pal.h"

#include <stdio.h>
#include <string.h>

#ifdef PAL_HAVE_SDL2_MIXER
#include <SDL.h>
#include <SDL_mixer.h>
#endif

#define TRACK_MAX 99                    /* of a CD */

static struct {
    char  dir[512];
    int   up, first, last, track, paused;
    float volume;
#ifdef PAL_HAVE_SDL2_MIXER
    Mix_Music *music;
#endif
} cd = { .volume = 0.2f };

void PAL_CD_SetSource(const char *dir)
{
    if (!cd.up)
        snprintf(cd.dir, sizeof cd.dir, "%s", dir != NULL ? dir : "");
}

int PAL_CD_TrackCount(void) { return cd.up ? cd.last : 0; }
int PAL_CD_Track(void)      { return cd.up ? cd.track : 0; }

#ifdef PAL_HAVE_SDL2_MIXER
static int track_path(int track, char *out, size_t cap)
{
    const int n = snprintf(out, cap, "%s/Track%02d.ogg", cd.dir, track);

    return n > 0 && (size_t)n < cap && PAL_FS_Exists(out);
}

pal_result PAL_CD_Init(void)
{
    char path[600];
    int  i;

    if (cd.up)
        return PAL_OK;
    cd.first = cd.last = 0;
    for (i = 1; i <= TRACK_MAX && cd.dir[0] != '\0'; i++)
        if (track_path(i, path, sizeof path)) {
            cd.first = cd.first == 0 ? i : cd.first;
            cd.last = i;
        }
    if (cd.last == 0 || SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
        return PAL_NOTAVAILABLE;
    if ((Mix_Init(MIX_INIT_OGG) & MIX_INIT_OGG) == 0 ||
        Mix_OpenAudio(44100, AUDIO_S16SYS, 2, 2048) != 0) {
        PAL_Log("CD: SDL2_mixer cannot play the track files");
        Mix_Quit();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return PAL_NOTAVAILABLE;
    }
    cd.up = 1;
    PAL_CD_SetVolume(cd.volume);
    return PAL_OK;
}

void PAL_CD_Stop(void)
{
    if (!cd.up)
        return;
    Mix_HaltMusic();
    if (cd.music != NULL)
        Mix_FreeMusic(cd.music);
    cd.music = NULL;
    cd.paused = 0;
}

void PAL_CD_Shutdown(void)
{
    if (!cd.up)
        return;
    PAL_CD_Stop();
    Mix_CloseAudio();
    Mix_Quit();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    cd.up = 0;
}

pal_result PAL_CD_Play(int track)
{
    char path[600];

    if (!cd.up || track <= 0)
        return PAL_NOTAVAILABLE;
    if (track > cd.last || track < cd.first)
        track = cd.first;
    PAL_CD_Stop();
    cd.track = track;
    if (!track_path(track, path, sizeof path))
        return PAL_NOTFOUND;
    cd.music = Mix_LoadMUS(path);
    if (cd.music == NULL || Mix_PlayMusic(cd.music, 0) != 0) {
        PAL_CD_Stop();
        return PAL_ERROR;
    }
    return PAL_OK;
}

void PAL_CD_Pause(int on)
{
    if (!cd.up)
        return;
    cd.paused = on != 0;
    if (on)
        Mix_PauseMusic();
    else
        Mix_ResumeMusic();
}

void PAL_CD_SetVolume(float scalar)
{
    cd.volume = scalar > 0.0f ? (scalar < 1.0f ? scalar : 1.0f) : 0.0f;
    if (cd.up)
        Mix_VolumeMusic((int)(cd.volume * (float)MIX_MAX_VOLUME + 0.5f));
}

int PAL_CD_IsPlaying(void) { return cd.up && !cd.paused && Mix_PlayingMusic() != 0; }
#else
pal_result PAL_CD_Init(void) { return PAL_NOTAVAILABLE; }
void       PAL_CD_Shutdown(void) {}
pal_result PAL_CD_Play(int track) { (void)track; return PAL_NOTAVAILABLE; }
void       PAL_CD_Stop(void) {}
void       PAL_CD_Pause(int on) { (void)on; }
void       PAL_CD_SetVolume(float scalar) { cd.volume = scalar; }
int        PAL_CD_IsPlaying(void) { return 0; }
#endif

void PAL_CD_Next(void) { (void)PAL_CD_Play(cd.track + 1); }
