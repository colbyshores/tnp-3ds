/*
 * pal_audio.c — desktop PCM backend (SDL2).
 *
 * Models the DirectSound 2-D seam (the DS_* layer, audio-subsystem.md §5): a
 * fixed set of sound slots, each with up to 10 playback instances (the
 * DuplicateSoundBuffer idiom), per-instance volume in DirectSound centibels and
 * pan, and a free-instance query. SDL2 supplies the output device and a mixing
 * callback; the callback mixes every active instance (8-bit unsigned mono source)
 * into a 16-bit stereo stream applying per-instance gain and pan.
 *
 * The mixer POLICY (priority preemption, dedup, per-emitter cap, Manhattan
 * attenuation, 10 Hz refresh — audio §3/§4/§6) is engine-side and drives these
 * primitives; it is deliberately not duplicated here.
 *
 * Provenance: GPL-derived names and roles (hexen2, see src/pal/README.md); original code.
 */
#include "pal.h"
#include "../common/sfxmix.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef PAL_HAVE_SDL2
#include <SDL.h>
#endif

#define PAL_MAX_SLOTS     450  /* the original's SoundRecord count (audio §2) */
#define PAL_MAX_INSTANCES 10   /* instances[10] (audio §5) */

typedef struct {
    int active;
    size_t pos;
    int loop;
    int centibels;   /* 0 = full, -10000 = silence */
    int pan;         /* -1000 .. 1000 */
    int32_t left, right;                    /* what comes of these and the master volume, 65536 = all */
} pal_voice;

typedef struct {
    const uint8_t *pcm;  /* 8-bit unsigned mono */
    size_t len;
    int instances;
    pal_voice inst[PAL_MAX_INSTANCES];
} pal_slot;

static struct {
    pal_slot slots[PAL_MAX_SLOTS];
    int rate;
    int maxVoices;
    float master;        /* 0..1 */
    int inited;
    int has_device;      /* 1 only when a mixer callback is actually running */
#ifdef PAL_HAVE_SDL2
    SDL_AudioDeviceID dev;
#endif
} aud;

/* The SDL callback runs on its own thread and reads every field the public
 * entry points mutate. All mutations of mixer-visible state take this lock so
 * a free/rewind cannot race the callback (C11 data race / use-after-free). */
static void pal_audio_lock(void)
{
#ifdef PAL_HAVE_SDL2
    if (aud.dev)
        SDL_LockAudioDevice(aud.dev);
#endif
}

static void pal_audio_unlock(void)
{
#ifdef PAL_HAVE_SDL2
    if (aud.dev)
        SDL_UnlockAudioDevice(aud.dev);
#endif
}

static void apply(pal_voice *v)
{
    float l, r;

    sfx_gain(v->centibels, v->pan, aud.master, 65536.0f, &l, &r);
    v->left = (int32_t)l;
    v->right = (int32_t)r;
}

#ifdef PAL_HAVE_SDL2
static void audio_mixer(void *userdata, Uint8 *stream, int len)
{
    (void)userdata;
    int frames = len / (int)sizeof(int16_t) / 2; /* 16-bit stereo */
    int16_t *out = (int16_t *)stream;
    for (int i = 0; i < frames; i++) {
        int accL = 0, accR = 0;
        for (int s = 0; s < PAL_MAX_SLOTS; s++) {
            pal_slot *sl = &aud.slots[s];
            if (!sl->pcm)
                continue;
            for (int k = 0; k < sl->instances; k++) {
                pal_voice *v = &sl->inst[k];
                if (!v->active)
                    continue;
                int sample = (int)sl->pcm[v->pos] - 128; /* unsigned -> signed */
                accL += sample * v->left;
                accR += sample * v->right;
                if (++v->pos >= sl->len) {
                    if (v->loop)
                        v->pos = 0;
                    else {
                        v->active = 0;
                        v->pos = 0;
                    }
                }
            }
        }
        out[i * 2 + 0] = sfx_limit(accL / 256);  /* 8 bits times 16; 31 voices are 28 */
        out[i * 2 + 1] = sfx_limit(accR / 256);
    }
}
#endif /* PAL_HAVE_SDL2 */

