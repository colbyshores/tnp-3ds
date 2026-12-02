# Map loading and geometry — `tnp.exe` (Vampire engine)

**Date:** 2026-11-30
**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Workspace:** `~/tools/ws/tnp_analysis` (Ghidra 12.1.4, retrokit 0.2.1; 4104 functions). Read-only
inspection via `retrokit show` / `decomp/tnp_decompiled.c`; no `retrokit analyze` / `names` / `reexport`
was run in this pass.
**Evidence standard:** PROJECT-SPEC §0.4. `V` = anchored by an embedded log/assert string that names the
function, **including asserts shared within a sibling family** provided the body independently pins the
identity; `G` = derived from call-graph, control flow, and arithmetic. (This rule was tightened during
verification — the original wording said "unique" string, which 3 of the 6 `V` rows did not actually
satisfy; see `verification/map-geometry-audit.md` §6.)
**Companion:** `formats/vbm.md` (on-disk container), `analysis/loader-validation.md` (header/face-record
validation), `types/engine-types.h` (runtime structs), `names/map.csv` (name proposals).
**Names are proposals only** — nothing in this pass was applied to the workspace.
**Verification:** audited by `verification/map-geometry-audit.md` (17 upheld / 4 partial / 2 refuted).
The refuted items — the 20-byte cell record field table and the "single `MM_FreeTags(5,5)` releases the
level" lifetime claim — **have been corrected in place** in §5.1 and §9.

---

## 0. Headline findings

1. **The map is one VBM blob loaded into the main zone under tag 5.** Every section is a separate
   `MM_TagMalloc(size, 5, 0, "<name>")`, and the whole level is released by a single
   `MM_FreeTags(5, 5)` — there is no per-section teardown path (§9).
2. **Collision does not use the BSP.** The BSP node array is referenced only by `ParseVBMFile` and the
   renderer cluster (`0x482a70`–`0x483ac0`). Server collision walks a **256-unit 2-D face cell grid
   whose per-cell records are Z-sorted with precomputed floor/ceiling heights** (§5–§6).
3. **`collDataOffset` is dead.** Consistent with (2): the header field at +104 is never read, and no
   separate collision geometry is ever allocated. World collision geometry *is* the face array.
4. **Polyobj geometry is stored actor-local and pre-rotated.** `InitializePolyobjData` rebases every
   vertex to the actor origin and applies the actor's `angle`/`pitch`/`roll` at load time, so the
   runtime never transforms brush geometry (§7).
5. **Lighting reaches the renderer through two independent channels:** per-face lightmap buffers built
   through the `buildsurface` staging array, and a 48-byte **dimmer** table indexed by name that drives
   animated light styles (§8).

---

## 1. Load sequence

There are two callers of the map-load wrapper, one per side of the client/server split, and both follow
the same shape: *free the old level → parse the new one → run script hooks → build derived structures →
spawn*.

### 1.1 Wrapper — `VP_LoadMap` @ `0x493b30` (77 B, 2 callers)

```
FUN_004702b0()            -> VP_ResetLevelFlag()      sets DAT_00517408 = 0
FUN_00421510()            -> (model/anim cache reset)
FUN_00403e10()            -> PC_RunPrecacheHooks()    reads DAT_00524620 (pcode module),
                             fires the module's precache entry, sets DAT_0052461c = 1
DAT_006e8b10 = 1          -> "map load in progress" guard
ParseVBMFile(name)
DAT_006e8b10 = 0
FUN_00403e80()            -> PC_EndPrecacheHooks()    vtable +0xc, +0x8; sets DAT_0052461c = 0
if (!loaded) return 0
FUN_004a42f0()            -> (post-load resource pass)
FUN_00484480()            -> DIM_InitLightStyles()    §8.2
```

The `-precache` key-value test (`FUN_0043e090("-precache")`) appears in the *caller*, not here, so
precache suppression is a command-line-level switch.

### 1.2 Server — `SV_SpawnServer` @ `0x479460`

Order observed in the body:

1. Teardown of the previous level (entity arrays, `FUN_00415a30` = demo/record stop).
2. `FUN_004702c0()` → **`VP_FreeLevel()`** (§9).
3. `VP_LoadMap(mapName)`.
4. Script hooks in this order: `common_pre`, then `<level>_pre` (or a default), then the level body,
   then the `_post` hooks — via `PushScript` `0x474bf0`.
5. `SV_SpawnWorldActors()` @ `0x497620` (§6.3).
6. `BuildFaceCellGrid()` @ `0x496cd0` (§5).

Note the ordering: **actors are spawned before the cell grid is built.** The grid is a collision/
visibility accelerator for *static world faces*; the actor-side grid (`DAT_005245d8`, same dimensions)
is populated separately by the actor code.

### 1.3 Client — `CL_LoadLevel` @ `0x416fa0` (1068 B, 1 caller: `FUN_00419f80`)

