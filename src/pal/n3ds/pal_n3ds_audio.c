/*
 * pal_n3ds_audio.c - sound effects and the MIDI score for the 3DS backend.
 *
 * Provenance: original code. The sound chip does the work: each effect has a voice of it to itself, which reads the
 * samples as they are (8 bits, signed), brings them to its own rate and mixes them. The CD's tracks have a voice as
 * well (pal_n3ds_music.c). Only the .MDS score, for who has no tracks, is made by the processor: a thread on the
 * system's core keeps three buffers full. Voices: 0 the score, 1 a movie, 2 a track, 3 to 23 effects.
 *
 * The samples are kept in the main heap, all that the game has loaded: 2.9 MB by the end of it. The chip cannot read there,
 * and in the memory where it can the pictures need every megabyte. So there is one place of fixed size for the effects that
 * are playing or did lately; what has been quiet the longest makes room.
 *
 * What the calls promise is as on the desktop: 10 instances per slot, busy = refuse, loop, volume, pan.
 *
 * The DSP needs the console's own firmware dump (sdmc:/3ds/dspfirm.cdc). Without it
 * ndspInit fails and the game runs silent: PAL_Audio_Init says PAL_NOTAVAILABLE.
 */
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/mds_synth.h"
#include "../common/sfxmix.h"
#include "../pal.h"
#include "pal_n3ds_audio.h"

#define SLOTS     450
#define INSTANCES 10
#define CHANNEL   3              /* the effects' first */
#define CHANNELS  21             /* the original has 31 voices; here the engine counts to 20 and its voice 0 takes the last one */
#define RATE      22050          /* of the score */
#define FRAMES    736            /* ~33 ms per buffer */
#define BUFFERS   3
#define POOL      (1024u * 1024u)         /* the largest effect has 133 KB */

typedef struct { int8_t channel; int cb, pan; } Voice;        /* 0 = it has none, else its number + 1 */
typedef struct { int8_t *pcm; uint32_t len, at; int instances, placed; u64 used, stopped; Voice v[INSTANCES]; } Slot;      /* `at` in the pool */

static struct {
    int         dsp, sfx, music, movie, tracks, paused, musicGain;
    float       master;
    uint32_t    rate, bytes, most;       /* of effects in memory */
    int         refused, moved;
    int8_t     *pool;
    int16_t     order[SLOTS];            /* the slots that have a place, as they lie */
    int         placed;
    u64         hushed;                  /* when the last one was stopped of those that have lost their place */
    Slot       *slot;
    ndspWaveBuf effect[CHANNELS];
    uint8_t     used[CHANNELS];
    /* the score's */
    int16_t    *buf[BUFFERS];
    ndspWaveBuf wb[BUFFERS];
    LightLock   lock;
    Thread      thread;
    LightEvent  wake;
    volatile int quit;
    uint8_t    *file;
    MdsSynth    syn;
} a;

static pal_result dsp_up(void)
{
    if (a.dsp) return PAL_OK;
    if (R_FAILED(ndspInit())) {
        PAL_Log("AUDIO: no DSP firmware (sdmc:/3ds/dspfirm.cdc); the game runs silent");
        return PAL_NOTAVAILABLE;
    }
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspSetClippingMode(NDSP_CLIP_SOFT);     /* many effects at once are bent, not cut */
    a.dsp = 1;
    return PAL_OK;
}
static void dsp_down(void)
{
    if (!a.dsp || a.sfx || a.music || a.movie || a.tracks) return;
    ndspExit();
    a.dsp = 0;
}

/* Movies and the CD's tracks have a voice of their own; this file alone brings the service up and down. */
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
int N3dsAudio_MusicHold(void)
{
    if (a.tracks || dsp_up() != PAL_OK) return 0;
    a.tracks = 1;
    return 1;
}
void N3dsAudio_MusicRelease(void)
{
    if (!a.tracks) return;
    a.tracks = 0;
    dsp_down();
}

/* ---- effects: all of it is the game's thread ---- */

/* PORT DECISION: twice as recorded, for the console's small speakers (the owner could hardly hear the effects when it
 * was half). At the SFX volume the game starts with, 0.5, an effect close by then just reaches the full height. */
