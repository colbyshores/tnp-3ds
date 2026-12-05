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
    Menu_Activate();                       /* Controls parked */
    check(Menu_IsOpen() && Menu_Selected() == 0, "Controls submenu is parked");
    Menu_Move(1); Menu_Activate();         /* Audio parked */
    check(Menu_IsOpen() && Menu_Selected() == 1, "Audio submenu is parked");
    Menu_Move(1); Menu_Activate();         /* Video parked */
    check(Menu_IsOpen() && Menu_Selected() == 2, "Video submenu is parked");
    check(Menu_PendingCommand()[0] == '\0', "parked submenu invents no command");
    Menu_Back();                           /* Escape from Options */
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0 && Menu_Selected() == 2,
          "options back returns to the Options item");
    Menu_Back();
    check(!Menu_IsOpen(), "back from main closes the menu");

    /* drawing */
    memset(fb, 0x7f, sizeof(fb));
    check(Menu_Draw(fb, 64, 64, &f, 9) > 0, "draw writes text");
    check(fb[0] == 0 && fb[63] == 0, "draw clears the backdrop");
    check(Menu_Draw(NULL, 64, 64, &f, 9) == 0, "NULL framebuffer is a no-op");

    Menu_Shutdown();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
