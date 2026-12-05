# HUD player-state parity — adversarial verification

**Reviewer model:** `deepseek-v4.1-flash` (variant `high`).
**Date:** 2026-12-05.
**Scope:** `src/engine/hud/hud_player.h`, `src/engine/hud/hud_player.c`,
`src/engine/engine_frame.c` (HUD wiring only), the `Hud_State.armorMask` addition in
`src/engine/hud/hud.h`, and `src/engine/hud/tests/hud_player_test.c`.
**Pinned source:** `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
(read-only). Ghidra workspaces and `/mnt/nas/Vaults` were not touched.
**Method:** source/decompile comparison, repository-wide offset searches, rebuild +
re-run of the shipped tests, headless engine run, and a throwaway adversarial probe under
`/tmp/kilo` (not added to the repository). Only this report was written.

---

## Verdict summary

| # | Question | Verdict |
|---|---|---|
| 1 | Does `Hud_FromPlayer` read the offsets the port claims? | **PASS** — every claimed offset matches the decomp. |
| 2 | Is health clamped to 0..999? | **PASS** — matches `FUN_0042c260` clamp (0, 999). |
| 3 | Is armor read as a mask from `+0xb4` and clearly labelled a numeric placeholder? | **PASS** — mask read; placeholder disclosed in `hud_player.h` / `hud.h`. |
| 4 | Is the current weapon/ammo read safely from `+0x144` (+0x58 / +0x2c)? | **PASS WITH FINDING** — bounds/presence guarded, but chain membership is not verified (F1). |
| 5 | Is the live wiring per-frame and free of stale state? | **PASS** — local `Hud_State` rebuilt each render from `Engine_FindPlayerSlot()`. |
| 6 | Are `--hud` dump values disclosed as placeholders? | **PASS (weak)** — labelled `(prototype)` in help; no inline comment at the literals. |
| 7 | Any unpinned claim in the subject files? | **PASS** — four shorts/stat[6]/stat[8]/stat[0x10]/items are documented context, not carried in `Hud_State`. |
| 8 | Are the tests discriminating per field? | **PASS** — 12 checks, each field mutated independently; minor coverage gaps only. |

**Overall: PASS WITH FINDINGS.** The mapping is correct against the pinned decomp and no
current code path produces a wrong HUD value. The findings are one forward-looking
correctness risk (F1) and documentation/edge-case notes (F2–F5); none is a blocking
divergence today.

---

## Mapping verification (decompile → port)

| Field | Decompile | Port | Match |
|---|---|---|---|
| health | `*(int *)(iVar1 + 0xec)` → `piVar2[0]` (`tnp_decompiled.c:107790`) | `E_HEALTH 0xec`, `hud_player.c:8,50` | yes |
| four stat shorts | `+0xf4/0xf8/0xfc/0x100` → `piVar2[1..4]` (`:107796-107800`) | not carried in `Hud_State` | n/a (documented only) |
| armor mask | `*(int *)(iVar1 + 0xb4)` → `piVar2[7]` (`:107882`) | `E_ARMOR 0xb4`, `:51` | yes |
| stat[6] | `*(int *)(iVar1 + 0xb8)` → `piVar2[6]` (`:107878`) | not carried | n/a (documented only) |
| weapon chain | `*(int *)(iVar1 + 0x140)`, entries `+0x58`, `+0x2c` (`:107848-107865`) | `E_WEAP_CUR 0x144`, `E_KEY 0x58`, `E_COUNT 0x2c` | yes |
| current weapon | `iVar3 == *(int *)(iVar1 + 0x144)` inside the `+0x140` walk (`:107868`) | `E_WEAP_CUR 0x144`, `:55` | yes (see F1) |
| item chain/current | `+0x138` walk, `+0x13c` current (`:107818,107838`) | not carried | n/a |

The `+0x144` identity is the pivot claim, and it is pinned: the decomp walks the weapon
chain from `+0x140`, resolves each chain index with `FUN_00401310`, and marks the entry that
equals `*(int *)(iVar1 + 0x144)` as current (`:107868`). `+0x144` is therefore the current
weapon's **entity index**, not an inventory key. `hud_player.h:18` states this correctly.

`FUN_0042c260` is a plain `clamp(v, lo, hi)` (`:36463-36478`); the port's `clamp(...,0,999)`
matches the health use at `:24356`. The client clamps stats `1..4` to `0..2000` at `:24362`,
which the port does not consume — consistent with `Hud_State` not carrying them.

Retail has **no numeric armor field**. The only `%03d`/`%02d` format uses are ammo
(`:25441`), health (`:25460`), weapon-list ammo (`:25539`), and two `%02d` fields
(`:25599,25752`) — none formats `stat[7]`. Armor is an icon path (`FUN_0041ff20` reads the
`+0x1c` mask and resolves `TranslateArmorToPDDAnim`, `:27689-27700`). The port's popcount
armor is correctly labelled a placeholder.

---

## Findings

### F1 — Low: `+0x144` is trusted without weapon-chain membership

`Hud_FromPlayer` treats any present slot at `+0x144` as the current weapon and reads its
`+0x58`/`+0x2c` (`hud_player.c:54-63`). Retail only selects `+0x144` while walking the
`+0x140` chain (`tnp_decompiled.c:107848-107868`), so a `+0x144` value that points at a
present entity outside the chain diverges: the port reports that entity's key/ammo, retail
would report none.

- **Location:** `src/engine/hud/hud_player.c:54-63`.
- **Reachability today:** none. `+0x144` is initialized to `-1` by `Entity_Init` and no
  port code writes it (`grep` over `src/engine` finds only the HUD reader and `entity.h`
  definitions). Inventory-chain construction is explicitly a later slice
  (`entity.c:730`). The weapon branch is currently exercised only by the test.
- **Reproduction (probe, `/tmp/kilo`, not committed):** populate a live player's `+0x144`
  with a live non-weapon entity that has `+0x58=7` and `+0x2c=42`; `Hud_FromPlayer` returns
  `weaponIndex=7, ammo=42` even though that entity is not in the player's `+0x140` chain.
- **Effect when inventory lands:** a recycled/stale slot would show another entity's ammo.
  Guard is cheap: walk `+0x140` and match `+0x144`, or maintain the invariant on destroy.
- **Severity is Low, not blocking:** current live output is `weaponIndex=-1, ammo=0`, which
  is correct for a port with no inventory yet.

### F2 — Info: `entity.h` still calls `+0x144` "meaning UNKNOWN"

`src/engine/entity/entity.h:187,245` labels `ENTITY_O_144` as "value PINNED … meaning
UNKNOWN", which now contradicts the pinned identity in `hud_player.h:18` (current weapon
entity index). Not a defect in this slice; flagging so the offset ledger is reconciled with
the decomp evidence at `tnp_decompiled.c:107868`.

### F3 — Info: armor popcount counts all 32 bits; retail tests six table bits

`popcount32(raw(+0xb4))` (`hud_player.c:20-25,52`) counts every set bit, while
`FUN_0041ff20` only tests the six entries of `DAT_004ee908` against the mask
(`tnp_decompiled.c:27689-27700`). A value with bits above bit 5 set would yield armor > 6 in
the port but at most six retail icons. It is a disclosed placeholder, and `+0xb4` is expected
to use only the low six bits, so this is informational; masking to `0x3f` would tighten it.

### F4 — Info: `hud/README.md` still says numeric armor is "correct"

`src/engine/hud/README.md:70-77` asserts the numeric `%03d` armor is correct "(reference
shows 80)", while `hud_player.h:14-16` and `hud.h:131-132` now correctly call it a
placeholder. The decomp has no numeric armor draw (see above). The subject files are
consistent and honest; the adjacent README is stale and should be aligned when it is next
edited. Out of scope here.

### F5 — Info: health clamp does not model the 16-bit wire wrap

Retail transmits health as `(short)` (`MSG_WS`, `tnp_decompiled.c:107893`), so the client
would clamp a wrapped value; the port clamps the raw entity int (`hud_player.c:50`). For
health in `[32768, 65535]` the two differ (retail 0, port 999). Normal health is `0..999`,
so this is unreachable in practice; noted only for completeness.

---

## Test coverage assessment

`make -C src/engine/hud/tests check` → `hud_player: 12 checks, 0 failures`.

The shipped checks mutate one field at a time and are discriminating, not merely non-crashing:

- `health from +0xec` (599) would fail if a wrong offset or default were read.
- `ammo from current weapon +0x2c` (42) vs `weapon key from +0x58` (7) would fail on a
  swapped-offset read.
- `ammo is a signed short` (-3) distinguishes sign-extension from unsigned/zero handling.
- `health clamps to 999` (5000 → 999) exercises the upper clamp.
- `dead weapon yields none`, `bad slot zeroes the state`, and `NULL pool zeroes the state`
  exercise the degenerate guards.
- `armor mask + popcount` (5 → mask 5, armor 2) distinguishes mask from count.

Gaps (none blocking):
1. `bad slot zeroes the state` checks `armor == 0` but not `armorMask == 0`; a regression
   that zeroed `armor` while leaving `armorMask` stale would pass.
2. No shipped case for negative health (lower clamp) or for the non-chain/recycled-slot case
   that exposes F1; the first was confirmed by probe, the second is exactly F1.
3. Empty-coverage note: the weapon path is dead in the live engine today (no writer of
   `+0x144`), so the 12 checks are the only execution of that branch.

---

## Build / run evidence

- `make -C src/engine/hud/tests check` → `PASSED (0 failures)` (selftest) and
  `hud_player: 12 checks, 0 failures`.
- `make -C src/engine` → exit 0, `Nothing to be done for 'all'`; `tnp_engine` contains
  `Hud_FromPlayer`.
- `make -C src/engine boundary` → exit 0, `PAL boundary OK`.
- `hud_player.c` compiled standalone with warnings → exit 0, no warnings.
- `./src/engine/tnp_engine --frames 1` → exit 0; `Hud_FromPlayer` called at
  `engine_frame.c:420` on a fresh local `Hud_State` each render, `pslot` from
  `Engine_FindPlayerSlot()` (same slot used by input/camera, `engine_subsystems.c:760`).

---

## Disclosure check (task item 6)

- The four stat shorts, `stat[6]`, `stat[8]`, `stat[0x10]`, and the item-chain mapping are
  **not** fields of `Hud_State` and are not computed by `Hud_FromPlayer`. `hud_player.h`
  lists them as context for the pinned stat record; it does not claim the HUD carries them.
  No unpinned claim is made.
- Armor numeric is explicitly a placeholder: `hud_player.h:14-16` ("PORT DECISION:
  Hud_State.armor is a numeric placeholder … carries the number of set armor bits") and
  `hud.h:131-132`.
- `weaponIndex` is explicitly the raw `+0x58` key, not retail's `FUN_0043e500`-translated
  sprite index (`hud_player.h:17-18`). Correct: retail stores `(char)uVar6` at
  `piVar2[0x23]` where `uVar6 = FUN_0043e500(+0x58)` (`tnp_decompiled.c:107853,107868`).
- `--hud` dump path (`engine_main.c`) still hardcodes `health=999, ammo=22, armor=80,
  armorMask=0, weaponIndex=-1`. Help labels it `(prototype)`; the literals have no adjacent
  explanatory comment (the previous comment was removed), so disclosure is present but weak.
