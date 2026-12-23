/*
 * dispatch.h — server->client message dispatcher (netcode.md §7.1).
 *
 * The transport layer strips the class byte (0 ordinary / 1 app-reliable
 * framing) before the game dispatcher runs (§5); this dispatcher therefore
 * expects the message type byte first.
 *
 * IMPLEMENTED (pinned): 0x27 STATINFO -> NetStat_Read; 0x2d ENTITY -> the
 * per-entity delta reader; and every §7.1 message whose payload is pinned by
 * the retail reader (CL_HandleMsgs @ 0x419f80 and its per-type sub-readers).
 * These are parse-and-store only: they fill the bounded fields below and set
 * the corresponding *Seen flag. They deliberately do NOT reproduce the retail
 * downstream effects (CL_EndTransition, CL_Pause, map load, Cbuf_InsertText,
 * sound/music start-stop, particle spawn, score banner, player-record writes)
 * because those subsystems are not ported and the task forbids inventing their
 * behaviour. The pinned set:
 *   0x01 PNAME, 0x02 HNAME, 0x21 KICK, 0x22 WELCOME, 0x23 PAUSE, 0x24 INFO,
 *   0x25 LITERAL, 0x26 PARTICLE, 0x28 STARTSOUND, 0x29 STOPSOUND, 0x2a MUSIC,
 *   0x2b STATDOWN, 0x2c SCORE, 0x2e TEXT, 0x2f TRANSITION, 0x30 NEWLEVEL,
 *   0x31 PLAYERINFO, 0x32 MULTITRANSITION, 0x33 SHOWSCORES, 0x34 PDDOPEN,
 *   0x35 CANCELTRANS, 0x36 ACTIVEPULSE.
 *
 * 0x42 JOINREQ is client-only (the client never legitimately receives it) and is
 * reported NET_DISPATCH_UNIMPLEMENTED; 0x43 is the real empty arm. Unknown types
 * are malformed. A handled message must consume the whole buffer (the retail
 * leftover-bytes error arm).
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_DISPATCH_H
#define TNP_DISPATCH_H

#include "entity/entity.h"
#include "net/entity_delta.h"
#include "net/sizebuf.h"
#include "net/stat.h"

#define NET_DISPATCH_SHORTREAD      0
#define NET_DISPATCH_OK             1
#define NET_DISPATCH_UNIMPLEMENTED  2
#define NET_DISPATCH_MALFORMED     (-1)

/*
 * Port-internal storage capacities for the parsed-and-stored strings. The wire
 * format (MSG_RSTR) is a NUL-terminated string of arbitrary length and pins no
 * maximum, so a bound is required only because the dispatcher stores into
 * fixed-size arrays (no malloc). These are truncation capacities, not protocol
 * constants; a longer incoming string is consumed in full and truncated here.
 * NET_DISPATCH_NAME_MAX matches the map module's MAP_NAME_MAX (64) so map-name
 * fields line up with the name a map is loaded under.
 */
#define NET_DISPATCH_NAME_MAX 64
#define NET_DISPATCH_TEXT_MAX 256

/*
 * The retail player table is sized for 33 slots (§5, the 33x33 sequence matrix
 * and the 33-entry player table). WELCOME / PLAYERINFO carry a per-player list;
 * a count beyond this bound is rejected rather than written out of bounds (the
 * retail code trusts the server and would overrun). ACTIVEPULSE is a fixed
 * 0x48-byte raw block (MSG_RB(0x48) in CL_ActivePulse @ 0x41b6b0).
 */
#define NET_DISPATCH_MAX_PLAYERS      33
#define NET_DISPATCH_ACTIVEPULSE_BYTES 0x48

/*
 * §7 EFFECTS AS EVENTS. The retail handlers apply their payloads to subsystems
 * that are not ported (sound start/stop, particle spawn, transition/map load,
 * HUD text, score bookkeeping, player records, the activepulse baseline reset).
 * This dispatcher does NOT call audio/render/menu and does not fake those
 * effects: each parsed message that has a retail downstream effect also pushes
 * a bounded event onto a ring inside NetDispatch, which the caller drains with
 * NetDispatch_TakeEvent when the real subsystems exist. The parse-and-store
 * fields below remain the authoritative copy of the payload; the event ring is
 * the delivery mechanism. Effects are EVENTS, not applied state — a caller that
 * never drains the ring changes nothing observable except ring occupancy.
 *
 * Event type values are the §7.1 message type bytes, so an event names its own
 * wire message. Field usage per type (unused fields are zero):
 *   0x28 SOUND_START  i[0..4] = the five RS shorts in wire order. Retail
 *                     CL_StartSound @ 0x41aef0 calls the sound start as
 *                     (i[1], i[0], {i[2],i[3],i[4]}).
 *   0x29 SOUND_STOP   i[0..1] = the two RS shorts (retail stop(i[1], i[0])).
 *   0x26 PARTICLE    i[0]=type0, i[1]=type1, f[0..2]=pos, f[3]=f,
 *                     count=extra kind (0 none / 1 shorts / 2 floats),
 *                     kind 1: i[2..4] = the extra shorts,
 *                     kind 2: f[4..6] = the extra floats.
 *   0x2f TRANSITION  text = map name (retail CL_EndTransition(1)).
 *   0x30 NEWLEVEL    i[0..2] = the three longs, text = map (retail map load).
 *   0x2e TEXT        f[0]=time, i[0]=flags, i[1]=channel, text = text.
 *   0x2c SCORE       i[0]=playerId, i[1]=score.
 *   0x22 WELCOME     i[0]=header long, count = player count (the full list
 *                     stays in the welcome* fields below).
 *   0x31 PLAYERINFO  i[0]=player count, i[1]=second-list count (full lists
 *                     stay in the playerInfo* fields below).
 *   0x36 ACTIVEPULSE raw = the 0x48-byte block (retail baseline reset).
 *
 * The ring is fixed-capacity and allocation-free. When it is full the OLDEST
 * event is dropped (disclosed policy: a slow consumer loses effects, never the
 * parse-and-store state). Events commit with the message: a short read or a
 * leftover-byte rejection pushes nothing.
 */
