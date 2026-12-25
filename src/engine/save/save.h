/*
 * save.h — saved games on disk.
 *
 * Provenance: spec-derived (GPL v2 posture). Retail keeps a directory per slot
 * (0x472c30 writes, 0x473670 reads): one raw actor dump per visited level, the respawn
 * snapshot, and the script globals plus PDD lists. The same CONTENT is kept here.
 * See research/notes/formats/savegame.md.
 *
 * PORT DECISIONS
 *   PD-SV1 One file per slot in the port's own format. Retail's is 32-bit memory images
 *          (pointers, padding, fixed 240 KB per level) and is not read or written.
 *   PD-SV2 The file names the script object it was made with (a checksum of the whole
 *          object, tables included) and is refused
 *          with any other: code addresses and string ids have no meaning elsewhere.
 *   PD-SV3 Added to what retail keeps: world face flags/textures (engine_level PD-EL2),
 *          the random state, the camera actor, the song and the score, so that a loaded
 *          game goes on exactly as the saved one did.
 *
 * NOT SAVED, on purpose: script naturals. No shipped routine keeps state in one: they
 * write only message arguments, the per-frame p_Cmd* block and burninhell, which common_pre
 * sets on every level entry. The rules among them come from the console (rule[]).
 *
 * FORMAT, all little-endian. Header (SAVE_HEADER_BYTES): "TNPS", u16 version, u16 0,
 * u32 payload bytes, u32 payload CRC-32, u32 scripts CRC-32, description, level name,
 * f32 level clock, u32 CRC-32 of the header so far. Payload: see save.c.
 */
#ifndef TNP_ENGINE_SAVE_H
#define TNP_ENGINE_SAVE_H

#include <stddef.h>
#include <stdint.h>

#include "engine_players.h"
#include "entity/entity.h"
#include "world/world.h"
#include "world/world_level.h"
#include "world/world_players.h"

#define SAVE_VERSION      2         /* 2: all rules of a retail save */
#define SAVE_DESC_MAX     32        /* with the NUL */
#define SAVE_SLOT_FIRST   1         /* PINNED: 0x473c80 lists slots 1..8 */
#define SAVE_SLOT_LAST    8
#define SAVE_SLOT_QUICK   9         /* PINNED: 0x473d00 */
#define SAVE_LEVELS_MAX   (WORLD_LEVEL_COUNT + 8)
#define SAVE_RULES        11
#define SAVE_HEADER_BYTES (20 + SAVE_DESC_MAX + WORLD_LEVEL_NAME + 8)

/* One level as it was left. */
typedef struct SaveLevel {
    char           name[WORLD_LEVEL_NAME];
    float          time;
    Entity         slots[ENTITY_MAX_SLOTS];
    uint32_t       cursor, liveCount;
    WorldMsg       msgs[WORLD_MSG_MAX];
    WorldCoroutine procs[WORLD_COROUTINE_MAX];
    uint32_t       faceCount;       /* faces kept, 0 = none */
    uint32_t      *faceFlags;
    uint16_t      *faceTexture;
} SaveLevel;

/* What `reload` goes back to. */
typedef struct SaveRespawn {
    SaveLevel *level;               /* NULL = none taken */
    char       from[WORLD_LEVEL_NAME];
    int        player;              /* its slot in level->slots, -1 none */
    PcodeValue globals[PC_GLOBALS_MAX];
    EnginePdd  pdd;
} SaveRespawn;

typedef struct SaveGame {
    char        description[SAVE_DESC_MAX];
    char        from[WORLD_LEVEL_NAME];
    SaveLevel  *current;            /* the level being played */
    SaveLevel  *levels[SAVE_LEVELS_MAX];    /* the others visited, NULL = unused */
    SaveRespawn respawn;
    PcodeValue  globals[PC_GLOBALS_MAX];
    EnginePdd   pdd;
    float       rule[SAVE_RULES];   /* Save_RuleName() */
    int         player, camera;     /* slots in current->slots, -1 none */
    int         cameraTarget, song;
    uint32_t    powers, playerFlags, randSeed;
    float       enterTime;
    int         score;
} SaveGame;

typedef struct SaveInfo {
    char  description[SAVE_DESC_MAX];
    char  level[WORLD_LEVEL_NAME];
    float time;
} SaveInfo;

typedef enum SaveResult {
    SAVE_OK = 0,
    SAVE_NOT_FOUND,
    SAVE_IO,                        /* could not be written or read */
    SAVE_CORRUPT,                   /* truncated, altered or not a save */
    SAVE_WRONG_VERSION,             /* other format version or other scripts */
    SAVE_NO_MEMORY
} SaveResult;

const char *Save_ResultText(SaveResult r);
const char *Save_RuleName(int i);   /* console variable of rule[i] */

void Save_LevelFree(SaveLevel *s);  /* NULL is fine */
void Save_GameFree(SaveGame *g);    /* and everything it owns */

/* Write a slot. The previous file is replaced only once the new one is complete. */
SaveResult Save_Write(int slot, const SaveGame *g, const PcodeObject *scripts);

/* Read and fully validate a slot. *out is NULL unless SAVE_OK. Entity pointers inside
 * suspended processes are bound to `pool`. */
SaveResult Save_Read(int slot, const PcodeObject *scripts, EntityPool *pool, SaveGame **out);

/* Description of a slot from its header alone. 1 = there is a usable save. */
int  Save_Describe(int slot, SaveInfo *out);

/* The parser behind Save_Read, on a file image in memory. */
SaveResult Save_Parse(const void *file, size_t size, const PcodeObject *scripts,
                      EntityPool *pool, SaveGame **out);

uint32_t Save_Crc32(uint32_t crc, const void *data, size_t n);   /* start with 0 */

/* File name of a slot, in the player's folder (config/userdef.h), relative to the PAL's data directory. */
void Save_Path(int slot, char out[32]);
/* Saved games of earlier versions, beside the folder, go into it; one that is there already stays. */
void Save_MoveOld(void);

#endif /* TNP_ENGINE_SAVE_H */
