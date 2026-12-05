/*
 * menu.h — menu/UI core (subsystem 12): state stack, navigation, and drawing.
 *
 * Authority: research/notes/analysis/menu-ui.md (menu tree, item counts,
 * callbacks) for the shape; this slice covers the boot menu path the
 * single-player game actually needs:
 *
 *   Main: Single Player / Multiplayer / Options / Quit
 *   Single Player: Recruit / Mercenary / Commando / Legionnaire / Back
 *   Multiplayer: Host Game / Join Game / Back        (parked: netcode)
 *   Options: Controls / Audio / Video / Back
 *     Controls (0x507A78): Joystick / X,Y JoySensitivity / Mouse /
 *                          X,Y MouseSensitivity / Remap Controls(parked) / Back
 *     Audio    (0x50BA28): MIDI / MIDI Volume / CD / CD Volume / SFX /
 *                          SFX Volume / Back
 *     Video    (0x50DA00): GAMMA / BRIGHTNESS / CONTRAST / Blit Overlays / Back
 *
 * The Options screen (menu-ui.md §2.5, record 0x505AA0) has exactly three
 * retail items — Controls, Audio, Video — all submenu pushes; Back on every
 * screen is this lane's navigation convention (retail pops the parent chain on
 * Escape). The Controls/Audio/Video submenu screens are implemented from the
 * pinned item names/order and cvar names; the sensitivity rows' display labels
 * are descriptive (their exact label strings are not pinned). Each item records
 * its pinned item+0x80 text (see the
 * pending-command contract below) on activation; the lane never calls the
 * console and never invents a toggle/slider/choice value (the note pins only
 * cvar names, not the value sets). Out of scope and parked as explicit no-op
 * items where the entry item is pinned: Remap Controls (0x509A50, 30 bind rows)
 * and Choose Mode (0x50F9D8, runtime-populated). Video's record has 6 items but
 * the note pins only 4 names; the 2 unnamed items are omitted, not invented.
 * Main's Save/Load/Credits and Multiplayer's Dedicated Server/Choose Protocol
 * are likewise not implemented (not pinned/needed for the single-player path).
 *
 * The rendering is text over a solid palette index using the text lane's
 * scifnt.sfd font, not the retail background art (documented port choice).
 *
 * Command-string seam: an item whose retail behaviour is a console command line
 * (menu-ui.md §4.2 "command string") records that line and the engine stuffs it
 * through Console_StuffCmd. This lane never calls the console directly. The
 * skill item's retail command string is "RULE_SKILL n" (menu-ui.md:250) and the
 * main-menu Quit item's is "QUIT" (menu-ui.md §4.2); both are exposed via
 * Menu_PendingCommand() so the engine's START/QUIT transitions route the exact
 * retail string through the console (the skill's gameplay effect is a later
 * slice).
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
/* The pinned item+0x80 text for the last activation, or "" when the last
 * activation carried none. Mirrors the retail item command field (menu-ui.md
 * §2.3/§4.2), which is OVERLOADED by item type:
 *   - type-0 action: a console command line — "RULE_SKILL n" for a skill
 *     (menu-ui.md:250), "QUIT" for Quit (§4.2). The engine stuffs this through
 *     Console_StuffCmd.
 *   - toggle / slider / choice (types 1/2/4, and type 6 on the same overloaded
 *     field): the cvar NAME the retail menu writes via CON_FindVariable +
 *     CON_SetVariableValue (§4.2) — e.g. "JOYSTICK", "MOUSE", "MIDI_VOLUME",
 *     "GAMMA". The engine flips a boolean toggle through the cvar-write path; a
 *     slider/choice/spin name is shown as a bare-name console query because its
 *     value set is unpinned. The lane records the pinned name only and never
 *     computes a value.
 * This lane never calls the console. Cleared by Menu_Init/Menu_Open and at the
 * start of every Menu_Move/Menu_Activate/Menu_Back, so it always reflects the
 * most recent input event. */
const char *Menu_PendingCommand(void);
/* Item type of the pending text (menu-ui.md §2.4): 0 = command line, 1 =
 * toggle, 2 = slider, 4 = choice, 6 = spin. The engine routes type 1 as a
 * boolean cvar flip; other cvar types are display-only until their value sets
 * are pinned. */
int         Menu_PendingType(void);
/* Consume the pending command: returns the same text as Menu_PendingCommand()
 * and clears it, so the engine stuffs each recorded command exactly once. The
 * returned pointer stays valid until the next Menu_TakePendingCommand() call.
 * Recommended engine pattern: after each menu input event call this and, if the
 * result is non-empty, route it per the type rules above. */
const char *Menu_TakePendingCommand(void);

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
