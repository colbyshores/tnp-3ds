/*
 * engine_players.h — the engine's player table and the host side of the PLAYER prims.
 *
 * Owns the WorldPlayers table, implements every PcodePlayerProvider callback
 * (pcode/prims_player.h) and keeps what those callbacks produce for the player: the
 * PDD page store, the camera target and the music.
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