#define NET_DISPATCH_EVENT_RING 32

#define NET_EVENT_SOUND_START 0x28
#define NET_EVENT_SOUND_STOP  0x29
#define NET_EVENT_PARTICLE    0x26
#define NET_EVENT_TRANSITION  0x2f
#define NET_EVENT_NEWLEVEL    0x30
#define NET_EVENT_TEXT        0x2e
#define NET_EVENT_SCORE       0x2c
#define NET_EVENT_WELCOME     0x22
#define NET_EVENT_PLAYERINFO  0x31
#define NET_EVENT_ACTIVEPULSE 0x36

typedef struct NetEvent {
    int      type;                              /* NET_EVENT_* value */
    int32_t  i[5];
    float    f[7];
    int      count;
    char     text[NET_DISPATCH_TEXT_MAX];
    uint8_t  raw[NET_DISPATCH_ACTIVEPULSE_BYTES];
} NetEvent;

typedef struct NetDispatch {
    EntityPool        *pool;
    NetEntityBaseline *baselines;   /* 512 entries, caller-owned */
    NetStatState       stat;
    int                lastEntityCount;

    int                lastType;    /* type of the last SUCCESSFUL dispatch */

    /* Parsed-and-stored §7.1 simple-message state. Pure storage: no transition,
     * console, audio, score or map-load side effect is triggered by a handler. */
    char     hostName[NET_DISPATCH_NAME_MAX];      /* 0x02 HNAME */
    char     kickReason[NET_DISPATCH_TEXT_MAX];    /* 0x21 KICK reason (no transition) */
    int      kicked;                               /* 0x21 seen */
    int      paused;                               /* 0x23 PAUSE value (long) */
    char     mapName[NET_DISPATCH_NAME_MAX];       /* 0x24 INFO map */
    int32_t  playerCount;                          /* 0x24 INFO playerCount */
    char     literal[NET_DISPATCH_TEXT_MAX];       /* 0x25 LITERAL (one string) */
    int      literalCount;                         /* 0x25 one RSTR */
    int      music;                                /* 0x2a MUSIC song (long) */
    char     transitionMap[NET_DISPATCH_NAME_MAX]; /* 0x2f TRANSITION map (no load) */
    int      showScores;                           /* 0x33 SHOWSCORES */
    int32_t  pddOpen;                              /* 0x34 PDDOPEN */
    int      cancelTransition;                     /* 0x35 CANCELTRANS */
    int32_t  newLevelArgs[3];                      /* 0x30 NEWLEVEL (3 longs) */
    char     newLevelMap[NET_DISPATCH_NAME_MAX];   /* 0x30 NEWLEVEL map (no load) */

    /* Parsed-and-stored §7.1 messages whose retail reader is a per-type
     * sub-function. Storage only: no sound / particle / score / transition /
     * player-record effect is triggered. */

    /* 0x01 PNAME (CL_PlayerName @ 0x41ad90): RL playerId, RL value (retail
     * stores it to the player record +0xa4 only when != -1), RSTR name. */
    int32_t  namePlayerId;
    int32_t  nameValue;
    char     playerName[NET_DISPATCH_NAME_MAX];
    int      nameSeen;

    /* 0x22 WELCOME (inline): RL header (retail reads and discards), RL count,
     * count x {RL id, RL a, RL b, RL c, RSTR name}. */
    int32_t  welcomeHeader;
    int      welcomeCount;
    int32_t  welcomeId[NET_DISPATCH_MAX_PLAYERS];
    int32_t  welcomeA[NET_DISPATCH_MAX_PLAYERS];
    int32_t  welcomeB[NET_DISPATCH_MAX_PLAYERS];
    int32_t  welcomeC[NET_DISPATCH_MAX_PLAYERS];
    char     welcomeName[NET_DISPATCH_MAX_PLAYERS][NET_DISPATCH_NAME_MAX];
    int      welcomeSeen;

    /* 0x26 PARTICLE (inline): RC type0, RC type1, RS x, RS y, RS z, RF f, then
     * a trailing block selected by the pinned classifier FUN_00487860(type0):
     * 1 -> 3 x RS, 2 -> 3 x RF, 0 -> nothing. particleExtra holds the widened
     * shorts (kind 1) or the raw floats (kind 2). */
    int      particleType0;
    int      particleType1;
    float    particlePos[3];
    float    particleF;
    int      particleExtraKind;                    /* 0 none, 1 shorts, 2 floats */
    float    particleExtra[3];
    int      particleSeen;

    /* 0x28 STARTSOUND (CL_StartSound @ 0x41aef0): 5 x RS. */
    int32_t  startSound[5];
    int      startSoundSeen;

    /* 0x29 STOPSOUND (CL_StopSound @ 0x41afb0): 2 x RS. */
    int32_t  stopSound[2];
    int      stopSoundSeen;

    /* 0x2b STATDOWN (CL_StatDown @ 0x41b1e0): RL, RL. */
    int32_t  statDown[2];
    int      statDownSeen;

    /* 0x2c SCORE (CL_Score @ 0x41b0f0): RL playerId, RL score. */
    int32_t  scorePlayerId;
    int32_t  scoreValue;
    int      scoreSeen;

    /* 0x2e TEXT (inline): RF time, RC flags, RL channel, RSTR text. */
    float    textTime;
    int      textFlags;
    int32_t  textChannel;
    char     text[NET_DISPATCH_TEXT_MAX];
    int      textSeen;

    /* 0x31 PLAYERINFO (inline): RC count (signed char), count x
     * {RL,RL,RL,RL,RSTR}, RC n2 (signed char), n2 x {RC,RL,RSTR}. */
    int      playerInfoCount;
    int32_t  playerInfoId[NET_DISPATCH_MAX_PLAYERS];
    int32_t  playerInfoA[NET_DISPATCH_MAX_PLAYERS];
    int32_t  playerInfoB[NET_DISPATCH_MAX_PLAYERS];
    int32_t  playerInfoC[NET_DISPATCH_MAX_PLAYERS];
    char     playerInfoName[NET_DISPATCH_MAX_PLAYERS][NET_DISPATCH_NAME_MAX];
    int      playerInfoN2;
    int      playerInfoTeam[NET_DISPATCH_MAX_PLAYERS];
    int32_t  playerInfoVal[NET_DISPATCH_MAX_PLAYERS];
    char     playerInfoStr[NET_DISPATCH_MAX_PLAYERS][NET_DISPATCH_NAME_MAX];
    int      playerInfoSeen;

    /* 0x32 MULTITRANSITION (inline): RL arg0, RC count (signed char),
     * count x RC. */
    int32_t  multiTransitionArg0;
    int      multiTransitionCount;
    int      multiTransitionList[NET_DISPATCH_MAX_PLAYERS];
    int      multiTransitionSeen;

    /* 0x36 ACTIVEPULSE (CL_ActivePulse @ 0x41b6b0): MSG_RB(0x48) raw block. */
    uint8_t  activePulse[NET_DISPATCH_ACTIVEPULSE_BYTES];
    int      activePulseSeen;

    /* §7 effects ring (see the NET_EVENT_* block above). Fixed capacity, no
     * allocation; committed only when the message commits. */
    NetEvent events[NET_DISPATCH_EVENT_RING];
    int      evHead;                        /* index of the oldest event */
    int      evCount;                       /* events waiting to be taken */
} NetDispatch;

