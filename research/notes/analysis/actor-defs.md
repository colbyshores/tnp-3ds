# Subsystem — Map world-actor `def_sprite` → sprite resolution

Lane: how a map world-actor of `actortype=def_sprite` carrying `type=<sprite-class-name>`
(e.g. `b_gurney_pillow`, `p_toilet`) plus `normal=…` / `roll=…` resolves to a drawable `.SFD`
frame, so the port can draw world-actor sprites.

Evidence base: read-only snapshot `~/tools/ws/tnp_analysis/decomp/` (`tnp_decompiled.c`,
`strings.txt`, `data_symbols.txt`, `functions.csv`), retail assets
`unpacked/TNP/ANIMS.SEQ` (123,444 B, version 4) and `unpacked/TNP/SPRITES/*.SFD`, and the pcode
object images `unpacked/TNP/SCRIPTS.RPC` / `DEFAULT.RPC`. Cross-refs: `analysis/renderer.md` §11,
`analysis/animation.md` (§2/§4/§5/§9), `analysis/actor-entity.md` (§3/§5), `analysis/map-geometry.md`
§6, `analysis/scripting.md` §2, `formats/sfd.md`, `formats/seq.md`.

> **Knowledge-base check (mandatory).** Obsidian MCP `search_notes` for the Project Midas slug and
> "sprite SEQ actor defs" returned no project notes; nothing under `10-projects/`,
> `30-architecture/patterns/` or `50-tooling/` covers sprite-class→SFD resolution. All findings here
> are derived from the binary + assets. (Cognee not queried; Obsidian returned an authoritative empty
> result for this slug.)

Grades: **PINNED** = code-evidenced (function@addr + decompiled line/instruction). **OPEN** = not
established. A guessed offset is never presented as fact.

---

## 0. Headline

1. **There is no `type-string → sprite` table in the binary.** `def_sprite`, `b_gurney_pillow`,
   `p_toilet` are **absent from `strings.txt`** (verified: `grep` of `strings.txt` and
   `tnp_decompiled.c` returns nothing). The mapping is **data-driven across two data files**, not a
   static or `PC_Register*`-built binary table.
2. **The `type` value is an animation name in `ANIMS.SEQ`.** `b_gurney_pillow` and `p_toilet` are
   entries in the `.SEQ` **animation-name table** (offset 101676, count 999). The prop-name list that
   ships in `SCRIPTS.RPC` is a subset of those animation names, in the same alphabetical order.
3. **The engine-side resolution chain is fully PINNED** (name→state→frame→SFD→quad), and one real
   COMPANY type is fully resolved to its sheet + frame + pixel dimensions (§3).
4. **The one genuinely OPEN hop** is *how the pcode `def_sprite` service turns the `type` string into
   the integer state index it hands to `setAnim`* — the retail C helper that would do it
   (`SEQ_StateFromName` @ `0x4757d0`) is present but has **zero callers**. See §5.

---

## 1. The registry — where the type string lives

### 1.1 Map side (PINNED) — world-actor record + KV pool

`analysis/map-geometry.md` §6.1. A world-actor record is stride `0x1c` at `DAT_006b5da8`, count
`DAT_006b5d64`:

| Off | Field |
|---|---|
| `+0x00` | polyobj index (`< 0` ⇒ spawn point / sprite, not a brush) |
| `+0x04..0x0c` | origin x, y, z (floats) |
| `+0x10` | KV count |
| `+0x14` | KV index base (indices into the `kvpairs` pool, stride `0x40`) |

`actortype`, `type`, `normal`, `roll`, `angle`, `pitch`, `name`, … are all **key-values** in that pool,
read by `KV_IndexForWorldActorKey` @ `0x497130` / `KV_FindKey` @ `0x4971a0` / `KV_StringIdForKey` @
`0x4972b0` / `KV_FloatForKey` @ `0x497230` (all `__strcmpi` scans). So `type=b_gurney_pillow` is a
string KV on the world-actor, **not** a binary symbol.

