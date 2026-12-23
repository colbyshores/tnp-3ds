# VPK — Vampire PacK (game resource container)

**Status:** `confirmed` (format fully implemented in recovered Raven tool source).
**Primary source:** `research/sources/rtsource/vpack/vpack.cpp` (VPACK v2.2, "(c) 1997 Raven Software Corp." — `vpack.cpp:934`).
**Corroborating sources:** `research/sources/vpk2wad/VPK2WAD.TXT` (texture/palette extraction), `research/sources/TakeNoPrisoners_WavExtractor/.../Program.cs` (embedded RIFF/WAVE scan).
**Provenance:** `rtsource.zip` (see `research/notes/sources.md`).

> **2026-11-29 loader-validation update:** the on-disk layout below is **`confirmed`** against the retail reader in `research/bin/tnp_z_extract/tnp.exe`, and the reader-side structures it builds in memory are now documented (see "In-memory index record" below) — `VPK_LookupFile` = `FUN_00470370`, `CCompressor_Decompress` = `FUN_0046fcb0`. Evidence: `research/notes/analysis/loader-validation.md` §2.

## File layout

```
[ packheader_t (48 B) ][ file data blob 0 ][ blob 1 ] ... [ blob N-1 ][ packindex_t[N] (packDirLen B) ]
```

The header is written first as a stub, file blobs are appended, then the index array is appended, then the header is seeked back to offset 0 and rewritten with the final `packDirPos`/`packDirLen` (`vpack.cpp:546-571`).

## `packheader_t` — 48 bytes (`vpack.cpp:37-46`)

| Off | Size | Field | Notes |
|----:|-----:|-------|-------|
| 0   | 34 | `char title[34]` | pack title, NUL-padded (`vpack.cpp:493-494`, `546`) |
| 34  | 1  | `char oneahex` | constant `0x1A` (`vpack.cpp:547`) |
| 35  | 3  | `char marker[3]` | `"VPK"` (`vpack.cpp:548-550`) |
| 38  | 1  | `char versionMajor` | `VPK_VERSION` = 1 (`vpack.cpp:33`, `551`); reader rejects other values (`vpack.cpp:654-655`, `699-700`) |
| 39  | 1  | `char compression` | 0 = none, 1 = SFD & TEX compression enabled (`vpack.cpp:43`, `552-555`) |
| 40  | 4  | `unsigned int packDirPos` | `totalBytes + sizeof(header)` (`vpack.cpp:568`) |
| 44  | 4  | `unsigned int packDirLen` | `totalFiles * sizeof(packindex_t)` (`vpack.cpp:569`) |

`totalFiles = packDirLen / 64` (`vpack.cpp:657`, `702`).

## `packindex_t` — 64 bytes **on disk** (`vpack.cpp:48-54`)

> **2026-11-29 clarification:** this 64-byte record is the **on-disk** index entry only. The loader expands each entry at mount time into a **76-byte (0x4c)** in-memory record — see "In-memory index record" below. Do not conflate the two when writing a reader or a writer.

