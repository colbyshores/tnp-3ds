# Menu item-type / cvar routing — independent adversarial verification

**Auditor:** `litellm/deepseek-v4.1-flash` (variant: high) — independent verifier.
**Date:** 2026-12-05.
**Subject:** the NEW menu item-type/cvar routing (working-tree changes, branch `reconstruction`, unstaged).
**Authority:** `research/notes/analysis/menu-ui.md` §2.4 (item types), §2.5 (items/cvar names), §4.2 (overloaded item+`0x80`); `verification/menu-audit.md` where §2.5 is corrected.
**Files read (narrow scope):**
- `src/engine/menu/menu.c`, `src/engine/menu/menu.h`
- `src/engine/menu/tests/menu_selftest.c`
- `src/engine/engine_frame.c` (`apply_menu_command`, menu action loop, post-loop START/QUIT)
- `src/engine/engine_subsystems.c` (new option cvar registrations; existing `snd_active`)
- `src/engine/console/console.c` (only `con_add_cvar`, `Console_FindVariable`, `Console_Execute` query path) for routing semantics

**Method / limits.** Read-only. No edits outside this file, no git mutation, no vault, no Ghidra. Dynamic verification is limited to build/boundary/tests and headless engine runs; the menu action loop needs real input events, so the toggle/START/QUIT *routing* is verified by static reading only (see Not-verified). No register/VA work was re-derived from the binary; item-type/name claims are checked against the note as instructed.

---

## 0. Verdict

**PASS — core type mapping and routing are correct; no HIGH or MEDIUM correctness defect found.** All five toggles are type 1, all ten sliders type 2, the Blit choice type 4, and every Back/submenu entry type 0, matching §2.4/§2.5. Type-1 activation flips a clamped numeric cvar `0<->1`; type-0 activation stuffs the console command line; slider names are routed as bare-name console *queries* (display-only, no mutation). Pending is consumed exactly once and START/QUIT are not double-stuffed.

Findings are LOW/INFO: one silently-shadowed duplicate registration (`SND_ACTIVE`), one header/implementation contract contradiction, and a real engine-level routing-test gap. None changes current runtime behaviour.

**Findings:** `F1` LOW · `F2` LOW · `F3` LOW · `F4` LOW · `F5` INFO · `F6` INFO · `F7` INFO · `F8` INFO.

---

## 1. Findings

