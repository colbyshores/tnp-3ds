# Parallel-round integration audit — HEAD `df416f6`

- **Verifier model:** `litellm/deepseek-v4.1-flash` (variant `high`) — independent of the drafting agents.
- **Date:** 2026-12-05
- **Scope:** committed `HEAD` `df416f6` *engine: coordinator wiring for exec, menu commands, snd_pow* plus the immediately preceding round (`136ffa2` pcode named queries / `5066038` audio `snd_pow` / `0e398bd` menu+exec), audited from a clean `git archive HEAD` export at `/tmp/kilo/headverify`. Read-only against Ghidra authority; no real-repo edits other than this file; no name-ledger changes.
- **Verdict:** **PASS WITH FINDINGS.** Clean-export build and every individual lane suite pass; the engine boots and the new exec/menu/`snd_pow` seams behave as claimed. Two Medium findings bound the round's claims (a clean-tree `make check` break, and registered-but-inert named-query prims), with four Low/Info findings on docs, short-read handling, and binary hygiene.

## Findings

| ID | Sev | Location | Claim | Evidence | Fix |
|----|-----|----------|-------|----------|-----|
| F1 | Medium | `src/engine/world/tests/Makefile.world:91,93,110` | `make -f Makefile.world check` builds and runs all three world tests. | On a clean export (no `world_motiontest`), `check` runs `world_selftest` 268/0 then dies at `./world_motiontest`: `No such file or directory`, Error 127, rc=2. `MOTION` is defined at line 110, *after* the line-91 prerequisite list, so it expands empty; the line-93 recipe expands later and runs the unbuilt binary. Explicit `make motiontest` then `check` passes. Only `Makefile.world` has this forward reference. | Move `MOTION`/`MOTION_SRCS`/`MOTION_HDRS` above the `check` rule, or make `check` depend on the `motiontest` target. |
| F2 | Medium | `src/engine/pcode/prims.c:2087,2116`; `src/engine/entity/entity.c:486-494`; `src/engine/entity/entity.h:212` | Named queries `findActorNamed` / `findAllActorsNamed` are implemented. | Both scans read the entity's `+0x1c` string index (`ENTITY_O_STRING_INDEX`). `key_name` returns `ENT_KEY_DEFERRED` and writes nothing (PD-E4: no interner), and nothing else in the tree writes `+0x1c`. All live entities keep the pinned init 0, so every nonzero name id never matches and id 0 can match an arbitrary unnamed entity. Registration is retail-faithful (decomp `74371-74372` registers both), but the ported behaviour is inert. Reachability in COMPANY is unverified. | Either implement PD-E4 before relying on these prims, or keep them explicitly fault-by-name/disclosed as inert; add a selftest proving match/no-match against a populated `+0x1c`. |
| F3 | Low | `src/engine/pcode/prims.c:85-86,137-143`; `docs/PHASE3-TRACKER.md:30` | `moveActor`, `findActorNamed`, `findAllActorsNamed` "remain unregistered". | The registrations exist at `prims.c:2219,2220,2238`, added in `136ffa2`; the tracker row still lists them as "next content gaps". The prose contradicts the table. | Update the header block and tracker row; state that registration is deliberate and note the PD-E4 producer gap. |
| F4 | Low | `src/pal/desktop/pal_fs.c:80-86` (used by `src/engine/engine_subsystems.c:907`) | `exec` refuses oversized files rather than truncating. | True for `size > cap-1`, and confirmed at runtime (5221-byte file → `Unable to EXEC`). However `PAL_FS_Read` issues a single `read()`: a short read or `EINTR` is returned as-is (negative → 0), and `exec_read_disk_exact` accepts `n < size` without error, yielding a silently truncated/empty config. Pre-existing, but HEAD's new reader inherits it. | Loop until EOF, and fail the exec if `n != size` or `read()` returned an error. |
| F5 | Low | tracked at `HEAD`: `src/engine/pcode/tests/pcode_selftest-asan`, `values_selftest-asan`, `src/engine/scene/tests/scene_anim_realtest-asan`, `scene_entity_realtest-asan`, `src/engine/world/tests/world_selftest-asan` | Committed test artifacts are reproducible from source. | Five ASan binaries are tracked (~8.6 MB); three are modified in the working tree (`git status`), so the checked-in bytes no longer correspond to `HEAD` sources and cannot establish a sanitizer result. `.gitignore` already ignores some `*-asan` names, so the tracked set is inconsistent. | `git rm --cached` the binaries, widen `.gitignore` to `**/*-asan`, and run sanitizer lanes from source. |
| F6 | Info | `src/engine/engine_subsystems.c:1001-1003`; `src/engine/console/console.c:203-214` | The `snd_pow` cvar and the engine share one default. | `Console_AddVariable` does not invoke `cb` at registration, so the cvar's default is inert until first set; correctness relies on `EngineAudio_Init` independently resetting `g_snd_pow` to the same `AUDIO_SND_POW_DEFAULT` 1.04. Both match today (bits `0x3f851eb8`). A future default change or a second `AUD_Init` would silently diverge. | Invoke the callback once after registration, or have the audio subsystem read the cvar, and stop resetting `g_snd_pow` unconditionally in `AUD_Init`. |