1. `FUN_0041c840()`; if `DAT_005253c8 && !DAT_0068e6a4` → `VP_FreeLevel()`.
2. `FUN_004a7e80()`, `FUN_004a2af0()`, `FUN_00476140()`; `CON_StuffCmd("blackandwhite 0", 0)`.
3. Frees three client pools: `DAT_005253cc` `"CLACTORS"` (0x16000 B, 0xb0-byte records, 512 slots,
   pre-seeded with `+0x30=+0x34=2.0`, `+0x40=0.5`, `+0x38/+0x3c=1.0`, `+0x62=-1`),
   `DAT_005253d0` `"CLEXTRA"` (0xb800 B), `DAT_005258c0` `"CLSTATBAR"` (0x2e8 B).
4. `VP_LoadMap(name)`, then `SV_SpawnWorldActors()` and then `BuildFaceCellGrid()` — actors spawn
   **before** the grid is built, the same order as the server path in §1.2. The client builds the same
   grid because client-side prediction traces against world brushes.
5. 40 callees total, including `RES_FindResource`/`RES_GetData`/`VPK_LookupFile` (asset precache) and
   `PushScript`.

---

## 2. Section globals

All of these are assigned inside `ParseVBMFile`; the tag string is the loader's own `MM_TagMalloc`
label, which is the strongest available evidence for each name.

| global | tag string | count global | stride | meaning |
|---|---|---|--:|---|
| `DAT_006b61c8` | `textures` | `DAT_00691ba8` | `0x20` | texture records; `+0x04` = resource id → `RES_GetData` |
| `DAT_006b5d70` | `kvpairs` | `DAT_006b5d88` | `0x40` | map key/value pool: key `+0x00` (0x20), value `+0x20` (0x20) |
| `DAT_006b5d74` | `Vertices` | `DAT_006b5d60` | `0x0c` | world vertex array |
| `DAT_006b5dbc` | `Planes` | `DAT_006b5db4` | `0x18` | plane array (normal.xyz + dist) |
| `DAT_006b5d6c` | `TextureSystems` | `DAT_006b5db8` | `0x1c` | texsys: `+0x00` uv vec, `+0x0c` second uv vec, texture idx |
| `DAT_006b5d5c` | `Faces` | `DAT_006b5da0` | `0x88` | face array (see §3) |
| `DAT_006b5d7c` | `buildsurface` | `DAT_006b5d80`* | `0x08` | lightmap staging buffer, consumed by `MungeTexture` |
| `DAT_006b5d94` | `BSPnodes` | `DAT_006b5d80` | `0x5c` | BSP nodes — **renderer only** |
| `DAT_006b5da8` | *(inline)* | `DAT_006b5d64` | `0x1c` | world-actor records |
| `DAT_006b5dc8` | `vbm_polyobjs` | `DAT_006b5d9c` | `0xec` | polyobj records (see §7) |
| `DAT_006b5db0` | *(inline)* | `DAT_006b5dcc` | `0x30` | dimmer records (see §8.1) |
| `DAT_006b5d58` | `vbm_dimMapFaces` | `DAT_006b5d90` | `0x04` | face pointers covered by the dim map |
| `DAT_006b5d54` | — | — | — | cell grid **columns** (X) |
| `DAT_006b5d98` | — | — | — | cell grid **rows** (Y) |
| `DAT_006b5dc0` / `DAT_006b5dc4` | — | — | — | world origin X / Y (grid datum) |
| `DAT_006b5d78` | — | — | `0x04` | transient per-cell linked-list heads, `rows·cols·4`, built during parse |

\* `DAT_006b5d80` is assigned from the BSP count immediately after the `buildsurface` allocation; the
`buildsurface` element count is the parser local `local_77c` (max lightmap extent), not the BSP count.
Marked `G` in the CSV for that reason.

Derived grid arrays (allocated by `BuildFaceCellGrid`, §5): `DAT_006b5dac` `vp_FaceCellGrid`,
`DAT_006b5d84` `vp_FaceCellCounts`, `DAT_006b5da4` `vp_FaceGridHasCeiling`.

---

## 3. Runtime face record — fields confirmed this pass

Stride `0x88` = 136 B, matching `engine-types.h`. Newly confirmed offsets (all from direct
load/store sites outside the parser):

| face+ | evidence | meaning |
|--:|---|---|
| `0x04` | `& 0x800` skip in `PH_CollideFace`; `& 0x10000` skip; `\| 0xf0000000` in `VP_DimmerSetIntensity`; `& 0x20` flips plane-z sign | flags. `0x20` = plane-disagreement (matches `FF_DISAGREE`), `0x800` = noclip, `0x10000` = skip-unless-actor-flag-`0x1000000`, `0xf0000000` = "light dirty" |
| `0x08` / `0x0c` | `Grid_InsertFace` X/Y cell math | mins.x / mins.y |
| `0x10` | mid-Z assertion `BuildFaceCellGrid: verifymidZ failure` | mins.z |
| `0x14` / `0x18` | `Grid_InsertFace` X/Y cell math | maxs.x / maxs.y |
| `0x1c` | mid-Z assertion partner | maxs.z |
| `0x20` | `*(int*)(face+0x20) + 8` = plane normal.z | plane pointer (into `Planes`) |
| `0x34` | parser copies `texsys[0..2]`/`texsys[3..5]` through `face+0x34` | texsys pointer |


The face record does **not** carry a polyobj index — see §4. `VP_GetPolyFromActor` is anchored by its
own assert string and takes a runtime *entity*, not a face:

