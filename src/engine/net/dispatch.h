/*
 * dispatch.h — server->client message dispatcher (netcode.md §7.1).
 *
 * The transport layer strips the class byte (0 ordinary / 1 app-reliable
 * framing) before the game dispatcher runs (§5); this dispatcher therefore
 * expects the message type byte first.
 *
 * IMPLEMENTED (pinned): 0x27 STATINFO -> NetStat_Read; 0x2d ENTITY -> the
 * per-entity delta reader; and the §7.1 "simple" messages whose payload is
 * fully pinned and whose only effect is to carry a value the client stores:
 *   0x02 HNAME, 0x21 KICK, 0x23 PAUSE, 0x24 INFO, 0x25 LITERAL, 0x2a MUSIC,
 *   0x2f TRANSITION, 0x30 NEWLEVEL, 0x33 SHOWSCORES, 0x34 PDDOPEN,
 *   0x35 CANCELTRANS.
 * These are parse-and-store only: they fill the bounded fields below and set
 * the corresponding flag. They deliberately do NOT reproduce the retail
 * downstream effects (CL_EndTransition, CL_Pause, map load, Cbuf_InsertText,
 * audio, score banner) because those subsystems are not ported and the task
 * forbids inventing their behaviour.
 *
 * Recognized types whose handlers need unported subsystems or payload detail
 * not pinned in §7 are reported as NET_DISPATCH_UNIMPLEMENTED and the caller
 * must not assume they were consumed: 0x01 PNAME, 0x22 WELCOME, 0x26 PARTICLE,
 * 0x28 STARTSOUND, 0x29 STOPSOUND, 0x2b STATDOWN, 0x2c SCORE, 0x2e TEXT,
 * 0x31 PLAYERINFO, 0x32 MULTITRANSITION, 0x36 ACTIVEPULSE. Unknown types are
 * malformed. A handled message must consume the whole buffer (the retail
 * leftover-bytes error arm).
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
} NetDispatch;

void NetDispatch_Init(NetDispatch *d, EntityPool *pool,
                      NetEntityBaseline *baselines);

int NetDispatch_ServerToClient(NetDispatch *d, SizeBuf *sb);

#endif /* TNP_DISPATCH_H */