## Verified

- **Clean-export build:** `make -C src/engine clean && make -C src/engine` succeeds (`rc=0`) from the `git archive` export, with `make boundary` reporting `PAL boundary OK`. The Makefile has no header-dependency tracking (`-MMD`/`-include *.d` absent), matching the tracker disclosure; the export avoids stale objects.
- **Lane suites from the export:** pcode opcode table 139; `pcode_selftest` 10,686/0; `values_selftest` 376/0; `vm_selftest` 1,253/0; `prims_selftest` 337/0; console 62/0; menu 29/0; world `world_selftest` 268/0 and `world_script_selftest` 13/0; scene animation 18/0; audio `engine_audio_realtest TC/TNP.VPK` 75/0. `world_motiontest` passes when built explicitly.
- **HEAD exec reader (live engine):** `+exec` runs a normal file (`fromexec`, `two`); a 5221-byte file is refused (`Unable to EXEC`) instead of truncated; `;`/`#` are comments outside double quotes and a quoted `;` is preserved (`q`, `semi;colon` printed; `notsep` not executed). This closes prior MC2-2 (silent truncation) and the literal-path half of MC2-1; the reader now tries `Resource_LoadFile`, then the literal path, upper-case path, then `TC/`.
- **Provider lifecycle:** init order is RES, MM, MAP, R, TEX, SEQ, ENT, PC, NET, AUD, CON, MNU with reverse shutdown; teardown clears the sound, handicap, player, and unregistered-observer callbacks, and `PC_Shutdown` clears the observer/object resources. No callback can outlive its provider on the normal path.
- **CALLAS/self scoping (`136ffa2`):** the VM saves and restores `selfPoolCount` across the frame, and `PC_OP_CALLAS` clamps the alternate self to both `PC_ENTITY_MAX_SLOTS` and the bound pool count before entering the frame and changing self. This resolves the prior self-pool concern.
- **`snd_pow`:** default is exactly `1.04f` (`0x3f851eb8`); the console callback rejects non-finite and clamps to `[MIN,MAX]`; both spawn and position-refresh attenuation paths read `g_snd_pow`. The realtest's `d=100`, priority 5 → `-120` is algebraically consistent with the documented law.
- **Menu → console:** START/QUIT stage retail strings (`RULE_SKILL n`, `QUIT`); the frame drains them through `Console_StuffCmd`. Live check: `RULE_SKILL 2` then `RULE_SKILL` reports `RULE_SKILL = 2 [0.00, 3.00]`; `+QUIT` sets the flag consumed by `engine_main.c:1009`, so the frame loop stops. Console input is processed before menu input.
- **Authority:** the Ghidra decomp (`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`) confirms retail registers `findActorNamed`/`findAllActorsNamed` at `74371-74372` and documents the `+0x1c` name-id scan, so the port's registration is faithful even though the producer is deferred.

## Not verified

- **No live windowed menu interaction.** Menu action wiring was checked by code inspection and by the console path it feeds; the SDL window/menu click path was not driven in this pass.
- **No COMPANY runtime.** Whether COMPANY actually calls the named queries (and with which name ids) is unknown, so F2's in-game impact is unmeasured.
- **No sanitizer run on HEAD sources.** The tracked ASan binaries are stale and partly dirty (F5); no ASan/UBSan build of the export was executed. Bounds conclusions above are from source review plus the exec runtime cases.
- **VPK-dependent paths** other than the audio realtest (map load, script execution against the real `SCRIPTS.RPC`) were not exercised.
- **Audio check count discrepancy:** the suite requires a VPK argument and does nothing without one; with `TC/TNP.VPK` it reports 75/0. The earlier "81/0 without VPK" note is not reproducible from HEAD and should not be cited.

## Overstated