```c
int FUN_00484b60(int entity) {
  if (!entity || *(int*)(entity+8) < 0 || DAT_006b5d9c <= *(int*)(entity+8))
      FatalError("VP_GetPolyFromActor:  Invalid polyobj index\n");
  return DAT_006b5dc8 + *(int*)(entity+8) * 0xec;
}
```

The literal names both the function and the field it reads: **entity `+0x08` = polyobj index**, bounded
by `DAT_006b5d9c` (polyobj count).

---

## 4. Polyobj ↔ face relationship

`VP_GetPolyFromActor` is called from nine sites, all in the physics/actor cluster
(`0x402660`, `0x45a0b0`, `0x45fb00`, `0x45fec0`, `0x460430`, `0x460820`, `0x463bd0`, `0x46c290`,
`0x46d150`). The pattern in `FUN_00460820` is representative — note that **two different grids are
traversed with the same idiom**:

```c
/* branch 1: actor-side grid DAT_005245d8 (same rows*cols dimensions), cells hold ENTITIES */
for (entity e : actorGrid[cell]) {
    poly = VP_GetPolyFromActor(e);          /* entity+0x08 = polyobj index */
    if (visited(poly)) continue;
    mark visited;
    if (poly bounds overlap actor && 0 < poly->faceCount)
        for (i = 0; i < poly->faceCount; i += 0x88)
            PH_CollideFace(actor, poly->faceBase + i, ...);
}

/* branch 2: face grid vp_FaceCellGrid, cells hold FACES directly */
for (rec : bisectByZ(faceGrid[cell], z)) {
    if (visited(rec->face)) continue;
    mark visited;
    PH_CollideFace(actor, rec->face, ...);
}
```

So moving-brush collision goes through the **entity → polyobj → face-list** path, while static world
brushes are hit directly from the face grid. Polyobj fields used here: `+0x74` face base
(`piVar5[0x1d]`), `+0xc8` face count (`piVar5[0x32]`), `+0xbc` a per-poly flag/serial (`piVar5[0x2f]`),
plus bounds at `+0x5c..+0x6c` (`piVar5[0x17..0x1b]`).

---

## 5. Face cell grid

### 5.1 Build — `BuildFaceCellGrid` @ `0x496cd0` (1109 B, 2 callers)

Anchored by its own assert string `"BuildFaceCellGrid: verifymidZ failure\n"`.

1. Allocate and zero `vp_FaceCellGrid` (`rows·cols·4`), `vp_FaceCellCounts` (`rows·cols·4`),
   `vp_FaceGridHasCeiling` (`rows·cols·1`) — all tag 5.
2. Allocate a rolling arena `vp_FaceCell`, 20000 bytes at a time, tag 5.
3. For each cell `(y,x)`:
   - Walk the transient linked list at `DAT_006b5d78[y·cols+x]` (built during parsing, §5.2) and count
     `n` faces → `vp_FaceCellCounts[y·cols+x]`.
   - `n == 0` → grid entry 0.
   - Otherwise carve `n·0x14` bytes off the arena (growing it when fewer than `n·0x14` remain, via
     `MM_Shrink` of the remainder + a fresh 20000-byte block) and store the pointer in
     `vp_FaceCellGrid[y·cols+x]`.
    - **Forward pass** (ascending Z, list is already Z-sorted): assert
      `midZ(face) > runningValue − 0.001`; compute
      `planeZ = plane->normal.z · (flags & 0x20 ? −1 : +1)`; if `planeZ < −0.001` set
      `vp_FaceGridHasCeiling[cell] = 1`. Writes `+0x08` = running **min** of `face→mins.z`
      (`0x496fbc`) and `+0x10` = the **ascending floor accumulator** (`0x496fc3`), only updated when
      `planeZ > 0.001`.
    - **Backward pass** (descending Z): writes `+0x04` = running **max** of `face→maxs.z`
      (`0x497062`) and `+0x0c` = the **descending floor accumulator** (`0x497065`), same
      `planeZ > 0.001` gate. `+0x0c` is the binary-search key.

**Cell record = 20 bytes (`0x14`), Z-sorted ascending.** Corrected per
`verification/map-geometry-audit.md` §2.3 — the originally drafted table read the two envelope
accumulators as the face's own mins/maxs and invented a per-record ceiling field:

| +0x00 | +0x04 | +0x08 | +0x0c | +0x10 |
|---|---|---|---|---|
| face ptr | running **max**(`face→maxs.z`) | running **min**(`face→mins.z`) | **descending** floor accumulator (bisect key) | **ascending** floor accumulator |

There is **no per-record ceiling Z**. Ceiling is a per-cell one-byte flag,
`vp_FaceGridHasCeiling` (`DAT_006b5da4`), set when `planeZ < −0.001` (`0x496fb0`).

The two running fields are what make a vertical sweep cheap: the query binary-searches on `+0x0c`
and then walks *down* until `record+0x08` exceeds `z + reach`.

### 5.2 Insert during parse — `Grid_InsertFace` @ `0x496ad0` (500 B, 1 caller: `ParseVBMFile`)

