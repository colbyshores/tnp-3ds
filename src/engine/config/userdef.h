/*
 * userdef.h — the player's folder: the settings between runs, and beside them the saved games.
 *
 * Provenance: spec-derived (GPL v2 posture). Retail starts with `exec tnp.cfg`, then runs
 * userdef.cfg, or installs the built-in key bindings when there is none (0x4812e0,
 * 0x430270, 0x445150), and writes userdef.cfg when it ends (0x481be0 -> 0x42fe70): the
 * bindings, then the variables registered as archived.
 *
 * PORT DECISIONS
 *   PD-UD1 The folder is "Save" in the working directory (on the 3DS sdmc:/3ds/tnp), made when
 *          the game first starts. The settings are settings.json in it, the owner's wish:
 *              { "version": 1, "settings": { "GAMMA": 0.8, ... }, "keys": { "w": "+forward", ... } }
 *          It is written under another name first.
 *   PD-UD2 It is also written when the menu closes, so that a console that is switched off
 *          keeps what was chosen there. What is typed at the console is kept by the normal
 *          end of the program, the next closing of the menu, or `writeconfig`.
 *   PD-UD3 Only a run with a window or the menu, and without --script or --demo-follow
 *          (which sets rule_skill to the recording's), reads or writes it
 *          (TnpConfig.user_settings): a test must not depend on what somebody chose.
 *          `writeconfig` does nothing then either.
 *   PD-UD4 The built-in bindings fill only keys TNP.CFG left free.
 *   PD-UD5 A file that is no complete JSON was cut short, or somebody slipped while editing it:
 *          what comes before the mistake counts, the built-in bindings fill the keys it leaves
 *          free, and it is kept as settings.bad. A complete file is taken as it is: a key the
 *          player freed stays free. Names nobody knows and values of the wrong kind are passed over.
 *          A file that is there but cannot be read, or not be kept, is not written over in that run.
 *   PD-UD6 Without a settings.json the userdef.cfg of earlier versions is read once and then
 *          moved into the folder, where nothing reads it.
 */
#ifndef TNP_ENGINE_USERDEF_H
#define TNP_ENGINE_USERDEF_H

#define USERDEF_FOLDER "Save"
#define USERDEF_FILE   USERDEF_FOLDER "/settings.json"

/* 1 = the folder is there. */
int  Userdef_MakeFolder(void);

/* Everything is registered: run TNP.CFG, then the player's file or the default keys. */
void Userdef_Load(void);

/* 1 = the file holds the current settings (it is not touched when it already did). */
int  Userdef_Save(void);

#endif /* TNP_ENGINE_USERDEF_H */
