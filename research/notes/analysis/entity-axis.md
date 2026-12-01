# Entity angle-axis assignment — `+0xa4` / `+0xa8` / `+0xac`

Settles the open item in `docs/PHASE2-FINDINGS.md §7` ("Entity `+0xa4/a8/ac` axis dispute").

Ground truth: `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` (read-only snapshot). Line numbers below
refer to that file. No Ghidra mutation, no `retrokit`, no `git`.

---

## 0. Ruling

| Offset | Axis | Confidence |
|---|---|---|
| `+0xa4` | **yaw** (azimuth, heading in the XY plane) | `V` |
| `+0xa8` | **pitch** (elevation) | `V` |
| `+0xac` | **roll** (bank) | `V` |

The runtime angle triple is `{yaw, pitch, roll}` — **not** the Quake/Hexen2 `vec3_t angles = {pitch, yaw, roll}`
order. The engine reordered the first two axes; the binary decides, and it says `{yaw, pitch, roll}`.

`actor-entity.md §3` was **correct**. `netcode.md §6.2 / §6.3 / §6.4` was **wrong**: it swapped yaw and roll
(it claimed `+0xa4 = roll`, `+0xac = yaw`, and correspondingly labelled delta mask `0x20 = yaw`, `0x80 = roll`).
The offset↔mask↔baseline-index wiring in `netcode.md` is correct; only the two axis *names* are transposed.

**The trace format can now include orientation.** The harness no longer needs to omit roll/pitch/yaw.

---

## 1. Writer offset ↔ delta-mask pairing (`SV_WriteEntityDelta` @ `0x47abb0`)

The writer compares each angle field against the per-client baseline `pfVar12[]` and OR-s a distinct mask bit.
The pairing is read directly off the source, not inferred:

| actor offset | baseline idx | delta mask | decomp lines |
|---|---|---|---|
| `+0xac` | `pfVar12[5]` | `0x00000020` | 111187–111200 |
| `+0xa8` | `pfVar12[4]` | `0x00000040` | 111202–111215 |
| `+0xa4` | `pfVar12[3]` | `0x00000080` | 111217–111232 |

```c
if (*(float *)(uVar11 + 0xac) != pfVar12[5]) { uVar18 = uVar17 | 0x20; ... MSG_WA/WA16(...); }  // +0xac ↔ 0x20
if (*(float *)(uVar11 + 0xa8) != pfVar12[4]) { uVar17 = uVar18 | 0x40; ... MSG_WA/WA16(...); }  // +0xa8 ↔ 0x40
if (*(float *)(uVar11 + 0xa4) != pfVar12[3]) { uVar18 = uVar17 | 0x80; ... MSG_WA/WA16(...); }  // +0xa4 ↔ 0x80
```

Cross-checks:
* **Wire order == mask order.** The writer emits the three angles in ascending mask order `0x20, 0x40, 0x80`
  (offsets `+0xac, +0xa8, +0xa4`).
* **Reader mirrors it exactly.** `CL_ReadEntityDelta` @ `0x41b8d0` (lines 25079–25118) consumes `0x20 → pfVar9[5]`,
  `0x40 → pfVar9[4]`, `0x80 → pfVar9[3]` — the same baseline indices, hence the same offsets.
* All three are `MSG_WA` (1-byte angle) or `MSG_WA16` (2-byte) when the polyobj flag `+0x11c & 0x8000` is set;
  the writer sets the `0x80000000` precision flag for all three together. This is the "delta writer reads all
  three as floats" fact — it does not by itself name the axes, which is why the consumer below is required.

The writer alone fixes the *pairing* (`+0xa4↔0x80`, `+0xa8↔0x40`, `+0xac↔0x20`) but not the *semantic axis* of
each mask bit. That needs an axis-unambiguous consumer.

---

## 2. Decisive consumer — `PC_Prim_thrustPitch` @ `0x46cdd0`

A registered pcode prim (`PC_RegisterPrim("thrustPitch", …)`, tier-2 binding). It converts the entity's stored
angles into a thrust direction written to the velocity triple `+0x74/+0x78/+0x7c` (decomp lines 99186–99192):

```c
fVar3 = cos(entity + 0xa4);
fVar4 = sin(entity + 0xa4);
fVar5 = cos(entity + 0xa8);
fVar6 = sin(entity + 0xa8);
entity[0x74] /* vx */ = thrust * fVar3 * fVar5;   // thrust · cos(+0xa4) · cos(+0xa8)
entity[0x7c] /* vz */ = fVar6 * thrust;           // thrust · sin(+0xa8)
entity[0x78] /* vy */ = thrust * fVar4 * fVar5;   // thrust · sin(+0xa4) · cos(+0xa8)
```

