/*
 * pal_n3ds_audio.c — sound effects + music for the 3DS backend.
 *
 * Provenance: original code. One software mixer renders the engine's 8-bit effect
 * voices (11025 Hz) and the .MDS synth into a double-buffered DSP stream. A mixer
 * (rather than one DSP channel per voice) keeps the voice semantics identical to the
 * desktop backend: 10 instances per slot, busy = refuse, loop, centibel volume, pan.
 *
 * The DSP needs the console's own firmware dump (sdmc:/3ds/dspfirm.cdc). Without it
 * ndspInit fails and the game runs silent: PAL_Audio_Init says PAL_NOTAVAILABLE.
 */
#include <3ds.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../common/mds_synth.h"
#include "../pal.h"
#include "pal_n3ds_audio.h"

#define SLOTS     450
#define INSTANCES 10
#define RATE      22050
#define FRAMES    736            /* ~33 ms per buffer */
#define BUFFERS   3
#define ACTIVE    64             /* mixed at once; the engine caps itself at 31 */

typedef struct { uint8_t active, loop; uint32_t pos, step; int32_t l, r; int cb, pan; } Voice;
typedef struct { uint8_t *pcm; uint32_t len; int instances; Voice v[INSTANCES]; } Slot;

static struct {
    int         dsp, sfx, music, movie, paused, musicGain;
    float       master;
    uint32_t    rate;
    Slot       *slot;
    int16_t    *buf[BUFFERS];
    ndspWaveBuf wb[BUFFERS];
    LightLock   lock;
    Thread      thread;
    LightEvent  wake;
    volatile int quit;
    uint8_t    *file;
    MdsSynth    syn;
} a;

static void mix(int16_t *out)
{
    static int32_t acc[2 * FRAMES];
    int            i, s, k, live = 0;

    memset(acc, 0, sizeof acc);
    LightLock_Lock(&a.lock);
    for (s = 0; a.sfx && s < SLOTS && live < ACTIVE; s++) {
        Slot *sl = &a.slot[s];
        if (sl->pcm == NULL) continue;
        for (k = 0; k < sl->instances; k++) {
            Voice *v = &sl->v[k];
            if (!v->active) continue;
            live++;
            for (i = 0; i < FRAMES; i++) {
                uint32_t p = v->pos >> 12;
                int      x;
                if (p >= sl->len) {
                    if (!v->loop) { v->active = 0; break; }
                    v->pos %= sl->len << 12;
                    p = v->pos >> 12;
                }
                x = (int)sl->pcm[p] - 128;
                acc[2 * i]     += x * v->l;
                acc[2 * i + 1] += x * v->r;
                v->pos += v->step;
            }
        }
    }
    if (a.music && !a.paused)
        Mds_Mix(&a.syn, acc, FRAMES, a.musicGain);
    LightLock_Unlock(&a.lock);
    for (i = 0; i < 2 * FRAMES; i++)
        out[i] = (int16_t)(acc[i] > 32767 ? 32767 : acc[i] < -32768 ? -32768 : acc[i]);
}

static void feeder(void *arg)
{
    int i;
    (void)arg;
    while (!a.quit) {
        for (i = 0; i < BUFFERS; i++)
            if (a.wb[i].status == NDSP_WBUF_DONE || a.wb[i].status == NDSP_WBUF_FREE) {
                mix(a.buf[i]);
                DSP_FlushDataCache(a.buf[i], FRAMES * 4);
                ndspChnWaveBufAdd(0, &a.wb[i]);
            }
        LightEvent_Wait(&a.wake);
    }
}
static void on_frame(void *arg) { (void)arg; LightEvent_Signal(&a.wake); }

static void free_buffers(void)
{
    int i;
    for (i = 0; i < BUFFERS; i++) {
        if (a.buf[i] != NULL) linearFree(a.buf[i]);
        a.buf[i] = NULL;
    }
}

