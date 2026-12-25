/*
 * net_state.h — where the actors are, from the host of a network game to those who joined, and
 * what these draw from it (docs/MULTIPLAYER.md, step 3; ND-4, ND-5, ND-7). It knows neither
 * sockets nor the game: datagrams go in and out as bytes, actors come from an EntityPool and go
 * into one, with the members at the places the recordings use (net/entity_delta.h).
 *
 * WHAT IS SENT. For each actor the host keeps a small record, rounded as it is sent, and for
 * each group of members the time of its last change. For each client it keeps, per actor, up to
 * which time the client has confirmed it. A datagram holds, for as many actors as have room, all
 * groups that changed after that: the difference from a state the client surely has, whatever
 * was lost on the way. So every datagram can be used alone, a newer one replaces an older one
 * for each actor it names, and there is no ring of whole snapshots to keep. What was sent and is
 * not confirmed after about a round trip is sent again.
 * One frame sends at most NET_STATE_DATAGRAMS to a client: the nearest actors to his player
 * first, but whoever waits moves up, so that everything arrives in the end.
 *
 * WHAT IS DRAWN. The client keeps the last NET_STATE_KEPT states of each actor and draws a
 * moment a little in the past: one and a half host frames and what the datagrams vary. Positions and angles
 * between two states go evenly, angles the shorter way; an actor that jumped or is new in its
 * slot steps. When nothing newer has come, what moves goes on for NET_STATE_ONWARD ms and then
 * stands. All other members change with the state they came with.
 *
 * TIMES are milliseconds of the host's level clock, never 0; the client's own clock only counts
 * how much time went by. What is drawn never goes back within a level.
 *
 * LIMITS. A level may last 49 days. A client that hears nothing for 32,768 datagrams (more than four
 * minutes) does not find back; the link has given him up long before (NET_LINK_SILENCE). The
 * level's number (epoch) comes again after 255 levels: nothing that old is still on its way.
 *
 * Provenance: original (port decision ND-4). The members are those of retail's entity record
 * (netcode.md §6, net/entity_delta.h); the mark of a jump is retail's flag 0x08000000, which its
 * writer also takes from the actor once it is sent (0x47acd4).
 */
#ifndef TNP_NET_STATE_H
#define TNP_NET_STATE_H

#include <stdint.h>

#include "entity/entity.h"

#define NET_STATE_CLIENTS   8           /* = NET_LINK_PEERS */
#define NET_STATE_BYTES     1150        /* = NET_LINK_MESSAGE: a datagram at most */
#define NET_STATE_DATAGRAMS 2           /* a frame, for one client */
#define NET_STATE_TYPE      0x01        /* the first byte, see net_message.h */
#define NET_STATE_RING      64          /* datagrams of a client that can still be confirmed */
#define NET_STATE_NAMED     200         /* actors in one datagram at most */
#define NET_STATE_KEPT      6           /* states of an actor a client keeps */
#define NET_STATE_ONWARD    100         /* ms */
#define NET_STATE_UNIT      16          /* positions: this many steps to a unit of the world, up to +-32767 units */

/* An actor as it is sent. 64 bytes. */
typedef struct NetActor {
    int32_t  at[3];
    uint16_t angle[3];                  /* yaw, pitch, roll: 65536 = once round */
    int16_t  model;                     /* +0x08 */
    uint8_t  frame;                     /* +0x130 (3 bits), +0x170 (5 bits) above it */
    uint8_t  light;                     /* +0x14c / 16: all that is ever read of it */
    uint16_t radius, height;            /* in 16ths */
    int16_t  scale[3];                  /* +0xe4, +0x124, +0x128, in 256ths */
    int16_t  effect;                    /* +0x18c */
    int16_t  link;                      /* +0x1b8 */
    uint32_t flags;                     /* +0x11c */
    uint32_t level;                     /* +0x150 */
    float    param[5];                  /* +0x178.. */
} NetActor;

/* ---- host ------------------------------------------------------------------------- */

enum { NET_STATE_GROUPS = 11 };

typedef struct NetStateSent {
    uint16_t number;                    /* of the datagram */
    uint8_t  open;                      /* not confirmed yet */
    uint8_t  named;
    uint32_t time;                      /* the state's */
    uint16_t slot[NET_STATE_NAMED];
} NetStateSent;

typedef struct NetStatePeer {
    int          active;
    uint16_t     number;                /* of the next datagram */
    uint16_t     trip;                  /* ms until a datagram is confirmed, evened out */
    int          left;                  /* datagrams of this frame that may still go out */
    int          candidates, next;
    uint32_t     input;                 /* the newest command of his that was used */
    uint32_t     confirmed[ENTITY_MAX_SLOTS];
    uint32_t     given[ENTITY_MAX_SLOTS];       /* time of the state last sent */
    uint16_t     order[ENTITY_MAX_SLOTS];       /* of this frame */
    NetStateSent sent[NET_STATE_RING];
} NetStatePeer;