| ID | Sev | Finding | Evidence |
|---|---|---|---|
| **F1** | **LOW** | `Console_AddVariable("SND_ACTIVE", …)` at `engine_subsystems.c:1179` is a **silent no-op duplicate**. `snd_active` is already registered at `:1142` (default `1.0`, range `0..1`, callback `con_cb_snd_active` → `EngineAudio_SetActive`). `Console_AddVariable` rejects an existing name **case-insensitively** (`console.c:183-185`, `Console_FindVariable` at `:234-243` uses `con_ci_eq`). The new line returns `NULL` (discarded by `(void)`). Consequence: the menu-owned block's `SND_ACTIVE` is dead; the "SFX" toggle still works *by accident* because `Console_FindVariable("SND_ACTIVE")` in `apply_menu_command` matches the pre-existing lowercase `snd_active`. The `SND_ACTIVE default 1 vs others 0` asymmetry is therefore **inherited from the audio cvar, not a menu default, and is not disclosed**. Also latent: if the ordering were ever reversed, `snd_active`'s registration (with its audio callback) would fail instead, silently disconnecting the audio gate. |
| **F2** | **LOW** | `menu.h:81-83` says cvar items "must route these through the cvar-write path, **NOT Console_StuffCmd**", but `apply_menu_command` (`engine_frame.c:161-168`) routes **every non-type-1** pending item (types 2/4/6) through `Console_StuffCmd(cmd, 0)`. It is safe today because a bare, single-token cvar line hits `Console_Execute`'s `argc == 1` query branch (`console.c:462-465`) and only prints — no mutation. But the header contract is contradicted, and the path is brittle: if a cvar name ever collided with a command name, the "query" would execute the command. | `menu.h:81-83`, `engine_frame.c:166-167`, `console.c:444-465` |
| **F3** | **LOW** | **No engine-level test exercises `apply_menu_command`.** `menu_selftest.c` stops at `Menu_PendingType()`; nothing drives the engine's type-1 flip or the START/QUIT paths. The only dynamic evidence is `+MIDI_ACTIVE`, which proves registration/default/range, not routing. The central routing claim therefore rests on static reading. (The task's live-Xvfb attempt is treated as inconclusive and is **not** relied on.) | No caller of the static function exists outside `phase_input`; `grep` finds no engine test referencing `Menu_`/`PendingType`. |
| **F4** | **LOW** | **Menu type-test coverage is partial.** The new type checks assert only `MIDI_ACTIVE==1`, `MIDI_VOLUME==2`, `GAMMA==2`, `Blit==4`, `JOYSTICK==1`. A wrong type on `MOUSE`, `SND_ACTIVE`, `CD_ACTIVE`, the four sensitivities, `CD_VOLUME`, `SND_VOLUME`, `BRIGHTNESS`, `CONTRAST`, or on Back/submenu entries would still pass all 50 checks. No explicit `PendingType()==0` assertion for Back/submenu. | `menu_selftest.c:170-197` |
| **F5** | **INFO** | **"Sliders display-only" is a fidelity reduction, not parity.** §2.4 type 2 pins that activation *writes* the named cvar; only the value mapping is unpinned. The port only queries. This is disclosed (`menu.h:88-91`, `engine_frame.c:152-155`) and invents no value, but it should not be read as reproducing the retail slider action. | `menu-ui.md:146`; `engine_frame.c:166-167` |
| **F6** | **INFO** | **Only `SND_ACTIVE` has a consumer.** The 14 effectively-registered new cvars are read nowhere outside the menu/console except `snd_active` (audio gate). `JOYSTICK`, `MOUSE`, `MIDI_ACTIVE`, `CD_ACTIVE`, sensitivities, volumes, `GAMMA`/`BRIGHTNESS`/`CONTRAST` are inert — the toggles flip a number no subsystem consumes, and the sliders only print. This is not disclosed as a limitation. | `grep` for the names finds no non-menu reader except `snd_active`. |
| **F7** | **INFO** | **The "choice → query" branch is unexercised.** Blit Overlays is type 4 but carries an empty command (cvar name unpinned), so it is a disclosed no-op, not a query. Only sliders actually reach the bare-name query path. The generic "choice display-only" wording overstates what runs. | `menu.c:97`; `menu_selftest.c:157-159` |
| **F8** | **INFO** | **QUIT now triggers quit twice, idempotently.** `apply_menu_command` stuffs `"QUIT"` (→ `con_cmd_quit` → `Engine_RequestQuit`), then the post-loop block calls `Engine_RequestQuit()` again unconditionally. `Engine_RequestQuit` only sets `g_quit_requested=1`, so this is a redundant (not double-stuffed) trigger; the old code only used the direct call if the command was absent. Harmless. | `engine_frame.c:255-259`, `engine_subsystems.c:1109-1113`, `engine_frame.c:575` |

---

## 2. Verified (against §2.4 / §2.5 / §4.2)

1. **Type mapping is exactly the note, no invented types.**
   - Toggles (type 1): `JOYSTICK`, `MOUSE`, `MIDI_ACTIVE`, `CD_ACTIVE`, `SND_ACTIVE` — `menu.c:64,67,75,77,79`.
   - Sliders (type 2): `JoySensitivityX/Y`, `MouseSensitivityX/Y`, `MIDI_VOLUME`, `CD_VOLUME`, `SND_VOLUME`, `GAMMA`, `BRIGHTNESS`, `CONTRAST` — `menu.c:65-66,68-69,76,78,80,94-96`.
   - Choice (type 4): `Blit Overlays` — `menu.c:97`; note `menu-ui.md:186`.
   - Action/submenu (type 0): Main/Skill/Multi/Options entries, Controls `Remap Controls`, every `Back` — `menu.c:39-54,70-71,81,98`. Matches §2.5 counts (Controls 7 retail + Back, Audio 6 + Back, Video 4 pinned + Back with the 2 unnamed rows disclosed as omitted).