### 1.2 Script side (PINNED) — `def_sprite` is a pcode service, the prop names are pcode strings

`SCRIPTS.RPC` (`RCC-OBJ` v2.17, `infoOffset=0x4ef4b`) table region parsed directly:

* `def_sprite` is a **service** (actor class) at codeAddr `0x13b5e` (field 325). `def_polyobj` is its
  sibling at `0x11e04`. (`testsprite` service at `0x13b29`.)
* The prop names ship as **inline string literals in the RPC code/data blob** (region before
  `infoOffset`), in a contiguous alphabetical run, e.g. at file offsets:
  `b_blood_pool_small`(297424) `b_gurney_bloody`(297443) `b_gurney_pillow`(297459)
  `b_gurney_plain`(297475) `b_morgue_corpse`(297490) `b_pillow_green`(297506) … and `p_toilet`(297087)
  sits next to the literal `type`(297096) and `testsprite`(297076). Source file string `objects2.s`
  (297065) is the script that owns this prop dispatch.
* These names are **the same strings** as the `ANIMS.SEQ` animation names (§2), in the same order.

So the registry is: **map KV (`type`) → pcode `def_sprite` service → animation name in `ANIMS.SEQ`.**
No binary table is involved.

### 1.3 The engine's name→state helper exists but is dead (PINNED)

`SEQ_StateFromName` @ `0x4757d0` (size 71, **callers=0**):

```c
do {
  iVar1 = __strcmpi(*(undefined4 *)(DAT_0068e590 + iVar2 * 8), param_1);   // animHdr[i].name
  if (iVar1 == 0) return iVar2;                                            // -> state index
  iVar2 = iVar2 + 1;
} while (iVar2 < *(int *)(DAT_006c9cc0 + 0x24));                           // anim count
return -1;
```

`DAT_0068e590` = `animHdr` index table `{char* name; int32 startFrame}` (stride 8), `DAT_006c9cc0+0x24`
= animation count (`analysis/animation.md` §1). This is exactly a case-insensitive `type-string →
state-index` scan — but it is **dead in the retail binary**, so the live lookup happens in pcode (§5).

---

## 2. The resolution chain (each hop PINNED)

```
map world-actor KV  type="b_gurney_pillow"
   │  (string KV on the 0x1c world-actor record; read by KV_StringIdForKey 0x4972b0)
   ▼
[OPEN §5] pcode def_sprite service resolves the name to a SEQ STATE INDEX
   │  (engine helper SEQ_StateFromName 0x4757d0 = case-insensitive scan of animHdr DAT_0068e590)
   ▼
SEQ_SetState / SEQ_SetNextState(entity, state)        // 0x475910 / 0x4759a0
   │  entity+0x04 = state ; entity+0x08 = animHdr[state].startFrame ; entity+0x0c = deadline
   ▼
frame index (entity+0x08)  ── copied to render object +0x24 (model handle) each frame
   │
   ▼
SEQ_ModelFromHandle(handle) @ 0x475850
   │  blob = RES_GetData( frame[handle].+0x00 )          // .SFD resource id
   │  rec  = DR_PtrFromAnimIndex("seq_man.c",0xb1, blob, frame[handle].+0x04)  // sfdFrameIndex
   ▼
.SFD frame record  { int16 w, h, originX, originY ; byte pixels[w*h] }   (formats/sfd.md §1.3)
   │
   ▼
VP_RenderActor 0x4907a0 → SetupRenderSprite 0x4909f0 → VP_RenderSpriteQuad 0x491000
```

Frame record layout (stride `0x18`, base `DAT_0068e58c`) — `analysis/animation.md` §4:

| Off | Field |
|---|---|
| `+0x00` | `.SFD` name index on disk → **resource id** after load fixup (`RES_GetData` arg) |
| `+0x04` | frame index **within that `.SFD`** (`DR_PtrFromAnimIndex` arg) |
| `+0x08` | sound index (`-1` silent) |
| `+0x0c` | next frame in chain (`-1` end) |
| `+0x10` | float duration (s) |
| `+0x14` | uint16 flags |
| `+0x16` | int16 sprtype event |