static pal_result dsp_up(void)
{
    float vol[12] = { 1.0f, 1.0f };
    int   i;

    if (a.dsp) return PAL_OK;
    if (R_FAILED(ndspInit())) {
        PAL_Log("AUDIO: no DSP firmware (sdmc:/3ds/dspfirm.cdc); the game runs silent");
        return PAL_NOTAVAILABLE;
    }
    LightLock_Init(&a.lock);
    LightEvent_Init(&a.wake, RESET_ONESHOT);
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    ndspChnSetMix(0, vol);
    for (i = 0; i < BUFFERS; i++) {
        a.buf[i] = (int16_t *)linearAlloc(FRAMES * 4);
        if (a.buf[i] == NULL) { free_buffers(); ndspExit(); return PAL_ERROR; }
        memset(a.buf[i], 0, FRAMES * 4);
        memset(&a.wb[i], 0, sizeof a.wb[i]);
        a.wb[i].data_vaddr = a.buf[i];
        a.wb[i].nsamples = FRAMES;
    }
    a.quit = 0;
    a.dsp = 1;
    ndspSetCallback(on_frame, NULL);
    /* On the system's core if it lends some of it, ahead of the drawing helper there. */
    a.thread = N3ds_SecondCore ? threadCreate(feeder, NULL, 16 * 1024, 0x18, 1, false) : NULL;
    if (a.thread == NULL)
        a.thread = threadCreate(feeder, NULL, 16 * 1024, 0x18, -2, false);
    if (a.thread == NULL) {
        ndspSetCallback(NULL, NULL);
        ndspExit();
        free_buffers();
        a.dsp = 0;
        return PAL_ERROR;
    }
    return PAL_OK;
}
static void dsp_down(void)
{
    if (!a.dsp || a.sfx || a.music || a.movie) return;
    a.quit = 1;
    LightEvent_Signal(&a.wake);
    threadJoin(a.thread, U64_MAX);
    threadFree(a.thread);
    ndspSetCallback(NULL, NULL);
    ndspExit();
    free_buffers();
    a.dsp = 0;
}

/* Channel 1 is the movie's (pal_n3ds_avi.c); this file alone brings the service up and
 * down. The mixer keeps running meanwhile: it plays silence or what is left of an effect. */
int N3dsAudio_MovieHold(void)
{
    if (a.movie || dsp_up() != PAL_OK) return 0;
    a.movie = 1;
    return 1;
}
void N3dsAudio_MovieRelease(void)
{
    if (!a.movie) return;
    a.movie = 0;
    dsp_down();
}

static void apply(Voice *v)
{   /* 128 (8-bit peak) * 128 = 16384: two full-scale voices before clipping */
    float g = (v->cb <= -10000) ? 0.0f : powf(10.0f, (float)v->cb / 2000.0f) * a.master;
    float l = g, r = g;                      /* pan as on the desktop: linear to silence */
    if (v->pan > 0) l *= 1.0f - (float)v->pan / 1000.0f;
    if (v->pan < 0) r *= 1.0f + (float)v->pan / 1000.0f;
    v->l = (int32_t)(l * 128.0f);
    v->r = (int32_t)(r * 128.0f);
}

pal_result PAL_Audio_Init(int rate, int maxVoices)
{
    pal_result r;

    (void)maxVoices;                         /* the mixer itself stops at ACTIVE */
    if (a.sfx) return PAL_OK;
    if (rate < 4000 || rate > 48000) return PAL_ERROR;
    r = dsp_up();
    if (r != PAL_OK) return r;
    a.slot = (Slot *)calloc(SLOTS, sizeof *a.slot);
    if (a.slot == NULL) { dsp_down(); return PAL_ERROR; }
    LightLock_Lock(&a.lock);                 /* the feeder already runs */
    a.rate = (uint32_t)rate;
    a.master = 1.0f;
    a.sfx = 1;
    LightLock_Unlock(&a.lock);
    return PAL_OK;
}
void PAL_Audio_Shutdown(void)
{
    int i;
    if (!a.sfx) return;
    LightLock_Lock(&a.lock);
    a.sfx = 0;
    LightLock_Unlock(&a.lock);
    for (i = 0; i < SLOTS; i++) free(a.slot[i].pcm);
    free(a.slot);
    a.slot = NULL;
    dsp_down();
}
static Voice *voice(int slot, int k)
{
    if (!a.sfx || slot < 0 || slot >= SLOTS || k < 0 || k >= a.slot[slot].instances) return NULL;
    return &a.slot[slot].v[k];
}
pal_result PAL_Audio_LoadSound(int slot, const uint8_t *pcm, size_t len, int instances)
{
    uint8_t *copy, *old;
    if (!a.sfx || slot < 0 || slot >= SLOTS || pcm == NULL || len == 0 || len > 0xfffff ||
        instances > INSTANCES)
        return PAL_ERROR;
    copy = (uint8_t *)malloc(len);
    if (copy == NULL) return PAL_ERROR;
    memcpy(copy, pcm, len);
    LightLock_Lock(&a.lock);
    old = a.slot[slot].pcm;
    memset(&a.slot[slot], 0, sizeof a.slot[slot]);
    a.slot[slot].pcm = copy;
    a.slot[slot].len = (uint32_t)len;
    a.slot[slot].instances = instances < 1 ? 1 : instances;
    LightLock_Unlock(&a.lock);
    free(old);
    return PAL_OK;
}
void PAL_Audio_FreeSound(int slot)
{
    uint8_t *old;
    if (!a.sfx || slot < 0 || slot >= SLOTS) return;
    LightLock_Lock(&a.lock);
    old = a.slot[slot].pcm;
    memset(&a.slot[slot], 0, sizeof a.slot[slot]);
    LightLock_Unlock(&a.lock);
    free(old);
}
pal_result PAL_Audio_Play(int slot, int *outInstance, int loop)
{
    int k;
    if (outInstance != NULL) *outInstance = -1;
    if (!a.sfx || slot < 0 || slot >= SLOTS || a.slot[slot].pcm == NULL) return PAL_ERROR;
    LightLock_Lock(&a.lock);
    for (k = 0; k < a.slot[slot].instances && a.slot[slot].v[k].active; k++) ;
    if (k < a.slot[slot].instances) {
        Voice *v = &a.slot[slot].v[k];
        memset(v, 0, sizeof *v);
        v->step = (a.rate << 12) / RATE;
        v->loop = loop != 0;
        apply(v);
        v->active = 1;
    }
    LightLock_Unlock(&a.lock);
    if (k >= a.slot[slot].instances) return PAL_ERROR;
    if (outInstance != NULL) *outInstance = k;
    return PAL_OK;
}
void PAL_Audio_Stop(int slot, int k)
{
    Voice *v = voice(slot, k);
    if (v == NULL) return;
    LightLock_Lock(&a.lock); v->active = 0; LightLock_Unlock(&a.lock);
}
void PAL_Audio_SetVolume(int slot, int k, int cb)
{
    Voice *v = voice(slot, k);
    if (v == NULL) return;
    LightLock_Lock(&a.lock); v->cb = cb < -10000 ? -10000 : cb > 0 ? 0 : cb; apply(v); LightLock_Unlock(&a.lock);
}
void PAL_Audio_SetPan(int slot, int k, int pan)
{
    Voice *v = voice(slot, k);
    if (v == NULL) return;
    LightLock_Lock(&a.lock); v->pan = pan < -1000 ? -1000 : pan > 1000 ? 1000 : pan; apply(v); LightLock_Unlock(&a.lock);
}
int  PAL_Audio_IsPlaying(int slot, int k)
{
    Voice *v = voice(slot, k);
    int    on;
    if (v == NULL) return 0;
    LightLock_Lock(&a.lock); on = v->active; LightLock_Unlock(&a.lock);
    return on;
}
void PAL_Audio_SetMasterVolume(float s)
{
    int i, k;
    if (!a.sfx) return;
    LightLock_Lock(&a.lock);
    a.master = s < 0 ? 0 : s > 1 ? 1 : s;
    for (i = 0; i < SLOTS; i++)              /* sounds already playing follow too */
        for (k = 0; k < a.slot[i].instances; k++)
            if (a.slot[i].v[k].active) apply(&a.slot[i].v[k]);
    LightLock_Unlock(&a.lock);
}

