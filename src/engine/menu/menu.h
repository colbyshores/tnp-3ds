/*
 * menu.h — menu/UI core (subsystem 12): state stack, navigation, and drawing.
 *
 * Authority: research/notes/analysis/menu-ui.md (menu tree, item counts,
 * callbacks) for the shape and research/notes/analysis/menu-values.md (record
 * byte dump + the MNU_Responder value handlers) for every slider/choice value
 * set. This slice covers the boot menu path the single-player game actually
 * needs:
 *
 *   Main: Single Player / Multiplayer / Save Game / Load Game / Options /
 *         Credits / Quit                         (0x4F1C30, retail order)
 *   Save Game / Load Game: slots 1..8 (0x4F5BE0, 0x4F7BB8), Load also the quicksave
 *   Credits: TEXT\CREDITS.TXT, scrolled with up/down
 *   Single Player: Recruit / Mercenary / Commando / Legionnaire / Back
 *   Multiplayer: Host Game / Join Game / Player Name / Back; in a network game Leave the Game / Back
 *     Host Game: Start and what is played (retail's Choose Game and Host Options, 0x4FDB40 and 0x4FFB18, on one screen)
 *     Join Game: the games found in the network, and an address to type (retail: Choose Session, 0x503AC8)
 *   Options: Controls / Audio / Video / Back
 *     Controls (0x507A78): Remap Controls / Joystick / X,Y JoySensitivity
 *                          / Mouse / X,Y MouseSensitivity / Back
 *     Audio    (0x50BA28): MIDI / MIDI Volume / CD / CD Volume / SFX /
 *                          SFX Volume / Back
 *     Video    (0x50DA00): Video Modes(parked) / GAMMA / BRIGHTNESS / CONTRAST /
 *                          Screen Size / Blit Overlays / Back
 *
 * The Options screen (menu-ui.md §2.5, record 0x505AA0) has exactly three
 * retail items — Controls, Audio, Video — all submenu pushes; Back on every
 * screen is this lane's navigation convention (retail pops the parent chain on
 * Escape). The Controls/Audio/Video submenu screens are implemented from the
 * pinned item names/order/cvar names/value sets of the shipped records. Each
 * item records its pinned item+0x80 text (see the pending-command contract
 * below) and its pinned value set (menu-values.md §3); the lane never calls the
 * console. Out of scope and parked as explicit no-op items where the entry item
 * is pinned: Video Modes / Choose
 * Mode (0x50F9D8, runtime-populated). Multiplayer's Dedicated Server/Choose
 * Protocol are likewise not implemented (not needed for the single-player path).
 *
 * The rendering uses the retail logo and menu fonts over black (retail: over the
 * game); without them it falls back to plain text in the caller's font.
 * Retail draws a type-2 slider as a proportional bar (FUN_00443050); this lane
 * has no bar renderer and prints the value with %.2f instead — a disclosed
 * substitution for the bar, not retail output (menu-values.md §6.2).
 *
 * Command-string seam: an item whose retail behaviour is a console command line
 * (menu-ui.md §4.2 "command string") records that line and the engine stuffs it
 * through Console_StuffCmd. This lane never calls the console directly. The
 * skill item's retail command string is "RULE_SKILL n" (menu-ui.md:250) and the
 * main-menu Quit item's is "QUIT" (§4.2); both are exposed via
 * Menu_PendingCommand() so the engine's START/QUIT transitions route the exact
 * retail string through the console (the skill's gameplay effect is a later
 * slice).
 *
 * Provenance: spec-derived (GPL v2 posture), from menu-ui.md and menu-values.md.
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

void Menu_Init(void);       /* reset state, seed values; loads the font best-effort */
void Menu_Shutdown(void);

