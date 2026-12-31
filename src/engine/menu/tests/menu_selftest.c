/* menu_selftest.c — menu state machine, pinned value sets, and drawing with a
 * synthetic font. The value-set checks encode the shipped record bytes and the
 * MNU_Responder step/clamp rules (research/notes/analysis/menu-values.md §2-§3);
 * they fail if a bound, a step, a retail default or a choice label is changed.
 * Provenance: original. */
#include "menu/menu.h"
#include "resource.h"

#include <math.h>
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

static int nearly(float a, float b) { return fabsf(a - b) < 1e-4f; }

static void put32(uint8_t *p, int32_t v)
{
    p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);
}
static void put16(uint8_t *p, int v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}

static const char *value_text(int index)
{
    static char buf[32];
    buf[0] = '\0';
    (void)Menu_ItemValueText(index, buf, sizeof(buf));
    return buf;
}

static int g_ingame;
static int host_in_game(void) { return g_ingame; }
static const char *g_title = "Crown Plaza";
static const char *host_title(void) { return g_title; }
static float g_chip;                        /* what gpu_renderer says */
static int g_only;                          /* a machine that has only the chip */
static int host_only(void) { return g_only; }
static int g_none;                          /* no 3D card */
static int host_none(void) { return g_none; }
static float host_value(const char *cvar, float d)
{
    return strcmp(cvar, "MIDI_VOLUME") == 0 ? 0.1f : strcmp(cvar, "gpu_renderer") == 0 ? g_chip : d;
}
static int  g_reset;
static char g_bound[40];
static const char *host_on(int slot) { return slot == 9 ? "+jump" : ""; }
static void host_bind(const char *c, int slot) { snprintf(g_bound, sizeof g_bound, "%s %d", c, slot); }
static int  g_cd;
static int g_hd = 1;
static int host_hd(void) { return g_hd; }
static int  host_cd(void) { return g_cd; }
static void host_reset(void) { g_reset++; }
static const char *g_slot2 = "Bradley";
static int host_slot(int slot, char *out, size_t cap)
{
    if (slot != 2 && slot != 9)
        return 0;
    snprintf(out, cap, "%s", slot == 2 ? g_slot2 : "Quicksave");
    return 1;
}

static void type(const char *s) { while (*s) Menu_TypeChar(*s++); }

/* Is the note in the picture? The font has only h, i, j and k, and the line that is there otherwise has none of them.
 * (The look with the game's own font: settings_selftest.) */
static int g_wide = 1;
static int host_wide(void) { return g_wide; }
static int note_is_drawn(void)
{
    static uint8_t blob[4 + 4 * 4 + 4 * (8 + 4)], fb[320 * 200];
    TextFont       f;
    int            i, n = 0;

    put32(blob, 4);
    for (i = 0; i < 4; i++) {
        put32(blob + 4 + 4 * i, 20 + i * 12);
        put16(blob + 20 + i * 12, 2);
        put16(blob + 22 + i * 12, 2);
        memset(blob + 28 + i * 12, 1, 4);
    }
    check(Text_FontFromSFD(blob, sizeof blob, 'h', &f), "a font of four letters");
    (void)Menu_Draw(fb, 320, 200, &f, 9);
    for (i = 180 * 320; i < 200 * 320; i++)
        n += fb[i] != 0;
    return n > 0;
}

