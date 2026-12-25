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
 * Then the two net-facing pieces:
 *   - EngineAudio_PlaySoundAt: the spawn distance/pan come from the caller's
 *     world position (the §7 wire origin), the SEQ params and stop semantics are
 *     unchanged, and the 10 Hz refresh supersedes the wire position with the
 *     entity origin (retail SND_Update re-reads the emitter record);
 *   - EngineAudio_NetEffectsProvider: real 0x28 / 0x29 messages pushed through
 *     NetDispatch and drained by NetEffects_Drain, checked by their effect on the
 *     mixer (start, dedup, negative index, stop, stop-all, dead emitter).
 *
 * Provenance: original.
 */
#include "audio/engine_audio.h"
#include "audio/audio.h"
#include "audio/net_effects_audio.h"
#include "entity/entity.h"
#include "seq/seq.h"
#include "resource.h"
#include "pcode/prims.h"
#include "net/net_effects.h"

#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <math.h>

extern int PAL_Audio_VoicesHere;          /* desktop/pal_audio.c */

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
    int  sk, one = -1, loud = -1, humming = -1, plain[40], quiet[3], np = 0, nq = 0;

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
    for (sk = 0; sk < Seq_SoundCount(); sk++) {           /* sounds by priority, for full voices */
        uint8_t p[3] = { 0, 0, 0 };

        if (Seq_SoundPath(sk, path, sizeof(path)) != SEQ_OK || !Resource_Exists(path))
            continue;
        (void)Seq_SoundParams(sk, p);
        if ((p[2] & 1u) != 0) { if (p[0] == 5) humming = sk; }
        else if (p[0] == 5 && np < 40) plain[np++] = sk;
        else if (p[0] == 10 && nq < 3) quiet[nq++] = sk;
        else if (p[0] == 1) { loud = one; one = sk; }
    }
    check(np == 40 && nq == 3 && loud >= 0 && humming >= 0, "the pack has sounds of every kind");
    (void)Seq_SoundPath(0, path, sizeof(path));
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

    /* --- EngineAudio_PlaySoundAt: wire position, not entity origin ---- */
    {
        float wire[3];
        int eslot = Entity_Spawn(&pool, 10.0f, 10.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        int pv;

        check(eslot >= 0, "spawned an emitter for the wire-position test");
        wire[0] = 60.0f; wire[1] = 80.0f; wire[2] = 0.0f;

        pv = EngineAudio_PlaySoundAt(eslot, 0, PCODE_PRIM_SOUND_PLAY, wire);
        check(pv >= 1, "PlaySoundAt starts a mixer voice");
        check(Audio_VoiceSound(pv) == Audio_FindSound(path),
              "PlaySoundAt resolves the SEQ index to the same clip");
        check(Audio_VoiceCentibels(pv) == -170,
              "PlaySoundAt attenuates from the wire position (Manhattan 140 -> -170)");
        check(Audio_VoiceCentibels(pv) != -22,
              "PlaySoundAt did not use the entity origin (d=20 would be -22)");
        check(Audio_VoicePan(pv) == 600,
              "PlaySoundAt pans from the wire position (60,80) yaw 0 -> 600");
        check(Audio_VoicePan(pv) != 0,
              "pan is not the entity-origin value (inside 48 units -> centred)");

        /* dedup keys on (emitter, sound) whatever the position said */
        check(EngineAudio_PlaySoundAt(eslot, 0, PCODE_PRIM_SOUND_PLAY, wire) == 0,
              "PlaySoundAt dedups the same (emitter, sound)");
        check(EngineAudio_PlaySoundAt(eslot, 0, PCODE_PRIM_SOUND_PLAY, NULL) == 0,
              "dedup also covers the NULL-position (entity-origin) call");
        check(Audio_ActiveVoices() == 1, "dedup left one voice");

        /* retail SND_Update re-reads the emitter record, so the wire position
         * only seeds the first attenuation and the refresh supersedes it. */
        EngineAudio_RefreshPositions();
        check(Audio_VoiceCentibels(pv) == -22,
              "the 10 Hz refresh supersedes the wire position with the entity origin");
        check(Audio_VoicePan(pv) == 0,
              "the refresh recentres pan from the entity origin");

        /* STOP ignores the position and frees the voice */
        check(EngineAudio_PlaySoundAt(eslot, 0, PCODE_PRIM_SOUND_STOP, wire) == 0,
              "PlaySoundAt STOP returns no voice");
        check(Audio_ActiveVoices() == 0, "PlaySoundAt STOP freed the voice");

        /* negative id and FORCE keep the pcode semantics: stop-then-restart */
        pv = EngineAudio_PlaySoundAt(eslot, 1, PCODE_PRIM_SOUND_PLAY, wire);
        check(pv >= 1, "PlaySoundAt starts sound 1");
        pv = EngineAudio_PlaySoundAt(eslot, -1, PCODE_PRIM_SOUND_PLAY, wire);
        check(pv >= 1, "a negative id restarts the sound");
        check(Audio_VoiceSound(pv) == Audio_FindSound("sounds\\spit1.wav"),
              "the restarted voice plays the absolute id (spit1)");
        check(Audio_ActiveVoices() == 1,
              "a negative id is stop-then-restart (net one voice)");
        pv = EngineAudio_PlaySoundAt(eslot, 1, PCODE_PRIM_SOUND_FORCE, wire);
        check(pv >= 1 && Audio_ActiveVoices() == 1,
              "FORCE negates its argument and restarts (net one voice)");
        check(EngineAudio_PlaySoundAt(eslot, 0, PCODE_PRIM_SOUND_FORCE, wire) >= 1,
              "FORCE(0) is an ordinary play (negation of 0 is 0)");
        check(Audio_ActiveVoices() == 2, "FORCE(0) added a second voice");

        /* stop forms: -1 is every channel of the emitter, others compare literally */
        check(EngineAudio_PlaySoundAt(eslot, -2, PCODE_PRIM_SOUND_STOP, wire) == 0,
              "STOP(-2) returns no voice");
        check(Audio_ActiveVoices() == 2, "STOP(-2) compares literally and stopped nothing");
        check(EngineAudio_PlaySoundAt(eslot, -1, PCODE_PRIM_SOUND_STOP, wire) == 0 &&
                  Audio_ActiveVoices() == 0,
              "STOP(-1) stopped every channel of the emitter");

        /* rejected ids are rejected before any table index */
        check(EngineAudio_PlaySoundAt(eslot, INT_MIN, PCODE_PRIM_SOUND_PLAY, wire) == 0,
              "PlaySoundAt drops INT_MIN without indexing");
        check(EngineAudio_PlaySoundAt(eslot, INT_MIN, PCODE_PRIM_SOUND_FORCE, wire) == 0,
              "PlaySoundAt drops INT_MIN FORCE without indexing");
        check(EngineAudio_PlaySoundAt(eslot, 9999, PCODE_PRIM_SOUND_PLAY, wire) == 0,
              "PlaySoundAt drops an out-of-range sound index");

        /* dead emitter: dropped on play, still stoppable (as in the pcode path) */
        pv = EngineAudio_PlaySoundAt(eslot, 0, PCODE_PRIM_SOUND_PLAY, wire);
        check(pv >= 1, "play before destroying the wire-position emitter");
        Entity_Destroy(&pool, eslot);
        check(EngineAudio_PlaySoundAt(eslot, 2, PCODE_PRIM_SOUND_PLAY, wire) == 0,
              "a dead emitter's wire-position play is dropped");
        check(Audio_ActiveVoices() == 1, "the dropped event left the live voice alone");
        check(EngineAudio_PlaySoundAt(eslot, 0, PCODE_PRIM_SOUND_STOP, wire) == 0 &&
                  Audio_ActiveVoices() == 0,
              "STOP still stops a dead emitter's channel");
    }

    /* --- default NetEffects audio provider: 0x28 / 0x29 through a drain --- */
    {
        NetEffects fx;
        NetDispatch d;
        SizeBuf sb;
        uint8_t buf[64];
        int nslot;
        int i, vp, cb;

        nslot = Entity_Spawn(&pool, 10.0f, 10.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        check(nslot >= 0, "spawned an emitter for the NetEffects drain test");
        NetDispatch_Init(&d, NULL, NULL);
        NetEffects_Init(&fx, &EngineAudio_NetEffectsProvider, NULL);

        /* the provider must not touch anything on an empty ring */
        check(NetEffects_Drain(&fx, &d) == 0 && Audio_ActiveVoices() == 0,
              "the audio provider drains an empty ring");

        /* 0x28 STARTSOUND: i[0]=sound i[1]=emitter i[2..4]=position */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x28);
        Msg_WriteShort(&sb, 0);
        Msg_WriteShort(&sb, nslot);
        Msg_WriteShort(&sb, 60); Msg_WriteShort(&sb, 80); Msg_WriteShort(&sb, 0);
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK,
              "0x28 STARTSOUND dispatched");
        check(NetEffects_Drain(&fx, &d) == 1, "the drain routed one sound event");
        vp = 0; cb = 0;
        for (i = 1; i <= AUDIO_MAX_VOICES; i++) {
            if (Audio_IsVoiceActive(i)) { vp = i; cb = Audio_VoiceCentibels(i); }
        }
        check(vp >= 1 && Audio_VoiceSound(vp) == Audio_FindSound(path),
              "the provider started the clip for the wire sound index");
        check(cb == -170,
              "the drained 0x28 used the wire position (-170, not the -22 entity origin)");

        /* a repeat of the same event is the retail dedup, not a second voice */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x28);
        Msg_WriteShort(&sb, 0);
        Msg_WriteShort(&sb, nslot);
        Msg_WriteShort(&sb, 60); Msg_WriteShort(&sb, 80); Msg_WriteShort(&sb, 0);
        Msg_StartRead(&sb);
        NetDispatch_ServerToClient(&d, &sb);
        check(NetEffects_Drain(&fx, &d) == 1 && Audio_ActiveVoices() == 1,
              "a repeated 0x28 is deduped by the provider");

        /* a NEGATIVE wire index is SND_Play's stop-then-restart of THAT sound:
         * it stops sound 1 (nothing playing yet) and starts it, and it must not
         * be read as force (which would negate again) or as a stop-all. */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x28);
        Msg_WriteShort(&sb, -1);
        Msg_WriteShort(&sb, nslot);
        Msg_WriteShort(&sb, 60); Msg_WriteShort(&sb, 80); Msg_WriteShort(&sb, 0);
        Msg_StartRead(&sb);
        NetDispatch_ServerToClient(&d, &sb);
        check(NetEffects_Drain(&fx, &d) == 1 && Audio_ActiveVoices() == 2,
              "a negative wire sound index starts that sound and leaves the other alone");
        {
            int swim = 0, spit = 0;
            for (i = 1; i <= AUDIO_MAX_VOICES; i++) {
                if (!Audio_IsVoiceActive(i))
                    continue;
                if (Audio_VoiceSound(i) == Audio_FindSound(path))
                    swim = 1;
                if (Audio_VoiceSound(i) == Audio_FindSound("sounds\\spit1.wav"))
                    spit = 1;
            }
            check(swim && spit,
                  "the negative index restarted sound 1 (spit1) beside sound 0 (swim2)");
        }

        /* 0x29 STOPSOUND: i[0]=sound i[1]=emitter stops one (emitter, sound) */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x29);
        Msg_WriteShort(&sb, 0);
        Msg_WriteShort(&sb, nslot);
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK,
              "0x29 STOPSOUND dispatched");
        check(NetEffects_Drain(&fx, &d) == 1 && Audio_ActiveVoices() == 1,
              "the drained 0x29 stopped that emitter's channel for sound 0");
        {
            int spit = 0;
            for (i = 1; i <= AUDIO_MAX_VOICES; i++)
                if (Audio_IsVoiceActive(i) &&
                    Audio_VoiceSound(i) == Audio_FindSound("sounds\\spit1.wav"))
                    spit = 1;
            check(spit, "the drained 0x29 left the emitter's other channel playing");
        }

        /* 0x29 with sound -1 stops every channel of the emitter */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x29);
        Msg_WriteShort(&sb, -1);
        Msg_WriteShort(&sb, nslot);
        Msg_StartRead(&sb);
        NetDispatch_ServerToClient(&d, &sb);
        check(NetEffects_Drain(&fx, &d) == 1 && Audio_ActiveVoices() == 0,
              "the drained 0x29 with sound -1 stopped every channel of the emitter");

        /* non-sound events are consumed but not handled by this provider */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x2e);
        Msg_WriteFloat(&sb, 1.0f);
        Msg_WriteByte(&sb, 0);
        Msg_WriteLong(&sb, 0);
        Msg_WriteString(&sb, "not sound");
        Msg_StartRead(&sb);
        NetDispatch_ServerToClient(&d, &sb);
        check(NetEffects_Drain(&fx, &d) == 1 && Audio_ActiveVoices() == 0,
              "the audio provider consumes a TEXT event without starting anything");
        check(NetDispatch_EventCount(&d) == 0, "the provider's drain emptied the ring");

        /* a dead emitter's 0x28 is dropped, its 0x29 still stops */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x28);
        Msg_WriteShort(&sb, 0); Msg_WriteShort(&sb, nslot);
        Msg_WriteShort(&sb, 60); Msg_WriteShort(&sb, 80); Msg_WriteShort(&sb, 0);
        Msg_StartRead(&sb);
        NetDispatch_ServerToClient(&d, &sb);
        NetEffects_Drain(&fx, &d);
        Entity_Destroy(&pool, nslot);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x28);
        Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, nslot);
        Msg_WriteShort(&sb, 60); Msg_WriteShort(&sb, 80); Msg_WriteShort(&sb, 0);
        Msg_StartRead(&sb);
        NetDispatch_ServerToClient(&d, &sb);
        check(NetEffects_Drain(&fx, &d) == 1 && Audio_ActiveVoices() == 1,
              "a drained 0x28 for a dead emitter is dropped");
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x29);
        Msg_WriteShort(&sb, 0);
        Msg_WriteShort(&sb, nslot);
        Msg_StartRead(&sb);
        NetDispatch_ServerToClient(&d, &sb);
        check(NetEffects_Drain(&fx, &d) == 1 && Audio_ActiveVoices() == 0,
              "a drained 0x29 still stops a dead emitter's channel");
    }

    /* --- all 31 voices busy ------------------------------------------- */
    {
        int e[36], k;

        EntityPool_Init(&pool);
        for (k = 0; k < 36; k++)
            e[k] = Entity_Spawn(&pool, 60.0f, 80.0f, 0.0f, 0.0f, 0.0f, 0.0f);
#define PLAY(who, what) EngineAudio_SoundProvider(NULL, e[who], what, PCODE_PRIM_SOUND_PLAY)
        for (k = 1; k <= 31; k++)
            check(PLAY(k, k == 7 ? quiet[0] : k == 20 ? quiet[1] : plain[k]) == k,
                  "31 emitters, 31 voices");
        check(PLAY(32, quiet[2]) == 0, "a background sound replaces nothing");
        check(PLAY(32, plain[0]) == 7, "another one replaces the first background sound");
        check(PLAY(33, plain[32]) == 20, "and the next");
        check(PLAY(34, plain[33]) == 0 && Audio_ActiveVoices() == 31,
              "but none as important as itself");
        check(PLAY(34, one) == 31, "a more important one takes the last voice");
        check(PLAY(35, loud) == 0, "and keeps it");
        for (k = 0; k < 36; k++)
            (void)EngineAudio_SoundProvider(NULL, e[k], -1, PCODE_PRIM_SOUND_STOP);
        check(Audio_ActiveVoices() == 0, "all stopped");

        /* the same rule on a machine with 20 (the 3DS) */
        EngineAudio_Shutdown();
        PAL_Audio_VoicesHere = 20;
        check(EngineAudio_Init() == 0 && Audio_MaxVoices() == 20, "20 voices");
        EngineAudio_SetListener(0.0f, 0.0f, 0.0f, 0.0f);
        EngineAudio_SetEntityPool(&pool);
        for (k = 1; k <= 20; k++)
            check(PLAY(k, k == 7 ? quiet[0] : plain[k]) == k, "20 emitters, 20 voices");
        check(PLAY(21, plain[21]) == 7 && Audio_ActiveVoices() == 20, "the background sound gives way");
        check(PLAY(22, plain[22]) == 0, "nobody else does");
        check(PLAY(23, one) == 20, "but for a more important one the last voice");
        EngineAudio_Shutdown();
        PAL_Audio_VoicesHere = 31;
        check(EngineAudio_Init() == 0 && Audio_MaxVoices() == 31, "31 again");
        EngineAudio_SetListener(0.0f, 0.0f, 0.0f, 0.0f);
        EngineAudio_SetEntityPool(&pool);

        /* 5656 units to the power of 1.04 is 7991, 5664 is 8003 */
        Entity_SetOrigin(Entity_At(&pool, e[1]), 5000.0f, -600.0f, 56.0f);
        Entity_SetOrigin(Entity_At(&pool, e[2]), 5000.0f, -600.0f, 64.0f);
        check(PLAY(1, plain[1]) >= 1, "a sound just in reach");
        check(PLAY(2, plain[1]) == 0, "one just out of reach");
        check(PLAY(2, humming) >= 1, "a loop is started wherever it is");
        (void)EngineAudio_SoundProvider(NULL, e[1], -1, PCODE_PRIM_SOUND_STOP);
        (void)EngineAudio_SoundProvider(NULL, e[2], -1, PCODE_PRIM_SOUND_STOP);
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