- **"`make check` is green."** Only true in a dirty workspace where `world_motiontest` was already built. On a clean checkout it fails (F1). Lane sign-off must use a clean export or the `motiontest` target.
- **"Named queries / moveActor are done"** (`136ffa2` subject) and the tracker's "next content gaps moveActor/findAllActorsNamed" are both wrong in opposite directions: the prims are registered (F3) but the named ones cannot match a named actor (F2).
- **Committed ASan binaries as sanitizer evidence.** The checked-in bytes predate `HEAD` and three are dirty, so they prove nothing about the current sources (F5).
- **Audio "81 checks, 0 failures."** Reproducible for `audio_fake_test` (81/0); the VPK suite adds 18/0 and `engine_audio_realtest` 75/0 (174 total). This corrects the prior note that called 81/0 unreproducible — the prior run had conflated the three binaries.

## Integration fixes re-verification

- **Re-verified HEAD:** `96b2794` *engine: fix HEAD integration audit findings* (parent `df416f6`). Working tree clean.
- **Method:** fresh `git archive HEAD` export at `/tmp/kilo/headverify2` with `TC` and `research/sources` symlinks; `make -C src/pal`, `src/asset`, `src/engine`; requested suites; live engine runs. No real-repo edits besides this append.

| ID | Status | Re-verification evidence |
|----|--------|--------------------------|
| F1 | **FIXED** (at `052e267`) | `052e267` adds the explicit `$(MOTION): $(MOTION_SRCS) $(MOTION_HDRS)` rule (`-o $@`), with `motiontest: $(MOTION)` and `motioncheck: motiontest`. From a fresh export with the binary removed, `make -C src/engine/world/tests -f Makefile.world check` returns `rc=0`: the explicit rule builds `world_motiontest` with the full `MOTION_SRCS` plus `libasset.a`/`libpal.a`/SDL libs, then `world_selftest` 268/0, motion `PASS`, `world_script_selftest` 13/0. `make motiontest` and `make motioncheck` also return 0. The intermediate `96b2794` state was NOT fixed (builtin-rule link failure); `052e267` corrects it. |
| F2 | **FIXED** (scoped) | COMPANY run logs `world: 79 entity names interned into +0x1c` and `world: 258 entities spawned`, exit 0. `Object_StringIndex` searches `stringCount + serviceCount` via `Object_String`, case-insensitively, returns 0 on miss; object selftest 341/0 covers case-insensitive hit, extended service index, miss, NULL, and out-of-range `Object_String`. Real-object probe on `SCRIPTS.RPC` (2325 strings + 345 services) passes 18/0 with bounds checks. Named-prim selftest covers hit/miss/self-exclusion/`findAll`/zero-match. Residual (Low, pre-existing scope): only map-spawned actors are interned once at the end of `Engine_SpawnWorldEntities`; entities spawned later by scripts and `name` KVs set after spawn still stay 0 because `key_name` remains `ENT_KEY_DEFERRED`. |
| F3 | **FIXED** | `prims.c` now lists `findActorNamed`/`findAllActorsNamed`/`moveActor` as self-contained registered; only `postMsg`, `thrust`, and the angle/dist family remain unregistered. Tracker row now says "named queries/moveActor in `136ffa2`; prims 337/0; no unregistered prims in COMPANY". |
| F4 | **FIXED** (residual note) | `PAL_FS_Read` loops on short reads, retries `EINTR`, stops at EOF. Live: `+exec tnp.cfg` from the export root executes the file (`Unknown command: bind` xN, exit 0); a 5000-byte file is refused (`Unable to EXEC t_big.cfg`). Residual (Low): a non-`EINTR` `read()` error breaks the loop and returns a partial count, and `exec_read_disk_exact` still accepts `n < size` without error; the API cannot distinguish EOF from hard error. |
| F5 | **FIXED** | `git ls-files` returns no `*asan` paths; `.gitignore:112` ignores `*-asan`; the clean export contains none. The five binaries are deleted from the index in `96b2794`. |
| F6 | **FIXED** | `engine_subsystems.c:1046-1050` records retail's no-callback-at-registration behavior and states `AUD_Init` already set the same default; the cvar is still registered with `AUDIO_SND_POW_DEFAULT` (1.04f, `0x3f851eb8`). |

### New-defect checks