typedef struct NetStateHost {
    uint8_t      epoch;                 /* of the level: states of another one are not taken */
    uint32_t     time, before;          /* of this frame and the last one */
    uint32_t     newest[ENTITY_MAX_SLOTS];      /* last change of anything */
    uint32_t     born[ENTITY_MAX_SLOTS];
    uint32_t     moved[ENTITY_MAX_SLOTS];       /* last change of position or angle */
    uint32_t     start[ENTITY_MAX_SLOTS];       /* since then it has moved in every frame, up to `moved`; */
    uint32_t     from[ENTITY_MAX_SLOTS];        /* before, it stood since then */
    uint32_t     jumped[ENTITY_MAX_SLOTS];      /* last jump */
    uint32_t     change[ENTITY_MAX_SLOTS][NET_STATE_GROUPS];
    uint8_t      there[ENTITY_MAX_SLOTS];
    uint8_t      serial[ENTITY_MAX_SLOTS];      /* 2 bits: jumps; 2 bits: lives */
    uint8_t      reborn[ENTITY_MAX_SLOTS];      /* NetStateHost_Born since the last frame */
    NetActor     actor[ENTITY_MAX_SLOTS];
    NetStatePeer peer[NET_STATE_CLIENTS];
} NetStateHost;

/* A new level, or the first one. Forgets all clients' states; who is in stays in. */
void NetStateHost_Level(NetStateHost *h, uint8_t epoch);
void NetStateHost_Join(NetStateHost *h, int client);            /* he has the level loaded: send him everything */
void NetStateHost_Leave(NetStateHost *h, int client);
/* An actor was made in this slot (the pool's "born" callback): also when the last one went in the same frame. */
void NetStateHost_Born(NetStateHost *h, int slot);

/* Once a frame, after the world ran and before the writing. `ms`: the level's clock. Takes the mark of a jump
 * (0x08000000) from the actors. */
void NetStateHost_Frame(NetStateHost *h, EntityPool *pool, uint32_t ms);
/* Then for each client: Begin, and Write until it returns 0; the bytes go out unreliably. The first datagram of a frame
 * always comes, also when nothing changed: the client's clock goes by it. `near`: his player's place. `input`: number
 * of the newest command of his that the world has used. */
void NetStateHost_Begin(NetStateHost *h, int client, const float near[3], uint32_t input);
int  NetStateHost_Write(NetStateHost *h, int client, uint8_t out[NET_STATE_BYTES]);
/* What came back in his NetMsg input: the newest datagram he has, and the 32 before it (bit 0 = the one before). */
void NetStateHost_Confirm(NetStateHost *h, int client, uint8_t epoch, uint16_t newest, uint32_t bits, uint32_t ms);
/* Actors of which he has not confirmed the newest state. */
int  NetStateHost_Behind(const NetStateHost *h, int client);

/* ---- client ------------------------------------------------------------------------ */

typedef struct NetStateKept {
    NetActor a;
    uint32_t time;                      /* it was like this from then on */
    uint32_t until;                     /* and as far as is known until then */
    uint8_t  there, steps;              /* steps: nothing between the state before and this one */
} NetStateKept;

typedef struct NetStateClient {
    uint8_t      epoch;
    int          heard;                 /* datagrams taken */
    uint16_t     newest;                /* number of the newest datagram, and which of the 32 before it came */
    uint32_t     bits;
    uint32_t     time;                  /* of the newest state */
    uint32_t     input;                 /* the command it contains */
    uint32_t     base;                  /* host time - own time, roughly; the rest in 16ths of a ms: */
    int32_t      offset, vary, gap;     /* the fastest datagrams' difference; how much later others come; host frame */
    uint32_t     shown;                 /* the host's time that is drawn */
    int32_t      shownPart;             /* 16ths */
    uint32_t     ownBefore;
    unsigned     refused, late;         /* datagrams that made no sense; too old to be of use */
    uint32_t     told[ENTITY_MAX_SLOTS];        /* time of the newest state of this actor, 0 = never */
    uint8_t      serial[ENTITY_MAX_SLOTS];
    uint8_t      last[ENTITY_MAX_SLOTS];        /* place of the newest in `kept` */
    uint8_t      count[ENTITY_MAX_SLOTS];
    uint8_t      settled[ENTITY_MAX_SLOTS];     /* drawn as it will stay until something comes */
    uint16_t     drawn[ENTITY_MAX_SLOTS];       /* the slots the last NetStateClient_Show wrote */
    NetStateKept kept[ENTITY_MAX_SLOTS][NET_STATE_KEPT];
} NetStateClient;

void NetStateClient_Level(NetStateClient *c, uint8_t epoch);
/* A datagram that begins with NET_STATE_TYPE. `own`: this machine's clock in ms. 1 = taken; 0 = of another level, a
 * second copy, or nothing the host would send (then nothing of it was used). */
int  NetStateClient_Read(NetStateClient *c, const uint8_t *data, int size, uint32_t own);
/* Once a frame: the time that is drawn moves on. Returns it, 0 as long as nothing has come. Events with a time up to
 * this one are due. */
uint32_t NetStateClient_Clock(NetStateClient *c, uint32_t own);
/* The actors at that time, into a pool that holds nothing else; empty slots get NetEntityDelta_Defaults. Returns how many
 * slots were written, their numbers are in `drawn`: those that did not change since the last call are left alone. */
int  NetStateClient_Show(NetStateClient *c, EntityPool *pool);
/* One actor as the host has it by the newest word, for the client's own player. 0 = it is not there. */
int  NetStateClient_Newest(const NetStateClient *c, int slot, Entity *out);

/* ---- both ------------------------------------------------------------------------- */

void NetActor_FromEntity(NetActor *a, const Entity *e);
void NetActor_ToEntity(const NetActor *a, Entity *e);           /* only the members above */

#endif /* TNP_NET_STATE_H */