For each parsed face: convert `mins.x`/`maxs.x`/`mins.y`/`maxs.y` minus the world origin
(`DAT_006b5dc0`/`DAT_006b5dc4`) times `0.00390625` (= 1/256) through the floor/ceil helpers
(`FUN_004ad270`, `FUN_0043e510`), clamp to `[0, cols-1] × [0, rows-1]`, and for every cell in that
rectangle insert the face into the doubly-linked list at `DAT_006b5d78[cell]`. Nodes are 12 bytes
(`FUN_004ae680(0xc)`: `{face, next, prev}`) and the list is kept **sorted by face mid-Z**
(`(mins.z + maxs.z) · 0.5`). A duplicate check skips faces already in the cell.

**Cell size is therefore exactly 256 world units**, and the grid origin is the world mins corner.

### 5.3 Query helpers

- `Grid_CellRangeForSphere` @ `0x46dc00` (350 B, 13 callers) — sphere `(center, radius)` → clamped
  inclusive cell-index range; returns false when the sphere is entirely outside the grid. Same
  1/256 + origin transform. This is the single entry point every grid query funnels through.
- `Grid_BisectByZ` @ `0x463a40` (127 B, 1 caller) — hand-rolled binary search over a cell's
  20-byte records keyed on `+0x0c` (`0x463a84`–`0x463abe`). Early outs: `count == 0 → −1`;
  `rec[0].+0x0c < z → −1`; `z < rec[last].+0x0c → count−1`. It converges on the
  **descending-crossing bracket** — the caller then walks *down* until `record+0x08` exceeds
  `z + reach` — not exactly "the highest index with `rec[+0x0c] >= z`".

---

## 6. World actors and key/values

### 6.1 Record and accessors

World-actor record: stride `0x1c` at `DAT_006b5da8`, count `DAT_006b5d64`.
`+0x00` = polyobj index (`< 0` ⇒ spawn point, not a brush), `+0x04..0x0c` = origin xyz,
`+0x10` = KV count, `+0x14` = KV index base (indices into the `kvpairs` pool, stride `0x40`).
This is the *map-side* record; the runtime entity is a separate 444-byte struct whose `+0x08` holds
the same polyobj index (§4).

| addr | proposed name | evidence |
|---|---|---|
| `0x497130` | `KV_IndexForWorldActorKey` | bounds-checks `param_1` against `DAT_006b5d64`, `__strcmpi` over `kvpairs[idx]·0x40 + DAT_006b5d70` |
| `0x4971a0` | `KV_FindKey` | already named; same walk |
| `0x497230` | `KV_FloatForKey` | already named |
| `0x4972b0` | `KV_StringIdForKey` | **assert string** `"KV_StringIdForKey: bad wa index"` / `"bad key index"` |
| `0x497330` | `KV_InternedKeyForKey` | same assert strings (copy-paste in the original source), then `FUN_004af870` (lowercase) + `FUN_00459db0` (intern) |

The duplicated `"KV_StringIdForKey"` string in `0x497330` is evidence that the two are siblings in one
source file, and is the reason `0x497330` is `G` not `V`.

### 6.2 Game-rules filter — `SV_ActorAllowedByGameRules` @ `0x497ae0` (929 B, 1 caller)

Tests an actor's KVs against the netgame cvars before spawning:
`netgame_NoAllowDM`↔`netgame/NODEATHMATCH`, `NoAllowCoop`↔`NOCOOPERATIVE`/`NOCOOP`,
`NoAllowAss`↔`NOASSASSIN`, `NoAllowYaht`↔`NOYAHTZEE`, `NoAllowCTC`↔`NOCTC`,
`NoAllowBBall`↔`NOBBALL`, `NoAllowSin`↔`NOSINGLE`, then `NOSKILL` against a per-skill-name table,
then `actortype/startspot` and `fromlevel/start`. Belongs to subsystem 5/7 for naming purposes but is
load-sequenced here.

### 6.3 Spawn — `SV_SpawnWorldActors` @ `0x497620` (1216 B, 2 callers)

Iterates all `DAT_006b5d64` world actors and splits them:

- **`polyIndex >= 0`** → `InitializePolyobjData(actor)` (client+server) and
  `InitializeServerPolyobjData(actor)` (server-only, `0x498e00`, already named).
- **`polyIndex < 0`** → a spawn point. If the actor's KVs contain `actortype`/`startspot`, its
  origin + `roll`/`angle` (converted with `· 0.017453292` = π/180) are recorded into a **50-entry**
  (`0x32`, stride `0x14`) start-spot table at `DAT_006b5de0`. Otherwise, when multiplayer is active and
  `SV_ActorAllowedByGameRules` passes, the actor is instantiated with `FUN_00401460(x,y,z,0,0,0)` +
  `FUN_00401310(handle)`, and every KV whose name appears in the `PTR_s_angle_0051ab90` spawn-key
  dispatch table is applied through that table's function pointer.

---

## 7. Polyobjects — `InitializePolyobjData` @ `0x498200` (3067 B)

Already named (assert string). Behaviour reconstructed this pass:

1. Validate world-actor index and polyobj index; write sentinel `0x7149f2ca` into the polyobj's
   uninitialised marker fields.
