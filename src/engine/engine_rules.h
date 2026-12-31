/*
 * engine_rules.h - "Remastered Rules" (Options): where the port mends what the original's own levels do badly.
 * Off at first, and then nothing here is ever asked.
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_RULES_H
#define TNP_ENGINE_RULES_H

struct World;

/* Before a level's actors come, whatever loads it: the variable `remastered_rules` counts from here on, until the next level. */
void EngineRules_LevelStarts(struct World *w);
int  EngineRules_Remastered(void);        /* 1 = this level goes by them */

#endif
