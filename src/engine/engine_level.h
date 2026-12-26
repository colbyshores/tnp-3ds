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
    ENGINE_LEVEL_CHOICE  = 3,    /* up to five destinations to choose from     */
    ENGINE_LEVEL_ENDED   = 4     /* a network game reached its limit: the scores are up */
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

/* A choice for one of several players: everybody waits for him. Who does not play at this machine answers with
 * EngineLevel_Answer: a level number that was offered, or -1 to stay. */
void EngineLevel_OfferTo(int player, const int *levels, int count);
void EngineLevel_Answer(int player, int level);
void EngineLevel_PlayerGone(int player);    /* he will not answer any more */

/* ---- network games: the rules, on the machine that runs the game ---------- */

typedef struct EngineNetRules {
    int   type;                 /* rule_netgame: 1 kill at will, 2 strike force, 3 assassin, 4 arsenal, 5 capture the
                                 * crystal, 6 stockpile */
    int   monsters, respawn;    /* "Zoners", "Respawning" of Host Options */
    int   teams, maxPlayers;
    int   skill;                /* 0..3, -1 = as it is */
    float scoreLimit, timeLimit;        /* minutes; 0 = none */
} EngineNetRules;

/* The usual rules of a type. */
void EngineLevel_NetDefaults(EngineNetRules *r, int type);
/* Start such a game at the next EngineLevel_Frame; who has joined stays. Returns 0 when the map has none of the type. */
int  EngineLevel_HostGame(const char *mapName, const EngineNetRules *r);
/* The type being played, 0 = the game for one. No pause then, no saved games, no `reload`. */
int  EngineLevel_NetGame(void);
/* After each simulated frame: score and time limit (0x47d750). */
void EngineLevel_Rules(void);

const EngineNetRules *EngineLevel_NetRules(void);       /* of the game being played */
double EngineLevel_EndedAt(void);           /* Engine_TotalTime when ENGINE_LEVEL_ENDED began */
/* Seconds that are left to choose an exit while others wait, 0 = there is no hurry. Then he stays where he is. */
int  EngineLevel_ChoiceLeft(void);
/* 1 while the one who plays here has to say whether, or where to, they leave. */
int  EngineLevel_Choosing(void);
/* Seconds since they were asked. */
double EngineLevel_AskedFor(void);
/* Who is asked at an exit, and for which levels; -1 = nobody. */
int  EngineLevel_Asked(const int **levels, int *count);

/* ---- a game that runs at another machine (engine_net.c) ------------------- */

/* Its map, with no actors on it; a game of one's own is given up. 0 = it cannot be loaded. From then on answers at an
 * exit go to EngineNet_Answer, and `map` or a saved game leaves the network game. */
int  EngineLevel_Follow(const char *mapName, int type);
/* What the host's game is doing. `chooser` and the levels only with ENGINE_LEVEL_CHOICE. */
void EngineLevel_FollowState(EngineLevelState state, int chooser, const int *levels, int count);
/* It is over here: no game, as after `disconnect`. */
void EngineLevel_FollowNoMore(void);

/* An actor goes with everything it carries (Actor_Destroy 0x402660). */
void EngineLevel_DestroyTree(int slot);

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
