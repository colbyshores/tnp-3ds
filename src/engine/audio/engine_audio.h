/*
 * engine_audio.h — end-to-end sound provider for the pcode sound prims.
 *
 * This connects the three layers the earlier slices built:
 *
 *   playSound/forceSound/stopSound (pcode)
 *     -> this provider (entity -> origin, sound index -> SEQ SoundRecord)
 *        -> Audio_* mixer (PAL DirectSound seam)
 *
 *   §7 SOUND_START 0x28 / SOUND_STOP 0x29 (net)
 *     -> EngineAudio_PlaySoundAt (wire position, same SEQ record)
 *        -> the same mixer
 *
 * The net lane reaches the provider through the default consumer installed in
 * audio/net_effects_audio.c; the two entries share one implementation, so the
 * pcode and net paths cannot drift in stop/negative/force semantics.
 *
 * EFFECT DECISIONS (SND_Play 0x4766e0, decomp 107935-108090):
 *   - The emitter is the entity index the prim resolved; its origin is read
 *     from the entity pool (+0x68).
 *   - The listener is the camera eye _DAT_006b8090/94/98 and the pan yaw is
 *     DAT_006b8088 (not the view heading; SPAWN_CAMERA_LIVE.md). At COMPANY
 *     spawn these are (960,-824,432.457) and -180 degrees.
 *   - Distance is the Manhattan sum |dx|+|dy|+|dz| (audio-subsystem.md §6).
 *   - POSITIVE sound id: start the clip unless the same (emitter, sound) is
 *     already playing (SND_Play's dedup); a duplicate is a no-op.
 *   - NEGATIVE sound id: stop every channel of that emitter playing the
 *     absolute id, then FALL THROUGH and start it again. SND_Play is
 *     stop-then-restart for a negative id (decomp 107972-108032), not
 *     stop-only — that is what forceSound's negation produces.
 *   - forceSound negates its argument (PC_Prim_forceSound, decomp 74624), so
 *     forceSound(positive) restarts that sound and forceSound(0) is an ordinary
 *     positive play (negation of 0 is 0).
 *   - stopSound reaches SND_StopInstanceByChannel (msg 0x29): sound -1 stops
 *     every channel of the emitter; any other id compares literally and does
 *     not require the entity to still be alive.
 *   - Priority and instance count come from the SEQ SoundRecord (p0/p1); the
 *     loop flag is flags bit0 (p2 & 1).
 *   - With all 31 voices busy a sound takes the place of a less important one
 *     (SND_AllocChannel 0x476600), or is dropped.
 *   - A sound too far away to be heard is not started (0x476190).
 *   - The attenuation exponent is the retail snd_pow analogue (audio §6/§11).
 *     It defaults to AUDIO_SND_POW_DEFAULT and is settable with
 *     EngineAudio_SetSoundPower; the provider uses the current value for both
 *     the spawn attenuation and the 10 Hz refresh. No cvar is bound in this
 *     lane (see NOT YET MODELLED).
 *
 * The sound records are copied into audio-owned storage at load, so the
 * provider does not depend on the shared SEQ registry staying mounted. The
 * engine SEQ subsystem owns that registry; this lane borrows it and never
 * shuts down a blob it did not load.
 *
 * NOT YET MODELLED / DISCLOSED
 *   - The listener tracks the follow camera each frame (engine_frame's
 *     publish_audio_listener: eye = player origin + pinned height, panYaw =
 *     playerYaw - pi/2). The port spawns at the pinned single-player startspot
 *     (COMPANY STARTSPOT06), so the pinned eye/pan are exercised; with no live
 *     player the listener resets to that static pose.
 *   - The per-emitter cap is the loop-flag form: walking channels in ascending
 *     index order, every matching channel past the threshold is stopped, then the
 *     new one is allocated. The threshold is 2 (3 survivors) by default and 5
 *     (6 survivors) when the emitter's render flags carry bit 0x04000000
 *     (SND_Play decomp 107992, branch 108006-108019). The flags come from a host
 *     provider seam (EngineAudio_SetRenderFlagsProvider): with no provider
 *     installed the cap stays the 3-channel form, exactly as before this seam
 *     existed. The render-object array that owns that bit (DAT_005253cc, stride
 *     0xb0) is a DIFFERENT array from the entity pool this provider reads
 *     (DAT_005245d0, stride 444) — the entity pool carries no such flag (its
 *     +0x28 is an UNKNOWN field and its flag word is +0x11c, which has no bit
 *     26) — so the provider does NOT read the entity pool for it. It asks the
 *     host seam, keyed on the emitter index it already holds, and the coordinator
 *     (who owns the CLACTORS lane and the emitter-index convention) decides how
 *     that index becomes a render record. The seam keeps this lane from inventing
 *     the CLACTORS-slot <-> entity-slot mapping, which is not pinned.
 *   - The attenuation exponent is settable (EngineAudio_SetSoundPower) but no
 *     retail cvar is bound to it in this lane; the coordinator wires the cvar.
 *     The retail snd_pow cvar range is not pinned (audio §11 shows no clamp),
 *     so the setter clamps to ENGINE_AUDIO_SND_POW_MIN..ENGINE_AUDIO_SND_POW_MAX
 *     as a port-chosen safety seam and rejects non-finite input.
 *   - Voices are reaped and re-positioned together at 10 Hz (the SND_Update
 *     cadence). A destroyed emitter's channel FREEZES at its last volume/pan
 *     (audio §6); the refresh skips it rather than stopping it.
 *   - The retail snd_active config gate is represented by EngineAudio_SetActive
 *     (default on); no cvar is wired to it yet.
 *
 * The provider never reads `user`; the pool/listener/active state are
 * process-wide. EngineAudio_SoundProvider has the PcodePrimSoundFn signature
 * so engine_subsystems.c can install it with PcodePrims_SetSoundProvider.
 *
 * Provenance: spec-derived (GPL v2 posture), from audio-subsystem.md.
 */
