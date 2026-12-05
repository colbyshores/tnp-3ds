# Verification — HUD effects: PARTICLE / SCORE / WELCOME / PLAYERINFO / ACTIVEPULSE (uncommitted)

- **Subject:** uncommitted `src/engine/hud/hud_effects.h`, `hud_effects.c`,
  `tests/hud_effects_test.c` (HEAD `2810fc1` "reconstruction", working tree).
  Concurrent `hud_icons.*`, `hud_text.*`, `hud.c/.h`, `hud_player.c` edits are out of
  scope per the request. `engine_subsystems.c` is **not** modified (`git status`).
- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** — independent,
  adversarial, read-only pass. **No Ghidra.** Retail evidence is the read-only
  snapshot `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c` (and `fixups.txt`)
  plus the pinned notes `analysis/netcode.md` and `verification/netcode-audit.md`.
- **Date:** 2026-12-05.
- **Verdict: FAIL** — one blocking fidelity defect: the exposed ACTIVEPULSE bit
  test is **bit-reversed** (MSB-first) versus the pinned retail **LSB-first**
  `NET_BitTest`, and the test asserts the wrong convention. Everything else
  (PARTICLE store, SCORE table, WELCOME/PLAYERINFO notification, provider
  combine/reset) is faithful and bounds-safe.

---

## Commands run

| Check | Command | Result |
|---|---|---|
| HUD | `make -C src/engine/hud/tests check` | **89 checks, 0 failures — PASS** (`hud_effects`), player/selftest green |
| Net | `make -C src/engine/net/tests test` | 11 binaries, **415 checks, 0 failures** (`dispatch 85`, `net_effects 43`, `net_live 20`, …) |
| Scene | `make -C src/engine/scene/tests realtest` | **64 checks, 0 failures**, `render rc=5725 faces=5725` |
| Engine | `make -C src/engine -j4` | exit 0, relinked `tnp_engine` |
| Effects object | `make -C src/engine -B hud/hud_effects.o` | exit 0, no warnings |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| Headless | `./src/engine/tnp_engine --frames 3` | exit 0, 3 frames, mixer/provider up |
| Headless+data | `--vpk TNP.VPK --vpk MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 3` | exit 0, 3 frames, `drawn=5266 textured=5266` |

(The pre-existing `hud_icons.h` `-Wcomment` warning comes from the concurrent lane
and is not in scope.)

---

## Check 1 — PARTICLE 0x26 store/ring: PASS

- Ring `g_part[64]` (`hud_effects.c:136`); push logic (`:140-165`) is a correct
  drop-oldest: while `count<64` insert at `(head+count)%64`; when full overwrite
  `head` and advance it. `ParticleLine(i)` (`:170-176`) returns `NULL` for
  `i<0 || i>=count` and maps logical→physical via `(head+i)%64`. No out-of-bounds
  index is reachable. Reset clears `count`/`head` (`:347-348`).
- **No invented spawn:** `fx_particle` calls only `Hud_Effects_PushParticle`
  (`:397-402`); no scene/engine/FX call. The port scene API (`scene.h`) exposes
  world/sprite/entity rendering but **no particle container or spawn entry**, so
  the claim is accurate.
- Retail spawner evidence: `FUN_004878f0 @0x4878f0` = **15973 B, 23 callers**
  (`functions.csv:2005`), a top-level `switch(param_2 & 0xff)` with **49 distinct
  case labels 0…0x31** (`tnp_decompiled.c:117122-118272`), driving `FUN_004aed40`
  (rand) and emitting via `FUN_0048bb00` (`case 0` immediately calls it). Pool:
  `FUN_00487450` (`:116828`) `MM_Malloc(0x16000,"particle")` = **2048 records ×
  0x2c** (`0x16000/0x2c = 0x800`), free-list chained through `+0x24`. All numbers
  in the claim reproduce.
