# Verification — `camera-pcode.md` (shipping follow camera)

**Verifier model:** `deepseek-v4.1-flash high`
**Date:** 2026-12-05
**Subject:** `research/notes/analysis/camera-pcode.md` (221 lines)
**Verdict:** **PASS WITH FINDINGS** — the headline (desired XY = target XY; no behind-offset in the follow position) is upheld. Branch-map, member-offset, and citation errors must be corrected before §4.4 / §6.1 / §8 are used as the key for the unresolved view-angle search.

**Method / inputs.** Independently parsed `SCRIPTS.RPC` and `DEFAULT.RPC` with the throwaway disassembler `/tmp/kilo/camera/rccdis.py`; addresses below are pcode-body addresses. `SCRIPTS.RPC` SHA-256 `0da973a570ac3c776acc5245f9d4001f1d3da73dc5dfa454da4ddeee842a368f` (RCC-OBJ 2.17); `DEFAULT.RPC` SHA-256 `782ca38223496b2cf001b38dcab87442a512076a5b412f2c5d737f4bb024cc88` (RCC-OBJ 2.1). Both match the note. Member offsets use the pinned rule in `research/notes/analysis/entity-members.md` §0: byte offset = `4 * memberIndex`.

**Evidence notation.** `0xADDR` = pcode instruction. "note:N" = line N of `camera-pcode.md`. Severity: **High** = headline wrong; **Moderate** = statement/offset/branch map wrong enough to mislead follow-up work; **Low** = precision/citation error with no effect on the pinned math.

---

## 1. Findings

| # | Sev. | Note location | Finding | Decisive evidence |
|---|---|---|---|---|
| M1 | Moderate | note:11 | "the camera scripts live only in `SCRIPTS.RPC`" is false. `DEFAULT.RPC` carries a parallel camera implementation; only the exact service name `CameraUpdatePosition` is absent. | `DEFAULT.RPC`: `Camera` service `0x8314`, `CameraThink` `0x84f6`, `CameraDormantInterpolation` `0x856e`, `CameraLookThink` `0x8699`, `CameraUpdatePositionOutrage` `0x872a`. The engine binds the follow by exact name (`PC_FindScriptByName("CameraUpdatePosition")`), so the analyzed service is still the right one, but the note must disclose the alternate camera service and whether it can win the `Camera` service name by load order. |
| M2 | Moderate | note:157, note:177 | `self[52]` is `+0xd0`, not `+0xd4`. `+0xd4` is `self[53]`; `+0xd8` is `self[54]`. | `entity-members.md` §0: offset = `4*m`; `4*52 = 208 = 0xd0`. The note's own span `self[49..54] = +0xc4..+0xd8` uses `4*m` and contradicts `+0xd4` for `self[52]`. A search for the view reader keyed on `+0xd4` will hit the wrong slot. |
| M3 | Moderate | note:153–155 | The `nat[2] != 0` branch is conflated with its `local3 & 128` and `local3 & 256` sub-branches. The `{π/2, π/2, 3π/2}` writes and the `cameraAngleAdjust` write are **not** common to the whole branch. | See §2 below. In short: the `256` sub-branch (`0x11ac3–0x11ae5`) is hysteresis-only and writes no view angles; the `128` sub-branch (`0x11ae8–0x11b0e`) writes `self[52]=Tilt·π/180`, `self[49]=π/4` (not `π/2`), `self[41]=target.member[41]−π/2`; the `else` (`0x11b11–0x11b52`) is the only one that writes `target.member[41]=cameraAngleAdjust(target.member[41])` and `self[49..51]={π/2,π/2,3π/2}`. `0x11ae8` is the `!256` test, not the `256` branch. |
| M4 | Low | note:217 | The §8 grade for "yaw to `self[41]`" cites `0x11af1/0x11b26/0x11b2e`, which are all `self[52]` writes. | `0x11af1`, `0x11b26`, `0x11b2e` are `I_DPSF 51 34` (`self[52]`). The `self[41]` writes in the `nat[2] != 0` path are `0x11b0c` (`= target.member[41]−π/2`) and `0x11a4d`; the level path writes `0x11b6f`. The conclusion survives, the basis does not. |
| L1 | Low | note:137 | XY velocity copies are gated on `!(local3 & 8)` in the pseudocode; bytecode copies them regardless. | `0x11c42` `JZ 0x11c51`; `0x11c45–0x11c4f` is only the position snap; `0x11c51–0x11c5b` sets `self[29]/self[30] = target.member[29]/[30]` and is reached whether or not `local3&8`. Move `self.vx/self.vy` out of the inner `if`. |
| L2 | Low | note:127–128, note:116 | Z snap comparisons are strict; the note uses `>=`/`<=`. The `999999` cap is in the Z spring, not §4.1. | `0x11be6–0x11c09`: `vz>=0 && newz > local12` (`0x11c01` `JLE` skips on `<=`); `vz<0 && newz < local12` (`0x11bf0` `JGE` skips on `>=`). `local12 = min(local12, local24=999999)` is `0x11ba8–0x11bb1`. |
| L3 | Low | note:98, note:214 | The `0x11691–0x116be` range shows `local26 = nat[5]` and the `+7/−10/−64` deltas; it does **not** show the default `25` or clamp `[0,25]` (nat registration facts). | `0x11691` reads `nat[5]`; the `±10/±7` and `−64` are `0x1169c–0x116be`. The note's §2 cites decomp `112812`; the decompiled body was not available for verification here (see §4). Grade the deltas V, the default native/G. |
| L4 | Low | note:79 | `local3 &= ~0x601` should be `~0x600`; the note also says it clears bit 0. | `0x1162b` `I_PSHIW -1537` = `0xFFFFF9FF` = `~0x600`, clearing bits 9 and 10 only. |
| L5 | Low | note:180 | "`cameraCode==706` path" label is inverted for the `findNonThinkingVisible` half. | `0x11552` `EXNI nat[16]`; `0x11554` `706`; `0x11557` `JEQ 0x115b4`. `cameraCode == 706` **skips** the `findNonThinkingVisible` block (`0x1155a–0x115b0`); the 706 path is the `findActorsInRange`/`UnFreeze` loop. Section is declared unresolved, so this is a label error. |
| L6 | Low | note:136 | `spawnXYZ` is called with `self` as the first of four arguments. | `0x11c60` `I_SELF`, `0x11c61/63/65` locals 10/11/12, `0x11c67` `CALLD spawnXYZ[212]/4`. |
| L7 | Low | note:143 | The post-spring state-bit update is omitted from the `done:` pseudocode. | `0x11cb9–0x11ccd`: if `!(target.member[71] & 0x04000000)`, `local3 |= 1536` before the output write at `0x11ccf–0x11cd6`. |

