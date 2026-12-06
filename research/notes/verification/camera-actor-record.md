# Camera actor record — adversarial verification

- **Date:** 2026-12-06
- **Verifier model:** `litellm/deepseek-v4.1-flash` (`variant: high`), standard adversarial verifier
- **Scope:** the uncommitted camera/CLACTORS diff (`src/engine/camera/camera.h`,
  `src/engine/engine_frame.c`, `src/engine/clactors/clactors.c` + header,
  `src/engine/camera/tests/camera_transport_test.c`,
  `src/engine/clactors/tests/clactors_test.c`).
  The unrelated HUD changes are out of scope and were not audited.
- **Method:** read-only source/test/decomp inspection, headless runs, gdb on the built
  binary, and two out-of-tree mutation builds in `/tmp/kilo/camaudit2`, `/tmp/kilo/camaudit3`.
  No Ghidra. The only workspace file written is this note.
- **Verdict:** **KEEP WITH FINDINGS (do not revert).** The change is a real fix for the
  prior player-record clobber and the camera predicate is faithful. It is **not** a
  completed "persistent record" transport: the per-frame `Clactors_SyncAll()` clears the
  record's `present|camera` flags after the view reads them, and a reservation failure is
  masked by the production fallback. Commit is acceptable for the functional fix, but the
  header's "pinned route" wording overstates what is currently proven, and two fixes/tests
  should land before the next step is built on it.

---

## 1. Camera flag bit 30 — confirmed

- `Camera_Init` sets `self[71] |= 0x40010060`; bit 30 = `0x40000000`
  (`research/notes/analysis/camera-pcode.md:36`). `0x80000000` is set and bit 29 is clear.
  `0x60` is bits 5/6 (tilt state); `0x10000` is bit 16. The delta mirror clears/sets
  `0x40000000` as tilt crosses the threshold and ORs `0x80000000`
  (decomp `FUN_00415c70` render-flag block, observed at decomp ~24658–24705; the source
  `camera-pcode.md` cites the equivalent range).
- `CLACTORS_FLAG_CAMERA = 0x40000000` (`clactors.h:36`), mirrored by
  `Clactors_SyncEntity` from entity `+0x11c` (`clactors_entity.c:53`). Match.
- `Clactors_FindCameraSlot` and `Clactors_SyncAll` use the same predicate
  (`present && camera`); `camera_reserve_slot` uses `Entity_IsLive`, which delegates to
  `Entity_IsPresent` (`entity.c:757` → `entity.c:405`, flags `& 0x80000000`). So the
  reservation collision test and the sync predicate are identical. Match.

## 2. Retail selection — confirmed; citation drift noted

`FUN_00414ff0` (snapshot `tnp_snapshot_v2/decomp/tnp_decompiled.c`, observed at
**19135–19148**): if cached `DAT_004ed454` is invalid (its `+0x28` lacks
`present`/`camera`), reset to `-1` and scan `puVar8 = DAT_005253cc + 0x28`, stride
`puVar8 += 0x2c` words (= `0xb0` bytes), bound `iVar7 < 0x200` (512), break on
`(flags & 0x80000000) && (flags & 0x40000000)`, then cache `DAT_004ed454`. The port's
`Clactors_FindCameraSlot` (`clactors.c:209`) is the faithful low-to-high equivalent.

**Doc nit:** the diff's "decomp 19223–19244" does not contain this scan in the snapshot
I read; in this file the scan is at 19135–19148 and 19223 falls inside the next function
(`FUN_00415330`). The predicate/stride/bound/cache are correct; only the line citation is
shifted. Correct the citation before relying on it in another audit.

## 3. Dedicated slot and the gdb evidence

`camera_actor_step` reserves a free CLACTORS slot (`camera_reserve_slot`,
`engine_frame.c:295`) and writes `present|camera` plus the actor pitch/yaw there
(`engine_frame.c:360–365`; angles as **raw radians**). `phase_render` reads that slot
before `Engine_SyncClactors()` (`engine_frame.c:764–771`).

