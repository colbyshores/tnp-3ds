# Qwen Round 2 — Adversarial Review (CLACTORS / Audio cap / Menu submenus)

**Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`), independent read-only pass.
**Date:** 2026-12-05
**Scope (two qwen builder drafts):**

- **Lane A — CLACTORS:** `src/engine/clactors/clactors.h`, `clactors.c`,
  `src/engine/clactors/tests/clactors_test.c`, `src/engine/clactors/tests/Makefile`;
  `src/engine/Makefile` (build/boundary integration only).
- **Lane A — Audio cap:** `src/engine/audio/engine_audio.h`, `engine_audio.c`
  (`EngineAudio_SetRenderFlagsProvider` + cap threshold), `src/engine/audio/tests/engine_audio_realtest.c`
  (cap6 seam block).
- **Lane B — Menu:** `src/engine/menu/menu.h`, `menu.c`, `src/engine/menu/tests/menu_selftest.c`.

**Authority read:** `research/notes/analysis/renderer.md` ~595-605; `actor-defs.md`
~145-160/265-275; `menu-ui.md` §2.3/§2.4/§2.5/§4.2; `verification/audio-audit.md` H15;
`verification/audio-cap-refresh.md`; `verification/audio-sndpow.md`; and the decomp body
`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` 107992-108030 directly (read-only; no Ghidra).

**Verdict legend:** **P** pass, **P-WF** pass with non-blocking findings, **R** reject/defect.
No blockers were found; all findings are disclosure, documentation, or test-coverage issues.

---

## Per-lane verdicts

### Lane A — CLACTORS: **P-WF**
Geometry, bounds, zero-init, Link/Unlink/flags/model-handle behaviour, byte-wise LE access,
and caller-owned lifetime are correct; the `+0x20` back-pointer and the unpinned
entity↔slot mapping are explicitly disclosed as port-side, not invented as retail facts.
The module is compiled and linked into `tnp_engine` (Makefile wildcard), and the only
remaining issues are a contradictory/dead sentinel doc (**A-1**), a latent boundary-whitelist
gap (**A-2**), and minor test gaps (**A-3**).

### Lane A — Audio cap: **P-WF**
The threshold logic matches the decomp exactly: with no provider (or flag clear) the stop
threshold is `2 < count` (3 concurrent), with `+0x28 & 0x04000000` it is `5 < count`
(6 concurrent), scanning channels in ascending index order; the flag test and both loops
were verified at decomp 107992-108030. No-provider 3-cap, spawn/refresh/freeze, and the
6-flag path all pass. The only finding is that the cap6 test proves **≥6**, not the **upper
bound of 6** (**B-1**).

### Lane B — Menu submenus: **P-WF**
Options (3: Controls/Audio/Video), Controls (7 retail rows, 6 cvars + Remap), Audio (6
rows/cvars), and the Video four pinned rows match `menu-ui.md` §2.5; all command/cvar text
matches §4.2. Omissions/no-ops for Remap, Choose Mode, `Blit Overlays`, and Video's two
unnamed rows are disclosed. Pending-command clear/consume semantics work. Findings are
label-pinning overstatement (**C-1**), un-itemized Main/Multiplayer omissions (**C-2**),
an incomplete type-overload enumeration (**C-3**), and submenu Back-item test gaps (**C-4**).

**Overall: PASS (no blockers).** Findings A-1, A-2, B-1, C-1, C-2 are worth addressing
before the coordinator builds on the drafts; A-3, B-2, C-3, C-4 are cleanup.

---

## Findings

| ID | Severity | Area | Finding | Evidence | Suggested fix |
|---|---|---|---|---|---|
| **A-1** | Low (docs) | CLACTORS | `CLACTORS_NO_ENTITY` is dead and its comment contradicts itself: it says it is "returned by `Clactors_GetEntity` for a slot that was never linked", then says a never-linked slot reads `0` and callers must use `Clactors_IsLinked`. `GetEntity` actually returns `0` for never-linked and `CLACTORS_ERR_ARG` (`-1`) for a bad slot; since `Link` accepts any `int` (including `-1`, and the test exercises negatives), a stored `-1` is indistinguishable from the error return. | `clactors.h:107-111`, `:181`; `clactors.c:93-99`, `:70-80`; test links `-3` at `clactors_test.c:71-73` | Delete the macro or change `GetEntity` to a status + out-param, or document `-1` as "bad slot OR stored -1" and add a test. |
| **A-2** | Low (integration) | CLACTORS / boundary | `make -C src/engine boundary` passes **today** only because no engine object outside `clactors.o` references `Clactors_*`. The boundary whitelist has no `Clactors_` prefix, so the first coordinator consumer that calls this module from another engine TU will make `boundary` report a false "platform symbol" violation. | `src/engine/Makefile:41` (wildcard includes `clactors/clactors.c`), `:64-69` (prefix regex); `nm -u` of all engine objects shows no `Clactors_*` reference | Add `Clactors_` to the boundary allow-list when the module is wired (or now, to be ready). |
| **A-3** | Low (tests) | CLACTORS | Test gaps: no check of `GetEntity` on a bad slot (where the A-1 ambiguity lives), no `Clactors_Reset` alias, no `Clactors_ConstAt`, and no check that `Unlink` leaves the `+0x20` back-pointer in place as documented. | `clactors_test.c` (47 checks) | Add four small assertions. |
| **B-1** | Low-Med (test) | Audio cap | The flag-on block plays exactly six sounds and asserts `active == 6` and all six survive. That also passes for an **unbounded** implementation: it proves "at least 6", not "cap 6". The threshold branch is only demonstrated by the flag-off 3-cap block. | `engine_audio_realtest.c:224-245` (6 plays, `active == 6`, all six seen); `engine_audio.c:390-417` | Add a 7th play with the flag set and assert exactly six survivors, with the 6th matching channel (and later) stopped — mirroring the flag-off 4-play test. |
| **B-2** | Info | Audio seam | Lifecycle is correct by inspection (static fn/user; `Shutdown` clears both; `NULL` restores the 3-cap), but the test only installs one provider and then `NULL`; it does not check that replacing a provider swaps the `user` pointer. Not a defect. | `engine_audio.c:145-149`, `:203-210`; test `:198-256` | Optional: install a second provider with a different user and assert it is used. |
| **C-1** | Low (docs) | Menu | The four sensitivity rows are displayed as duplicated `"X Sensitivity"` / `"Y Sensitivity"` labels. `menu-ui.md` only abbreviates them as "X/Y Sensitivity" and pins the **cvar names**; the display labels themselves are not pinned. `menu.c:56-59` openly discloses the split, but `menu.h:22` still calls the submenu data "the pinned item names/order", which overstates label pinning (the cvar text is correct). | `menu.c:56-70`; `menu-ui.md:168-169`; `menu.h:22` | Label them "Joy X/Y Sensitivity" / "Mouse X/Y Sensitivity" (port labels, disclosed) or soften the "pinned item names" claim to "pinned cvar/order". |
| **C-2** | Low (disclosure) | Menu | Omissions from Main and Multiplayer are not itemized, unlike the explicit Video omission. Retail Main has 7 items (lane keeps 4; Save Game, Load Game, Credits omitted); retail Multiplayer's 3rd item is **Dedicated Server** (lane's 3rd is its Back convention); Main→Multiplayer's first hop is **Choose Protocol**. None of these is named as omitted. | `menu.h:10-27`; `menu-ui.md:152-186` | Add a one-line omitted-set like the Video disclosure. |
| **C-3** | Low (docs) | Menu | The `item+0x80` overload doc enumerates command (type 0) and cvar-bearing toggle/slider/choice "(types 1/2/4)", but §4.2 includes type 6 (integer spin) as cvar-bearing too. Incomplete, not wrong (no type-6 items are implemented). | `menu.h:70-83`; `menu-ui.md:254-255` | Say "types 1/2/4/6". |
| **C-4** | Low (tests) | Menu | The submenu Back **item** branches (`g_sel == n-1` in Controls/Audio/Video) are never exercised; tests use `Menu_Back()` instead (Multiplayer's Back item is exercised). Also, only a subset of display names is asserted: Controls checks Joystick/Remap/Back but not the four sensitivity labels; Audio checks MIDI/MIDI Volume but not SFX/SFX Volume; Video checks GAMMA/Blit Overlays but not BRIGHTNESS/CONTRAST. So "names/order" is only partially tested. | `menu.c:255-263`; `menu_selftest.c:97-101`, `:127-129`, `:150-153` | Add one Back-item activation per submenu and a full array-name loop. |

---

## Verified (with evidence)

**Build / integration**

- `make -C src/engine` → exit 0; link line includes `clactors/clactors.o`.
- `make -C src/engine boundary` → exit 0, `PAL boundary OK`.
- `cc -std=c11 -Wall -Wextra -Wpedantic -fsyntax-only clactors.c` → clean.
- `clactors.o` defines all 16 public `Clactors_*` symbols and has only `memset` undefined
  (whitelisted); no other engine object references `Clactors_*` yet.

**CLACTORS semantics**

- `CLACTORS_STRIDE_BYTES = 0xb0`, `CLACTORS_MAX_SLOTS = 512`; `_Static_assert` enforces
  `sizeof(Record) == 0xb0` and `512*0xb0 == 0x16000` (`clactors.h:142-146`), matching
  `renderer.md:600-601`.
- All slot accessors go through `cl_slot_ok` (`a != NULL && 0 <= slot < 512`) with
  short-circuit NULL handling; no out-of-bounds path found.
- `Init`/`Reset` `memset` the whole array to zero.
- `Link` writes the port-side entity index at `+0x20` and ORs in present (`0x80000000`);
  `Unlink` clears only present; `GetEntity` reads `+0x20`; `IsLinked` tests present.
  Model handle `+0x24` and flags `+0x28` are separate and non-aliasing.
- All 32-bit reads/writes are explicit little-endian byte operations; no casts/aliasing,
  no host-endian dependence, no allocation (caller-owned `ClactorsArray`).
- `+0x20` is explicitly declared a port-side back-pointer with no retail pin; the
  entity-index → render-slot mapping is explicitly declared unpinned and the module offers
  no reverse lookup (`clactors.h:33-49`, `:87-89`). This is disclosed, not invented.

**Audio cap**

- Direct decomp 107992-108030 confirms
  `*(uint *)(param_1*0xb0 + 0x28 + DAT_005253cc) & 0x4000000`; clear → `2 < uVar6`,
  set → `5 < uVar6`; both loops walk the 28-byte channel records at `DAT_006c9950`
  upward (7 dwords per slot, 32 slots) and stop matching `(emitter, loop)` channels when
  the counter exceeds the threshold. `engine_audio.c:23-31`, `:390-417` implement exactly
  this (ascending index, threshold 2/5 → 3/6 concurrent).
- Dedup precedes the cap and allocation (`engine_audio.c:379-388`), matching decomp.
- Provider is process-global static `fn`/`user`, passed the emitter index the provider
  already holds; `Shutdown` clears both; `NULL` restores the 3-cap.
- With no provider, the pre-existing 3-cap tests still pass; spawn/refresh/freeze/snd_pow
  tests all pass, so no regression.

**Menu**

- Options: `Controls, Audio, Video` in retail order plus lane Back (`menu.c:50-55`).
- Controls: 7 retail rows + Back; cvars `JOYSTICK`, `JoySensitivityX/Y`, `MOUSE`,
  `MouseSensitivityX/Y`, Remap parked (`menu.c:54-71`), matching `menu-ui.md:168-169`.
- Audio: 6 rows + Back; cvars `MIDI_ACTIVE`, `MIDI_VOLUME`, `CD_ACTIVE`, `CD_VOLUME`,
  `SND_ACTIVE`, `SND_VOLUME` (`menu.c:73-84`), matching `menu-ui.md:172-174`.
- Video: `GAMMA`, `BRIGHTNESS`, `CONTRAST`, `Blit Overlays` + Back; the two unnamed rows are
  explicitly omitted, `Blit Overlays` is a disclosed no-op (`menu.c:86-98`).
- `QUIT` and `RULE_SKILL n` are the exact §4.2 strings; no console call in the lane
  (`menu.c:224-238`).
- Pending command is cleared by `Init`/`Open`/`Move`/`Activate`/`Back`; `TakePendingCommand`
  copies to stable storage and clears, so it consumes once (`menu.c:123-128`, `:276-282`).
- Back/action navigation returns to the parent item index and closes correctly.

**Test runs (all green)**

| Harness | Result |
|---|---|
| `make -C src/engine/clactors/tests test` | 47 checks, 0 failures |
| `make -C src/engine/audio/tests test VPK=TC/TNP.VPK` | `audio_fake_test` 81/0, `audio_vpk_test` 18/0, `engine_audio_realtest` 103/0; exit 0 |
| `make -C src/engine/menu/tests test` | 45 checks, 0 failures |

The test assertions are real (`failures` drives a nonzero exit); the audited blocks would
fail on the regressions they name.

---

## Not verified

- **Out-of-lane edits / exact diff:** not checked, because the task forbids git operations.
  I can only confirm the lane files exist as scoped and that the engine build consumes them.
- **Big-endian host:** the byte-wise LE claim is correct by inspection; it was not executed
  on a big-endian target.
- **Retail display labels** for the four sensitivity rows, Main's omitted items, and the two
  unnamed Video rows: `menu-ui.md` does not pin them, so their exact retail text remains
  unverified (and the lane must not invent it).
- **Direct disassembly of every cited site:** I read the decomp body for SND_Play; the
  renderer/actor and menu offsets were checked against the analysis notes, not re-disassembled.

---

## Overstated

- **"cap6 test really exercises 6 survivors"** — it demonstrates 6 concurrent survivors,
  not that 6 is the cap; there is no 7th play (B-1).
- **"Controls item names/order (pinned)"** — the cvar names/order are pinned; the duplicated
  display labels "X Sensitivity"/"Y Sensitivity" are a port choice (C-1).
- **"Omissions disclosed"** — true for Video's unnamed rows, `Blit Overlays`, and Remap;
  not itemized for Main's Save/Load/Credits, Multiplayer's Dedicated Server, or Choose
  Protocol (C-2).
- **`CLACTORS_NO_ENTITY` "sentinel returned by GetEntity"** — false as written; the macro
  is unused and `GetEntity` returns 0 / `-1` for never-linked / bad slot (A-1).