/* What the menu has to ask the game. Any member may be NULL. */
typedef struct MenuHost {
    int         (*inGame)(void);                             /* something to save */
    int         (*slotText)(int slot, char *out, size_t cap); /* 1 = used; slot 1..9 */
    const char *(*levelTitle)(void);                         /* default description */
    float       (*value)(const char *cvar, float fallback);  /* read when a screen opens */
    /* Bindings, for Remap Controls. A `slot` is whatever number the keyboard side uses. */
    void        (*keysOf)(const char *command, char *out, size_t cap);
    const char *(*commandOn)(int slot);                      /* "" = free */
    void        (*rebind)(const char *command, int slot);
    void        (*rebindDefaults)(void);
    int         (*cdPresent)(void);                          /* CD tracks to play */
    int         (*padIsKeys)(void);                          /* no joystick to switch on */
    int         (*noChip)(void);                             /* the 3D card was asked for and is not there */
    int         (*chipOnly)(void);                           /* this machine's pictures are the chip's */
    int         (*hdPresent)(void);                          /* there is a pack of remade textures */
    /* Network games. */
    void        (*text)(const char *cvar, char *out, size_t cap);    /* a variable that holds words */
    int         (*netPlaying)(void);                         /* a game with others is on */
    int         (*netMap)(int game, int i, const char **name, const char **title);  /* the i-th map for it; 0 = no more */
    int         (*netGame)(int i, char *line, size_t cap, char *more, size_t moreCap);      /* the i-th found; 0 = no more */
    int         (*netWhere)(int i, char *out, size_t cap);   /* its address and port, as `connect` takes them */
    int         (*netUp)(void);                              /* 0 = there is no network */
    /* The machine's own keyboard: 1 = `text` is what was written, 0 = given up, -1 = it has none and the keys write. */
    int         (*keyboard)(const char *hint, char *text, size_t cap, int digits);
    int         (*wideScreen)(void);                         /* the screen can show 800 dots across */
} MenuHost;
void Menu_SetHost(const MenuHost *host);
void Menu_Refresh(void);     /* read the variables of the open screen again */

/* A screen that says something: how a network game is coming about (`waiting`: Cancel gives up, with `disconnect`), or
 * why there is none (OK leads back, to Join Game or, `host`, to Host Game). Lines are parted by \n. */
void Menu_Tell(const char *text, int waiting, int host);
/* 1 while the found games are on the screen: look for them. */
int  Menu_Looking(void);
/* Before each picture while the menu is open: the found games come and go. */
void Menu_Frame(void);
/* Another number: a row holds another game than before. What was touched on an older picture is not what is there. */
unsigned Menu_ListSerial(void);

int  Menu_ItemGreyed(int index);
/* Why a grey item is grey, "" when there is nothing to say. Shown under the list. */
const char *Menu_ItemNote(int index);

/* Remap Controls (0x509A50) waits for a key: hand it the next one pressed. A key that
 * already does something is asked about first; Menu_Asking() is 1 until
 * Menu_CaptureAnswer. Escape is Menu_CaptureCancel. */
int  Menu_Capturing(void);
int  Menu_Asking(void);
void Menu_CaptureKey(int slot);
void Menu_CaptureAnswer(int yes);
void Menu_CaptureCancel(void);

/* A Save row being written: Enter starts it, printable characters and backspace (8) go to
 * Menu_TypeChar, Enter commits (no text = the level's title), Escape gives up. */
int         Menu_Typing(void);
void        Menu_TypeChar(int c);
const char *Menu_EntryText(void);

void Menu_Open(void);
void Menu_Close(void);
int  Menu_IsOpen(void);

void Menu_Move(int delta);
void Menu_Activate(void);
void Menu_Back(void);
/* Retail adjusts a slider/choice/spin with the arrow pair decoded as keys 172
 * (decrement) and 174 (increment) — NOT with Enter, whose switch (MNU_Responder
 * at tnp_decompiled.c:55355) has cases 0/1/3/5 only and lets types 2/4/6 fall
 * through to a no-op (menu-values.md §0.2). This is that pair: delta < 0 is key
 * 172, delta > 0 is key 174, one step per call, retail's exact step/clamp rules
 * (menu-values.md §2). A type-2 slider steps by 0.05 inside its pinned
 * [lo, hi] and records "<cvar> <value>" as the pending command so the engine's
 * existing non-toggle branch writes it through the console; a type-4 choice
 * steps its index by 1 inside its pinned [lo, hi] and records nothing, because
 * retail's choice sink is the item callback (renderer globals), never a cvar
 * (menu-values.md §0.4). At a bound both are silent no-ops, as in retail. */