- **Interning ordering:** correct for map actors. `Engine_InitSubsystems` (which runs `PC_Init` and binds `SCRIPTS.RPC`) precedes the frame-path `Engine_SpawnWorldEntities`; interning runs at the end of that function, after `Entity_World_Spawn`, actortype binding, and player spawn. No entity exists before spawn, and `+0x1c` is written only after the object is bound. Runtime script spawns remain unininterned (see F2 residual).
- **Extended table bounds:** no defect. The loader bounds `stringCount` against the remaining blob and checks `stringCount * 4` overflow; `serviceCount` comes from a bounded named-table parse. `Object_String` checks `index < stringCount` then `index - stringCount < serviceCount` and returns NULL otherwise; the real-object probe confirms `Object_String(stringCount + serviceCount)` is out of range and `Object_StringIndex` misses safely. The `stringCount + serviceCount` sum can only wrap with an impossible multi-GiB object.
- **KV `name` lookup:** no defect. `Map_FindKey` bounds-checks the world-actor index and KV indices and compares keys with `map_streq_ni` (case-insensitive); `Entity_KVIndex` supplies the same world-actor index used at spawn.
- **Shared names:** no defect found. `Engine_InternEntityNames` assigns the same id to every live actor whose `name` KV resolves; `findAllActorsNamed` pushes one entity per match and counts them; `findActorNamed` returns the first match excluding self. No dedicated shared-name test exists, but the loop is per-entity and does not deduplicate.
- **PAL read loop on EOF/EINTR:** correct. `read() == 0` breaks (EOF); `read() < 0 && errno == EINTR` retries; otherwise it breaks and returns the bytes read. The only residual is the un-signalled hard-error/partial case noted under F4.
- **`Entity_SetInt` target:** `ENTITY_O_STRING_INDEX / 4 == 7` is a valid member index (`ENTITY_MEMBER_COUNT == 111`), so the interning write lands at byte `+0x1c` rather than silently failing range validation.

### Clean-export build/test result

- **Build:** `make -C src/pal`, `src/asset`, `src/engine` all `rc=0` from the fresh export; `make -C src/engine boundary` reports `PAL boundary OK`.
- **Suites:** pcode opcodes 139; `pcode_selftest` 10,686/0; values 376/0; VM 1,253/0; prims 337/0; object 341/0; object real-probe 18/0; world selftest 268/0, script 13/0, motion PASS (individually); menu 29/0; console 62/0; audio fake 81/0, VPK 18/0, realtest 75/0; boundary PASS.
- **Engine:** `--vpk TNP --vpk MAPS --map 'MAPS\COMPANY.VBM' --frames 3` exit 0, 258 entities spawned, 79 names interned, frame 3 `ft_ms=27`; `+exec tnp.cfg` loads; 5000-byte exec refused.
- **Composite acceptance:** `make -C src/engine/world/tests -f Makefile.world check` returns `rc=0` on a fresh clean export at `052e267` (F1 fixed).

### Final verdict

**PASS WITH RESIDUAL LOW.** All six findings are fixed at `052e267`. F2–F6 are verified fixed with the noted F2/F4 residuals (both Low and pre-existing in scope). F1 is fixed: a fresh export with the motion binary removed builds it via the explicit `$(MOTION)` rule and `make -C src/engine/world/tests -f Makefile.world check` returns `rc=0` (268/0 selftest, motion `PASS`, 13/0 script). `motiontest` and `motioncheck` still work. The engine clean-builds, all individual lanes pass, and the COMPANY interning/named-query path is live (79 names). The only residuals are the two Low scope notes below; none block sign-off.

### F1 clean-tree acceptance (`052e267`)

Fresh `git archive HEAD` export to `/tmp/kilo/headverify3`, with `TC` and `research/sources` symlinked to the real repo. `make -C src/pal` / `src/asset` / `src/engine` returned 0/0/0 and `world_motiontest` was absent.

```
make -C src/engine/world/tests -f Makefile.world check   # rc=0
cc ... world_motiontest.c ../world.c ... ../../../asset/libasset.a ../../../pal/libpal.a ... -o world_motiontest
world_selftest: 268 checks, 0 failures
./world_motiontest
PASS
13 checks, 0 failures
```

After `rm -f world_motiontest`, `make -f Makefile.world motiontest` rc=0 (rebuilt via the explicit `$(MOTION)` rule) and `make -f Makefile.world motioncheck` rc=0 (`PASS`). Other statuses re-checked at this HEAD: boundary OK; pcode 10686/0, values 376/0, prims 337/0, object 341/0; vm 1253/0; menu 29/0; console 62/0; scene 18/0; audio 81/18/75; COMPANY 79 names interned, 258 entities, 3 frames, rc=0; exec logs the 22 `Unknown command: bind` lines and refuses the 5,000-byte file; no `*-asan` files tracked.