pal_result PAL_Audio_Init(int rate, int maxVoices)
{
    memset(&aud, 0, sizeof(aud));
    aud.rate = rate > 0 ? rate : 11025;
    aud.maxVoices = maxVoices > 0 ? maxVoices : 31;
    aud.master = 1.0f;
#ifdef PAL_HAVE_SDL2
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = aud.rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_mixer;
    aud.dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (aud.dev == 0) {
        /* No audio device (headless): keep the state model so the interface
         * stays usable, but report instances as finished so the engine's voice
         * pool reaps them instead of exhausting after maxVoices plays. */
        aud.has_device = 0;
        aud.inited = 1;
        return PAL_OK;
    }
    aud.has_device = 1;
    SDL_PauseAudioDevice(aud.dev, 0);
#endif
    aud.inited = 1;
    return PAL_OK;
}

void PAL_Audio_Shutdown(void)
{
#ifdef PAL_HAVE_SDL2
    if (aud.dev) {
        /* Stop the callback before any PCM is freed. */
        SDL_PauseAudioDevice(aud.dev, 1);
        SDL_CloseAudioDevice(aud.dev);
        aud.dev = 0;
    }
#endif
    aud.has_device = 0;
    for (int s = 0; s < PAL_MAX_SLOTS; s++) {
        if (aud.slots[s].pcm) {
            free((void *)aud.slots[s].pcm);
            aud.slots[s].pcm = NULL;
        }
    }
    aud.inited = 0;
}

pal_result PAL_Audio_LoadSound(int slot, const uint8_t *pcm, size_t len, int instances)
{
    if (!aud.inited || slot < 0 || slot >= PAL_MAX_SLOTS || !pcm || len == 0)
        return PAL_ERROR;
    if (instances < 1)
        instances = 1;
    /* The original logged then overran past instances[10] (audio §5 latent
     * overrun). We reject instead of reproducing the overrun — documented
     * deviation. */
    if (instances > PAL_MAX_INSTANCES)
        return PAL_ERROR;
    uint8_t *copy = (uint8_t *)malloc(len);
    if (!copy)
        return PAL_ERROR;
    memcpy(copy, pcm, len);
    pal_audio_lock();
    if (aud.slots[slot].pcm)
        free((void *)aud.slots[slot].pcm);
    aud.slots[slot].pcm = copy;
    aud.slots[slot].len = len;
    aud.slots[slot].instances = instances;
    for (int i = 0; i < PAL_MAX_INSTANCES; i++)
        memset(&aud.slots[slot].inst[i], 0, sizeof(pal_voice));
    pal_audio_unlock();
    return PAL_OK;
}

void PAL_Audio_FreeSound(int slot)
{
    if (slot < 0 || slot >= PAL_MAX_SLOTS)
        return;
    pal_audio_lock();
    for (int i = 0; i < aud.slots[slot].instances && i < PAL_MAX_INSTANCES; i++)
        aud.slots[slot].inst[i].active = 0;
    if (aud.slots[slot].pcm) {
        free((void *)aud.slots[slot].pcm);
        aud.slots[slot].pcm = NULL;
    }
    aud.slots[slot].len = 0;
    aud.slots[slot].instances = 0;
    pal_audio_unlock();
}

