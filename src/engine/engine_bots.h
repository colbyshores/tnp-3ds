/*
 * engine_bots.h — players without a person: they run about and shoot at whoever they see. For testing several
 * players on one machine, and to have somebody to play against. They play through EnginePlayers_SetCommand
 * alone, as a player at another machine does.
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_BOTS_H
#define TNP_ENGINE_BOTS_H

/* So many are to be there: they join a running network game one by one, and leave when there are more. */
void EngineBots_Want(int count);

/* One of them leaves for good, for a person who wants to play; 0 = there is none. */
int  EngineBots_MakeRoom(void);

/* Whoever was at this place of the table has left (EnginePlayers_Leave): a person may come next, under any name. */
void EngineBots_Gone(int player);
void EngineBots_Reset(void);

/* Before each simulated frame. */
void EngineBots_Frame(float dt);

/* Before the game is held for whoever stands at an exit: a computer player stays, or everybody would wait for ever.
 * TurnAway: he looks for another way. */
void EngineBots_AtExit(void);
void EngineBots_TurnAway(int player);

/* What one would do in the place of this player, whoever he is: `--bot` at a joining machine. 0 = he has no actor. */
struct EngineCommand;
int  EngineBots_Command(int player, float dt, struct EngineCommand *out);

/* 1 = the player at this place of the table is one. */
int  EngineBots_Is(int player);

/* 0 = they only stand there. */
void EngineBots_Move(int on);

#endif /* TNP_ENGINE_BOTS_H */
