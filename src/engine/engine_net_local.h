/*
 * engine_net_local.h — what the three files of the network game share. See engine_net.h.
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_NET_LOCAL_H
#define TNP_ENGINE_NET_LOCAL_H

#include <stdint.h>

#include "engine_net.h"
#include "net/net_link.h"
#include "net/net_message.h"

typedef enum { NETROLE_NONE, NETROLE_HOST, NETROLE_CLIENT } NetRole;

/* Why somebody goes, over the wire; behind the link's own reasons. */
enum { NETGONE_FULL = NET_LINK_REASONS, NETGONE_SCRIPTS, NETGONE_MAP, NETGONE_ENDED, NETGONE_NONSENSE, NETGONE_ACTORS, NETGONE_SLOW, NETGONE_OTHER };

/* The kinds of events, each a byte in front of its content. */
enum { NETEV_SOUND = 1, NETEV_PARTICLE, NETEV_TEXT, NETEV_PLAYERS, NETEV_YOU, NETEV_STAT, NETEV_BODY, NETEV_PDD, NETEV_PAGE,
       NETEV_MUSIC, NETEV_GAME };
#define NETYOU_PARTS  8                 /* actors fixed to a player that NETEV_YOU names */
#define NETEV_AT_ONCE 1u                /* time of events that do not wait for the picture they belong to */

/* The rules a LEVEL carries. */
enum { NETRULE_TYPE, NETRULE_TEAMS, NETRULE_SCORE, NETRULE_MINUTES, NETRULE_FORWARD, NETRULE_SIDE, NETRULE_RUN, NETRULE_VERTICAL,
       NETRULE_COUNT };                 /* FORWARD to VERTICAL: EnginePlayers_LoadCommand's speeds, in its order */

/* A command's flags beside INPUT_CMD_* and INPUT_CAMERA_*. */
#define NETFLAG_BODY_SHIFT 16           /* four bits: which BODY his yaw belongs to */
#define NETFLAG_AIM_SHIFT  20           /* two bits: InputAim */

/* An actor's members without those that the movement itself writes: NETEV_BODY. */
#define NETBODY_WORDS 111               /* ENTITY_STRIDE_BYTES / 4 */
int      EngineNet_BodyWord(int word);  /* 1 = the host's counts at once, 0 = the movement's own */
uint32_t EngineNet_BodyMask(int word);  /* the bits of it that do */

/* How much somebody may say: so many lines at once, then one more every NETSAY_EVERY seconds. Whoever writes is asked at his own
 * machine, where he is told so, and the host asks again, a little more generously: lines may arrive closer together than they
 * were written. */
#define NETSAY_AT_ONCE 4
#define NETSAY_EVERY   1.5
typedef struct NetSaid { double at; float lines; } NetSaid;
int EngineNet_MaySay(NetSaid *s, int atOnce, double now);

typedef struct NetCounts {
    unsigned statesOut, statesIn, lost, corrections, snaps, frames;
    double   cost, worst;               /* seconds in this code, and the longest frame */
    double   off, offMost;              /* the client: how far his own player was from where the host had him */
    unsigned offs;
} NetCounts;

typedef struct NetGame {
    NetRole   role;
    int       open;                     /* the link is */
    int       port, local, bot, trace;
    int       met;                      /* the client: the host has answered */
    uint8_t   ip[4];
    NetLink   link;
    NetCounts all, second;              /* since the beginning, and since the last line */
    double    begun;
    NetSaid   said;                     /* by the player here */
} NetGame;
extern NetGame NetG;

uint32_t EngineNet_Ms(void);            /* this machine's clock */
int      EngineNet_Send(int peer, const uint8_t *data, int size, int reliable);
uint32_t EngineNet_ScriptsSum(void);
uint32_t EngineNet_MapSum(void);
void     EngineNet_Over(const char *why);       /* the game is over for this machine, and why, on the screen and in the log */
const char *EngineNet_Reason(uint32_t reason);
void     EngineNet_Pump(void);          /* everything that has arrived, to the two below */

/* engine_net_host.c */
int  NetHost_Open(void);
void NetHost_Close(void);
void NetHost_Met(int peer);
void NetHost_Gone(int peer, uint32_t reason);
void NetHost_Data(int peer, const uint8_t *data, int size);
void NetHost_Commands(double now);
void NetHost_NewLevel(void);
void NetHost_After(float dt);
int  NetHost_People(void);              /* players that are no computer's */
void NetHost_Sound(int slot, int sound, int mode);
void NetHost_Born(int slot);
void NetHost_Line(char *out, int cap);
void NetHost_Trace(void);
void NetHost_Say(int player, const NetMsgSay *m);       /* to everybody or to his team, if he may */

/* engine_net_client.c */
int  NetClient_Open(void);
void NetClient_Close(void);
void NetClient_Met(void);
void NetClient_Data(const uint8_t *data, int size);
int  NetClient_InLevel(void);
void NetClient_Load(void);              /* the level the host has named, when there is one */
void NetClient_Tell(const char *what, const char *of);  /* in the menu, while he waits */
void NetClient_Line(char *out, int cap);
int  NetClient_Say(const NetMsgSay *m);         /* 0 = not in the level */

#endif /* TNP_ENGINE_NET_LOCAL_H */
