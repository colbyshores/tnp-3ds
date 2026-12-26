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
 * Console: host MAP [game] [score] [minutes] [computer players], connect A.B.C.D [port], disconnect, name; say, sayteam (engine_chat.h).
 * Kept in the settings: name, net_address (the last one), and what Host Game was set to: host_game, host_map, host_score,
 * host_minutes, host_bots.
 */
#ifndef TNP_ENGINE_NET_H
#define TNP_ENGINE_NET_H

#include <stddef.h>
#include <stdint.h>

#include "engine_level.h"
#include "input/inventory.h"

struct NetStatState;

void EngineNet_Variables(void);         /* those that are kept; before the settings are read */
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
int  EngineNet_RealTime(void);          /* 1 = that, or --local: a script plays at the clock's pace, too */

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

/* The player here says something: to everybody, or to his team. It becomes "Name: text" on every screen, at the host's word also on
 * this one. 1 = it is on its way, 0 = there is no game, nothing in it that can be said, or not so fast. engine_chat.h asks for it. */
#define ENGINE_NET_SAID 64              /* letters at most */
int  EngineNet_Say(const char *text, int team);
int  EngineNet_CanSay(void);            /* 1 = in a network game, with the level on the screen */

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
/* For the menu (MenuHost): the i-th of them in words, and as `connect` takes it. 0 = there is none. */
int  EngineNet_GameText(int i, char *line, size_t cap, char *more, size_t moreCap);
int  EngineNet_GameWhere(int i, char *out, size_t cap);
int  EngineNet_LookWorks(void);         /* 0 = it was tried, and there is no network to look in */
/* A connection that has not led into a game yet is given up; any other goes on. */
void EngineNet_Cancel(void);
/* The game that runs here goes on for one alone: the guests are told so, before the time it takes to load. */
void EngineNet_PlayAlone(void);

#endif /* TNP_ENGINE_NET_H */
