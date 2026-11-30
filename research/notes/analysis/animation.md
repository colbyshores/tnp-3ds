# Subsystem 6 — Sprite Animation (`.SEQ` / `.SFD`)

Phase 2, subsystem 6. Evidence base: read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/tnp_decompiled.c`
(+ `functions.csv`, `calls.txt`, `strings.txt`), raw bytes of `research/bin/tnp_z_extract/tnp.exe`
(SHA-256 `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b`), and the shipped retail assets
`unpacked/TNP/ANIMS.SEQ` + 650 `*.SFD` files. Cross-references: `analysis/actor-entity.md` (entity array,
`+0x11c` flags, 512-slot pool), `analysis/renderer.md` + `verification/renderer-audit.md` (draw path — not
re-derived here), `analysis/scripting.md` (pcode prims, `PC_Interpret`), `analysis/resource-layer.md`
(`RES_GetData` / `RES_FindResource` / `MM_Malloc` tags), `formats/seq.md`, `formats/sfd.md`,
`types/sprite-seq.md`.

Names in `names/animation.csv` are **proposals only** and are not applied to the Ghidra program.

> **Knowledge-base check (mandatory step).** Queried the shared vault over the live Obsidian MCP
> (`search_notes` for "Take No Prisoners SEQ animation" and the project slug): **no Project Midas notes
> exist** in the vault, and nothing under `10-projects/`, `30-architecture/patterns/` or `50-tooling/`
> covers `.SEQ`/`.SFD` or sprite-animation drivers in any other project. Nothing reusable to adapt, so all
> findings here are derived from the binary and assets. (Cognee was not queried; the Obsidian path returned
> an authoritative empty result for this project slug.)

> **Asset discrepancy.** The task brief referred to demo `Anims.seq` / `.SFD` samples.
> `research/bin/tnp_demo_extract/` contains only `tnp.exe` and `DEMO-README.txt` — no `.SEQ` or `.SFD`
> assets exist there. Every byte-level claim below was validated against the **retail**
> `unpacked/TNP/ANIMS.SEQ` (123,444 B) and the retail `unpacked/TNP/**/*.SFD` set. The retail executable
> is also the code base used throughout, so code and data are the same build.

---

## 0. Headline results

1. **`.SEQ` is a self-contained, fully validated container.** Header (version at `+0x04` must equal 4) plus
   four tables — sound names, `.SFD` names, animation names, frame records — whose offsets/counts are stored
   in the header and whose arithmetic closes **exactly** through end-of-file (§2). No padding, no slack.
2. **The frame record is 24 bytes and every field is pinned by code**, not inference: `{int32 sfdNameIndex;
   int32 sfdFrameIndex; int32 soundIndex; int32 nextFrame; float duration; uint16 flags; int16 sprtype}`
   (§4). `sfdNameIndex == -1` means `default.sfd`; `soundIndex == -1` means silent; `nextFrame == -1` ends
   the chain.
3. **Animations are singly-linked frame chains, not ranges.** The 999 animation chains **partition** all
   3922 frames exactly: every frame is reachable from exactly one animation start (zero orphans, zero
   sharing, verified by full traversal). 793 chains terminate (`next < 1`), 206 loop, 3 self-loop at their
   start frame (including the `-NIL-` placeholder at frame 0).
4. **Timing is absolute-deadline, per-frame, and jittered.** `SEQ_SetState` schedules
   `deadline = duration(startFrame) * entity.speed + now + rand()/32767 * 0.127` (**sign corrected by the audit**); the driver accumulates
   `deadline += speed * duration(frame)` per frame and catches up across multiple frames in one tick (§6).
   There is **no frame interpolation** — the renderer receives exactly one frame record.
5. **Frame events are entity messages, not direct audio calls.** On expiry the driver enqueues
   `type 1` (sound) and/or `type sprtype` (script event) into the entity's message pool; the entity's script
   is then run by `PC_Interpret` with the message fields copied into pcode global registers (§7). The
   `.SEQ` sound-table index **is** the audio subsystem's sound-id space (§8).
6. **The four `SEQ_Set*` / `SEQ_PlaySounds` polyobj checks are diagnostics only — they do not return.**
   This corrects the established-context claim that `SEQ_SetNextState` rejects polyobjs (§11).
7. **There are two independent frame cursors.** The authoritative one lives on the entity
   (`+0x08`/`+0x0c`, driven by `FUN_00475c70` from the entity tick). The renderer draws from a *separate*
   176-byte render-object array whose own model handle (`+0x24`) is advanced by `FUN_00475e60` during client
   movement, with its own timer and **no event firing** (§9).
8. **`FUN_00439c00` is `DR_PtrFromAnimIndex`** (engine assert string), which contradicts the earlier
   `RES_FindTraced` guess in `names/renderer.csv` — flagged for the coordinator (§15).

---

## 1. Modules and globals

| Global | Content | Evidence |
|---|---|---|
| `DAT_006c9cc0` | pointer to the locked `anims.seq` blob (header + all tables in place) | `FUN_0046fff0("anims.seq")` → `RES_GetData` in `FUN_004754d0` |
| `DAT_0068e58c` | frame table = `blob + header.frameOffset` (**no copy**, fixed up in place) | `DAT_0068e58c = *(int*)(DAT_006c9cc0+0x2c) + DAT_006c9cc0` |
| `DAT_0068e590` | `animHdr` index table, `MM_Malloc(animCount*8, "animHdr")` = `{char* name; int32 startFrame}` | alloc tag string |
| `DAT_0068e594` | `soundHdr` index table, `MM_Malloc(soundCount*8, "soundHdr")` = `{char* name; byte p0,p1,p2}` | alloc tag string |
| (temp) | `sfdHdr`, `MM_Malloc(sfdCount*8, "sfdHdr")` — resolved resource ids, **freed** at end of load | `MM_Malloc(...,"sfdHdr")`, `MM_Free(puVar6)` |
| `DAT_0068e588` | `sfdPrecache`, `MM_Malloc(frameCount, "sfdPrecache")` — one byte per frame, "model already resolved" marks | alloc tag string, `SEQ_ModelFromHandle`, `FUN_004757a0` |
| `DAT_00517fd0` | 15-entry `sprtype` → message-type remap table | loader fixup; dumped from the binary (§7) |
| `DAT_006bc64c` | global clock in seconds (`+= DAT_006bc684` once per frame) | `DAT_006bc64c = DAT_006bc64c + DAT_006bc684` |
| `DAT_0052b5d8` | entity message pool, 24 B/record, slots 1…0x1FF | `FUN_00459ba0` |

The four `MM_Malloc` tag strings (`animHdr`, `soundHdr`, `sfdHdr`, `sfdPrecache`) are the engine's own names
for these tables and are the basis for the global names above.

---

## 2. `.SEQ` container format (V — arithmetic closes exactly)

Retail `unpacked/TNP/ANIMS.SEQ`, 123,444 bytes.

### 2.1 Header

All offsets are **file-relative** and are also used as blob-relative offsets at runtime (the file is mapped
whole).

| Offset | Field | Retail value |
|---|---|---|
| `+0x00` | magic, ASCII `".seq"` | `.seq` |
| `+0x04` | **version**, must be 4 | 4 |
| `+0x08` | sound table offset | 52 |
| `+0x0c` | sound count | 397 |
| `+0x14` | `.SFD` table offset | 4212 |
| `+0x18` | `.SFD` count | 464 |
| `+0x20` | animation table offset | 101676 |
| `+0x24` | animation count | 999 |
| `+0x2c` | frame table offset | 7548 |
| `+0x30` | frame count | 3922 |

Version mismatch logs `"MisMatched Sequence file versions! (%d != %d)\n"` and (in the retail build)
**continues** — the load is not aborted.

**Corrected by `verification/animation-audit.md`: the header DOES store the table sizes**, at `+0x10` / `+0x1c` / `+0x28` (retail `4160` / `3336` / `21768`, which equal the spans). The earlier `formats/seq.md` "size" fields were right all along; this draft's retraction was the error. The demo build confirms it — its `sndSize=1523` is the name-only pool, not evidence of an offset difference.

### 2.2 Table entry layouts (variable length, packed)

| Table | Entry | Verified |
|---|---|---|
| sound | `char name[]; uint8 NUL; uint8 p0; uint8 p1; uint8 p2` (name has **no** extension; loader builds `sounds\<name>.wav`) | walk of 397 entries ends at 4212 = `.SFD` offset ✓ |
| `.SFD` | `char name[]; uint8 NUL` only (loader builds `sprites\<name>.sfd`) | walk of 464 entries ends at 7548 = frame offset ✓ (delta 0) |
| frame | 24-byte fixed records, `count × 24` | 7548 + 3922·24 = 101676 = animation offset ✓ |
| animation | `char name[]; uint8 NUL; int32 startFrame` (**no alignment padding** — entries are not 4-byte aligned) | walk of 999 entries ends at 123444 = EOF ✓ |

Sound parameter bytes `p0..p2` are passed straight to `SND_Register(index, resid, p0, p1, p2, name)`; their
audio meaning belongs to the audio subsystem.

**Correction to `formats/seq.md`:** the sound table's byte span is the full entry (name + NUL + 3 parameter
bytes), not names-only; and the `.SFD` table is names-only (no trailing field), which is why the earlier
"names-only vs full-span" question resolves differently per table.

### 2.3 Cross-validation against real `.SFD` files

- All 464 `.SFD` names resolve to files on disk; 461 of them are referenced by at least one frame record.
- 3921 of 3922 frame records carry a non-default `sfdNameIndex`; the single `-1` record is frame 0
  (`-NIL-`), which the loader maps to `default.sfd`.
- Every `(sfdNameIndex, sfdFrameIndex)` pair is in range for the corresponding `.SFD` file's frame-count
  header, and all 461 referenced `.SFD` files tile exactly (frame count × offsets consistent with file size)
  after VPK RLE decompression. **Zero out-of-range frame references.**

---

## 3. Load-time fixups (`FUN_004754d0`, 709 B, 1 caller)

Order of operations, all verified in the decompiled loader:

1. Lock `anims.seq`, `RES_GetData`, check version == 4.
2. Point `DAT_0068e58c` at the in-blob frame table; build `animHdr`, `soundHdr`, `sfdHdr`, `sfdPrecache`.
3. **Sound pass:** for each sound entry, build `sounds\<name>.wav`, `RES_FindResource`, then
   `SND_Register(i, resid, p0, p1, p2, name)`. This is what makes the `.SEQ` sound index the audio sound id.
4. **`.SFD` pass:** for each name, `RES_FindResource("sprites\<name>.sfd")` → store resid in `sfdHdr`.
5. **Animation pass:** `animHdr[i] = {name, int32 startFrame}` read from the blob.
6. **Frame fixup pass** (in place, over all `frameCount` records):
   - `+0x00`: if `< 0` → `RES_FindResource("default.sfd")`, else replace the `.SFD` **name index** with the
     resolved **resource id** from `sfdHdr`. After this point `+0x00` is a resource id, not a name index.
   - `+0x16` `sprtype`: if `< 0xf` → replace with `DAT_00517fd0[sprtype]`; else → `0`.
7. `MM_Free(sfdHdr)`; zero `sfdPrecache`.

Consequence for a reimplementation: the on-disk frame record's `+0x00` and `+0x16` are **authored indices**
that the loader rewrites into runtime handles. A port must either reproduce the fixup or keep the two spaces
separate.

---

## 4. Frame record — code-pinned layout (V)

Base `DAT_0068e58c`, stride `0x18`.

| Off | Field | Accessor / consumer |
|---|---|---|
| `+0x00` | `int32` — on disk: index into the `.SFD` name table (`-1` → `default.sfd`); after load: **resource id** | `RES_GetData(*(int*)(base+0))` in `SEQ_ModelFromHandle`; loader fixup |
| `+0x04` | `int32` — frame index **within that `.SFD`** | 4th arg of `DR_PtrFromAnimIndex` |
| `+0x08` | `int32` — sound index into the `.SEQ` sound table, `-1` = silent | `SEQ_PlaySounds`, `FUN_00475c70` |
| `+0x0c` | `int32` — next frame in the chain, `-1` = end | `SEQ_NextFrame`, `SEQ_PlaySounds`, `FUN_00475c70` |
| `+0x10` | `float32` — duration in seconds, `0` = "do not advance" | `SEQ_FrameDuration`, both drivers |
| `+0x14` | `uint16` — frame flags (bits 0…5 consumed, bit 6 dead) | `FUN_00475c70` |
| `+0x16` | `int16` — `sprtype` event enum (0…14 authored, remapped at load) | `FUN_00475c70` |

`FUN_00475820(frame, &resid, &sfdFrameIndex)` (10 callers) is the accessor pair for `+0x00/+0x04`.

### 4.1 Frame flag bits (`+0x14`)

`FUN_00475c70` is the **only** consumer. It applies the new frame's bits to the entity flag word `+0x11c`
after moving to that frame:

| Bit | Effect on `entity+0x11c` | Retail frames |
|---|---|---|
| `0x01` | set `0x200` | 0 (never set) |
| `0x02` | set `0x400000` | 470 |
| `0x04` | set `0x200` | 116 |
| `0x08` | clear `0x200` | not restated by the audit — treat as open |
| `0x10` | clear `0x400000` | 416 |
| `0x20` | clear `0x200` | 0 (never set) |
| `0x40` | **no consumer — dead in the retail engine** | 1015 |

**The counts below are exact-value counts of the frame `flags` field, not bit-set populations** — the draft counted bit sets and got every row wrong except `0x40`, which it also undercounted.

Bits `0x01`/`0x04` are redundant (both set `0x200`) as are `0x08`/`0x20` (both clear `0x200`), which suggests
the bit layout predates a consolidation. **Census corrected by the audit: these are exact-value counts, not bit-set counts.** Bit `0x40` is set on **1015** frames (**25.9 %**, not 839/21 %) and is read into a local but
never tested; the most likely explanation is authoring/editor metadata. **Open question** (§14).

---

## 5. `.SFD` binding and the renderer hand-off

`SEQ_ModelFromHandle(handle)` (12 callers) is the single bridge from an animation frame to drawable pixels:

```c
blob = RES_GetData(frame[handle].resid);                 // .SFD resource
rec  = DR_PtrFromAnimIndex("seq_man.c", 0xb1, blob, frame[handle].sfdFrameIndex);
```

`FUN_00439c00` = `DR_PtrFromAnimIndex(file, line, blob, index)` (17 callers):

```c
if (blob == NULL) log("DR_PtrFromAnimIndex:  anim == NULL from %s(%i)\n", file, line);
if (*blob <= index) { error("Invalid anim index: %d\n from %s(%i)\n", ...); index = 0; }
return blob + blob[index + 1];                            // blob[0] = frame count, blob[1..] = offsets
```

So an `.SFD` blob is `{int32 frameCount; int32 frameOffset[frameCount]; <frame data>}` and the returned
pointer is the frame record. `VP_RenderActor` then consumes it as exactly four shorts plus a pixel base:

```c
_DAT_006b7360 = (short *)SEQ_ModelFromHandle(renderObj[9]);   // renderObj+0x24 = model handle
_DAT_006b7368 = *rec;            // width
_DAT_006b736c = rec[1];          // height
_DAT_006b7370 = rec[2];          // originX
DAT_006b7374  = rec[3];          // originY
DAT_006b61dc  = rec + 4;         // pixel data (record + 8)
SetupRenderSprite(); VP_RenderSpriteQuad(0);
```

This independently confirms the cropped-8-bit-sprite-plus-anchor reading of `.SFD` in `formats/sfd.md`
(width, height, originX, originY, then indexed pixels) and confirms `SPRCLIP.POC`'s
`spritedef_t { short width, height, originX, originY; }`. It also confirms what the renderer receives per
frame: **width, height, originX, originY, pixel pointer** — no texture handle, no per-frame render flags, no
second frame for blending. Render flags come from the render object (`+0x28`), not from the frame.

`SEQ_ModelFromHandle` additionally maintains `sfdPrecache[]`: when a cvar (`DAT_006e8b44`) is set, it marks
every frame that shares the just-resolved resource id, and `FUN_004757a0` clears the array. This is a
precache/"touched this frame" bookkeeping pass, not part of the draw path.

Other consumers of `SEQ_ModelFromHandle` / `DR_PtrFromAnimIndex` are the sprite sort pass
(`FUN_00493560`), the effect dispatcher (`FUN_004878f0`, `FUN_0048b820`), and the status-bar/PDD code, which
indexes `.SEQ` frames directly (e.g. the `TranslateWeaponToPDDAnim` / `TranslateEnemyToPDDAnim` paths).

---

## 6. Animation state machine and timing

### 6.1 Entity fields

| Field | Meaning |
|---|---|
| `entity+0x00` | previous state (saved by `SEQ_SetState`/`SEQ_SetNextState`/`SEQ_SetStateAtEquivFrame`) |
| `entity+0x04` | current **state** = animation index into `animHdr` |
| `entity+0x08` | current **frame** index into the frame table — **but this field is the class-keyed union already settled in `actor-entity.md`: polyobj index vs frame index, gated by polyobj flag `0x8000`.** The audit flagged this draft for dropping that qualifier. |
| `entity+0x0c` | `float` absolute deadline (seconds); `-1.0` = stopped |
| `entity+0x11c` | flag word (bit 31 in use, bit 15 polyobj, bits `0x200`/`0x400000` frame-driven) |
| `entity+0x130` | actor kind; the tick only advances animation when `< 5` |
| `entity+0x174` | `float` animation speed scale (multiplies every duration) |
| `entity+0x60` | script/object index (must be non-zero for messages to be queued) |
| `entity+0x1ac` / `+0x1ae` | message queue head / tail (int16 pool indices) |

### 6.2 State setters

| Function | Prim | Behaviour |
|---|---|---|
| `SEQ_SetState` | `forceAnim` | unconditional restart: saves prev state, `state = s`, `frame = animHdr[s].startFrame`, `deadline = duration(start)*speed + now + rand()·0.127`. Runs **even if** `s == state`. |
| `SEQ_SetNextState` | `setAnim` | same, but only when `s != state` (the `if (param_2 != piVar1[1])` guard wraps the whole body). |
| `SEQ_SetStateAtEquivFrame` | `setAnimMatch` | phase-preserving switch: computes `offset = frame - startFrame(oldState)`, then walks `next` exactly `offset` steps from `startFrame(newState)` (wrapping to the start if the new chain is shorter). Does **not** touch the deadline. |
| `SEQ_PlaySounds` | `playSoundsOnSeq` | walks the new state's chain from its start frame and enqueues a type-1 message for the **first** sound-bearing frame only, then returns. |

Jitter: `rand()` (`FUN_004aed40`, MSVC CRT `rand`, `rand() / 32767`) scaled by `0.127`, i.e. a random
**positive** offset in `[0, 0.127)` s applied at state start so a crowd of identical actors does not step in
lockstep. **Sign corrected by the audit:** the disassembly is `0x475983 fadds` → `0x47598b fmull [0x4e4e20]`
(`-0.127`) → `0x475991 fsubp`, and `fsubp` computes `st1 − st0` (verified by executing `DE E9`), so subtracting
a negative adds a positive. The CSV's double-negative formula contradicted the prose and was the source of
the error.

### 6.3 The driver — `FUN_00475c70` (492 B, 1 caller)

Called from the entity tick (`FUN_00402b80`, which iterates the 512-slot array) for every in-use,
non-polyobj, `+0x130 < 5` entity, **after** that entity's message queue has been run.

```
if (!(flags & IN_USE) || !(deadline > 0) || !(deadline <= now)) return;
loop {
    f = frame[entity.frame];
    if (f.sprtype != 0)  enqueue(entity, f.sprtype, state, frame - startFrame(state), -1, -1);
    if (f.sound   >= 0)  enqueue(entity, 1,         f.sound, frame - startFrame(state), -1, -1);
    next = f.next;
    if (next < 1) break;                       // -1 and 0 both terminate
    entity.frame = next;
    apply frame flags (see §4.1) to entity+0x11c;
    if (frame[next].duration != 0) entity.deadline += entity.speed * frame[next].duration;
    if (now < entity.deadline) return;         // caught up
}
enqueue(entity, 7, state, frame - startFrame(state), -1, -1);   // animation finished
entity.deadline = -1.0;                                          // stop
```

Properties that matter for a faithful port:

- **Deadline accumulation, not fixed step.** **Corrected by the audit — the draft had this backwards.** A long
  frame does **not** force multi-frame catch-up: the 4.0 s outlier pushes the deadline *ahead* of the clock, so
  the loop exits after a single iteration. Catch-up happens in the opposite case — when several short frames'
  deadlines have already elapsed (a stalled tick), the loop iterates over each of them in order, firing their
  events and preserving phase.
- **Events fire on expiry of the frame they belong to**, i.e. at the transition out of that frame.
- `duration == 0` does **not** advance the deadline, so a zero-duration frame in the middle of a chain is
  consumed in the same tick as its predecessor (19 such frames in retail).
- Termination is `next < 1`, so a chain that points at frame 0 also stops. Exactly one frame has `next == 0`
  (frame 0 itself, the `-NIL-` self-loop).
- After the terminal message (type 7) the deadline is set to `-1.0`, which fails the `deadline > 0` guard —
  a finished non-looping animation stops permanently until a script sets a new state.
- **No interpolation anywhere.** The renderer is handed one frame record; smoothing of motion comes from
  position interpolation in the render path (`FUN_00493560` blends positions at `-1/6`), never from blending
  two sprite frames.

### 6.4 Remaining-time query — `FUN_00475ed0` (bound to the `getAnimDuration` prim)

`max(0, deadline - now) + Σ speed * duration(f)` over every frame after the current one up to the chain end
(stops at `next < 1` or when the chain wraps back to the current frame). For looping chains this returns the
time to the end of the *current* pass.

---

## 7. Frame events → entity messages → pcode

### 7.1 Queue

`FUN_00459ba0(entity, type, f1, f2, f3, f4)` (18 callers) appends to a fixed pool at `DAT_0052b5d8`,
24 bytes per record `{int32 type, f1, f2, f3, f4, next}`, indices 1…0x1FF, linked through
`entity+0x1ac`/`+0x1ae`. Enqueue is **suppressed** unless `entity+0x11c` bit 31 is set **and** `entity+0x60`
(script index) is non-zero, and unless fewer than 512 messages are pending. `FUN_00459b30` pops (and resets
the list when the tail's `next == -1`).

### 7.2 Dispatch

`FUN_00459510(entity, flag)` (1 caller: the entity tick) is the pump. For each pending record it copies the
five fields into pcode global registers and runs the entity's script:

```
_DAT_006d494c = type;  _DAT_006d49cc = f1;  _DAT_006d498c = f2;
_DAT_006d4a4c = f3;   DAT_006d4a0c  = f4;  _DAT_005154f9 = entity+0x60;
PC_Interpret(&DAT_005154f8, 0);            // or the coroutine path via entity+0x1b0
```

So a `.SEQ` frame event is, precisely, **a pcode message with five arguments delivered to the entity's own
script**. The engine never calls the audio mixer from the animation code.

### 7.3 Message types generated by animation

| Type | Meaning | Source |
|---|---|---|
| `1` | frame sound event; `f1` = `.SEQ` sound index, `f2` = frame offset into the chain | `FUN_00475c70`, `SEQ_PlaySounds` |
| `7` | animation finished (chain terminated); `f1` = state, `f2` = final frame offset | `FUN_00475c70` |
| `8…14`, `72…78` | authored `sprtype` events; `f1` = state, `f2` = frame offset | `FUN_00475c70` via the remap table |

The loader remap table `DAT_00517fd0[15]`, dumped from the binary at file offset `0x116dd0`:

```
index : 0  1  2  3  4  5  6  7  8  9 10 11 12 13 14
value : 0 72 73 74 75 76 77 78  8  9 10 11 12 13 14
```

Retail `sprtype` usage (all 3922 frames, before remap): `0`×3716, `9`×130, `11`×36, `13`×13, `8`×12,
`12`×11, `7`×2, `1`×1, `2`×1 — i.e. **206 frames carry a live authored event**, mapping to runtime types
`72, 73, 78, 8, 9, 11, 12, 13`. The semantic meaning of each event id lives in the object scripts
(`analysis/scripting.md`), not in the engine.

---

## 8. Sound boundary

- At load, every `.SEQ` sound name is registered with the audio subsystem:
  `SND_Register(index, RES_FindResource("sounds\<name>.wav"), p0, p1, p2, name)`. The `.SEQ` sound-table
  index therefore **is** the audio sound id used everywhere else.
- `SEQ_SoundIndexFromName` (`FUN_00475f30`, 4 callers) is a case-insensitive `__strcmpi` scan of `soundHdr`
  (`"Too Late!\n"` if the table is not loaded). It is what lets a script name a sound that lives in `.SEQ`.
- The audio entry point that consumes those ids is `FUN_004766e0(entityIndex, soundIndex, origin*)`
  (14 callers), which keeps a 32-slot active-sound table, de-duplicates per (entity, sound), and reads the
  render object's flags. **This belongs to the audio subsystem** — handed off, not claimed here.
- Net chain: `frame+0x08` → message type 1 → entity script → sound prim → **`FUN_00478fd0` (broadcasts a net
  message)** → client receive → `CL_StartSound` `0x41aef0` → `SND_Play` `FUN_004766e0` → mixer.
  **Corrected by the audit:** the sound prim does *not* call `SND_Play` adjacently; the sound travels as a
  network message even in single-player, which is why audio and animation never meet directly.

---

## 9. The second frame cursor: render objects

The renderer does **not** read entities. `FUN_00486ac0` iterates a separate array (`*DAT_005253cc`, stride
`0xb0` = 176 B) and calls `VP_RenderActor(renderObj, sortSlot)`. Relevant render-object fields:

| Off | Field |
|---|---|
| `+0x00…+0x08` | position x, y, z |
| `+0x24` | **model handle** = frame-table index drawn this frame |
| `+0x28` | render flags (`0x20` hidden, `0x8000` polyobj, `0x4000000` sound-suppress, `0x2000000` "no local anim") |
| `+0x2c` | render type byte (must be `< 5` for the normal sprite path) |
| `+0x60` | per-object draw-callback index (`PTR_FUN_004efc08[]`) |
| `+0xac` | local animation timer (float) |

`FUN_00475e60(renderObj, dt)` (1 caller: `FUN_00416a70`, the client movement/prediction step, gated on
render flag `0x2000000` and skipped for polyobjs) advances this cursor independently:

```
if (renderObj.flags & 0x8000) return;                 // polyobj
if (renderObj.timer <= frame[cur].duration) renderObj.timer += dt;
else if (frame[cur].next != -1 && frame[cur].duration != 0) {
    renderObj.modelHandle = frame[cur].next;
    renderObj.timer = 0;
}
```

Notes: it never fires events; it does not wrap (a non-looping chain sticks on its last frame); and when the
guard fails the timer is neither advanced nor reset, so a zero-duration terminal frame freezes the cursor.
`FUN_00423580` shows the same deadline/jitter formula being applied to a render-object-style struct
(`+0x24` = `animHdr[state].startFrame`, `+0x28` = deadline), which indicates some effect/PDD objects use the
render-object layout rather than the entity layout — recorded as an open question (§14).

---

## 10. Script-facing API surface

Engine registration strings (all V) pin the prim → SEQ mapping:

| Prim | Wrapper | Calls |
|---|---|---|
| `setAnim` | `FUN_00452410` | `SEQ_SetNextState(entity, state)` |
| `forceAnim` | `FUN_004523c0` | `SEQ_SetState(entity, state)` |
| `setAnimMatch` | `FUN_0045b940` | `SEQ_SetStateAtEquivFrame(entity, state)` |
| `playSoundsOnSeq` | `FUN_0045dca0` | `SEQ_PlaySounds(entity, state)` |
| `getAnimDuration` | `FUN_00451d30` | `FUN_00475ed0(entity)` (remaining time) |

The wrappers are already named in `names/scripting.csv` (and two in `names/actor.csv`); they are **not**
re-proposed here. `FUN_004757d0` (state index from name) has **zero callers** in the retail binary — dead
code, most plausibly an editor/console affordance.

---

## 11. Polyobj behaviour (correction to established context)

All four functions test `entity+0x11c & 0x8000` and log, but **none of them return**:

```c
piVar = EntityFromIndex(idx);
if (piVar[0x47] & 0x8000) log("SEQ_SetState:  Invalid on polyobj\n");
if (state != piVar[1]) { ... }          // <-- executed regardless
```

Verified identically in `SEQ_SetState`, `SEQ_SetNextState`, `SEQ_SetStateAtEquivFrame`, and `SEQ_PlaySounds`
(each has its own uniquely-named string). The polyobj guard that *does* take effect lives in the callers:
the entity tick skips `FUN_00475c70` when bit 15 is set, and `FUN_00475e60` returns early on the render
object's bit 15. So the accurate statement is: **polyobj actors are excluded from animation by the drivers;
the `SEQ_Set*` functions only complain.** This supersedes the claim that `SEQ_SetNextState` rejects polyobjs.

---

## 12. Retail data census (single script, one pass)

| Quantity | Value |
|---|---|
| `.SEQ` size / version | 123,444 B / 4 |
| sounds / `.SFD` names / animations / frames | 397 / 464 / 999 / 3922 |
| table arithmetic closure | sound→4212, `.SFD`→7548, frames→101676, anims→123444 = EOF |
| frames with a sound | 109 (92 distinct sound indices) |
| frames with `next == -1` | 792 |
| frames with `next == 0` | 1 (frame 0, `-NIL-` self-loop) |
| frames with `sfdNameIndex == -1` | 1 (frame 0 → `default.sfd`) |
| distinct durations | 33, range 0.0 … 4.0 s (19 zeros) |
| animations | 999, all with distinct start frames |
| frames reachable from >1 animation | 0 (chains partition the frame table exactly) |
| orphan frames (no start, no `next` reference) | 0 |
| chains terminating / looping | 793 / 206 |
| self-loop at start | 3 |
| frames with a live `sprtype` event | 206 |
| frames with flags ≠ 0 | 1800 (bit `0x40` on 1015) |
| `.SFD` files on disk / referenced | 461 referenced of 464 named (650 `.SFD` files exist in total, incl. stat-bar/PDD art) |

Frame 0 is the `-NIL-` placeholder: `sfd = -1`, `frame = 0`, `sound = -1`, `next = 0`, `duration = 0`,
`flags = 0`, `sprtype = 0`.

---

## 13. Portability notes

- The container is trivially re-emittable: header + four packed tables, little-endian, no alignment padding
  in the animation table (a naive writer that 4-byte-aligns entries will desync `startFrame` reads).
- Version 4 is checked but not enforced; a port should enforce it.
- The frame table is mutated in place at load (name index → resource id, `sprtype` → message type). Keep the
  authored file immutable and build a runtime table instead.
- Timing depends on a global float clock in seconds plus MSVC `rand()`. Reproducing the exact jitter
  requires the MSVC LCG (`FUN_004aed40`); any other PRNG changes crowd desynchronisation but not behaviour.
- `duration` is a float compared against a float clock; the deadline is stored in a field the engine also
  uses as an int sentinel (`-1.0` = stopped), so a port must keep the float/sentinel aliasing or replace it
  explicitly.
- Frame events are data-driven script messages; a port needs the object scripts to interpret types
  `1, 7, 8…14, 72…78` before animation "works" in any visible sense.

---

## 14. Confidence and open questions

| Claim | Grade | Basis |
|---|---|---|
| `.SEQ` header/table layout and closure | **V** | engine reads each field by offset; byte walk closes exactly at EOF |
| Frame record layout | **V** | every field read at a fixed offset by named code |
| `.SFD` frame record `{w,h,ox,oy}` + pixels | **V** | `VP_RenderActor` + `SPRCLIP.POC` + `DR_PtrFromAnimIndex` |
| Driver semantics, jitter, catch-up, no interpolation | **V** | full decompiled bodies |
| Message → pcode hand-off | **V** | `FUN_00459510` writes the pcode globals and calls `PC_Interpret` |
| Polyobj guards are log-only | **V** | decompiled control flow in all four functions |
| `sprtype` remap table values | **V** | dumped from the binary; indexed by the loader |
| Meaning of flag bit `0x40` | **G / open** | read but never tested; 1015 retail frames set it (25.9 %) |
| Meaning of each `sprtype` event id | **open** | lives in object scripts, not the engine |
| Meaning of sound parameter bytes `p0..p2` | **open** | audio subsystem's territory |
| Whether `FUN_00423580`'s target is a render object or a third struct | **G / open** | field offsets overlap both layouts |
| Demo-vs-retail `.SEQ` equivalence | **untested** | no `.SEQ` assets in the demo extract |

Open questions for follow-up:
1. What consumes frame flag bit `0x40`? (Nothing in the retail engine — check the level/sprite editor if it
   ever surfaces, or an M64/demo build.)
2. Which object-script handlers implement message types `8…14` and `72…78`? Belongs to `scripting.md`.
3. Do the 3 unreferenced `.SFD` names and the 189 unreferenced `.SFD` files on disk indicate cut content or
   non-`.SEQ`-driven usage (stat bars, PDD, item icons)?
4. Is `sfdPrecache` (`DAT_0068e588`) used for a real precache pass (level load) or only for the
   `DAT_006e8b44` debug cvar? Only one writer/clearer pair was found.

---

## 15. Name proposals and conflicts

Proposals are in `names/animation.csv`. Two cross-subsystem notes for the coordinator:

1. **Conflict:** `names/renderer.csv` proposes `RES_FindTraced` (G) for `00439c00`. The function's own assert
   string is `"DR_PtrFromAnimIndex:  anim == NULL from %s(%i)\n"`, and its body is the `.SFD`
   frame-offset-table lookup (`blob + blob[index+1]`), not a resource lookup. `names/animation.csv` proposes
   `DR_PtrFromAnimIndex` (V). Recommend retiring `RES_FindTraced`. The same literal also appears at seven
   inlined macro sites in `dr_draw.c` code, which is consistent with a source-level macro whose out-of-line
   copy is this function.
2. **Deliberately not claimed:** `FUN_004766e0` (audio), `FUN_0046fff0` (`RES_LockGame`, already in
   `names/resource.csv`), the five prim wrappers (already in `names/scripting.csv`), and
   `FUN_00459b30` (already named in `names/scripting.csv` / `names/actor.csv`).
3. **Already applied in the snapshot** (from `names_loaders.csv`, so not re-proposed):
   `SEQ_ModelFromHandle` (`00475850`), `SEQ_SetState` (`00475910`), `SEQ_SetNextState` (`004759a0`),
   `SEQ_SetStateAtEquivFrame` (`00475a30`), `SEQ_PlaySounds` (`00475b60`). Each carries its own
   `"SEQ_…:  Invalid on polyobj\n"` string, which is what made those names V-grade.

### 15.1 Inventory entries that are **not** animation

`research/notes/analysis/subsystem-inventory.md` listed several functions in the animation work queue that
the code contradicts. They were examined and excluded from this subsystem:

| Function | Actual subject (evidence) |
|---|---|
| `FUN_0048bd30` | HUD frame composition — `HUD_ComposeFrame` (already named). |
| `FUN_00461700`, `FUN_00460eb0` | contain `"PH_CollisionFace - null face\n"` → physics/collision. |
| `FUN_00467c20` | actor movement + collision coupling; queues collision messages. |
| `FUN_0043edb0` | matrix / transform helper. |

They appear in the animation queue only because they touch entities and message queues
(`FUN_00459ba0`), which is shared infrastructure. Recommend re-assigning them to the physics/movement
subsystem.