On `MAPS/COMPANY.VBM`, breakpoint at `Engine_SyncClactors` (`./tnp_engine --vpk
../../TC/TNP.VPK --vpk ../../TC/MAPS.VPK --map MAPS/COMPANY.VBM --frames 2`, cwd
`src/engine`):

| observation | value |
|---|---|
| `g_cam_slot` / `g_player_slot` | `511` / `258` |
| camera record `+0x10` pitch (before) | `0.436332` (= 25° in radians) |
| `g_cam_view_pitch_applied` | `-65` |
| slot 511 flags **before** sync | `0xC0000000` (`present|camera`) |
| slot 511 flags **after** sync | `0x00000000` |
| slot 511 pitch **after** sync | `0.436332` (angles are not cleared) |
| player slot 258 flags | `0x8C0804AB` (entity flags; **no camera**) |
| player slot 258 pitch / yaw | `0.0` / `0.0` |
| camera record `+0x20` back-pointer / model handle | `0` / `0` |

The player record is untouched — the prior F4 clobber is fixed. The camera record is
distinct and is not the player slot. The camera record is not linked to an entity
(`+0x20 = 0`); no current consumer reads that field for the view (audio indexes the
record directly and never dereferences `+0x20`).

## 4. Sync-cleared flag lifetime — the main design finding

`Clactors_SyncAll` → `Clactors_SyncEntity` sets **flags 0** for any slot whose entity is
not present (`clactors_entity.c:56`). The camera slot has no entity, so the
`present|camera` flags written by `camera_actor_step` are cleared *after* the view read,
every frame. On the inspected frame the flags go `0xC0000000 → 0x00000000` while the
pitch survives at `0.436332`.

Why the view is still correct:

1. `phase_render` reads the record's pitch by `g_cam_slot` **before**
   `Engine_SyncClactors()` (`engine_frame.c:764` before `:771`).
2. The read does not test the `camera` bit; it only reads the angle.
3. `camera_actor_step` re-asserts the flags every frame before the next read.

So this is **not** a functional view regression. It is a fidelity/robustness gap: the
record is `present|camera` only in the window `[camera_actor_step, Engine_SyncClactors)`,
not a persistent retail-style record. Any future consumer that reads the record flags
after sync (health/audio/scan) would see an unflagged slot, and `Clactors_FindCameraSlot`
called after sync would return `-1`. The header's claim that the transport "is the
pinned route" is therefore stronger than the implementation supports; the *predicate* is
pinned, the *persistent record* is a port invention.

Cheap fixes (any one): re-assert the camera flags after `Engine_SyncClactors()` when
`g_cam_slot >= 0`; skip the reserved slot in `Clactors_SyncAll` (pass it in); or document
the transient flag lifetime and stop calling the record persistent. A test should run
`camera_actor_step` → `Engine_SyncClactors` and assert the record still behaves as
intended.

## 5. Reservation failure is invisible in production

`camera_actor_step` only writes when `g_cam_slot >= 0`; on a `-1` reservation it leaves
the slot alone and `phase_render` falls back to `g_cam_view_pitch_deg` (also 25°, view
`-65`). Out-of-tree mutation builds in `/tmp` (headless trace prints
`... view_pitch=... faces=...`):

| build | reservation | record pitch write | view pitch | faces |
|---|---|---|---|---|
| real tree | works (511) | `0.436332` | **-65** | **5266** |
| A `/tmp/kilo/camaudit2` | returns `-1` | none | **-65** | **5266** |
| B `/tmp/kilo/camaudit3` | works | forced `0` | **-90** | **5809** |

- A is **identical** to the real output: the real trace cannot distinguish "reserved and
  read correctly" from "reservation failed and the fallback produced the same -65".
  The transport is still load-bearing *when the slot exists* (B changes the view), so the
  prior write-removal mutation is still caught; the new failure mode (no reservation) is
  masked.
