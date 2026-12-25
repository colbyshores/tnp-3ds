/*
 * hud_scores.h - the table of a network game: who has how many points. On the picture, or as a page of the second screen.
 *
 * Provenance: spec-derived (GPL v2 posture), decomp 0x4185e0: the order, what is drawn of the points in which game, and the
 * brackets around the player who sits here. PORT DECISION: a table with a heading instead of lines in the corner; no team
 * lines, because teams cannot be chosen yet.
 */
#ifndef TNP_HUD_SCORES_H
#define TNP_HUD_SCORES_H

#include <stddef.h>
#include <stdint.h>

#include "world/world_players.h"

#define HUD_SCORES_MOST 16

typedef struct {
    int  player;                          /* place in the table of players */
    int  points, more;                    /* `more`: the number retail puts in brackets */
    int  hasMore, here;
    char name[WORLD_PLAYER_NAME_CAP + 2];
} Hud_Score;

/* Everybody who plays, the best first; whoever came first stands first among equals. Returns how many. */
int  Hud_Scores_List(const WorldPlayers *wp, int game, int local, Hud_Score out[HUD_SCORES_MOST]);

/* "Kill at will" and so on, for rule_netgame 1..6; "" for anything else. */
const char *Hud_Scores_Game(int game);

/* A changed number means another table. */
uint32_t Hud_Scores_Signature(const WorldPlayers *wp, int game, int local);

struct TextFont;
/* Into the middle of a picture of w x h, with the lines of `font`; returns the pixels written. `heading`: the level. */
int  Hud_Scores_Draw(uint8_t *fb, int w, int h, const WorldPlayers *wp, int game, int local, const char *heading,
                     const struct TextFont *font);

/* ShowScore: 1 = the table is wanted on the picture during a game. */
void Hud_Scores_Show(int on);
int  Hud_Scores_Shown(void);

#endif /* TNP_HUD_SCORES_H */