#ifndef TNP_ENGINE_AUDIO_H
#define TNP_ENGINE_AUDIO_H

#include <stdint.h>   /* uint32_t for the render-flags provider seam */

struct EntityPool;

/* Attenuation-exponent (snd_pow analogue) clamp. The retail snd_pow cvar
 * (audio §11) ships no documented clamp, so these are a port-chosen safety
 * seam: the exponent must stay positive, because a non-positive exponent makes
 * pow(distance, snd_pow) non-monotonic and blows up at distance 0. The retail
 * default AUDIO_SND_POW_DEFAULT (1.04f, bits 0x3f851eb8) lies inside this range. */
#define ENGINE_AUDIO_SND_POW_MIN 0.1f
#define ENGINE_AUDIO_SND_POW_MAX 4.0f

/* Install the entity pool the provider reads emitter origins from. NULL makes
 * positive/restart events no-ops (stop events still key on the stored ids). */
void EngineAudio_SetEntityPool(struct EntityPool *pool);

/*
 * Host seam for the per-emitter render flags that drive the 3-vs-6 channel cap.
 * The provider calls `fn(emitterIndex, user)` with the emitter index it already
 * holds (the entity index the pcode prim resolved) and uses the returned flags'
 * bit 0x04000000 to pick the cap threshold (set -> 6 survivors, clear -> 3). The
 * host decides how an emitter index maps to a render record — typically the
 * CLACTORS lane (src/engine/clactors) — so this lane never assumes that mapping.
 * Pass NULL to remove the seam and restore the fixed 3-channel cap. The provider
 * treats a NULL seam, or a seam that returns flags without bit 0x04000000, as the
 * 3-channel case.
 */
typedef uint32_t (*EngineAudioRenderFlagsFn)(int emitterIndex, void *user);
void EngineAudio_SetRenderFlagsProvider(EngineAudioRenderFlagsFn fn, void *user);

/* Set the listener used for attenuation and pan. The default is the pinned
 * COMPANY spawn camera: eye (960,-824,432.457), pan yaw -180 degrees. */
void EngineAudio_SetListener(float x, float y, float z, float panYawRadians);

/* snd_active analogue: 0 makes the provider drop every event. Default on. */
void EngineAudio_SetActive(int on);

/* Set the attenuation exponent used by the provider's spawn and 10 Hz refresh
 * (the retail snd_pow cvar analogue, audio §6/§11). Non-finite input (NaN/inf)
 * is rejected and leaves the current value unchanged; finite input is clamped
 * to [ENGINE_AUDIO_SND_POW_MIN, ENGINE_AUDIO_SND_POW_MAX]. Default is
 * AUDIO_SND_POW_DEFAULT. The engine binds the retail snd_pow cvar to this
 * setter in CON_Init. */