| Off | Size | Field | Notes |
|----:|-----:|-------|-------|
| 0   | 55 | `char name[MAXNAME]` | `MAXNAME`=55 (`vpack.cpp:24`); path uses `\` separators, uppercased via `strupr` (`vpack.cpp:404-408`) |
| 55  | 1  | `char compresstype` | 0 = Stored, 1 = Deflate (RLE, see below); ignored when header `compression==0` (`vpack.cpp:51`, `111`) |
| 56  | 4  | `int filepos` | absolute file offset of the blob (`vpack.cpp:409`) |
| 60  | 4  | `int filelen` | stored (possibly compressed) length (`vpack.cpp:431`, `440`, `455`) |

## In-memory index record — 76 bytes (`0x4c`) — added 2026-11-29

**`confirmed`** — code-derived from `VPK_LookupFile` (`FUN_00470370`) and the resource manager in `research/bin/tnp_z_extract/tnp.exe` (`loader-validation.md` §2.2). The loader reads the 64-byte on-disk `packindex_t` and expands it into this 76-byte record, which adds the owning-pack index and the record's own dense directory index. **The 76-byte record is in-memory only — it never appears in a `.VPK` file.**

| Off | Size | Field | Notes (evidence: use in `FUN_00470370` / `FUN_0046fa80`) |
|----:|-----:|-------|-------|
| 0x00 | 0x38 | `char name[]` | matched against the normalized requested name. The loader only pins `name @0` and `packIdx @0x38`, so the name slot spans `0x00..0x37`; its exact declared width is not pinned by the code |
| 0x38 | 4 | `int packIdx` | index into the pack-descriptor array `DAT_006c9fc0` (stride 0x40) — selects the owning pack's path |
| 0x3c | 4 | `int compresstype` | ≠ 0 → the blob must be run through `CCompressor_Decompress` |
| 0x40 | 4 | `int filepos` | absolute blob offset inside the owning pack (seek target) |
| 0x44 | 4 | `int filelen` | stored (possibly compressed) length (read size) |
| 0x48 | 4 | `int dirIndex` | **this record's own dense index in the paged array** (assigned `= DAT_005356c8` at insert); compared by `RES_LoadResource` for the `"RES_MAN: Dir List Desynchronized."` identity check. Not a hash slot. |

The mounted index is a **paged linear array of 76-byte records**, not a hash table: 1024 records per page, pages chained through the 8-byte page header `ResPage { void *records; ResPage *next; }` (`next` at `+0x04`). Lookup (`VPK_LookupFile`, `FUN_00470370`) is an O(n) linear scan over all `DAT_005356c8` records with an inline `strcmp`; there is no hash function and no per-record chain link. An earlier draft described this as a chained hash table linked via `rec[1]` — `rec[1]` is never accessed; it was a misread of the *page node's* `next`. Corrected per `verification/resource-zone-audit.md` §2.

Sibling reader-side tables from the same pass (`loader-validation.md` §2.2), all `confirmed`:

| table | stride | fields |
|---|--:|---|
| pack descriptor `DAT_006c9fc0` | 0x40 (64) | path/title @0, `FILE*` @0x3c |
| VPK index record | 0x4c (76) | as above |
| resource-id record `DAT_006c9fb8` | 0x50 (80) | name @0, dataPtr @0x38, indexHashId @0x44, resId @0x48, loadedSize @0x4c |

## Filename → bytes: the resolution chain — added 2026-11-29

**`confirmed`** (`loader-validation.md` §2.1). Shape of the chain: **`name → id → fseek(filepos) + fread(filelen) → CCompressor_Decompress when compresstype != 0`**.

1. **Raw-file path.** `DISK_AllocLoad(name, &out, flag)` (`0x433720`) calls `VPK_LookupFile(name, &filepos, &filelen, &pathbuf)`; on success it `fopen`s the resolved pack path `"rb"`, `fseek(filepos)`, and `fread`s `filelen` bytes into a zone block (`MM_Malloc`). `DISK_Load` (`0x433660`) is the same into a caller-supplied buffer.
2. **`VPK_LookupFile` (`FUN_00470370`).** Normalizes the name (`FUN_004dd130`), then scans the mounted-pack **paged linear array** of 76-byte records (linear `strcmp`, no hash). On a name match it returns `filepos = rec+0x40`, `filelen = rec+0x44`, and the owning pack's path from `DAT_006c9fc0` indexed by `rec+0x38`.
3. **Resource-manager path** (used by `queuepic`, texture and sprite loads). `RES_FindResource(name)` (`FUN_0046f6f0`) scans the resource-id table (`DAT_006c9fb8`, stride 0x50) with a `DEFAULT.` fallback and returns a **resource id**; `RES_GetData(id)` (`FUN_0046fd50`) returns the loaded pointer, calling `RES_LoadResource` if the resource is not yet resident.
4. **`RES_LoadResource` (`FUN_0046fa80`).** Maps the resource id → index record (via id-table `+0x44`), then `fseek(filepos)` + `fread(filelen)`. If the record's `compresstype` (`rec+0x3c`) ≠ 0 it mallocs a temp, reads the compressed blob, calls `CCompressor_Decompress(temp, 0, len, 0)` in **size-query mode** to get the uncompressed size, allocates that size in the resource zone (tag 0xc), then calls `CCompressor_Decompress(temp, dst, len, 1)` to fill it. If `compresstype == 0` it reads `filelen` bytes straight into the buffer.

## Compression (`CCompressor`, `vpack.cpp:736-912`)

> The codec and the size gate are specified, with worked examples, in `rle-codec.md`; `src/asset/vpk.c`
> is written from that note.

Only `.SFD` and `.TEX` files are compressed, and only when the result beats 25% (`vpack.cpp:373-375`, `410-420`). All other types are stored verbatim.

Compressed stream layout (written by `Compress`, `vpack.cpp:770-863`):

```
[0] sentinel byte (0..7)
[1] marker byte = 1
[2..5] dword uncompressed size
[6..] RLE runs
[.] terminator byte 0x97
```

- **Sentinel** = the least-frequent 5-bit bucket `input[i]>>5` over 8 buckets (`ChooseSentinel`, `vpack.cpp:736-765`).
- **Run encoding:** a run of `count` copies of `value` is `(sentinel<<5)+count` followed by `value` (2 bytes); runs are capped at 31 (`vpack.cpp:798-807`). A literal byte is emitted as itself; a literal whose high 3 bits equal the sentinel must be escaped as a 1-length run (`vpack.cpp:812-821`).
- **Decompress** validates `sentinel<=7`, `input[1]==1`, and trailing `0x97`, and that exactly `oSize` bytes are produced (`vpack.cpp:865-912`).
  > **2026-11-29 — `confirmed` at the binary level.** The in-engine decompressor is `CCompressor_Decompress` = `FUN_0046fcb0` in `tnp.exe`, **byte-identical** to `vpack.cpp:865-912`: `sentinel = in[0]` with `sentinel < 8`; `in[1] == 1` marker; `oSize = *(int*)(in+2)`; 4th arg `== 0` returns `oSize` (size-query mode); cursor starts at **6**; a run is `(sentinel<<5)|count` followed by `value` (count = `b & 0x1f`); a literal is any byte whose high 3 bits ≠ sentinel; terminator `in[cursor] == 0x97` with output ending at `out+oSize`. Evidence: `loader-validation.md` §2.3.
- `List` reads the uncompressed size as a dword at `filepos+2` for compressed entries (`vpack.cpp:718-719`).

## Contents observed in TNP

- `TNP.VPK` (2169 entries) and `MAPS.VPK` (23 entries) extracted and offset-validated (PROJECT-SPEC §1.4).
- Textures + palette stored in VPK; MIP textures have no embedded name (`VPK2WAD.TXT`).
- Sound effects are raw RIFF/WAVE blobs embedded in the VPK; the wav-extractor finds them by scanning for `WAVEfmt` and back-tracking 7 bytes to the `RIFF` header (`Program.cs:50-72`). This confirms sound blobs are uncompressed PCM/WAV and contiguous.

## Open questions

- Exact set of file extensions present in TNP.VPK vs MageSlayer (`.SFD`/`.TEX` are the compressible set here; TNP may add others). Raise confidence by enumerating `unpacked/TNP` extensions against the index.
- Whether any shipped TNP pack uses `compression==1`. Check the header byte of each shipped `.VPK`.
