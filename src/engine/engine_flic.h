/*
 * engine_flic.h — the queue of cut scenes, recordings, pictures, sounds and commands, and
 * what of it is on screen.
 *
 * Provenance: spec-derived (GPL v2 posture). Retail: the queue 0x415570 to 0x415fb0, the
 * player 0x404c40, 0x414660 to 0x414e60, its picture 0x40a2f0.
 *
 * As in retail the game stands still while a movie is up (0x480a10 tests 0x68e6a0): the
 * frame loop calls Engine_FlicFrame first and does nothing else when it returns 1.
 *
 * WHEN MOVIES PLAY. In a game somebody watches (TnpConfig.user_settings: a window or the
 * menu, no --script), or with --flics. Otherwise `queuestart` logs each movie as skipped and
 * runs the queued commands at once, so no test waits for one.
 *
 * WHERE THEY ARE. AVIS/ in the --media directory, beside a mounted pack, or in TNP/ beside
 * one; the recordings (DEMO1.DEM ...) in those directories themselves. What is missing is
 * skipped with a line in the log.
 *
 * THE DEMO LOOP (0x416200, `queuedemoloop`). After the intro and after an ending: the menu,
 * behind it the title picture for ten seconds and then the three recordings, over and over.
 * Escape shows them without the menu and brings it back; then the space bar goes to the
 * next one and the right arrow moves a recording on by 0.2 s (0x415e40, 0x416170). Starting
 * or loading a game ends the loop. Retail has no other way into it: it does not start by
 * itself while the menu waits.
 *
 * PORT DECISIONS
 *   PD-FL1 The queue goes round, as in retail (0x415c70), only when it holds a recording or
 *          a picture. Retail's other sequences end with a command that clears it.
 *   PD-FL2 A queued command does not hold the queue for a second (0x415a70, case 4), which
 *          would show the level behind the ending for that long.
 *   PD-FL3 `queuedemoloop` only opens the menu where no movie would play either, and where
 *          there is no recording. `queuesound` takes the name of a file in SOUNDS\, not of a
 *          sound record; nothing in the game uses it.
 *   PD-FL4 Any key, mouse button, pad button or touch goes on to the next movie. In retail
 *          only the space bar and the buttons do. Enter and Escape leave all movies up to
 *          the next command, as in retail (0x415fb0).
 *   PD-FL5 Sound effects are silent during a movie; retail lets loops of the level run on.
 *   PD-FL6 The music goes on when the queue is through, also without `midiunpause`.
 *   PD-FL7 The intro (sequence 0, played unless -nointro, 0x4812e0) belongs to a start with
 *          the menu.
 *   PD-FL8 Pictures last 1/15 s, not 67 ms (0x414750): the sound keeps the time.
 */
#ifndef TNP_ENGINE_FLIC_H
#define TNP_ENGINE_FLIC_H

#include <stddef.h>

#include "pal.h"

/* argv[*i] is --flics, --no-intro or --media DIR: take it. 1 = taken, 0 = something else,
 * -1 = the directory is missing. */
int  Engine_FlicOption(int argc, char **argv, int *i);

/* Register the queue* commands and `startmenu`. */
void Engine_FlicInit(void);
void Engine_FlicShutdown(void);

/* First thing in a frame, after the script's keys. `step` is the fixed frame time of a
 * --script run, 0 for the real clock. 1 = a movie is up: this frame is done. */
int  Engine_FlicFrame(double step);

/* 1 from `queuestart` until the last movie before a command is over. */
int  Engine_FlicBusy(void);

/* The colours of the movie on the screen (768 bytes), NULL while there is none. */
const uint8_t *Engine_FlicPalette(void);

/* After the update, with the frame time: a recording or a picture is on screen, and the menu
 * and the console over it. 1 = the frame is drawn, but not shown. */
int  Engine_FlicAttract(float dt);
/* Only the title picture behind the menu, read once, until Engine_FlicDemoLoop: the game's files are to be left alone. */
void Engine_FlicTitle(void);
/* After it: what comes over the chip's picture of the recording, or NULL when nothing of it is the chip's. */
uint8_t *Engine_FlicOver(void);

/* Start the demo loop, watch one recording first, end it for a game, ask for it. */
void Engine_FlicDemoLoop(void);
void Engine_FlicWatch(const char *demo);
void Engine_FlicLeaveLoop(void);
int  Engine_FlicLooping(void);

/* A key was pressed. 1 = a movie, a recording or a picture took it. */
int  Engine_FlicKey(pal_key key, int repeat);

/* The n-th directory in which the user's AVIS/ and Music/ may lie. 0 = no more. */
int  Engine_MediaRoot(int n, char *out, size_t cap);

#endif /* TNP_ENGINE_FLIC_H */
