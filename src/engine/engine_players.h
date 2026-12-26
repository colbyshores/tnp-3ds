/*
 * engine_players.h — the engine's player table and the host side of the PLAYER prims.
 *
 * Owns the WorldPlayers table, implements every PcodePlayerProvider callback
 * (pcode/prims_player.h) and keeps what those callbacks produce for the player at this
 * machine: the PDD page store, the camera target and the music. What they produce for the
 * others goes to EnginePlayersRemote.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in
 * engine_players.c.
 */
#ifndef TNP_ENGINE_PLAYERS_H
#define TNP_ENGINE_PLAYERS_H

#include <stddef.h>
#include <stdint.h>

#include "world/world_players.h"

/* Register the player prims, reset the table and install the provider. Call after the
 * world, the script object, the console and the resource layer are up. Idempotent. */
void EnginePlayers_Init(void);
void EnginePlayers_Shutdown(void);

/* ---- several players (docs/MULTIPLAYER.md) -------------------------------- */

#define ENGINE_PLAYERS_MAX 8              /* PORT DECISION: retail has room for 33 */

struct World;
struct Entity;

/* What a player's machine says he does. The host makes the scripts' p_Cmd* of it, with the speeds and rules
 * of its own (0x43d520). */
typedef struct EngineCommand {
    float    forward, side, vertical;     /* -1..1, held until the next command */
    float    turn;                        /* radians, a positive one adds to the yaw; added up until it is used. The
                                           * scripts let a turn begin slowly (TurnAccelerate) */
    float    angle;                       /* the yaw itself instead, held (p_CmdPlayerAngle, retail's record +0x40); 0 = none:
                                           * who faces 0 says 2 pi */
    unsigned flags;                       /* INPUT_CMD_*, held */
    unsigned camera;                      /* INPUT_CAMERA_*; what is no LOOK is used once */
    int      impulse;                     /* used once, 0 = none */
    int      aim;                         /* InputAim, used once */
} EngineCommand;

/* The place in the table of the player at this machine: his are the view, the HUD, the sounds, the input. */
int  EnginePlayers_Local(void);
void EnginePlayers_SetLocal(int player);
/* 1 = somebody else plays too. */
int  EnginePlayers_Others(void);

/* Somebody joins the running level: a record, a start spot, an actor and a camera. The netgame's rules decide (team,
 * how many). Between frames only, never from a script. Returns his place, or -1 and the reason in *why (may be NULL).
 * He is in the game at once; EnginePlayers_SetReady(player, 0) hides and freezes him until his machine has
 * loaded the level (0x44d790, 0x47d390). */
int  EnginePlayers_Join(const char *name, int team, int handicap, const char **why);
void EnginePlayers_SetReady(int player, int ready);
/* He goes, with his actor, his things and his camera (0x44d8c0). */
void EnginePlayers_Leave(int player);
void EnginePlayers_LeaveAll(void);        /* all but the one at this machine */

void EnginePlayers_SetCommand(int player, const EngineCommand *c);
unsigned EnginePlayers_TakeCameraBits(int player);
/* A command as the scripts' p_Cmd* variables, for whoever runs a player's scripts himself (engine_net.c on a joining
 * machine): into the world, for the player with this actor. speeds: the host's in_ForwardSpeed, in_SideSpeed,
 * in_SpeedModifier, in_VerticalSpeed. */
void EnginePlayers_LoadCommand(struct World *w, const EngineCommand *c, const struct Entity *actor, const float speeds[4]);
/* The keys only know "next one": so on until `kind` (a bit of NetStatState's masks) is in hand. 0 = he does not have
 * it, 1 = it was there already. */
int  EnginePlayers_Choose(int actorSlot, int weapon, uint32_t kind);
int  EnginePlayers_Handicap(int player);
void EnginePlayers_Think(struct World *w);        /* World.playersThink */

/* A level begins: actors for everybody but the player at this machine, who has his already. */
void EnginePlayers_SpawnOthers(void);
/* The actor of `player` is in `entitySlot`. */
void EnginePlayers_OnSpawned(int player, int entitySlot);

