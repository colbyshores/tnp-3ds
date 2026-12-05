# Live stat snapshot + HUD wiring — adversarial verification

**Reviewer model:** `litellm/deepseek-v4.1-flash` (variant `high`).
**Date:** 2026-12-05.
**Scope:** the uncommitted "live stat snapshot/HUD" slice:
`src/engine/net/stat_live.c`, `src/engine/net/stat_live.h`,
`src/engine/net/stat.c`, `src/engine/net/stat.h`,
`src/engine/net/tests/stat_live_test.c`, `src/engine/net/tests/Makefile`,
`src/engine/engine_subsystems.c`/`.h` (`Engine_UpdateStatState`/`Engine_StatState`),
`src/engine/engine_frame.c` (post-tick refresh + HUD population), and `.gitignore`.
**Pinned source:** `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
(read-only). Ghidra workspaces and `/mnt/nas/Vaults` were not touched.
**Method:** source/decompile comparison, repository-wide offset/field searches, rebuild and
re-run of the shipped suites, engine build + boundary check, and cross-check against the
earlier `hud-player-state.md` audit. No new probe files were committed.

---

## Verdict summary

| # | Question | Verdict |
|---|---|---|
| 1 | Are the offsets/fields the snapshot reads the ones `FUN_0047b850` reads? | **PASS** — health/stat6/stat7/stats, item/weapon chain heads, per-entry key/count, and current entity indices all match. |
| 2 | Is the chain walk index→entity resolution correct? | **PASS** — resolves `FUN_00401310(index)` = `slot[index]`, reads `+0x58` key and `+0x2c` int16, follows `+0x138`/`+0x140`. |
| 3 | Does it set masks/arrays/current bit so `NetStat_Rebuild` yields correct current indices? | **PASS** — bit arrays and current bit reproduce `CL_StatInfo`'s rebuild; item test proves it distinguishes current-slot from current-bit. |
| 4 | Is the player lookup and per-frame lifecycle stale-free? | **PASS** — post-tick refresh; unpopulated path returns `NULL` and the HUD falls back to `Hud_FromPlayer`. |
| 5 | Is `Hud_State` fully initialised on both paths? | **PASS** — primary and fallback each set all five fields. |
| 6 | Are clamps attributed to the right stage? | **PASS WITH FINDING (F2)** — clamp lives in the client reader, not the writer; raw-vs-wire-short nuance is unreachable in practice. |
| 7 | Is non-single-bit key skipping a real data loss? | **PASS (disclosed, F3)** — retail ORs the full key but uses its msb; inventory keys are pinned single-bit. |
| 8 | Is `Hud_State.weaponIndex` populated consistently on both paths? | **FAIL-LATENT (F1)** — primary uses the bit position, fallback/doc use the raw `+0x58` key. Not drawn today. |
| 9 | Are the tests discriminating? | **PASS (weak spots, §Test coverage)** — 25 checks, but weapon current uses slot==bit and int16 sign/high-bit are untested. |

**Overall: PASS WITH FINDINGS.** The entity→stat mapping is correct against the pinned
decomp and the live path currently produces correct HUD values (health/ammo/armor). There is
one real latent inconsistency (F1, `weaponIndex` semantics) and documentation/edge-case
notes (F2–F6). Nothing here blocks the slice; the current engine output is correct because
`Hud_Draw` does not read `weaponIndex`.

---

## Mapping verification (decompile → port)

| Field | Decompile | Port | Match |
|---|---|---|---|
| health | `+0xec` int (`:107790`), sent `(short)` (`:107893`) | `E_HEALTH 0xec`, `stat_live.c:9,96` | yes |
| four stats | `+0xf4/f8/fc/100` (`:107796-107800`), sent `(short)` (`:107897-107900`) | `E_STAT_A..D`, `:12-15,97-100` | yes |
| stat6 | `+0xb8` (`:107878`) | `E_STAT6 0xb8`, `:11,101` | yes |
| stat7 / armor mask | `+0xb4` (`:107882`) | `E_ARMOR 0xb4`, `:10,102` | yes |
| item chain head | `*(int *)(iVar1 + 0x138)` (`:107818`) | `E_ITEM_CHAIN 0x138`, `:104` | yes |
| item entry next link | `*(int *)(iVar5 + 0x138)` (`:107842`) | `nextoff = E_ITEM_CHAIN`, `:78` | yes |
| item entry key | `*(uint *)(iVar5 + 0x58)` (`:107823-107824`) | `E_KEY 0x58`, `:20,70` | yes |
| item entry count | `*(short *)(iVar5 + 0x2c)` (`:107833-107835`) | `E_COUNT 0x2c`, `:21,74` | yes |
| current item | `*(int *)(iVar1 + 0x13c)` vs chain index (`:107838`) | `E_ITEM_CUR 0x13c`, `:107` | yes (entity index) |
| weapon chain head | `*(int *)(iVar1 + 0x140)` (`:107848`) | `E_WEAP_CHAIN 0x140`, `:107` | yes |
| weapon entry next link | `*(int *)(iVar5 + 0x140)` (`:107872`) | `nextoff = E_WEAP_CHAIN`, `:78` | yes |
| weapon entry key/ammo | `+0x58` / `+0x2c` (`:107853-107865`) | `E_KEY`/`E_COUNT`, `:73-74` | yes |
| current weapon | `*(int *)(iVar1 + 0x144)` vs chain index (`:107868`) | `E_WEAP_CUR 0x144`, `:108` | yes (entity index) |
| key→index | `FUN_0043e500(+0x58)` = highest set bit (`:52550-52558`) | `mask_bit()`, `:40-46` | yes |

Chain entries are resolved with `FUN_00401310(index)` and stored at `base + index * 0x1bc`
(`:107822,107852`); the port indexes `pool->slots[index]` (`stat_live.c:65`) — same mapping.
The current-slot comparison is against the **entity index** in the chain, not the key
(`:107838`, `:107868`), which `stat_live.c:75` reproduces (`cur == curslot`).

`FUN_0043e500` is the msb index (`:52550`), and the retail state stores the current as
`(char)uVar6` at `piVar2[0x35]`/`piVar2[0x23]` (`:107840`, `:107870`) — i.e. a bit position.
`stat_live.c:72` uses the same value for `currentItemBit`/`currentWeaponBit`.

---

## Chain walk / lifecycle review

- Bounded and cycle-safe: `cur` must be in `[0, ENTITY_MAX_SLOTS)` and `guard < ENTITY_MAX_SLOTS`
  (`stat_live.c:64`), the walk stops at the first non-present slot (`:68`), and a repeated link
  cannot loop forever. A 512-step bound exceeds any real chain.
- Signed count/ammo: `rawu(...) & 0xFFFF` reinterpreted as `int16_t` (`:74`) reproduces the
  decomp's `*(short *)(iVar5 + 0x2c)`.
- Full-state reset: `NetStat_Init` zeroes the struct and sets current bits/indices to `-1`
  (`stat.c:20-29`); the snapshot calls it first (`stat_live.c:89`), so a dead/bad/invalid slot
  never leaks a previous frame. `NetStat_Rebuild` recomputes `currentWeaponIndex`/
  `currentItemIndex` from the mask + current bit (`stat.c:31-57`).
- Frame lifecycle: `phase_server_update` (`engine_frame.c:298`) is the only `World_Tick` caller
  and runs at `:555`; `Engine_UpdateStatState()` runs at `:564`, after the tick and before
  `phase_render` (`:570`). The snapshot is post-tick. With no live player,
  `Engine_UpdateStatState` re-`Init`s and clears `g_stat_populated` (`engine_subsystems.c:944-947`),
  so `Engine_StatState()` returns `NULL` (`:950-953`) and the HUD uses `Hud_FromPlayer`
  (`engine_frame.c:431-433`) instead of a stale frame.
- `Hud_State st` is completed on both paths (`engine_frame.c:426-430`, `hud_player.c` fallback),
  so there is no uninitialised field read.
- `Engine_UpdateStatState` gates on `Entity_IsLive`, which is exactly `Entity_IsPresent`
  (`entity.c:757-761`), matching the presence test inside the snapshot.

---

## Findings

### F1 — Latent correctness: `Hud_State.weaponIndex` means two different things

The primary path sets `st.weaponIndex = ss->currentWeaponBit` (`engine_frame.c:430`), i.e. the
**bit position** (e.g. key `0x4` → `2`). The fallback (`Hud_FromPlayer`) and the header contract
define `weaponIndex` as the **raw `+0x58` key** (`hud_player.h:20-21`; fallback reads `raw(+0x58)`).
So the same field is `2` on the primary path and `4` on the fallback for the same weapon.

- **Location:** `src/engine/engine_frame.c:430` vs `src/engine/hud/hud_player.h:20-21`.
- **Reachability today:** none visible. `Hud_Draw` (`hud.c:216-241`) draws ammo/health/armor
  only and never reads `weaponIndex`, so no current frame shows the wrong value.
- **Reproduction (by inspection):** a player whose current weapon entry has key `0x4` yields
  `weaponIndex=2` from the snapshot but `weaponIndex=4` from `Hud_FromPlayer`.
- **Effect when the weapon icon path lands:** an icon selected off `weaponIndex` would pick the
  wrong weapon (off by the log2 factor), and would disagree with the fallback path.
- **Fix (cheap):** set `st.weaponIndex = (ss->currentWeaponIndex >= 0)
  ? ss->weaponList[ss->currentWeaponIndex] : -1;` (the raw key), or redefine the field/doc as a
  bit index on both paths. **Severity Low (latent):** no drawn output depends on it yet.

### F2 — Info: clamps are the client reader's, not the writer's; no wire-short truncation

`stat_live.h:10-11` attributes the `0..999` / `0..2000` clamps to `FUN_0047b850`. The writer
only stores/sends the raw int cast to `(short)` (`:107790,107893`, `:107796-107800,107897-107900`);
the `clamp` is applied by the client at `CL_StatInfo` (`:24356` health, `:24362` stats). The port
clamps its raw int (`stat_live.c:96-100`), so it differs from the wire for values outside
`int16_t` (e.g. health `40000`: port `999`; retail `(short)40000 = -25536` → `0`). Normal health
is `0..999`, so this is unreachable in practice and matches the earlier F5 in
`hud-player-state.md`. **Action:** cite `FUN_0041b220`/CL_StatInfo for the clamp, or note the
int16 truncation explicitly.

### F3 — Info (disclosed): non-single-bit keys are skipped

Retail ORs the whole key into the mask and uses its msb for the index
(`:107825-107835`, `:107855-107865`). The port skips any non-single-bit key
(`stat_live.c:71`, comment `:56-57`, tested `stat_live_test.c:176-186`). This is disclosed and
safe for well-formed inventory: `FUN_0043dba0` compares `+0x58` to `1 << bit` (`:51882`), i.e.
inventory keys are single-bit class masks, and `FUN_0043e500`'s msb is the class index. No
evidence of a legitimate multi-bit inventory key was found.

### F4 — Info: current index is reset to `-1`; retail leaves it stale

`NetStat_Rebuild` resets `currentWeaponIndex`/`currentItemIndex` to `-1` each pass
(`stat.c:38-39`) and then recomputes them. Retail's rebuild loop only resets the counters
(`DAT_005258c0[0x36]=0`, `[0x78]=0`, `:24470-24471`) and writes `[0x37]`/`[0x79]` only on a
match (`:24481`, `:24490`), so retail keeps the previous index when the current bit is not in
the mask. The port's reset is more self-consistent for a statbar snapshot and is pre-existing
in `stat.c`, not introduced by this slice. Not a defect; noted as a deliberate divergence.

### F5 — Info: snapshot is full-state, not the retail per-frame delta

The retail writer updates at most one changed count/ammo element per chain per frame (guarded by
`uVar8 & 0x10000000` / `0x2000000`, `:107832-107836`, `:107862-107866`) after packet shaping.
The live snapshot recomputes the whole chain every frame (`stat_live.c:104-109`). That is the
correct input for a HUD (no wire/delta semantics), but it is not a byte-for-byte reproduction of
`FUN_0047b850`'s delta output. Informational only.

### F6 — Info: single-player mapping vs retail's 0x21-client loop

`FUN_0047b850` iterates up to `0x21` client slots and uses each slot's actor (`:107785-107792`).
`Engine_UpdateStatState` maps the one designated local player slot
(`engine_subsystems.c:938-942`). Correct for this port's single-player HUD; it does not model
multi-client/spectator stat records. Out of scope, disclosed.

---

## Test coverage assessment

`make -C src/engine/net/tests test` → all suites green:
`stat_live: 25 checks, 0 failures` (plus huffman 33, sizebuf 27, transport 42, reliable 37,
entity_delta 47, stat 14, dispatch 13 — all 0 failures).

The 25 checks are mostly discriminating:

- health `5000 → 999` and `-5 → 0` exercise both clamps (`:58,67`); stats clamp `3000→2000`,
  `-5→0` (`:59`).
- `stat6` vs `stat7` read different offsets (`:61-62`); armor mask `5` → 2 pieces.
- weapon mask/ammo/list/index come from `+0x140` chain entries (`:85-91`); `currentWeaponIndex==1`
  proves the ordered-list lookup.
- item current `I1` is **slot 4, key bit 1** (`:106,111,114`), so this test *does* distinguish
  current-**slot** matching from current-**bit** matching — a wrong `bit==slot` test would leave
  `currentItemIndex == -1`.
- dead/invalid slots (`:119-130`), off-chain current (`:146-148`), a 2-node cycle (`:163`),
  out-of-range heads (`:174`), and the non-single-bit skip (`:186`) all terminate and assert.

Gaps (none blocking):

1. **Weapon current is non-discriminating for slot-vs-bit.** `W2` is slot `2` *and* key bit `2`
   (`:79,82,87`), so that check alone would pass either interpretation. The item case
   (`I1` slot 4 / bit 1) is the one that actually discriminates; keep it as the guard.
2. **Signed int16 chain values untested.** All counts/ammo are positive (`42,7,3,5,9`); a
   regression that read `+0x2c` as unsigned would still pass. `hud_player_test` covered `-3`,
   this suite does not.
3. **Bit 31 / high keys untested.** `mask_bit`, mask shifting, and count arrays at index 31 are
   not exercised.
4. **Guard magnitude untested.** Only a 2-node cycle is used; a too-small bound (e.g. 3) would
   still pass. A chain longer than the claimed 512 bound is not tested.
5. **Linked-but-not-present entry untested.** The walk breaks on the first non-present slot
   (`:68`); no case links a free slot.
6. **Re-init of arrays not asserted.** The dead-slot test checks health/stat7/masks/indices but
   not that `weaponAmmo`/`itemCount` are cleared after a previously populated call.

---

## Build / run evidence

- `make -C src/engine/net/tests test` → exit 0; per-suite totals above, no failures.
- `make -C src/engine` → exit 0; relinked `tnp_engine` with `net/stat_live.o` (no warnings in
  the captured compile line).
- `make -C src/engine boundary` → `PAL boundary OK`.
- Earlier headless run (`--frames 2 --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM'`)
  exited 0 and logged player spawn health 599, consistent with the snapshot reading `+0xec`.

---

## Disclosure / scope note

- Only this file was written by the verifier. No source, Ghidra, or vault file was modified.
- The working tree also contains an **unrelated** `src/engine/physics/physics.c` change
  (PD-P1 hull support radius, `phys_support`). It is outside this audit's subject and was not
  reviewed here; it is not part of the stat snapshot slice and should be attributed to its own
  change, not to this one.
