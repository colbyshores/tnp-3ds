/*
 * world_players.h — the player table the pcode player prims iterate, and the
 * level-name table the exit prims index.
 *
 * Provenance: spec-derived (GPL v2 posture). Retail keeps 33 records of 0x130
 * bytes at 0x6d4c00. Only the members a player prim touches are modelled:
 *
 *   +0x00 allocated    P_ allocator FUN_0044dca0 (decomp 69070)
 *   +0x04 active       slot is in the game
 *   +0x10 netId        network id of the player
 *   +0x20 state        must be 0 for every script-visible lookup
 *   +0x24 enterTime    level clock when the player entered (power grace test)
 *   +0x34 team
 *   +0x3c score
 *   +0x44 name         24 bytes, up to the next member at +0x5c
 *   +0x8c powers       bit set, setPower / unSetPower
 *   +0x90 entity       retail holds a pointer, the port an entity INDEX (-1 none)
 *   +0x94 camera       likewise; the port's follow camera has no entity (-1)
 *   +0x9c flags        bit set, setPlayerFlags / unSetPlayerFlags
 *
 * (Many retail loops start at the address of `active`, so relative to that cursor
 * the same members read as +0 active, +0x1c state, +0x8c entity.)
 *
 * WHAT THE HOST CALLS
 *   level start  World_PlayersLevelReset, then per player World_PlayerJoin (once
 *                per session) and World_PlayerSpawned (entity slot, level clock).
 *   respawn      World_PlayerSpawned again only if the entity slot changed.
 *   death        nothing: retail leaves the record alone and the lookups that care
 *                read health from the entity.
 *   entity freed World_PlayerEntityGone.
 *   quit         World_PlayerLeave.
 */
#ifndef TNP_WORLD_PLAYERS_H
#define TNP_WORLD_PLAYERS_H

#include <stdint.h>

#define WORLD_PLAYERS_MAX      33   /* PINNED: every retail loop runs 0x21 slots  */
#define WORLD_PLAYER_NAME_CAP  24   /* bytes including the NUL                    */
#define WORLD_TEAMS_MAX         4   /* PINNED: PLAYERINFO writes 4 team records   */
#define WORLD_LEVEL_COUNT      21   /* PINNED: table 0x518410, stride 0x44        */

typedef struct WorldPlayer {
    int      allocated;
    int      active;
    int      netId;
    int      state;
    float    enterTime;
    int      team;
    int      score;
    char     name[WORLD_PLAYER_NAME_CAP];
    uint32_t powers;
    int      entity;                 /* entity slot, -1 = none */
    int      cameraEntity;           /* entity slot, -1 = none */
    uint32_t flags;
} WorldPlayer;

typedef struct WorldTeam {           /* retail 0x3c-byte records at 0x6d4ac0 */
    int color;                       /* +0x00, one byte in retail */
    int score;                       /* +0x38 */
} WorldTeam;

typedef struct WorldPlayers {
    WorldPlayer p[WORLD_PLAYERS_MAX];
    WorldTeam   team[WORLD_TEAMS_MAX];
    int         teamplay;            /* DAT_006c1760 */
} WorldPlayers;

/* Empty every slot. */
void World_PlayersInit(WorldPlayers *wp);

/* Level start (FUN_00479460, decomp 106407-106466): forget every player's entity and
 * camera and zero the player and team scores. Identity, team, powers and flags are
 * kept. (Retail also sets the team colours 0xf8 0xee 0x8f 0xfe in a team game.) */
void World_PlayersLevelReset(WorldPlayers *wp);

/* Take the first free slot, as FUN_0044dca0 does: score 0. The port also marks it
 * active with state 0. Returns the slot, or -1 when the table is full. */
int World_PlayerJoin(WorldPlayers *wp, int netId, const char *name, int team);

/* Attach the player's entity slot and stamp enterTime. Returns 0, or -1 for a
 * slot that is not allocated. */
int World_PlayerSpawned(WorldPlayers *wp, int slot, int entity, float levelClock);

/* Detach a destroyed entity from whichever record holds it (player or camera). */
void World_PlayerEntityGone(WorldPlayers *wp, int entity);

/* Free the slot. */
void World_PlayerLeave(WorldPlayers *wp, int slot);

/* The lookup the prims share (e.g. FUN_0044db70): first slot that is active, has
 * state 0 and owns `entity`. -1 when none, or when entity < 0. */
int World_PlayerForEntity(const WorldPlayers *wp, int entity);

/* Map name ("PRISON") / display title of a level number the scripts pass to
 * validLevel, spawnLevel and transition. NULL out of range. Level 0 is "". */
const char *World_LevelName(int level);
const char *World_LevelTitle(int level);

/* Reverse lookup, case-insensitive; -1 when the map is not in the table. */
int World_LevelForName(const char *mapName);

#endif /* TNP_WORLD_PLAYERS_H */
