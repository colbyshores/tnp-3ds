/*
 * audio.h — Take No Prisoners (Vampire engine) audio mixer + sound loading.
 *
 * Phase 3, C11. This is the engine-side mixer policy (the `SND_*` layer,
 * research/notes/analysis/audio-subsystem.md §3/§4/§6) that sits above the PAL
 * DirectSound seam (the `DS_*` layer, audio §5, exposed as PAL_Audio_* in
 * src/pal/pal.h §3). The PAL gives the mechanism (a fixed set of sound slots,
 * per-instance centibel volume and pan, multiple playback instances over one
 * clip, a free-instance query); this file gives the policy the original mixed on
 * top of it: a bounded voice pool with a free-voice search, the centibel
 * attenuation law, the pan law, the pan/volume clamps, and the voice cap.
 *
 * What is reproduced and what is not (every claim cites audio-subsystem.md):
 *   REPRODUCED
 *     - Bounded voice pool, channel 0 reserved, 31 usable voices (§2, §12.2).
 *     - Free-instance search is delegated to PAL_Audio_Play, which is DS_Play's
 *       GetStatus-skip-while-playing scan (§5).
 *     - Centibel attenuation law `-(0.5 + 0.1*priority) * pow(d, snd_pow)` with
 *       the -8000 -> -10000 pre-clamp (§6). `d` is the caller-supplied
 *       Manhattan distance |dx|+|dy|+|dz|; this lane applies the law but does
 *       not compute the metric (the emitter/listener model owns that).
 *     - Pan law: computed only beyond 48 world units (squared planar distance
 *       >= 2304), `cos(atan2(dy,dx) - yaw) * 1000`, centred (0) inside (§6).
 *     - Volume clamp at -10000 and pan clamp at +/-1000 (§5, §6).
 *     - WAV parse: RIFF/WAVE chunk walk to the `data` chunk, whose bytes go to
 *       the PAL as 8-bit mono 11025. Retail never looks at the header: it takes the
 *       length at +0x28 and the samples from +0x2c, which is where all 427
 *       shipped clips have them (DS_LoadSound 0x4a67a0).
 *   CORRECTED, SWITCHABLE (PROJECT-SPEC §3.2.5)
 *     - 16-bit clips are converted to 8 bits; see Audio_SetWav16.
 *   NOT IN THIS API (scope, see PD notes at the bottom of this header)
 *     - Priority preemption against priority-10 channels (§4): the original's
 *       SND_Play(actorIndex, soundIndex, origin) carries a per-sound priority
 *       from the animation-owned SoundRecord; this lane's Audio_Play carries no
 *       priority, so a full pool returns failure instead of preempting.
 *     - Per-(actor,sound) dedup and per-emitter concurrency cap (§3): those key on
 *       the emitter/CLACTORS record, which this lane does not model.
 *     - Emitter tracking and the 10 Hz volume refresh (§6): Audio_Update here only
 *       reaps finished voices; volume is supplied by the caller.
 *
 * Headless-safe: if PAL_Audio_Init fails (or Audio_Init was never called),
 * state-changing calls no-op, queries return their documented NOTREADY/NOTFOUND
 * codes, and the void calls do nothing. The real PAL never runs a mixer callback
 * without a device, so it reports instances as finished and the voice pool
 * reaps them instead of exhausting.
 *
 * Platform surface: PAL_Audio_* for all output, Resource_LoadFile for the WAV
 * bytes, PAL_Log for the one mismatch diagnostic. No OS audio, no libc beyond
 * <string.h>/<math.h>. Portable C11, -Wall -Wextra clean.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only; nothing here
 * is copied from the binary.
 */
#ifndef TNP_AUDIO_H
#define TNP_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Result codes                                                        */
/* ------------------------------------------------------------------ */

typedef enum audio_result {
    AUDIO_OK            =  0,
    AUDIO_ERR_NOTREADY  = -1,  /* PAL audio absent / Audio_Init not called/failed */
    AUDIO_ERR_NOTFOUND  = -2,  /* sound name not loaded / not in the resource set */
    AUDIO_ERR_NOSLOT    = -3,  /* sound table full (AUDIO_MAX_SOUNDS)             */
    AUDIO_ERR_NOVOICE   = -4,  /* voice pool exhausted, nothing preemptible (§4)  */
    AUDIO_ERR_NOINSTANCE = -5, /* every instance of that sound is busy (§5)       */
    AUDIO_ERR_FORMAT    = -6,  /* WAV header parse failed                          */
    AUDIO_ERR_MEMORY    = -7,  /* PAL_Audio_LoadSound rejected the clip           */
    AUDIO_ERR_PARAM     = -8   /* bad argument (e.g. instances > 10, §5)           */
} audio_result;

