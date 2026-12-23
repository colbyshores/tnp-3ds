/*
 * net_effects.h — consumer seam for the §7 effect event ring (netcode.md §7.1).
 *
 * NetDispatch parses the §7 server->client messages and, for every message that
 * has a retail downstream effect, pushes a NetEvent onto its bounded ring
 * (see the NET_EVENT_* block in dispatch.h). The dispatcher deliberately applies
 * nothing: sound start/stop, particle spawn, transition/map load, HUD text,
 * score bookkeeping, player records and the activepulse baseline reset all live
 * in subsystems that are not ported here.
 *
 * This file is the OTHER half of that decision: a caller-owned consumer that
 * DRAINS the ring and routes each event to a provider the caller installs. It is
 * a pure decoder/router — it makes NO engine calls, allocates nothing, and owns
 * no state beyond the provider pointer and its context. The coordinator wires
 * NetEffects_Drain into the frame loop; whoever owns audio / HUD / particles
 * installs the matching provider callbacks (the audio lane's default consumer
 * is EngineAudio_NetEffectsProvider in audio/net_effects_audio.c).
 *
 * PROVIDER CONTRACT
 *   - Each callback is optional. A NULL callback for a given event type means
 *     "this consumer does not handle that effect": the event is still consumed
 *     from the ring (drained) but nothing is invoked for it. A NULL provider
 *     drains the whole ring and invokes nothing (disclosed: draining with no
 *     consumer discards effects — the alternative is an unbounded ring that
 *     drops the oldest forever).
 *   - Callbacks are invoked in ring order (oldest first), one per event, during
 *     NetEffects_Drain. They must not re-enter NetDispatch_TakeEvent or
 *     NetEffects_Drain on the same dispatch.
 *   - The decoded field structs passed to each callback are stack temporaries
 *     valid only for the duration of that callback; a provider that keeps a
 *     string (text / map name) must copy it.
 *   - Callbacks return void: a drain always consumes the whole pending ring.
 *     There is no early-stop signal (disclosed).
 *
 * FIELD PROVENANCE (every mapping cites the retail reader; see dispatch.h for
 * the wire layout and the per-event field index used by the dispatcher):
 *
 *   SOUND_START 0x28 — CL_StartSound @ 0x41aef0 reads five RS shorts and calls
 *     the retail sound start SND_Play @ 0x4766e0 as
 *         SND_Play(i[1], i[0], {i[2],i[3],i[4]})
 *     i.e. param_1 = emitter/actor index (i[1], retail gates it < 0x200 and uses
 *     it as the render-record index param_1*0xb0+DAT_005253cc), param_2 = the
 *     sound index (i[0]), param_3 = a world origin (i[2..4] widened to float).
 *
 *   SOUND_STOP 0x29 — CL_StopSound @ 0x41afb0 reads two RS shorts and calls
 *     SND_StopInstanceByChannel @ 0x476a50 as stop(i[1], i[0]): param_1 = emitter
 *     index (i[1]), param_2 = sound index (i[0]); a sound index of -1 stops every
 *     channel of that emitter (decomp 104400).
 *
 *   PARTICLE 0x26 — inline reader; type0/type1 bytes, a vec3 position, one float,
 *     then a trailing block whose kind is pinned by FUN_00487860(type0): 0 none,
 *     1 = three shorts, 2 = three floats. The retail spawner FUN_004878f0 is not
 *     ported; the seam carries the parsed fields only.
 *
 *   TEXT 0x2e — inline reader (decomp 23831-23851): RF time, RC flags, RL channel,
 *     RSTR text. The channel selects which retail print path(s) fire:
 *         channel 1 -> centerprint FUN_00421150(time,flags,text)
 *                   + chat         FUN_0041f340(flags,text)
 *         channel 2 -> centerprint FUN_00421150 + FUN_0041f400(flags,text)
 *         channel 4 -> chat        FUN_0041f340(flags,text) only
 *         else (0)  -> centerprint FUN_00421150(time,flags,text) only
 *     The flags byte is stored verbatim with the message (colour/format attribute);
 *     the centerprint ring keeps 5 slots and truncates text to 23 chars, the chat
 *     ring keeps 50 slots and truncates to 30 (FUN_00421150 / FUN_0041f340). Those
 *     rings are HUD state and are NOT reproduced here — the seam hands the raw
 *     (flags, channel, time, text) to the provider, which owns rendering.
 *
 *   TRANSITION 0x2f — RSTR map name (retail CL_EndTransition(1) + map load).
 *   NEWLEVEL   0x30 — three longs + RSTR map (retail map load).
 *   SCORE      0x2c — RL playerId, RL score (retail record update).
 *   WELCOME    0x22 — RL header + player count (the full per-player list stays in
 *                      the NetDispatch welcome* fields; the event carries only the
 *                      header and count, matching what the dispatcher pushed).
 *   PLAYERINFO 0x31 — two counts (the full lists stay in the playerInfo* fields).
 *   ACTIVEPULSE 0x36 — the raw 0x48-byte block (retail baseline reset).
 *
 * THE AUDIO PROVIDER, AND WHAT IS STILL A DECISION
 *   The wire sound index (SOUND_START i[0], SOUND_STOP i[0]) is a SEQ SoundRecord
 *   table index — the retail table at DAT_006c1aa4 with stride 0x48, which is also
 *   the DirectSound slot index (SND_Register @ 0x476aa0 loads a clip into slot
 *   `index` via DS_LoadSound(index, ...); SND_Play reads the loop flag at
 *   record+3 and the priority from that same record, then DS_Play(index, ...)).
 *   The port's Audio_PlayAt / Audio_StopSound take an Audio *handle* (assigned by
 *   Audio_LoadSound / Audio_RegisterPcm by name) plus a priority, an instance count
 *   and a loop flag — and NONE of those four are on the §7 wire.
 *
 *   That mapping is NOT missing and must not be re-derived: the audio lane exposes
 *   it publicly as EngineAudio_SoundProvider (the pcode entry) and
 *   EngineAudio_PlaySoundAt (the position-aware entry) in audio/engine_audio.h.
 *   Both resolve the SEQ record (name / priority / instance count / loop) and own
 *   the channel bookkeeping — dedup, per-emitter cap, stop-by-emitter — from one
 *   shared implementation. The default consumer for this seam ships in
 *   audio/net_effects_audio.c as EngineAudio_NetEffectsProvider and calls
 *   PlaySoundAt; the seam below still carries the raw decoded fields and makes no
 *   engine call, so the provider lives on the audio side of the boundary.
 *
 *   Two decisions remain, and they are conventions to keep aligned, not unknowns
 *   that block wiring:
 *
 *   1. WIRE vs ENTITY ORIGIN. Retail attenuated/panned from the position on the
 *      wire (SND_Play's param_3), while the entity's origin may already differ by
 *      the time a queued event is applied. PlaySoundAt takes the wire position for
 *      the spawn and lets the 10 Hz refresh take the entity origin, because retail
 *      SND_Update re-reads the emitter record (audio-subsystem.md §6). A host that
 *      wants the wire position to persist past the first refresh has to say so.
 *   2. EMITTER CONVENTION. The wire i[1] is the retail CLACTORS render-record
 *      index (param_1*0xb0 + DAT_005253cc). The port treats it as the entity index,
 *      which netcode.md §6.2 supports (the render array and the entity array are
 *      both indexed by the same entityIndex; see also
 *      research/notes/verification/clactors-entity.md §2). Keeping that identity
 *      true is the coordinator's job: the CLACTORS lane must stay index-aligned
 *      with the entity pool, and the per-emitter render-flag seam
 *      (EngineAudio_SetRenderFlagsProvider) is still keyed on that same index.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md and audio-subsystem.md.
 */
