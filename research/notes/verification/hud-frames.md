# HUD icon frame resolver — adversarial verification

**Reviewer model:** `litellm/deepseek-v4.1-flash` (variant `high`).
**Date:** 2026-12-08.
**Scope:** the uncommitted HUD frame slice:
`src/engine/hud/hud_frames.c`, `src/engine/hud/hud_frames.h`,
`src/engine/hud/tests/hud_frames_test.c`, `src/engine/hud/tests/frames_stubs.c`,
and the `hud_frames_test` target in `src/engine/hud/tests/Makefile`.
**Verdict:** **PASS WITH FINDINGS.**

## Verdict summary

| # | Question | Verdict |
|---|---|---|
| 1 | Are the three services present and correctly addressed in `SCRIPTS.RPC`? | **PASS** — `TranslateWeaponToInvAnim` `0x34ff7`, `TranslateItemToInvAnim` `0x34e60`, `TranslateArmorToPDDAnim` `0x34bd7`; all are Services, not Routines. |
| 2 | Does the VM run them without prims/self/entity context and leave the expected state in `AMsg`? | **PASS** — all three run to `I_END` with the key seeded in natural `AMsg` (index 0). |
| 3 | Do the resolved states map to the asserted `.sfd` frames? | **PASS** — independently checked against `ANIMS.SEQ`; every asserted sheet/frame pair is unique and correct. |
| 4 | Is the draw bridge valid (glyph, placeholder, clipping)? | **PASS** — `Hud_DrawIcon`/`Hud_DrawGlyph` receive valid glyphs; out-of-bounds pixels are skipped; failed resolution/provider draws the placeholder. |
| 5 | Do the requested suites pass? | **PASS** — frame test 25/25; pcode 10686/0 and 382/0; RPC scan 10700/0; `PAL boundary OK`; three headless engine frames, exit 0. |
| 6 | Is the header's description of the native result path accurate? | **FAIL (documentation)** — see F1. The implementation is semantically correct for these integer states. |
| 7 | Is the routine-fallback path correct? | **FAIL-LATENT** — see F2. Not exercised by shipped data. |
| 8 | Is the "six armor sheets" test description accurate? | **FAIL (test comment/coverage)** — see F3. Five armor sheets are asserted; the sixth table entry is a zero-mask sentinel. |

**Overall: PASS WITH FINDINGS.** The resolver produces the correct retail frames
from the shipped RPC/SEQ data, and the tested draw paths are safe. F1 is a header
wording error, F2 is a latent path that shipped objects never take, and F3 is a
test-description/coverage issue around the sixth armor table slot. None of them
changes the observed output for keys 1/2/4/8 (weapon), 1/2 (item), or 1/2/4/8/16
(armor).

---

## F1 — The native caller does not read the service result "off the x87 return"

`hud_frames.h` says:

> The native caller reads the result off the x87 return (`FUN_0043e510` =
> ROUND(ST0)); the port reads it back from the `AMsg` natural the service wrote,
> which is the same value.

Disassembly at the weapon HUD caller (`FUN_0041ce50`) shows the actual sequence:

```
41cf14: fstps  0x6d494c        ; store key/AMsg
41cf1a: call   0x459280        ; FUN_00459280(0, "TranslateWeaponToInvAnim")
41cf1f: flds   0x6d494c        ; reload AMsg written by the service
41cf28: call   0x43e510        ; convert AMsg to int
```

`FUN_0043e510` takes no arguments and does not return a service value; it reads
the x87 stack that the caller just loaded from `AMsg`:

```
43e510: fistpll 0x4f0f4c
43e516: mov    0x4f0f4c,%eax
...
43e521: ret
```

So the result is read from the `AMsg` global, not returned by the service on the
x87 stack. The header's "off the x87 return" wording is inaccurate.

This does **not** invalidate the implementation. The service deposits its integer
state into `AMsg` (`I_EXLI`; `I_DPNI N[0]`), and the port reads that natural
directly. Retail's natural is a console variable backed by a float, but the states
here are small integers, so the float round-trip and the native `fistpll`/ROUND
recover the same integer. The port's typed natural value is the same value for
this use. The tests confirm it: state 326/327/316/318 for weapon, 68/69 for item,
and 8/6/10/9/7 for armor.

**Fix:** correct the header sentence to say the native caller reloads `AMsg` and
converts it with `FUN_0043e510`; the port reads the same natural value directly.

## F2 — The `Object_FindRoutine` fallback enters at the wrong offset (latent)

`frame_run_service()` accepts a same-named Routine when no Service exists
(`hud_frames.c:63-67`) and always executes from `entryPc = 1`. That offset is
correct for a Service: `PC_CallScriptFunction`/`PC_Con_RunService` enter at
`codeAddr + 1`, skipping the service's one-byte locals-reserve byte, and
`PcodeVm_Execute` reads `code[entryPc - 1]` as the entry frame's locals count.

