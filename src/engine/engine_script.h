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
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_SCRIPT_H
#define TNP_ENGINE_SCRIPT_H
int  EngineScript_Load(const char *path);   /* 1 = loaded */
void EngineScript_Input(int frame);         /* before the input phase */
void EngineScript_Present(int frame);       /* after the frame is presented */
/* Called every frame where the script's keys go in (tools/playthrough's bot); NULL = none. */
void EngineScript_SetDriver(void (*driver)(int frame));
int  EngineScript_Active(void);             /* 1 once a script was loaded */
#endif
