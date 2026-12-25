/*
 * engine_second.h - the machine's second, touched screen (the 3DS's lower one).
 *
 * PORT DECISION (PROJECT-SPEC 4.4; the owner's): nothing but the game is on the first screen. Health, ammunition and
 * messages are along the upper edge of the second one, as if it went on there; below them a live map, the weapons, the
 * items or the PDD, with a button for each; and the menu while that is open. Everything can be touched.
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_SECOND_H
#define TNP_ENGINE_SECOND_H

int  Engine_HasSecondScreen(void);
/* Touch and drawing, once a picture, before it is shown. Does nothing on a machine with one screen. */
void Engine_SecondScreen(void);
void Engine_SecondDark(void);             /* instead of that, while a movie is shown */
/* PAL's mouse: a finger that presses something there turns nobody. */
void Engine_SecondMouse(int dx, int dy, int buttons);
/* sb_toggle1 and sb_toggle2, the lists that retail lays over the game: 1 = shown there instead. */
int  Engine_SecondList(int items);
/* The page with everybody's points comes up, or goes; only in a game with others. 0 = there is no second screen. */
int  Engine_SecondScores(void);
void Engine_SecondFree(void);

#endif /* TNP_ENGINE_SECOND_H */
