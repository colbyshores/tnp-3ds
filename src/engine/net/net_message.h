/*
 * net_message.h — the bodies of the other messages of a network game (docs/MULTIPLAYER.md,
 * step 3; net_state.h has the stream of states). Each is one datagram of the link
 * (net_link.h), begins with its type, and is little endian; no structs on the wire.
 *
 *   client -> host   HELLO    first word: protocol and checksums (ND-6), name, team
 *   host -> client   WELCOME  he is in: his number; or REFUSED by dropping him with a reason
 *   host -> client   LEVEL    load this map; `epoch` goes up with each
 *   client -> host   READY    it is loaded, and its checksum
 *   client -> host   INPUT    unreliable, every frame: his last commands, and which states he has
 *   host -> client   EVENTS   what happened, with the time it belongs to
 *   host -> client   OWN      unreliable, every frame: his own actor, with the last command it contains
 *   client -> host   ASK      something that must arrive: an answer at an exit, a key of the inventory
 *   client -> host   SAY      a line for the others. Who says it is not in it: the host knows by the connection
 *   all but INPUT and OWN go reliably
 *
 * READERS (ND-7) return 1 and fill `m`, or 0: not of this type, too short, too long, or with a
 * value the other side never sends. WRITERS return the bytes written into `out`, which has room
 * for NET_STATE_BYTES, or 0 when it cannot be sent.
 *
 * Provenance: original (port decisions ND-3 to ND-7). The command's members are what retail
 * keeps for each player and hands to PlayerThink (0x43d520, 0x44d930).
 */
#ifndef TNP_NET_MESSAGE_H
#define TNP_NET_MESSAGE_H

#include <stdint.h>

#include "net/net_state.h"

enum { NETMSG_STATE = NET_STATE_TYPE, NETMSG_INPUT, NETMSG_EVENTS, NETMSG_HELLO, NETMSG_WELCOME, NETMSG_LEVEL, NETMSG_READY, NETMSG_OWN, NETMSG_ASK, NETMSG_SAY };

#define NETMSG_NAME     24              /* with the NUL; retail's player name (world_players.h) */
#define NETMSG_MAP      16
#define NETMSG_RULES    16
#define NETMSG_COMMANDS 6               /* in one INPUT at most */
#define NETMSG_EVENT_BYTES (NET_STATE_BYTES - 6)
#define NETMSG_SAID     65              /* a line that somebody says, with the NUL; retail's console takes 99, its keyboard line 32 */

/* 0x43d520's p_Cmd* block, in its order. They go as they are: the client moves his player with the same numbers. */
enum { NETCMD_FORWARD, NETCMD_SIDEWAYS, NETCMD_ANGLE_DELTA, NETCMD_PLAYER_ANGLE, NETCMD_YAW_DELTA, NETCMD_VERTICAL,
       NETCMD_PITCH_DELTA, NETCMD_EAST, NETCMD_NORTH, NETCMD_AXES };
typedef struct NetCommand {
    float    axis[NETCMD_AXES];
    uint32_t flags;
    uint8_t  impulse;
    uint8_t  ms;                        /* how long it holds, 1..255 */
} NetCommand;

typedef struct NetMsgInput {
    uint8_t    epoch;
    uint16_t   have;                    /* NetStateClient.newest and .bits; only when `heard` */
    uint32_t   bits;
    uint8_t    heard;
    uint32_t   number;                  /* of command[0], the newest; the others count down from it. First one: 1 */
    int        commands;
    NetCommand command[NETMSG_COMMANDS];
} NetMsgInput;

typedef struct NetMsgEvents {
    uint8_t        epoch;
    uint32_t       time;                /* due when NetStateClient_Clock has come to it */
    int            size;
    const uint8_t *bytes;               /* reader: inside the datagram */
} NetMsgEvents;

typedef struct NetMsgHello   { uint16_t protocol; uint32_t scripts; uint8_t team; char name[NETMSG_NAME]; } NetMsgHello;
typedef struct NetMsgWelcome { uint16_t protocol; uint32_t scripts; uint8_t client; } NetMsgWelcome;
typedef struct NetMsgLevel {
    uint8_t  epoch;
    uint32_t map;                       /* checksum of the map's file */
    int      rules;
    float    rule[NETMSG_RULES];        /* rule_netgame first; which ones is the game's matter */
    char     name[NETMSG_MAP];
} NetMsgLevel;
typedef struct NetMsgReady   { uint8_t epoch; uint32_t map; } NetMsgReady;
typedef struct NetMsgOwn {
    uint8_t  epoch;
    uint32_t time, input;               /* as in the state of the same frame */
    float    clock;                     /* the host's level clock in seconds: the scripts' times are of it */
    float    at[3], speed[3], yaw;
} NetMsgOwn;
enum { NETASK_ANSWER, NETASK_KEY, NETASK_WEAPON, NETASK_ITEM, NETASK_USE, NETASK_COUNT };
typedef struct NetMsgAsk     { uint8_t what; int16_t value; } NetMsgAsk;
typedef struct NetMsgSay     { uint8_t team; char text[NETMSG_SAID]; } NetMsgSay;       /* team: 1 = only for his own */

int NetMsg_WriteInput(uint8_t *out, const NetMsgInput *m);
int NetMsg_ReadInput(const uint8_t *data, int size, NetMsgInput *m);
int NetMsg_WriteEvents(uint8_t *out, const NetMsgEvents *m);
int NetMsg_ReadEvents(const uint8_t *data, int size, NetMsgEvents *m);
int NetMsg_WriteHello(uint8_t *out, const NetMsgHello *m);
int NetMsg_ReadHello(const uint8_t *data, int size, NetMsgHello *m);
int NetMsg_WriteWelcome(uint8_t *out, const NetMsgWelcome *m);
int NetMsg_ReadWelcome(const uint8_t *data, int size, NetMsgWelcome *m);
int NetMsg_WriteLevel(uint8_t *out, const NetMsgLevel *m);
int NetMsg_ReadLevel(const uint8_t *data, int size, NetMsgLevel *m);
int NetMsg_WriteReady(uint8_t *out, const NetMsgReady *m);
int NetMsg_ReadReady(const uint8_t *data, int size, NetMsgReady *m);
int NetMsg_WriteOwn(uint8_t *out, const NetMsgOwn *m);
int NetMsg_ReadOwn(const uint8_t *data, int size, NetMsgOwn *m);
int NetMsg_WriteAsk(uint8_t *out, const NetMsgAsk *m);
int NetMsg_ReadAsk(const uint8_t *data, int size, NetMsgAsk *m);
int NetMsg_WriteSay(uint8_t *out, const NetMsgSay *m);
int NetMsg_ReadSay(const uint8_t *data, int size, NetMsgSay *m);

#endif /* TNP_NET_MESSAGE_H */