2. Sum the vertex counts over the polyobj's faces.
3. **One allocation per polyobj**: `faceCount·0x104 + totalVerts·0x28`. The face region is `0x104`
   per face (136 B face copy + 32 B of owned side tables) and the vertex region `0x28` per vertex
   (3 floats xyz + 5 floats uv/normal + padding).
4. Read the actor's `nodraw` → poly flag `0x1000`, `noclip` → poly flag `0x800`.
5. Per face: copy the vertex indices into an owned pointer array and re-point `face->verts`; copy the
   plane into an owned array, re-point `face+0x20`, then `FUN_0043e790(plane)` (normalise) and negate
   `dist` when `flags & 0x20` (`FF_DISAGREE`).
6. Copy `face+0x48..0x4c` (surface origin) minus the actor origin into an owned array; copy
   `texsys[0..2]` and `texsys[3..5]` (the two uv vectors) into an owned array; copy the plane normal
   into an owned array.
7. **Rebase**: subtract the actor origin from every polyobj vertex, surface origin, uv vector, and
   plane normal. Geometry becomes actor-local.
8. **Pre-rotate**: read `angle`/`pitch`/`roll` KVs (degrees → radians), build the yaw·pitch·roll 3×3
   matrix, and rotate every vertex, surface origin, uv vector, and plane normal by it.
9. Copy the finished face records into the packed region, re-pointing each face's vertex array into the
   polyobj's own vertex block (`+0x20` → verts, `+0x34` → texsys uv, `+0x28` → per-face extra).

Net effect: after load, a polyobj is a **self-contained, world-oriented, mutable** brush set — which is
why doors/platforms can be moved by rotating the polyobj origin rather than re-transforming geometry,
and why `VP_DimmerSetIntensity` can dirty faces in place (§8.1).

`InitializeServerPolyobjData` @ `0x498e00` (already named) is the server-side subset.

---

## 8. Lighting hand-off

### 8.1 Static path — per-face lightmaps