2. **Type-1 flips a numeric cvar `0<->1`.** `apply_menu_command` finds the var, requires numeric, then `Console_SetFloat(v, value != 0 ? 0 : 1)` (`engine_frame.c:162-165`). All toggles are registered range `0..1` with `CON_FLAG_CLAMP`, so the flip lands in `{0,1}`. `snd_active` is clamped `0..1` and its callback gates audio.
3. **Type-0 stuffs the console command line.** `Console_StuffCmd(cmd, 0)` (`engine_frame.c:167`), matching §4.2; `"RULE_SKILL n"` (`menu.c:239`) and `"QUIT"` (`menu.c:228`) match §4.2:250.
4. **Slider/choice/spin are display-only in the implemented sense.** A bare cvar name is `argc==1`, so `Console_Execute` calls `con_query_cvar` and only prints; it never reaches the set branch (`console.c:462-465`). No value is invented.
5. **Pending is consumed exactly once.** `Menu_TakePendingCommand` copies then clears (`menu.c:284-291`); `apply_menu_command` calls it once per processed action (`engine_frame.c:170`); `Menu_Move`/`Menu_Back`/`Menu_Activate` clear first (`menu.c:206,220,295`). `Menu_Move`/`Menu_Back` produce an empty pending, so the unconditional call is a no-op for navigation.
6. **No double-stuff for START/QUIT.** START/QUIT are stuffed once inside the loop; the post-loop block only records the skill/logs for START and calls the idempotent quit flag for QUIT (it no longer stuffs). Confirmed by diff: the old post-loop `Console_StuffCmd` was removed.
7. **Registration / ranges / defaults.** All 15 entries were queried through the engine; 14 return the added names with the disclosure ("toggles 0..1, sliders 0..100"). `SND_ACTIVE` returns the pre-existing `snd_active` (see F1).

**Commands run (all clean):**
- `make -C src/engine` (and `-B` on the three changed units): built, **no warnings/errors**.
- `make -C src/engine boundary`: `PAL boundary OK`.
- `make -C src/engine/menu/tests test`: **50 checks, 0 failures** (checks can fail: `failures` increments and `main` returns `failures ? 1 : 0`).
- `./tnp_engine --frames 1 '+MIDI_ACTIVE'` → `MIDI_ACTIVE = 0 [0.00, 1.00]`.
- `./tnp_engine --frames 1 +JOYSTICK +MOUSE +MIDI_ACTIVE +CD_ACTIVE +sensitivities +volumes +GAMMA +BRIGHTNESS +CONTRAST` → each new name present with expected range.
- `./tnp_engine --frames 2 '+MIDI_ACTIVE'` and `./tnp_engine --frames 2 --menu` → frames 1 and 2 emitted, exit 0.
- `./tnp_engine --frames 1 '+SND_ACTIVE'` → prints `snd_active = 1 [0.00, 1.00]` (demonstrates F1).

---

## 3. Not verified

- **Dynamic engine-level toggle flip** (`apply_menu_command` type-1 path actually mutating a cvar in a live frame) — no engine test harness drives `Menu_Activate`/`Input_TakeMenuAction`; the menu needs real input events. The Xvfb attempt is inconclusive (no `MIDI_ACTIVE` log) and is **not** used as evidence.
- **Dynamic START/QUIT routing** through the loop (`RULE_SKILL n` / `QUIT` actually stuffed and consumed once) — same reason; verified by reading only.
- **Retail truth of the values/ranges/defaults** — the note pins names only; `0..100` ranges and `0`/`1` defaults (and `SND_ACTIVE=1`) are port choices. `MENU.TXT` labels for sensitivity sliders are not pinned; the `"X Sensitivity"` reuse is a descriptive label.
- **Blit Overlays behaviour** — cvar name unpinned, so no query and no effect; only the type (4) is verifiable.
- **Effects of the inert toggles/sliders** (`MOUSE`, `JOYSTICK`, MIDI/CD, gamma/brightness/contrast) — no consumer exists to observe.

---

## 4. Overstated / wording corrections

- `engine_subsystems.c:1173` "Menu-owned option cvars" — **not** all menu-owned: `SND_ACTIVE` is shadowed by the pre-existing audio `snd_active` (F1). Say "14 new cvars; `SND_ACTIVE` maps to the existing audio gate".
- `menu.h:82` "must route … NOT Console_StuffCmd" — contradicted by the implementation's slider query via `Console_StuffCmd` (F2). Reconcile the two paragraphs in `menu.h`.
- "slider/choice/spin display-only" — true for sliders, but the only choice (Blit) is a no-op, and retail sliders actually write the cvar (§2.4); the port's query is a disclosed scope reduction, not parity (F5/F7).
- `SND_ACTIVE default 1 vs others 0` — presented as a menu default; it is the pre-existing `snd_active` default inherited through a case-insensitive name match, and is not disclosed as such (F1).
