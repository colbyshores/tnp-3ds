/*
 * engine_update_selftest.c — the offer of a newer version under the menu: what it says, which button does what, and that no
 * game begins while an update is on its way. The updater itself is replaced by a state that is set here.
 *
 * Link with -Wl,--wrap for each of the functions called __wrap_ below.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <string.h>

#include "engine_update.h"
#include "menu/menu.h"
#include "pal.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static struct { pal_update is; unsigned keys; int check, install, cancel, restart, drop, quit, paused, loop, inGame; double now; } T;

pal_update __wrap_PAL_Update(void);             pal_update __wrap_PAL_Update(void) { return T.is; }
void     __wrap_PAL_UpdateCheck(void);          void __wrap_PAL_UpdateCheck(void) { T.check++; }
void     __wrap_PAL_UpdateInstall(void);        void __wrap_PAL_UpdateInstall(void) { T.install++; }
void     __wrap_PAL_UpdateCancel(void);         void __wrap_PAL_UpdateCancel(void) { T.cancel++; T.is.state = PAL_UPDATE_NONE; }
void     __wrap_PAL_UpdateRestart(void);        void __wrap_PAL_UpdateRestart(void) { T.restart++; }
void     __wrap_PAL_UpdateDrop(void);           void __wrap_PAL_UpdateDrop(void) { T.drop++; T.is.state = PAL_UPDATE_NONE; }
unsigned __wrap_PAL_UpdateButtons(void);        unsigned __wrap_PAL_UpdateButtons(void) { const unsigned k = T.keys; T.keys = 0; return k; }
double   __wrap_PAL_Time_Seconds(void);         double __wrap_PAL_Time_Seconds(void) { return T.now; }
void     __wrap_Engine_RequestQuit(void);       void __wrap_Engine_RequestQuit(void) { T.quit++; }
void     __wrap_EnginePlayers_MusicPause(int);  void __wrap_EnginePlayers_MusicPause(int on) { T.paused = on; }
void     __wrap_Engine_FlicTitle(void);         void __wrap_Engine_FlicTitle(void) { T.loop = 0; }
void     __wrap_Engine_FlicDemoLoop(void);      void __wrap_Engine_FlicDemoLoop(void) { T.loop = 1; }
int      __wrap_EngineLevel_InGame(void);       int __wrap_EngineLevel_InGame(void) { return T.inGame; }

static int says(const char *a, const char *b)
{
    const char *line[2];

    EngineUpdate_Words(line);
    return strcmp(line[0], a) == 0 && strcmp(line[1], b) == 0;
}
static int step(pal_update_state s, unsigned keys)
{
    T.is.state = s;
    T.keys = keys;
    return EngineUpdate_Frame();
}

int main(void)
{
    const unsigned all = PAL_UPDATE_Y | PAL_UPDATE_B | PAL_UPDATE_A;
    int            i;

    Menu_Init();
    Menu_Open();
    T.loop = 1;
    CHECK(Menu_OnMain());
    T.inGame = 1;                         /* the menu over a game: nobody is asked */
    CHECK(step(PAL_UPDATE_NONE, all) == 0 && T.check == 0);
    T.inGame = 0;
    CHECK(step(PAL_UPDATE_NONE, all) == 0 && T.check == 1 && says("", ""));
    CHECK(step(PAL_UPDATE_CHECKING, all) == 0 && says("CHECKING FOR UPDATES...", ""));
    CHECK(step(PAL_UPDATE_OFFERED, PAL_UPDATE_A | PAL_UPDATE_B) == 0 && T.install == 0);
    CHECK(says("UPDATE AVAILABLE - PRESS Y TO INSTALL", ""));

    T.inGame = 1;                         /* not offered over a game, and Y is the game's */
    CHECK(step(PAL_UPDATE_OFFERED, PAL_UPDATE_Y) == 0 && T.install == 0 && says("", "") && T.drop > 0);
    T.inGame = T.drop = 0;
    for (i = 0; i < Menu_ItemCount() && strcmp(Menu_ItemName(i), "Options") != 0; i++) { }
    Menu_Select(i < Menu_ItemCount() ? i : 0);
    Menu_Activate();                      /* nor on another page */
    CHECK(!Menu_OnMain() && step(PAL_UPDATE_OFFERED, PAL_UPDATE_Y) == 0 && T.install == 0 && says("", ""));
    Menu_Back();
    CHECK(Menu_OnMain());

    CHECK(step(PAL_UPDATE_OFFERED, PAL_UPDATE_Y) == 1 && T.install == 1);       /* locked in the same picture */
    CHECK(says("DOWNLOADING UPDATE - B CANCELS", ""));                          /* how much there is, is not known yet */
    T.is.percent = 42;
    CHECK(step(PAL_UPDATE_LOADING, PAL_UPDATE_Y | PAL_UPDATE_A) == 1 && T.cancel == 0 && T.install == 1);
    CHECK(says("DOWNLOADING UPDATE 42% - B CANCELS", "") && T.paused == 0 && T.loop == 1);
    EngineUpdate_LevelComes();            /* whoever asks for a level does not break it off */
    CHECK(T.drop == 0);
    CHECK(step(PAL_UPDATE_LOADING, PAL_UPDATE_B) == 1 && T.cancel == 1);        /* that press is not the menu's: B accepts there */
    CHECK(step(PAL_UPDATE_NONE, 0) == 0 && says("", ""));

    CHECK(step(PAL_UPDATE_INSTALLING, all) == 1 && T.cancel == 1 && T.restart == 0 && T.quit == 0);
    CHECK(says("INSTALLING UPDATE - DO NOT TURN OFF THE", "POWER OR REMOVE THE SD CARD") && T.paused == 1 && T.loop == 0);
    T.now = 5.0;
    CHECK(step(PAL_UPDATE_FAILED, 0) == 0 && says("UPDATE FAILED - THE GAME PLAYS ON", "") && T.paused == 0 && T.loop == 1);
    T.now = 14.9;
    CHECK(step(PAL_UPDATE_FAILED, 0) == 0 && says("UPDATE FAILED - THE GAME PLAYS ON", ""));
    T.now = 15.1;
    CHECK(step(PAL_UPDATE_FAILED, 0) == 0 && says("", ""));

    CHECK(step(PAL_UPDATE_READY, PAL_UPDATE_Y | PAL_UPDATE_B) == 1 && T.restart == 0 && T.quit == 0 && T.paused == 1 && T.loop == 0);
    CHECK(says("UPDATE INSTALLED - PRESS A TO RESTART", ""));
    CHECK(step(PAL_UPDATE_READY, PAL_UPDATE_A) == 1 && T.restart == 1 && T.quit == 1);

    (void)step(PAL_UPDATE_OFFERED, 0);
    EngineUpdate_Touch();                 /* the line itself does what it says */
    CHECK(step(PAL_UPDATE_OFFERED, 0) == 1 && T.install == 2);
    CHECK(step(PAL_UPDATE_LOADING, 0) == 1 && T.cancel == 1);                   /* one touch, once */
    EngineUpdate_Touch();
    CHECK(step(PAL_UPDATE_LOADING, 0) == 1 && T.cancel == 2);
    (void)step(PAL_UPDATE_CHECKING, 0);   /* a touch is for what the line said, not for what it says next */
    EngineUpdate_Touch();
    CHECK(step(PAL_UPDATE_OFFERED, 0) == 0 && T.install == 2 && T.cancel == 2 && T.restart == 1);

    CHECK(step(PAL_UPDATE_OFFERED, PAL_UPDATE_Y) == 1 && T.install == 3);
    CHECK(step(PAL_UPDATE_LOADING, PAL_UPDATE_B) == 1 && T.cancel == 3);        /* it does not listen yet: asked again */
    CHECK(step(PAL_UPDATE_LOADING, 0) == 1 && T.cancel == 4);
    CHECK(step(PAL_UPDATE_NONE, 0) == 0 && T.cancel == 4);
    CHECK(step(PAL_UPDATE_OFFERED, 0) == 0);

    Menu_Close();                         /* the recordings without the menu: Y is not for this */
    CHECK(step(PAL_UPDATE_OFFERED, PAL_UPDATE_Y) == 0 && T.install == 3 && says("", ""));
    Menu_Open();
    T.inGame = 1;                         /* a game that came another way */
    CHECK(step(PAL_UPDATE_OFFERED, 0) == 0 && T.drop == 1);
    T.inGame = 0;
    T.drop = 0;

    (void)step(PAL_UPDATE_OFFERED, 0);
    EngineUpdate_LevelComes();
    CHECK(T.drop == 1 && says("", ""));
    printf("engine_update: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}