/* ------------------------------------------------------------------ */
/* Pinned constants (each cites audio-subsystem.md)                    */
/* ------------------------------------------------------------------ */

/* SoundRecord table held 450 entries (§2). Slots map 1:1 to PAL slots. */
#define AUDIO_MAX_SOUNDS 450

/* instances[10] per slot (§5). The original logged then overran past 10; the PAL
 * rejects >10 (documented deviation) and so does this layer. */
#define AUDIO_MAX_INSTANCES 10

/* 32 channel records with channel 0 permanently reserved -> 31 usable voices
 * (§2, §12.2). The pool array is AUDIO_MAX_VOICES+1 wide; index 0 is never
 * allocated, matching the original allocator starting at channel 1. */
#define AUDIO_MAX_VOICES 31

/* Default playback cursors for a clip loaded by name. The original's per-sound
 * instanceCount (SoundRecord +0x05, retail 1..5) is supplied by the SEQ loader,
 * which is not this lane; a single cursor is the conservative default. Use
 * Audio_RegisterPcm to request more. */
#define AUDIO_DEFAULT_INSTANCES 1

/* DirectSound centibel range: 0 = full scale, -10000 = silence (§5). */
#define AUDIO_CB_FULL    0
#define AUDIO_CB_MIN     (-10000)

/* §6: the attenuation result is pre-clamped at -8000 (mapped to silence) before
 * the final -10000 clamp. See PD-attenuation below. */
#define AUDIO_ATTEN_PRECLAMP (-8000)

/* Pan range handed to DS_SetPan (§5, §6). */
#define AUDIO_PAN_LEFT  (-1000)
#define AUDIO_PAN_RIGHT  1000

/* §6: pan is only computed when the squared planar distance from the listener is
 * >= 2304 (i.e. >= 48 world units); inside that radius pan is centred (0). */
#define AUDIO_PAN_MIN_DIST2 2304.0f

/* §6: the snd_pow cvar default, pinned bits 0x3f851eb8 == 1.04f exactly.
 * (An earlier 1.039437f was a decimal-conversion slip: the same bits.) */
#define AUDIO_SND_POW_DEFAULT 1.04f

/* Name buffer for a cached sound. The original's SoundRecord name was an inline
 * MAX_QPATH-ish field (§2); 64 is ample for "SOUNDS\NAME.WAV". */
#define AUDIO_NAME_MAX 64

/* ------------------------------------------------------------------ */
/* Parsed WAV format                                                   */
/* ------------------------------------------------------------------ */

/*
 * The fields read from the RIFF `fmt ` chunk. The original ignored these and
 * assumed 8-bit mono 11025 (§5); the port reads them to tell 16-bit clips apart.
 * They describe the file, not what was handed to the PAL.
 */
typedef struct audio_wavfmt {
    int format;          /* 1 = PCM                                       */
    int channels;        /* 1 for the original's mono assumption          */
    int sampleRate;      /* Hz (11025 in retail)                          */
    int bitsPerSample;   /* 8 for the original; 16 in the ROCKS.WAV defect */
    size_t dataOffset;   /* byte offset of the `data` chunk payload        */
    size_t dataLen;      /* byte length of the `data` chunk payload        */
} audio_wavfmt;

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

/*
 * Audio_Init — open the PAL output device and arm the mixer. `rate` is the mix
 * rate (11025 for the original, §5/§12.7); `maxVoices` is the usable voice cap
 * (clamped to AUDIO_MAX_VOICES). Replaces DS_Init's DirectSoundCreate +
 * cooperative level + primary buffer (§5). If PAL_Audio_Init fails the mixer
 * stays not-ready and every call below no-ops.
 */
audio_result Audio_Init(int rate, int maxVoices);
void         Audio_Shutdown(void);

/* ------------------------------------------------------------------ */
/* Sound registration / loading                                        */
/* ------------------------------------------------------------------ */

/*
 * Audio_LoadSound — resolve `name` through the resource layer, parse the WAV
 * header, hand the `data` payload to PAL_Audio_LoadSound, and cache it by name.
 * Returns the sound handle (>= 0) or a negative audio_result. A repeat call with
 * the same name returns the cached handle without reloading.
 *
 * The `data` bytes are passed to the PAL unchanged (8-bit unsigned mono at the
 * init rate), except for 16-bit mono clips (Audio_SetWav16). Any other format is
 * still taken for 8-bit mono, as in retail; no shipped clip has one.
 * Audio_SoundFormatMismatch reports what the file's header says.
 */
int Audio_LoadSound(const char *name);

