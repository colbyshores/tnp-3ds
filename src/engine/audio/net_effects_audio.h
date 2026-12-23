/*
 * net_effects_audio.h — the default audio consumer for the §7 sound events.
 *
 * The net lane decodes SOUND_START 0x28 / SOUND_STOP 0x29 onto the NetDispatch
 * event ring and routes them through a NetEffectsProvider (net/net_effects.h).
 * This is the audio lane's half of that seam: a provider whose two sound
 * callbacks hand the decoded fields to EngineAudio_PlaySoundAt, the public
 * soundIndex -> SEQ SoundRecord entry point. The net lane never maps a sound
 * index to a clip itself, and this file never re-derives that mapping.
 *
 * FIELD MAPPING (provenance in net/net_effects.h and netcode.md §7.1):
 *
 *   SOUND_START 0x28 — CL_StartSound @ 0x41aef0 read five RS shorts and called
 *     SND_Play(i[1], i[0], {i[2],i[3],i[4]}). The provider calls
 *         EngineAudio_PlaySoundAt(emitterIndex, soundIndex,
 *                                 PCODE_PRIM_SOUND_PLAY, pos)
 *     i.e. the wire index is passed through unchanged, so a NEGATIVE wire index
 *     takes SND_Play's stop-then-restart branch inside the provider exactly as
 *     it did in retail. It is not mapped to PCODE_PRIM_SOUND_FORCE: force is a
 *     pcode prim (forceSound negates its argument before the 0x28 router), and
 *     negating here would double-negate the wire value.
 *
 *   SOUND_STOP 0x29 — CL_StopSound @ 0x41afb0 called SND_StopInstanceByChannel
 *     (i[1], i[0]). The provider calls
 *         EngineAudio_PlaySoundAt(emitterIndex, soundIndex,
 *                                 PCODE_PRIM_SOUND_STOP, NULL)
 *     so -1 stops every channel of that emitter and any other id compares
 *     literally; the position is not part of the stop form and is ignored.
 *
 * Everything else on the ring — particle, text, transition, newlevel, score,
 * welcome, playerinfo, activepulse — is deliberately NULL here. Those effects
 * belong to the HUD / renderer / map lanes and the host installs its own
 * callbacks for them; this provider must not be the place they get invented.
 *
 * The provider is stateless: `ctx` (the NetEffects context) is unused, because
 * the audio lane's state is process-wide (entity pool, listener, mixer). A host
 * may still pass a ctx; it is ignored. Install with
 *     NetEffects_Init(&fx, &EngineAudio_NetEffectsProvider, NULL);
 * and drain from the frame loop. Installing the combined provider before
 * EngineAudio_Init is safe (the engine does this so text still works headless):
 * no drain runs before init completes, and the audio slots are readiness-guarded
 * with no mixer. Install the combined provider after the audio slots exist.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_NET_EFFECTS_AUDIO_H
#define TNP_NET_EFFECTS_AUDIO_H

#include "net/net_effects.h"

/*
 * The default audio provider: sound_start and sound_stop installed, every other
 * slot NULL (drain-and-skip, handled by the host). Never NULL itself.
 */
extern const NetEffectsProvider EngineAudio_NetEffectsProvider;

#endif /* TNP_NET_EFFECTS_AUDIO_H */