A Routine is different. `vm.c` pins the CALL contract: the routine entry header is
**two bytes** (`entry[0]` = locals reserve, `entry[1]` = argument count), and the
callee body starts at `target + 2` (`vm.c:50-55`, `vm.c:794-796`,
`vm.c:823-839`). Entering a routine at `+1` would execute the argc byte as an
opcode and would also derive the locals window from the wrong byte.

This is latent, not an observed failure: `Object_FindService` finds all three
names as Services in `SCRIPTS.RPC` (and the weapon/item names are Services in
`DEFAULT.RPC`; armor is absent there), so the fallback is not taken by shipped
data and there is no fallback test. If the fallback is kept, it must branch on
Service vs Routine and use the routine's two-byte header and CALL-style frame
setup; otherwise remove it and document the service-only contract.

## F3 — "Six armor sheets" is inaccurate; the sixth table entry has mask 0

The real-data test says:

```c
/* Armor keys -> the six armor sheets. */
```

It asserts five armor sheets (`Flakjak`, `Bodyarm`, `Reflctve`, `Heatarmr`,
`Nrgyarmr`). The retail table at `DAT_004ee908` has six 0x20-byte entries, but the
masks are:

```
slot 0: 0x01
slot 1: 0x02
slot 2: 0x04
slot 3: 0x08
slot 4: 0x10
slot 5: 0x00   (sentinel; never selected)
```

`SCRIPTS.RPC` maps keys 1/2/4/8/16 to states 8/6/10/9/7; key 32 (the port's
slot-5 model) falls through the armor service's `1..4`, `8`, `16` records to the
default state 138 (`Medkit`). The resolver faithfully returns that service result,
but the sixth HUD slot is not an armor sheet. This is a pre-existing disclosed
approximation in `hud_icons.c` ("entry i is modelled as bit i"), not a defect in
the new resolver's five assertions. It is worth fixing the test comment and
deciding whether the selection model should use the actual masks
`{1,2,4,8,16,0}` instead of `1<<i`; otherwise a caller passing bit 32 gets a
`Medkit` frame.

---

## Real-data results

Probe (temporary, `/tmp/kilo/state_probe_final.c`) against
`unpacked/TNP/SCRIPTS.RPC` + `unpacked/TNP/ANIMS.SEQ`:

| Kind | Key | State | `.sfd` | Frame |
|---|---:|---:|---|---:|
| weapon | 1 | 326 | Weapon1 | 16 |
| weapon | 2 | 327 | Weapon1 | 1 |
| weapon | 4 | 316 | Weapon1 | 0 |
| weapon | 8 | 318 | Weapon1 | 4 |
| item | 1 | 68 | Items2 | 1 |
| item | 2 | 69 | iMedkit | 0 |
| armor | 1 | 8 | Flakjak | 0 |
| armor | 2 | 6 | Bodyarm | 0 |
| armor | 4 | 10 | Reflctve | 0 |
| armor | 8 | 9 | Heatarmr | 0 |
| armor | 16 | 7 | Nrgyarmr | 15 |
| armor | 32 | 138 | Medkit | 0 (service default; see F3) |

An independent parse of `ANIMS.SEQ` matched each asserted sheet/frame pair to the
corresponding animation record (`w_saber`, `w_shotgun`, `w_assault_rifle`,
`w_crossbow`, the inventory medkit entries, and the `pdd_*` armor animations).
The `armor 32 -> Medkit` row is the service's own default, not a frame-resolver
mapping.

## Test evidence

```
$ cd src/engine/hud/tests && make hud_frames_test
$ ./hud_frames_test ../../../../unpacked/TNP/SCRIPTS.RPC ../../../../unpacked/TNP
hud_frames: 25 checks, 0 failures — PASS
```

The 25 checks are 8 guard-tier checks (NULL inputs, missing service, SEQ
unloaded, placeholder/provider-failure, and two clipping cases) and 17 real-data
checks (weapon, item, armor frames, sheet/index sanity, missing service, unloaded
SEQ, glyph blit, provider failure, glyph clipping).

```
$ cd src/engine/pcode/tests && make check
checks=10686 failures=0
values_selftest: 382 checks, 0 failures

$ make rpc RPC=../../../../unpacked/TNP/SCRIPTS.RPC
checks=10700 failures=0

$ cd src/engine && make boundary
PAL boundary OK

$ ./tnp_engine --frames 3
INFO: frame 1 ... frame 3 ...
(exit 0)
```

The engine run is headless and asset-free in this checkout (`no pack configured`,
`ANIMS.SEQ unavailable`, `SCRIPTS.RPC unavailable`), so it validates the frame
loop only, not the HUD frame path; the frame path is covered by the real-tier
test above.

## Changes made

No implementation, test, or build files were modified by this audit. The only
file created is this note. The pre-existing `M`/`??` entries in `git status`
(`.gitignore`, `hud/tests/Makefile`, `hud_frames.*`, `frames_stubs.c`,
`hud_frames_test.c`, and two net test binaries) were not touched.
