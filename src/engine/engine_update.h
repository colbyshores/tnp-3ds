/*
 * engine_update.h - a newer version of the game, offered under the main menu.
 *
 * PORT DECISION (the owner's): as in the owner's other ports for the 3DS. Y installs it, B breaks the download off, A starts the
 * new version; the line can be touched as well. Nothing is said while there is nothing to say, and nothing on a machine that
 * does not update itself (pal.h, 8d).
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_UPDATE_H
#define TNP_ENGINE_UPDATE_H

/* Once a picture, before the menu's keys. 1 = an update is on its way: the menu gets none of them, because a
 * game that began now would break it off. */
int  EngineUpdate_Frame(void);
/* Before a level is loaded: it needs the memory. */
void EngineUpdate_LevelComes(void);
/* What to show below the menu now, two lines at most, "" = nothing. */
void EngineUpdate_Words(const char *line[2]);
/* The line was touched. */
void EngineUpdate_Touch(void);

#endif /* TNP_ENGINE_UPDATE_H */