static void test_save_load(void)
{
    static const MenuHost host = { host_in_game, host_slot, host_title, host_value, NULL,
                                   host_on, host_bind, host_reset, host_cd, NULL, host_none, host_only, host_hd,
                                   .wideScreen = host_wide };

    Menu_SetHost(&host);
    g_ingame = 0;
    Menu_Open();
    check(strcmp(Menu_ItemName(2), "Save Game") == 0 && strcmp(Menu_ItemName(3), "Load Game") == 0 &&
          strcmp(Menu_ItemName(5), "Credits") == 0 && strcmp(Menu_ItemName(6), "Quit") == 0,
          "main menu in retail order");
    Menu_Move(2); Menu_Activate();
    check(Menu_ItemGreyed(2) && strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0,
          "no game: Save Game is grey and does nothing");
    g_ingame = 1;
    Menu_Activate();
    check(strcmp(Menu_Title(), "SAVE GAME") == 0 && Menu_ItemCount() == 8, "eight save slots");
    check(strcmp(Menu_ItemName(0), "Empty Slot") == 0 && strcmp(Menu_ItemName(1), "Bradley") == 0,
          "used and empty slots named");
    Menu_Activate();
    check(Menu_Typing() && strcmp(Menu_EntryText(), "") == 0, "an empty slot starts empty");
    type("wx"); Menu_TypeChar(8); type("s;\"1");
    check(strcmp(Menu_EntryText(), "ws1") == 0, "typing, backspace, no command characters");
    Menu_Move(1);
    check(Menu_Selected() == 0, "the row stays while typing");
    Menu_Activate();
    check(!Menu_IsOpen() && strcmp(Menu_TakePendingCommand(), "SAVEGAME 1 \"ws1\"") == 0,
          "save command");
    Menu_Open(); Menu_Move(2); Menu_Activate(); Menu_Activate(); Menu_Activate();
    check(strcmp(Menu_TakePendingCommand(), "SAVEGAME 1 \"Crown Plaza\"") == 0,
          "no text: the level's title (0x443550)");
    Menu_Open(); Menu_Move(2); Menu_Activate(); Menu_Move(1); Menu_Activate();
    check(strcmp(Menu_EntryText(), "Bradley") == 0, "a used slot offers its text");
    type("0123456789012345678901234567890123456789");
    check(strlen(Menu_EntryText()) == 31, "text is bounded");
    Menu_Back();
    check(!Menu_Typing() && strcmp(Menu_Title(), "SAVE GAME") == 0 && Menu_PendingCommand()[0] == 0,
          "Escape gives the text up");
    Menu_Back();
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0 && Menu_Selected() == 2, "back to main");

    /* Titles that did not come from the keyboard are filtered just the same. */
    g_slot2 = "x\";quit;\001";
    Menu_Activate(); Menu_Move(1); Menu_Activate(); Menu_Activate();
    check(strcmp(Menu_TakePendingCommand(), "SAVEGAME 2 \"xquit\"") == 0,
          "a slot's text cannot carry a command");
    g_slot2 = "%%team";
    Menu_Open(); Menu_Move(2); Menu_Activate(); Menu_Move(1); Menu_Activate(); Menu_Activate();
    check(strcmp(Menu_TakePendingCommand(), "SAVEGAME 2 \"%team\"") == 0, "nor name a variable");
    g_slot2 = "Bradley"; g_title = "a\";b";
    Menu_Open(); Menu_Move(2); Menu_Activate(); Menu_Activate(); Menu_Activate();
    check(strcmp(Menu_TakePendingCommand(), "SAVEGAME 1 \"ab\"") == 0, "nor can a level's title");
    Menu_Open(); Menu_Move(4); Menu_Activate(); Menu_Move(1); Menu_Activate();
    check(strcmp(Menu_Title(), "AUDIO") == 0 && nearly(Menu_ItemValue(1), 0.1f) &&
          nearly(Menu_ItemValue(3), 0.2f), "sliders show the live variables");
    Menu_Move(1); Menu_Adjust(1);
    check(strcmp(Menu_PendingCommand(), "MIDI_VOLUME 0.15") == 0, "and step from them");

    /* Remap Controls. */
    Menu_Open(); Menu_Move(4); Menu_Activate(); Menu_Activate(); Menu_Activate();
    check(strcmp(Menu_Title(), "REMAP CONTROLS") == 0 && strcmp(Menu_ItemName(1), "Forward") == 0 &&
          strcmp(Menu_ItemName(28), "Aim Down") == 0, "remap rows in retail order");
    Menu_Activate();
    check(g_reset == 1 && !Menu_Capturing(), "first row resets");
    Menu_Move(1); Menu_Activate();
    check(Menu_Capturing() && !Menu_Asking(), "a row waits for a key");
    Menu_Move(1);
    check(Menu_Selected() == 1, "and stays selected");
    Menu_CaptureKey(7);
    check(!Menu_Capturing() && strcmp(g_bound, "+forward 7") == 0, "a free key is taken at once");
    g_bound[0] = '\0';
    Menu_Activate(); Menu_CaptureKey(9);
    check(Menu_Asking() && g_bound[0] == '\0', "a used one is asked about");
    Menu_CaptureAnswer(0);
    check(!Menu_Capturing() && g_bound[0] == '\0', "no: nothing changes");
    Menu_Activate(); Menu_CaptureKey(9); Menu_CaptureAnswer(1);
    check(strcmp(g_bound, "+forward 9") == 0, "yes: it is taken over");
    Menu_Activate(); Menu_CaptureCancel();
    check(!Menu_Capturing() && strcmp(Menu_Title(), "REMAP CONTROLS") == 0, "Escape gives up");
    Menu_Move(28); Menu_Activate();
    check(!Menu_ItemGreyed(29) && Menu_Capturing(), "Scores is bound like the others");
    Menu_Back(); Menu_Back();
    check(strcmp(Menu_Title(), "CONTROLS") == 0, "back to Controls");
    /* What this machine cannot have is grey, says why, and cannot be changed. */
    Menu_Back(); Menu_Move(1); Menu_Activate(); Menu_Move(2);
    check(Menu_ItemGreyed(2) && Menu_ItemGreyed(3) && Menu_ItemNote(2)[0] != '\0', "no CD");
    Menu_Activate();
    check(Menu_PendingCommand()[0] == '\0', "the CD switch is dead");
    Menu_Move(1); Menu_Adjust(1);
    check(Menu_PendingCommand()[0] == '\0', "and its volume");
    g_cd = 1;
    check(!Menu_ItemGreyed(2) && !Menu_ItemGreyed(3) && Menu_ItemNote(2)[0] == '\0', "with tracks it is alive");
    Menu_Adjust(1);
    check(strncmp(Menu_PendingCommand(), "CD_VOLUME ", 10) == 0, "and its volume");
    (void)Menu_TakePendingCommand();
    g_cd = 0;
    Menu_Back(); Menu_Move(1); Menu_Activate();
    check(strcmp(Menu_Title(), "VIDEO") == 0 && Menu_ItemCount() == 10 && !Menu_ItemGreyed(0), "video");
    check(Menu_ItemGreyed(6) && Menu_ItemGreyed(7) && Menu_ItemNote(6)[0] != '\0',
          "the software draws: nothing to choose about the chip's light");
    Menu_Activate();
    check(strcmp(Menu_Title(), "VIDEO MODES") == 0 && Menu_ItemCount() == 2 && Menu_Selected() == 0, "who draws, Back");
    Menu_Adjust(-1);
    check(Menu_PendingCommand()[0] == '\0', "nothing before the first");
    Menu_Adjust(1);
    check(strcmp(Menu_PendingCommand(), "gpu_renderer 1") == 0 && Menu_PendingType() == 4, "the chip draws");
    (void)Menu_TakePendingCommand();
    check(Menu_ItemNote(0)[0] == '\0' && !note_is_drawn(), "nothing to say about the card");
    g_none = 1;                             /* there is none: said, but the choice can be taken back */
    check(Menu_ItemNote(0)[0] != '\0' && !Menu_ItemGreyed(0), "no card");
    check(note_is_drawn(), "and the picture says so");
    Menu_Activate();                        /* Enter goes back and forth between two */
    check(strcmp(Menu_PendingCommand(), "gpu_renderer 0") == 0 && Menu_ItemNote(0)[0] == '\0', "software again");
    Menu_Activate();
    check(strcmp(Menu_PendingCommand(), "gpu_renderer 1") == 0, "and the chip");
    (void)Menu_TakePendingCommand();
    g_none = 0;
    Menu_Refresh();
    check(Menu_ItemValue(0) == 0.0f, "the variable counts: there was no chip");
    Menu_Back();
    check(strcmp(Menu_Title(), "VIDEO") == 0 && Menu_Selected() == 0, "back to where it was opened");
    g_chip = 1.0f;                          /* now the variable says so */
    check(!Menu_ItemGreyed(6) && !Menu_ItemGreyed(7), "now there is");
    Menu_Move(6);
    check(strcmp(Menu_ItemName(6), "Light") == 0 && Menu_ItemValue(6) == 1.0f, "Light, bright from the start");
    Menu_Activate();
    check(strcmp(Menu_PendingCommand(), "gpu_light 0") == 0, "as the original's");
    Menu_Activate();
    check(strcmp(Menu_PendingCommand(), "gpu_light 1") == 0, "bright");
    Menu_Adjust(1);
    check(Menu_PendingCommand()[0] == '\0', "nothing after the last");
    g_only = 1;                             /* a machine with nothing but the chip: no choice of who draws */
    Menu_Open(); Menu_Move(4); Menu_Activate(); Menu_Move(2); Menu_Activate();
    check(strcmp(Menu_Title(), "VIDEO") == 0 && Menu_ItemCount() == 10 && !Menu_OnVideoScreen(), "a list of its own");
    check(strcmp(Menu_ItemName(0), "Light") == 0 && !Menu_ItemGreyed(0) && !Menu_ItemGreyed(1), "Light first");
    Menu_Activate();
    check(strcmp(Menu_Title(), "VIDEO") == 0 && strcmp(Menu_PendingCommand(), "gpu_light 0") == 0, "Enter is the switch, not Video Modes");
    (void)Menu_TakePendingCommand();
    check(strcmp(Menu_ItemName(2), "Textures") == 0 && Menu_ItemValue(2) == 1.0f && strcmp(value_text(2), "HD") == 0, "remade textures");
    check(strcmp(Menu_ItemName(3), "3D Style") == 0 && Menu_ItemValue(3) == 1.0f && strcmp(value_text(3), "DEEP") == 0 &&
          strcmp(Menu_ItemName(4), "3D Depth") == 0 && Menu_ItemValue(4) == 10.0f, "deep, and as much as there is");
    g_hd = 0;
    check(Menu_ItemGreyed(2) && !Menu_ItemGreyed(1), "no pack, no choice");
    g_hd = 1;
    Menu_Move(4); Menu_Activate();
    check(Menu_PendingCommand()[0] == '\0', "eleven steps are no switch");
    Menu_Adjust(-1);
    check(strcmp(Menu_PendingCommand(), "stereo_depth 9") == 0, "less depth");
    (void)Menu_TakePendingCommand();
    Menu_Move(1);
    check(strcmp(Menu_ItemName(5), "800px Mode") == 0 && Menu_ItemValue(5) == 0.0f && strcmp(value_text(5), "OFF") == 0 &&
          !Menu_ItemGreyed(5), "800 dots across: off at first");
    Menu_Activate();
    check(strcmp(Menu_PendingCommand(), "wide_800 1") == 0, "on");
    (void)Menu_TakePendingCommand();
    g_wide = 0;
    Menu_Activate();
    check(Menu_ItemGreyed(5) && Menu_ItemNote(5)[0] != '\0' && Menu_PendingCommand()[0] == '\0', "not on an Old 2DS");
    g_wide = 1;
    g_none = 1;
    check(Menu_ItemGreyed(0) && Menu_ItemGreyed(2) && Menu_ItemGreyed(4) && Menu_ItemGreyed(5) && !Menu_ItemGreyed(6),
          "no chip: said here, there is no Video Modes");
    g_none = 0;
    Menu_Move(4); Menu_Activate();
    check(strcmp(Menu_Title(), "OPTIONS") == 0 && Menu_Selected() == 2, "Back");
    check(Menu_ItemCount() == 5 && strcmp(Menu_ItemName(3), "Remastered Rules") == 0 && strcmp(value_text(3), "OFF") == 0 &&
          !Menu_ItemGreyed(3) && Menu_ItemNote(3)[0] != '\0' && Menu_ItemNote(2)[0] == '\0', "the remastered rules, off at first");
    Menu_Move(1); Menu_Activate();
    check(strcmp(Menu_Title(), "OPTIONS") == 0 && strcmp(Menu_PendingCommand(), "remastered_rules 1") == 0, "on");
    (void)Menu_TakePendingCommand();
    Menu_Move(1); Menu_Activate();
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0 && Menu_Selected() == 4, "and Back is behind them");
    g_only = 0;
    g_chip = 0.0f;
    Menu_Open(); Menu_Move(2);

    Menu_Move(1); Menu_Activate();
    check(strcmp(Menu_Title(), "LOAD GAME") == 0 && Menu_ItemCount() == 9, "load slots");
    Menu_Activate();
    check(Menu_IsOpen() && Menu_ItemGreyed(0) && Menu_PendingCommand()[0] == 0, "empty slot is grey");
    Menu_Move(1); Menu_Activate();
    check(!Menu_IsOpen() && strcmp(Menu_TakePendingCommand(), "loadgame 2") == 0, "load command");
    Menu_Open(); Menu_Move(3); Menu_Activate(); Menu_Move(8); Menu_Activate();
    check(strcmp(Menu_TakePendingCommand(), "loadgame 9") == 0, "the quicksave can be loaded");
    Menu_Open(); Menu_Move(5); Menu_Activate();
    check(strcmp(Menu_Title(), "CREDITS") == 0 && Menu_ItemCount() == 0, "credits");
    Menu_Move(1000); Menu_Move(-1000); Menu_Activate(); Menu_Back();
    check(Menu_Selected() == 5, "credits left");
    Menu_SetHost(NULL);
    Menu_Close();
}

