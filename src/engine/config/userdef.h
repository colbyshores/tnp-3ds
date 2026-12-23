/*
 * userdef.h — the player's settings between runs.
 *
 * Provenance: spec-derived (GPL v2 posture). Retail starts with `exec tnp.cfg`, then runs
 * userdef.cfg, or installs the built-in key bindings when there is none (0x4812e0,
 * 0x430270, 0x445150), and writes userdef.cfg when it ends (0x481be0 -> 0x42fe70): the
 * bindings, then the variables registered as archived.
 *
 * PORT DECISIONS
 *   PD-UD1 The file is userdef.cfg in the working directory, where saved games go, never
 *          beside the packs. It is written under another name first.
 *   PD-UD2 It is also written when the menu closes, so that a console that is switched off
 *          keeps what was chosen there. What is typed at the console is kept by the normal
 *          end of the program, the next closing of the menu, or `writeconfig`.
 *   PD-UD3 Only a run with a window or the menu, and without --script or --demo-follow
 *          (which sets rule_skill to the recording's), reads or writes it
 *          (TnpConfig.user_settings): a test must not depend on what somebody chose.
 *          `writeconfig` does nothing then either; `exec userdef.cfg` works in any run.
 *   PD-UD4 The built-in bindings fill only keys TNP.CFG left free.
 *   PD-UD5 The file's last line is a mark. When it is missing, the file was cut short or
 *          written by something else, and the built-in bindings fill the keys it leaves
 *          free. A complete file is taken as it is: a key the player freed stays free.
 */
#ifndef TNP_ENGINE_USERDEF_H
#define TNP_ENGINE_USERDEF_H

#define USERDEF_FILE "userdef.cfg"

/* Everything is registered: run TNP.CFG, then the player's file or the default keys. */
void Userdef_Load(void);

/* 1 = the file holds the current settings (it is not touched when it already did). */
int  Userdef_Save(void);

#endif /* TNP_ENGINE_USERDEF_H */
