/*
 * audio_fake_test.c — mixer core tests against a fake PAL audio seam.
 *
 * Links audio.c against a hand-written fake PAL (no libpal.a) so the test can
 * capture every PAL_Audio_* call and drive PAL_Audio_IsPlaying to exercise voice
 * reaping — which the real SDL backend cannot do headless (with no audio device
 * the mixer callback never runs, so instances never self-clear).
 *
 * Covers: play-seam capture, volume/pan centibel mapping (cited to
 * audio-subsystem.md §6), the voice cap (31 usable, channel 0 reserved, §2),
 * the all-instances-busy path (§5), reaping finished voices (§6), and the
 * headless no-op path when PAL_Audio_Init fails.
 *
 * No bundled assets: every clip is a synthetic PCM buffer.
 */
#include "audio.h"
#include "pal.h"
#include "resource.h"

#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Fake PAL audio                                                      */
/* ------------------------------------------------------------------ */

#define FMAX_SLOTS 450
#define FMAX_INST  10

static struct { int loaded; int instances; } fslot[FMAX_SLOTS];
static struct { int active; int loop; } finst[FMAX_SLOTS][FMAX_INST];

static int fake_init_fails;
static int fake_force_not_playing;   /* 1 -> IsPlaying always returns 0 */

static int n_init, n_shutdown, n_load, n_play_ok, n_play_fail, n_stop;
static int n_setvol, n_setpan, n_setmaster;
static int last_vol_slot, last_vol_inst, last_vol_cb;
static int last_pan_slot, last_pan_inst, last_pan;
static int last_master_cb;
static int log_calls;

static void fake_reset(void)
{
    memset(fslot, 0, sizeof(fslot));
    memset(finst, 0, sizeof(finst));
    fake_init_fails = 0;
    fake_force_not_playing = 0;
    n_init = n_shutdown = n_load = n_play_ok = n_play_fail = n_stop = 0;
    n_setvol = n_setpan = n_setmaster = 0;
    last_vol_slot = last_vol_inst = last_vol_cb = -9999;
    last_pan_slot = last_pan_inst = last_pan = -9999;
    last_master_cb = -9999;
    log_calls = 0;
}

pal_result PAL_Audio_Init(int rate, int maxVoices)
{
    (void)rate; (void)maxVoices;
    n_init++;
    if (fake_init_fails) return PAL_ERROR;
    memset(fslot, 0, sizeof(fslot));
    memset(finst, 0, sizeof(finst));
    return PAL_OK;
}
void PAL_Audio_Shutdown(void) { n_shutdown++; }

pal_result PAL_Audio_LoadSound(int slot, const uint8_t *pcm, size_t len, int instances)
{
    if (slot < 0 || slot >= FMAX_SLOTS || !pcm || len == 0) return PAL_ERROR;
    if (instances < 1) instances = 1;
    if (instances > FMAX_INST) return PAL_ERROR;
    fslot[slot].loaded = 1;
    fslot[slot].instances = instances;
    memset(finst[slot], 0, sizeof(finst[slot]));
    n_load++;
    return PAL_OK;
}
void PAL_Audio_FreeSound(int slot)
{
    if (slot < 0 || slot >= FMAX_SLOTS) return;
    fslot[slot].loaded = 0;
    fslot[slot].instances = 0;
}

