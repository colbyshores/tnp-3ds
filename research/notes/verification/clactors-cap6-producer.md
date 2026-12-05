# Verification — CLACTORS `+0x28` cap6 producer / actor `+0x11c` mirror

**Verifier:** independent adversarial pass (read-only)
**Model:** `litellm/deepseek-v4.1-flash` (`variant: high`) — standard adversarial verifier, not the drafter
**Date:** 2026-12-05
**Scope (read-only):**
- `src/engine/clactors/clactors.h` — pinned `+0x28`, `CLACTORS_FLAG_AUDIO_CAP6`
- `src/engine/clactors/clactors.c` — record accessors
- `src/engine/clactors/clactors_entity.c` — spawn / destroy / sync / provider
- `src/engine/clactors/tests/clactors_entity_test.c` — 21-check suite
- `src/engine/audio/engine_audio.c` — cap constants, provider call, stop loop
- `src/engine/engine_subsystems.c` — provider wiring, `Engine_SyncClactors`, player spawn flag
- `src/engine/engine_frame.c` — frame phase order
- `src/engine/net/entity_delta.c` — port delta flag-byte apply
- `src/engine/entity/entity.h` / `entity.c` — pool size, present bit, flags
- decomp `SND_Play @ 0x4766e0` (analysis ws 107935-108090; snapshot `FUN_004766e0`)
- decomp `CL_ReadEntityDelta` / `SV_WriteEntityDelta` / `R_DrawEntities`

**Verdict: PASS WITH FINDINGS — LOW severity.** The claimed relationship is real and the
port implements it faithfully: SND_Play reads `CLACTORS[emitter*0xb0 + 0x28]` bit `0x04000000`
to raise its per-emitter loop cap from 3 to 6; that field is the byte-wise mirror of actor
`+0x11c` written by the entity delta; and the port's whole-word `Entity_Flags` copy is therefore
the correct producer. All tests, the engine build, and the PAL boundary check pass. The findings
are one low-severity first-frame ordering transient and coverage/doc gaps — not defects in the
mirroring logic.

---

## Claim under test

`CLACTORS +0x28` bit 26 (`0x04000000`) is produced by mirroring actor `+0x11c`, so a whole-word
entity-flag copy into `+0x28` correctly raises SND_Play's per-emitter cap to 6, including on the
player spawn path.

## Evidence

### 1. Retail consumer — SND_Play reads the flag and picks stop-3 vs stop-6

`SND_Play @ 0x4766e0` (analysis-ws decomp 107935-108090):

```c
if ((*(uint *)(param_1 * 0xb0 + 0x28 + DAT_005253cc) & 0x4000000) == 0) {
    ... (uVar6 = uVar6 + 1, 2 < uVar6) ... DS_StopInstance(...)   /* stop when count > 2 */
} else {
    ... (uVar6 = uVar6 + 1, 5 < uVar6) ... DS_StopInstance(...)   /* stop when count > 5 */
}
```

`param_1` is the actor/emitter index, `DAT_005253cc` is the CLACTORS base, stride `0xb0`, flag at
`+0x28`, mask `0x04000000`. Port `engine_audio.c`:

- `ENGINE_AUDIO_CAP6_FLAG 0x04000000u`, `ENGINE_AUDIO_CAP_STOP_3 2`, `ENGINE_AUDIO_CAP_STOP_6 5`
  (`engine_audio.c:29-31`).
- `stop_at = 2` default; if `g_render_flags_fn(entityIndex, ...) & 0x04000000` then `stop_at = 5`;
  then `count++ ; if (count > stop_at) stop` (`engine_audio.c:399-415`). This is the same
  "`> stop_at`" semantics as the retail `2 <` / `5 <` branches. **Match.**

### 2. Retail producer — `+0x28` is the delta mirror of actor `+0x11c`

- `CL_ReadEntityDelta` (`FUN_0041b8d0`) sets its destination to `DAT_005253cc + idx*0xb0` and
  writes the four received flag bytes into `+0x28` byte-by-byte (snapshot 24647-24705). The
  `CONCAT` masking preserves the untouched bytes, so only the transmitted bytes change.
- `SV_WriteEntityDelta @ 0x47abb0` compares the actor's `+0x11c` word against the baseline at
  `+0x28` and emits a byte only when it differs, under masks `0x01000000 / 0x02000000 / 0x04000000
  / 0x08000000` (the `(byte)param_3 & 0x1f` shifts 0/8/16/24; the `+2` step is Ghidra's `float*`
  scaling, not two bits). **The wire source is actor `+0x11c`; `+0x28` bit 26 is not an
  independently produced render bit.**

### 3. Port producer — whole-word copy, wired end to end

- `Clactors_EntitySpawned` / `Clactors_SyncEntity` call `Clactors_SetFlags(a, slot, Entity_Flags(e))`
  (`clactors_entity.c:27,60`); destroy/absent clears (`:37,56`).
