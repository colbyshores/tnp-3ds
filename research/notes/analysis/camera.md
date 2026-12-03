# Third-person follow camera — `tnp.exe` (Vampire engine)

**Date:** 2026-12-02
**Analyst:** camera RE lane (subagent). Lane = `research/notes/analysis/camera.md` only. No `src/`, `tools/`, other notes, Ghidra workspace, `git`, or `retrokit` touched.
**Target:** canonical retail `tnp.exe` (`1b67aba5…af92b`), workspace `~/tools/ws/tnp_analysis` (read-only inspection of `decomp/tnp_decompiled.c`, `functions.csv`, `strings.txt`).
**Evidence standard (AGENTS.md):** every claim cites a function `@ addr` + a decompile line. **PINNED** = shown by code at a named offset. **PORT DECISION** = note/code silent; a value is proposed and labelled. A guessed offset is never presented as fact.

---

## 0. Headline — there are two camera paths, and the shipping one is pcode

The native binary contains the **camera rig plumbing** (spawn, per-frame think dispatch, render handoff, control surface, presets) but the **follow math itself — the offset behind the player along the view heading and the look-down angle — lives in pcode**, in the scripts `Camera` and `CameraUpdatePosition`, which are compiled into `scripts.rpc`/`DEFAULT.RPC` and are **not present as source or as native code in `tnp.exe`**.

Three native functions own the camera, all driven from `VP_Frame` (`0x480a10`):

| function | addr | role | anchor |
|---|---|---|---|
| `CAM_Init` | `0x414e90` | spawn the camera actor above the player, run the `Camera` pcode script | `V` — string `"CAM_Init:  Unable to spawn camera actor\n"` (`strings.txt:375`) |
| `CAM_UpdatePosition` | `0x415330` | per-frame: evaluate the `CameraUpdatePosition` pcode script per camera (the camera *think*) | `V` — strings `"CameraUpdatePosition"` (`strings.txt:379`) + `"camera lost target\n"` (`:378`) |
| `CL_UpdateConsolePlayerCamera` | `0x414ff0` | copy the camera actor pose into the render view globals; optionally run a **native** follow when `cl_ClientSideCamera` is set | `G` — sole writer of the view origin/angle globals (decomp 19312–19317) |

