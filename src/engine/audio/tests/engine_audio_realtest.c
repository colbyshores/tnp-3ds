/*
 * engine_audio_realtest.c — end-to-end sound provider test against a real pack.
 *
 *   engine_audio_realtest <pack.vpk>
 *
 * Mounts the pack, brings up the mixer + SEQ sound table, spawns a real entity,
 * and drives EngineAudio_SoundProvider exactly as the pcode sound prims do.
 * Checks the SND_Play behaviours the provider owns:
 *   - sound index -> SEQ record -> WAV -> mixer voice;
 *   - Manhattan attenuation (literal expected value) and pan;
 *   - (emitter, sound) dedup;
 *   - negative id / forceSound = stop-then-restart;
 *   - stopSound, stop-all (-1), and stop for a destroyed emitter;
 *   - out-of-range / negative / NULL-pool events are dropped.
 */
#include "audio/engine_audio.h"
#include "audio/audio.h"
#include "entity/entity.h"
#include "seq/seq.h"
#include "resource.h"
#include "pcode/prims.h"

#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <math.h>

static int checks;
static int failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) {
        printf("  ok    %s\n", what);
        return;
    }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* Render-flags seam used by the cap test. The provider returns whatever the test
 * sets here; bit 0x04000000 (SND_Play decomp 107992) raises the cap to 6. The
 * audio lane is decoupled from the CLACTORS lane, so the test drives the seam with
 * a raw flag value rather than including clactors.h. */
static uint32_t g_test_render_flags;
static uint32_t test_render_flags_provider(int emitterIndex, void *user)
{
    (void)emitterIndex;
    (void)user;
    return g_test_render_flags;
}

