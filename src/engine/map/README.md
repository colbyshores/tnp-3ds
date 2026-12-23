# `src/engine/map` — the engine MAP subsystem

Loads a `.VBM` level: parses and validates it, builds the runtime records and the
three collision cell grids, and releases exactly what it allocated. It is the
reimplementation of the layer documented in
[`research/notes/analysis/map-geometry.md`](../../../research/notes/analysis/map-geometry.md),
with the record layouts confirmed at the loader in
[`loader-validation.md`](../../../research/notes/analysis/loader-validation.md)
and the per-field evidence in
[`types/vbm.md`](../../../research/notes/types/vbm.md) and
[`formats/vbm.md`](../../../research/notes/formats/vbm.md).

It does not render, does not collide, and does not spawn entities. The BSP array,
the surface-cache mips and the light-generation stamps are present because the
runtime records are shared with the renderer lane; `Map_Load` zeroes them and
never reads them. Collision is the face grid plus the two index grids, not the
BSP (`map-geometry.md` §10).

I/O goes through `Resource_LoadFile`, memory through `Zone_TagAlloc` /
`Zone_Free` / `Zone_Shrink`, diagnostics through `PAL_Log`. No stdio, no
`malloc`, no libc calls — `make -C src/engine boundary` proves it on the linked
object.

## API (`map.h`)

```c
Map *Map_Load(const char *name);          /* resolve, validate, build */
void Map_Free(Map *map);                  /* release every block this Map owns */
const char *Map_LastError(void);          /* last load failure, static storage */
const MapHeader *Map_Header(const Map *);
size_t Map_BytesAllocated(const Map *);

map_result Map_TexturePath(const Map *, uint32_t index, char *out, size_t cap);
int   Map_LightmapDecode(const MapFace *face, uint8_t *out, size_t cap);
float Map_FacePlaneZ(const MapFace *face);

const MapFaceCellRecord *Map_CellFaces(const MapFaceGrid *, uint32_t cell, uint32_t *n);
const uint32_t *Map_CellActors(const MapIndexGrid *, uint32_t cell, uint32_t *n);
int   Map_BisectByZ(const MapFaceGrid *, uint32_t cell, float z);
```

`Map_Load` needs a current zone (`Zone_Create` + `Zone_SetCurrent`) and a mounted
pack (`Resource_Init`). It takes a name, not a path, and the resource layer
normalises it, so `maps\prison.vbm` and `MAPS\PRISON.VBM` are the same level.

## What the format actually is

The 108-byte writer header is read as 104 bytes by the retail loader
(`loader-validation.md` §1.1). Magic `"VBM "` and `majorVersion == 10` are the
only fatal header checks; `minorVersion` is not validated, `fileSize` is not
referenced, and **both** `lightMapOffset` (+48) and `collDataOffset` (+104) are
dead — lightmap bytes come from a per-face back-patched offset, and
`collDataOffset` sits outside the 104 bytes the loader reads and is `-1` in every
shipped map. Neither is used to find data. By default `Map_Load` compares them with
the file and logs a line when one is wrong (`Map_SetHeaderCheck`; the command-line
option `--no-map-check` turns it off, as in retail, which never looks). All 23 shipped maps pass:
`lightMapOffset` is the offset of the first lightmap in each.

Faces are the interesting record. The runtime stride is `0x88`, but the on-disk
record is variable length, `42 + 5*nV + 3*nV*nD`, and the dimension count `nD` is
**signed**: negative means the per-vertex dim colours follow the dims. The
loader pointer-izes plane, texsys and vertices, and derives the bbox from the
face's own vertices before inserting it into the grid.

Collision acceleration is three parallel 2-D grids of 256-unit cells keyed on the
world mins corner (`map-geometry.md` §5.2): the face grid (20-byte Z-sorted
records with two envelope accumulators and a descending floor accumulator that is
the binary-search key), plus the actor and polyobj grids. There is no per-record
ceiling field — ceiling is one byte per cell, set when `planeZ < -0.001`.

## Ownership and lifetime

