/*
 * hud_lower.h - the second screen as Slade's PDD: the original's gauges along its upper edge, below them the live map or
 * a page to choose from, and four buttons, five in a game with others. Everything on it can be touched. 320 x 240, made of the game's own art.
 *
 * Provenance: original layout (PORT DECISION, the owner's: nothing covers the first screen); the art and the gauges are the
 * game's (hud_statbar.h).
 */
#ifndef TNP_HUD_LOWER_H
#define TNP_HUD_LOWER_H

#include <stdint.h>

#include "automap.h"
#include "hud_frames.h"
#include "world/world_players.h"

#define LOWER_W 320
#define LOWER_H 240
/* The place of the page: between the gauges and the lower pipe. */
#define LOWER_TOP    38
#define LOWER_BOTTOM 200
#define LOWER_BAR    212                  /* the buttons, down to the edge */

typedef enum { LOWER_MAP, LOWER_WEAPONS, LOWER_ITEMS, LOWER_DATA, LOWER_SCORES, LOWER_PAGES } LowerPage;

typedef struct {
    const NetStatState         *stat;     /* NULL = no player */
    const struct PcodeObject   *scripts;
    Hud_IconGlyphProvider       provide;
    void                       *user;
    const char                 *place;    /* the level's name */
    int                         first;    /* of the things carried, where the page begins (Lower_More) */
    int                         game;     /* rule_netgame: with others there is a fifth button, Scores */
    int                         left;     /* seconds to choose an exit, 0 = no hurry */
    int                         chat;     /* 1 = there are others to talk to: Map and Scores have a key for it */
} LowerInput;

/* The pipes around the page, and the buttons with `page` lit. */
void Lower_DrawCase(uint8_t *fb, const LowerInput *in, LowerPage page);
/* The gauges and, between them, what the game has to say; with nothing to say the place's name. */
void Lower_DrawGauges(uint8_t *fb, const LowerInput *in, int talking);
/* At an exit, over the gauges' middle: the places to go to by their whole names, which the game's own lines of 23 letters
 * cut off. */
void Lower_DrawChoice(uint8_t *fb, const LowerInput *in, const int *levels, int count, int chosen);
/* What the player carries, as large fields; the one in hand is lit. */
void Lower_DrawPage(uint8_t *fb, const LowerInput *in, LowerPage page);
/* Who has how many points. */
void Lower_DrawScores(uint8_t *fb, const LowerInput *in, const WorldPlayers *wp, int local);
/* The player on the map: an arrow at (x, y); angle 0 points to the right, a quarter of a turn up. */
void Lower_DrawArrow(uint8_t *fb, int x, int y, float angle);

/* Four keys in a row below the PDD's page, from row y; one without a name is not there. */
#define LOWER_KEYS 4
void Lower_DrawKeys(uint8_t *fb, const LowerInput *in, const char *const name[LOWER_KEYS], int y);
/* The map's own key, in its corner: nearer, farther. */
void Lower_DrawZoom(uint8_t *fb, int far);
/* To write to the others, in the corner opposite; nothing without them. */
void Lower_DrawChat(uint8_t *fb, const LowerInput *in);
/* In the PDD's letters, centred on x. */
void Lower_DrawText(uint8_t *fb, const LowerInput *in, const char *s, int x, int y);

/* What is under a finger. */
int  Lower_KeyAt(int x, int y, int row);                  /* 0..LOWER_KEYS - 1, or -1 */
int  Lower_ZoomAt(int x, int y);
int  Lower_ChatAt(const LowerInput *in, int x, int y);
int  Lower_ButtonAt(const LowerInput *in, int x, int y);  /* a LowerPage, or -1 */
int  Lower_FieldAt(const LowerInput *in, LowerPage page, int x, int y);        /* its place in the player's list, or -1 */
#define LOWER_MORE 1000                   /* the field that turns to the next ones, when not all have room */
int  Lower_More(const LowerInput *in, LowerPage page);    /* `first` of the page after this one, 0 again after the last */

#endif /* TNP_HUD_LOWER_H */