`SEQ_ModelFromHandle` body (PINNED, `tnp_decompiled.c:107058`):
```c
iVar7 = param_1 * 0x18;
uVar1 = RES_GetData(*(undefined4 *)(DAT_0068e58c + iVar7));                 // frame[handle].+0x00
iVar2 = DR_PtrFromAnimIndex("seq_man.c",0xb1, uVar1,
                            *(undefined4 *)(DAT_0068e58c + 4 + iVar7));     // frame[handle].+0x04
```

`.SFD` name → path: the loader formats `sprites\%s.sfd` from the `.SEQ` `.SFD`-table name
(`tnp_decompiled.c:106907` `FUN_004ae2d0(local_40,"sprites\\%s.sfd",pcVar10)`), so table name
`Sprite2c` → `SPRITES\SPRITE2C.SFD`.

### 2.1 The renderer-side record (stride 0x10) — `DAT_006b6360`

`R_DrawSpriteModel` @ `0x493560` (`analysis/renderer.md` §11) walks the sprite-sort array
`DAT_006b6360`, stride `0x10`:

```c
iVar8   = param_1 * 0x10;
pfVar10 = *(float **)(&DAT_006b6360 + iVar8);   // +0x00: pointer to the render object (0xb0 stride)
iVar2   = *(int *)(&DAT_006b6364 + iVar8);      // +0x04: entity pointer
iVar8   = *(int *)(&DAT_006b6368 + iVar8);      // +0x08: render mode (0/1/2/3)
_DAT_006b7360 = (short *)SEQ_ModelFromHandle(pfVar10[9]);   // renderObj +0x24 = model handle
```

`pfVar10[9]` = render-object byte `+0x24` = **model handle = frame-table index drawn this frame**
(`analysis/animation.md` §9). `pfVar10[10]` = render flags (`+0x28`, the `0x40000` test). The
`+0x0c` slot of the sort record is the depth key (`R_SpanSortCompare` @ `0x493920` reads
`DAT_006b636c`). `VP_RenderActor` @ `0x4907a0` does the same on the entity path:
`_DAT_006b7360 = (short *)SEQ_ModelFromHandle(param_1[9])`.

---

## 3. One fully-resolved COMPANY type

### 3.1 `b_gurney_pillow` → `SPRITE2C.SFD` frame 2 (PINNED end-to-end)

Resolved by parsing `ANIMS.SEQ` + `SPRITE2C.SFD` with the layouts pinned in `formats/seq.md` /
`formats/sfd.md`:

| Hop | Value |
|---|---|
| `type` string | `b_gurney_pillow` |
| `.SEQ` animation state index | **742** (position in the 999-entry anim-name table) |
| `animHdr[742].startFrame` | **3613** |
| frame 3613 record | `sfdNameIndex=384`, `sfdFrameIndex=2`, `sound=-1`, `next=-1`, `duration=0.1000`, `flags=0x40`, `sprtype=0` |
| `.SFD` name (table idx 384) | `Sprite2c` → `SPRITES\SPRITE2C.SFD` |
| `.SFD` frame 2 | **width=110, height=166, originX=58, originY=82** (18,260 indexed pixels) |

`next=-1` ⇒ single-frame static prop (no animation chain). `duration=0.1` is the per-frame deadline
but the chain terminates immediately, so the prop is a still billboard. `flags=0x40` is the
never-tested authoring bit (`analysis/animation.md` §4.1). `sprtype=0` ⇒ no frame event.

**Draw recipe for the port:** blit `SPRITE2C.SFD` frame 2 (110×166, 8-bit indexed, index 0 =
transparent) anchored so that pixel `(originX=58, originY=82)` lands at the sprite's screen position
(`formats/sfd.md` §1.4: `screen = (drawX − originX + col, drawY − originY + row)`), palette =
`VAMPIRE.PAL`.