pal_result PAL_MIDI_Init(void)
{
    pal_result r;

    if (a.music) return PAL_OK;
    r = dsp_up();
    if (r != PAL_OK) return r;
    LightLock_Lock(&a.lock);
    a.musicGain = 256;
    a.music = 1;
    LightLock_Unlock(&a.lock);
    return PAL_OK;
}
void PAL_MIDI_Stop(void)
{
    uint8_t *old;
    if (!a.music) return;
    LightLock_Lock(&a.lock);
    Mds_Stop(&a.syn); old = a.file; a.file = NULL;
    LightLock_Unlock(&a.lock);
    free(old);
}
void PAL_MIDI_Shutdown(void)
{
    if (!a.music) return;
    PAL_MIDI_Stop();
    LightLock_Lock(&a.lock); a.music = 0; LightLock_Unlock(&a.lock);
    dsp_down();
}
pal_result PAL_MIDI_Play(const uint8_t *mds, size_t len)
{
    uint8_t *copy, *old;
    int      ok;
    if (!a.music || mds == NULL || len == 0) return PAL_NOTREADY;
    copy = (uint8_t *)malloc(len);
    if (copy == NULL) return PAL_ERROR;
    memcpy(copy, mds, len);
    LightLock_Lock(&a.lock);
    old = a.file;
    ok = Mds_Start(&a.syn, copy, len, RATE, 1);
    a.file = ok ? copy : NULL;
    a.paused = 0;
    LightLock_Unlock(&a.lock);
    free(old);
    if (!ok) free(copy);
    return ok ? PAL_OK : PAL_ERROR;
}
void PAL_MIDI_Pause(int on)
{
    if (!a.music) return;
    LightLock_Lock(&a.lock); a.paused = on != 0; LightLock_Unlock(&a.lock);
}
void PAL_MIDI_SetVolume(float s)
{
    if (!a.music) return;
    LightLock_Lock(&a.lock);
    a.musicGain = (int)((s < 0 ? 0 : s > 1 ? 1 : s) * 256.0f);
    LightLock_Unlock(&a.lock);
}
int  PAL_MIDI_IsPlaying(void)
{
    int on;
    if (!a.music) return 0;
    LightLock_Lock(&a.lock); on = a.syn.playing && !a.paused; LightLock_Unlock(&a.lock);
    return on;
}