Two ledgers per `Map`, both documented in `map.h`:

- **`live`** — every block the level keeps: one tagged block per section, using
  the loader's own `MM_TagMalloc` tag strings (`"Faces"`, `"Planes"`,
  `"vbm_wactors"`, …), which are the strongest identity evidence the notes have.
  `Map_Free` walks it and releases precisely this level.
- **`scratch`** — blocks that only exist while the level is being built: the
  transient per-cell list heads and nodes, the grid write cursors, the lightmap
  staging buffer, the actor/polyobj key arrays. Released before `Map_Load`
  returns, at the point the original freed them (`map-geometry.md` §9).

Section arrays are carved from rolling arenas that are `Zone_Shrink`ed to the
bytes actually used, so an over-estimated arena does not sit on the level for its
whole lifetime.

## Port decisions

The numbers below are the `PD-n` markers in the source. Each one is a place where
the notes do not pin the original's behaviour, or where the port deliberately
hardens.

| PD | Decision |
|---|---|
| 1 | The pinned record offsets are Win32 ILP32. On LP64 the pointer fields widen the records; field order and meaning are unchanged, exactly as `zone.h` handles its block header. `make -C tests layout` compiles the translation unit with `-m32` so the `_Static_assert`s in `map.h` are proven, not just written down. |
| 2 | The original freed level memory by tag (`MM_FreeTags(5,5)`), which cannot address one level. The port keeps a per-`Map` ledger so `Map_Free` releases exactly this level's blocks. |
| 3 | The original seeked inside the pack at `sectionOffset + base`. The blob is already in memory here, so section offsets are relative to the blob start. |
| 4 | `MapPlane`'s runtime tail `+0x10..+0x17` is not file data and the original left it uninitialised, only force-clearing bit 0 of `+0x14`. The port zeroes the tail and keeps the mask, which is now a no-op, for fidelity. |
| 5 | The engine trusts header counts absolutely. The port validates every count and offset against the blob length before allocating or reading, because a negative count becomes a huge `size_t` the moment it is cast. This is hardening, not fidelity, and it is what makes a corrupt pack fail as a load error instead of a crash. |
| 6 | Cell span is `floor(lo)` .. `ceil(hi)-1`, so a span of exactly one cell width occupies exactly one cell. Both edges use the engine's `(coord - origin) * 0.00390625` transform. |
| 7 | The two envelope accumulators are gated on `planeZ > 0.001` but their initial value is not pinned. The port uses running maxima of the floor face's own bounds; the direction of each walk and the resulting monotonicity are what `Grid_BisectByZ` depends on, and the harness asserts that monotonicity. |
| 8 | The engine's actor and polyobj grids are intrusive lists threaded through live 444-byte entities. This module owns map-side records, not entities, so it stores dense index arrays into `Map.worldActors` / `Map.polyobjs` over the same tiling: count first, allocate second, fill third. |
| 9 | `MapPolyobj`'s stride is pinned at `0xec` because `VP_GetPolyFromActor` indexes it as `base + index*0xec`. Anything derived about a polyobj (its AABB) goes in parallel arrays, never appended to the record. |
| 10 | The original's parse transients lived on the CRT heap and were freed inside `BuildFaceCellGrid`, not in `VP_FreeLevel`. The port puts them on the scratch ledger and releases it at the same point, so an abort between parse and grid build cannot leak them. |
| 11 | Three unpinned face details, each copied or left alone rather than guessed: vertex colours are stored "backwards" without the note pinning whether that is byte order or vertex order, so they are copied verbatim; the triangle-fan field is `3` bytes per `(nV-2)` in "fan order" without the encoding, so the port writes `(0, t+1, t+2)` and warns once per map when `nV > 255`, where a byte index cannot represent the vertex at all; `expandedCount` / `expandedIndices` are now resolved (the convex collision outline, `Map_ConvexOutline`, `0x494aec`): the port stores them only for faces that lose a corner, `0` / `NULL` meaning "every corner". |
| 12 | `FF_POLYOBJ` (`0x2000`) is never set in shipped data — polyobj membership is the `[startFace, startFace+faceCount)` range, not the bit. |
| 13 | The two Phase 2 notes disagree about which of the 22 on-disk BSP shorts survive into the runtime node. The port follows `types/vbm.md`, the note with per-field decompiler evidence, and discards what it says the engine discards. The BSP array is renderer-only, so the renderer lane must re-derive this before using it. |
| 14 | The face bbox must exist before the grid insert and the only source available at that point is the face's own vertices, so that is what the port uses. |
| 15 | The runtime texture record does not keep the 32-byte name — the loader consumes it to build `textures\<name>.TEX` and stores only the resolved id. The names are kept in a parallel array so this lane can still report and re-derive them. |
| 16 | Scratch blocks share the level's zone and tag (so the original's tag free would still have reclaimed them) but sit on their own ledger, because they die during the load rather than with the level. |
| 17 | **Open.** The notes pin the grid transform (origin at the world mins corner, 256-unit cells) but not how the engine obtains that corner and the cell counts. The port derives both from the union of the face boxes. The obvious alternative, the BSP root bbox, was measured against that union over all 23 shipped maps: the on-disk BSP bbox fields are int16, so it equals the union truncated toward zero on 8 maps and agrees within one world unit on 13 more — and on 2 maps its Z extent is materially larger than anything the faces reach. It is therefore not used as the datum, and the harness reports the comparison instead of asserting it. Whether the engine's datum differs on those two maps is unresolved. |