---

## 2. Exact `nat[2]` view-angle branch map (supports M3)

`0x11ab5`: `nat[2]`; `0x11ab7` `JZ 0x11b57` (level path when `nat[2]==0`).

When `nat[2] != 0`:

1. `0x11aba`: `local3 & 256`; `0x11ac0` `JZ 0x11ae8`.
2. **`local3 & 256` set** (`0x11ac3–0x11ae5`, hysteresis only):
   - `0x11ac3–0x11acd`: `fabs(self[41] - self[54])`; `0x11ad2` `JGT 0x11ae5` on `> 0.0174532`.
   - If `<= 0.0174532`: `local3 |= 128`; `local3 &= ~256`.
   - If `> 0.0174532`: `local3 &= ~256`.
   - Both cases `JMP 0x11b54`. **No `self[49..54]` writes.**
3. **`!(local3 & 256)` and `local3 & 128`** (`0x11ae8` `JZ 0x11b11`; `0x11af1–0x11b0e`):
   - `self[52] = local26 * 0.0174532` (Tilt in radians).
   - `self[49] = 0.7853981` (`π/4`, `0x3f490fda`).
   - `self[41] = target.member[41] - π/2`.
   - No `self[50]`, `self[51]`, `self[53]`, `self[54]` writes.
4. **`!(local3 & 256)` and `!(local3 & 128)`** (`0x11b11–0x11b52`):
   - `local3 |= 256`.
   - `target.member[41] = cameraAngleAdjust(target.member[41])` (`0x11b19–0x11b24`, writes back to the **target**, not `self`).
   - `self[52] = local26 * 0.0174532`.
   - `self[53] = 0`.
   - `self[54] = target.member[41] - π/2`.
   - `self[49] = π/2`, `self[50] = π/2`, `self[51] = 3π/2`.
   - `JMP 0x11b54`.

Level path (`nat[2]==0`, `0x11b57–0x11b8d`): if `local3 & 8`, jump straight to the Z spring; else `local3 &= ~0x180`, `self[41]=cameraAngleAdjust2(self[41])`, `self[52]=self[53]=self[54]=0`, `self[49]=π/2`, `self[50]=π/2`, `self[51]=3π/2`.

Earlier `local0 != 0` 128 path (`0x11a23–0x11a4f`): if `local3 & 128`, then if `local15 == 0` set `self[52]=Tilt`, `self[49]=π/4`; then `self[41]=target.member[41]−π/2` regardless of `local15`.

