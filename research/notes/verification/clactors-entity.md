# CLACTORS ↔ entity-pool binding — adversarial verification

- **Subject:** entity-pool / CLACTORS wiring slice (`clactors_entity.*`, `entity.*` observers, engine/audio provider wiring).
- **Reviewed by:** `deepseek-v4.1-flash` (`variant: high`) — independent adversarial verifier.
- **Date:** 2026-12-05.
- **Verdict:** **PASS WITH FINDINGS.** The production wiring behaves as documented and no production bug was reproduced. One **medium** test-coverage defect (the test claims to exercise pending-destroy reclaim but never reaches the branch), plus low/informational accuracy and robustness findings.
- **Rule followed:** this file is the only repository file created or edited. No Ghidra access. No writes to `/mnt/nas/Vaults`.

---

## 1. Scope and method

Reviewed the live implementation, the engine wiring, the audio consumer, the repo tests, and the cited evidence notes. Then, outside the repo in `/tmp/kilo`, built:

1. An adversarial harness that compiles the real `entity.c`, `clactors.c`, and `clactors_entity.c` and exercises observer ordering, double-destroy, re-init, reentrancy, pending reclaim, sync-unlink, polyobj, provider bounds, and stale-flag behavior.
2. A mutation build of `entity.c` with the pending-destroy observer call removed, linked against the **unmodified** repo test, to see whether the repo test discriminates that branch.
3. The headless engine.

Build/test/run commands and results are in §6.

---

## 2. Evidence quoted

The mapping rests on the render record being the same array the client indexes by `entityIndex`:

> `research/notes/analysis/netcode.md:369` — `` `DAT_005253cc + entityIndex * 0xb0`, plus a second per-entity record at `DAT_005253d0 + entityIndex * 0x5c` ``

> `research/notes/analysis/camera.md:107` — `` camRec = DAT_004ed454*0xb0 + DAT_005253cc;          // camera client-actor record (render mirror) ``

> `research/notes/analysis/renderer.md:600` — `` `FUN_00486ac0` = **`R_DrawEntities`** (`G`): walks the actor array at `DAT_005253cc`, stride `0xb0` ``