- `HUD_EFFECTS_PARTICLE_RING 64` is disclosed as a port retention bound, not a
  retail constant (`hud_effects.h:182,55-61`). (It numerically coincides with the
  64 `ptclethink` records, `0xb00/0x2c`, but that is not claimed as provenance.)

## Check 2 — SCORE 0x2c table: PASS (doc nit F1)

- `g_score[33]` keyed by wire `playerId`, update-in-place, first-free claim, and
  reject-new-when-full (`hud_effects.c:180-210`). All indices are the loop bound
  `HUD_SCORE_MAX`; no overrun. `HUD_SCORE_MAX = NET_DISPATCH_MAX_PLAYERS = 33`.
  Tests prove store, update-in-place, 33-slot fill, reject, and
  update-when-full (`hud_effects_test.c:322-360`).
- Retail evidence matches the shape: `FUN_0041b0f0 @0x41b0f0` (`:24274`) reads
  `MSG_RL` id and `MSG_RL` score; on an unknown node it warns, `P_SetPlayerNameSlot`
  + `SV_PlayerSlotIndex` and sets `+0x04`; it resolves the slot with
  `FUN_0044de00` (`SV_PlayerSlotIndex`, `netcode.csv:102`) and writes
  `(&DAT_006d4c3c)[slot * 0x4c] = score` — base `DAT_006d4c00`, field **+0x3c**.
- **+0x3c / stride units (F1, doc):** the record is `0x4c` **dwords = 0x130 B**
  (`FUN_0044da20` zeroes `0x9cc` dwords from `DAT_006d4c00` = 33×0x130; the dump
  loop steps `puVar2 += 0x4c` dwords to `<0x6d736c` = 33 records). So "+0x3c,
  stride 0x4c" is correct only if `0x4c` means dwords; the header omits the unit.
- **F2 (minor fidelity):** retail `CL_Score` also applies a **team-score delta**
  when `DAT_006c1760 != 0` (`P_TeamScoreForSlot`/`P_AddTeamScore`, `:24291-24303`).
  The port is a per-player score store only; correct given no team table, but not
  stated in the header.

## Check 3 — WELCOME 0x22 / PLAYERINFO 0x31 — PASS; ACTIVEPULSE 0x36 — **FAIL**

- WELCOME/PLAYERINFO: the provider signatures carry only header+count and
  count+n2 (`net_effects.h:187-189`); the callbacks store exactly those plus a seen
  flag (`hud_effects.c:413-429`), leaving the per-player arrays on
  `NetDispatch.welcome*` / `playerInfo*` (`dispatch.h:163-167,209-217`). Faithful
  notification; no duplicated store. Reset clears all six fields (`:355-361`).
- ACTIVEPULSE retail: `FUN_0041b6b0 @0x41b6b0` (`:24507`) reads `MSG_RB(0x48)` into
  `local_48[18]` (0x48 B) and loops `iVar3 0…0x1ff` (**512 records**) over
  `DAT_005253cc`, step `puVar2 += 0x2c` **dwords = 0xb0 B**; when
  `NET_BitTest(block,i)==0` it zeroes the 0xb0-byte record and writes the baseline
  (`+0x48..+0x58`, `+0x62=0xffff`). The 0x48 block, 512 records, and
  reset-on-clear are all reproduced in the claim.