Consequence for the note: the **only** load-bearing claim that survives untouched is "the look-down pitch value is stored in `self[52]` in the non-level sub-branches." The surrounding branch description, the `{π/2,π/2,3π/2}` universality, and the `0x11ae8`/`256` labelling are wrong.

---

## 3. Claims upheld (spot-check, not exhaustive)

| Claim | Evidence |
|---|---|
| Desired XY = target XY; no `cos/sin·heading` term in the desired position | `0x11a56–0x11a60` (`local10=target.member[26]`, `local11=target.member[27]`); `0x11a66–0x11a92` only touches Z |
| `Camera` init state (`self[55]=0`, `self[56]=0`, `self[21]=INT_MIN`, `self[22]=1`, `self[9]=-1`, `self[71] |= 0x40010060`, `self[24]=CameraThink`, `DLY -1`) | `0x1112e–0x11155` |
| `CameraThink` snaps pos+angles and chains to `CameraLookThink`; `self[11]=nat[2]` | `0x11319–0x1136b` |
| `CameraLookThink` revert path: `self[26..28]=target`, `self[28]+=96`, zero angles, `self[24]=CameraThink` | `0x114a6–0x114ef` |
| Height presets `{128,384,256}` from `local4 & {0x02000000, 0x01000000, 0x00004000}`; floor clamp `target.z+member[56]+128` | `0x1165d–0x1168f`, `0x11a94–0x11ab3` |
| Z spring rate 5, slew `{1200,2400}`, `dt`-scaled, snap-on-reach | `0x11b8f–0x11c09` |
| XY spring rate 7.5, snap when `d < 2*radius` | `0x11c0b–0x11cb7` |
| Output `nat[1]=float(local3)`, `nat[4]=local18` | `0x11cd1–0x11cdc` |
| `CameraDormantInterpolation` is the `"nextDormant"` keyframe path, not the gameplay follow | `0x11378–0x1142e` |
| `DEFAULT.RPC` has **no** exact `CameraUpdatePosition` (only `CameraUpdatePositionOutrage`) | `DEFAULT.RPC` name table / `0x872a` |

Verdict on the headline: **U (upheld).** The desired position in the engine-bound service is the player XY verbatim; the behind-offset in `camera.md` §9 is refuted for this service.

---

## 4. Limitations

1. **Native decompiled body unavailable.** `tnp_decompiled.c` was not present in the workspace or `/tmp`; the note's §2 line citations (19239–19295, 79826–79846, 19254, 19269, 19285–88, 79836–79840, 112812) could not be re-read. The evidence index (`/tmp/kilo/ev_all.txt`) corroborates the name/call path (`FUN_00415330` → `"CameraUpdatePosition"`, `"camera lost target\n"`, caller `VP_Frame@00480a10`, callee `FUN_00459470`), but the native body and argument-binding claims remain un-independently-verified here. The pcode side of the binding (`nat[1]`, `nat[3]`, `nat[4]`, `nat[2]`) is verified.
2. **Service-name collision not tested.** M1 shows a second camera implementation exists. Whether `DEFAULT.RPC`'s `Camera` can shadow `SCRIPTS.RPC`'s `Camera` at load time (and thus change the think chain) was not tested; it does not affect the exact-name follow service, which is unique to `SCRIPTS.RPC`.
3. **Rendered camera transform still unresolved.** The note's §6.1 conclusion stands: the pcode writes the tilt to `self[52]` and yaw to `self[41]`, but the entity→client-record angle sync was not traced. The M2 offset error and M3 branch-map error specifically degrade the starting point for that trace; fix them first.

---

## 5. Required corrections before the note is used downstream

1. Replace note:11 with: `DEFAULT.RPC` has a parallel camera set (`Camera`, `CameraThink`, `CameraLookThink`, `CameraDormantInterpolation`) and `CameraUpdatePositionOutrage`, but not `CameraUpdatePosition`; the follow is bound by exact name to `SCRIPTS.RPC 0x1151f`.
2. `self[52]` = `+0xd0` everywhere (note:157, note:177); `+0xd4` is `self[53]`.
3. Replace the §4.4 `nat[2] != 0` bullet and the `0x11a23`/`0x11ae8` parenthetical with the four-case map in §2 above.
4. Re-cite §8 "yaw to `self[41]`" to `0x11b0c` / `0x11a4d` / `0x11b6f` and note that the `cameraAngleAdjust` write at `0x11b24` targets `target.member[41]`.
5. Move the XY velocity copies outside the `!(local3 & 8)` guard (note:137); use strict `>` / `<` snaps (note:127–128); move the `999999` cap to §4.2 (note:116).
6. `~0x600` (note:79); relabel `cameraCode == 706` (note:180); add `self` to the `spawnXYZ` call (note:136); add the `local3 |= 1536` post-spring step (note:143).
