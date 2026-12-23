# Script-prims verification audit

- **Model:** `litellm/deepseek-v4.1-flash`, variant **high**
- **Scope:** `src/engine/pcode/prims_query.c`, `prims_player.c`, `prims_motion.c`, `prims_internal.h`; `src/engine/world/world_query.c`, `world_effects.c`, `world_players.c`
- **Evidence used:** `evidence/tnp_decompiled.c` (function bodies extracted by address; line numbers below are from that file) and `evidence/rpc_dis SCRIPTS.RPC -callers <prim>` for caller/arity sanity. No Ghidra, git, network, or edits outside this file.
- **Verdict:** **FAIL** — one high-severity cross-file polyobj transform/query defect and six lower-severity deviations. Most argument decoding, result tags, push order, offsets/masks, animation and polyobj math checked out.

## Findings

| id | severity | file:line | decomp evidence | fix |
|----|----------|-----------|-----------------|-----|
| F-01 | **HIGH** | `src/engine/world/world_effects.c:380` (`dst->x = w[0]`), `:396-397` (polyobj bounds overwritten), `:515` (`f->vertices[k] = &p->verts[at]`); `src/engine/world/world_query.c:275-285` (`wq_to_loaded`), `:397-420` (`wq_ray_face`), `:262` (bounds from `map->polyobjMins`), `:941`, `:1250-1265` | `FUN_00484c00` (decomp 115293, writes world vertices at 115368-115380, world plane/dist at 115436) transforms the shared `S.map->faces` records in place; `0x498e00` (127023) calls it on the polyobj face array; the trace `0x463bd0` tests the **world** ray against that face array (90321). `world_query` instead substitutes `turn` into the query (`wq_to_loaded`) while `world_effects.poly_transform` has already written `world = turn*(raw-pivot)+org` into `f->vertices`/`f->plane`/`f->mins/maxs` and `map->polyobjMins/Maxs`. Any polyobj that translates (even with zero rotation) or rotates is double-transformed: a moved polyobj at `org` is queried with an extra `-(org-pivot)` shift and, when angles differ from spawn keys, an extra `turn^T`. This breaks `WorldQuery_Trace` (sight/LOS), `WorldQuery_Blocked` (checkPosition) and `WorldQuery_SwingDirection` for moving doors/polyobjs. | Pick one space. Simplest: keep map faces/vertices/bounds world-space (already what the renderer and 0x484c00 consume) and remove the loaded-pose conversion in `world_query` — use `f->vertices`, `f->plane`, `f->mins/maxs` and `map->polyobjMins/Maxs` directly in world space; for `swingDirection` take the tip from saved loaded vertices (`p->savedPtrs`/`p->local`) or from the world vertex without re-applying `turn`. Alternatively keep the transformed face data in a separate array and leave the map faces/query inputs in loaded space. |
| F-02 | LOW | `src/engine/world/world_effects.c:530` (`poly_prepare` ORs `FACE_RETIRED` on every face) | `FUN_00498200` decomp 126788: `*puVar18 = *puVar18 & 0xffffbcfe \| local_108 \| 0x82000` — only key-driven nodraw/noclip bits are added; faces are never noclip/nodraw by default, and `0x498e00` (127023) only sets ownership/radius/height. | Do not force `FACE_RETIRED` in `poly_prepare`; OR only `extra` (key bits). Keep retiring for destroyed owners in the destroy path, or run a restore pass for unowned polyobjs after the install claim loop. |
| F-03 | LOW | `src/engine/pcode/prims_query.c:186` (`pq_los` passes `ai`), `:437`, `:466-467` (`-1` for point/no-actor LOS), `:761` | `FUN_0046e6f0` (97204), `FUN_0046e590` (97128) and `FUN_0046e4f0` (97092) leave trace `+0x40` (self) unset; only `FUN_00469c80` (97084) and `FUN_00469dc0` (93771) write it. Port injects `self=a` in `clearLineOfSight` and passes `-1` in the NoActors forms (documented PD-Q5). Normally masked because the ray starts inside the looker's own cylinder (negative entry = miss), but differs for a zero-radius looker. | Match retail's observable contract or make the PD explicit at each callsite; if deterministic self-exclusion is wanted, keep it and note it in the claim as an intentional change rather than "matches retail". |
| F-04 | LOW | `src/engine/world/world_query.c:1165-1225` (`WorldQuery_ClearMotion`) | `FUN_0046e9d0` (97344) runs `FUN_004627a0` mode 1 → `FUN_00461700` (88718) and `FUN_0045fec0` (87648): gravity/velocity decay, step try, floor probe and slope-slide branch, actor pushes/messages are part of the answer; port runs only lift + horizontal sweep (PD-WQ5). | Accept as documented reduction if script users only need the sweep answer; otherwise port the floor-probe/slope slide or call the physics mover. |
| F-05 | LOW | `src/engine/world/world_effects.c:803-814` (`state_start` uses `Anim_StartFrameForState` content scan) | `0x475c70` (103758) and `SEQ_SetState`/`SEQ_SetNextState`/`SEQ_SetStateAtEquivFrame` index `DAT_0068e590+4+state*8` for `animHdr[state].startFrame` directly (103514, 103537). Content scan can pick a different duplicate frame index; this shifts the event `f2 = frame - start` offsets and `setAnimMatch` step counts. | Add `Seq_StartFrameForState(state, &index)` in the seq lane and use it (already noted as the clean fix in `anim.h` PD4). |
| F-06 | INFO | `src/engine/pcode/prims_internal.h:40-44` vs `src/engine/pcode/prims_motion.c:8-11` | `0x452460` (73512), `0x46cdd0` (95920), `0x4542c0` (75516) have `int*`-typed parameter arrays; Ghidra prints both float branches as `(float)param_2[i]`, so **fild vs raw float load is not distinguishable from the C decompile**. Contrast `0x45dd80` (84600, `float*` params) which prints `(float)(int)*param_2` (fild) on the non-float branch, and `0x45c000`/`0x46a3b0`/`0x454460` which explicitly show fild. The two file comments contradict each other; the implementation converts int→float everywhere (`primi_float`). | Correct the `prims_internal.h` comment (or confirm with disassembly) and keep one documented rule. |
| F-07 | LOW | `src/engine/pcode/prims_player.c:289-307` (`prim_get_random_player`) | `0x45cd20` (83344) loops drawing `((round(rand) & 0xff) >> 4)` until an eligible slot 0..15 is found; the port draws `PcodePrims_Rand() % n` once over the eligible list. Distribution is equivalent for the result but the number/order of RNG draws differs, shifting subsequent random results (documented PD-PL3). | If replay/RNG-stream fidelity matters, implement the retail rejection for-slot-0..15 loop; otherwise record the stream divergence alongside the distribution note. |