/*
 * Audio_SetWav16 — console variable `snd_wav16`. 1 (default): 16-bit mono clips are
 * read as such and rounded to 8 bits. 0: as in retail, whose loader hardcodes 8 bits
 * (DS_LoadSound 0x4a67a0 fills a fixed WAVEFORMATEX: mono, 11025 Hz, 8 bit), so each
 * sample plays as two: noise at half speed and twice the length.
 *
 * Two of the 427 shipped clips are 16-bit. SOUNDS\ROCKS.WAV is sound 219 of
 * ANIMS.SEQ, but no script plays that number directly and no shipped map names it;
 * SOUNDS\SURVDETH.WAV is not in ANIMS.SEQ at all, so retail never loads it.
 *
 * A change drops the 16-bit clips already loaded (their voices stop); the next play
 * reads them again. The setting survives Audio_Init and Audio_Shutdown.
 */
void Audio_SetWav16(int on);
int  Audio_Wav16(void);

/*
 * Audio_LoadSoundEx — Audio_LoadSound with an explicit playback-instance count
 * (the SEQ sound record's p1, 1..AUDIO_MAX_INSTANCES). The engine's sound
 * provider uses this so a clip authored with 5 instances can overlap itself.
 * A repeat call for an already-cached name returns the existing handle
 * unchanged (the instance count is fixed at first registration).
 */
int Audio_LoadSoundEx(const char *name, int instances);

/*
 * Audio_RegisterPcm — register an already-decoded clip (no resource / no WAV
 * header). `pcm` is 8-bit unsigned mono at the init rate. `instances` is the
 * number of playback cursors (1..AUDIO_MAX_INSTANCES). Used by callers that
 * decode elsewhere and by the test harness. Returns the sound handle or a
 * negative audio_result. Registration is by name: re-registering an existing
 * name returns the existing handle (first registration wins) rather than
 * leaking a second slot.
 */
int Audio_RegisterPcm(const char *name, const uint8_t *pcm, size_t len,
                      int rate, int channels, int bits, int instances);

/* Audio_Unload — release a sound's PAL slot and free its table entry. */
void Audio_Unload(int sound);

/* Audio_FindSound — cached handle for `name`, or AUDIO_ERR_NOTFOUND. */
int Audio_FindSound(const char *name);

/* ------------------------------------------------------------------ */
/* Playback                                                            */
/* ------------------------------------------------------------------ */

/*
 * Audio_Play — allocate a free voice and start a free instance of `sound` via
 * PAL_Audio_Play (the DS_Play free-instance search, §5). `volume` is a
 * DirectSound centibel value (AUDIO_CB_FULL..AUDIO_CB_MIN, the mixer's native
 * unit — the channel record stored "last computed volume (integer dB)", §2);
 * `pan` is -1000..1000. Both are clamped here before being handed to the PAL.
 * Returns the voice index (>= 1) or a negative audio_result:
 *   AUDIO_ERR_NOVOICE    — pool exhausted (engine_audio.c makes room by priority)
 *   AUDIO_ERR_NOINSTANCE — every instance of `sound` is busy (§5)
 */
int Audio_Play(int sound, int volume, int pan, int loop);

/* A sound that is nowhere, at full volume: the menu's, a movie's. Retail plays those in channel 0
 * (SND_Play 0x4766e0 with emitter -1), so they never want for a voice nor take one; the one before
 * plays on to its end. Returns 0 or a negative audio_result; Audio_Stop(0) stops the last. */
int Audio_PlayPlain(int sound);

/*
 * Audio_PlayAt — Audio_Play with the centibel/pan computed from a world offset
 * by the cited laws: centibels from Audio_AttenuationCentibels(distance,
 * priority, snd_pow) and pan from Audio_PanFromOffset(dx, dy, listenerYaw). This
 * mirrors SND_Play's spawn step "compute distance -> volume -> SetVolume, then
 * pan" (§3 step 6, §6). `distance` MUST already be Manhattan
 * (|dx|+|dy|+|dz|); it is not recomputed here because this API has no dz.
 */
int Audio_PlayAt(int sound, float distance, int priority,
                 float dx, float dy, float listenerYaw, int loop);

/* Audio_Stop — stop one voice and free it (DS_StopInstance, §5). */
void Audio_Stop(int voice);

/*
 * Audio_StopSound — stop every voice currently playing `sound`. This is the
 * mixer's stop-by-sound behaviour (SND_Play with a negative sound index stops
 * that sound on an emitter, §3); with no emitter model it stops the sound
 * globally.
 */
void Audio_StopSound(int sound);