pal_result PAL_Audio_Play(int slot, int *outInstance, int loop)
{
    int i;
    if (outInstance) *outInstance = -1;
    if (slot < 0 || slot >= FMAX_SLOTS || !fslot[slot].loaded) return PAL_ERROR;
    for (i = 0; i < fslot[slot].instances; i++) {
        if (!finst[slot][i].active) {
            finst[slot][i].active = 1;
            finst[slot][i].loop = loop;
            if (outInstance) *outInstance = i;
            n_play_ok++;
            return PAL_OK;
        }
    }
    n_play_fail++;
    return PAL_ERROR;
}
void PAL_Audio_Stop(int slot, int instance)
{
    if (slot < 0 || slot >= FMAX_SLOTS) return;
    if (instance < 0 || instance >= fslot[slot].instances) return;
    finst[slot][instance].active = 0;
    n_stop++;
}
void PAL_Audio_SetVolume(int slot, int instance, int centibels)
{
    last_vol_slot = slot; last_vol_inst = instance; last_vol_cb = centibels;
    n_setvol++;
}
void PAL_Audio_SetPan(int slot, int instance, int pan)
{
    last_pan_slot = slot; last_pan_inst = instance; last_pan = pan;
    n_setpan++;
}
int PAL_Audio_IsPlaying(int slot, int instance)
{
    if (fake_force_not_playing) return 0;
    if (slot < 0 || slot >= FMAX_SLOTS) return 0;
    if (instance < 0 || instance >= fslot[slot].instances) return 0;
    return finst[slot][instance].active ? 1 : 0;
}
void PAL_Audio_SetMasterVolume(float scalar)
{
    last_master_cb = (int)(scalar * 1000.0f);
    n_setmaster++;
}
void PAL_Log(const char *msg) { (void)msg; log_calls++; }

/* Resource stubs: this test never loads from a pack. */
resource_result Resource_LoadFile(const char *name, void **out, size_t *len)
{
    (void)name; (void)out; (void)len;
    return RESOURCE_ERR_NOTFOUND;
}
void Resource_Free(void *buf) { (void)buf; }

/* ------------------------------------------------------------------ */
/* Test scaffolding                                                    */
/* ------------------------------------------------------------------ */

static int failures;
static int checks;

#define CHECK(cond, msg) do {                                   \
    checks++;                                                   \
    if (!(cond)) { failures++;                                  \
        printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__);\
    }                                                           \
} while (0)

static const uint8_t g_pcm[64] = { 128 };

static void test_play_seam(void)
{
    int s, v;
    printf("test_play_seam\n");
    fake_reset();
    CHECK(Audio_Init(11025, 31) == AUDIO_OK, "init ok");
    CHECK(Audio_IsReady(), "ready");

    s = Audio_RegisterPcm("TEST1", g_pcm, sizeof(g_pcm), 11025, 1, 8, 4);
    CHECK(s >= 0, "register returns slot");
    CHECK(Audio_FindSound("TEST1") == s, "find by name");
    CHECK(Audio_FindSound("test1") == s, "find is case-insensitive");
    CHECK(Audio_FindSound("NOPE") == AUDIO_ERR_NOTFOUND, "missing name");

    v = Audio_Play(s, -600, 500, 0);
    CHECK(v >= 1, "play returns voice >= 1 (channel 0 reserved)");
    CHECK(n_play_ok == 1, "PAL play seam called once");
    CHECK(n_setvol == 1 && last_vol_cb == -600, "SetVolume called with centibels");
    CHECK(n_setpan == 1 && last_pan == 500, "SetPan called with pan");
    CHECK(Audio_IsVoiceActive(v), "voice active");
    CHECK(Audio_VoiceSound(v) == s, "voice bound to sound");
    CHECK(Audio_ActiveVoices() == 1, "one active voice");

    Audio_Stop(v);
    CHECK(n_stop == 1, "PAL stop seam called");
    CHECK(!Audio_IsVoiceActive(v), "voice freed by stop");
    CHECK(Audio_ActiveVoices() == 0, "no active voices after stop");
}

