# Message pump / level-start verification audit

- Reviewer model: `litellm/deepseek-v4.1-flash`, variant `high`
- Mode: adversarial verification (assume drafter wrong), isolated copy, no Ghidra/git/network
- Scope: claims 1-6; evidence `evidence/tnp_decompiled.c`, `evidence/SCRIPTS.RPC`, `evidence/rpc_dis`
- Baseline selftest: `world_msg_selftest: 22 checks, 0 failures`

## Verdict: **FAIL**

Claims 1, 2, 3 and 5 are substantially supported (with some port-only deviations), but claim 4 is incomplete on the polyobj path and level-start ordering/gates, claim 1 has queue-lifecycle/lifetime divergences, and claim 6's assertion that the selftest would fail on wrong code is falsified: 7 of 10 mutations survived.

## Findings

| id | severity | file:line | evidence (decomp line) | fix |
|---|---|---|---|---|
| V-01 | High | `src/engine/world/world_level.c:202-237` | Retail `SV_SpawnWorldActors` calls `InitializePolyobjData(piVar11)` before the polyobj gate/spawn (`evidence/tnp_decompiled.c:126006`), and after the polyobj services calls `InitializeServerPolyobjData(piVar11, iVar5)` on an accepted polyobj (`:126062-126070`). `world_level.c` calls neither; `poly_prepare`/`poly_claim` exist in `world_effects.c:439,571` but `WorldEffects_Install` (`world_effects.c:1345`) has no call site in `src/`. | Call poly prepare before spawning/running poly services and call the server claim (or install effects) after the filter; keep destroy-on-reject ordering. |
| V-02 | High | `src/engine/world/world_level.c:156-159,224-245` | Retail level start (`:106491-106515`) runs setup calls, `common_pre`, `<level>_pre/default_pre`, `SV_SpawnWorldActors`, **then `BuildFaceCellGrid()`**, then `common_post/<level>_post/default_post` **only when `(DAT_006c174c & 2) == 0`**. Port runs pre/post services in `world_level.c:158-159,244-245`, never calls `BuildFaceCellGrid` there (port builds it earlier inside `Map_Load`, `map.c:2344-2346`), and has no `DAT_006c174c & 2` gate. | Move/ensure grid build after actor spawn and gate post services on the retail flag; add a port counterpart for the flag. |
| V-03 | High | `src/engine/world/world_level.c:156-183`; `src/engine/entity/entity.c:729-731` | Retail start calls `FUN_00401000` (clears actor array), `FUN_00473bf0`, and `FUN_00450dd0` (`:106491-106493`); `FUN_00450dd0` (`:71772-71784`) zeroes the `0xc00`-dword (512×0x18) message pool before pre services. Port never resets the message pool at `World_SpawnLevel`, and `Entity_Destroy` explicitly omits draining a destroyed actor's message queue / clearing its PCsav (`entity.c:729-731`). Retail `Actor_Destroy` clears the PCsav pointer (`:1122-1124`) and drains the queue via `FUN_00459b30` (`:1125-1130`). With only 511 usable records, destroyed-actor queues leak entries and the pool eventually exhausts. Also missing spawn gates `_DAT_006c188c != 0.0` (`:125970`) and `(DAT_006c174c & 1) == 0` (`:125973`, `:126007`). | Reset `w->msg.pool` (and coroutine state) at level start; drain/clear actor queue and PCsav index in the destroy path; add the missing gates where the port models those flags. |
| V-04 | Medium | `src/engine/world/world_msg.c:162-175` | Retail `clearMessages` (`FUN_0044ec30`, `:69935-69970`) drains the queue and returns; it never touches `+0x1b0`/PCsav. Port `World_ClearMessages` also frees the coroutine (`co[].owner = 0`) and zeroes `+0x1b0` (`world_msg.c:171-174`). | Move suspended-process clearing to the destroy path (matching Actor_Destroy) and keep `clearMessages` queue-only. |
| V-05 | Medium | `src/engine/world/world_msg.c:302-307` | Retail guard exhaustion (`:79926-79927`, `:80063-80066`) logs `"No delay for Actor..."`, returns 0, and leaves `+0x64` unchanged. Port records a fault, forcibly sets next-think to `-1.0f` (`:306`), and returns 1, so the caller still runs animation. `world_msg_selftest.c:118-120` asserts this port behavior. | Either document as a deliberate port divergence (not a reproduction) or match retail: return 0 and leave `+0x64` untouched. |
| V-06 | Low | `src/engine/world/world_msg.c:119` | Retail `FUN_00459ba0` refusal condition is only alive bit `+0x11c & 0x80000000` and routine `+0x60 != 0` (`:80286`); it does not reject `param_2 == 0`. Port adds `type == 0` refusal. | Remove the extra rule or state it as a port-only guard; add a test if kept. |
| V-07 | Low | `src/engine/pcode/vm.c:2439-2442` | Retail `I_RAND` (`:78671-78680`) checks raw dword zero, but for tag 2 computes `(int)rand() % (int)FUN_0043e510()` with no zero/-1 divisor guard; float operands in `(-0.5, 0.5)` or `-0.0f` therefore divide by zero in retail. Port yields 0 for `m == 0 || m == -1` (and does not draw in some cases). The rounding helper itself matches (`FUN_0043e510` = `ROUND(in_ST0)`, `:52565-52576`). | Keep guard only as an explicit port decision; claim 3 should not say the float-zero/negative-edge cases match retail bit-for-bit. |
| V-08 | Low | `src/engine/pcode/vm.c:2202,2207` | Retail `I_DLY` adds to `_DAT_006bc66c` (`:78577`), the value field (`+0xc`) of the `CurrentTime` console variable registered at `:112808`; the script natural `CurrentTime` shares that cvar storage. Port adds `vm->clock` (`w->time`) instead, ignoring script writes to the `CurrentTime` natural and using a clock that is advanced after `Engine_RunPlayerThink` set the natural (`engine_frame.c:709-710`, `engine_subsystems.c:1089-1090`). | Use the bound `CurrentTime` natural value for the negative-next-think fallback, or explicitly document the divergence. |
| V-09 | Low | `src/engine/engine_subsystems.c:1025-1050`; `src/engine/world/world_msg.c:92-107` | Retail registers `AMsg`, `AMsgParm1..4` as console variables at `:71834-71838` (value field `+0xc`, confirmed from `FUN_0042f910` `param_1[3] = param_3` at `:40177`), and pump stores map exactly: `type/+4/+8/+0xc/+0x10` -> `0x6d494c/9cc/98c/a4c/a0c` (`:79928-79932`). Port maps `AMsgParm1..4` names to `p[0..3]` correctly, but never registers the five console variables in the port console; it only writes VM naturals directly. | If console visibility/shared storage is required, register port cvars for the five names (or document that only VM naturals exist). |
| V-10 | Medium | `src/engine/world/tests/world_msg_selftest.c:19-140` | Mutation run below: 7/10 plausible faults survived, including swapped `AMsgParm2/3`, disabled routine `< 0x14` flush, static record type change, single-pop clear, negative-delay change, RAND float truncation, and RAND drawing on zero. | Extend selftest to assert `AMsgParm1..4` in order, routine `< 0x14` flush, static `0x8000` record, full clear/reuse, destroy-drain, negative float/int delays, float RAND rounding/zero edge, and zero-draw semantics. |
| V-11 | Low | `src/engine/world/world_level.c:251-266` | When no start spots exist, retail `SV_PickStartSpot` (`:126403-126422`) logs `"Map has no startspots: using default"`, zeroes the first table entry, sets count to 1, and returns that default spot; port returns 0 and leaves the caller to use the origin (`engine_subsystems.c:866-867`). Otherwise the random/advance/wrap logic matches. | Match retail's default-spot path or record it as a port convention (the header already documents returning 0). |