- `Clactors_RenderFlagsProvider` returns `Clactors_GetFlags(a, emitterIndex)` (`clactors_entity.c:70`).
- Wiring: `EngineAudio_SetRenderFlagsProvider(Clactors_RenderFlagsProvider, &g_clactors)` in
  `ENT_Init` (`engine_subsystems.c:551`), removed in `ENT_Shutdown` (`:573`);
  `Engine_SyncClactors()` → `Clactors_SyncAll(&g_clactors, &g_entity_pool)`
  (`engine_subsystems.c:709-712`), called once per frame at `engine_frame.c:409`.
- Player spawn ORs the bit into the entity: `flags |= 0x04000000u; Entity_SetRaw(pe, FLAGS/4, flags)`
  (`engine_subsystems.c:868-870`). So the player emitter does carry the cap6 bit in `+0x11c`.
- Slot identity is 1:1: `ENTITY_MAX_SLOTS == CLACTORS_MAX_SLOTS == 512` (`entity.h:102`,
  `clactors.h:80`), and `Clactors_SyncAll` iterates 512 over `pool->slots` — in bounds.

`Clactors_EntitySpawned`'s comment ("in single-player the same loopback semantics are the actor
flag word, so mirror it whole") is accurate.

### 4. Are there render-only `+0x28` bits lost by the whole-word copy? No.

`R_DrawEntities` (`FUN_00486ac0`) reads `+0x28` bits 31 (present), 5 (`0x20` hidden), 18 (`0x40000`
render exception), 19 (`0x80000` cvar gate), 24 (`0x1000000` skip), and **transiently** sets/restores
`0x400000` around `VP_RenderActor`. `FUN_00486b90` reads bits 31/17/20. Because `+0x28` *is* the
byte-wise copy of `+0x11c`, all of these are actor-word bits, not separate storage. The only bits not
sourced from `+0x11c` are recomputed each use:
- `0x400000` — set then restored within the same draw call;
- `0x08000000` (bit 27) — one-shot spawn notification cleared locally, and the delta writer clears the
  same bit from both actor and baseline.

No port code outside the clactors module writes these flags (grep: only `clactors.c` accessors and
`clactors_entity.c`). Therefore a per-frame whole-word overwrite loses nothing and **no minimal mask
is needed**.

## Findings

### F1 — LOW — one-frame cap-3 window after player spawn (ordering)
`engine_subsystems.c:868-870` ORs `0x04000000` into `+0x11c` *after* `Entity_Spawn` returns, so the
spawn observer's `+0x28` snapshot (taken inside `Entity_Spawn`) does not contain it. The bit reaches
CLACTORS only at the next `Engine_SyncClactors`, which runs in `phase_render` **after**
`phase_server_update`/`World_Tick` (`engine_frame.c:542,409`). A looped sound emitted by the player
during that first `World_Tick` therefore takes the stop-3 branch. It self-corrects after one sync.
This does not contradict the producer claim (the bit is produced and mirrored), but it is a real
transient and the positive test does not cover it.

### F2 — INFO — positive test exercises `SyncAll`, not the spawn-observer path
`clactors_entity_test.c:57-61` does `Entity_OrFlags(e, 0x04000000)` then `Clactors_SyncAll` and
asserts the provider sees the bit. The spawn observer is only exercised for the base flag word. If
the F1 ordering is to be hardened, add a test that sets the bit post-spawn and asserts the provider
sees cap6 no later than the first sync.

### F3 — INFO — whole-word copy is faithful; no mask required
Documented above (§4). The suggestion to introduce a minimal render mask would *reduce* fidelity:
retail stores the copied actor word at `+0x28`, and the transient bits are recomputed per draw.

### F4 — INFO (doc) — `actor-entity.md` `+0x11c` table is incomplete
`research/notes/analysis/actor-entity.md` lists only bits 31/25/15 for `+0x11c` (lines 120-124),
while the renderer/audio consume bits 5/17/18/19/20/24/26 from the same word. The doc table is
incomplete; the port's whole-word mirror is not. (Not a code defect.)

## Commands run (all pass)

- `make -C src/engine/clactors/tests test` → `47 checks, 0 failures` + `clactors_entity: 21 checks, 0 failures`
- `make -C src/engine` → links `tnp_engine`
- `make -C src/engine boundary` → `PAL boundary OK`

## Reproduction

1. Read `SND_Play @ 0x4766e0`: `*(uint*)(param_1*0xb0 + 0x28 + DAT_005253cc) & 0x4000000` selects
   the `2<` vs `5<` stop loop.
2. Read `CL_ReadEntityDelta` (writes `+0x28` bytes) and `SV_WriteEntityDelta @0x47abb0` (reads actor
   `+0x11c`, emits changed bytes) to confirm the mirror.
3. Read `engine_audio.c:399-415` and `engine_subsystems.c:551,868-870,709-712` to confirm the port
   producer and wiring.
4. Run the three commands above.

## Bottom line

The cap6 producer is **evidence-backed and correctly implemented**. `+0x28` is not a
render-only field; it is the client-side mirror of actor `+0x11c`, so copying `Entity_Flags` whole is
the faithful and sufficient producer. Only F1 (a one-frame cap-3 window at spawn) has any runtime
effect, and it is LOW severity and self-correcting.
