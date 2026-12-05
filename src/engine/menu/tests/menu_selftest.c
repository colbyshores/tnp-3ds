/* menu_selftest.c — menu state machine + drawing with a synthetic font. */
#include "menu/menu.h"
#include "resource.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static void put32(uint8_t *p, int32_t v)
{
    p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);
}
static void put16(uint8_t *p, int v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}

int main(void)
{
    uint8_t  blob[4 + 4 * 4 + 4 * (8 + 4)];
    uint8_t  fb[64 * 64];
    TextFont f;
    int      i, off;

    /* four 2x2 glyphs 'A'..'D' */
    put32(blob, 4);
    for (i = 0; i < 4; i++) put32(blob + 4 + 4 * i, 20 + i * 12);
    for (i = 0; i < 4; i++) {
        off = 20 + i * 12;
        put16(blob + off, 2); put16(blob + off + 2, 2);
        put16(blob + off + 4, 0); put16(blob + off + 6, 0);
        blob[off+8]=1; blob[off+9]=0; blob[off+10]=0; blob[off+11]=1;
    }
    check(Text_FontFromSFD(blob, sizeof(blob), 'A', &f), "synthetic draw font");

    Menu_Init();
    check(!Menu_IsOpen(), "menu starts closed");

    Menu_Open();
    check(Menu_IsOpen() && Menu_ItemCount() == 4, "open main menu");
    check(Menu_PendingCommand()[0] == '\0', "pending command cleared on open");
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0, "main title");
    check(Menu_Selected() == 0 && strcmp(Menu_ItemName(0), "Single Player") == 0,
          "first item + selection");

    Menu_Move(1);
    check(Menu_Selected() == 1, "move down");
    Menu_Move(-1); Menu_Move(-1);
    check(Menu_Selected() == 3, "move wraps");
    Menu_Activate();
    check(!Menu_IsOpen() && Menu_TakeAction() == MENU_ACT_QUIT,
          "Quit activates and closes");
    check(strcmp(Menu_PendingCommand(), "QUIT") == 0,
          "Quit exposes the retail QUIT command string");

    Menu_Open();
    Menu_Activate();                       /* Single Player */
    check(Menu_ItemCount() == 5 && strcmp(Menu_Title(), "SINGLE PLAYER") == 0,
          "single-player skill screen");
    Menu_Move(2);
    Menu_Activate();                       /* Commando */
    check(!Menu_IsOpen() && Menu_TakeAction() == MENU_ACT_START && Menu_Skill() == 2,
          "skill selection closes the menu and records the skill");
    check(strcmp(Menu_PendingCommand(), "RULE_SKILL 2") == 0,
          "skill exposes the retail RULE_SKILL command string");
    check(Menu_TakeAction() == MENU_ACT_NONE, "action is consumed once");

    Menu_Open();
    Menu_Move(1); Menu_Activate();         /* Multiplayer */
    check(Menu_ItemCount() == 3, "multiplayer screen");
    Menu_Activate();                       /* Host Game parked */
    check(Menu_IsOpen() && Menu_Selected() == 0, "host is parked");
    Menu_Move(2); Menu_Activate();         /* Back */
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0 && Menu_Selected() == 1,
          "Back returns to the parent item");

    Menu_Open();
    Menu_Move(2); Menu_Activate();         /* Options */
    check(Menu_ItemCount() == 4, "options screen has Controls/Audio/Video/Back");
    check(strcmp(Menu_ItemName(0), "Controls") == 0 &&
          strcmp(Menu_ItemName(1), "Audio") == 0 &&
          strcmp(Menu_ItemName(2), "Video") == 0 &&
          strcmp(Menu_ItemName(3), "Back") == 0,
          "options items match the retail order (menu-ui.md 2.5)");
    check(strcmp(Menu_Title(), "OPTIONS") == 0, "options title");

    /* Options -> Controls submenu (menu-ui.md 2.5, 0x507A78): 7 retail items +
     * this lane's Back. Each cvar item records its pinned cvar name; Remap
     * Controls (item 7) is a parked no-op (out of scope, entry item pinned). */
    Menu_Activate();                       /* Controls */
    check(Menu_IsOpen() && strcmp(Menu_Title(), "CONTROLS") == 0 &&
          Menu_ItemCount() == 8, "controls submenu opens (7 items + Back)");
    check(strcmp(Menu_ItemName(0), "Joystick") == 0 &&
          strcmp(Menu_ItemName(6), "Remap Controls") == 0 &&
          strcmp(Menu_ItemName(7), "Back") == 0,
          "controls item names/order (menu-ui.md 2.5)");
    memset(fb, 0x7f, sizeof(fb));
    check(Menu_Draw(fb, 64, 64, &f, 9) > 0, "controls submenu draws (data-driven)");
    Menu_Activate();                       /* Joystick -> JOYSTICK */
    check(strcmp(Menu_PendingCommand(), "JOYSTICK") == 0 && Menu_IsOpen() &&
          Menu_Selected() == 0, "Joystick records its pinned cvar, stays open");
    check(strcmp(Menu_TakePendingCommand(), "JOYSTICK") == 0 &&
          Menu_PendingCommand()[0] == '\0', "TakePendingCommand consumes once");
    Menu_Move(1); Menu_Activate();         /* X Sensitivity -> JoySensitivityX */
    check(strcmp(Menu_PendingCommand(), "JoySensitivityX") == 0,
          "Joy X sensitivity records JoySensitivityX");
    Menu_Move(2); Menu_Activate();         /* Mouse -> MOUSE */
    check(strcmp(Menu_PendingCommand(), "MOUSE") == 0, "Mouse records MOUSE");
    Menu_Move(3); Menu_Activate();         /* Remap Controls (parked) */
    check(Menu_IsOpen() && Menu_PendingCommand()[0] == '\0',
          "Remap Controls is a parked no-op (invents no command)");
    Menu_Back();                           /* Escape from Controls */
    check(strcmp(Menu_Title(), "OPTIONS") == 0 && Menu_Selected() == 0,
          "controls back returns to the Controls item");

    /* Audio submenu (0x50BA28): 6 retail items + Back, each a pinned cvar. */
    Menu_Open();
    Menu_Move(2); Menu_Activate();         /* Options */
    Menu_Move(1); Menu_Activate();         /* Audio */
    check(Menu_IsOpen() && strcmp(Menu_Title(), "AUDIO") == 0 &&
          Menu_ItemCount() == 7, "audio submenu opens (6 items + Back)");
    check(strcmp(Menu_ItemName(0), "MIDI") == 0 &&
          strcmp(Menu_ItemName(1), "MIDI Volume") == 0 &&
          strcmp(Menu_ItemName(5), "SFX Volume") == 0,
          "audio item names/order (menu-ui.md 2.5)");
    Menu_Activate();                       /* MIDI -> MIDI_ACTIVE */
    check(strcmp(Menu_PendingCommand(), "MIDI_ACTIVE") == 0,
          "MIDI records MIDI_ACTIVE");
    Menu_Move(1); Menu_Activate();         /* MIDI Volume -> MIDI_VOLUME */
    check(strcmp(Menu_PendingCommand(), "MIDI_VOLUME") == 0,
          "MIDI Volume records MIDI_VOLUME");
    Menu_Move(2); Menu_Activate();         /* CD Volume -> CD_VOLUME */
    check(strcmp(Menu_PendingCommand(), "CD_VOLUME") == 0,
          "CD Volume records CD_VOLUME");
    Menu_Back();
    check(strcmp(Menu_Title(), "OPTIONS") == 0 && Menu_Selected() == 1,
          "audio back returns to the Audio item");

    /* Video submenu (0x50DA00): the note pins 4 of the 6 items; the 2 unnamed
     * items (incl. the Choose Mode entry) are omitted, not invented. */
    Menu_Open();
    Menu_Move(2); Menu_Activate();         /* Options */
    Menu_Move(2); Menu_Activate();         /* Video */
    check(Menu_IsOpen() && strcmp(Menu_Title(), "VIDEO") == 0 &&
          Menu_ItemCount() == 5, "video submenu opens (4 pinned items + Back)");
    check(strcmp(Menu_ItemName(0), "GAMMA") == 0 &&
          strcmp(Menu_ItemName(3), "Blit Overlays") == 0,
          "video item names/order (menu-ui.md 2.5)");
    Menu_Activate();                       /* GAMMA -> GAMMA */
    check(strcmp(Menu_PendingCommand(), "GAMMA") == 0,
          "GAMMA records its pinned cvar");
    Menu_Move(3); Menu_Activate();         /* Blit Overlays (choice, cvar unpinned) */
    check(Menu_IsOpen() && Menu_PendingCommand()[0] == '\0',
          "Blit Overlays is a disclosed no-op (cvar name unpinned)");
    Menu_Back();
    check(strcmp(Menu_Title(), "OPTIONS") == 0 && Menu_Selected() == 2,
          "video back returns to the Video item");

    Menu_Back();                           /* Escape from Options */
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0 && Menu_Selected() == 2,
          "options back returns to the Options item");
    Menu_Back();
    check(!Menu_IsOpen(), "back from main closes the menu");

    /* item types / overloaded pending text (menu-ui.md §2.4) */
    Menu_Open();
    Menu_Move(2); Menu_Activate();            /* Options */
    Menu_Move(1); Menu_Activate();            /* Audio */
    Menu_Move(0); Menu_Activate();            /* MIDI toggle */
    check(strcmp(Menu_PendingCommand(), "MIDI_ACTIVE") == 0 &&
          Menu_PendingType() == 1, "MIDI is a type-1 toggle with its cvar name");
    Menu_TakePendingCommand();
    Menu_Move(1); Menu_Activate();            /* MIDI Volume slider */
    check(strcmp(Menu_PendingCommand(), "MIDI_VOLUME") == 0 &&
          Menu_PendingType() == 2, "MIDI Volume is a type-2 slider");
    Menu_TakePendingCommand();
    Menu_Back(); Menu_Back();                 /* back to Main (Options selected) */
    Menu_Activate();                          /* Main -> Options */
    Menu_Move(2); Menu_Activate();            /* Video */
    Menu_Move(0); Menu_Activate();            /* GAMMA slider */
    check(strcmp(Menu_PendingCommand(), "GAMMA") == 0 &&
          Menu_PendingType() == 2, "GAMMA is a type-2 slider");
    Menu_TakePendingCommand();
    Menu_Move(3); Menu_Activate();            /* Blit Overlays choice */
    check(Menu_PendingType() == 4, "Blit Overlays is a type-4 choice");
    Menu_Back(); Menu_Back();                 /* Video -> Options -> Main */
    Menu_Activate();                          /* Main -> Options */
    Menu_Move(0); Menu_Activate();            /* Controls */
    Menu_Move(0); Menu_Activate();            /* Joystick toggle */
    check(strcmp(Menu_PendingCommand(), "JOYSTICK") == 0 &&
          Menu_PendingType() == 1, "Joystick is a type-1 toggle");
    Menu_TakePendingCommand();
    Menu_Back(); Menu_Back();
    Menu_Close();

    /* drawing */
    memset(fb, 0x7f, sizeof(fb));
    check(Menu_Draw(fb, 64, 64, &f, 9) > 0, "draw writes text");
    check(fb[0] == 0 && fb[63] == 0, "draw clears the backdrop");
    check(Menu_Draw(NULL, 64, 64, &f, 9) == 0, "NULL framebuffer is a no-op");

    Menu_Shutdown();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