/* ---- network games ---- */

static const char *const k_maps[] = { "KAW1", "KAW3", "SEWER" };
static int  g_playing, g_up = 1, g_games, g_board, g_id[4] = { 0, 1, 2, 3 };
static char g_vmap[16] = "KAW3", g_vname[16] = "Ann", g_vaddress[16], g_wrote[32];
static void net_text(const char *v, char *out, size_t cap)
{ snprintf(out, cap, "%s", strcmp(v, "host_map") == 0 ? g_vmap : strcmp(v, "name") == 0 ? g_vname : g_vaddress); }
static int  net_playing(void) { return g_playing; }
static int  net_map(int game, int i, const char **name, const char **title)
{
    if (game == 5) i++;                     /* no KAW1 for this one */
    *name = i < 3 ? k_maps[i] : NULL;
    *title = i == 2 ? "Waste Treatment Plant #4" : *name;
    return i < 3;
}
static int  net_game(int i, char *line, size_t cap, char *more, size_t moreCap)
{ if (i >= g_games) return 0; snprintf(line, cap, "Bob%d  2/8", g_id[i]); snprintf(more, moreCap, "Kill at will: %d", g_id[i]); return 1; }
static int  net_where(int i, char *out, size_t cap) { snprintf(out, cap, "10.0.0.%d 27150", g_id[i] + 1); return 1; }
static int  net_up(void) { return g_up; }
static int  net_board(const char *hint, char *text, size_t cap, int digits)
{ check(hint[0] != '\0' && (cap == 16u || cap == 32u) && (digits == 0 || digits == 1), "the keyboard is told what it is for"); if (g_board > 0) snprintf(text, cap, "%s", g_wrote); return g_board; }
static const char *took(void) { return Menu_TakePendingCommand(); }

