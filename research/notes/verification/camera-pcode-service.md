# Verification — keep synthesized camera angle source, do not execute `CameraUpdatePosition`

**Verifier model:** `deepseek-v4.1-flash high`
**Date:** 2026-12-06
**Subject:** the decision recorded in `src/engine/camera/camera.h`
(§"WHAT IS STILL SYNTHESIZED", lines ~242–275) and `src/engine/engine_frame.c`
(§SYNTHESIZED, lines ~51–68): the port synthesizes the camera entity angle source and
**does not execute** the shipping pcode service `CameraUpdatePosition`.
**Verdict:** **PASS WITH FINDINGS** — the decision stands on three independent grounds
(unregistered prims, world mutation outside the lane, no shipped writer for the gating
natural). One stated consequence is **wrong as written** (F1) and one enumeration is
incomplete (F2); both are rationale-text defects, not decision-breaking.

**Scope discipline.** This audit created/edited exactly this file. No other
`src/`, `tools/`, note, Ghidra workspace, git, or `/mnt/nas/Vaults` content was touched.
The working tree already contained modified `camera.h` / `engine_frame.c` and unrelated
HUD files; those were preserved.

**Inputs.**
- `SCRIPTS.RPC` SHA-256 `0da973a570ac3c776acc5245f9d4001f1d3da73dc5dfa454da4ddeee842a368f`
  (RCC-OBJ 2.17; 345 services / 1242 routines / 235 prims / 51 nats).
- `DEFAULT.RPC` SHA-256 `782ca38223496b2cf001b38dcab87442a512076a5b412f2c5d737f4bb024cc88`
  (RCC-OBJ 2.1; 215 services / 446 routines / 139 prims / 30 nats).
- Disassembly: `/tmp/kilo/camera/rccdis.py`, `/tmp/kilo/camera/full.txt`
  (`SCRIPTS.RPC` bodies), `/tmp/kilo/camera/ALL.txt`. Addresses below are pcode-body
  addresses. Member byte offset = `4 * memberIndex`.

**Evidence notation.** `V` = shown by code at the named offset; `G` = inferred from a
single anchor / documented mechanism. "comment:N" = line in `src/engine/camera/camera.h`.

---

## 1. Findings