#ifndef TNP_NET_EFFECTS_H
#define TNP_NET_EFFECTS_H

#include "net/dispatch.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * TEXT channel values (the RL channel field). These name the retail dispatch arm
 * the channel selects (decomp 23838-23851); a value outside this set takes the
 * "else" arm (centerprint only). They are the wire values, not port-chosen codes.
 */
#define NET_TEXT_CHANNEL_CENTER       0   /* else arm: centerprint only          */
#define NET_TEXT_CHANNEL_CENTER_CHAT  1   /* centerprint + chat                  */
#define NET_TEXT_CHANNEL_CENTER_ALT   2   /* centerprint + secondary print       */
#define NET_TEXT_CHANNEL_CHAT         4   /* chat only                           */

/* Decoded event payloads. Field index provenance is in the file header above. */

typedef struct NetSoundStartEvent {
    int32_t soundIndex;    /* wire short 0: SEQ sound-record index (NOT an Audio handle) */
    int32_t emitterIndex;  /* wire short 1: actor/entity index (retail gates < 0x200)    */
    float   pos[3];        /* wire shorts 2..4: world origin                              */
} NetSoundStartEvent;

typedef struct NetSoundStopEvent {
    int32_t soundIndex;    /* wire short 0: SEQ sound-record index; -1 = all of emitter  */
    int32_t emitterIndex;  /* wire short 1: actor/entity index                            */
} NetSoundStopEvent;