void Menu_Adjust(int delta);
MenuAction Menu_TakeAction(void);   /* pop the pending action */
/* The pinned item+0x80 text for the last activation or adjustment, or "" when
 * it carried none. Mirrors the retail item command field (menu-ui.md §2.3/§4.2),
 * which is OVERLOADED by item type:
 *   - type-0 action: a console command line — "RULE_SKILL n" for a skill
 *     (menu-ui.md:250), "QUIT" for Quit (§4.2). The engine stuffs this through
 *     Console_StuffCmd.
 *   - type-1 toggle: the cvar NAME the retail menu flips via CON_FindVariable +
 *     CON_SetVariableValue (§4.2) — "JOYSTICK", "MOUSE", "MIDI_ACTIVE",
 *     "CD_ACTIVE", "SND_ACTIVE". The engine flips it 0<->1.
 *   - type-2 slider, after Menu_Adjust: "<cvar> <value>" — the pinned cvar name
 *     plus the value retail would have written (menu-values.md §3.1). The engine
 *     may stuff it (Console_SetFloat is what the console does with it) or use
 *     Menu_PendingValue() and call Console_SetFloat itself.
 *   - type-2/4/6 on Enter, and type-4 after Menu_Adjust: nothing. Retail writes
 *     no cvar for a shipped choice; its sink is the item callback.
 * This lane never calls the console. Cleared by Menu_Init/Menu_Open and at the
 * start of every Menu_Move/Menu_Activate/Menu_Back/Menu_Adjust, so it always
 * reflects the most recent input event. */
const char *Menu_PendingCommand(void);
/* Item type of the pending text (menu-ui.md §2.4): 0 = command line, 1 =
 * toggle, 2 = slider write produced by Menu_Adjust. Only 1 needs special
 * routing; everything else is a console command line. */
int         Menu_PendingType(void);
/* When the pending text is a slider write, store the value to write in *value
 * and return 1; otherwise return 0 and leave *value alone. Same lifetime as the
 * pending text: valid until the next Menu_TakePendingCommand(). */
int         Menu_PendingValue(float *value);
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
int         Menu_OnMain(void);
/* For a touched screen: the item in row y of what Menu_Draw makes h rows high, or -1; and making it the selected one. */
int         Menu_ItemAt(int h, int y);
void        Menu_Select(int index);
int         Menu_OnVideoScreen(void);   /* 1 while Video is shown and has retail's items */
int         Menu_Skill(void);       /* 0..3 after a Single Player start */
const TextFont *Menu_Font(void);    /* loaded scifnt.sfd, or NULL */

/* Item type of an item on the current screen (menu-ui.md §2.4), or -1. */
int   Menu_ItemType(int index);
/* Pinned value set of an item on the current screen (menu-values.md §3): 1 and
 * lo/hi/step written for a pinned slider or choice, 0 when the item has no
 * pinned value set. step is 0.05 for every retail slider and 1 for a choice. */
int   Menu_ItemValueSet(int index, float *lo, float *hi, float *step);
/* The lane's current value for an item (retail default until adjusted or
 * synced), or 0.0f when the item has no pinned value set. */
float Menu_ItemValue(int index);
/* Push an authoritative value in from the owning subsystem — retail re-reads
 * the cvar (or, for Blit Overlays, the renderer globals, at 0x444820) instead
 * of keeping its own copy, and this lane cannot read cvars. Returns 0 when the
 * item has no pinned value set. */
int   Menu_SetItemValue(int index, float value);
/* The text retail shows for the current value: the choice label for a type-4
 * item that has one ("AUTO"/"ON"/"OFF" for Blit Overlays), the index for a
 * type-4 item retail draws as a bar (Screen Size), or "%.2f" for a slider (the
 * port's stand-in for retail's bar). Returns 1 when it wrote something. */
int   Menu_ItemValueText(int index, char *out, int outsz);

/* Draw over [0,w)x[0,h); returns the pixels written. A NULL font draws only
 * the backdrop. `ink` < 0 uses the glyph pixels. */
int  Menu_Draw(uint8_t *fb, int w, int h, const TextFont *font, int ink);

#ifdef __cplusplus
}
#endif

#endif /* TNP_MENU_H */