## Prims actually compared (31 priority + 17 secondary)

Priority list checked against their retail bodies:

`gamePrintPlayer`, `polyChangeAllTextures`, `findTexture`, `thrustPitch`, `postMsg` (and `postMsg4`), `findPlayer`, `distToActor` (and `distToActorCompare`), `unlinkSubactor`, `clearLineOfSightVerbose`, `clearLineOfSightPosVerbose`, `getPlayers` (and `findPlayers`), `countActorsInRange`, `setAnim` (wrapper in `prims.c:646-668` + provider `anim_set` in `world_effects.c`), `performDamage`, `transition`, `spawnLevel`, `dupspawn`, `shortestAngleToActor` (and `shortestAngleToVector`), `findVisibleActorsInRange`, `findActorsInCone`, `checkPosition`, `setPower`, `scorePoints`, `linkPoly`, `particle`.

Also compared:

`atan`, `angleToXY`, `pitchToActor`, `pitchToActorFireOffset`, `clearLineOfSight`, `clearLineOfSightNoActors`, `clearLineOfSightPosNoActors`, `clearLineOfSightPosPosVerbose`, `countActors`, `countActorsNamed`, `findVisibleNoActorActorsInRange`, `findVisibleActorsAtPitch`, `findNonThinkingVisible`, `clearLineOfMotion`, `swingDirection`; `getPlayersScores`, `countPlayers`, `getRandomPlayer`, `getPlayerName`, `getPlayerTeam`, `playersOnTeam`, `getTeamScore`, `getTeamColor`, `setPlayerFlags`, `unSetPlayerFlags`, `respawnPlayer`, `cameraTarget`, `keyValueActor`, `keyValueTexture`, `getAnimDuration`, `forceAnim`/`setAnimMatch`, `jump`, `thrust`, `particleXYZ`/`particleXYZVector`, `postMsg`; animation driver `WorldEffects_AdvanceAnimation` vs `FUN_00475c70`; polyobj `poly_prepare`/`poly_transform`/`poly_claim`/`poly_retire` vs `0x498200`/`0x484c00`/`0x498e00`.