static void test_volume_pan_mapping(void)
{
    int s, v, cb, pan;
    printf("test_volume_pan_mapping\n");
    fake_reset();
    Audio_Init(11025, 31);

    /* Attenuation law (audio §6): -(0.5 + 0.1*priority) * pow(d, snd_pow).
     * With snd_pow = 1.0 the numbers are exact. */
    CHECK(Audio_AttenuationCentibels(0.0f, 1, 1.0f) == 0, "distance 0 -> 0 dB");
    CHECK(Audio_AttenuationCentibels(100.0f, 1, 1.0f) == -60, "p=1 d=100 -> -60");
    CHECK(Audio_AttenuationCentibels(100.0f, 10, 1.0f) == -150, "p=10 d=100 -> -150");
    /* priority-10 attenuates 2.5x faster than priority-1 (audio §6). */
    CHECK(Audio_AttenuationCentibels(200.0f, 10, 1.0f) * 2 ==
          Audio_AttenuationCentibels(200.0f, 1, 1.0f) * 5, "priority ratio 1.5/0.6");
    /* -8000 -> -10000 pre-clamp (audio §6). */
    CHECK(Audio_AttenuationCentibels(1e9f, 10, 1.0f) == -10000, "cliff -> silence");
    CHECK(Audio_AttenuationCentibels(100.0f, 1, 0.0f) ==
          Audio_AttenuationCentibels(100.0f, 1, AUDIO_SND_POW_DEFAULT),
          "snd_pow<=0 falls back to default");

    /* Pan law (audio §6): centred inside 48 units, cos(atan2(dy,dx)-yaw)*1000
     * beyond. */
    CHECK(Audio_PanFromOffset(10.0f, 0.0f, 0.0f) == 0, "inside 48 -> centred");
    CHECK(Audio_PanFromOffset(100.0f, 0.0f, 0.0f) == 1000, "east -> full right");
    CHECK(Audio_PanFromOffset(-100.0f, 0.0f, 0.0f) == -1000, "west -> full left");
    CHECK(Audio_PanFromOffset(0.0f, 100.0f, 0.0f) == 0, "north -> centred");
    /* yaw rotates the listener: facing east, an east sound is now centred. */
    CHECK(Audio_PanFromOffset(100.0f, 0.0f, 1.5707963f) == 0, "yaw rotates pan");

    /* Integration: Audio_PlayAt computes both laws and passes them through. */
    s = Audio_RegisterPcm("LOC", g_pcm, sizeof(g_pcm), 11025, 1, 8, 2);
    cb = Audio_AttenuationCentibels(100.0f, 1, AUDIO_SND_POW_DEFAULT);
    pan = Audio_PanFromOffset(100.0f, 0.0f, 0.0f);
    v = Audio_PlayAt(s, 100.0f, 1, 100.0f, 0.0f, 0.0f, 0);
    CHECK(v >= 1, "playat returns a voice");
    CHECK(last_vol_cb == cb, "playat centibels match the law");
    CHECK(last_pan == pan && pan == 1000, "playat pan matches the law");
}

static void test_voice_cap(void)
{
    int i, v, voices[AUDIO_MAX_VOICES];
    int s0, s1, s2, s3;
    printf("test_voice_cap\n");
    fake_reset();
    Audio_Init(11025, 31);

    /* Four slots x 10 instances = 40 instances, more than the 31-voice pool, so
     * the pool (not the instance count) is what runs out. */
    s0 = Audio_RegisterPcm("A", g_pcm, sizeof(g_pcm), 11025, 1, 8, 10);
    s1 = Audio_RegisterPcm("B", g_pcm, sizeof(g_pcm), 11025, 1, 8, 10);
    s2 = Audio_RegisterPcm("C", g_pcm, sizeof(g_pcm), 11025, 1, 8, 10);
    s3 = Audio_RegisterPcm("D", g_pcm, sizeof(g_pcm), 11025, 1, 8, 10);
    CHECK(s0 >= 0 && s1 >= 0 && s2 >= 0 && s3 >= 0, "four slots registered");

    for (i = 0; i < AUDIO_MAX_VOICES; i++) {
        int slot = (i % 4 == 0) ? s0 : (i % 4 == 1) ? s1 : (i % 4 == 2) ? s2 : s3;
        voices[i] = Audio_Play(slot, 0, 0, 0);
        CHECK(voices[i] >= 1, "voice allocated within cap");
    }
    CHECK(Audio_ActiveVoices() == AUDIO_MAX_VOICES, "31 voices active");

    /* Pool exhausted -> failure (no priority preemption in this API). */
    v = Audio_Play(s0, 0, 0, 0);
    CHECK(v == AUDIO_ERR_NOVOICE, "32nd play -> NOVOICE");

    /* Reap finished voices, then the pool is usable again. */
    fake_force_not_playing = 1;
    Audio_Update();
    CHECK(Audio_ActiveVoices() == 0, "Audio_Update reaped all voices");
    fake_force_not_playing = 0;
    v = Audio_Play(s0, 0, 0, 0);
    CHECK(v >= 1, "play succeeds after reap");
}

