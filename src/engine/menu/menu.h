/*
 * menu.h — menu/UI core (subsystem 12): state stack, navigation, and drawing.
 *
 * Authority: research/notes/analysis/menu-ui.md (menu tree, item counts,
 * callbacks) for the shape; this first slice covers the boot menu path the
 * single-player game actually needs:
 *
 *   Main: Single Player / Multiplayer / Options / Quit
 *   Single Player: Recruit / Mercenary / Commando / Legionnaire / Back
 *   Multiplayer: Host Game / Join Game / Back        (parked: netcode)
 *   Options: Back                                    (parked)
 *
 * The retail menu is a larger tree (host/join options, player name, team,
 * handicap, keys); those screens are added as their subsystems land. The
 * rendering is text over a solid palette index using the text lane's
 * scifnt.sfd font, not the retail background art (documented port choice).
 * A skill selection's retail command string is "RULE_SKILL n" (menu-ui.md:250);
 * the engine's START transition stuffs it through the console and un-gates the
 * world tick (the skill's gameplay effect is a later slice).
 */
#ifndef TNP_MENU_H
#define TNP_MENU_H

#include "text/text.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MENU_ACT_NONE = 0,
    MENU_ACT_START,
    MENU_ACT_QUIT
} MenuAction;

void Menu_Init(void);       /* reset state; loads the menu font best-effort */
void Menu_Shutdown(void);

void Menu_Open(void);
void Menu_Close(void);
int  Menu_IsOpen(void);

void Menu_Move(int delta);
void Menu_Activate(void);
void Menu_Back(void);
MenuAction Menu_TakeAction(void);   /* pop the pending action */

const char *Menu_Title(void);
int         Menu_ItemCount(void);
const char *Menu_ItemName(int index);
int         Menu_Selected(void);
int         Menu_Skill(void);       /* 0..3 after a Single Player start */
const TextFont *Menu_Font(void);    /* loaded scifnt.sfd, or NULL */

/* Draw over [0,w)x[0,h); returns the pixels written. A NULL font draws only
 * the backdrop. `ink` < 0 uses the glyph pixels. */
int  Menu_Draw(uint8_t *fb, int w, int h, const TextFont *font, int ink);

#ifdef __cplusplus
}
#endif

#endif /* TNP_MENU_H */