**Flow (PINNED):**
```
CAM_Init            spawn camera actor at player+512 Z, PC_CallScriptFunction(actor,"Camera")
  per frame (VP_Frame):
CAM_UpdatePosition  PC_EvalScriptFunction(camActor, "CameraUpdatePosition", …)  → writes camera ENTITY pose
                    (camera entity origin +0x68/6c/70, angles +0xa4/a8/ac)
CL_UpdateConsolePlayerCamera
                    camera client-actor record (stride 0xb0 @ DAT_005253cc) → render view globals
                    (DAT_006b8088 yaw, DAT_006b811c pitch, DAT_006b808c roll, DAT_006b8090/94/98 origin)
FUN_00486670 (R_RenderFrame, renderer.md §5)
                    builds the view matrix from those globals
```
The pcode camera writes the camera **entity**; `CL_UpdateConsolePlayerCamera` mirrors it into the **view**. The behind-player offset and look-down pitch are computed inside the pcode `CameraUpdatePosition` and are therefore **not recoverable from `tnp.exe`** (see §9, open question #1).

> **Correction to `renderer.md` §5.** That note says `FUN_00486670` "copies the camera position from `DAT_0051a380` into `DAT_006b8270..78`". `DAT_0051a380/384/388` are the **view rotation basis vectors** (forward axis), written by the view-matrix builder at decomp 120106–120112 and copied at 120680–120682 — not the camera position. The camera *position* reaches the view through `DAT_006b8090/94/98` (written only by `CL_UpdateConsolePlayerCamera`, decomp 19312–19314).

---

## 1. The camera actor — `CAM_Init` @ `0x414e90` (decomp 19138–19161)

```c
void __cdecl CAM_Init(int player) {                       // player = console player record
  if (*(int*)(player+4) != 0 && *(int*)(player+0x20) == 0) {   // guard: has-actor && no-camera-yet
    int tgt = *(int*)(player+0x90);                       // player's actor entity pointer
    *(float*)(player+0x98) = 0x43c00000;                  // = 384.0f  (camera distance field)
    if (tgt && (*(uint*)(tgt+0x11c) & 0x80000000)) {      // entity present flag
      int cam = Actor_Create(*(float*)(tgt+0x68),         // x = player.x
                             *(float*)(tgt+0x6c),         // y = player.y
                             *(float*)(tgt+0x70) - -512.0,// z = player.z + 512.0
                             0,0,0);
      if (cam == -1) Sys_Error("CAM_Init:  Unable to spawn camera actor\n");
      PC_CallScriptFunction(cam, "Camera");               // run the "Camera" pcode script on it
      *(int*)(player+0x94) = EntityFromIndex(cam);        // camera entity pointer
      *(int*)(*(int*)(player+0x94)+0x20) = FUN_00401330(*(int*)(player+0x90)); // cam+0x20 = target index
      *(uint*)(player+0x9c) &= 0xfffffdff;                // clear flag bit 9
    }
  }
}
```

**PINNED facts:**
- The camera is a **pcode-driven actor** (class string `"Camera"`, `strings.txt:374`), spawned **512.0 units above the player's actor origin** (decomp 19148).
- `player+0x90` = player actor entity pointer; `player+0x94` = camera actor entity pointer; `player+0x98` = a float initialised to **384.0** (decomp 19145); `player+0x20` = the camera's *target* entity index (set to the player).
- Entity layout used here: origin `+0x68/6c/70`, present flag `+0x11c & 0x80000000`, target index `+0x20`. (Matches `actor-entity.md`.)
- The **512.0** is the *spawn* height only — the live follow height is set by pcode each frame, not by `CAM_Init`.

---

## 2. The camera think — `CAM_UpdatePosition` @ `0x415330` (decomp 19332–19388)

Iterates the 33 client-slot records (stride `0x4c` floats = `0x130` B, base `&DAT_006d4c9c`) and for each live camera **evaluates the `CameraUpdatePosition` pcode script**:

```c
if (DAT_004ed458 == -1) DAT_004ed458 = PC_FindScriptByName("CameraUpdatePosition");  // 19347
for (slot in 33) {
  camEnt = slot[-2]; tgtEnt = slot[-3];
  if (camEnt && tgtEnt && both present) {
    if ((slot[0] & 1) == 0) {                       // normal camera:
      fVar4 = PC_EvalScriptFunction(camIdx, DAT_004ed458, slot[0], bit28, slot[-5], slot[-1]); // 19362
      slot[0]   = (float)fVar4;                     // script return → slot state
      slot[-1]  = DAT_006d4a0c;                     // script-set angle out-param
    } else {                                        // DEGENERATE camera (bit0 set):
      camEnt[0x68]=tgtEnt[0x68]; camEnt[0x6c]=tgtEnt[0x6c]; camEnt[0x70]=tgtEnt[0x70]; // copy origin
      camEnt[0x70] += 96.0;                         // z = target.z + 96          (19372)
      camEnt[0xac] = tgtEnt[0xac];                  // roll = target.roll
      camEnt[0xa8] = tgtEnt[0xa8] + 1.5707964;      // pitch = target.pitch + 90°  (19374)
      camEnt[0xa4] = tgtEnt[0xa4] - 1.5707964;      // yaw   = target.yaw - 90°    (19375)
    }
    if (EntityFromIndex(camEnt[0x20]) lost) { Sys_Log("camera lost target\n"); retarget; } // 19379
  }
}
```

**PINNED:** the per-frame camera update is a **pcode callback** (`PC_EvalScriptFunction`, decomp 19362). The follow offset/height/pitch are computed *inside that script* — **not in native code**. The only native follow is the **degenerate** branch (bit 0 of the slot state), which is the `cl_DegenerateCamera` fallback: camera placed **directly above the target (+96 Z)** looking **straight down (pitch +90°)**. This matches the empirical "lowest camera = directly above the player looking straight down" (`FIRST_PERSON_REDIF.md` §4.6).

---

## 3. Render handoff + native follow — `CL_UpdateConsolePlayerCamera` @ `0x414ff0` (decomp 19207–19319)

This is the **sole writer** of the render view globals (decomp 19312–19317), so every camera pose reaches the renderer through here.

```c
undefined4 __cdecl CL_UpdateConsolePlayerCamera(float frametime) {
  // resolve console player index DAT_004ed454 among client actors (stride 0xb0 @ DAT_005253cc)
  if (DAT_004ed454 < 0) return 0;
  camRec = DAT_004ed454*0xb0 + DAT_005253cc;          // camera client-actor record (render mirror)
  if (_DAT_006e958c == 0.0 || _DAT_006e8d0c != 0.0) goto COPY_ONLY;   // cl_ClientSideCamera off, or cl_DegenerateCamera on

  // ---- distance (camera height above player) preset ----
  if      (DAT_004ed448 == 2) dist = 256.0;           // mid
  else if (DAT_004ed448 == 3) dist = 128.0;           // lower
  else                        dist = 384.0;           // raise (mode 1) / default
  // ---- pitch preset (radians) ----
  if      (DAT_004ed444 == 1) pitch = (DAT_004ed450 +  7) * 0.017453292;   // aimup
  else if (DAT_004ed444 == 2) pitch =  DAT_004ed450       * 0.017453292;   // aimcenter
  else { pitch = dist; if (DAT_004ed444 == 3) { dist -= 64.0; pitch = (DAT_004ed450 - 10) * 0.017453292; } } // aimdown
  // ---- rate-limit pitch toward target at 90°/s ----
  rate = (pitch - DAT_004ed44c) * 1.5707964;          // 19268
  step = rate * frametime + DAT_004ed44c;             // 19269
  DAT_004ed44c = (approached) ? step : pitch;         // 19270/19276
  // ---- rate-limit camera height toward dist, min 192, max ±1200/s ----
  if (dist <= 192.0) dist = 192.0;                    // 19287
  dz = ClampInt((int)float, -0x4b0, 0x4b0);           // ±1200  (19290–19293)
  _DAT_004ed440 = dz * frametime + _DAT_004ed440;     // 19294
  _DAT_004ed440 = clamp toward dist;                  // 19296–19302
  if (playerRec+0x1c & 4) {                           // 19303
    camRec.x = player.x;  camRec.y = player.y;        // 19304–19305  (NO XY follow-offset)
    if (bVar6) camRec.z = _DAT_004ed440 + player.z;   // 19307  height above player
    camRec.pitch = DAT_004ed44c;                      // 19309
  }
COPY_ONLY:
  _DAT_006b8090 = _DAT_006b824c + camRec.x;           // view origin = cam pos + punch/shake offset
  _DAT_006b8094 = _DAT_006b820c + camRec.y;
  _DAT_006b8098 = _DAT_006b81cc + camRec.z;
  DAT_006b808c  = camRec.roll;   DAT_006b811c = camRec.pitch;   DAT_006b8088 = camRec.yaw;  // 19315–19317
}
```

**PINNED:**
- `camRec` (camera client-actor record, stride `0xb0`): `+0x00 x, +0x04 y, +0x08 z, +0x0c yaw, +0x10 pitch, +0x14 roll`.
- The native follow places the camera at the **player's XY** (no behind-offset) at height `_DAT_004ed440` above the player, with pitch `DAT_004ed44c`.
- **This native follow only runs when `cl_ClientSideCamera != 0`** (gate decomp 19245). Default `cl_ClientSideCamera = 0` (§6), so in normal play this function only does the COPY_ONLY handoff of the pcode camera's pose. **The native follow numbers below describe the debug/alt rig, not the shipping camera.**

**Native client-side follow constants (PINNED, but = debug rig):**

| quantity | value | source |
|---|---|---|
| height above player (raise / mid / lower) | **384.0 / 256.0 / 128.0** | decomp 19246–19254 |
| minimum height clamp | **192.0** | decomp 19287 |
| aimdown height reduction | **−64.0** (then min-clamped to 192) | decomp 19264 |
| pitch base `DAT_004ed450` | **0°** normal, **25°** in look mode | decomp 52484/52489 |
| pitch presets | aimup **+7°**, aimcenter **+0°**, aimdown **−10°** | decomp 19256/19259/19265 |
| pitch slew rate | **1.5707964 rad/s = 90°/s** | decomp 19268 |
| height slew clamp | **±1200 units/s** (`0x4b0`) | decomp 19290–19293 |
| XY follow offset | **0** (camera directly above player) | decomp 19304–19305 |

---

## 4. Controls — commands → usercmd buttons → presets

The seven camera commands are registered in the input-init block (decomp 51012–51046). Each `+cmd`/`-cmd` handler is a 28-byte setter that sets/clears **bit 0** of a per-player usercmd button field (gated on `DAT_006da164` = "client active"). The usercmd assembly function (decomp ~52425–52489) reads those button bits and writes the camera preset globals.

| command | key (empirical, `FIRST_PERSON_REDIF.md` §4.3) | handler | button field | preset written |
|---|---|---|---|---|
| `+raisecamera` | `PGUP` | `0x43c350` | `DAT_00528180` | `DAT_004ed448 = 1` → height 384 |
| `+midcamera` | `HOME` | `0x43c390` | `DAT_00528160` | `DAT_004ed448 = 2` → height 256 |
| `+lowercamera` | `INS` | `0x43c3d0` | `DAT_00528164` | `DAT_004ed448 = 3` → height 128 |
| `+aimup` | `PGDN` | `0x43c450` | `DAT_0052814c` | `DAT_004ed444 = 1` → pitch base+7 |
| `+aimdown` | `DEL` | `0x43c490` | `DAT_0052802c` | `DAT_004ed444 = 3` → pitch base−10, height−64 |
| `aimcenter` | `END` | `0x43c4b0` | `DAT_00527ff4` | `DAT_004ed444 = 2` → pitch base |
| `looktoggle` | `TAB` | `0x43c7c0` | `DAT_00528134` (toggle) | `DAT_004ed450 = 0` or `25` |

**PINNED** (button→preset, decomp 52425–52489):
```
DAT_00528180&1 → DAT_004ed448=1   DAT_0052814c&1 → DAT_004ed444=1
DAT_00528160&1 → DAT_004ed448=2   DAT_0052802c&1 → DAT_004ed444=3
DAT_00528164&1 → DAT_004ed448=3   DAT_00527ff4&1 → DAT_004ed444=2
(DAT_00528170|DAT_00528134)&1 ? DAT_004ed450=25 : DAT_004ed450=0
```
`looktoggle` (`0x43c7c0`) toggles `DAT_00528134` bit 0 (only when `DAT_006d9488 == 0`); the usercmd assembly then flips the base pitch between 0° and 25°. The keys themselves are **empirical** (from the install's `userdef.cfg`, cited to `FIRST_PERSON_REDIF.md`), not pinned in `tnp.exe`.

**Discrete vs continuous:** the commands set a **preset selector** (`DAT_004ed448`/`DAT_004ed444`), not an increment. The camera then **slews** to the preset (pitch 90°/s, height ≤1200/s) — so holding a key latches the preset and the camera glides to it. There is no per-tick height *step*; the "step" is the preset value (384/256/128) reached at the slew rate. (PINNED for the native rig; the pcode camera may slew differently — unpinned.)

---

## 5. Pitch / look-down angle

- **Native client-side rig (PINNED):** look-down is `DAT_004ed44c`, slewed toward `base + {+7,0,−10}°` where base = `DAT_004ed450` ∈ {0°, 25°}. These are **small angles** (≈ −10°…+32°), i.e. a near-horizontal camera — **not** the steep look-down seen in the shipping game. This is further proof the native rig ≠ shipping camera.
- **`CameraTilt` cvar (PINNED registration, pcode consumer):** `CON_AddVariable(&DAT_006bc6a0,"CameraTilt",0x41c80000,0)` default **25.0**, clamped `[0, 25.0]` (`CON_ClampVariable`, decomp 116910–116911). **No native reader** of `DAT_006bc6a0` exists — it is consumed by the pcode camera. The 25.0 default equals the native `DAT_004ed450` look-mode base, suggesting the pcode camera uses `CameraTilt` as its look-down angle. **PORT DECISION:** use `CameraTilt` (default 25°, clamp [0,25]) as the per-camera look-down pitch.
- **Per-camera:** the pcode `Camera` script can set a per-camera angle via the `cameraAngleAdjust` / `cameraAngleAdjust2` prims (§7).

---

## 6. Cvars (all `CON_AddVariable`, default = 3rd arg)

| cvar | record | default | native reader? | role |
|---|---|---|---|---|
| `cl_ClientSideCamera` | `DAT_006e9580` (val `_DAT_006e958c`) | **0** | yes (gate 19245) | enable the **native** follow rig (debug/alt). Off by default → pcode camera used. |
| `cl_DegenerateCamera` | `DAT_006e8d00` (val `_DAT_006e8d0c`) | **0** | yes (gate 19245) | force the directly-above +96 / pitch+90 fallback (§2). |
| `cl_RemoteCameraTarget` | `DAT_006e8dc0` | **0** | none found | remote/obs target selection (pcode). |
| `sv_cameraLerp` | `DAT_006c1a40` | **1.0** (`0x3f800000`) | none (callback `FUN_00478310`) | camera interpolation factor, pcode-consumed. |
| `CameraTilt` | `DAT_006bc6a0` | **25.0** (`0x41c80000`), clamp [0,25] | none | look-down angle, pcode-consumed. |

Registration lines: `cl_*` at decomp 21398–21401; `sv_cameraLerp` 109071; `CameraTilt` 116910.

---

## 7. pcode ↔ native camera bridge prims (PINNED)

These are the only native entry points the pcode camera uses; they pin the camera record layout and the angle ranges.

| prim | addr | behaviour |
|---|---|---|
| `cameraTarget(cam,tgt)` | `0x45a240` | find client slot whose camera entity == `cam`; set its target to `tgt`, copy target origin→camera origin, set camera `+0x11c |= 0x8000000`. Slot record stride `0x4c` floats @ `DAT_006d4c00`: `[0x24]`=cam entity idx, `[0x25]`=cam entity ptr, `[8]`=target idx. |
| `getPlayersCamera(p)` | `0x45b280` | return the camera entity index for a player (reads slot `+0x94` camera ptr). |
| `getCameras()` | `0x45b2f0` | enumerate all live camera entities (33 slots). |
| `cameraAngleAdjust(a)` | `0x46ce90` | wrap angle to **[−90°, 270°)** (`[−π/2, 3π/2)`) — the **pitch** range. |
| `cameraAngleAdjust2(a)` | `0x46cf20` | wrap angle to **[−180°, 180°)** — the **yaw** range. |

The pitch-wrap range `[−90°, 270°)` is the only native evidence of the camera's allowed pitch envelope.

---

## 8. Z-clamp — `CameraSpotBoxMaxZ` (PINNED as map data; clamp application = pcode)

`CameraSpotBoxMaxZ` is **not a string in `tnp.exe`** (absent from `strings.txt`) and has **no native reader**. It is a **map actor class** (`"actortype" "CameraSpotBoxMaxZ"`) defined in the map source, e.g. `DEMO1.RA1:18562–18608`:
```
{ "name" "CAMERABOX01"  "minX" "4030.67" "minY" "512.84" "minZ" "-320"
  "maxX" "4414.67" "maxY" "831.667" "maxZ" "64"  "origin" "4222.67 672.253 64"
  "classname" "actor"  "actortype" "CameraSpotBoxMaxZ" }
```
Each is an **axis-aligned box** (min/max XYZ) + origin. The name and the per-region placement (COMPANY.VBM carries `BOX16`, `BOX62`, `BOX70`, `MAXZ_CAMERA`, plus a `cameraspotbox` `CO_HELICAM` — `FIRST_PERSON_REDIF.md` §4.5) indicate: **when the player/camera is inside a box's XY footprint, the camera Z is clamped to that box's `maxZ`** — a per-region ceiling that keeps the follow camera below low ceilings / frames the player in a room.

**PINNED:** the box data (AABB + origin) and that it is map-driven. **NOT pinned:** the clamp arithmetic — it is applied by the pcode camera (which queries these actors by type and bounds its Z), not by native code. **PORT DECISION:** clamp camera world Z to `min(cameraZ, box.maxZ)` for the `CameraSpotBoxMaxZ` box whose XY contains the camera; if none, no clamp.

---

## 9. Pose formula

**Native client-side rig (PINNED, debug rig — directly above, no behind-offset):**
```
yaw   = player.yaw                       (copied unchanged, decomp 19317)
pitch = slew(base + {+7,0,−10}°, 90°/s)  base ∈ {0°,25°}
pos   = ( player.x, player.y, player.z + H )     H = slew({384,256,128}, min 192, ≤1200/s)
```
**Shipping pcode camera (NOT recoverable from `tnp.exe`):** the behind-player offset along the view heading and the look-down pitch are computed in `CameraUpdatePosition`. The only native constants that constrain it are: spawn height **+512** (`CAM_Init`), the `player+0x98 = 384.0` distance field, the `CameraTilt` default **25°** (clamp [0,25]), the `sv_cameraLerp` default **1.0**, the pitch-wrap envelope **[−90°, 270°)**, and the per-region `CameraSpotBoxMaxZ` Z ceiling.

**Proposed pose (PORT DECISION — to be replaced by pcode-derived values once recovered):**
```
heading = player.yaw
camPos  = playerOrigin − headingVec·(D·cos Tilt) + (0,0, D·sin Tilt + eyeHeight)
          with D ≈ 384 (raise) / 256 (mid) / 192 (lower), Tilt ≈ CameraTilt (25°)
camYaw  = player.yaw
camPitch= −Tilt
clamp camPos.z to CameraSpotBoxMaxZ.maxZ over the camera XY
```
This reproduces "above and behind, looking down at the player" but the **exact `D` and `Tilt` are proposals, not pinned** — the native rig's 384/256/128 are heights of a directly-above camera, not behind-distances.

---

## 10. What the port must implement to reproduce the framing

1. **A camera actor entity** spawned above the player (native: +512 Z, `CAM_Init`), with a per-client-slot record holding camera entity pointer (`player+0x94`), target index (`player+0x20`), and a distance field (`player+0x98 = 384.0`).
2. **A per-frame camera think** that computes the camera world pose from the player origin + heading. **Either** port the pcode `Camera`/`CameraUpdatePosition` scripts (faithful) **or** implement a native follow using the §9 proposed formula (approximation — label as PORT DECISION).
3. **The control surface:** bind `+raisecamera`/`+midcamera`/`+lowercamera`/`+aimup`/`+aimdown`/`aimcenter`/`looktoggle` to usercmd button bits; map them to a **height preset** {384,256,128, min 192} and a **pitch preset** {base+7, base, base−10} with base ∈ {0°,25°} (looktoggle).
4. **Slew limits:** pitch 90°/s, height ≤1200/s (native values; pcode may differ).
5. **Look-down angle** from `CameraTilt` (default 25°, clamp [0,25]).
6. **Per-region Z clamp:** load `CameraSpotBoxMaxZ` AABB actors from the map; clamp camera Z to the containing box's `maxZ`.
7. **Render handoff:** write the camera pose into the view globals (yaw/pitch/roll + origin) exactly as `CL_UpdateConsolePlayerCamera` does (decomp 19312–19317), including the additive punch/shake offsets `_DAT_006b824c/820c/81cc`.
8. **Angle envelopes:** clamp camera pitch to `[−90°, 270°)` and yaw to `[−180°, 180°)` (the `cameraAngleAdjust`/`2` ranges).
9. **Wide FOV:** the reference fits a whole room from a modest height — far wider than the port's fixed 90° vertical (`FIRST_PERSON_REDIF.md` §8.2). FOV is a separate open item, not pinned here.

---

## 11. Open questions

1. **The behind-player follow offset and look-down pitch of the shipping camera are not in `tnp.exe`.** They are in the pcode `Camera`/`CameraUpdatePosition` scripts. **Settled by:** decompiling `DEFAULT.RPC`/`scripts.rpc` (RCC bytecode) and reading the `CameraUpdatePosition` routine — it will contain the actual distance-behind, height, and pitch constants and the `CameraSpotBoxMaxZ` clamp logic. This is the single biggest gap.
2. **`CameraTilt` / `sv_cameraLerp` consumers are pcode, not native** — their exact use (is `CameraTilt` the pitch, or a tilt applied to the offset vector?) is unpinned until the pcode is read.
3. **`CameraSpotBoxMaxZ` clamp arithmetic** (maxZ vs origin Z, XY containment test, multiple overlapping boxes) is pcode-side; only the box data is pinned.
4. **`DAT_004ed450` base pitch = 25° in look mode** equals `CameraTilt` default — is the native rig reading `CameraTilt` indirectly, or is 25 a coincidence? The literal `0x19` is hardcoded (decomp 52489), not read from the cvar.
5. **`DAT_00528170`** (the second flag in the base-pitch test, decomp 52482) is unidentified (a `+look`/`+6DOF` toggle?); it also flips base pitch to 25°.
6. **FOV** for the follow camera is not in this subsystem and is not pinned.
7. **`cl_RemoteCameraTarget`** semantics (observer/death-cam target selection) unpinned — no native reader found.

---

## 12. Confidence summary

| claim | grade | basis |
|---|---|---|
| Camera is a pcode actor spawned +512 above player; think = `CameraUpdatePosition` pcode | **PINNED (V)** | `CAM_Init`/`CAM_UpdatePosition` strings + bodies |
| 7 camera commands → button bits → presets {height 384/256/128}, {pitch +7/0/−10}, base {0/25} | **PINNED** | handlers 0x43c330–0x43c7c0 + usercmd assembly 52425–52489 |
| Native client-side follow (height presets, min 192, 90°/s pitch, ±1200/s height, zero XY offset) | **PINNED** (debug rig, `cl_ClientSideCamera` off by default) | `CL_UpdateConsolePlayerCamera` 19245–19309 |
| Degenerate camera = +96 Z, pitch +90° | **PINNED** | `CAM_UpdatePosition` 19372–19374 |
| `CameraTilt`=25 clamp[0,25], `sv_cameraLerp`=1, `cl_*`=0 defaults | **PINNED** | `CON_AddVariable` sites |
| `CameraSpotBoxMaxZ` = per-region AABB Z ceiling, map-driven, pcode-applied | **PINNED** (data) / unpinned (clamp math) | `DEMO1.RA1:18562–18608`; no native reader |
| Behind-player offset + look-down of the **shipping** camera | **NOT RECOVERABLE** from `tnp.exe` | lives in pcode `CameraUpdatePosition` |
| Proposed behind-follow pose formula (§9) | **PORT DECISION** | derived, not pinned |