- This is an observability/fidelity finding, not a view bug: the fallback deliberately
  keeps the calibrated pitch. It should be explicit (log/trace/assert a "no camera
  record" state) or covered by an engine-level test, otherwise the next "transport
  works" claim is unfalsifiable from the trace.

## 6. Reserve correctness and lifecycle

- **Bounds:** scans `511..0`; `ENTITY_MAX_SLOTS == CLACTORS_MAX_SLOTS == 512`
  (`entity.h:102`), so `pool->slots[i]` is in range. Skips the player slot and
  `Entity_IsLive` slots; returns `-1` when every non-player slot is live.
- **Reuse/collision:** keeps `g_cam_slot` if it is `>= 0`, not the player slot, and not
  live; otherwise re-reserves. If an entity later takes the slot,
  `Clactors_EntitySpawned` overwrites it and the next frame re-reserves. No dual camera
  record is reachable in the code (single `g_cam_slot` + one scan).
- **Exhaustion:** `-1` → no write → fallback `-65`. Graceful, but see §5.
- **Back-pointer:** `+0x20 = 0`, model handle `0`; the record is unlinked. No current
  consumer; note as residual fidelity, not a bug.
- **Lifecycle:** `g_cam_slot` is static and not reset by `ENT_Init`; it self-heals on the
  first `camera_actor_step` (revalidate or re-reserve), so there is no stale slot between
  maps. `g_cam_angle_ready` is likewise not reset — pre-existing (see
  `camera-escalation.md` F4), not introduced here. If reservation fails, the
  `>= 0` guard prevents a write to `-1`/511.

## 7. Tests and regression evidence

| test | result |
|---|---|
| `make -C src/engine/camera/tests test` | 105 checks, 0 failures |
| `make -C src/engine/camera/tests/transport test` | 45 checks, 0 failures |
| `make -C src/engine/clactors/tests test` | 75 checks, 0 failures |
| clactors entity-sync test | 22 checks, 0 failures |
| `make -C src/engine/render/tests check` | 104 checks, 0 failures |
| `make -C src/engine boundary` | `PAL boundary OK` |
| `./tnp_engine --frames 5` (no map) | exit 0 |
| `git diff --check` | `DIFFCHECK_OK` |

Headless `COMPANY.VBM`, 3 frames: player `(960, -824, 48)`, camera `(960, -824, 432)`,
yaw `-90`, tilt `25`, applied view pitch `-65`, faces `5266` — unchanged from the
pre-change baseline (no position/yaw/FOV/listener movement). Player record remains
`pitch 0 / yaw 0`.

Test gaps that still matter:

- The transport test writes a **hard-coded** `cam_slot = 500` and calls the record
  writer directly; it does not call `camera_reserve_slot` or `camera_actor_step`. There
  is no test for player-slot skip, live-entity skip, exhaustion (`-1`), or re-reserve.
- The test's `copy_only_view_pitch` models "no record" as pitch `0` → `-90`, but
  production's no-reservation path reads `-65`. Test 5's "no record → -90" is therefore
  not the production fallback.
- Test selection uses `Clactors_FindCameraSlot`; production reads `g_cam_slot`. The
  "faithful scan" is covered as a helper, not as the executed path.
- No test runs the `camera_actor_step → Engine_SyncClactors` sequence, so the §4 wipe is
  untested and invisible.

## 8. Findings and verdict

| id | severity | finding | evidence | action |
|---|---|---|---|---|
| **C1** | **Medium (latent)** | `Clactors_SyncAll` clears the camera record's `present|camera` flags after the read each frame; "persistent record" is only true in a narrow window. | §4 gdb: `0xC0000000 → 0x00000000`, pitch `0.436332` preserved; `clactors_entity.c:56`; `engine_frame.c:764` before `:771`. | Re-assert after sync, skip the reserved slot, or document transient lifetime; add a sequence test. |
| **C2** | **Medium (observability)** | Reservation failure (`g_cam_slot < 0`) is masked by the `-65` fallback; the trace cannot tell "record read" from "fallback". | §5 mutation A == real (`-65`, faces `5266`); B (`pitch 0`) == `-90`, `5809`. | Make the no-record state visible (trace/log/assert) or engine-test the reserve path. |
| **C3** | **Low (coverage)** | `camera_reserve_slot` (static) and the engine glue are untested; transport test uses a fixed slot and calls the writer directly. | §7; `camera_transport_test.c:96,105,168`. | Add tests for skip/exhaust/re-reserve and read-after-sync. |
| **C4** | **Low (test/doc fidelity)** | Test models no-record as `-90`; production fallback is `-65`. Tests use `FindCameraSlot`; production uses `g_cam_slot`. | `camera_transport_test.c:192–197`; `engine_frame.c:764`. | Align the test with production or note the helper-only scope. |
| **C5** | **Low (doc)** | Decomp citation `19223–19244` is shifted; scan is at 19135–19148 in this snapshot. | §2. | Correct the citation. |
| **C6** | **Low (fidelity)** | Camera record is unlinked (`+0x20=0`), model handle `0`; only `present|camera`, not the entity's full `0x40010060`. | §3 gdb. | No consumer today; document as residual. |
| **C7** | **Low (lifecycle)** | `g_cam_slot`/`g_cam_angle_ready` are not reset by `ENT_Init`; they self-heal, but the reset is implicit. | §6; `entity.h`/`entity.c` `ENT_Init`. | Optional `ENT_Init` reset or comment. |

**Resolved by this change:** prior F4 (camera writes clobber the console player's
CLACTORS angles) — player `pitch/yaw = 0/0` while the camera record holds `0.436332`.
Prior F3 (unused `check()` helper) — `check()` is used (`camera_transport_test.c:97,155`).
Prior F1 wording (mode ambiguity) — the source now says "DEDICATED-RECORD"; the header's
"pinned route" still overstates §4, so F1 is only partially closed. Prior F2
(production glue untested) remains and is sharpened by C2/C4.

**Verdict: KEEP WITH FINDINGS — do not revert.** The change is a genuine improvement
(no player clobber), the `present|camera` predicate and 512-slot scan are faithful, and
there is no measured position/yaw/FOV/faces regression. Commit is acceptable for that
fix, but it should not be described as a complete or persistent retail transport until
C1 is fixed (or explicitly documented) and C2 has an engine-level discriminator. The
unrelated HUD edits remain out of scope.

---

## Re-audit — 2026-12-06 (post entity-transport change)

**Scope.** Re-audit C1/C2 against the current tree, read-only, after the design moved
from a reserved CLACTORS slot to a real spawned camera entity. No source changes; this
section is the only write made by the audit.

**C1 — RESOLVED.** The camera is now a real live pool member, so `Clactors_SyncAll` no
longer has to clear the camera record.

- `camera_entity_spawn` (`src/engine/engine_frame.c:301`) calls `Entity_Spawn`, ORs
  `0x40000000` into `+0x11c`, copies the player origin, sets model/frame 0, and calls
  `Clactors_SyncEntity`. `Entity_Spawn` skips live slots, so it cannot hand back the
  player slot.
- `camera_actor_step` (`engine_frame.c:333`; CLACTORS write at `:398`) writes the synthetic angles to the entity
  (`+0xa4/+0xa8`) and to the camera slot's CLACTORS record (`+0x0c/+0x10`), flags it
  `present|camera`, and `phase_render`'s `Clactors_SyncAll` mirrors the live entity
  flags/angles back.
- Evidence on `MAPS/COMPANY.VBM`: world spawn creates 258 entities (slots 0-257),
  player at 258; trace reports `cam_slot 259`, `cam_flags 3355443200` (`0xC8000000`,
  present|camera|bit27), `faces 5266`. GDB at `Engine_SyncClactors`: camera flags
  `0xC0000000` pre-sync and `0xC8000000` post-sync, pitch `0.436332` both sides, yaw
  `-3.141593`, model 0. The player record stayed `0x8c0804ab` with pitch/yaw `0.0`.
- `clactors_entity_test.c` now models the same sequence (spawn -> OR camera ->
  `SyncAll`) and asserts flags+angles survive: 24 checks, 0 failures. It would fail if
  `SyncAll` cleared camera records, so it is discriminating for C1.

**C2 — RESOLVED (observable, not regression-tested).** `camera_entity_spawn` logs
`CAM: camera entity spawn failed; synthesized view fallback` and
`...slot invalid...` on the two failure paths (`engine_frame.c:311`), returns `-1`, and
the trace prints `cam_slot -1` / `cam_flags 0` while `g_cam_view_pitch_deg` still
supplies the calibrated `-65` (`engine_frame.c:407`). The failure is observable now, but
no automated test drives pool exhaustion; the synthetic -65 remains an approximation.

**Residual findings (non-blocking).**

1. **Transient flag window (fidelity, cosmetic).** `camera_actor_step` writes
   `present|camera` (`0xC0000000`) to the CLACTORS flags each frame, dropping the entity
   initialiser's `0x08000000`, until `Clactors_SyncAll` restores `0xC8000000`. No port
   consumer of CLACTORS bit 27 was found; the record is never cleared. OR-ing into
   `Entity_Flags(ce)` would remove the oscillation.
2. **Camera entity is a live `World_Tick` member.** Slot 259 is beyond the 258
   world-spawned entities, so `scripts[259]` is unbound and `World_Tick` skips it,
   incrementing `stats.skippedNoScript` once per frame (`world.c:379`). Motion skips it
   too (zero velocity), so no functional effect. Note: `World_ClearScript` has no
   callers; if a future map places the camera in a previously-bound slot, the stale
   script could execute with the camera as `self`. Not reachable on COMPANY (slot 259
   is unbound), but the engine should clear the binding on spawn or bind it explicitly.
3. **Camera entity origin is set once at spawn.** It is not updated as the player moves;
   zero velocity means it does not move. The view reads the follow origin and the record
   angles, so this is inert today, but it is not a persistent retail camera entity.
4. **Stale documentation.** `camera.h` still describes a "reserved slot" and "no camera
   entity in its pool"; `camera_transport_test.c`'s header still says the port reserves a
   dedicated slot; the block above `camera_entity_spawn` has a garbled `...excluded from
   a live entity) as the camera actor's record.` sentence. The earlier decomp citation
   `19223-19244` for the `present|camera` scan is still unfixed (snapshot lines
   19135-19148); recheck before committing the citation.

**Verification run (current tree).**
- `make -B -C src/engine`: clean rebuild, no warnings/errors.
- `make -C src/engine/camera/tests test`: `camera_test` 105/0, `camera_transport_test` 45/0.
- `make -C src/engine/clactors/tests test`: `clactors_test` 75/0, `clactors_entity_test` 24/0.
- `make -C src/engine boundary`: `PAL boundary OK`.
- Headless `--map MAPS/COMPANY.VBM --frames 3 --trace-player`: exit 0, `faces 5266`,
  player `(960,-824,48)` yaw -90, camera `(960,-824,432)` tilt 25, `view_pitch -65`,
  `cam_slot 259`.
- `--frames 5` no map: exit 0, `MM: main zone released`.
- `git diff --check`: clean.

**Verdict: PASS WITH FINDINGS.** C1 and C2 are resolved on the current tree. The two
findings that matter are the transient CLACTORS flag write and the live-entity
`World_Tick`/stale-binding exposure. Neither changes rendered faces, player state, or
transport output on COMPANY, but the latter is a latent engine-level hazard that should
be closed before describing the camera entity as persistent. The pre-existing HUD edits
and unrelated source remain out of scope.

## Errata (2026-12-06, camera-final audit)

- The camera entity origin is now updated every frame to `g_cam_origin`; the
  earlier "origin not maintained" residual and the "reserved slot" wording are
  stale. The record selection/mirroring findings stand; the camera-pcode source
  remains synthesized/unported.