typedef struct NetParticleEvent {
    int   type0;           /* RC type0 (also the trailing-block classifier input)         */
    int   type1;           /* RC type1                                                     */
    float pos[3];          /* RS x, RS y, RS z                                             */
    float f;               /* RF f                                                         */
    int   extraKind;       /* 0 none, 1 = three shorts, 2 = three floats                   */
    float extra[3];        /* extraKind 1: widened shorts; extraKind 2: the floats         */
} NetParticleEvent;

typedef struct NetTextEvent {
    float       time;      /* RF time (display duration for the centerprint ring)          */
    int         flags;     /* RC flags (colour/format attribute, stored verbatim)          */
    int32_t     channel;   /* RL channel: NET_TEXT_CHANNEL_*                               */
    const char *text;      /* RSTR text; valid only during the callback                    */
} NetTextEvent;

typedef struct NetNewLevelEvent {
    int32_t     args[3];   /* the three RL longs                                           */
    const char *map;       /* RSTR map name; valid only during the callback                */
} NetNewLevelEvent;

typedef struct NetScoreEvent {
    int32_t playerId;      /* RL player id                                                 */
    int32_t score;         /* RL score                                                     */
} NetScoreEvent;

/*
 * The provider vtable. Every slot is optional (NULL = skip that effect). `ctx`
 * (the NetEffects context) is passed as the first argument to every callback so a
 * provider can be a thin trampoline onto a subsystem singleton.
 */
typedef struct NetEffectsProvider {
    void (*sound_start)(void *ctx, const NetSoundStartEvent *ev);
    void (*sound_stop)(void *ctx, const NetSoundStopEvent *ev);
    void (*particle)(void *ctx, const NetParticleEvent *ev);
    void (*text)(void *ctx, const NetTextEvent *ev);
    void (*transition)(void *ctx, const char *map);
    void (*newlevel)(void *ctx, const NetNewLevelEvent *ev);
    void (*score)(void *ctx, const NetScoreEvent *ev);
    void (*welcome)(void *ctx, int32_t header, int playerCount);
    void (*playerinfo)(void *ctx, int count, int n2);
    void (*activepulse)(void *ctx, const uint8_t *raw, int len);
} NetEffectsProvider;

/* Caller-owned consumer. Zero-initialised state: a provider pointer + context. */
typedef struct NetEffects {
    const NetEffectsProvider *provider;
    void                     *ctx;
} NetEffects;

/*
 * Install a provider (may be NULL to drain-and-discard) and its context. Does not
 * take ownership of anything; the provider table must outlive the NetEffects.
 */
void NetEffects_Init(NetEffects *fx, const NetEffectsProvider *provider, void *ctx);

/*
 * Consume every pending event from d's ring in order (oldest first), routing each
 * to the matching provider callback when that callback is installed. Returns the
 * number of events consumed (0 when the ring was empty, or fx / d is NULL). A NULL
 * provider, or a NULL callback for a given type, consumes the event without
 * invoking anything. Makes no engine calls and allocates nothing.
 */
int NetEffects_Drain(NetEffects *fx, NetDispatch *d);

#ifdef __cplusplus
}
#endif

#endif /* TNP_NET_EFFECTS_H */
