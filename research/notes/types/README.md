# Runtime Type Library

Evidence-backed reconstruction of the **runtime** (in-memory) data structures used by
`Take No Prisoners` (`tnp.exe`), plus the on-disk record layouts that populate them.

This directory is the *type* half of the research notes. `research/notes/formats/`
describes container/file formats; `research/notes/analysis/` describes subsystem
behaviour. These notes describe the **C structs the engine actually builds**, with a
code address behind every field.

## Method

1. Read the decompiled function that **allocates and fills** the structure (the loader or
   the allocator), never a function that merely reads it.
2. Record every store to the record, keyed by byte offset. Ghidra's `puVar16[N]` is a
   **dword** index, so byte offset = `N * 4`.
3. Cross-check with a second, independent consumer where one exists (e.g. the face
   record's lightmap RLE encoder in `ParseVBMFile` vs. the decoder in `MungeTexture`).
4. Anything not directly written by code is recorded as a `hypothesis` or left explicitly
   open. No field is given a name it has not earned.

## Evidence sources

| Source | Path | Role |
| --- | --- | --- |
| Snapshot decompilation | `~/tools/ws/tnp_snapshot_v1/decomp/tnp_decompiled.c` | Primary. All addresses below are VA in this file. |
| Function index | `~/tools/ws/tnp_snapshot_v1/decomp/functions.csv` | Size / caller / callee counts. |
| Name seeds | `research/notes/names/` | Provenance for recovered names (`[V]` / `[G]` annotations). |
| Loader validation | `research/notes/analysis/loader-validation.md` | Independent confirmation of loader behaviour. |
| Format notes | `research/notes/formats/` | Container framing that these records live in. |

All addresses were read from the **read-only snapshot**. No write-capable retrokit command
was run while producing these notes.

## Confidence vocabulary

| Label | Meaning |
| --- | --- |
| `confirmed` | A specific instruction writes/reads this offset with this width, and the semantics follow directly from that code (e.g. a value that is later used as a size, or a magic constant that is compared). |
| `probable` | Width and position are confirmed by code; the *name/meaning* is inferred from consistent usage but is not proven. |
| `hypothesis` | Position is inferred (e.g. from a stride arithmetic) or the meaning is a guess. Never used as input to a writer tool. |
| `open` | The record provably has bytes here, but nothing observed constrains them. Recorded as padding/unknown rather than guessed. |

## Notes in this library

| Note | Subsystem | Headline structures |
| --- | --- | --- |
| [`vbm.md`](vbm.md) | Static world model / map | `VbmHeader`, `VbmFace`, `VbmPlane`, `VbmTextureSystem`, `VbmBspNode`, `VbmWorldActor`, `VbmPolyObj`, `VbmDimmer` |
| [`vpk.md`](vpk.md) | Resource / package system | `VpkIndexEntry`, `VpkPack`, `ResRecord`, `ResPageNode` |
| [`zone.md`](zone.md) | Memory manager | `ZoneDescriptor`, `MemBlock` |
| [`texture.md`](texture.md) | Texture cache | `TextureRecord`, `rmiptex_t`, `LightmapBlob`, `SurfaceCache` |
| [`sprite-seq.md`](sprite-seq.md) | Sprites / SEQ animation | `SeqHeader`, `SeqSoundEntry`, `SeqSfdEntry`, `SeqAnimEntry`, `SeqFrame`, `Entity` |
| [`pcode.md`](pcode.md) | PCode VM | `RccObjectHeader`, `PcService`, `PcRoutine`, `PcPrim`, `PcNat`, `PcStringTable` |
| [`audio.md`](audio.md) | Sound / MIDI | `SoundRecord`, `DsSlot`, `MdsHeader`, `MidiBlockHdr`, `SongEntry` |

## Cross-cutting facts worth knowing before reading

* **Tag 5 is the level/static-data zone tag.** Every VBM table is allocated with
  `MM_TagMalloc(size, 5, NULL, "<name>")` from `ParseVBMFile` (`0x493f00`). See
  [`zone.md`](zone.md).
* **The "texture" a face renders through is the face record itself.** `MungeTexture`
  (`0x4a05e0`) is called with `DAT_006b5ca8`, a "current face" pointer assigned at
  snapshot line 116600. Other code reading that global uses `+0x20` as a plane pointer
  and `+0x34` as a texture-system pointer — both `VbmFace` fields — and `MungeTexture`'s
  lightmap decoder is the exact inverse of `ParseVBMFile`'s lightmap encoder. See
  [`texture.md`](texture.md).
* **Entity size is `0x1bc` (444 bytes)** and is asserted by the PCode loader:
  `FUN_00438d10(1,"entsize is %d, actual is %d\n", *puVar7, 0x1bc)` inside
  `PC_LoadObject` (`0x4546c0`). See [`pcode.md`](pcode.md) and
  [`sprite-seq.md`](sprite-seq.md).
* **The resource manager's "hash table" is a chained page list, not buckets.**
  `DAT_006c9fb4`/`DAT_006c9fb8` are walked with `node = node->next`. See
  [`vpk.md`](vpk.md).

## Tally

Counts were produced by parsing the field tables mechanically, not by hand.

| Note | Structures | Field rows | confirmed | probable | hypothesis | open | dual-labelled |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `vbm.md` | 13 | 124 | 103 | 3 | 0 | 18 | 20 |
| `vpk.md` | 4 | 19 | 17 | 1 | 0 | 0 | 2 |
| `zone.md` | 3 | 21 | 19 | 0 | 0 | 2 | 3 |
| `texture.md` | 4 | 26 | 21 | 3 | 0 | 2 | 1 |
| `sprite-seq.md` | 6 | 41 | 30 | 0 | 0 | 11 | 8 |
| `pcode.md` | 5 | 17 | 15 | 0 | 0 | 2 | 6 |
| `audio.md` | 5 | 31 | 29 | 0 | 0 | 2 | 5 |
| **Total** | **40** | **279** | **234** | **7** | **0** | **37** | **45** |

Definitions:

* **Field rows** — every row of a field table, including rows whose only purpose is to
  mark a byte range as `open`.
* **dual-labelled** — rows of the form `confirmed (presence) / open (meaning)`. They are
  counted once, under their first label, so `confirmed` includes 45 rows where the
  *offset and width* are proven but the *name* is not.
* **hypothesis = 0** is deliberate: every position we could not prove was left as `open`
  rather than guessed. The two places where a name is a genuine guess are called out
  inline (`VbmWorldActor.polyObjIndex`, `MdsBlock.streamId`) and labelled in their own
  tables.

## Biggest remaining gaps

1. **`Entity` (`0x1bc`) is ~10% characterised.** Only seven offsets are pinned. The rest
   is owned by the PCode interpreter, which addresses entity fields with
   bytecode-supplied offsets, so static extraction cannot finish it. The realistic path
   is to recover field names from the `.OBJ` `Nats` table and cross-reference the
   interpreter's offset dispatch.
2. **`.SFD` per-frame sprite descriptor is undocumented.** We can get from a SEQ frame to
   a `.SFD` resource (`SEQ_ModelFromHandle`), but not what is inside the resource.
3. **`VbmFace` upper half.** `+0x00`, `+0x08..+0x1f` and the `+0x74..+0x7c` renderer
   fields are zeroed by the loader and filled elsewhere; the renderer passes were not
   extracted.
4. **`VbmTextureSystem` — six unnamed floats.** Stride and zeroed tail are proven; the
   only observed consumer reads `+0x0c`.
5. **`ZoneDescriptor.+0x1c..+0x28`** — twelve bytes no `MM_*` function writes.
6. **`rmiptex_t` beyond `+0x10`** — pixel format and palette are never read by
   `VP_BuildTextureCache`; the actual decode is inside `FUN_00403c00`, not yet extracted.
7. **`DAT_006b8384` generated-texture records** — 72 of 80 bytes unaccounted for.
8. **`MidiBlockHdr` vs the documented WinMM `MIDIHDR`.** Offsets are confirmed but the
   field roles disagree with the published layout; see the caveat in `audio.md`.
9. **Renderer-side uploaders** (`FUN_00403c00`, `FUN_004a0a20`, the
   `PTR_FUN_0051b4e8` mip table) block any further texture work.

## Rules for anyone extending these notes

* Do not add a field without an address.
* Do not rename a `probable` field to sound more confident than it is.
* If a writer tool (e.g. a VBM writer) needs a value you cannot prove, emit the value the
  engine emits and cite the instruction — do not invent a "sensible" default.