void  EngineAudio_SetSoundPower(float sndPow);

/* The current attenuation exponent (introspection / tests). */
float EngineAudio_SoundPower(void);

/* Bring up the mixer (11025 Hz, 31 voices) and copy the ANIMS.SEQ sound
 * records. Returns 0 on success, -1 when the PAL has no usable mixer (the
 * provider is then inert). Does not install the pcode seam; that is AUD_Init. */
int  EngineAudio_Init(void);
void EngineAudio_Shutdown(void);

/* Called once per frame from Engine_UpdateSubsystems. The reap and the
 * positional refresh both run inside one 10 Hz gate (the retail SND_Update
 * cadence in VP_Frame), not per frame. */
void EngineAudio_Update(void);

/* Force the 10 Hz positional refresh now (test seam). Recomputes centibels and
 * pan for every positional voice from the emitter's current origin. */
void EngineAudio_RefreshPositions(void);

/* What the host of a network game asks: does the sound go on until it is stopped; does the server send one that is
 * made at `at` to a player at `ear` (0x476190)? */
int  EngineAudio_SoundLoops(int soundIndex);
int  EngineAudio_Reaches(int soundIndex, const float at[3], const float ear[3]);

/* PcodePrimSoundFn-compatible provider. Returns the mixer voice (>= 1) when a
 * sound started/restarted, else 0. `mode` is PCODE_PRIM_SOUND_PLAY/FORCE/STOP. */
int EngineAudio_SoundProvider(void *user, int entityIndex, int soundIndex,
                              int mode);

/*
 * Position-aware entry: the SAME SoundRecord lookup, channel ownership, dedup,
 * per-emitter cap and stop semantics as EngineAudio_SoundProvider, but the
 * spawn distance and pan are computed from the caller's `worldPos` instead of
 * the emitter's entity-pool origin. `worldPos == NULL` is exactly the entity
 * origin case, i.e. EngineAudio_SoundProvider's behaviour. `mode` and the
 * return value are the same as the provider's.
 *
 * WHY: the §7 SOUND_START 0x28 wire carries its own world position. The retail
 * reader CL_StartSound @ 0x41aef0 calls SND_Play(i[1], i[0], {i[2],i[3],i[4]}),
 * so the wire origin — not whatever the emitter's origin happens to be by the
 * time the queued event is applied — is what retail attenuated and panned from
 * (netcode.md §7.1, audio-subsystem.md §3 step 6). The soundIndex -> SEQ
 * SoundRecord mapping (name/priority/instances/loop) is NOT duplicated here:
 * this entry is the public way to reach it from outside the pcode lane, so no
 * caller has to invent a soundIndex -> Audio handle mapping.
 *
 * WHAT DOES NOT CHANGE WITH A SUPPLIED POSITION
 *   - The emitter is still the entity index (netcode.md §6.2: the CLACTORS
 *     render array and the entity array are both indexed by the same
 *     entityIndex), so the liveness gate, the (emitter, sound) dedup and the
 *     per-emitter cap key on `emitter` exactly as they do for the pcode path.
 *     A sound whose emitter is not live is dropped rather than played
 *     unpositioned — the port models retail's "CLACTORS record is live" gate
 *     with Entity_IsLive and does not fork that gate on the origin source.
 *   - STOP ignores `worldPos` entirely: SND_StopInstanceByChannel (msg 0x29)
 *     keys on the stored (emitter, sound) ids and never looks at a position.
 *   - The 10 Hz refresh keeps using the ENTITY origin. Retail SND_Update
 *     re-reads the emitter position from the CLACTORS record
 *     (audio-subsystem.md §6), so a wire position only seeds the first
 *     attenuation/pan and is superseded on the next refresh. That is retail
 *     behaviour, not an oversight.
 */
int EngineAudio_PlaySoundAt(int emitter, int soundIndex, int mode,
                            const float worldPos[3]);

/* A sound of the menu or a movie by its resource name, unless sounds are off (snd_active).
 * Returns 0, or -1 when it cannot be played. */
int EngineAudio_PlayPlain(const char *path);

#endif /* TNP_ENGINE_AUDIO_H */
