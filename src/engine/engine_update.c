/*
 * engine_update.c - a newer version of the game, offered under the main menu (engine_update.h).
 *
 * Provenance: original.
 */
#include "engine_update.h"

#include <stdio.h>

#include "engine_flic.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_script.h"
#include "engine_subsystems.h"
#include "menu/menu.h"
#include "pal.h"

#define FAILED_SHOWN 10.0                 /* seconds */

static struct {
    pal_update now;
    int        touched;                   /* what the line said then */
    int        stop;                      /* the player wants no download any more */
    int        still;                     /* nothing reads the game's files */
    double     until;                     /* the failure is shown */
} U;

static int locked(pal_update_state s) { return s == PAL_UPDATE_LOADING || s == PAL_UPDATE_INSTALLING || s == PAL_UPDATE_READY; }
static int offers(void)               { return Menu_IsOpen() && Menu_OnMain() && !EngineLevel_InGame(); }

/* While the installed game is replaced its files are not safe to read: no recording behind the menu and no music, until the new
 * version starts or the update has failed. */
static void hold_still(int on)
{
    if (U.still == on)
        return;
    U.still = on;
    EnginePlayers_MusicPause(on);
    if (on)
        Engine_FlicTitle();
    else
        Engine_FlicDemoLoop();
}

int EngineUpdate_Frame(void)
{
    const pal_update_state was = U.now.state;
    unsigned               pressed = PAL_UpdateButtons();

    if (EngineScript_Active())
        return 0;
    if (offers())
        PAL_UpdateCheck();                /* the first time only */
    U.now = PAL_Update();
    if (EngineLevel_InGame())
        EngineUpdate_LevelComes();        /* whichever way it came */
    if (U.touched != PAL_UPDATE_NONE && U.touched == (int)U.now.state)
        pressed |= U.now.state == PAL_UPDATE_OFFERED ? PAL_UPDATE_Y : U.now.state == PAL_UPDATE_LOADING ? PAL_UPDATE_B : PAL_UPDATE_A;
    U.touched = PAL_UPDATE_NONE;
    if (U.now.state == PAL_UPDATE_FAILED && was != PAL_UPDATE_FAILED)
        U.until = PAL_Time_Seconds() + FAILED_SHOWN;
    hold_still(U.now.state == PAL_UPDATE_INSTALLING || U.now.state == PAL_UPDATE_READY);
    if (U.now.state == PAL_UPDATE_OFFERED && offers() && (pressed & PAL_UPDATE_Y)) {
        PAL_UpdateInstall();
        U.stop = 0;
        U.now = (pal_update){ PAL_UPDATE_LOADING, -1 };
    } else if (U.now.state == PAL_UPDATE_LOADING && (U.stop || (pressed & PAL_UPDATE_B))) {
        U.stop = 1;                       /* until it has: just after Y it is not listening yet */
        PAL_UpdateCancel();
    } else if (U.now.state == PAL_UPDATE_READY && (pressed & PAL_UPDATE_A)) {
        PAL_UpdateRestart();
        Engine_RequestQuit();
    }
    return locked(U.now.state);           /* also with the press that has just broken it off */
}

void EngineUpdate_LevelComes(void)
{
    if (locked(U.now.state))
        return;
    PAL_UpdateDrop();
    U.now = PAL_Update();
}

void EngineUpdate_Touch(void) { U.touched = (int)U.now.state; }

void EngineUpdate_Words(const char *line[2])
{
    static char loading[64];

    line[0] = line[1] = "";
    if (!locked(U.now.state) && !offers())
        return;
    switch (U.now.state) {
    case PAL_UPDATE_CHECKING:
        line[0] = "CHECKING FOR UPDATES...";
        break;
    case PAL_UPDATE_OFFERED:
        line[0] = "UPDATE AVAILABLE - PRESS Y TO INSTALL";
        break;
    case PAL_UPDATE_LOADING:
        snprintf(loading, sizeof loading, "DOWNLOADING UPDATE %d%% - B CANCELS", U.now.percent);
        line[0] = U.now.percent < 0 ? "DOWNLOADING UPDATE - B CANCELS" : loading;
        break;
    case PAL_UPDATE_INSTALLING:
        line[0] = "INSTALLING UPDATE - DO NOT TURN OFF THE";
        line[1] = "POWER OR REMOVE THE SD CARD";
        break;
    case PAL_UPDATE_READY:
        line[0] = "UPDATE INSTALLED - PRESS A TO RESTART";
        break;
    case PAL_UPDATE_FAILED:
        if (PAL_Time_Seconds() < U.until)
            line[0] = "UPDATE FAILED - THE GAME PLAYS ON";
        break;
    default:
        break;
    }
}