static void test_net(void)
{
    static const MenuHost host = { host_in_game, host_slot, host_title, NULL, NULL, host_on, host_bind, host_reset, host_cd, NULL,
                                   host_none, host_only, host_hd, net_text, net_playing, net_map, net_game, net_where, net_up, net_board };

    Menu_SetHost(&host);
    g_ingame = 1;
    g_slot2 = "Bradley"; g_title = "Crown Plaza";       /* Save Game writes with it, too */
    g_board = 1; snprintf(g_wrote, sizeof g_wrote, "By \"the\" lift");
    Menu_Open(); Menu_Move(2); Menu_Activate(); Menu_Activate();
    check(!Menu_IsOpen() && strcmp(took(), "SAVEGAME 1 \"By the lift\"") == 0, "a saved game named with the machine's own keyboard");
    g_board = 0;
    Menu_Open(); Menu_Move(2); Menu_Activate(); Menu_Activate();
    check(Menu_IsOpen() && !Menu_Typing() && took()[0] == '\0' && strcmp(Menu_ItemName(0), "Empty Slot") == 0, "given up: nothing is saved");
    g_board = -1;
    Menu_Activate();
    check(Menu_Typing() && Menu_EntryText()[0] == '\0', "no such keyboard: the keys write");
    Menu_Back(); Menu_Close();
    Menu_Open(); Menu_Move(1); Menu_Activate();
    check(strcmp(Menu_ItemName(2), "Player Name:") == 0 && !Menu_ItemGreyed(0) && !Menu_ItemGreyed(1), "host, join, name");
    Menu_Move(2); Menu_Activate();
    check(Menu_Typing() && strcmp(Menu_EntryText(), "Ann") == 0, "the name there is");
    type("abel;\"012345678901234567890");
    check(strcmp(Menu_EntryText(), "Annabel01234567") == 0, "fifteen letters, none that ends a command");
    Menu_Activate();
    check(!Menu_Typing() && strcmp(took(), "name \"Annabel01234567\"") == 0 && Menu_ItemCount() == 4, "the new one");
    Menu_Activate(); Menu_Back();
    check(!Menu_Typing() && took()[0] == '\0' && strcmp(Menu_Title(), "MULTIPLAYER") == 0, "Escape leaves the old one");
    g_board = 1; snprintf(g_wrote, sizeof g_wrote, "Cy\"d;quit");
    Menu_Activate();
    check(!Menu_Typing() && strcmp(took(), "name \"Cydquit\"") == 0, "from the machine's own keyboard, filtered all the same");
    snprintf(g_wrote, sizeof g_wrote, "%%%%team%%%%");
    Menu_Activate();
    check(strcmp(took(), "name \"%team%%\"") == 0, "a name is no variable of the console");
    g_board = 0;
    Menu_Activate();
    check(!Menu_Typing() && took()[0] == '\0', "given up there");

    Menu_Move(2); Menu_Activate();                      /* Host Game */
    check(strcmp(Menu_Title(), "HOST GAME") == 0 && Menu_ItemCount() == 7 && strcmp(Menu_ItemName(0), "Start") == 0, "host screen");
    check(strcmp(value_text(1), "Kill at will") == 0 && strcmp(value_text(2), "KAW3") == 0 && strcmp(value_text(3), "20") == 0 &&
          strcmp(value_text(4), "None") == 0 && strcmp(value_text(5), "2") == 0, "what it starts with");
    Menu_Move(1); Menu_Adjust(-1);
    check(took()[0] == '\0', "nothing before the first game");
    Menu_Adjust(1);
    check(strcmp(took(), "host_game 2;host_map KAW3") == 0 && Menu_ItemGreyed(3) && Menu_ItemGreyed(4) && !Menu_ItemGreyed(5), "Strike Force has no limits");
    Menu_Adjust(1); Menu_Adjust(1); Menu_Adjust(1);
    check(strcmp(took(), "host_game 5;host_map KAW3") == 0 && Menu_ItemValue(2) == 0.0f, "fewer levels, the same one");
    Menu_Adjust(1); Menu_Activate();
    check(strcmp(took(), "host_game 1;host_map KAW3") == 0, "Enter goes round");
    Menu_Move(1); Menu_Adjust(1);
    check(strcmp(took(), "host_game 1;host_map SEWER") == 0 && strcmp(value_text(2), "Waste Treatment Plant #4") == 0, "the level");
    snprintf(g_vmap, sizeof g_vmap, "SEWER");
    Menu_Activate();
    check(strcmp(took(), "host_game 1;host_map KAW1") == 0, "and round again");
    snprintf(g_vmap, sizeof g_vmap, "KAW1");
    Menu_Move(-1); Menu_Adjust(1); Menu_Adjust(1); Menu_Adjust(1); Menu_Adjust(1);
    check(strcmp(took(), "host_game 5;host_map KAW3") == 0, "a level that this game does not have is another one");
    Menu_Activate(); Menu_Activate(); (void)took();
    Menu_Move(2); Menu_Adjust(1);
    check(strcmp(took(), "host_score 25") == 0, "in steps of five");
    Menu_Move(1); Menu_Adjust(1);
    check(strcmp(took(), "host_minutes 5") == 0, "minutes too");
    Menu_Move(1); Menu_Adjust(1);
    check(strcmp(took(), "host_bots 3") == 0 && Menu_ItemNote(5)[0] != '\0', "computer players");
    Menu_Select(0); Menu_Activate();
    check(!Menu_IsOpen() && strcmp(took(), "host_map KAW1;host KAW1 1 25 5 3") == 0, "Start");

    Menu_Open(); Menu_Move(1); Menu_Activate(); Menu_Move(1);
    check(!Menu_Looking(), "nobody looks yet");
    Menu_Activate();
    check(Menu_Looking() && strcmp(Menu_Title(), "JOIN GAME") == 0 && Menu_ItemCount() == 2 && strcmp(Menu_ItemName(0), "Type an Address") == 0 &&
          strstr(Menu_ItemNote(0), "Looking") != NULL, "no games yet");
    g_up = 0;
    check(strstr(Menu_ItemNote(0), "no network") != NULL, "and no network");
    g_up = 1; g_games = 2;
    Menu_Frame();
    check(Menu_ItemCount() == 4 && Menu_Selected() == 2 && strcmp(Menu_ItemName(1), "Bob1  2/8") == 0, "games appear above the hand");
    Menu_Move(-1);
    check(strcmp(Menu_ItemNote(1), "Kill at will: 1") == 0, "what it is");
    Menu_Activate();
    check(strcmp(took(), "connect 10.0.0.2 27150") == 0, "join it");
    g_games = 1; Menu_Frame();
    check(Menu_ItemCount() == 3 && Menu_Selected() == 1, "a game has gone");
    g_board = -1;
    Menu_Activate();
    check(took()[0] == '\0' && !Menu_Typing(), "the press for it does nothing");
    Menu_Frame();
    /* Who is chosen stays chosen when somebody above him goes or comes. */
    g_games = 3; Menu_Frame(); Menu_Select(1);
    {
        const unsigned serial = Menu_ListSerial();

        Menu_Frame();
        check(Menu_ListSerial() == serial, "the same games, the same list");
        g_id[0] = 1; g_id[1] = 2; g_games = 2; Menu_Frame();
        check(Menu_ListSerial() != serial && Menu_Selected() == 0, "he has moved up a row");
    }
    Menu_Activate();
    check(strcmp(took(), "connect 10.0.0.2 27150") == 0, "and it is he who is joined");
    g_id[0] = 2; g_id[1] = 1; Menu_Frame();
    check(Menu_Selected() == 1, "they change places");
    g_id[0] = 0; g_id[1] = 1; g_games = 1; Menu_Frame(); Menu_Frame();
    Menu_Activate(); type("19a2.1x68.0.7");
    check(strcmp(Menu_EntryText(), "192.168.0.7") == 0, "only an address");
    g_games = 3; Menu_Frame();
    check(Menu_Typing() && Menu_Selected() == 3, "writing goes on when games appear");
    Menu_Activate();
    check(strcmp(took(), "connect 192.168.0.7") == 0, "to that address");
    Menu_Tell("Connecting to\n192.168.0.7", 1, 0);
    check(Menu_IsOpen() && !Menu_Looking() && Menu_ItemCount() == 1 && strcmp(Menu_ItemName(0), "Cancel") == 0 && Menu_ItemAt(200, 140) == 0, "it says so");
    Menu_Back();
    check(strcmp(took(), "disconnect") == 0 && strcmp(Menu_Title(), "JOIN GAME") == 0, "Escape gives up");
    Menu_Tell("The game is full", 0, 0); Menu_Activate();
    check(took()[0] == '\0' && strcmp(Menu_Title(), "JOIN GAME") == 0, "OK leads back");
    Menu_Tell("There is no network", 0, 1); Menu_Activate();
    check(strcmp(Menu_Title(), "HOST GAME") == 0, "or to Host Game");
    Menu_Back(); Menu_Back();
    g_playing = 1;
    check(Menu_ItemGreyed(2) && Menu_ItemGreyed(3) && Menu_ItemNote(2)[0] != '\0', "no saved games with others");
    Menu_Activate();
    check(Menu_ItemCount() == 2 && strcmp(Menu_ItemName(0), "Leave the Game") == 0, "in a game");
    Menu_Activate();
    check(strcmp(took(), "disconnect") == 0 && strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0, "leaving");
    g_playing = g_games = 0;
    Menu_SetHost(NULL);
    Menu_Close();
}