int main(int argc, char **argv)
{
    const char *vpk;
    EntityPool pool;
    int slot;
    int v, v2;
    int handle;
    char path[64], spath[7][64];
    int  sk;

    if (argc < 2) {
        printf("usage: engine_audio_realtest <pack.vpk>\n");
        return 2;
    }
    vpk = argv[1];

    if (Resource_Init(vpk) != RESOURCE_OK) {
        printf("FAIL: could not mount %s\n", vpk);
        return 2;
    }

    /* Independent SEQ check first: EngineAudio_Init copies the records into
     * audio-owned storage and releases the shared registry, so the global
     * Seq_* queries are only meaningful before that. */
    check(Seq_Init() == SEQ_OK, "SEQ loaded");
    check(Seq_SoundCount() == 397, "SEQ sound table has 397 retail records");
    check(Seq_SoundName(0) != NULL && strcmp(Seq_SoundName(0), "swim2") == 0,
          "sound 0 is swim2 (retail)");
    check(Seq_SoundPath(0, path, sizeof(path)) == SEQ_OK, "sound 0 path");
    for (sk = 0; sk < 7; sk++)
        check(Seq_SoundPath(sk, spath[sk], sizeof(spath[sk])) == SEQ_OK,
              "sound path for the cap test");
    Seq_Shutdown();

    if (EngineAudio_Init() != 0) {
        printf("FAIL: EngineAudio_Init (no mixer)\n");
        Resource_Shutdown();
        return 2;
    }

    /* Listener at the origin, looking +X. Emitter at (60,80): Manhattan
     * distance 140 but Euclidean 100; atan2(80,60) gives pan 600, and the
     * priority-5 attenuation at d=140 is -170 centibels. */
    EngineAudio_SetListener(0.0f, 0.0f, 0.0f, 0.0f);

    EntityPool_Init(&pool);
    slot = Entity_Spawn(&pool, 60.0f, 80.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    check(slot >= 0, "spawned a real emitter entity");
    EngineAudio_SetEntityPool(&pool);

    handle = -1;

    /* --- play: voice, sound, attenuation, pan ------------------------ */
    v = EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY);
    check(v >= 1, "playSound starts a mixer voice");
    check(Audio_ActiveVoices() == 1, "exactly one active voice");
    handle = Audio_FindSound(path);
    check(handle >= 0, "clip loaded and cached by resource path");
    check(Audio_VoiceSound(v) == handle, "voice plays the mapped sound");

    check(Audio_VoiceCentibels(v) == -170,
          "literal: Manhattan 140, priority 5 -> -170 centibels");
    check(Audio_VoiceCentibels(v) != -120,
          "attenuation is not the Euclidean-100 value (-120)");
    check(Audio_VoicePan(v) == 600,
          "emitter at (60,80) with yaw 0 pans 600");

    /* --- dedup (actor, sound) --------------------------------------- */
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY) == 0,
          "second play of the same (emitter, sound) is deduped");
    check(Audio_ActiveVoices() == 1, "dedup left one voice");

    /* --- stopSound --------------------------------------------------- */
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_STOP) == 0,
          "stopSound returns no voice");
    check(Audio_ActiveVoices() == 0, "stopSound freed the voice");

    /* --- forceSound(positive) = stop-then-restart -------------------- */
    v = EngineAudio_SoundProvider(NULL, slot, 1, PCODE_PRIM_SOUND_PLAY);
    check(v >= 1, "playSound starts sound 1");
    v2 = EngineAudio_SoundProvider(NULL, slot, 1, PCODE_PRIM_SOUND_FORCE);
    check(v2 >= 1, "forceSound(positive) returns a restarted voice");
    check(Audio_ActiveVoices() == 1,
          "forceSound stopped the old instance and started one (net 1)");
    check(Audio_VoiceSound(v2) == Audio_FindSound("sounds\\spit1.wav"),
          "restarted voice plays spit1");
    check(EngineAudio_SoundProvider(NULL, slot, 1, PCODE_PRIM_SOUND_STOP) == 0 &&
              Audio_ActiveVoices() == 0,
          "stopSound clears the restarted voice");

    /* --- forceSound(0) negates to 0 -> PLAY -------------------------- */
    v = EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_FORCE);
    check(v >= 1, "forceSound(0) plays (negation of 0 is 0)");
    check(Audio_ActiveVoices() == 1, "forceSound(0) left one voice");

    /* --- stopSound(-2) compares literally, stops nothing ------------- */
    check(EngineAudio_SoundProvider(NULL, slot, -2, PCODE_PRIM_SOUND_STOP) == 0,
          "stopSound(-2) returns no voice");
    check(Audio_ActiveVoices() == 1, "stopSound(-2) did not stop sound 0");

    /* --- stopSound(-1) stops every sound of that emitter -------------- */
    check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0,
          "stopSound(-1) returns no voice");
    check(Audio_ActiveVoices() == 0, "stopSound(-1) stopped all of the emitter");

    /* --- per-emitter loop cap: at most 3 channels per (entity, loop) -- */
    {
        int k, active, seen[4] = { 0, 0, 0, 0 };
        int hs[4];
        for (k = 0; k < 4; k++)
            check(EngineAudio_SoundProvider(NULL, slot, k, PCODE_PRIM_SOUND_PLAY) >= 1,
                  "cap test starts a sound");
        /* Handles only exist after the plays load/caches each clip. */
        hs[0] = Audio_FindSound(spath[0]);
        hs[1] = Audio_FindSound(spath[1]);
        hs[2] = Audio_FindSound(spath[2]);
        hs[3] = Audio_FindSound(spath[3]);
        check(hs[0] >= 0 && hs[1] >= 0 && hs[2] >= 0 && hs[3] >= 0,
              "all four cap-test clips are cached");
        active = Audio_ActiveVoices();
        check(active == 3, "per-emitter cap holds 3 loop-0 channels");
        for (k = 1; k <= AUDIO_MAX_VOICES; k++) {
            int q;
            if (!Audio_IsVoiceActive(k))
                continue;
            for (q = 0; q < 4; q++)
                if (Audio_VoiceSound(k) == hs[q])
                    seen[q] = 1;
        }
        /* Retail stops matching channels past the second in index order, so the
         * two lowest channel slots (sounds 0 and 1) survive plus the new sound 3;
         * sound 2 occupied channel 3 and was stopped. */
        check(seen[0] && seen[1] && !seen[2] && seen[3],
              "cap keeps the two lowest channels plus the new one");
        check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0 &&
                  Audio_ActiveVoices() == 0, "cap test cleanup stops all");
    }

    /* --- per-emitter cap via the render-flags seam: 3 vs 6 ---------- */
    {
        int k, active, all;
        int hs[6], seen[6];
        const uint32_t CAP6 = 0x04000000u;   /* SND_Play decomp 107992 */

        /* seam installed but flag clear: the cap stays the 3-channel form */
        g_test_render_flags = 0;
        EngineAudio_SetRenderFlagsProvider(test_render_flags_provider, NULL);
        for (k = 0; k < 6; k++)
            check(EngineAudio_SoundProvider(NULL, slot, k, PCODE_PRIM_SOUND_PLAY) >= 1,
                  "cap6 (flag off) starts a sound");
        for (k = 0; k < 6; k++)
            hs[k] = Audio_FindSound(spath[k]);
        active = Audio_ActiveVoices();
        check(active == 3, "flag off: per-emitter cap holds 3 loop-0 channels");
        for (k = 0; k < 6; k++) seen[k] = 0;
        for (k = 1; k <= AUDIO_MAX_VOICES; k++) {
            int q;
            if (!Audio_IsVoiceActive(k))
                continue;
            for (q = 0; q < 6; q++)
                if (Audio_VoiceSound(k) == hs[q])
                    seen[q] = 1;
        }
        /* cap 3 keeps the two lowest channels (sounds 0,1) plus the newest (5) */
        check(seen[0] && seen[1] && !seen[2] && !seen[3] && !seen[4] && seen[5],
              "flag off: two lowest channels plus the new one survive");
        check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0 &&
                  Audio_ActiveVoices() == 0, "cap6 (flag off) cleanup");

        /* seam installed with bit 0x04000000: the cap rises to 6 */
        g_test_render_flags = CAP6;
        for (k = 0; k < 6; k++)
            check(EngineAudio_SoundProvider(NULL, slot, k, PCODE_PRIM_SOUND_PLAY) >= 1,
                  "cap6 (flag on) starts a sound");
        active = Audio_ActiveVoices();
        check(active == 6, "flag on: per-emitter cap holds 6 loop-0 channels");
        for (k = 0; k < 6; k++) seen[k] = 0;
        for (k = 1; k <= AUDIO_MAX_VOICES; k++) {
            int q;
            if (!Audio_IsVoiceActive(k))
                continue;
            for (q = 0; q < 6; q++)
                if (Audio_VoiceSound(k) == hs[q])
                    seen[q] = 1;
        }
        all = 1;
        for (k = 0; k < 6; k++)
            if (!seen[k])
                all = 0;
        check(all, "flag on: all six channels survive (cap raised to 6)");
        /* a seventh play must evict the oldest, not add a seventh */
        {
            int h6;
            int seen6 = 0, seen5 = 0;
            check(EngineAudio_SoundProvider(NULL, slot, 6, PCODE_PRIM_SOUND_PLAY) >= 1,
                  "flag on: seventh play starts");
            h6 = Audio_FindSound(spath[6]);
            check(h6 >= 0, "flag on: seventh clip cached");
            check(Audio_ActiveVoices() == 6,
                  "flag on: seventh play keeps the cap at 6");
            for (k = 1; k <= AUDIO_MAX_VOICES; k++) {
                if (!Audio_IsVoiceActive(k))
                    continue;
                if (Audio_VoiceSound(k) == h6) seen6 = 1;
                if (Audio_VoiceSound(k) == hs[5]) seen5 = 1;
            }
            /* ascending-index rule: the sixth matching channel (sound 5) is
             * stopped, the first five survive plus the new sound 6. */
            printf("DBG7 spath6=[%s] hs5=%d h6=%d active=%d seen5=%d seen6=%d\n",
                   spath[6],
                   hs[5], h6, Audio_ActiveVoices(), seen5, seen6);
            for (k = 1; k <= AUDIO_MAX_VOICES; k++)
                if (Audio_IsVoiceActive(k)) printf("  v%d sound=%d\n", k, Audio_VoiceSound(k));
            check(seen6 && !seen5,
                  "flag on: seventh play evicts the sixth channel and adds the new sound");
        }
        check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0 &&
                  Audio_ActiveVoices() == 0, "cap6 (flag on) cleanup");

        /* removing the seam restores the fixed 3-channel cap */
        EngineAudio_SetRenderFlagsProvider(NULL, NULL);
        g_test_render_flags = 0;
        for (k = 0; k < 6; k++)
            check(EngineAudio_SoundProvider(NULL, slot, k, PCODE_PRIM_SOUND_PLAY) >= 1,
                  "cap6 (no seam) starts a sound");
        check(Audio_ActiveVoices() == 3, "no seam: cap is back to 3 channels");
        check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0 &&
                  Audio_ActiveVoices() == 0, "cap6 (no seam) cleanup");
    }

    /* --- 10 Hz positional refresh ----------------------------------- */
    v = EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY);
    check(v >= 1, "play for the refresh test");
    {
        Entity *pe = Entity_At(&pool, slot);
        Entity_SetOrigin(pe, 0.0f, 100.0f, 0.0f);   /* Manhattan 100, pan centre */
    }
    EngineAudio_RefreshPositions();
    check(Audio_VoiceCentibels(v) == -120,
          "refresh recomputes attenuation (d=100, priority 5 -> -120)");
    check(Audio_VoicePan(v) == 0,
          "refresh recomputes pan at (0,100) with yaw 0 -> 0");
    check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0 &&
              Audio_ActiveVoices() == 0, "refresh test cleanup");

    /* --- snd_pow configuration seam --------------------------------- */
    {
        int cb_default, cb_pow2;
        Entity *pe = Entity_At(&pool, slot);
        Entity_SetOrigin(pe, 20.0f, 0.0f, 0.0f);   /* Manhattan 20, pan centred */

        check(EngineAudio_SoundPower() == AUDIO_SND_POW_DEFAULT,
              "snd_pow defaults to AUDIO_SND_POW_DEFAULT");
        v = EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY);
        check(v >= 1, "play for the snd_pow test");
        cb_default = Audio_VoiceCentibels(v);
        check(cb_default == -22,
              "snd_pow default: d=20 priority 5 -> -22 centibels");

        EngineAudio_SetSoundPower(2.0f);
        check(EngineAudio_SoundPower() == 2.0f, "setter stores snd_pow");
        EngineAudio_RefreshPositions();
        cb_pow2 = Audio_VoiceCentibels(v);
        check(cb_pow2 == -400,
              "snd_pow 2.0 refresh: d=20 priority 5 -> -400 centibels");
        check(cb_pow2 != cb_default, "snd_pow change alters attenuation");

        /* the spawn path uses the configured exponent too: stop, replay */
        check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0 &&
                  Audio_ActiveVoices() == 0, "snd_pow mid-test stop");
        v = EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY);
        check(v >= 1 && Audio_VoiceCentibels(v) == -400,
              "snd_pow 2.0 spawn attenuation matches refresh (-400)");
        check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0 &&
                  Audio_ActiveVoices() == 0, "snd_pow spawn-path cleanup");

        /* clamping / validation (retail range is not pinned; port seam) */
        EngineAudio_SetSoundPower(0.0f);
        check(EngineAudio_SoundPower() == ENGINE_AUDIO_SND_POW_MIN,
              "snd_pow below range clamps to the minimum");
        EngineAudio_SetSoundPower(-3.0f);
        check(EngineAudio_SoundPower() == ENGINE_AUDIO_SND_POW_MIN,
              "negative snd_pow clamps to the minimum");
        EngineAudio_SetSoundPower(1e9f);
        check(EngineAudio_SoundPower() == ENGINE_AUDIO_SND_POW_MAX,
              "snd_pow above range clamps to the maximum");
        EngineAudio_SetSoundPower(1.5f);
        EngineAudio_SetSoundPower(NAN);
        check(EngineAudio_SoundPower() == 1.5f,
              "NaN snd_pow is rejected (mid value unchanged)");
        EngineAudio_SetSoundPower(INFINITY);
        check(EngineAudio_SoundPower() == 1.5f,
              "infinite snd_pow is rejected (mid value unchanged)");

        EngineAudio_SetSoundPower(AUDIO_SND_POW_DEFAULT);
        check(EngineAudio_SoundPower() == AUDIO_SND_POW_DEFAULT,
              "snd_pow restored to default for later tests");
    }

    /* --- snd_active gate (EngineAudio_SetActive) --------------------- */
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY) >= 1,
          "play sound 0 before muting");
    EngineAudio_SetActive(0);
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY) == 0,
          "snd_active=0 drops a play event");
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_STOP) == 0,
          "muted stopSound returns no voice");
    check(Audio_ActiveVoices() == 0,
          "stopSound still works while muted (no snd_active gate)");
    EngineAudio_SetActive(1);

    /* --- stop still works after the emitter is destroyed (F2) -------- */
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY) >= 1,
          "play sound 0 before destroying the emitter");
    Entity_Destroy(&pool, slot);
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_STOP) == 0,
          "stopSound for a destroyed emitter returns no voice");
    check(Audio_ActiveVoices() == 0,
          "stopSound for a destroyed emitter stopped its channel");
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY) == 0,
          "sound event for a dead entity is dropped");

    /* --- dead emitter: the channel freezes, it is not stopped --------- */
    EngineAudio_SetEntityPool(&pool);
    slot = Entity_Spawn(&pool, 60.0f, 80.0f, 0.0f, -1.5707963268f, 0.0f, 0.0f);
    check(slot >= 0, "spawn emitter for the freeze test");
    v = EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY);
    check(v >= 1, "play for the freeze test");
    {
        int cb0 = Audio_VoiceCentibels(v);
        int pan0 = Audio_VoicePan(v);
        Entity_Destroy(&pool, slot);
        EngineAudio_RefreshPositions();
        check(Audio_VoiceCentibels(v) == cb0 && Audio_VoicePan(v) == pan0,
              "dead emitter's voice freezes at its last volume/pan");
        check(EngineAudio_SoundProvider(NULL, slot, -1, PCODE_PRIM_SOUND_STOP) == 0 &&
                  Audio_ActiveVoices() == 0, "explicit stop clears the frozen voice");
    }

    /* --- invalid inputs --------------------------------------------- */
    check(EngineAudio_SoundProvider(NULL, slot, 9999, PCODE_PRIM_SOUND_PLAY) == 0,
          "out-of-range sound index is dropped");
    check(EngineAudio_SoundProvider(NULL, slot, INT_MIN, PCODE_PRIM_SOUND_PLAY) == 0,
          "INT_MIN sound id is dropped without indexing");
    check(EngineAudio_SoundProvider(NULL, slot, INT_MIN, PCODE_PRIM_SOUND_FORCE) == 0,
          "INT_MIN force id is dropped without indexing");
    check(EngineAudio_SoundProvider(NULL, -5, 0, PCODE_PRIM_SOUND_PLAY) == 0,
          "negative entity index is dropped");
    EngineAudio_SetEntityPool(NULL);
    check(EngineAudio_SoundProvider(NULL, slot, 0, PCODE_PRIM_SOUND_PLAY) == 0,
          "NULL pool drops the event");

    EngineAudio_Shutdown();
    Resource_Shutdown();

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