Verified in detail: argument order/rounding (`FUN_0043e510` ↔ `lrintf`), result tag assignments (INT 1, FLOAT 2, STRING 3, ENTITY 5), push order for the verbose LOS five-value results (z,y,x,detail,kind) and for finder lists (entities + count), count caps (cap 0/negative unlimited, stop after `++n == cap`), entity offsets/masks (`0x54/0x58/0x11c`, `0x24`, `0x68`, `0xa4/a8/ac`, `0x134`, `0x148`, `0x1b8`, `0xe0`, `0xec`, `0x120`, player record fields), trace mask bits 1/2/4, face flag test `0x10800`, actor filter solid/non-polyobj/self, cylinder radius/height and 0.1 rim pushback, ray-face tolerances (`-0.001`, `-0.0001`, `0.1`), `wq_edge_sign` intent, animation event map `{0,72,73,74,75,76,77,78,8..14}`, flags word bit handling, end/loop messages (1/7 plus remap), jitter/deadline formula, `SEQ_SetState`/`NextState`/`EquivFrame` semantics, polyobj `basis`/`rotate` signs, key→entity-field mapping (`angle`→`+0xa4`, `pitch`→`+0xa8`, `yaw`→`+0xac`), local-vertex pre-rotation, owner/radius/height/E4, and `swingDirection` sign (`1.0` when new distance > old, `-1.0` otherwise).

## What I did NOT verify

- The exact closest-feature/reach arithmetic of `wq_hull_face`/`wq_closest_on_outline`/`wq_reach` against `0x466c00`, `0x465f40`, `0x465080` and the full `0x45eb80`/`0x45fb00` sweep (only flags, tolerances, offsets, masks and the cylinder overlap were compared).
- The port's texture-projection transform (`l->uBase/vBase/surf`, rotated `texSys` vectors, `f->uv[2..3]`, `f20`) against the exact `0x498200`/`0x484c00` texture-vector handling; renderer-side equivalence was not tested.
- Full `0x461700`/`0x45fec0` mover mode-1 physics beyond the lift+horizontal-sweep path (F-04), and `clearLineOfMotion` slope-slide/push side effects.
- The literal 21-entry level name/title table in `world_players.c` (the decompile exposes only the table base string, not the packed entries).
- The hidden `acos` operands emitted as `CONCAT44` in `findNonThinkingVisible` (first cone) and `findActorsInCone`/`findVisibleActorsInRange`; the port's `acos(dx/len)` / `acos(-dz/len)` forms were accepted because the visible reflection conditions and `prims_query_selftest.c` expectations agree, but the operand itself is not readable in the C decompile.
- Whether retail `fild` vs raw-float read applies to `int*`-typed float parameters (F-06); no disassembly or binary was available to settle the contradiction between the two file comments.
- RNG stream equivalence for `getRandomPlayer` (distribution only, F-07) and `performDamage` (`PcodePrims_Rand()` provider behavior when unset returns 0).
- Runtime values of retail's uninitialised trace self field (`+0x40`) in the non-verbose LOS helpers (F-03).
- Floating-point tie behaviour of `lrintf` vs retail's x87 `fistp`/`ROUND` at exact `.5` boundaries (e.g. `armour * 0.3` in `performDamage`).
- Not exercised: any test binary/selftest; prims outside the sampled set (`sendLiteral`, `download`, `openPDD`, `playMusic`, `playFlicSequence`, `validLevel`, `getPlayerName2`, `unSetPower`, `pcBreak`, `remove`, `linkSubactor`, `offsetSubactor`, `setVertical`, `getFaceBelow`, `actorAlreadyMoving`, etc.), and `world_players.c` join/leave/allocator bookkeeping.
- No verification of `WorldEffects_Install` vs `WorldQuery_Install` ordering was needed for F-01: both hold the same `Map*`, and `WorldQuery_Install` is only a cache of key data; the defect occurs at first `poly_link`/`poly_transform` after install regardless of order.

---

## Resolution (coordinator, 2026-12-22)

| Finding | Outcome |
|---|---|
| F-01 (HIGH, moved brushes transformed twice in world queries) | Fixed in `world_query.c`; regression checks in `prims_query_selftest.c` |
| F-02, F-05 | Fixed in the same change |
| F-06 | Not a defect: retail loads the integer with `fild`; the port agrees |
| F-03, F-04, F-07 | Low; accepted and documented in the source |

Found afterwards in play, not by this audit: `I_CVFI` rejected strings. Retail 0x457eb4 only
relabels a non-float, and `StockBackpack` / `BackpackPickup` pass item names through a float
member that way. Fixed in `vm.c` / `values.c` with a round-trip test.

These fixes have not been re-audited.