int main(void)
{
    uint8_t  blob[4 + 4 * 4 + 4 * (8 + 4)];
    uint8_t  fb[64 * 64];
    TextFont f;
    float    lo, hi, step, val;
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
    check(Menu_IsOpen() && Menu_ItemCount() == 7, "open main menu");
    check(Menu_PendingCommand()[0] == '\0', "pending command cleared on open");
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0, "main title");
    check(Menu_Selected() == 0 && strcmp(Menu_ItemName(0), "Single Player") == 0,
          "first item + selection");

    Menu_Move(1);
    check(Menu_Selected() == 1, "move down");
    Menu_Move(-1); Menu_Move(-1);
    check(Menu_Selected() == 6, "move wraps");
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
    check(Menu_ItemCount() == 4, "multiplayer screen");
    Menu_Move(3); Menu_Activate();         /* Back */
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0 && Menu_Selected() == 1,
          "Back returns to the parent item");

    Menu_Open();
    Menu_Move(4); Menu_Activate();         /* Options */
    check(Menu_ItemCount() == 5, "options screen has Controls/Audio/Video/Back");
    check(strcmp(Menu_ItemName(0), "Controls") == 0 &&
          strcmp(Menu_ItemName(1), "Audio") == 0 &&
          strcmp(Menu_ItemName(2), "Video") == 0 &&
          strcmp(Menu_ItemName(4), "Back") == 0,
          "options items match the retail order (menu-ui.md 2.5), the port's own behind them");
    check(strcmp(Menu_Title(), "OPTIONS") == 0, "options title");

    /* Controls (menu-ui.md 2.5, 0x507A78): record order is Remap Controls first,
     * then the toggles and sensitivity pairs; + this lane's Back. */
    Menu_Activate();                       /* Controls */
    check(Menu_IsOpen() && strcmp(Menu_Title(), "CONTROLS") == 0 &&
          Menu_ItemCount() == 8, "controls submenu opens (7 items + Back)");
    check(strcmp(Menu_ItemName(0), "Remap Controls") == 0 &&
          strcmp(Menu_ItemName(1), "Joystick") == 0 &&
          strcmp(Menu_ItemName(4), "Mouse") == 0 &&
          strcmp(Menu_ItemName(7), "Back") == 0,
          "controls item names/order (menu-values.md 3.1 record order)");
    memset(fb, 0x7f, sizeof(fb));
    check(Menu_Draw(fb, 64, 64, &f, 9) > 0, "controls submenu draws (data-driven)");
    Menu_Activate();                       /* Remap Controls */
    check(strcmp(Menu_Title(), "REMAP CONTROLS") == 0 && Menu_PendingCommand()[0] == '\0',
          "Remap Controls opens, with no command");
    Menu_Back();
    Menu_Move(1); Menu_Activate();         /* Joystick -> JOYSTICK */
    check(strcmp(Menu_PendingCommand(), "JOYSTICK") == 0 && Menu_IsOpen() &&
          Menu_Selected() == 1, "Joystick records its pinned cvar, stays open");
    check(strcmp(Menu_TakePendingCommand(), "JOYSTICK") == 0 &&
          Menu_PendingCommand()[0] == '\0', "TakePendingCommand consumes once");
    Menu_Move(3); Menu_Activate();         /* Mouse -> MOUSE */
    check(strcmp(Menu_PendingCommand(), "MOUSE") == 0, "Mouse records MOUSE");
    Menu_Back();                           /* Escape from Controls */
    check(strcmp(Menu_Title(), "OPTIONS") == 0 && Menu_Selected() == 0,
          "controls back returns to the Controls item");

    /* Audio submenu (0x50BA28): 6 retail items + Back, each a pinned cvar. */
    Menu_Open();
    Menu_Move(4); Menu_Activate();         /* Options */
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
    Menu_Move(1); Menu_Activate();         /* MIDI Volume: retail Enter is a no-op */
    check(Menu_PendingCommand()[0] == '\0' && Menu_Selected() == 1,
          "Enter on a slider records nothing (retail Enter switch has no type 2)");
    Menu_Move(2); Menu_Activate();         /* CD Volume */
    check(Menu_PendingCommand()[0] == '\0', "CD Volume: Enter records nothing");
    Menu_Back();
    check(strcmp(Menu_Title(), "OPTIONS") == 0 && Menu_Selected() == 1,
          "audio back returns to the Audio item");

    /* Video submenu (0x50DA00): all six record items are pinned now — Video
     * Modes (parked submenu), three sliders, two choices; + this lane's Back. */
    Menu_Open();
    Menu_Move(4); Menu_Activate();         /* Options */
    Menu_Move(2); Menu_Activate();         /* Video */
    check(Menu_IsOpen() && strcmp(Menu_Title(), "VIDEO") == 0 &&
          Menu_ItemCount() == 10, "video submenu opens (6 record items, three of the port, Back)");
    check(strcmp(Menu_ItemName(0), "Video Modes") == 0 &&
          strcmp(Menu_ItemName(1), "Gamma Correction") == 0 &&
          strcmp(Menu_ItemName(2), "Brightness") == 0 &&
          strcmp(Menu_ItemName(3), "Contrast") == 0 &&
          strcmp(Menu_ItemName(4), "Screen Size") == 0 &&
          strcmp(Menu_ItemName(5), "Blit Overlays") == 0,
          "video item names/order (menu-values.md 3.2, MENU.TXT 64/62/130/131/63/138)");
    Menu_Activate();                       /* Video Modes, the port's own screen */
    check(Menu_IsOpen() && Menu_PendingCommand()[0] == '\0' && strcmp(Menu_Title(), "VIDEO MODES") == 0,
          "Video Modes opens and writes nothing");
    Menu_Move(-1); Menu_Activate();        /* its Back */
    check(strcmp(Menu_Title(), "VIDEO") == 0 && Menu_Selected() == 0, "and closes again");

    /* ---- pinned value sets (menu-values.md 3.1) ---- */
    check(Menu_ItemValueSet(1, &lo, &hi, &step) && nearly(lo, 0.3f) &&
          nearly(hi, 1.0f) && nearly(step, 0.05f),
          "GAMMA slider is [0.3, 1.0] step 0.05 (record 0x50DA00[1])");
    check(Menu_ItemValueSet(2, &lo, &hi, &step) && nearly(lo, 0.0f) &&
          nearly(hi, 1.0f) && nearly(step, 0.05f), "BRIGHTNESS slider is [0.0, 1.0]");
    check(Menu_ItemValueSet(3, &lo, &hi, &step) && nearly(lo, 0.0f) &&
          nearly(hi, 1.0f), "CONTRAST slider is [0.0, 1.0]");
    check(Menu_ItemValueSet(4, &lo, &hi, &step) && nearly(lo, 0.0f) &&
          nearly(hi, 6.0f) && nearly(step, 1.0f),
          "Screen Size choice is index [0, 6]");
    check(Menu_ItemValueSet(5, &lo, &hi, &step) && nearly(lo, 0.0f) &&
          nearly(hi, 2.0f) && nearly(step, 1.0f),
          "Blit Overlays choice is index [0, 2]");
    check(!Menu_ItemValueSet(0, &lo, &hi, &step), "a submenu entry has no value set");
    check(!Menu_ItemValueSet(9, &lo, &hi, &step), "Back has no value set");
    check(Menu_ItemType(1) == 2 && Menu_ItemType(4) == 4 && Menu_ItemType(5) == 4 &&
          Menu_ItemType(0) == 0 && Menu_ItemType(6) == 4 && Menu_ItemType(7) == 4 && Menu_ItemType(8) == 4 && Menu_ItemType(9) == 0,
          "video item types (menu-ui.md 2.4)");

    /* retail cvar defaults seed the lane's values (menu-values.md 3.1) */
    check(nearly(Menu_ItemValue(1), 0.8f), "GAMMA starts at the retail default 0.8");
    check(nearly(Menu_ItemValue(2), 0.5f), "BRIGHTNESS starts at 0.5");
    check(nearly(Menu_ItemValue(3), 0.5f), "CONTRAST starts at 0.5");
    check(strcmp(value_text(1), "0.80") == 0, "slider value text is the value");
    check(strcmp(value_text(5), "AUTO") == 0,
          "Blit Overlays starts at index 0 = AUTO (0x513E44)");
    check(strcmp(value_text(4), "0") == 0, "Screen Size starts at index 0 (bar, no text)");

    /* ---- slider adjustment: retail keys 172/174 (menu-values.md 2) ---- */
    Menu_Move(1);                          /* select Gamma Correction */
    check(Menu_Selected() == 1, "gamma selected");
    Menu_Adjust(-1);
    check(strcmp(Menu_PendingCommand(), "GAMMA 0.75") == 0 &&
          Menu_PendingType() == 2,
          "decrement composes \"<cvar> <value>\" at the retail 0.05 step");
    check(Menu_PendingValue(&val) && nearly(val, 0.75f),
          "Menu_PendingValue exposes 0.75 for Console_SetFloat");
    (void)Menu_TakePendingCommand();
    check(!Menu_PendingValue(&val), "the pending value is consumed with the command");
    Menu_Adjust(1);
    check(strcmp(Menu_PendingCommand(), "GAMMA 0.80") == 0,
          "increment returns to 0.80");
    (void)Menu_TakePendingCommand();
    for (i = 0; i < 15; i++) Menu_Adjust(-1);
    check(strcmp(value_text(1), "0.30") == 0,
          "repeated decrement clamps at the pinned lower bound 0.30");
    Menu_Adjust(-1);
    check(Menu_PendingCommand()[0] == '\0',
          "decrement at the bound is a silent no-op (retail sound gate)");
    for (i = 0; i < 30; i++) Menu_Adjust(1);
    check(strcmp(value_text(1), "1.00") == 0, "increment clamps at 1.00");
    Menu_Adjust(1);
    check(Menu_PendingCommand()[0] == '\0', "increment at the bound is a no-op");
    check(Menu_SetItemValue(1, 0.5f) && strcmp(value_text(1), "0.50") == 0,
          "Menu_SetItemValue syncs the lane's value from the owning subsystem");
    check(Menu_SetItemValue(4, 99.0f) && Menu_ItemValue(4) == 6.0f,
          "choice set clamps to hi (no out-of-range shadow)");
    check(Menu_SetItemValue(4, -5.0f) && Menu_ItemValue(4) == 0.0f,
          "choice set clamps to lo");
    Menu_Adjust(-1);
    check(strcmp(Menu_PendingCommand(), "GAMMA 0.45") == 0,
          "a synced value steps from the synced value");
    (void)Menu_TakePendingCommand();

    /* ---- choice adjustment: clamped, no wrap, no cvar write ---- */
    Menu_Move(4);                          /* Blit Overlays (index 5) */
    check(Menu_Selected() == 5, "blit selected");
    Menu_Adjust(-1);
    check(Menu_PendingCommand()[0] == '\0' && strcmp(value_text(5), "AUTO") == 0,
          "choice clamps at index 0 and does not wrap");
    Menu_Adjust(1);
    check(Menu_PendingCommand()[0] == '\0' && strcmp(value_text(5), "ON") == 0,
          "choice index 1 = ON (0x513E4C) and writes no cvar");
    Menu_Adjust(1);
    check(strcmp(value_text(5), "OFF") == 0, "choice index 2 = OFF (0x513E50)");
    Menu_Adjust(1);
    check(strcmp(value_text(5), "OFF") == 0, "choice clamps at its upper bound");
    Menu_Adjust(-1);
    check(strcmp(value_text(5), "ON") == 0, "choice steps back down");
    Menu_Move(-1);                         /* Screen Size (index 4) */
    for (i = 0; i < 6; i++) Menu_Adjust(1);
    check(strcmp(value_text(4), "6") == 0, "Screen Size reaches index 6");
    Menu_Adjust(1);
    check(strcmp(value_text(4), "6") == 0, "Screen Size clamps at 6");
    Menu_Back();
    check(strcmp(Menu_Title(), "OPTIONS") == 0 && Menu_Selected() == 2,
          "video back returns to the Video item");

    /* values survive leaving and re-entering a screen (retail keeps them in cvars) */
    Menu_Activate();                       /* Video */
    check(Menu_ItemCount() == 10 && nearly(Menu_ItemValue(1), 0.45f),
          "slider values persist across screens");
    Menu_Back(); Menu_Back();

    /* Controls/Audio slider bounds and defaults (menu-values.md 3.1) */
    Menu_Open();
    Menu_Move(4); Menu_Activate();         /* Options */
    Menu_Move(0); Menu_Activate();         /* Controls */
    check(Menu_ItemValueSet(2, &lo, &hi, &step) && nearly(lo, 0.0f) &&
          nearly(hi, 1.0f) && nearly(step, 0.05f) &&
          nearly(Menu_ItemValue(2), 0.5f),
          "JoySensitivityX is [0,1] step 0.05 starting at 0.5");
    check(Menu_ItemValueSet(3, &lo, &hi, &step) && nearly(hi, 1.0f) &&
          nearly(Menu_ItemValue(3), 0.5f), "JoySensitivityY is [0,1] starting at 0.5");
    check(Menu_ItemValueSet(5, &lo, &hi, &step) && nearly(hi, 1.0f) &&
          nearly(Menu_ItemValue(5), 0.5f), "MouseSensitivityX is [0,1] starting at 0.5");
    check(Menu_ItemValueSet(6, &lo, &hi, &step) && nearly(hi, 1.0f) &&
          nearly(Menu_ItemValue(6), 0.5f), "MouseSensitivityY is [0,1] starting at 0.5");
    check(!Menu_ItemValueSet(1, &lo, &hi, &step),
          "a type-1 toggle has no slider value set (retail set is {0,1})");
    Menu_Move(2);                          /* JoySensitivityX */
    Menu_Adjust(-1);
    check(strcmp(Menu_PendingCommand(), "JoySensitivityX 0.45") == 0,
          "JoySensitivityX decrement writes 0.45");
    (void)Menu_TakePendingCommand();
    Menu_Back();
    Menu_Move(1); Menu_Activate();         /* Audio */
    check(nearly(Menu_ItemValue(1), 1.0f), "MIDI_VOLUME starts at the retail default 1.0");
    check(nearly(Menu_ItemValue(3), 0.2f), "CD_VOLUME starts at the retail default 0.2");
    check(nearly(Menu_ItemValue(5), 0.5f), "SND_VOLUME starts at the retail default 0.5");
    Menu_Move(1);
    Menu_Adjust(-1);
    check(strcmp(Menu_PendingCommand(), "MIDI_VOLUME 0.95") == 0,
          "MIDI_VOLUME decrement writes 0.95");
    (void)Menu_TakePendingCommand();
    Menu_Move(4);
    Menu_Adjust(-1);
    check(strcmp(Menu_PendingCommand(), "SND_VOLUME 0.45") == 0,
          "SND_VOLUME decrement writes 0.45");
    (void)Menu_TakePendingCommand();
    Menu_Back();

    Menu_Back();                           /* Escape from Options */
    check(strcmp(Menu_Title(), "TAKE NO PRISONERS") == 0 && Menu_Selected() == 4,
          "options back returns to the Options item");
    Menu_Back();
    check(!Menu_IsOpen(), "back from main closes the menu");

    /* item types / overloaded pending text (menu-ui.md §2.4) */
    Menu_Init();
    Menu_Open();
    Menu_Move(4); Menu_Activate();            /* Options */
    Menu_Move(1); Menu_Activate();            /* Audio */
    Menu_Move(0); Menu_Activate();            /* MIDI toggle */
    check(strcmp(Menu_PendingCommand(), "MIDI_ACTIVE") == 0 &&
          Menu_PendingType() == 1, "MIDI is a type-1 toggle with its cvar name");
    Menu_TakePendingCommand();
    Menu_Move(1); Menu_Activate();            /* MIDI Volume slider */
    check(Menu_PendingCommand()[0] == '\0' && Menu_PendingType() == 0,
          "a slider activation records no type (retail Enter does nothing)");
    Menu_Back(); Menu_Back();                 /* back to Main (Options selected) */
    Menu_Activate();                          /* Main -> Options */
    Menu_Move(2); Menu_Activate();            /* Video */
    Menu_Move(1); Menu_Activate();            /* GAMMA slider */
    check(Menu_PendingCommand()[0] == '\0', "GAMMA activation records nothing");
    Menu_Move(4); Menu_Activate();            /* Blit Overlays choice */
    check(Menu_PendingCommand()[0] == '\0', "Blit Overlays activation records nothing");
    Menu_Back(); Menu_Back();                 /* Video -> Options -> Main */
    Menu_Activate();                          /* Main -> Options */
    Menu_Move(0); Menu_Activate();            /* Controls */
    Menu_Move(1); Menu_Activate();            /* Joystick toggle */
    check(strcmp(Menu_PendingCommand(), "JOYSTICK") == 0 &&
          Menu_PendingType() == 1, "Joystick is a type-1 toggle");
    Menu_TakePendingCommand();
    Menu_Adjust(1);
    check(strcmp(Menu_PendingCommand(), "JOYSTICK") == 0 &&
          Menu_PendingType() == 1, "right arrow toggles a type-1 item");
    Menu_Adjust(-1);
    check(strcmp(Menu_PendingCommand(), "JOYSTICK") == 0 &&
          Menu_PendingType() == 1, "left arrow toggles a type-1 item");
    Menu_TakePendingCommand();
    Menu_Back(); Menu_Back();
    Menu_Close();

    test_net();
    test_save_load();

    /* drawing */
    memset(fb, 0x7f, sizeof(fb));
    check(Menu_Draw(fb, 64, 64, &f, 9) > 0, "draw writes text");
    check(fb[0] == 0 && fb[63] == 0, "draw clears the backdrop");
    check(Menu_Draw(NULL, 64, 64, &f, 9) == 0, "NULL framebuffer is a no-op");
    Menu_Open();
    Menu_Move(4); Menu_Activate();
    Menu_Move(2); Menu_Activate();
    check(Menu_Draw(fb, 64, 64, &f, 9) > 0, "value rows draw");

    Menu_Shutdown();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
