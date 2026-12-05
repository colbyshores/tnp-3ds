# Shipping follow camera — recovered from pcode (`SCRIPTS.RPC` / `DEFAULT.RPC`)

**Date:** 2026-12-05
**Lane:** camera pcode recovery. Scope = this note only. No `src/`, `tools/`, other notes, Ghidra workspace, `git`, or `/mnt/nas/Vaults` touched.
**Companion:** `camera.md` (native rig + open question #1). This note **settles `camera.md` §11 open question #1** and **corrects §9**.

**Evidence standard (AGENTS.md):** every claim cites a pcode address (from the disassembly below) or a `tnp_decompiled.c` line. **V** = shown by code at a named offset. **G** = inferred from a single anchor / shape. **PORT DECISION** = note silent, value proposed.

**Objects analysed (SHA-256 verified against existing extractions):**
- `SCRIPTS.RPC` `0da973a5…2a368f` — RCC-OBJ 2.17, info `0x4ef4b`, 345 services / 1242 routines / 235 prims / 51 nats, entsize 400.
- `DEFAULT.RPC` `782ca382…24cc88` — carries a parallel camera implementation (`Camera` 0x8314, `CameraThink` 0x84f6, `CameraDormantInterpolation` 0x856e, `CameraLookThink` 0x8699, `CameraUpdatePositionOutrage` 0x872a) but **not** the exact service name `CameraUpdatePosition`; the engine binds by exact name, so SCRIPTS.RPC is the service analysed here.
- Disassembler: throwaway `/tmp/kilo/camera/rccdis.py`; full listing `/tmp/kilo/camera/CUP.txt`. Opcode order/operand sizes from `rcc-freeze/rccobj.h`; jump semantics validated against `PC_Interpret` (`tnp_decompiled.c` case `0x13`, decomp 382–410): **jump target = opcode_addr + 1 + signed_short_operand** (verified: `I_JNE @0x1154a rel 7 → 0x11552` skips the `"CAMERA"` store).

---

## 0. Headline — the shipping camera hovers **directly above** the player; there is **no behind-offset**

`camera.md` §9 proposed a behind-player offset (`camPos = playerOrigin − headingVec·(D·cos Tilt)`) as a PORT DECISION. **The pcode refutes it.** The shipping `CameraUpdatePosition` sets the camera's desired XY to the **player's XY verbatim** and only varies **height** and **look-down pitch**. The native debug rig (`CL_UpdateConsolePlayerCamera`, `camera.md` §3) and the shipping pcode agree on the geometry and on every preset constant (384/256/128, +7/−10, −64). The "above and behind" framing in `FIRST_PERSON_REDIF.md` is the **pitch** (look-down) foreshortening, not a horizontal offset.

**V:** desired XY = target XY at `0x11a56–0x11a60` (`local10 = target.member[26]`, `local11 = target.member[27]`); no `cos/sin·heading` term is ever added to XY. See §3.

---

## 1. The camera is a script-driven actor with a think-routine state machine

`CAM_Init` (`0x414e90`, `camera.md` §1) spawns the camera actor and runs the `Camera` **service**. The scripts then drive the camera through a chain of **think routines** stored in the entity's think slot `self[24]` (`+0x60`), plus one engine-invoked **service**.

| script | kind | code addr | role |
|---|---|---|---|
| `Camera` | service | `0x1112d` | init: zero camera state, set flags, register `self[24]=CameraThink`, `DLY -1` |
| `CameraThink` | routine | `0x11303` | **first-frame snap**: copy player pos+angles → camera, then `self[24]=CameraLookThink` |
| `CameraLookThink` | routine | `0x11489` | dormant/look mode; on `self[11]≤0` reverts to `CameraThink` |
| `CameraDormantInterpolation` | routine | `0x1136e` | linear keyframe interpolation to a `"nextDormant"` actor (cutscene cam) |
| `CameraUpdatePosition` | service | `0x1151f` | **the per-frame gameplay follow** (engine-invoked, §2) |

**V (`Camera` init, `0x1112e–0x11155`):** `self[55]=0; self[56]=0; self[21]=INT_MIN; self[22]=1; self[9]=-1; self[71] |= 0x40010060; self[24]=CameraThink; DLY -1`.

**V (`CameraThink`, `0x1132c–0x1136b`):** `local0 = nat[1]` (player); `self[26..28] = local0.member[26..28]` (snap position); `self[42],self[43],self[41] = local0.member[42,43,41]` (snap pitch,roll,yaw); call `CameraDormantInterpolation`; `self[24]=CameraLookThink`; `self[11]=nat[2]`; `DLY 0.05`.

> **Consequence:** `CameraThink`/`CameraLookThink`/`CameraDormantInterpolation` are the **dormant / cutscene / observer** camera path (keyframe interpolation between `"nextDormant"` actors, `self[13]`=from, `self[14]`=to, `self[15]`=remaining-time, `DLY 0.05`). The **gameplay follow** is the `CameraUpdatePosition` **service**, invoked by the engine every frame (§2), not by the think chain.

---

## 2. Engine call path into `CameraUpdatePosition` (settles `camera.md` §2)

`CAM_UpdatePosition` = `FUN_00415330` (`0x415330`, decomp 19239–19295). It iterates 33 client slots (stride `0x4c` floats, base `&DAT_006d4c9c`) and for each live camera calls the service through `FUN_00459470` (`PC_CallService`, decomp 79826–79846):

```c
if (DAT_004ed458 == -1) DAT_004ed458 = PC_FindScriptByName("CameraUpdatePosition");   // 19254
for (slot in 33) {
  camEnt = slot[-2]; tgtEnt = slot[-3];
  if (camEnt && tgtEnt && both present) {
    if ((slot[0] & 1) == 0) {                                  // normal camera:
      fVar8 = slot[-5];                                        // engine flag/state word
      FUN_00459470(camIdx, svc, slot[0], (fVar8>>0x1c)&1, slot[-5], slot[-1]);  // 19269
      slot[0]  = (float)ret;   slot[-1] = DAT_006d4a0c;        // script return + angle out
    } else {                                                   // DEGENERATE (bit0): +96 Z, pitch+90
      camEnt[0x68..70]=tgtEnt[0x68..70]; camEnt[0x70]+=96;
      camEnt[0xac]=tgtEnt[0xac]; camEnt[0xa8]=tgtEnt[0xa8]+π/2; camEnt[0xa4]=tgtEnt[0xa4]-π/2;
    }
    if (camEnt[0x20] target lost) Sys_Log("camera lost target\n"); retarget;          // 19285–88
  }
}
```

`FUN_00459470` binds the four call args to the per-call natural args (decomp 79836–79840):
`param_3→nat[1] (AMsgParm1)`, `param_4→nat[2] (AMsgParm2)`, `param_5→nat[3] (AMsgParm3)`, `param_6→nat[4] (AMsgParm4)`; return value = `nat[1]`.

**V — argument binding into the service (prologue `0x1160a–0x11629`):**
- `local[2] = self[8]` — the camera's **target actor** (set by `cameraTarget` native / `CAM_Init` `cam+0x20`). If `-1` → `I_END`.
- `local[3] = copyFloatToInt(nat[1])` — camera **state word** (slot[0]).
- `local[4] = copyFloatToInt(nat[3])` — engine **flag word** (slot[-5]); its bits select the height preset (§3).
- `local[18] = nat[4]` — initial height (slot[-1]).
- `nat[2] = (slot[-5] >> 0x1c) & 1` — **mode bit** (checked at `0x11ab5`): selects the tilted-look branch vs the level branch (§4).

**V — global (non-arg) nats read by the service** (registered in `tnp_decompiled.c`): `nat[5]=CameraTilt` (default 25, `0x41c80000`, decomp 112812), `nat[6]=CurrentTime`, `nat[7]=FrameTime`, `nat[12]=a_momentummax`, `nat[13]=a_momentummin`, `nat[16]=cameraCode`.

---

## 3. Height and look-down tilt presets (settles `camera.md` §5, open q #2/#4)

**V (`0x1162b–0x116be`):**
```
local3 &= ~0x600                       ; clear state bits 9,10
if (local3 & 64) { local3 |= 1536; nat[1]=copyIntToFloat(local3); END }   ; early-out mode
if (local3 & 8)  local3 |= 512
if (local4 & 0x02000000) local18 = 128.0      ; height preset (engine flag word)
if (local4 & 0x01000000) local18 = 384.0
if (local4 & 0x00004000) local18 = 256.0
local26 = nat[5]                       ; CameraTilt (default 25)
local27 = 0                            ; height adjustment
if (target.member[42] < 0) { local26 -= 10; local27 = -64 }   ; player looking DOWN
else if (target.member[42] > 0) { local26 += 7; local27 = 0 } ; player looking UP
; (player pitch == 0 → no change)
```
So:
- **Height** `H = local18 ∈ {128, 256, 384}` (engine distance preset, slot[-5] bits) — **identical** to the native rig presets (`camera.md` §3).
- **Look-down tilt** `Tilt = CameraTilt + {+7 if player pitch>0, −10 if player pitch<0, 0}` degrees. `CameraTilt` default **25**, clamp [0,25]. This **confirms `camera.md` §5 PORT DECISION**: `CameraTilt` *is* the look-down pitch base, and the +7/−10/−64 deltas match the native rig exactly.

---

## 4. The follow math — `CameraUpdatePosition` normal path (`0x11a52–0x11cdc`)

`local[0]==0` (the normal case) branches at `0x11a02` to `0x11a52`. Constants: spring rate `local19 = 5` (`0x11a52`), sentinel ceiling `local24 = 999999` (`0x1153b`), `local21 = 0` (prologue).

### 4.1 Desired position (directly above player)
**V (`0x11a56–0x11ab3`):**
```
local10 = target.x ; local11 = target.y          ; desired XY = player XY (NO offset)
local12 = self.z                                  ; default desired Z = current
if (self.z > target.z + H + adj)                  ; camera above floor target
   || (target.flags & 0x800) || !(target.flags & 8):
     local12 = target.z + H + adj                 ; desired Z = player.z + H + adj
if (local12 < target.z + target.height + 128)     ; floor clamp
     local12 = target.z + target.height + 128
local12 = min(local12, 999999)                    ; sentinel ceiling (no-op normally)
```
where `H = local18` (§3), `adj = local27 ∈ {0,−64}`, `target.height = member[56]` (`+0xe0`).

### 4.2 Z spring (rate 5, slew-clamped, snap-on-reach)
**V (`0x11b8f–0x11c09`):**
```
slew = (target.speed < nat[12]/2) ? 1200 : 2400          ; nat[12]=momentummax
vz   = clamp((local12 - self.z) * 5, -slew, +slew)
self.vz = vz
newz = self.z + self.vz * FrameTime                       ; nat[7]
if (vz >= 0 && newz >= local12) { self.z = local12; self.vz = 0 }   ; snap
if (vz <  0 && newz <= local12) { self.z = local12; self.vz = 0 }
```

### 4.3 XY spring (rate 7.5, snap when close)
**V (`0x11c0b–0x11cb7`):**
```
dx = local10 - self.x ; dy = local11 - self.y
d  = sqrt(dx*dx + dy*dy)                                  ; CALLD sqrt[213]
if (!local21 && d < target.radius*2):                    ; member[55]=radius
    if (!(local3 & 8)) { self.x=target.x; self.y=target.y; self.vx=target.vx; self.vy=target.vy }
    goto done
else:
    tmp = spawnXYZ(self, local10, local11, local12)      ; CALLD spawnXYZ[212]
    ang = angleToActor(self, tmp)                        ; CALLD angleToActor[8]
    remove(tmp)                                          ; CALLD remove[183]
    speed = d * 5; if (!local21) speed *= 1.5            ; XY rate = 7.5
    speed = min(speed, slew)
    self.vx = speed * cos(ang)                           ; CALLD cos[42]
    self.vy = speed * sin(ang)                           ; CALLD sin[207]
done:
```
The camera is a **physics actor**: the service sets its velocity (`self[29..31] = +0x74..+0x7c`) and the engine integrates position. XY uses a throwaway `spawnXYZ`/`angleToActor`/`remove` to get the yaw to the desired point (no manual atan2).

### 4.4 View angles (the part that is **not** fully pinned — see §6)
The branch that sets the look-down pitch depends on `nat[2]` (mode bit) and `local3` flag bits:
- **`nat[2] != 0`** (`0x11aba–0x11b52`): sets `self[52] = Tilt·(π/180)` (look-down pitch), `self[41] = cameraAngleAdjust(target.yaw)` (yaw wrapped to [−90°,270°)), `self[54] = target.yaw − π/2`, and `self[49..51] = {π/2, π/2, 3π/2}`.
- **`nat[2] == 0 && !(local3 & 8)`** (`0x11b57–0x11b8d`): `self[41] = cameraAngleAdjust2(self[41])` (yaw wrapped to [−180°,180°)), **`self[52] = self[53] = self[54] = 0`** (level), `self[49..51] = {π/2, π/2, 3π/2}`.
- The `local3 & 128` / `local3 & 256` sub-branches (`0x11a23`, `0x11ae8`) set `self[52]=Tilt·(π/180)`, `self[41]=target.yaw−π/2`.

**V:** the look-down pitch is written to **`self[52]`** (`+0xd0`), and yaw to **`self[41]`** (`+0xa4`). `self[49..54]` (`+0xc4..+0xd8`) are camera-specific "view" angles stored in the entity's free member space.

### 4.5 Output to the engine
**V (`0x11cd1–0x11cdc`):** `nat[1] = copyIntToFloat(local3)` (state word returned → slot[0]); `nat[4] = local18` (height returned → slot[-1]); `I_END`.

---

## 5. Corrections to `camera.md`

1. **§9 / §11 open q #1 — SETTLED.** The shipping camera has **no behind-player offset**; desired XY = player XY (`0x11a56–0x11a60`). The §9 "behind-follow" PORT DECISION is **wrong** and should be replaced by §4 above (directly-above + height spring + CameraTilt look-down).
2. **§5 / open q #2 — CONFIRMED.** `CameraTilt` (default 25, clamp [0,25]) **is** the look-down pitch base, consumed at `0x11691` (`local26 = nat[5]`), with +7/−10 deltas by player pitch sign.
3. **§3 preset agreement.** The pcode height presets {384,256,128}, tilt deltas {+7,−10}, and aimdown height −64 are **identical** to the native debug rig — the two rigs share constants.
4. **§2 degenerate branch.** Confirmed in native (`+96 Z`, pitch +90°); the pcode `CameraLookThink` revert path also uses `+96 Z` (`0x114dc–0x114e8`).

---

## 6. Residual ambiguities (why this is **not** implemented as standalone code)

The follow **position** math (§4.1–4.3) and the **tilt value** (§3) are pinned. The following are **not** closed, so a faithful standalone `Camera_ComputeFollow` cannot be written without guessing:

1. **View-angle plumbing (blocking).** `CL_UpdateConsolePlayerCamera` (`camera.md` §3) copies the **client-actor record** pitch (`camRec+0x10`) into the view. The pcode writes the look-down tilt to **`self[52]`** (`+0xd0`) and yaw to **`self[41]`** (`+0xa4`), but the standard entity pitch is **`self[42]`** (`+0xa8`) — which the main `nat[2]==0` path does **not** write. The entity→client-record angle sync (`FUN_00401330` / client-actor update) is not traced, so it is unresolved whether the view reads `self[42]`, `self[52]`, or a `self[49..51]` cone. **Until this is pinned, the look-down cannot be reproduced in the render view.**
2. **`self[49..54]` semantics.** Set to `{π/2, π/2, 3π/2}` and `fabs(Δangle)/duration` (in `CameraDormantInterpolation`); likely a view frustum / angle-rate triple, but no native reader found. Uncharacterised.
3. **Mode/flag sub-modes.** `nat[2]` (slot[-5] bit 28), `local3` bits 8/128/256/512/1536, and target flags `0x800`/`0x8` select branches whose *triggering conditions* (who sets slot[-5] bits, what `0x800` means) are not pinned.
4. **Obstruction / `cameraCode==706` path (`0x11552–0x11606`).** `findNonThinkingVisible` trace (`0x11582`, 9 args incl. `850`, `self[42]`) + `findActorsInRange(self, 32768, 128, 0, 1000, -1)` loop that `UnFreeze`s actors and bumps `member[25]`/`member[86]` — a "camera stuck in geometry" recovery. Geometry and member meanings (11,12,13,19,45,46,67,69,70,86,88,89) not characterised.
5. **`CameraSpotBoxMaxZ` clamp.** `camera.md` §8 says the per-region Z ceiling is pcode-applied; the applying code is in the untraced obstruction/spot-box subpaths, not in §4.

**Decision (per task gate "implement ONLY if the math is fully pinned; do not guess"):** the position follow is pinned but the **view-angle plumbing is not**, so no `src/engine/camera/` implementation is justified. This note is the deliverable.

---

## 7. What is safe to port now (pinned subset)

If a partial port is wanted, only §3 + §4.1–4.3 are evidence-backed:
```
H    = engine distance preset ∈ {384,256,128}          ; slot[-5] bits
Tilt = CameraTilt(25) + (player.pitch>0 ? +7 : player.pitch<0 ? -10 : 0)   ; degrees
adj  = player.pitch<0 ? -64 : 0
desired = (player.x, player.y, player.z + H + adj)
desired.z = max(desired.z, player.z + player.height + 128)
slew = (player.speed < momentummax/2) ? 1200 : 2400
vz   = clamp((desired.z - cam.z)*5, -slew, +slew);  cam.z += vz*dt; snap on reach
d    = hypot(desired.x-cam.x, desired.y-cam.y)
if d < player.radius*2: cam.xy = player.xy; cam.vxy = player.vxy
else: cam.vxy = min(d*7.5, slew) * unit(desired.xy - cam.xy)
```
**Do NOT** wire the look-down pitch into the view until §6.1 is resolved.

---

## 8. Confidence summary

| claim | grade | basis |
|---|---|---|
| Camera is a pcode actor; gameplay follow = `CameraUpdatePosition` service, engine-invoked per frame | **V** | `FUN_00415330` 19254/19269; service prologue `0x1160a` |
| Think chain `Camera→CameraThink→CameraLookThink` is the dormant/cutscene path (keyframe interp) | **V** | `0x11303/0x11489/0x1136e` bodies |
| Desired XY = player XY (no behind-offset) | **V** | `0x11a56–0x11a60` |
| Height presets {384,256,128}; floor clamp `player.z+height+128` | **V** | `0x11668–0x1168f`, `0x11a94–0x11ab3` |
| Tilt = CameraTilt(25) + {+7,−10,0}; aimdown height −64 | **V** | `0x11691–0x116be` |
| Z spring rate 5, slew {1200,2400}, dt-scaled, snap-on-reach | **V** | `0x11b8f–0x11c09` |
| XY spring rate 7.5, snap when `d < 2·radius` | **V** | `0x11c0b–0x11cb7` |
| Look-down pitch written to `self[52]`, yaw to `self[41]` | **V** | `0x11af1/0x11b26/0x11b2e` |
| `self[49..54]` = view cone / angle-rate triple | **G** | written but no native reader |
| How `self[52]` tilt reaches the render view (vs entity `self[42]`) | **UNRESOLVED** | entity→client-record sync not traced |
| Obstruction / `cameraCode==706` / `CameraSpotBoxMaxZ` clamp math | **UNRESOLVED** | subpaths not characterised |
| Standalone `Camera_ComputeFollow` implementation | **NOT DONE** | blocked by view-angle plumbing (§6.1) |


---

## 8. Corrections from the adversarial audit (`verification/camera-pcode.md`, 2026-12-05)

- **M1 (DEFAULT.RPC):** fixed above — DEFAULT.RPC has a parallel camera service set but not the exact
  `CameraUpdatePosition` name; exact-name binding keeps SCRIPTS.RPC authoritative.
- **M2 (self[52] offset):** `self[m]` is `4*m`, so `self[52] = +0xd0`, `self[53] = +0xd4`, `self[54] = +0xd8`.
  The body text above is corrected; any reader search must use `+0xd0`.
- **M3 (branch map):** the `nat[2] != 0` region is three sub-branches, not one uniform block. The
  `local3 & 256` branch (`0x11ac3-0x11ae5`) is hysteresis-only and writes no view angles; the
  `local3 & 128` branch (`0x11ae8-0x11b0e`) writes `self[52]=Tilt*pi/180`, `self[49]=pi/4`, and
  `self[41]=target.member[41]-pi/2`; only the `else` (`0x11b11-0x11b52`) writes
  `target.member[41]=cameraAngleAdjust(...)` and `self[49..51]={pi/2,pi/2,3pi/2}`. `0x11ae8` is the
  `!256` test. The headline (XY = target XY) and the constants are unaffected.
- **L5:** `cameraCode == 706` (`0x11557 JEQ 0x115b4`) *skips* the `findNonThinkingVisible` block; the
  706 path is the `findActorsInRange`/`UnFreeze` loop.
- **L7:** the `done:` pseudocode must include the post-spring state update at `0x11cb9-0x11ccd`:
  if `!(target.member[71] & 0x04000000)`, set `local3 |= 1536` before the output write.