void NetDispatch_Init(NetDispatch *d, EntityPool *pool,
                      NetEntityBaseline *baselines);

int NetDispatch_ServerToClient(NetDispatch *d, SizeBuf *sb);

/*
 * What the retail client does with an ACTIVEPULSE block (0x41b6b0): bit n (LSB first)
 * says slot n is in use on the server, and every slot whose bit is clear goes back to
 * the empty record. The server sends no remove record for an actor that dies out of
 * view, so without this its last image stays. Only for a pool that mirrors a remote
 * server. Returns how many slots were still shown.
 */
int NetDispatch_ApplyActivePulse(NetDispatch *d, const uint8_t *raw);

/*
 * Pop the oldest pending effect event. Returns 1 and fills *out, or 0 when the
 * ring is empty (out is untouched). Events are pushed by the handlers listed in
 * the NET_EVENT_* block; every other parsed type (PAUSE, MUSIC, KICK, LITERAL,
 * STATDOWN, SHOWSCORES, PDDOPEN, CANCELTRANS, MULTITRANSITION, PNAME, HNAME,
 * INFO, STATINFO, ENTITY) stays parse-and-store only.
 */
int NetDispatch_TakeEvent(NetDispatch *d, NetEvent *out);

/* Number of events currently pending (0 on a null dispatch). */
int NetDispatch_EventCount(const NetDispatch *d);

#endif /* TNP_DISPATCH_H */
