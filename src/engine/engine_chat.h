/*
 * engine_chat.h — the player here writes a line for the others: what `say`, `sayteam` and `talktoggle` do, the line on the
 * screen, and the keyboard of a machine that has one of its own (the 3DS). Who gets it is the network game's matter
 * (EngineNet_Say, engine_net_host.c); it comes back as text like any other.
 *
 * Retail: TNP.CFG binds t to talktoggle (0x421420), which opens a line at 28, 50 (0x4211f0); its keys are 0x41dad0's: Enter
 * says it, Escape gives up. The PDD's Talk page writes in a line of its own there, with the sound PDDTalk when it is sent.
 *
 * PORT DECISIONS
 *   What is written goes straight to the network game. Retail makes a console command of it ("say %s"), so that a ';' or a
 *   '"' in it ends the line and begins another command.
 *   Only keys that write are kept from the game: arrows, mouse, Ctrl and the function keys still do what they do, so that
 *   nobody has to stand still to answer.
 *   At its longest the line takes no more letters; retail sends it off by itself.
 *   The Talk page has the same line: Enter opens it there, as T does anywhere.
 *
 * Provenance: spec-derived (GPL v2 posture) where retail addresses are cited; the rest original.
 */
#ifndef TNP_ENGINE_CHAT_H
#define TNP_ENGINE_CHAT_H

#include <stdint.h>

#include "pal.h"

struct TextFont;

void EngineChat_Init(void);             /* the three commands */
/* Let the player write, from the next frame on; nothing where nobody can hear it. From anywhere. */
void EngineChat_Open(void);
/* Once a frame, before the keys are looked at and while no picture is being made. */
void EngineChat_Frame(void);

const char *EngineChat_Line(void);      /* what is written so far; NULL = nobody writes, or on the machine's own keyboard */
int  EngineChat_Key(pal_key key);       /* pressed: 1 = it belongs to the line */
int  EngineChat_Char(int c);            /* the same for a character */
/* The line over the game, unless the Talk page has it. `blink`: the mark behind it is lit. Returns pixels written. */
int  EngineChat_Draw(uint8_t *fb, int w, int h, const struct TextFont *font, int blink);

#endif /* TNP_ENGINE_CHAT_H */