- **D1 (blocking): bit order is inverted.** The mask table `DAT_004efd78` is
  **LSB-first** `{0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80}` — explicitly refuted
  as MSB-first in `verification/netcode-audit.md:21,189-193` and
  `analysis/netcode.md:155-158` ("no MSB-first table exists anywhere in the
  image"). `NET_BitTest(buf,i)` = `buf[i>>3] & (1 << (i&7))`. The new code does
  `(g_activepulse[index>>3] >> (7-(index&7))) & 1` (`hud_effects.c:275-281`), the
  header claims `0x80>>(index&7)` (`hud_effects.h:86-91`), and the test asserts
  `block[0]=0x80 ⇒ bit0` / `block[0]=0x01 ⇒ bit7` (`hud_effects_test.c:390-397`).
  That is bit-reversed within every byte: a future render lane using this
  accessor would reset the **wrong 512 render records**.
  Fix: `>> (index & 7)`; correct the header; fix the oracle (`0x80`→bit **7**,
  `0x01`→bit **0**, `block[1]=0x80`→bit **15**).
- **F3 (doc):** the same units slip as F1 — the render-record stride is `0x2c`
  **dwords = 0xb0 B**, not `0x2c` bytes (`hud_effects.h:85`). Doc-only (no render
  array is stored). Note the accessor permits bits 512…575; retail tests only
  0…511 — harmless while nothing consumes it.

## Check 4 — provider wiring / combine / reset: PASS (no clobber)

- `Hud_Effects_CombineProvider` copies the base then overwrites exactly the eight
  HUD slots — text, transition, newlevel **and the five new ones** — preserving
  `sound_start`/`sound_stop` from the audio provider (`hud_effects.c:304-320`).
  Test proves a base's sound pointers survive while every HUD slot is installed,
  and the NULL-base case (`hud_effects_test.c:240-259`).
- `engine_subsystems.c` is untouched; `AUD_Init` calls the helper
  (`:1079`) so the new slots are picked up automatically, drains once (`:977`), and
  `AUD_Shutdown` calls `Hud_Effects_Reset` (`:1094`) after clearing the provider.
  No clobber, no double-drain. (Stale comment at `engine_subsystems.c:550`
  still says "text/transition/newlevel"; harmless, outside this diff.)

## Check 5 — tests discriminate: PASS except the ACTIVEPULSE oracle

- PARTICLE: cap, drop-oldest survivor (3rd push) and newest, field fidelity, NULL
  event, out-of-range — genuinely discriminating (`:276-320`).
- SCORE: store, update-in-place, full-at-33, reject, update-when-full, entry
  order, out-of-range, NULL — discriminating (`:322-360`).
- WELCOME/PLAYERINFO: seen + header/count/n2 — adequate for notification-only.
- ACTIVEPULSE: bounds and raw-byte tests are good, but the bit-order assertion is a
  **false oracle** that locks in D1; it would not catch the retail convention.
  Minor gap: no partial/negative-`len` store test (the clamp at `:431-444` is
  correct by inspection).

## Findings summary

| ID | Severity | Finding |
|---|---|---|
| D1 | **blocking** | `Hud_Effects_ActivePulseBit` uses MSB-first (`0x80>>(i&7)`); retail `NET_BitTest` mask table is LSB-first (`1<<(i&7)`). Header + test assert the inverse. Fix code, header, oracle. |
| F1 | minor / doc | SCORE record stride is `0x4c` dwords (`0x130 B`); "+0x3c, stride 0x4c" omits the unit. |
| F2 | minor / fidelity | Retail `CL_Score` also applies a team-score delta when `DAT_006c1760 != 0`; not modelled or disclosed. |
| F3 | minor / doc | ACTIVEPULSE render-record stride is `0x2c` dwords (`0xb0 B`), not bytes. |

## Verdict

**FAIL.** PARTICLE (store/ring, no spawn), SCORE (keyed 33-slot table,
update/reject, `+0x3c` evidence), WELCOME/PLAYERINFO (notification only), and the
provider combine/reset are correct, bounds-safe, and covered; every requested suite,
the engine build, boundary, and both headless runs pass. The ACTIVEPULSE claim of
"MSB-first NET_BitTest" is refuted by the pinned LSB-first mask table, and the
shipped accessor reproduces the inverted convention (currently inert — no caller
yet), so this is a blocking correctness defect before any render lane builds on it.

Only this note was written.

---

# Re-verification after D1/F1 fixes — 2026-12-05 (second pass)

- **Verifier:** `litellm/deepseek-v4.1-flash`, variant **high** — read-only, no Ghidra.
  Same evidence base as above (`analysis/netcode.md`, `verification/netcode-audit.md`).
- **Verdict: PASS** — **D1 is resolved** and no behavioural defect remains. Three
  non-blocking documentation nits are listed below; none affect the code's behaviour.

## D1 — resolved

- **Code** (`hud_effects.c:276-281`): now
  `(g_activepulse[index >> 3] >> (index & 7)) & 1` — the pinned LSB-first
  `NET_BitTest` convention (mask table `DAT_004efd78 = {01,02,04,08,10,20,40,80}`;
  `verification/netcode-audit.md:21,189-193`). Correct byte index and mask.
- **Header** (`hud_effects.h:84-91,232-237`): now states LSB-first, byte
  `index>>3`, mask `1<<(index&7)`; prior MSB-first wording removed.
- **Oracle** (`tests/hud_effects_test.c:389-402`): `block[0]=0x81` (bits 0 and 7),
  `block[1]=0x01` (bit 8); asserts `bit0=1, bit1=0, bit7=1, bit8=1`, raw bytes
  `0x81/0x01`, and out-of-range rejection. This is the correct convention and would
  now catch a regression to MSB-first.
- **No consumer:** `Hud_Effects_ActivePulseBit` still has no production caller
  (grep of `src` outside tests finds only the definition/declaration); inert but
  now correct for a future render lane.

## Remaining effects — re-checked, unchanged and correct

- PARTICLE store/ring, SCORE table, WELCOME/PLAYERINFO notification, and provider
  combine/reset are byte-for-byte unchanged from the first pass and still pass.
- **F1 resolved:** `hud_effects.h:66` now reads "stride 0x4c dwords = 0x130 bytes".

## Residual non-blocking doc nits (comment/header only, no behaviour)

- **N1 — stale banner.** `hud_effects.c:258` still reads
  `/* ---- ACTIVEPULSE (0x36): raw block + pinned MSB-first bit test ---- */`,
  contradicting the corrected LSB-first body directly below it. Comment only; the
  implementation and tests are LSB-first.
- **N2 (was F2).** Retail `CL_Score` also applies a team-score delta when
  `DAT_006c1760 != 0` (`P_TeamScoreForSlot`/`P_AddTeamScore`); the header still does
  not mention it. No team table exists in the port, so the per-player store is a
  reasonable reduction — just undisclosed.
- **N3 (was F3).** `hud_effects.h:86` still says the ACTIVEPULSE render-record
  stride is `0x2c` without the unit; it is `0x2c` **dwords = 0xb0 bytes**. No render
  array is stored, so this is doc-only.

These three are documentation fidelity nits, not correctness defects; the
requested "no other defects" holds for behaviour.

## Commands run (this pass)

| Check | Command | Result |
|---|---|---|
| Effects test | `make -C src/engine/hud/tests hud_effects_test && ./src/engine/hud/tests/hud_effects_test` | **89 checks, 0 failures — PASS** (activepulse checks green) |
| Net | `make -C src/engine/net/tests test` | 11 binaries, **415 checks, 0 failures** |
| Engine | `make -C src/engine -j4` | exit 0, relinked `tnp_engine` |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| Headless | `./src/engine/tnp_engine --frames 3` | exit 0, 3 frames |

Note: the aggregate `make -C src/engine/hud/tests check` fails **only** in the
out-of-scope concurrent `hud_icons` lane (`placeholder interior stays clear
(hollow)`); `hud_effects` itself runs 89/0, so the effects test was run directly.

## Updated verdict

**PASS.** The first-pass FAIL is superseded: D1's bit order, header claim, and test
oracle are all LSB-first and agree with the pinned retail `NET_BitTest`. The
remaining effects are unchanged and correct, every requested suite/build/boundary
check passes, and the only outstanding items are the three comment/header nits
above. Only this note was edited.
