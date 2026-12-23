/*
 * prims_player.h — host provider for the PLAYER prim family (prims_player.c):
 * player queries, messages to players, level exits, PDD pages, music and flics.
 *
 * The prims own argument decoding, player lookup and the entity-memory effects.
 * Everything with an audience (HUD, console, PDD, level loader, audio) is a
 * callback. Any callback may be NULL; the first dropped request of each kind is
 * logged, so a missing consumer is visible rather than silent.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_PCODE_PRIMS_PLAYER_H
#define TNP_PCODE_PRIMS_PLAYER_H

#include "../world/world_players.h"

struct World;

#define PRIMS_PLAYER_ALL (-1)     /* slot value meaning every client */

/* Text channels (the RL long of net message 0x2e; Hud_Effects_RouteText). */
#define PRIMS_TEXT_GAME 1         /* gamePrint*: centreprint + chat log */
#define PRIMS_TEXT_INFO 3         /* infoPrint*: centreprint only       */

typedef struct PcodePlayerProvider {
    void         *user;           /* first argument of every callback */
    struct World *world;          /* for World_PostMessage / World_DropQueue */
    WorldPlayers *players;        /* NULL: no entity is a player */

    /* Level clock in seconds (DAT_006bc64c), the clock given to
     * World_PlayerSpawned. NULL reads as 0, which makes setPower / unSetPower
     * refuse every player (they need clock > enterTime + 1). */
    float (*clock)(void *user);

    /* Message 0x2e. `text` is valid only during the call. */
    void (*text)(void *user, int slot, float time, int flags, int channel,
                 const char *text);

    void (*stuffCmd)(void *user, const char *cmds);     /* CON_StuffCmd, server */
    void (*sendLiteral)(void *user, const char *cmds);  /* 0x25: every client
                                                         * runs CON_StuffCmd   */
    /* Mirror of a string console variable write (gString1 / gString2). The prim
     * has already updated the calling VM's natural. */
    void (*setStringVar)(void *user, const char *name, const char *value);

    void (*score)(void *user, int slot, int netId, int score);    /* 0x2c */

    /* Message 0x2b: add page `file` to PDD section `func` (4 = area maps, 5 =
     * notes/data files) and make it that section's current page. */
    void (*download)(void *user, int func, int file);
    void (*openPdd)(void *user, int slot, int func);              /* 0x34 */

    void (*music)(void *user, int song);   /* id in TEXT\MUSIC.TXT */

    /* A random startspot as {x, y, z, yaw radians}: FUN_00497fb0 picks a random
     * spot not yet used, clearing the marks once all are. Return 0 if the map has
     * none. */
    int  (*startspot)(void *user, float out[4]);
    void (*gridLink)(void *user, int entity, int link);  /* 1 link, 0 unlink */

    /* The player's camera now follows `target`. When the player record has a
     * camera entity the prim has already moved it. */
    void (*cameraTarget)(void *user, int slot, int target);

    /* 1 when `mapName` can be played in the current rule_netgame mode. In single
     * player that is just "MAPS\<name>.VBM exists and is a version-10 VBM"
     * (FUN_004973b0 default flags 0xc0, FUN_00444780). */
    int  (*levelAvailable)(void *user, const char *mapName);

    /* Message 0x32: the player reached an exit offering `count` (1..5) levels
     * (World_LevelName numbers). Retail freezes the level (state 3), opens the
     * map PDD and waits for a choice; the choice becomes "WARPTO <name>". An
     * openPdd(slot, 4) call follows. */
    void (*offerLevels)(void *user, int slot, const int *levels, int count);

    /* Message 0x2f: leave for `mapName` with no choice (state 2). */
    void (*gotoLevel)(void *user, const char *mapName);
} PcodePlayerProvider;

/* Copies *p. NULL clears the provider. */
void PcodePrimsPlayer_SetProvider(const PcodePlayerProvider *p);

/* FUN_00416290: stuff the console commands of cut-scene `seq` (0..6) through
 * stuffCmd. Also the body of the `endingflics wsb <seq>` console command.
 * Returns the number of commands, 0 for an unknown sequence. */
int PcodePrimsPlayer_StuffFlicSequence(int seq);

/* Registers the family; names already registered are left alone. */
void PcodePrimsPlayer_Init(void);

#endif /* TNP_PCODE_PRIMS_PLAYER_H */