> `research/notes/analysis/map-geometry.md:86` — `` Frees three client pools: `DAT_005253cc` `"CLACTORS"` (0x16000 B, 0xb0-byte records, 512 slots ``

`entityIndex` is the entity-array index, not an opaque handle:

> `src/engine/entity/entity.h:6` — `` indices — `base + (entityIndex * 0x6f + memberIndex) * 4` ``

> `src/engine/entity/entity.h:13` — `` DAT_005245d0  512 x 444 (0x1bc)  THE entity array ... `EntityFromIndex(i)` = base + i*0x1bc ``

So both structures are indexed by the same `entityIndex`, and the port's pool slot **is** that array index. The slot identity is therefore supported, not merely asserted.

Render-flag semantics used below:

> `research/notes/analysis/animation.md:390-392` (table) — `+0x28` render flags `0x20` hidden, `0x8000` polyobj, `0x4000000` sound-suppress, `0x2000000` "no local anim".

Cap-flag producer caveat:

> `research/notes/verification/audio-sndpow.md:101-105` — decomp reads `... + 0x28) & 0x04000000`; **"`entity.h` confirms ... its flag word at `+0x11c` carries no `0x04000000` bit — so mapping the cap flag from the entity pool would be invented."**

---

## 3. Findings

| ID | Severity | Summary |
|----|----------|---------|
| F1 | **Medium** | Repo test claims pending-destroy reclaim coverage but never reaches the branch; removing the branch's observer call still passes 17/17. |
| F2 | Low | `Clactors_SyncEntity` unlink path leaves stale model handle and stale flags; destroy observer clears handle but not `AUDIO_CAP6`. |
| F3 | Low | Polyobj `+0x08` (poly index) is copied into render `+0x24` (frame/model handle). |
| F4 | Low | `clactors_entity.h` cites `camera.md §5`; the quoted formula is `§3`. |
| F5 | Low | Header's `netcode.md §6.2` citation is noisy: its companion `DAT_005253d0` record conflicts with `map-geometry.md`'s separate `CLEXTRA` pool. |
| F6 | Low | Header states `+0x11c` carries the same cap literal; `audio-sndpow.md` says it does not. |
| F7 | Info | Spawn clears all render flags, including pinned `hidden`/`polyobj` bits. No live consumer yet. |
| F8 | Info | `EngineAudio_Shutdown` clears the render-flags provider; `EngineAudio_Init` does not (asymmetric, not reachable in production). |

### F1 (Medium) — pending-destroy branch is untested

`src/engine/clactors/tests/clactors_entity_test.c:53-56`:

```c
    /* Pending-destroy reclaim notifies the destroy observer before reuse. */
    Entity_OrFlags(Entity_At(&pool, a), ENTITY_FLAG_PENDING_DESTROY);
    b = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
    check(b >= 0 && Clactors_IsLinked(&arr, b), "reclaimed slot ends linked");
```

At that point the allocator cursor is already at a **free** slot, so `Entity_Spawn` takes the free slot and never scans the pending slot. Probe of the exact sequence:

```
repo-test seq: pending slot=2 new spawn=3 destroyDelta=0
```

`destroyDelta=0` proves the `ENTITY_FLAG_PENDING_DESTROY` arm (`src/engine/entity/entity.c:689-695`) never ran. Mutation confirmation: removing the pending destroy-observer call still yielded `clactors_entity: 17 checks, 0 failures`. The check only proves a *fresh free slot* links, which is trivially true.

The branch itself is correct when actually reached (see §4). Fix: force the cursor to the pending slot (`pool.cursor = (uint32_t)pending_slot;`) or fill all other slots, then assert the destroy observer fired and named that slot.

### F2 (Low) — sync-unlink / destroy leave stale record fields

`Clactors_SyncEntity` (`src/engine/clactors/clactors_entity.c:49-60`) on a non-present entity does `Clactors_Unlink` only; it does not zero `+0x24` or reset flags. `Clactors_EntityDestroyed` (lines 31-37) clears the model handle but leaves non-present flags (including `AUDIO_CAP6`) set. Probe after `SyncAll` unlinked a dead slot:

```
[probe] after sync-unlink: linked=0 modelHandle=77 flags=0x04000000
```

Currently harmless: the audio consumer gates on `Entity_IsLive` **before** reading flags (`engine_audio.c:337-340` then provider call at `401-402`), and the renderer is not yet wired to `Clactors`. It is latent: any future consumer that reads `+0x24`/`+0x28` without checking `PRESENT` can observe a dead entity's values. Recommend clearing `+0x24` and the flag word on the sync-unlink path, or documenting that `PRESENT` is the mandatory gate.

### F3 (Low) — polyobj index written as model handle

`entity_model_handle` (`clactors_entity.c:10-15`) reads entity `+0x08` unconditionally. Per the code's own comment that offset is the **polyobj index** when `ENTITY_FLAG_POLYOBJ` (`0x8000`) is set, but it is written to `CLACTORS+0x24`, which the cited range defines as a frame-table index. Probe:

```
[probe] polyobj slot: +0x08=polyobj index 42 -> render model handle=42
```

No live consumer yet. Recommend gating the copy on `!ENTITY_FLAG_POLYOBJ`, or documenting the polyobj arm explicitly in the header.

### F4 (Low) — wrong camera section

`src/engine/clactors/clactors_entity.h:5` cites `camera.md §5`. The quoted `consolePlayerIndex * 0xb0 + DAT_005253cc` formula is in `camera.md §3` (`research/notes/analysis/camera.md:105-107`). `§5` is "Pitch / look-down angle". One-line fix.

### F5 (Low) — netcode citation is noisy, not wrong on the base

`netcode.md §6.2` pairs `DAT_005253cc + entityIndex*0xb0` with `DAT_005253d0 + entityIndex*0x5c`, but `map-geometry.md:86-88` lists `DAT_005253d0` as the separate `CLEXTRA` pool (`0xb800 B`), only 4 bytes after the `CLACTORS` base — the two readings cannot both be raw-array arithmetic. The `DAT_005253cc` **base/stride/slot** claim is independently pinned by `renderer.md §11`, `camera.md §3`, and `map-geometry.md §1.3`, so the mapping conclusion stands; only the §6.2 citation is unclean. Cite `renderer.md §11` + `camera.md §3` alongside it.

### F6 (Low) — cap-flag producer statement contradicts the audio note

`clactors_entity.h:16-18` says "the same literal is set on players at entity+0x11c". `audio-sndpow.md:104` says the opposite: `+0x11c` "carries no `0x04000000` bit". `audio-audit.md` is internally split on this (S18 says it is set; S66/R says `FUN_00475c70` touches `+0x11c` bits `0x200`/`0x400000`, not `0x04000000`). The header's **conclusion** (do not fabricate a producer) is right; the factual sentence should be reworded as unresolved. This is exactly the "disclose the producer gap" requirement, so keep the disclosure but make it accurate.

### F7 (Info) — spawn clears pinned render bits

`Clactors_EntitySpawned` sets the flag word to `PRESENT` alone (`clactors_entity.c:24-27`). That is correct for a reused slot, but it also erases `hidden` (`0x20`) and `polyobj` (`0x8000`) bits pinned in `animation.md §9`. No producer sets them today and the renderer does not consume `Clactors`, so no live regression; the render record simply cannot represent those bits until a producer lands. Worth a sentence in the header's "pinned producer fields" list.

### F8 (Info) — asymmetric provider lifecycle

`EngineAudio_Shutdown` nulls `g_render_flags_fn`/`g_render_flags_user` (`engine_audio.c:203-210`); `EngineAudio_Init` (`185-201`) does not touch them. `ENT_Init` installs the provider (`engine_subsystems.c:551`) and audio init runs later (subsystem #10 vs entity #7), so normal boot is correct. A standalone audio restart (shutdown then init without `ENT_Init`) would silently lose the provider. `audio-sndpow.md` notes `Engine_InitSubsystems` runs once per process, so this is not reachable today; flag it so a future restart path does not regress.

---

## 4. Verified-good behavior

The adversarial harness (compiling the real sources) confirmed:

- Spawn observer fires exactly once, **after** the slot is live and origin/angles are set; observer sees the live slot and the spawn pose.
- Destroy observer fires exactly once; a second `Entity_Destroy` on the free slot is inert; `liveCount` returns to 0.
- Forcing the cursor onto a pending slot: `Entity_Spawn` reclaims it, fires **destroy then spawn** (order asserted), the destroy callback names the reclaimed slot, and `liveCount` is unchanged by the reclaim (destroy −1, spawn +1).
- `EntityPool_Init` clears both observers (no observer fires after re-init).
- Reentrant case: a spawn callback that destroys another slot kills only the victim; other slots survive.
- Provider rejects index `-1` and `512`.
- `CLACTORS_MAX_SLOTS == ENTITY_MAX_SLOTS == 512`.
- Headless engine: exit 0, `512 entity slots`, entity sound provider wired, 79 names interned, no `warn/error/assert/fault` lines.

---

## 5. Disclosures verified

- **cap6 producer:** still unpinned; the binding does not fabricate it. The header discloses this (with the F6 wording defect). `audio-sndpow.md` says mapping it from the entity pool would be invented.
- **camera pose producer:** the binding does not synthesize a camera/client-actor record; `camera.md` §3 is only used for the render-record index, and `clactors_entity.h` sets `+0x20` as a port-side back-pointer (its retail meaning unpinned, per header).

---

## 6. Build / test / run

| Command | Result |
|---|---|
| `make -C src/engine` (clean) | exit 0 |
| `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| `make -C src/engine/clactors/tests test` | 47 base checks + 17 entity checks, 0 failures |
| `make -C src/engine/net/tests test` | 47 checks, 0 failures |
| Adversarial probe (30 checks) | 28 pass; 2 "failures" are the F2 stale-clear assertions (expected) |
| Mutation: remove pending destroy-observer call, run repo test | **17 checks, 0 failures** — branch not discriminated (F1) |
| `./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 2` | exit 0 |

Reproduction of F1:

```bash
# in /tmp/kilo, with the sources on -I:
cc -std=c11 -I.../src/engine -I.../src/engine/entity -I.../src/engine/clactors \
   -I.../src/engine/zone -I.../src/engine/map \
   clactors_entity_test.c clactors_entity.c clactors.c entity_mut.c -o mut_test
./mut_test   # prints 17 checks, 0 failures with the pending observer call deleted
```

---

## 7. Files reviewed

`src/engine/clactors/clactors.h`, `clactors_entity.h`, `clactors_entity.c`, `clactors.c`; `src/engine/entity/entity.h`, `entity.c`; `src/engine/engine_subsystems.c`; `src/engine/engine_frame.c`; `src/engine/audio/engine_audio.c`; `src/engine/clactors/tests/clactors_entity_test.c`; `research/notes/analysis/{netcode,camera,renderer,animation,map-geometry,actor-defs}.md`; `research/notes/verification/{audio-sndpow,audio-audit,phase3-netcode-types-audit}.md`.

---

## 8. Re-verification — 2026-12-05 (post-fix)

- **Reviewed by:** `deepseek-v4.1-flash` (`variant: high`).
- **Verdict:** **PASS.** F1, F2, F3, F4, F6 are resolved and independently reproduced. F5 is explicitly left as-is by the coordinator; the mapping conclusion still rests on `netcode.md §6.2` as the cited authority, and its noisy companion address is a documentation-wording issue, not a behavioral defect.

### F1 — resolved; the branch is now genuinely exercised

`src/engine/clactors/tests/clactors_entity_test.c:54-66` now sets `pool.cursor = (uint32_t)a`, asserts `b == a`, and counts both observers:

```c
        pool.cursor = (uint32_t)a;
        b = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
        check(b == a, "pending slot is reclaimed by the cursor");
        check(obs.destroys == before + 1 && obs.spawns == spawns_before + 1,
              "reclaim calls destroy observer then spawn observer");
```

Because no `Entity_Destroy` call precedes this block, the `+1` destroy count can only come from the `ENTITY_FLAG_PENDING_DESTROY` arm (`entity.c:689-695`). **Mutation re-run:** removing that arm's `destroyObserver` call now yields `19 checks, 1 failures` with `FAIL reclaim calls destroy observer then spawn observer`. The test is failure-sensitive to the branch it claims to cover.

Minor, non-blocking: the test counts both observers but does not assert their *order*; order is structurally guaranteed (destroy call precedes the spawn observer in `Entity_Spawn`), so this is not a defect.

### F2 — resolved; sync-clear is safe for live producer bits

`Clactors_SyncEntity` now zeroes flags and model handle on the non-present path, and `Clactors_EntityDestroyed` zeroes both. Probe with the real sources:

```
live flags after sync=0x84008020
sync preserves producer bits on a live record   (present|cap6|0x8000|0x20 intact)
sync clears dead record to 0
destroy observer clears flags+handle to 0
```

So the question "does the clear erase a pinned bit another producer must own?" — **no.** `SyncEntity` leaves the flag word untouched for a present/live record and only clears a non-present (dead) record; a future renderer/animation producer that writes `hidden`/`polyobj`/`cap6` bits into a live record survives every frame's `SyncAll`. Clearing on death is correct: a dead record must not retain render bits. Spawn still resets to `PRESENT` only, which is the intended stale-bit prevention for a reused slot.

### F3 — resolved

`entity_model_handle` now returns 0 when `Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ)` is set (`clactors_entity.c:12-15`), and the header discloses the polyobj arm. Probe: polyobj with `+0x08 = 42` yields `model handle = 0`; sprite with `+0x08 = 8` still yields 8.

### F4 / F6 — resolved

`clactors_entity.h:5` now cites `camera.md §3` (the actual location of the `consolePlayerIndex * 0xb0 + DAT_005253cc` formula). The cap-flag disclosure now says `audio-sndpow.md` "explicitly finds no entity+0x11c bit 26, and no cited code links the two structures", matching `audio-sndpow.md:104`; the non-fabrication conclusion is unchanged.

### F5 — acknowledged, unchanged by instruction

`netcode.md §6.2` remains the cited mapping authority. The companion `DAT_005253d0 + entityIndex*0x5c` address still conflicts with `map-geometry.md:86-88` (`CLEXTRA` pool), but the `DAT_005253cc` base/stride/slot claim is independently pinned by `renderer.md §11`, `camera.md §3`, and `map-geometry.md §1.3`, so no behavioral change is required. Recorded as a documentation-wording caveat only.

### Re-run results

| Command | Result |
|---|---|
| `make -C src/engine/clactors/tests test` | **19 checks, 0 failures**, exit 0 |
| `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| Mutation: pending destroy-observer call removed, repo test | **19 checks, 1 failure** (branch is now discriminated) |
| Polyobj / live-bit probe (real sources) | **5 checks, 0 failures** |

No repository file other than this report was created or edited for the re-verification.