- The parser never uses header `lightMapOffset` (+48); it seeks per face with `ftell`/seek, reads
  `samplesU·samplesV` **raw** bytes, then **RLE-compresses** them into the runtime `LightmapBlob`
  (`loader-validation.md` §1.4: "reads `samplesU·samplesV` raw bytes ... run-length-compresses them into a
  runtime 'static map'"; `types/vbm.md` `LightmapBlob` "RLE-compressed in place"). An earlier draft of this
  note said "RLE-decodes", which inverted the direction -- corrected 2026-12-02 against the primary evidence.
  Dim lightmaps are halved (`>>1`).
- `DAT_006b5d7c` (`buildsurface`, 8 B/entry) is the staging buffer through which face lightmaps are
  composited; it is consumed by `MungeTexture` `0x4a05e0` (10 references) and `FUN_004a0d50`.
- `DAT_006b5d58` (`vbm_dimMapFaces`) is a flat array of face pointers, count `DAT_006b5d90`, that the
  dimmer system indexes into.

### 8.2 Dynamic path — dimmers

Dimmer record: stride `0x30` at `DAT_006b5db0`, count `DAT_006b5dcc`.

| dimmer+ | evidence | meaning |
|--:|---|---|
| `0x00` | `VP_DimmerSetIntensity` loop bound | first face index into `vbm_dimMapFaces` |
| `0x04` | same | face count |
| `0x08` | `FUN_004a1100` scans names at `+0x08`, stride `0x30` | name (**0x20-byte field**, `+0x08..+0x27`) |
| `0x28` | `piVar4[10] = param_2` in `VP_DimmerSetIntensity` | intensity |

- `VP_DimmerSetIntensityByName` @ `0x4a1260` — **dead code: 0 callers, 0 references.** It takes a
  `byte *` dimmer name and string-compares it, but nothing calls it. **Corrected by
  `verification/coordinator-review.md` 2:** an earlier pass put the clean `VP_DimmerSetIntensity` name here
  on the assumption that the name-taking signature meant pcode native, which is backwards. The registered
  native `PC_Prim_dimmerSetIntensity` (`0x454040`) passes an **int index** to `0x4a11f0`, so `0x4a11f0` is
  the live setter and keeps the clean name. The assert
  `"VP_DimmerSetIntensity:  Invalid dimmer #%d\n"` (`0x51b568`) is owned by
  `0x4a1170`/`0x4a11b0`/`0x4a11f0`/`0x4a1260`, and the separate
  `"VP_DimmerGetIntensity:  Invalid dimmer #%d\n"` (`0x51b594`) by `0x4a1320`/`0x4a1360` — **two asserts with
  four owners each, not one string shared by six.** Neither is a valid per-function anchor; an earlier draft of
  this note crossed the two lists (`corrections-audit.md` 2.4). The dead pair
  still documents the name-based API shape: sets intensity and ORs `0xf0000000` into `face->flags` for every
  face in the dimmer's range, i.e. marks the affected lightmaps dirty.
- `FUN_004a1100` → `DIM_DimmerIndexForName` — hand-rolled byte-wise `strcmp` **linear scan** over the
  dimmer name field. (An earlier draft called this a binary search; it is not — audit §5 item 5.)
- `DIM_InitLightStyles` @ `0x484480` (434 B, called from `VP_LoadMap`) resolves **12** light-style
  names to dimmer indices (12 `FUN_004a1100` calls, not 13) and seeds their animation parameters:
  `DIM_GLOWVERYFAST` (2.0), `DIM_GLOWFAST` (1.25), `DIM_GLOW` (0.75), `DIM_GLOWSLOW` (0.4),
  `DIM_GLOWVERYSLOW` (0.2), `DIM_FLASHVERYFAST`, `DIM_FLASHFAST`, `DIM_FLASH`, `DIM_FLASHSLOW`,
  `DIM_FLASHVERYSLOW`, `DIM_FLASHRANDOM`, `DIM_FLICKER`. The time-derived random phase belongs to
  **`DIM_FLASHRANDOM`** (`DAT_006b82c8`/`_DAT_006b82d0`), not `DIM_FLICKER`, and its sign is
  **plus**: `0.1 + (time & 0xff)·0.00390625`.

### 8.3 Colormap

`FUN_00483c10` (2156 B, 1 caller `FUN_004812e0`) is the renderer/material init and owns the palette
side of the hand-off:

- `FUN_00470090("colormap.lmp", &buf)` then a `0x1000`-dword copy into `DAT_006b8460` — the light→
  palette-index ramp the renderer applies to lightmap bytes.
- `FUN_00470090("transtbl.lmp", &DAT_006b7e50)` — transparency table.
- `sprites\lflare.sfd`, ten `tables\*.tbl` liquid tint tables (`red1`, `slime`, `black1`, `char`,
  `goldtst`, `bluetst`, `red2brn`, `water`, `grblood`, `redtint`), and `PushScript("text\liquid.txt")`
  which drives nine parallel `liquid*` arrays sized by the script's entry count.

This function is renderer-owned (subsystem 4); it is recorded here only as the consumer endpoint.

---

## 9. Teardown — `VP_FreeLevel` @ `0x4702c0` (172 B, 9 callers)

The whole level is released by tag. Three steps:

1. **Demote level-scoped resources.** Walk the resource hash (`DAT_006c9fb8`, 1024-entry bucket chain,
   count `DAT_005356bc`); for every record with `+0x40 == 1` (level-scoped), clear `+0x3c`/`+0x40`
   (loaded flag + data ptr bookkeeping) and `MM_ChangeTag(dataPtr, 0xc)`. `MM_ChangeTag` asserts
   `ZONEID == 0x1d4a11` and refuses to give a tag ≥ 10 an owner-less block, so tag 12 = purgeable.
2. **Flush the surface cache.** `FUN_004a05c0(0,0)` → `MM_FreeTagsInZone(DAT_006920c8, 13, 13)` on the
   surface-cache zone carved by `VP_InitSurfaceCache`.
3. **Free the map.** `FUN_00440570(5, 5)` → `MM_FreeTags(5, 5)`: walk the main zone block list and
   `MM_Free` every block with `5 ≤ tag ≤ 5`. Because every `ParseVBMFile` and `BuildFaceCellGrid`
   allocation used tag 5, this single call releases textures, kvpairs, vertices, planes, texsys,
   faces, BSP nodes, world actors, polyobjs, dimmers, dim-map faces, and the cell grid.

**Caveat — tag 5 does not release everything** (`verification/map-geometry-audit.md` §2, P3b). Two
transients live on the **CRT heap**, not in the zone: the 2 × 20000 B parse buffers, and the
`DAT_006b5d78` heads array plus its 12-byte list nodes. Those are allocated with `FUN_004ae680` and
freed with `FUN_004ae730`; the nodes/heads are freed inside `BuildFaceCellGrid` rather than in
`VP_FreeLevel`. A port must reproduce those explicit frees, and must not expect tag 5 to reclaim them
if a load aborts between parse and grid build.

Finally `DAT_00517408 = 1` (level-loaded flag, reset by `VP_ResetLevelFlag` at `0x4702b0` before a
load) and `DAT_00691ba8 = 0` (texture count).

`MM_FreeTags` @ `0x440570` (76 B) and `MM_FreeTagsInZone` @ `0x4405c0` (94 B) are the two variants;
the latter temporarily swaps `DAT_00528194` (current zone) so it can free in a secondary zone.

---

## 10. Collision — face-based, grid-accelerated

**The BSP is not consulted by collision.** `DAT_006b5d94` (`BSPnodes`) has **10 machine reference
sites** — 3 in the loader and 7 renderer functions (`FUN_00482a70`, `0x482b30`, `0x482d50`, `0x482ee0`,
`0x483000`, `0x483390`, `0x483ac0`). (An earlier draft said "13 references: 5 parser + 8 renderer";
that was a decompiled-*text* grep count, not fixup sites — the audit corrected it. The substantive
conclusion is unchanged.) `FUN_00482b30` is representative: it copies the four corner
vectors at `node+0x2c` (confirming the 4×3 corner layout in `engine-types.h`) and frustum-clips them
against `DAT_006b8180`.

The collision cluster instead uses the face cell grid:

| addr | proposed name | conf | role |
|---|---|---|---|
| `0x461700` | `PH_TraceHull` | G | main move/clip (4255 B); drives the sweeps below |
| `0x462920` | `PH_PhysicsStep` | G | per-frame actor physics (2003 B); reads entity velocity `+0x74..0x94`, flags `+0x11c/+0x120`, ground entity `+0x1b4`; calls `SendCollisionMessages` |
| `0x460430` | `PH_SweepWorldFaces` | G | horizontal sweep: `Grid_CellRangeForSphere` → per-cell face list → `VP_GetPolyFromActor` → `PH_CollideFace` |
| `0x460820` | `PH_SweepVertical` | G | floor/ceiling sweep: uses `vp_FaceGridHasCeiling` + `Grid_BisectByZ` to walk a cell column top-down; a second branch walks the actor-side grid `DAT_005245d8` and expands entities via `VP_GetPolyFromActor`. Uses a monotonic visit serial `DAT_006cea60` as the per-query mark bit |
| `0x460eb0` / `0x4612c0` | `PH_SweepActors` / `PH_SweepPolyobjs` | G | entity-vs-entity and polyobj sweeps |
| `0x45f130` | `PH_CollideFace` | G | the leaf test (598 B). Bounds-reject; skip `flags & 0x800` (noclip); skip `flags & 0x10000` unless actor flag `0x1000000`; require `plane.z · (flags & 0x20 ? −1 : 1) ≤ −0.001` for the floor branch; then `PH_FaceTraceSetup` + `PH_TracePointHull` (or `PH_TraceMovedHull` when actor flag `0x4000000`); record hit into the trace result |
| `0x465080` | `PH_FaceTraceSetup` | G | builds the face-local basis (599 B, 6 callers) |
| `0x4656d0` | `PH_TracePointHull` | G | point/small-hull vs face (451 B) |
| `0x466cd0` | `PH_TraceMovedHull` | G | moved hull vs face (841 B) |
| `0x465f40` | `PH_ClipToConvexFace` | G | the convex-polygon clipper (3250 B, 2 callers) |
| `0x46dc00` | `Grid_CellRangeForSphere` | G | §5.3 |
| `0x463a40` | `Grid_BisectByZ` | G | §5.3 |
| `0x46dab0` / `0x46db10` | `PH_PushFace` / `PH_PopFace` | G | face pool push/pop (83/84 B, 10 callers each) |
| `0x463b50` | `PH_InitActorPoolFace` | G | allocates `"ph actorpoolface"` (0x8800) + `"ph actorpoolface vlist"` (0x1000) |
| `0x45e790` | `SendCollisionMessages` | V | already named; dispatches `PHC_ACTOR` / `PHC_ARCH` / `PHC_ONACTOR` collision events to pcode |

Trace-result record (written by `PH_CollideFace` at `param_5`): `+0x00` hit flag, `+0x01` type,
`+0x1c` fraction, `+0x20` face, `+0x24..0x38` plane/endpos (6 dwords), `+0x3c` polyobj.

**Answer to the open question in `subsystem-inventory.md`:** there is no collision blob, and no BSP
trace. World collision = face array + 256-unit Z-sorted cell grid; `collDataOffset` is a writer-side
field the engine never reads.

---

## 11. Function inventory (this pass)

51 functions inspected and characterised; 43 name proposals in `names/map.csv` (6 `V`, 37 `G`). The
table below is the subset that carries a role in the load/geometry path; `names/map.csv` additionally
lists the deferred lightmap helpers and the already-named anchors re-confirmed here.
Already-named functions re-confirmed: `ParseVBMFile`, `BuildFaceCellGrid`, `InitializePolyobjData`,
`InitializeServerPolyobjData`, `KV_FindKey`, `KV_FloatForKey`, `MM_Malloc`, `MM_TagMalloc`,
`MM_Shrink`, `MM_Free`, `MM_ChangeTag`, `SendCollisionMessages`, `MungeTexture`, `RES_FindResource`,
`RES_GetData`, `VPK_LookupFile`, `PushScript`, `CON_StuffCmd`, `__strcmpi`.

| addr | proposed | conf | size | callers |
|---|---|---|--:|--:|
| `0x493b30` | `VP_LoadMap` | G | 77 | 2 |
| `0x493f00` | `ParseVBMFile` | V | 11172 | 1 |
| `0x479460` | `SV_SpawnServer` | G | — | — |
| `0x416fa0` | `CL_LoadLevel` | G | 1068 | 1 |
| `0x4702b0` | `VP_ResetLevelFlag` | G | 11 | 1 |
| `0x4702c0` | `VP_FreeLevel` | G | 172 | 9 |
| `0x440570` | `MM_FreeTags` | G | 76 | 1 |
| `0x4405c0` | `MM_FreeTagsInZone` | G | 94 | 1 |
| `0x4a05c0` | `SURF_FreeTags` | G | 19 | 1 |
| `0x403e10` | `PC_RunPrecacheHooks` | G | 101 | 2 |
| `0x403e80` | `PC_EndPrecacheHooks` | G | 79 | 2 |
| `0x484480` | `DIM_InitLightStyles` | G | 434 | 1 |
| `0x496ad0` | `Grid_InsertFace` | G | 500 | 1 |
| `0x496cd0` | `BuildFaceCellGrid` | V | 1109 | 2 |
| `0x46dc00` | `Grid_CellRangeForSphere` | G | 350 | 13 |
| `0x463a40` | `Grid_BisectByZ` | G | 127 | 1 |
| `0x484b60` | `VP_GetPolyFromActor` | V | 69 | 9 |
| `0x497130` | `KV_IndexForWorldActorKey` | G | 109 | 12 |
| `0x4972b0` | `KV_StringIdForKey` | V | 119 | 3 |
| `0x497330` | `KV_InternedKeyForKey` | G | 128 | 2 |
| `0x497620` | `SV_SpawnWorldActors` | G | 1216 | 2 |
| `0x497ae0` | `SV_ActorAllowedByGameRules` | G | 929 | 1 |
| `0x498200` | `InitializePolyobjData` | V | 3067 | — |
| `0x498e00` | `InitializeServerPolyobjData` | V | — | — |
| `0x4a1100` | `DIM_DimmerIndexForName` | G | 106 | 3 |
| `0x4a1260` | `VP_DimmerSetIntensityByName` | **G — DEAD** (0 callers, 0 refs) | 181 | 0 |
| `0x4a1360` | `VP_DimmerGetIntensityByName` | **G — DEAD** (0 callers, 0 refs) | — | 0 |
| `0x4a1320` | `VP_DimmerGetIntensity` | **V** (pcode registration site `0x454090`) | — | 1 (`PC_Prim_dimmerGetIntensity`) |
| `0x461700` | `PH_TraceHull` | G | 4255 | 2 |
| `0x462920` | `PH_PhysicsStep` | G | 2003 | 1 |
| `0x460430` | `PH_SweepWorldFaces` | G | 1002 | 1 |
| `0x460820` | `PH_SweepVertical` | G | 1051 | 1 |
| `0x460eb0` | `PH_SweepActors` | G | 1026 | 1 |
| `0x4612c0` | `PH_SweepPolyobjs` | G | 792 | 1 |
| `0x45f130` | `PH_CollideFace` | G | 598 | 4 |
| `0x465080` | `PH_FaceTraceSetup` | G | 599 | 6 |
| `0x4656d0` | `PH_TracePointHull` | G | 451 | 4 |
| `0x466cd0` | `PH_TraceMovedHull` | G | 841 | 4 |
| `0x465f40` | `PH_ClipToConvexFace` | G | 3250 | 2 |
| `0x46dab0` | `PH_PushFace` | G | 83 | 10 |
| `0x46db10` | `PH_PopFace` | G | 84 | 10 |
| `0x463b50` | `PH_InitActorPoolFace` | G | 126 | 1 |
| `0x45e790` | `SendCollisionMessages` | V | 538 | 1 |
| `0x483c10` | `R_InitMaterials` | G | 2156 | 1 |
| `0x440b50` | `MM_ChangeTag` | V | 65 | 6 |

*(`PH_*` prefix follows the engine's own `PH_` log strings — `PH_CollisionFace`, `PH_SL_Alloc`,
`ph_slopeslide`, `ph_friction`, `ph actorpoolface` — so the module name is `V`-anchored even where the
individual function's role is `G`.)*

---

## 12. Open questions / next steps

1. ~~**`buildsurface` element count.**~~ **CLOSED** by `verification/map-geometry-audit.md` §3.
   `local_77c` = the **maximum lightmap area** (`max samplesU·samplesV`) over faces that actually have a
   lightmap (gate `(faceflags & 0x40000) == 0`), accumulated in the face loop at `ParseVBMFile`
   L124388–124392; the allocation is `local_77c · 8` at L124545. It is neither the BSP count nor the
   face count. `DAT_006b5d80`, assigned on the very next line, is unambiguously the BSP node count.
   The §2 footnote was already correct; this item was stale.
2. **Polyobj `+0xbc` field.** Read as a gate (`piVar5[0x2f] != 0`) before a polyobj's faces are tested,
   and the polyobj bounds live at `+0x5c..+0x6c`. Neither is confirmed against a writer site; needs a
   pass over `InitializeServerPolyobjData`.
3. ~~**Actor-side grid builder.**~~ **CLOSED** by audit §P4b. There are **three** per-cell grids, not
   two: `DAT_006b5dac` = `"vp_FaceCellGrid"` (20-byte records, contiguous array), `DAT_005245d8` =
   `"a_polygrid"` (entity/polyobj pointers, linked list), and `DAT_005245d4` = `"a_actorgrid"` (entity
   list via `entity+0x1a8`). Both actor grids are built by **`FUN_00401000`**, using
   the same `rows·cols` derived from `DAT_006b5d98`/`DAT_006b5d54`. The traversal *shape* is shared
   with the face grid but the structures differ, so there is no false unification.
4. **`FUN_00429340` (5402 B, 0 callers).** Takes a `float*`, calls `FUN_00492270`/`FUN_004878f0`;
   almost certainly a console-command or pcode callback registered by table rather than by call. Not
   map geometry; deferred.
5. **`collDataOffset` writer-side intent.** `formats/vbm.md` should note that the field is emitted but
   never consumed, so a future level-editor reimplementation can drop it or repurpose it.
6. **Renderer BSP traversal** (`0x482a70`–`0x483ac0`) is confirmed as the only BSP consumer but is not
   documented here — subsystem 4.
