/*
 * engine_level.h — leaving, restoring and restarting levels.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in
 * engine_level.c. The game state is retail's 0x6c1748.
 *
 * SAFE POINT. Console commands and script requests only record what is wanted. The map
 * and the actor pool are replaced in EngineLevel_Frame and nowhere else, so it must be
 * called once per frame outside any script run, before the simulation.
 */
#ifndef TNP_ENGINE_LEVEL_H
#define TNP_ENGINE_LEVEL_H

typedef enum EngineLevelState {
    ENGINE_LEVEL_RUNNING = 1,
    ENGINE_LEVEL_GOTO    = 2,    /* one destination, waiting for accept/cancel */
    ENGINE_LEVEL_CHOICE  = 3     /* up to five destinations to choose from     */
} EngineLevelState;

/* Register the console commands (WARPTO, map, reload, disconnect, endingflics, the
 * queue* family, con_off, midiunpause, savegame, loadgame, quicksave, quickload) and the rule cvars a single-player `map` sets.
 * Call after the console is up and before the first level is spawned. */
void EngineLevel_Init(void);
void EngineLevel_Shutdown(void);

/* Perform a pending level change and per-frame upkeep (calls EnginePlayers_Frame). */
void EngineLevel_Frame(void);

EngineLevelState EngineLevel_State(void);

/* 1 while the level clock and the actors must stand still. */
int EngineLevel_IsFrozen(void);

/* Script requests (prims transition and spawnLevel). */
void EngineLevel_OfferChoice(const int *levels, int count);
void EngineLevel_OfferGoto(const char *mapName);

/* Player's answer. They do nothing while the level is running. */
void EngineLevel_Accept(void);
void EngineLevel_Cancel(void);
void EngineLevel_Select(int delta);

/* The same three from one InputMenuAction (up/left, down/right, activate, back).
 * Returns 1 when the action was consumed, 0 while the level is running. */
int EngineLevel_MenuAction(int inputMenuAction);

/* Level number currently selected in a choice, or -1. */
int EngineLevel_Selected(void);

/* The levels on offer at an exit: how many (0 = no choice open), their numbers and the
 * index of the selected one. */
int EngineLevel_Choices(const int **levels, int *selected);

/* Start over on the first level at the next EngineLevel_Frame, as the menu does. */
void EngineLevel_NewGame(void);

/* Saved games (save/save.h). Both take effect at the next EngineLevel_Frame and tell the
 * player how it went; a game in progress survives a load that fails. */
void EngineLevel_Save(int slot, const char *description);
void EngineLevel_Load(int slot);

/* 1 while there is a game to return to or to save (0 after `disconnect` or an ending). */
int  EngineLevel_InGame(void);

/* The game is over; the menu comes up unless a recording is to be watched (`watch`). */
void EngineLevel_LeaveGame(int watch);

/* Load the bare map a recording is played on. The game in progress must be over. */
int  EngineLevel_LoadForDemo(const char *name);

/* Case-insensitive equality. */
int EngineLevel_SameName(const char *a, const char *b);

#endif /* TNP_ENGINE_LEVEL_H */
