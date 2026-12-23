/*
 * net_effects_audio.c — routes the §7 sound events into the engine audio lane.
 *
 * A two-callback trampoline onto EngineAudio_PlaySoundAt; see net_effects_audio.h
 * for the field mapping and why the other effect slots stay NULL. No state, no
 * allocation, no engine calls beyond the audio entry points.
 *
 * Provenance: spec-derived (GPL v2 posture), see net_effects_audio.h.
 */
#include "net_effects_audio.h"

#include "engine_audio.h"
#include "pcode/prims.h"

static void net_sound_start(void *ctx, const NetSoundStartEvent *ev)
{
    (void)ctx;
    /* PLAY, not FORCE: the wire sound index is already the signed value retail
     * handed to SND_Play, whose negative branch is stop-then-restart. */
    (void)EngineAudio_PlaySoundAt((int)ev->emitterIndex,
                                  (int)ev->soundIndex,
                                  PCODE_PRIM_SOUND_PLAY,
                                  ev->pos);
}

static void net_sound_stop(void *ctx, const NetSoundStopEvent *ev)
{
    (void)ctx;
    /* NULL position: SND_StopInstanceByChannel keys on the stored
     * (emitter, sound) ids and never consults a world position. */
    (void)EngineAudio_PlaySoundAt((int)ev->emitterIndex,
                                  (int)ev->soundIndex,
                                  PCODE_PRIM_SOUND_STOP,
                                  NULL);
}

const NetEffectsProvider EngineAudio_NetEffectsProvider = {
    .sound_start = net_sound_start,
    .sound_stop  = net_sound_stop
    /* particle / text / transition / newlevel / score / welcome / playerinfo /
     * activepulse: NULL — the host owns those effects. */
};