## Mutation results (scratch copy of `world_msg.c` / `vm.c`)

Build used the supplied command against `scratch/mwork/src` with `-w` added; baseline from pristine tree: `22 checks, 0 failures`. Each mutation was applied alone, compiled, and run.

| id | file:line mutated | mutation | result |
|---|---|---|---|
| M1 | `world_msg.c:95` | Swap `"AMsgParm2"` and `"AMsgParm3"` in `parm[]` (breaks Parm2/Parm3 natural binding order) | **SURVIVED** (22 checks, 0 failures) |
| M2 | `world_msg.c:284` | Auto-think flag test `& 2u` -> `& 4u` (disable auto-think 0x2e) | KILLED (`auto-think message`, line 125) |
| M3 | `vm.c:2440` | `I_RAND` float operand `lrintf(n.v.f)` -> `(int32_t)n.v.f` (truncate instead of round) | **SURVIVED** |
| M4 | `world_msg.c:17` | `ROUTINE_MIN 0x14` -> `0x0` (disable routine `< 0x14` queue flush) | **SURVIVED** |
| M5 | `world_msg.c:126` | Pool-full threshold `WORLD_MSG_MAX` -> `WORLD_MSG_MAX - 1` (510 usable records) | KILLED (`511 usable records`, line 112) |
| M6 | `world_msg.c:170` | `World_ClearMessages` drain `do { pop } while(type!=0)` -> single `msg_pop` | **SURVIVED** |
| M7 | `world_msg.c:293` | Static `0x8000` record type `0x20` -> `0x21` | **SURVIVED** |
| M8 | `vm.c:2202` | `I_DLY` positive delay adds `vm->clock` instead of `next` | KILLED (lines 94, 96: delay accumulation/catch-up) |
| M9 | `vm.c:2439` | `I_RAND` raw-zero guard `if (n.v.i != 0)` -> `if (1)` (always draw/mod) | **SURVIVED** (zero result still 0 via `m==0` guard; draw count unobserved) |
| M10 | `vm.c:2199-2200` | Negative float delay `next = delay` -> `next = -1.0f` | **SURVIVED** |

