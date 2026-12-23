/*
 * bind.h — what each key, mouse button and pad button does.
 *
 * Provenance: spec-derived (GPL v2 posture). Retail: the table 0x6d94a0 of command texts
 * per key, `bind` 0x43b4d0, `unbind` 0x43b7a0, key names 0x4f0760, built-in bindings
 * 0x445150 over 0x4f1660 / 0x4f1680, the menu's capture 0x444390 / 0x4445b0.
 *
 * A binding is a console command. One that begins with '+' names an action that lasts as
 * long as the key is held (input.h); any other runs once per press.
 *
 * PORT DECISIONS
 *   PD-B1 The defaults keep the port's own keys (WASD, Space jumps, E and Enter use) and
 *         add retail's for everything that had none. `bind LoadRetail` puts retail's whole
 *         set in place: arrows, Space uses, Enter uses the item, and so on.
 *   PD-B2 Tab is retail's `looktoggle`. The PDD, which retail opens with the backquote, is
 *         on P, because the backquote is the port's console key (retail: with Shift).
 *   PD-B3 Left and right Shift, Ctrl and Alt are one key each, as in retail. Caps Lock and
 *         Pause do not reach the engine; Run Lock is on V.
 */
#ifndef TNP_ENGINE_BIND_H
#define TNP_ENGINE_BIND_H

#include <stddef.h>

#include "pal.h"

#define BIND_PAD_BUTTONS 16
#define BIND_PAD(n)      ((int)PAL_KEY_MAX + (n))       /* 0-based: joy1 is BIND_PAD(0) */
#define BIND_SLOTS       ((int)PAL_KEY_MAX + BIND_PAD_BUTTONS)
#define BIND_CMD_MAX     40

/* The slot a key shares with its twin (right Shift -> left Shift). */
int         Bind_Canon(int slot);

const char *Bind_Get(int slot);                 /* "" = unbound */
/* NULL or "" unbinds. Returns 0 for a slot that is the console's or the menu's own
 * (backquote, Escape), or out of range. */
int         Bind_Set(int slot, const char *command);
void        Bind_Clear(void);

/* Install the default (or retail) set over whatever is there; with `keep`, only on keys
 * that have no binding yet. */
void        Bind_Defaults(int keep);
void        Bind_Retail(void);
const char *Bind_Default(int slot);             /* what Bind_Defaults puts on it, "" = nothing */

/* Name used by the console and the file: retail's, "a", "SPACE", "mouse1", "joy1". */
const char *Bind_Name(int slot);
int         Bind_Slot(const char *name);        /* -1 = no such key */

/* Slots bound to this command, at most `max`; returns how many there are. */
int         Bind_Find(const char *command, int *slots, int max);

/* What the Remap screen does with a captured key (0x444390): an action has up to two
 * keys, and a third one replaces both. */
int         Bind_Remap(const char *command, int slot);

#endif /* TNP_ENGINE_BIND_H */