| # | Sev. | Comment claim | Finding | Decisive evidence |
|---|---|---|---|---|
| **F1** | **Moderate** | With `cameraCode==0`, the trace block "adds +pi to `self[41]` every frame (0x1155a-0x11562), which locks the yaw hysteresis (0x11aba-0x11ae5) in the 256 state after frame 1 — `self[52]`/`self[54]` then stop tracking the player." | **The +pi is a scoped temporary, not persistent state.** On a normal prim return it is subtracted unconditionally. On the unregistered-prim fault the VM aborts at the call, so the `−pi` and the entire angle state machine (including 0x11aba) never run. In neither case does the claimed 256-state lock occur. | Add: `0x1155a` `EXSF self[41]`; `0x1155c` `PUSHF pi`; `0x11561` `ADD`; `0x11562` `DPSF self[41]`. Call: `0x11582` `CALLD findNonThinkingVisible[83]/9`. Subtract/store: `0x11587` `EXSF self[41]`; `0x11589` `PUSHF pi`; `0x1158e` `SUB`; `0x1158f` `DPSF self[41]` — straight-line, unconditional. Fault: `vm_call_prim` sets `PCVM_PRIM_UNREGISTERED` and returns `-1` (`src/engine/pcode/vm.c` ~948–966); `PC_OP_CALLD` does `goto finished` on that return (~2142). The angle state machine is at `0x116d0`/`0x11a00` onward. |
| **F2** | **Moderate** | "Six more normal-path prims are unregistered" (total implied: 8, with `copyFloatToInt` + `findNonThinkingVisible`). | **The service needs ten unregistered prims, not eight.** Also missing: `dotProduct` (0x117f0) and `crossProduct` (0x1188e, 0x118c7). Both are after the first fault, so the blocking conclusion is unchanged, but the comment's enumeration is incomplete. | `prims.c` registry has no `dotProduct`/`crossProduct` (also absent: `copyFloatToInt`, `copyIntToFloat`, `findActor`, `cameraAngleAdjust`, `cameraAngleAdjust2`, `spawnXYZ`, `angleToActor`, `findNonThinkingVisible`). Service calls: `0x117f0` `CALLD crossProduct[53]/6`; `0x1188e` and `0x118c7` `CALLD dotProduct[63]/6`. Registered: `fabs`, `sqrt`, `sin`, `cos`, `remove`, `playSound`, `findActorsInRange`. |
| **F3** | **Low** | "a per-frame temp-actor spawn/remove (0x11c67/0x11c7a)" | The spawn block is **conditional**, not per-frame. It is entered only when the `0x11c39 JZ` condition is false; the other path jumps over it. The removal is still real world mutation, so the conclusion (service mutates live state) is unaffected. | `0x11c39` `JZ ->0x11c60` (condition false → spawn block at `0x11c60`); fall-through `0x11c3c–0x11c5b` copies position/velocity and `0x11c5d` `JMP ->0x11cb9`, skipping `0x11c60–0x11c7a`. |
| **F4** | **Low** | "`cameraCode` is not a console variable in tnp.exe (nats bind lazily to same-named cvars, default 0)" | **Half-true as worded.** No *native* registration site registers `cameraCode` (VP_Init registers `CameraTilt`, `CurrentTime`, `FrameTime`); but `PC_CreateObjectVars` registers every natural through `CON_AddVariable`, so after `SCRIPTS.RPC` loads, `cameraCode` exists as a console variable. The verified, load-bearing fact is: **no shipped script or config writes it**. The literal default `0` is `G`, not `V` — the available notes pin the allocation/registration mechanism (`pcode-calling.md` §5) but not the default argument. | `camera-pcode.md:76` lists `nat[16]=cameraCode`; `pcode-calling.md:44–46,165–171` pins `MM_Malloc(0x24,"unnatural")` + `CON_AddVariable`/adoption. No `cameraCode` in `research/notes/names/console.csv`; only `cl_clientsidecamera 0` in `unpacked/TNP/LAN.CFG`; no native site. |
| **F5** | Info (supports) | (implicit) no writer exists | **Cross-object aliasing checked and ruled out.** Because `PC_CreateObjectVars` adopts an existing console variable by case-insensitive name, a `cameraCode` natural in another object could alias the same block. `DEFAULT.RPC` has none: its `nat[16]` is `rule_monsters`, `nat[20]` is `CameraTilt`. So no second-object writer exists. | `rccdis.py` nat tables: `DEFAULT.RPC` nats = 30, `nat[16]='rule_monsters'`, `nat[20]='CameraTilt'`, no `cameraCode`; `SCRIPTS.RPC` `nat[16]='cameraCode'`. |

---

## 2. Claims upheld

| Claim | Grade | Evidence |
|---|---|---|
| Service dispatch is not the gap: entry at `codeAddr+1` (`0x11520`), self bound, whole-object code window; `Object_FindService` + `PcodeVm_SetSelf` reproduce retail `PC_CallService` (`FUN_00459470`, decomp 79826–79846). | V | `world_resolve_entry` (`src/engine/world/world.c:195–220`) sets `entryPc = codeAddr+1`; `world_run_bound` (`:472`) calls `PcodeVm_Execute`; `CameraUpdatePosition` `codeAddr=0x1151f`, body starts `0x11520`. |
| `cameraCode == 706` (`0x11552–0x11557`) **skips** the `findNonThinkingVisible` trace block and jumps to the `findActorsInRange` watchdog at `0x115b4`; the `0` value runs the trace block. | V | `0x11552` `EXNI nat[16]`; `0x11554` `706`; `0x11557` `JEQ ->0x115b4`; trace block `0x1155a–0x115b0`. |
| First fault on the default path is `findNonThinkingVisible` at `0x11582`; first fault on the 706 path (with a live target) is `copyFloatToInt` at `0x11617`. | V | `0x11582` `CALLD findNonThinkingVisible[83]/9`; 706 path reaches `0x1160a` `EXSE self[8]`; `0x11611` `JNE`; `0x11614` `END` when target `== -1`; `0x11617` `CALLD copyFloatToInt[40]/1` when present. Both names absent from `prims.c`. |
| Service mutates world state outside the angle lane: player yaw wrap, watchdog writes member[25]/member[86] + `playSound`, temp actor spawn/remove. | V | `0x11b19–0x11b24` wraps `target.member[41]` via `cameraAngleAdjust`; `0x115d1–0x11606` writes `member[25]`/`member[86]` and calls `playSound`; `0x11c67` `spawnXYZ`, `0x11c7a` `remove` (conditional — F3). |
| `self[52]`/`self[54]` are the angle destinations the service would write. | V | `0x11a0f` `DPSF self[52]`; `0x11af9`, `0x11b2e` `DPSF self[52]`; `0x11b3d`, `0x11b78` `DPSF self[54]`. |
| The camera/engine-frame edits are comments-only. | V | `git diff` of `camera.h` + `engine_frame.c`: 47 insertions / 6 deletions, **zero** non-comment (`^[+-]` excluding `^*`) lines. |
| The world readme and other modified HUD files are unrelated and preserved. | V | `git status`: only `camera.h`, `engine_frame.c`, and pre-existing HUD files modified. |