#define LOUD 2.0f

static void apply(const Voice *v)
{
    float mix[12] = { 0.0f };

    if (v->channel == 0) return;
    sfx_gain(v->cb, v->pan, a.master, LOUD, &mix[0], &mix[1]);
    ndspChnSetMix(CHANNEL + v->channel - 1, mix);
}

/* Is it still heard? If not, its channel is free again. */
static int heard(Voice *v)
{
    const int c = v->channel - 1;

    if (c < 0) return 0;
    if (a.effect[c].looping || *(volatile u8 *)&a.effect[c].status != NDSP_WBUF_DONE) return 1;
    a.used[c] = 0;
    v->channel = 0;
    return 0;
}

static void quiet(Slot *sl, Voice *v)
{
    if (!heard(v)) return;
    ndspChnWaveBufClear(CHANNEL + v->channel - 1);
    a.used[v->channel - 1] = 0;
    v->channel = 0;
    sl->stopped = svcGetSystemTick();
}

/* The chip hears of it with its next frame, and may read the samples until then: before something else is put there. */
static void settle(void)
{
    while (svcGetSystemTick() - a.hushed < SYSCLOCK_ARM11 / 100)
        svcSleepThread(2 * 1000 * 1000);
}

static int silent(Slot *sl)
{
    int k;

    for (k = 0; k < sl->instances; k++)
        if (heard(&sl->v[k])) return 0;
    return 1;
}

static void out(int n)                   /* the n-th in the pool; nothing of it may be playing */
{
    a.slot[a.order[n]].placed = 0;
    if (a.slot[a.order[n]].stopped > a.hushed)
        a.hushed = a.slot[a.order[n]].stopped;
    memmove(&a.order[n], &a.order[n + 1], (size_t)(--a.placed - n) * sizeof a.order[0]);
}

/* Where the chip can read it. 0 = everything there is playing. */
static int place(int slot)
{
    Slot *sl = &a.slot[slot];
    int   n, last;

    sl->used = svcGetSystemTick();
    if (sl->placed) return 1;
    for (;;) {
        uint32_t from = 0u;

        for (n = 0; n <= a.placed; n++) {    /* the first gap that is large enough */
            const uint32_t to = n < a.placed ? a.slot[a.order[n]].at : POOL;

            if (to - from >= sl->len) {
                settle();
                memmove(&a.order[n + 1], &a.order[n], (size_t)(a.placed++ - n) * sizeof a.order[0]);
                a.order[n] = (int16_t)slot;
                sl->at = from;
                sl->placed = 1;
                memcpy(a.pool + from, sl->pcm, sl->len);
                DSP_FlushDataCache(a.pool + from, sl->len);
                a.moved++;
                return 1;
            }
            if (n < a.placed)
                from = (to + a.slot[a.order[n]].len + 31u) & ~31u;
        }
        for (n = 0, last = -1; n < a.placed; n++)
            if (silent(&a.slot[a.order[n]]) && (last < 0 || a.slot[a.order[n]].used < a.slot[a.order[last]].used))
                last = n;
        if (last < 0) return 0;
        out(last);
    }
}

static void let_go(int slot)
{
    Slot *sl = &a.slot[slot];
    int   k, n;

    if (sl->pcm == NULL) return;
    for (k = 0; k < sl->instances; k++)
        quiet(sl, &sl->v[k]);
    for (n = 0; n < a.placed; n++)
        if (a.order[n] == slot) { out(n); break; }
    free(sl->pcm);
    a.bytes -= sl->len;
    memset(sl, 0, sizeof *sl);
}