## Building and testing

```
make -C src/engine                 # map.c is part of tnp_engine; `make boundary` checks the PAL seam
make -C src/engine/map/tests       # standalone build of the validation harness
make -C src/engine/map/tests layout   # prove the ILP32 record offsets with -m32
make -C src/engine/map/tests check VPK=/path/to/TC/MAPS.VPK
```

`map_selftest` takes the pack as an argument — nothing is bundled
(`PROJECT-SPEC.md` §0.3). It enumerates the pack's own index through the shared
slice-1 codec, so it covers whatever the pack contains, loads every `.VBM`
through `Map_Load`, and checks per map:

- header mirror against the section counts, `majorVersion == 10`,
  `collDataOffset == -1`, `minorVersion == 5`
- every face reference (plane / texsys / vertex / texture) in range, every bbox
  non-inverted, every vertex pointer inside the vertex array
- every face lightmap that the loader would build decodes to exactly
  `samplesU*samplesV` texels through the pinned RLE codec
- the face grid's per-cell arrays agree with their counts, the records are mid-Z
  ascending as inserted, and all three envelope fields are non-increasing with the
  record index — the precondition `Grid_BisectByZ`'s binary search assumes — and
  `Map_BisectByZ` stays inside the cell
- the actor and polyobj grids tile the same `rows*cols`, their totals equal the
  sum of their per-cell counts, and every stored index is in range
- polyobj face ranges and dimmer ranges stay inside their arrays
- the world AABB contains every face
- `Zone_CheckHeap` is clean after load and after `Map_Free`, and the zone's free
  bytes return exactly to their pre-load value — which is what catches a leaked
  or double-freed block

Against `TC/MAPS.VPK` (23 entries, all VBM 10.5) the result is **23/23 loaded
and validated, ALL OK**. That is complete coverage of the shipped maps:
`TC/TNP.VPK` holds 2169 entries and no `.VBM`, so `MAPS.VPK` is the only map
pack. Two of the 23 maps carry a dimmer (65 and 103 dim-map faces), so the
dimmer path is exercised by shipped data, not just by construction.

`--debug` prints the first offenders for the mid-Z ordering check and the BSP
comparison, and `--zone <MiB>` sizes the zone. `--textures` additionally requires
texture names to resolve in the mounted pack; by default resolution is reported,
not asserted, because the shipped data splits maps and textures across two packs
and `Resource_Init` mounts exactly one — with `MAPS.VPK` mounted no texture can
ever resolve, which is a resource-layer mount limitation rather than a MAP one.