---

## 3. Why the decision still stands

Even after removing the unsupported hysteresis-lock sentence, three independent facts keep
`CameraUpdatePosition` unrunnable as a source of the port's camera angles:

1. **It faults before writing `self[52]`/`self[54]`** on both reachable gates: `cameraCode==0`
   faults at `findNonThinkingVisible` (0x11582); `cameraCode==706` faults at
   `copyFloatToInt` (0x11617). Ten prims are unregistered (F2).
2. **Executing it would mutate live state** the port does not model on that lane: the
   player/target yaw wrap (0x11b19–0x11b24), the watchdog `member[25]`/`member[86]` writes
   and sound (0x115d1–0x11606), and a conditional temp-actor spawn/remove (0x11c67/0x11c7a).
   A correct run needs those semantics too, not just the prim stubs.
3. **The gating natural has no shipped writer.** `SCRIPTS.RPC` `nat[16]` is `cameraCode`;
   no store/inc/dec/compound-alter in the full 345-service + 1242-routine listing writes
   index 16; no shipped config sets it; `DEFAULT.RPC` has no `cameraCode` natural to alias
   (F5). The 706 branch is therefore unreachable in normal play, so the service's actual
   per-frame angle output cannot be reproduced without inventing the mode.

Finding F1 does not rescue the service: it is a rationale-text error, not an argument that
the service would work if run.

---

## 4. Required corrections (comments only)

1. **Delete/rewrite F1.** Replace "adds +pi every frame … locks the yaw hysteresis in the
   256 state after frame 1" with: the `+pi/−pi` pair brackets `findNonThinkingVisible` and
   nets to zero on normal return; on the unregistered-prim fault the VM aborts at the call,
   so the `−pi` and the angle state machine never run. The surviving point is only that
   `cameraCode` has no shipped writer.
2. **Fix F2.** Say **ten** unregistered prims, adding `dotProduct` (0x117f0) and
   `crossProduct` (0x1188e/0x118c7) to the list, or say "at least eight more" without a
   count that can be falsified.
3. **Fix F3.** "a conditional temp-actor spawn/remove (0x11c67/0x11c7a)" — not "per-frame".
4. **Fix F4.** "no native registration and no shipped writer" rather than "not a console
   variable"; grade the literal default `0` as inferred (`G`).

---

## 5. Checks run

- `make -C src/engine/camera/tests test` — passed; transport suite 45 checks, 0 failures.
- `make -C src/engine/clactors/tests test` — passed; `clactors_entity: 24 checks, 0 failures`.
- `make -C src/engine -j4` — succeeded; nothing to rebuild (objects newer than comment edits).
- `src/engine/tnp_engine --frames 3` — exit 0 (headless; no pack mounted, so `SCRIPTS.RPC`
  unavailable in that run).
- `make -C src/engine boundary` — `PAL boundary OK`.
- `git diff` inspection — camera/header and engine-frame changes contain no non-comment lines.

---

## Verdict

**PASS WITH FINDINGS.** The decision to keep the synthesized angle source and not execute
`CameraUpdatePosition` is supported by the unregistered-prim gap, the out-of-lane world
mutation, and the absence of any shipped `cameraCode` writer. The comment's hysteresis-lock
consequence (F1) is unsupported and must be corrected, and the prim list (F2) undercounts
by two. These are documentation defects; they do not change the runtime decision.

---

## 6. Re-audit 2026-12-06 (post-fix comments)

**Scope.** Read-only review of the revised rationale text; the only write is this appended
section. `git diff src/engine/camera/camera.h src/engine/engine_frame.c` remains
comment-only — every changed line is a `*` continuation line, no non-comment source changed.
No Ghidra, no name apply, no vault write.

**Disposition of the four requested fixes.**