### 3.2 `p_toilet` → `SPRITE1R.SFD` frame 0 (PINNED)

| Hop | Value |
|---|---|
| `type` string | `p_toilet` |
| `.SEQ` state index | **934** |
| `animHdr[934].startFrame` | **3857** |
| frame 3857 record | `sfdNameIndex=377`, `sfdFrameIndex=0`, `sound=-1`, `next=-1`, `duration=0.1000`, `flags=0x40` |
| `.SFD` name (table idx 377) | `Sprite1r` → `SPRITES\SPRITE1R.SFD` |
| `.SFD` frame 0 | **width=45, height=53, originX=22, originY=29** |

Note: `SPRITE1R.SFD` is stored **RLE-compressed** on disk (first byte `0x05` = sentinel, `in[1]==1`,
`oSize=7435`); it must be run through `CCompressor_Decompress` (`FUN_0046fcb0`, `formats/vpk.md` §1.4)
before the frame table is read. `SPRITE2C.SFD` is stored uncompressed (`frameCount=3` at offset 0).
The port's resource layer must handle both (the `compresstype` flag decides).

---

## 4. Sprite-actor state at spawn (PINNED)

`SV_SpawnWorldActors` @ `0x497620` (called from `SV_SpawnServer` and `CL_LoadLevel`). For a
`polyIndex < 0` world-actor whose KVs contain `actortype` (and not `startspot`), when multiplayer is
active and `SV_ActorAllowedByGameRules` passes:

```c
iVar5 = Actor_Create(piVar10[-4], piVar10[-3], piVar10[-2], 0,0,0);  // entity at world-actor origin
iVar9 = EntityFromIndex(iVar5);
*(int *)(iVar9 + 0x134) = local_10;                                  // entity+0x134 = world-actor index
for each KV:
    for each entry in PTR_s_angle_0051ab90:                          // spawn-key dispatch table
        if __strcmpi(kvName, entry.name)==0: entry.handler(entity, kvValueString);
PC_CallScriptFunction(iVar5, <actortype value>);                     // -> runs pcode "def_sprite"
```

### 4.1 Spawn-key dispatch handlers (`PTR_s_angle_0051ab90`, PINNED by body)

Each handler is `(entity*, valueString*)`; the float handlers parse with the CRT scanner
`FUN_004acd30` and convert degrees→radians with `*0.017453292`:

| Handler | addr | writes | key (probable) |
|---|---|---|---|
| `SV_ReadActorTypeName` | `0x4980a0` | `entity+0xa4` (yaw) = deg→rad | `angle` |
| `FUN_004980e0` | `0x4980e0` | `entity+0xa8` (pitch) = deg→rad; `+0x130=0` | `pitch` |
| `FUN_00498110` | `0x498110` | `entity+0xac` (roll) = deg→rad; `+0x130=0` | `roll` |
| `FUN_004980c0` | `0x4980c0` | `entity+0x1c` = interned string index | `name` |
| `FUN_00498080` | `0x498080` | `entity+0x1c` only if currently 0 | `name` (default) |
| `FUN_00498180` | `0x498180` | `entity+0xe0` (collider height) float | `height` |
| `FUN_004981a0` | `0x4981a0` | `entity+0xdc` (collider radius) float | `radius` |
| `FUN_00498140` | `0x498140` | `entity+0x124` float | (unattributed) |
| `FUN_00498160` | `0x498160` | `entity+0x128` float | (unattributed) |

So **`roll=90` → `entity+0xac = 90·π/180 = 1.5708 rad`** (PINNED). Position is the world-actor origin
(`entity+0x68/0x6c/0x70` = x/y/z, set by `Actor_Create`).

### 4.2 `normal` and `type` are NOT spawn-dispatch keys (PINNED)

Neither `normal` nor `type` has a handler in the `0x4980xx` cluster. They are read **by pcode**:

* `normal` (string `0x515f20`) is read by the prim **`keyNormalFor`** (`PC_Prim_keyNormalFor` @
  `0x453400`, 1 arg) and consumed by **`alignActorSpriteToFloor`** (prim, `entity+0x20` = floor/camera
  reference per `analysis/actor-entity.md` §3). So `normal=1 0 0` is a surface normal the `def_sprite`
  script uses to orient a floor-aligned billboard — not a spawn-time field write.
* `type` is read by the `def_sprite` script via `keyString`/`keyValue` prims (see §5).

### 4.3 Animation state fields (PINNED, `analysis/actor-entity.md` §3/§5, `analysis/animation.md` §6.1)

| Field | Meaning |
|---|---|
| `entity+0x04` | animation **state** = index into `animHdr` (the resolved `type`) |
| `entity+0x08` | **class-keyed union**: animation **frame index** for sprite actors, polyobj index when flag `0x8000` set |
| `entity+0x0c` | float absolute deadline (s); `-1.0` = stopped |
| `entity+0x10` | float speed |
| `entity+0x68/6c/70` | origin x/y/z (world-actor origin) |
| `entity+0xa4 / +0xa8 / +0xac` | yaw / pitch / roll (radians) |
| `entity+0x11c` | flags (bit 15 `0x8000` polyobj, bit 31 in-use) |
| `entity+0x134` | world-actor index (KV store handle) |
| `entity+0x174` | float animation-speed multiplier |

Render object (separate `0xb0`-stride array, `analysis/animation.md` §9): `+0x24` = model handle
(= frame index drawn this frame), `+0x28` = render flags, `+0x2c` = render-type byte (`< 5` for the
normal sprite path), `+0xb` byte = `spritetype` (billboard orientation, cases 0–4 = full / vertical /
floor / vector / camera-facing — read by `SetupRenderSprite` `0x4909f0`).

---

## 5. The one OPEN hop — name → state index inside `def_sprite`

**OPEN.** The retail C helper `SEQ_StateFromName` (`0x4757d0`) does the `type-string → state-index`
scan but has **zero callers**, so the live resolution is done in pcode. The pcode prims available are
`setAnim` (2 args: entity, **int state**), `forceAnim` (2 args), `setAnimMatch` (2 args) — none takes a
string — plus the KV readers `keyString`/`keyValue`/`keyStringFor`. There is **no prim that maps a
string to a state index.** Therefore the `def_sprite` service must convert the `type` string to the
integer state index itself, most plausibly one of:

* (a) a generated if/else chain comparing the `type` string against each prop name and calling
  `setAnim(entity, <literal state>)`, or
* (b) a positional lookup: the prop-name array in `SCRIPTS.RPC` is a contiguous alphabetical run whose
  members are also contiguous in the `ANIMS.SEQ` anim table (`b_gurney_bloody`=741,
  `b_gurney_pillow`=742, `b_gurney_plain`=743, `b_morgue_corpse`=744 …), so a base-index + offset
  scheme is possible.

**Not disambiguated** because it requires a full RCC-pcode disassembly of the `def_sprite` service
(codeAddr `0x13b5e`) and the prop-dispatch routine in `objects2.s`. **Where to look next:** disassemble
`def_sprite` in `SCRIPTS.RPC` and trace which string indices it compares and which integer it pushes
before the `setAnim`/`forceAnim` prim (`primId 65343` / `65444`). The prop-name literals live in the
RPC code/data blob around file offset `0x48800–0x48a63`.

**This gap does not block the port.** The observable behaviour is fully reproduced by implementing the
dead helper directly: `state = SEQ_StateFromName(type); SEQ_SetState(entity, state)` — a case-insensitive
scan of the `.SEQ` anim-name table. That yields `b_gurney_pillow → 742 → frame 3613 → SPRITE2C.SFD
frame 2`, matching the retail result regardless of which internal pcode mechanism produced it.

---

## 6. What the port must implement to draw world-actor sprites

1. **Parse the `.SEQ` container** (`formats/seq.md`): header + 4 tables; build `animHdr`
   `{name, startFrame}`, the frame table (24 B records), the `.SFD`-name table, the sound table.
   Apply the load fixups (`.SFD` name index → resource id; `sprtype` → message type).