pal_result PAL_Audio_Play(int slot, int *outInstance, int loop)
{
    if (outInstance)
        *outInstance = -1;
    if (!aud.inited || slot < 0 || slot >= PAL_MAX_SLOTS)
        return PAL_ERROR;
    pal_slot *sl = &aud.slots[slot];
    pal_audio_lock();
    if (!sl->pcm) {
        pal_audio_unlock();
        return PAL_ERROR; /* "sound %i doesn't exist" (audio §5) */
    }
    for (int i = 0; i < sl->instances; i++) {
        if (!sl->inst[i].active) {
            sl->inst[i].active = 1;
            sl->inst[i].pos = 0;          /* SetCurrentPosition(0) rewind (audio §5) */
            sl->inst[i].loop = loop;
            sl->inst[i].centibels = 0;    /* default full scale */
            sl->inst[i].pan = 0;
            apply(&sl->inst[i]);
            if (outInstance)
                *outInstance = i;
            pal_audio_unlock();
            return PAL_OK;
        }
    }
    pal_audio_unlock();
    return PAL_ERROR; /* every instance busy -> -1 (audio §5) */
}

void PAL_Audio_Stop(int slot, int instance)
{
    if (slot < 0 || slot >= PAL_MAX_SLOTS)
        return;
    pal_slot *sl = &aud.slots[slot];
    pal_audio_lock();
    if (instance < 0 || instance >= sl->instances) {
        pal_audio_unlock();
        return;
    }
    sl->inst[instance].active = 0;
    sl->inst[instance].pos = 0;
    pal_audio_unlock();
}

void PAL_Audio_SetVolume(int slot, int instance, int centibels)
{
    if (slot < 0 || slot >= PAL_MAX_SLOTS)
        return;
    pal_slot *sl = &aud.slots[slot];
    if (centibels < -10000)
        centibels = -10000; /* DS_SetVolume clamp (audio §5) */
    pal_audio_lock();
    if (instance < 0 || instance >= sl->instances) {
        pal_audio_unlock();
        return;
    }
    sl->inst[instance].centibels = centibels;
    apply(&sl->inst[instance]);
    pal_audio_unlock();
}

void PAL_Audio_SetPan(int slot, int instance, int pan)
{
    if (slot < 0 || slot >= PAL_MAX_SLOTS)
        return;
    pal_slot *sl = &aud.slots[slot];
    if (pan < -1000) pan = -1000;
    if (pan > 1000)  pan = 1000;
    pal_audio_lock();
    if (instance < 0 || instance >= sl->instances) {
        pal_audio_unlock();
        return;
    }
    sl->inst[instance].pan = pan;
    apply(&sl->inst[instance]);
    pal_audio_unlock();
}

int PAL_Audio_IsPlaying(int slot, int instance)
{
    int playing;
    if (slot < 0 || slot >= PAL_MAX_SLOTS)
        return 0;
    pal_slot *sl = &aud.slots[slot];
    pal_audio_lock();
    if (instance < 0 || instance >= sl->instances) {
        pal_audio_unlock();
        return 0;
    }
    /* No callback runs without a device, so a started instance can never
     * finish on its own. Clear it here so the slot is reusable (otherwise a
     * single-instance clip would exhaust the slot after one play) and report it
     * finished so the engine reaps the voice. */
    if (!aud.has_device) {
        sl->inst[instance].active = 0;
        sl->inst[instance].pos = 0;
        pal_audio_unlock();
        return 0;
    }
    playing = sl->inst[instance].active ? 1 : 0;
    pal_audio_unlock();
    return playing;
}

int PAL_Audio_VoicesHere = 31;           /* for tests: a machine with fewer */
int PAL_Audio_Voices(void) { return PAL_Audio_VoicesHere; }

void PAL_Audio_SetMasterVolume(float scalar)
{
    if (scalar < 0.0f) scalar = 0.0f;
    if (scalar > 1.0f) scalar = 1.0f;
    pal_audio_lock();
    aud.master = scalar;
    for (int s = 0; s < PAL_MAX_SLOTS; s++)     /* what is playing follows */
        for (int k = 0; k < aud.slots[s].instances; k++)
            if (aud.slots[s].inst[k].active)
                apply(&aud.slots[s].inst[k]);
    pal_audio_unlock();
}