pal_result PAL_Audio_Init(int rate, int maxVoices)
{
    pal_result r;

    (void)maxVoices;                         /* the chip has its own number */
    if (a.sfx) return PAL_OK;
    if (rate < 4000 || rate > 48000) return PAL_ERROR;
    r = dsp_up();
    if (r != PAL_OK) return r;
    a.slot = (Slot *)calloc(SLOTS, sizeof *a.slot);
    a.pool = (int8_t *)linearAlloc(POOL);
    if (a.slot == NULL || a.pool == NULL) {
        free(a.slot);
        linearFree(a.pool);
        a.slot = NULL;
        a.pool = NULL;
        dsp_down();
        return PAL_ERROR;
    }
    memset(a.used, 0, sizeof a.used);
    a.rate = (uint32_t)rate;
    a.master = 1.0f;
    a.bytes = a.most = 0u;
    a.refused = a.moved = a.placed = 0;
    a.sfx = 1;
    return PAL_OK;
}
void PAL_Audio_Shutdown(void)
{
    char line[96];
    int  i;

    if (!a.sfx) return;
    for (i = 0; i < CHANNELS; i++)
        ndspChnWaveBufClear(CHANNEL + i);
    svcSleepThread(10 * 1000 * 1000);
    linearFree(a.pool);
    a.pool = NULL;
    for (i = 0; i < SLOTS; i++) free(a.slot[i].pcm);
    free(a.slot);
    a.slot = NULL;
    a.sfx = 0;
    snprintf(line, sizeof line, "AUDIO: %lu KB of effects at the most, %d given to the chip, %d refused", a.most / 1024u, a.moved, a.refused);
    PAL_Log(line);
    dsp_down();
}
/* One of the chip's is kept back for the engine's voice 0, which it does not count. */
int PAL_Audio_Voices(void) { return CHANNELS - 1; }

static Voice *voice(int slot, int k)
{
    if (!a.sfx || slot < 0 || slot >= SLOTS || k < 0 || k >= a.slot[slot].instances) return NULL;
    return &a.slot[slot].v[k];
}
pal_result PAL_Audio_LoadSound(int slot, const uint8_t *pcm, size_t len, int instances)
{
    int8_t *to;
    size_t  i;

    if (!a.sfx || slot < 0 || slot >= SLOTS || pcm == NULL || len == 0 || len > 0xfffff ||
        instances > INSTANCES)
        return PAL_ERROR;
    if (len > POOL) return PAL_ERROR;
    to = (int8_t *)malloc(len);
    if (to == NULL) return PAL_ERROR;
    for (i = 0; i < len; i++)
        to[i] = (int8_t)(pcm[i] ^ 0x80u);    /* the chip counts from the middle */
    let_go(slot);
    a.slot[slot].pcm = to;
    a.slot[slot].len = (uint32_t)len;
    a.slot[slot].instances = instances < 1 ? 1 : instances;
    a.bytes += (uint32_t)len;
    a.most = a.bytes > a.most ? a.bytes : a.most;
    return PAL_OK;
}
void PAL_Audio_FreeSound(int slot)
{
    if (a.sfx && slot >= 0 && slot < SLOTS) let_go(slot);
}
pal_result PAL_Audio_Play(int slot, int *outInstance, int loop)
{
    Slot *sl;
    int   k, c, s, i;

    if (outInstance != NULL) *outInstance = -1;
    if (!a.sfx || slot < 0 || slot >= SLOTS || a.slot[slot].pcm == NULL) return PAL_ERROR;
    sl = &a.slot[slot];
    for (k = 0; k < sl->instances && heard(&sl->v[k]); k++) ;
    if (k >= sl->instances) return PAL_ERROR;
    for (c = 0; c < CHANNELS && a.used[c]; c++) ;
    if (c == CHANNELS) {                     /* some may be over, and nobody has asked */
        for (s = 0; s < SLOTS; s++)
            for (i = 0; i < a.slot[s].instances; i++) (void)heard(&a.slot[s].v[i]);
        for (c = 0; c < CHANNELS && a.used[c]; c++) ;
        if (c == CHANNELS) { a.refused++; return PAL_ERROR; }
    }
    if (!place(slot)) { a.refused++; return PAL_ERROR; }
    a.used[c] = 1;
    sl->v[k] = (Voice){ .channel = (int8_t)(c + 1) };
    a.effect[c] = (ndspWaveBuf){ .data_pcm8 = a.pool + sl->at, .nsamples = sl->len, .looping = loop != 0 };
    c += CHANNEL;
    ndspChnReset(c);
    ndspChnSetInterp(c, NDSP_INTERP_POLYPHASE);
    ndspChnSetFormat(c, NDSP_FORMAT_MONO_PCM8);
    ndspChnSetRate(c, (float)a.rate);
    apply(&sl->v[k]);
    ndspChnWaveBufAdd(c, &a.effect[c - CHANNEL]);
    if (outInstance != NULL) *outInstance = k;
    return PAL_OK;
}
void PAL_Audio_Stop(int slot, int k)
{
    Voice *v = voice(slot, k);
    if (v != NULL) quiet(&a.slot[slot], v);
}
void PAL_Audio_SetVolume(int slot, int k, int cb)
{
    Voice *v = voice(slot, k);
    if (v == NULL) return;
    v->cb = cb < -10000 ? -10000 : cb > 0 ? 0 : cb;
    apply(v);
}
void PAL_Audio_SetPan(int slot, int k, int pan)
{
    Voice *v = voice(slot, k);
    if (v == NULL) return;
    v->pan = pan < -1000 ? -1000 : pan > 1000 ? 1000 : pan;
    apply(v);
}
int  PAL_Audio_IsPlaying(int slot, int k)
{
    Voice *v = voice(slot, k);
    return v != NULL && heard(v);
}
void PAL_Audio_SetMasterVolume(float s)
{
    int i, k;
    if (!a.sfx) return;
    a.master = s < 0 ? 0 : s > 1 ? 1 : s;
    for (i = 0; i < SLOTS; i++)              /* sounds already playing follow too */
        for (k = 0; k < a.slot[i].instances; k++)
            apply(&a.slot[i].v[k]);
}