i.e. the forward unit vector is

```
v = ( cos(+0xa4)·cos(+0xa8),  sin(+0xa4)·cos(+0xa8),  sin(+0xa8) )
```

This is the canonical spherical→Cartesian direction `(cos(az)cos(el), sin(az)cos(el), sin(el))`, and it is a
proper unit vector (`|v|² = cos²(el)(cos²(az)+sin²(az)) + sin²(el) = 1`), so the reading is forced:

* The angle whose **sine is the vertical (z) component** is the elevation ⇒ **`+0xa8 = pitch`** (agrees with both
  notes).
* The angle whose **cos/sin split the two horizontal (x,y) axes** is the azimuth ⇒ **`+0xa4 = yaw`**.
* `+0xac` is **not read at all** — consistent with roll, which does not enter a thrust direction.

There is no alternative assignment that yields a valid heading vector: if `+0xa8` were yaw, the vertical
component would depend on heading (`vz = sin(yaw)`), which is nonsensical; if `+0xa4` were pitch, the y
component would depend on pitch instead of heading. The ruling is robust to axis handedness: yaw is the
horizontal-plane angle and pitch is the vertical angle regardless of x/y convention.

---

## 3. Corroborating consumers

* **`PC_Prim_setVertical` @ `0x46cd40`** (line 99142) and **`PC_Prim_alignActorSpriteToFloor` @ `0x469440`**
  (line 96247) both call `FUN_0043e930(&dir, entity + 0xa8, entity + 0xac)` — they convert a plane/up normal
  into **two** angles and write **only `+0xa8` and `+0xac`, never `+0xa4`**. Aligning an object to a floor /
  vertical sets its elevation and bank while **preserving its heading** — exactly what you expect if
  `+0xa8 = pitch`, `+0xac = roll`, and `+0xa4 = yaw` is deliberately left alone. Under `netcode.md`'s swapped
  reading these functions would rewrite yaw to align to a floor, which is incoherent.
* **`FUN_0043e930` @ `0x43e930`** (lines 54038–54064) is a direction-vector→two-angles routine (an `acos`-based
  elevation + bank pair), i.e. the inverse of the pitch/roll half of §2. It has exactly these two callers.
* **First-person suppression of `+0xa4`.** The writer gates mask `0x80` (`+0xa4`) on the owning client
  (lines 111217–111219, `bVar9` = "entity is the client's own actor"), and the reader (lines 25097–25110) may
  discard the `0x80` angle and instead store it into the per-player view slot `(&DAT_006d4c40)[player*0x4c]`.
  That is the player's own **view heading** being applied to the camera rather than to the (invisible) own-body
  model — behaviour that fits `+0xa4 = yaw`. `netcode.md §6.4` described this same slot as "first-person roll";
  it is first-person **yaw**.

---

## 4. Corrections to make

* **`netcode.md §6.2`** baseline table: `idx 3 → +0xa4` is **yaw** (not roll); `idx 5 → +0xac` is **roll**
  (not yaw). `idx 4 → +0xa8 = pitch` is correct.
* **`netcode.md §6.3`** mask table: `0x20 = roll`, `0x40 = pitch`, `0x80 = yaw` (the yaw/roll labels on
  `0x20`/`0x80` are transposed). The offset↔mask wiring is unchanged.
* **`netcode.md §6.4`**: the "`0x80` (roll)" asymmetry is the **yaw** field (first-person view heading), not roll.
* **`actor-entity.md §3`**: already correct (`+0xa4 = yaw`, `+0xa8 = pitch`, `+0xac = roll`); the `+0xac`
  "(probable)" hedge can be dropped to `V` on the strength of §2.
* **`docs/PHASE2-FINDINGS.md §7`**: item can be closed.

## 5. `engine-types.h`

No update applied. `research/notes/types/engine-types.h` contains **no runtime-entity struct** carrying
`+0xa4/+0xa8/+0xac` — its `actor_t` is the 28-byte VBM arena record and `polyentity_t` is the 236-byte
on-disk polyentity (fields unresolved); neither is the 444-byte runtime entity. The runtime angle fields live
only in `actor-entity.md §3`, which is outside the write scope of this task. Adding a struct here would be an
unbacked layout change, so it is deliberately not done.