## What I did NOT verify

- Static record contents at `0x515500` (the assumed `type = 0x20`, zero payload): only the address reference appears in the C decompile; no binary/data dump was provided.
- Exact binary operand at `0x4e49f4` for `frand`: the decompile prints `3.051851e-05`; I verified that decimal matches `1/32767` (and float `0x38000100`), but could not inspect the raw bytes or confirm the comment's address.
- Exact x87 tie behavior of `FUN_0043e510` beyond `ROUND(in_ST0)` (`:52565-52576`); I assumed round-to-nearest-even matching `lrintf`.
- Meanings/values of `DAT_006c174c`, `_DAT_006c188c`, `DAT_006c15c8/16c8/1758/175c`, and the `NOSKILL` strings at `DAT_00516b80/51b22c/51b228/51b224`; the C decompile only shows how they are used.
- Actual bytecode/bodies in `SCRIPTS.RPC`: strings confirm natural and service names, but `rpc_dis` name lookup returned `not found`; I did not disassemble routines/services or verify whether scripts clear `+0x120` bit 0 on process exit.
- Full `world_effects.c` polyobj implementation correctness (only the missing call wiring and order were checked), `BuildFaceCellGrid` collision semantics, and end-to-end engine behavior; verification was limited to source comparison plus the world selftest.
- The `SV_PickStartSpot` RNG float-to-int expression that the decompiler lost; the port's low-byte-of-`rand()` assumption remains unverified.
- Any Vaultwarden/credential tools (none used), Ghidra, git, or network access (none used).

---

## Resolution (coordinator, 2026-12-22)

| id | outcome |
|---|---|
| V-01 | Fixed: `WorldEffects_Install` runs before the level start; `World_SetPolyClaim` calls `InitializeServerPolyobjData`'s port after the filter. |
| V-02 | Grid build order kept (built from static faces at install; moving brushes re-link themselves). The `& 2` post-service gate arrives with the level-change slice. |
| V-03 | Fixed: pool + processes reset at level start; every actor death drains its queue and drops its process (`engine_entity_gone`). `sv_SpawnWorldActors` / flag 1 gates are not modelled (always spawn). |
| V-04 | Fixed: `World_DropQueue` (prim) vs `World_ClearMessages` (death). |
| V-05, V-07 | Kept as documented port guards. |
| V-06 | Fixed: the extra `type == 0` refusal is gone. |
| V-08 | Fixed: `CurrentTime`/`FrameTime` are refreshed after the clock advances, before PlayerThink and the sweep. |
| V-09 | Documented in `world_msg.h`: AMsg* are VM naturals only. |
| V-10 | Selftest extended (22 -> 33 checks) to cover each surviving mutant. |
| V-11 | Port convention, documented in `world_level.h`. |

Found after the audit while running real scripts: `I_DJNZ` decremented the value stack instead of
its local-variable operand (PC_Interpret case 0x78), and `runService` entered 0x14 bytes late.
Both fixed; six maps run 100 frames with zero script faults.
