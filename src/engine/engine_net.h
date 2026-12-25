/*
 * engine_net.h — a network game: one machine runs it (engine_net_host.c), the others show it and send what
 * their players do (engine_net_client.c). docs/MULTIPLAYER.md has the design and the messages.
 *
 * Provenance: original (port decisions ND-1 to ND-10); what retail's server sends to whom is cited where it is done.
 *
 *   --host MAP            run a game: --game 1..6, --players N, --score N, --minutes N, --bots N
 *   --join A.B.C.D        play at another machine; --bot lets the computer play (with --bots: elsewhere)
 *   --name NAME           --port N   --local (only this machine, for tests)
 *   --net-bad LOSS DELAY VARY        for tests: what arrives is lost (%), late (ms) and uneven (ms)
 *   --net-trace           a line for every player in every frame, to compare two machines
 * Console: host MAP [game] [score] [minutes], connect A.B.C.D, disconnect, name.
 */
#ifndef TNP_ENGINE_NET_H
#define TNP_ENGINE_NET_H

#include <stdint.h>

#include "engine_level.h"
#include "input/inventory.h"

struct NetStatState;

void EngineNet_Init(void);              /* after EnginePlayers_Init */
void EngineNet_Shutdown(void);

/* argv[*i] is one of the options above: take it. 1 = taken, 0 = something else, -1 = it cannot be used. */
int  EngineNet_Option(int argc, char **argv, int *i);
/* After the engine is up, instead of spawning the level: 1 = the options ask for a network game, which begins. */
int  EngineNet_Begin(void);

/* 1 = it begins. An own game ends. `port` 0 = the usual one. */
int  EngineNet_Host(const char *mapName, const EngineNetRules *r, int port);
int  EngineNet_Join(const uint8_t ip[4], int port);
/* Out of it, whatever it was; the others are told. The menu comes up unless a game of one's own begins. */
void EngineNet_Stop(void);

int  EngineNet_Joined(void);            /* 1 = the game on the screen runs at another machine */
int  EngineNet_Active(void);            /* 1 = host or joined, or about to be */

/* ---- for the frame (engine_frame.c) ---------------------------------------- */

void EngineNet_Before(float dt);        /* first thing in a frame: what has arrived */
void EngineNet_NewLevel(void);          /* behind EngineLevel_Frame: the host tells the others of another level */
void EngineNet_After(float dt);         /* the world has run, or stands still: the host's states go out */
void EngineNet_ReadInput(void);         /* joined: what the player here does in this frame; not called = nothing */
void EngineNet_ClientFrame(float dt);   /* joined: instead of the simulation */

/* ---- for whoever wants to know or do something with the player's things while he plays elsewhere -------- */

const struct NetStatState *EngineNet_Stat(void);
int  EngineNet_View(float origin[3], float *yawDeg, float *pitchDeg, float *rollDeg);
void EngineNet_Answer(int level);       /* at an exit; -1 = stay */
void EngineNet_Key(InventoryKey key);
void EngineNet_Choose(int weapon, uint32_t kind, int use);

/* ---- what the simulation tells the host ------------------------------------- */

void EngineNet_Sound(int slot, int sound, int mode);    /* PcodePrimSoundFn's arguments */
void EngineNet_Born(int slot);

/* ---- games in the local network, for the menu ---------------------------------- */

typedef struct EngineNetGame {
    uint8_t ip[4];
    int     port, type, players, most;
    char    map[16], name[24];          /* the host's player */
    double  heard;                      /* PAL_Time_Seconds */
} EngineNetGame;
#define ENGINE_NET_GAMES 8
void EngineNet_Look(int on);            /* listen for them, or no more */
int  EngineNet_Games(const EngineNetGame **list);       /* heard of within the last five seconds */

#endif /* TNP_ENGINE_NET_H */