static void test_instance_busy(void)
{
    int v1, v2;
    printf("test_instance_busy\n");
    fake_reset();
    Audio_Init(11025, 31);
    int s = Audio_RegisterPcm("SOLO", g_pcm, sizeof(g_pcm), 11025, 1, 8, 1);
    CHECK(s >= 0, "single-instance slot");
    v1 = Audio_Play(s, 0, 0, 0);
    CHECK(v1 >= 1, "first play ok");
    v2 = Audio_Play(s, 0, 0, 0);
    CHECK(v2 == AUDIO_ERR_NOINSTANCE, "second play -> all instances busy");
    CHECK(Audio_ActiveVoices() == 1, "only one voice consumed");
}

static void test_reap(void)
{
    int v;
    printf("test_reap\n");
    fake_reset();
    Audio_Init(11025, 31);
    int s = Audio_RegisterPcm("R", g_pcm, sizeof(g_pcm), 11025, 1, 8, 2);
    v = Audio_Play(s, 0, 0, 0);
    CHECK(v >= 1, "played");
    Audio_Update();
    CHECK(Audio_IsVoiceActive(v), "still active while playing");
    fake_force_not_playing = 1;
    Audio_Update();
    CHECK(!Audio_IsVoiceActive(v), "reaped when not playing");
}

static void test_headless(void)
{
    int s, v;
    printf("test_headless\n");
    fake_reset();
    fake_init_fails = 1;
    CHECK(Audio_Init(11025, 31) == AUDIO_ERR_NOTREADY, "init fails -> NOTREADY");
    CHECK(!Audio_IsReady(), "not ready");
    s = Audio_RegisterPcm("X", g_pcm, sizeof(g_pcm), 11025, 1, 8, 1);
    CHECK(s == AUDIO_ERR_NOTREADY, "register no-ops when not ready");
    v = Audio_Play(0, 0, 0, 0);
    CHECK(v == AUDIO_ERR_NOTREADY, "play no-ops when not ready");
    Audio_Update();
    Audio_Stop(1);
    Audio_SetMaster(0.5f);
    CHECK(n_setmaster == 0, "no PAL calls while not ready");
}

static void test_stop_sound(void)
{
    int a, b;
    printf("test_stop_sound\n");
    fake_reset();
    Audio_Init(11025, 31);
    int s = Audio_RegisterPcm("S", g_pcm, sizeof(g_pcm), 11025, 1, 8, 2);
    a = Audio_Play(s, 0, 0, 0);
    b = Audio_Play(s, 0, 0, 0);
    CHECK(a >= 1 && b >= 1, "two voices on one sound");
    CHECK(Audio_ActiveVoices() == 2, "two active");
    Audio_StopSound(s);
    CHECK(Audio_ActiveVoices() == 0, "StopSound freed both");
}

int main(void)
{
    printf("== audio_fake_test ==\n");
    test_play_seam();
    test_volume_pan_mapping();
    test_voice_cap();
    test_instance_busy();
    test_reap();
    test_headless();
    test_stop_sound();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
