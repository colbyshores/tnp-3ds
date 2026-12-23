/*
 * engine_script.h — scripted input for headless play tests (`--script <file>`).
 * Port tooling; no retail counterpart. One directive per line, sorted by frame:
 *   <frame> down <key>      <frame> up <key>        key: a-z 0-9 up down left right
 *   <frame> tap <key>       (down, then up 2 frames later)     space ctrl shift enter esc
 *                                                   tab [ ] f6 f8
 *   <frame> cmd <console command...>
 *   <frame> shot <path.ppm>        the presented frame
 *   <frame> state                  log the player's position, health and level
 *   <frame> list [text]            log live actors whose class name contains text
 *   <frame> warp <x> <y> <z> [yaw degrees]
 *   <frame> eye <x> <y> <z> <yaw> <pitch>   look from there from now on, whatever the camera does;
 *                                  without numbers the camera is back
 * Blank lines and lines starting with # are skipped; any other line is reported in the log.
 *
 * `cmd` and `warp` change the game without a key: they are for tests. `--keys-only` beside
 * --script refuses to start unless the file holds nothing but `down` and `up` lines with
 * known keys and the command line has nothing but --vpk, --map, --zone-mb, --media,
 * --no-intro, --flics, --menu, --window and --frames. The log then says
 * "KEYS: the script holds N key events and nothing else", and how many of them press a key
 * that saves or loads. A player can do that, so it is allowed: with F6 and F8 and in the
 * menu, such a script can write saved games into the working directory and load them, also
 * ones that were there before.
 *
 * A SCRIPTED RUN IS NOT A PLAYER'S SESSION, with or without --keys-only:
 *   - every frame is 1/30 s long (the first two of a level 0.1 s, as in any game), whatever
 *     the clock says, so the same keys give the same game on the same build;
 *   - movies are skipped, their queued commands run at once (engine_flic.h; --flics plays
 *     them, and keys then go to the movie);
 *   - the player's saved settings and key bindings are neither read nor written: the keys
 *     mean what they mean in a fresh installation (TnpConfig.user_settings);
 *   - a key goes down or up between two frames, and there is no key repeat.
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_SCRIPT_H
#define TNP_ENGINE_SCRIPT_H
int  EngineScript_Load(const char *path);   /* 1 = loaded */
int  EngineScript_KeysOnly(void);           /* 1 = a script is loaded and it is only keys */
int  EngineScript_KeysOptions(int argc, char **argv);   /* 1 = --keys-only allows them all */
void EngineScript_Input(int frame);         /* before the input phase */
void EngineScript_Present(int frame);       /* after the frame is presented */
/* Called every frame where the script's keys go in (tools/playthrough's bot); NULL = none. */
void EngineScript_SetDriver(void (*driver)(int frame));
/* 1 = `eye` holds: where, and yaw and pitch in degrees. */
int  EngineScript_Eye(float at[3], float *yaw, float *pitch);
int  EngineScript_Active(void);             /* 1 once a script was loaded */
#endif