2. **`SEQ_StateFromName(type)`** — case-insensitive linear scan of `animHdr` (port of `0x4757d0`).
3. **`SEQ_SetState`/`SEQ_SetNextState`** — set `entity+0x04` state, `entity+0x08` = `startFrame`,
   `entity+0x0c` deadline (`analysis/animation.md` §6.2).
4. **`SEQ_ModelFromHandle(frameIndex)`** (`0x475850`) — `RES_GetData(frame.+0x00)` then
   `DR_PtrFromAnimIndex(blob, frame.+0x04)` → `{w,h,originX,originY,pixels}`.
5. **`.SFD` reader** (`formats/sfd.md`): `{int32 frameCount; int32 offsets[]; frames}`; each frame
   `{int16 w,h,originX,originY; byte pixels[w*h]}`, index 0 transparent, palette `VAMPIRE.PAL`.
   **Handle RLE-compressed `.SFD`** (`CCompressor_Decompress` `0x46fcb0`) — `SPRITE1R.SFD` is
   compressed, `SPRITE2C.SFD` is not.
6. **World-actor spawn** (`SV_SpawnWorldActors` `0x497620`): create entity at origin; apply the
   spawn-key dispatch table (`angle→+0xa4`, `pitch→+0xa8`, `roll→+0xac` deg→rad, `name→+0x1c`,
   `radius→+0xdc`, `height→+0xe0`); then run the `def_sprite` pcode class (or, for a data-only port,
   read the `type` KV and call `SEQ_StateFromName`+`SEQ_SetState` directly).
7. **Orientation**: `roll`/`angle`/`pitch` from the KVs (entity `+0xac/+0xa4/+0xa8`); `normal` read via
   `keyNormalFor` for floor-aligned sprites; billboard mode from `spritetype` (`SetupRenderSprite`
   `0x4909f0` cases 0–4).
8. **Draw**: anchor `SPRITE` frame so `(originX,originY)` lands at the projected sprite position;
   depth-sort via the sprite pass (`R_DrawSpriteModel` `0x493560` / `VP_RenderSpriteQuad` `0x491000`).

---

## 7. Confidence

| Claim | Grade | Basis |
|---|---|---|
| Type strings absent from binary | **PINNED** | `grep` of `strings.txt` + `tnp_decompiled.c` |
| `type` value == `.SEQ` animation name | **PINNED** | `b_gurney_pillow`/`p_toilet` present in anim-name table; same names in `SCRIPTS.RPC` |
| World-actor record + KV accessors | **PINNED** | `map-geometry.md` §6.1; `0x497130`/`0x4972b0` bodies |
| Spawn flow + `def_sprite` dispatch | **PINNED** | `SV_SpawnWorldActors` `0x497620` body; `PC_CallScriptFunction(actortype)` |
| Spawn-key handlers (roll/angle/pitch/name) | **PINNED** | `0x4980a0`/`0x4980e0`/`0x498110`/`0x4980c0` bodies |
| state→frame→SFD→quad chain | **PINNED** | `SEQ_SetState` `0x475910`, `SEQ_ModelFromHandle` `0x475850`, `VP_RenderActor` `0x4907a0`, `R_DrawSpriteModel` `0x493560` |
| `b_gurney_pillow` → SPRITE2C.SFD frame 2 (110×166 @58,82) | **PINNED** | `ANIMS.SEQ` + `SPRITE2C.SFD` byte parse with pinned layouts |
| `p_toilet` → SPRITE1R.SFD frame 0 (45×53 @22,29) | **PINNED** | `ANIMS.SEQ` + RLE-decompressed `SPRITE1R.SFD` parse |
| pcode mechanism for name→state index | **OPEN** | needs RCC-pcode disassembly of `def_sprite` `0x13b5e` / `objects2.s` |
| `normal` exact use in `def_sprite` | **OPEN** | read via `keyNormalFor`; consumer is the sprite script, not pinned here |