/* What the scripts do for players at other machines. player: his place in the table, PRIMS_PLAYER_ALL = all of them.
 * Any member may be NULL. Called while scripts run: only take note. */
typedef struct EnginePlayersRemote {
    void *user;
    void (*text)(void *user, int player, float time, int flags, int channel, const char *text);
    void (*literal)(void *user, const char *commands);              /* for everybody's console */
    void (*score)(void *user, int player, int score);               /* to everybody */
    void (*download)(void *user, int section, int page);            /* a PDD page, to everybody */
    void (*openPdd)(void *user, int player, int section);
    void (*music)(void *user, int song);
    void (*offerLevels)(void *user, int player, const int *levels, int count);   /* EngineLevel_Answer */
    void (*gameOver)(void *user);
} EnginePlayersRemote;
void EnginePlayers_SetRemote(const EnginePlayersRemote *r);          /* NULL = nobody */
void EnginePlayers_TellGameOver(void);
/* Words of the engine's own for everybody (0x478b70). */
void EnginePlayers_Tell(float time, int flags, int channel, const char *text);
void EnginePlayers_TellOne(int player, float time, int flags, int channel, const char *text);

/* The level's entities are about to be replaced: forget entity slots, zero scores. */
void EnginePlayers_OnLevelReset(void);

/* The local player's actor exists in `entitySlot`. Joins the player on first use. */
void EnginePlayers_OnPlayerSpawned(int entitySlot);

/* Once per rendered frame: centreprint countdown (0x4211f0) and the music cvars. `dt`
 * is the frame time; it is clamped to retail's [0.001, 0.1]. */
void EnginePlayers_Frame(float dt);

WorldPlayers *EnginePlayers_Table(void);

/* Actor the script pointed the camera at, or -1 to follow the player. */
int EnginePlayers_CameraTarget(void);

/* Can this map be played in the current rule_netgame mode? (0x4973b0 / 0x444780) */
int EnginePlayers_LevelAvailable(const char *mapName);
/* The i-th of the original's maps for this kind of game (1..6), NULL = no more. Reads no map. */
const char *EnginePlayers_Arena(int game, int i);

/* ---- PDD page store (retail 0x6e58a0 / 0x6e71e0, filled by 0x420ef0) ----- */

#define ENGINE_PDD_PAGES_MAX 200          /* PINNED */
#define ENGINE_PDD_MAPS      4            /* page = id of an area map picture     */
#define ENGINE_PDD_NOTES     5            /* page = id in TEXT\PDDLINK.TXT; its
                                           * list title is id + 100              */
typedef struct EnginePddSection {
    int count;
    int current;                          /* index into page[], the last one added */
    int page[ENGINE_PDD_PAGES_MAX];
    uint8_t seen[ENGINE_PDD_PAGES_MAX];   /* page was read (retail 0x6e7508) */
} EnginePddSection;

typedef struct EnginePdd {
    EnginePddSection maps, notes;
    int              openSection;         /* section to show, -1 = closed */
} EnginePdd;

/* As a new game starts: only the area map of San Antonio (0x41c1e0). */
void EnginePlayers_PddReset(void);

/* Live store. A UI may write `current` and close it by setting openSection = -1. */
EnginePdd *EnginePlayers_Pdd(void);

/* ---- music ---------------------------------------------------------------- */

/* Song number last requested by playMusic, 0 = none. A song number stands for a MIDI file
 * and a CD track (TEXT\MUSIC.TXT). As in retail (0x41b010) the first plays while
 * MIDI_ACTIVE is on and the second while CD_ACTIVE is, neither asking about the other. */
int EnginePlayers_Song(void);

/* Play a song from its start, as playMusic does; 0 = no music. */
void EnginePlayers_PlaySong(int song);

/* Hold both, or let them go on. A song asked for while a movie is up starts afterwards. */
void EnginePlayers_MusicPause(int on);

/* 1 when CD tracks were found: Music/TrackNN.ogg in one of Engine_MediaRoot's places. */
int EnginePlayers_CdPresent(void);

/* A saved game goes on: its camera target and its song (0 = leave the music alone). */
void EnginePlayers_Resume(int cameraTarget, int song);

#endif /* TNP_ENGINE_PLAYERS_H */