| Fix | Required | As revised | Verdict |
|---|---|---|---|
| **F1** | Delete the +pi/hysteresis-lock claim; state abort-before-state-machine and the paired subtract. | camera.h now says the default path "aborts at the unregistered findNonThinkingVisible (0x11582) before the angle state machine (0x11a00/0x11aba) runs; the 0x1155a +pi add is paired with a 0x11587 subtract on normal return, so the earlier 'hysteresis lock' claim was wrong." | **Accurate.** Listing: `0x1155a` `EXSF self[41]`, `0x1155c` `PUSHF pi`, `0x11561` `ADD`, `0x11562` `DPSF self[41]`; `0x11582` `CALLD findNonThinkingVisible[83]/9`; `0x11587` `EXSF self[41]`, `0x11589` `PUSHF pi`, `0x1158e` `SUB`, `0x1158f` `DPSF self[41]`. No stale lock claim survives. (The only remaining "hysteresis" text is the unrelated local3 128/256 gate at camera.h:309.) |
| **F2** | Ten unregistered prims incl. dotProduct/crossProduct. | Count is now ten (eight listed plus the two first-fault names) and both vector prims are included, but the name↔offset mapping is **swapped**: "dotProduct (0x117f0), crossProduct (0x1188e/0x118c7)". | **Count right, mapping wrong.** SCRIPTS.RPC prim table entry 53 = `crossProduct`, entry 63 = `dotProduct`; CALLD decodes `-54 -> idx 53`, `-64 -> idx 63`. So the calls are `0x117f0 crossProduct[53]/6`, and `0x1188e` + `0x118c7 dotProduct[63]/6`. Both are unregistered and both follow the first fault, so the blocking conclusion is unchanged; this is a citation defect (F6). |
| **F3** | Say conditional spawn, not per-frame. | camera.h: "a conditional temp-actor spawn/remove (0x11c67/0x11c7a)". | **Accurate.** `0x11c39 JZ ->0x11c60`; the fall-through `0x11c3c-0x11c5b` jumps to `0x11cb9`, skipping `0x11c60-0x11c7a`. Not per-frame. |
| **F4** | `cameraCode` becomes a console var after object load; default 0 inferred, not pinned. | camera.h: "not a console variable in tnp.exe (nats bind lazily to same-named cvars, default 0, FUN_00459a60) ... after object load it becomes a console variable, so the default 0 is inferred, not pinned." | **Substance fixed, minor tension (F7).** "not in tnp.exe" vs "becomes a console variable after object load" is consistent (no native registration, script-created later), and the load-bearing sentence explicitly grades the default as inferred. The parenthetical still states "default 0" unqualified before the inference sentence; recommend deleting that clause so the inference grade is not undercut. |

**F6 (Low–Moderate, new): dot/cross name swap.**
- camera.h:265-266 reads `dotProduct (0x117f0), crossProduct (0x1188e/0x118c7)`.
- Correct: `crossProduct (0x117f0)`; `dotProduct (0x1188e, 0x118c7)`.
- Evidence: `/tmp/kilo/camera/full.txt` `0x117f0  CALLD -54 -> crossProduct[53]/6`;
  `0x1188e` and `0x118c7  CALLD -64 -> dotProduct[63]/6`;
  `rccdis.py` `prim_name()` maps `idx = -code-1`, SCRIPTS.RPC table entry 53 is
  `crossProduct`, entry 63 is `dotProduct`. The earlier note's own F2 evidence row had this
  mapping right; its "Required corrections" item 2 and the new comment copied the swapped
  prose. No impact on the decision, but the citation is still inaccurate.
- Remaining count/label note: "Ten normal-path prims" is loose — `copyFloatToInt` is on the
  `cameraCode==706` path and `findNonThinkingVisible` is the default-path first fault, not
  both "normal path". Total distinct is correctly ten.

**F7 (Info, new, cosmetics).**
- `engine_frame.c` duplicated the pointer sentence: "See camera.h for the corrected full
  citation. See camera.h for the full citation." Delete one.
- camera.h F4 parenthetical "default 0" noted above.

**Re-run evidence (this session).**
- `make -C src/engine/camera/tests test` — 45 checks, 0 failures (matches the claimed
  baseline; the "105" figure is not emitted by this target).
- `make -C src/engine boundary` — `PAL boundary OK`.
- `git diff` of the two camera files — comment-only, zero non-comment changed lines; no
  behavior change, so a headless rerun is not independently informative here.

**Verdict (re-audit): PASS WITH FINDINGS.** All four requested corrections landed in
substance: F1's false consequence is gone, F2 is ten, F3 is conditional, and F4 grades the
default as inferred. One citation error remains (F6: dotProduct/crossProduct offsets
swapped) plus cosmetic duplicate/inference wording (F7). Neither reopens the blocker; the
synthesis decision still stands.