/* ---- the MIDI score ---- */

static void mix(int16_t *out)
{
    static int32_t acc[2 * FRAMES];
    int            i;

    memset(acc, 0, sizeof acc);
    LightLock_Lock(&a.lock);
    if (!a.paused)
        Mds_Mix(&a.syn, acc, FRAMES, a.musicGain);
    LightLock_Unlock(&a.lock);
    for (i = 0; i < 2 * FRAMES; i++)
        out[i] = sfx_limit(acc[i]);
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

static void score_down(void)
{
    int i;

    ndspSetCallback(NULL, NULL);
    if (a.thread != NULL) {
        a.quit = 1;
        LightEvent_Signal(&a.wake);
        threadJoin(a.thread, U64_MAX);
        threadFree(a.thread);
        a.thread = NULL;
        ndspChnWaveBufClear(0);
        svcSleepThread(10 * 1000 * 1000);
    }
    for (i = 0; i < BUFFERS; i++) {
        linearFree(a.buf[i]);
        a.buf[i] = NULL;
    }
}

static int score_up(void)
{
    float vol[12] = { 1.0f, 1.0f };
    int   i, core = 1;

    LightLock_Init(&a.lock);
    LightEvent_Init(&a.wake, RESET_ONESHOT);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    ndspChnSetMix(0, vol);
    for (i = 0; i < BUFFERS; i++) {
        a.buf[i] = (int16_t *)linearAlloc(FRAMES * 4);
        if (a.buf[i] == NULL) { score_down(); return 0; }
        memset(a.buf[i], 0, FRAMES * 4);
        a.wb[i] = (ndspWaveBuf){ .data_vaddr = a.buf[i], .nsamples = FRAMES };
    }
    a.quit = 0;
    ndspSetCallback(on_frame, NULL);
    /* On the system's core if it lends some of it, ahead of the drawing helper there. */
    a.thread = N3ds_SecondCore ? threadCreate(feeder, NULL, 16 * 1024, 0x18, 1, false) : NULL;
    if (a.thread == NULL) {
        core = 0;
        a.thread = threadCreate(feeder, NULL, 16 * 1024, 0x18, -2, false);
    }
    if (a.thread == NULL) { score_down(); return 0; }
    PAL_Log(core == 1 ? "MUSIC: the score is made on core 1" : "MUSIC: the score is made on core 0");
    return 1;
}

pal_result PAL_MIDI_Init(void)
{
    pal_result r;

    if (a.music) return PAL_OK;
    r = dsp_up();
    if (r != PAL_OK) return r;
    a.musicGain = 256;
    if (!score_up()) { dsp_down(); return PAL_ERROR; }
    a.music = 1;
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
    a.music = 0;
    score_down();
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
