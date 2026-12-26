/*
 * hud_pdd.h — the PDD: weapon, armour, item and enemy dossiers, area maps, downloaded
 * notes and the message log (retail cl_stat.c, sections 0..7 of the pddmid overlay).
 *
 * The renderer needs an index-8 buffer of any size and nothing else: the desktop build
 * puts the panel over the game view, a second screen can have it to itself.
 *
 *   int Hud_PddDraw(fb, w, h, h, &in);              fills a screen of its own
 *   int Hud_PddDraw(fb, w, h, h * 135 / 200, &in);  over a 320x200-shaped game view
 *
 * Retail lays the panel out on 320x135 (64 left, 198 middle, 58 right).
 *
 * PORT DECISIONS
 *   PD-PD1 Pictures are the first frame of their animation; retail plays it.
 *   PD-PD2 `sb_togglepdd` opens and closes it (retail's command; on P, input/bind.h says
 *          why), [ and ] change the section. Retail's letters (W A I E M L N T) are
 *          movement keys here. The section keys while closed do nothing.
 *   PD-PD3 The Talk section (0x420c30) is what the players say in a network game, else "Chat Not Available". Retail
 *          writes there with any key; here a line is begun first (engine_chat.h), since letters move the player.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_HUD_PDD_H
#define TNP_HUD_PDD_H

#include <stdint.h>

#include "engine_players.h"
#include "hud_frames.h"
#include "net/stat.h"

#define HUD_PDD_W 320
#define HUD_PDD_H 135               /* 0x87, the pddmid content height */
#define HUD_PDD_KEYS 48             /* its sheets have the keys below SPRITE_SHEET_EXTRA + this; who has more begins there */

enum { PDD_WEAPON, PDD_ARMOUR, PDD_ITEM, PDD_ENEMY, PDD_MAP, PDD_LINK, PDD_NOTES, PDD_TALK,
       PDD_SECTIONS };

typedef struct Hud_PddInput {
    EnginePdd               *pdd;           /* pages; openSection = section shown, -1 closed */
    const NetStatState      *stat;          /* NULL = no player */
    const struct PcodeObject *scripts;      /* Translate*ToPDDAnim services */
    Hud_IconGlyphProvider    provide;       /* sheets and pictures */
    void                    *user;
    const char              *level;         /* map being played, "" = none */
    const int               *choices;       /* level numbers offered at an exit */
    int                      choiceCount, choice;   /* index of the selected one */
    float                    time;          /* any running clock, for blinking */
    int                      chat;          /* 1 = there are others to talk to */
    const char              *writing;       /* the line that is being written for them, NULL = none */
} Hud_PddInput;

typedef enum Hud_PddKey {
    PDD_KEY_TOGGLE, PDD_KEY_PREV, PDD_KEY_NEXT, PDD_KEY_UP, PDD_KEY_DOWN, PDD_KEY_LEFT,
    PDD_KEY_RIGHT, PDD_KEY_ENTER, PDD_KEY_BACK
} Hud_PddKey;

/* Returns 1 when the key was used. While closed only PDD_KEY_TOGGLE is. */
int  Hud_PddInputKey(EnginePdd *pdd, const NetStatState *stat, Hud_PddKey key);

/* Draw the open section into rows [0, panelRows) of a w*h buffer; the rest of the buffer is
 * not touched. Returns pixels written, 0 when closed or the art is missing. */
int  Hud_PddDraw(uint8_t *fb, int w, int h, int panelRows, const Hud_PddInput *in);

/* Forget the selection and scroll positions (new game). Hud_PddFree also drops the
 * text tables. */
void Hud_PddReset(void);
void Hud_PddFree(void);

/* Text `id` of TEXT\PDD*.TXT table 2..7 (retail numbering, 0x480300), "" when absent. */
const char *Hud_PddText(int table, int id);

#endif /* TNP_HUD_PDD_H */
