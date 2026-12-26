/*
 * engine_chat.c — see engine_chat.h.
 *
 * Provenance: spec-derived (GPL v2 posture) where retail addresses are cited; the rest original.
 */
#include "engine_chat.h"

#include <stdio.h>
#include <string.h>

#include "audio/engine_audio.h"
#include "console/console.h"
#include "console/ui.h"
#include "engine_net.h"
#include "engine_players.h"
#include "hud/hud_pdd.h"
#include "menu/menu.h"
#include "seq/seq.h"
#include "text/text.h"

#define LINE_X 0x1c                     /* 0x4211f0, on a screen of 320 x 200 */
#define LINE_Y 0x32

static struct {
    int  wanted, writing, board;        /* asked for; the line is open here; the machine's own keyboard is up */
    char line[ENGINE_NET_SAID + 1];
} C;

static void say(const char *text, int team)
{
    char path[64];

    if (EngineNet_Say(text, team) && Seq_SoundPath(Seq_SoundIndexFromName("PDDTalk"), path, sizeof path) == SEQ_OK)
        (void)EngineAudio_PlayPlain(path);
}

static void begin(void)
{
    EnginePdd *pdd = EnginePlayers_Pdd();

    C.writing = 1;
    C.line[0] = '\0';
    if (pdd->openSection >= 0)          /* it lies over the place of the line, and has one of its own */
        pdd->openSection = PDD_TALK;
    PAL_Input_SetText(1);
}

static void end(void)
{
    C.writing = 0;
    PAL_Input_SetText(0);
}

void EngineChat_Open(void)
{
    if (EngineNet_CanSay() && !C.writing && !C.board)
        C.wanted = 1;
}

void EngineChat_Frame(void)
{
    char text[ENGINE_NET_SAID + 1];
    int  k;

    if (C.board && (k = PAL_Input_KeyboardDone(text, sizeof text)) != 0) {
        C.board = 0;
        if (k > 0)
            say(text, 0);
    }
    if (C.wanted && PAL_Input_Touch(NULL, NULL))
        return;                         /* the finger that asked for it is not the first one on the keyboard */
    if (C.wanted && ConsoleUI_IsOpen())
        return;                         /* `talktoggle` was typed there: once it is closed, the keys are free */
    if (C.wanted && !Menu_IsOpen() && EngineNet_CanSay()) {
        k = PAL_Input_KeyboardOpen("Say something to the others", ENGINE_NET_SAID);
        C.board = k > 0;
        if (k < 0)
            begin();
    }
    C.wanted = 0;
    if (C.writing && (Menu_IsOpen() || ConsoleUI_IsOpen() || !EngineNet_CanSay()))
        end();
}

const char *EngineChat_Line(void) { return C.writing ? C.line : NULL; }

int EngineChat_Key(pal_key key)
{
    size_t n = strlen(C.line);

    if (!C.writing)
        return 0;
    if ((key >= PAL_KEY_F1 && key <= PAL_KEY_F12) || (key >= PAL_KEY_MOUSE1 && key <= PAL_KEY_MOUSE3))
        return 0;
    switch (key) {
    case PAL_KEY_UP: case PAL_KEY_DOWN: case PAL_KEY_LEFT: case PAL_KEY_RIGHT:
    case PAL_KEY_LSHIFT: case PAL_KEY_RSHIFT: case PAL_KEY_LCTRL: case PAL_KEY_RCTRL:
    case PAL_KEY_LALT: case PAL_KEY_RALT:
        return 0;
    case PAL_KEY_ENTER:
        end();
        say(C.line, 0);
        break;
    case PAL_KEY_ESCAPE:
        end();
        break;
    case PAL_KEY_BACKSPACE:
        if (n > 0u)
            C.line[n - 1u] = '\0';
        break;
    default:
        break;                          /* the letter itself comes to EngineChat_Char */
    }
    return 1;
}

int EngineChat_Char(int c)
{
    const size_t n = strlen(C.line);

    if (!C.writing)
        return 0;
    if (c >= ' ' && c <= '~' && n < ENGINE_NET_SAID) {
        C.line[n] = (char)c;
        C.line[n + 1u] = '\0';
    }
    return 1;
}

int EngineChat_Draw(uint8_t *fb, int w, int h, const struct TextFont *font, int blink)
{
    const int   x = LINE_X * w / 320, y = LINE_Y * h / 200;
    char        line[ENGINE_NET_SAID + 8];
    const char *from = C.line;

    if (!C.writing || font == NULL || EnginePlayers_Pdd()->openSection == PDD_TALK)
        return 0;
    for (;; from++) {                   /* what is too long for the screen shows its end */
        snprintf(line, sizeof line, "Say: %s_", from);
        if (*from == '\0' || x + Text_Measure(line, font) <= w)
            break;
    }
    if (!blink)
        line[strlen(line) - 1u] = '\0';
    return Text_Draw(fb, w, h, x, y, line, font, -1);
}

/* ---- commands ----------------------------------------------------------------- */

/* The words of the command again as one line, 0x417930; what has no room is left out. */
static void said(int argc, char **argv, int team)
{
    char   text[ENGINE_NET_SAID + 1];
    size_t n = 0;
    int    i;

    if (argc < 2) {
        PAL_Log(team ? "Usage: SAYTEAM <message>" : "Usage: SAY <message>");
        return;
    }
    if (!EngineNet_CanSay()) {
        PAL_Log("There is nobody to talk to");
        return;
    }
    text[0] = '\0';
    for (i = 1; i < argc && n < ENGINE_NET_SAID; i++)
        n += (size_t)snprintf(text + n, sizeof text - n, "%s%s", i > 1 ? " " : "", argv[i]);
    say(text, team);
}

static void cmd_say(int argc, char **argv) { said(argc, argv, 0); }
static void cmd_sayteam(int argc, char **argv) { said(argc, argv, 1); }
static void cmd_talktoggle(int argc, char **argv) { (void)argc; (void)argv; EngineChat_Open(); }

void EngineChat_Init(void)
{
    static const struct { const char *name; void (*run)(int argc, char **argv); } k[] = {
        { "say", cmd_say }, { "sayteam", cmd_sayteam }, { "talktoggle", cmd_talktoggle }
    };
    size_t i;

    memset(&C, 0, sizeof C);
    for (i = 0; i < sizeof k / sizeof k[0]; i++)
        if (Console_FindCommand(k[i].name) < 0)
            (void)Console_AddCommand(k[i].name, k[i].run, 0);
}