/*
 * Audio_Update — reap finished voices. A voice whose PAL instance is no longer
 * playing is freed (DS_IsPlaying completion detection, §6). This is the only
 * *automatic completion* path that reclaims non-looping voices; Audio_Stop,
 * Audio_StopSound and Audio_Unload also free voices explicitly. NOTE: the
 * original folded this into the 10 Hz SND_Update refresh (§6); this lane reaps
 * every call because it does no per-frame volume refresh. See PD-refresh below.
 */
void Audio_Update(void);

/* Audio_SetMaster — master output level 0.0..1.0 (snd_volume cvar callback,
 * DS_SetPrimaryVolume, §5/§11). */
void Audio_SetMaster(float scalar);

/* ------------------------------------------------------------------ */
/* Cited mapping laws                                                  */
/* ------------------------------------------------------------------ */

/*
 * Audio_AttenuationCentibels — the §6 attenuation law:
 *
 *     volume_dB = -(0.5 + 0.1 * priority) * pow(distance, snd_pow)
 *
 * `distance` is the Manhattan metric |dx|+|dy|+|dz| the original computes
 * between the emitter origin and the camera eye (audio-subsystem.md §6); the
 * caller supplies it because this API receives no world points. Passing a
 * Euclidean distance gives a different, non-retail curve.
 *
 * priority is 1..10 (1 = most important, §4); a priority-1 sound carries
 * -(0.6)*d^p while a priority-10 sound carries -(1.5)*d^p, so distant
 * background sounds die ~2.5x faster (§6). The result is pre-clamped at -8000
 * (mapped to -10000) before the final -10000 clamp (§6). Returns integer dB
 * (centibels), truncated toward zero.
 */
int Audio_AttenuationCentibels(float distance, int priority, float snd_pow);

/*
 * Audio_PanFromOffset — the §6 pan law. Returns 0 (centred) when the squared
 * planar distance dx*dx+dy*dy is < 2304 (inside 48 world units); otherwise
 * cos(atan2(dy, dx) - listenerYaw) * 1000, clamped to [-1000, 1000].
 */
int Audio_PanFromOffset(float dx, float dy, float listenerYaw);

/* ------------------------------------------------------------------ */
/* Introspection (tests / debug console)                               */
/* ------------------------------------------------------------------ */

int  Audio_IsReady(void);
int  Audio_ActiveVoices(void);
/* How many there are: the original's 31, or fewer where the machine has fewer (PAL_Audio_Voices). */
int  Audio_MaxVoices(void);
int  Audio_IsVoiceActive(int voice);
int  Audio_VoiceSound(int voice);
int  Audio_VoiceCentibels(int voice);      /* AUDIO_CB_MIN when voice is free */
int  Audio_VoicePan(int voice);            /* 0 when voice is free          */

/*
 * Audio_SetVoiceAt — update a live voice's centibels/pan (clamped to
 * [AUDIO_CB_MIN,0] and ±1000). This is the 10 Hz positional refresh seam;
 * the original SND_Update rewrites a channel's volume/pan from the emitter's
 * current distance/pan.
 */
int  Audio_SetVoiceAt(int voice, int centibels, int pan);
int  Audio_SoundCount(void);
int  Audio_SoundFormat(int sound, audio_wavfmt *out);
int  Audio_SoundFormatMismatch(int sound);   /* 1 if not 8-bit mono (§5 defect) */
const char *Audio_StatusText(audio_result r);

/* ------------------------------------------------------------------ */
/* Port decisions / open items (PD)                                    */
/* ------------------------------------------------------------------ */
/*
 * PD-attenuation: audio §6 states the recovered law and "a -8000 -> -10000
 *   pre-clamp before the final clamp at -10000", while §14.1 still lists the
 *   volume scale / cutoff as open. This port reads "-8000 -> -10000" as a cliff:
 *   any computed value at or below -8000 becomes silence (-10000). The alternative
 *   reading (clamp the floor to -8000) is a one-line change in
 *   Audio_AttenuationCentibels. The x87 rounding mode of the original's float->int
 *   conversion is not pinned; truncation is used.
 *
 * PD-refresh: the original reaped finished voices inside the 10 Hz SND_Update
 *   rate limiter (§6). Audio_Update reaps on every call; a port that wants the
 *   exact 10 Hz cadence should call it at most every 0.1 s of game time.
 *
 * Priority preemption (§4) is the caller's, engine_audio.c: Audio_Play carries no priority,
 *   and a full pool returns AUDIO_ERR_NOVOICE.
 *
 * PD-resample: the original never resampled — it forced every clip to the init
 *   rate (§5/§12.7). No resampling is done here; a clip whose sampleRate differs
 *   from the init rate plays at the wrong pitch, as in the original.
 */

#ifdef __cplusplus
}
#endif

#endif /* TNP_AUDIO_H */
