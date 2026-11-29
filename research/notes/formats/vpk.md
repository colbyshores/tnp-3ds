# VPK — Vampire PacK (game resource container)

**Status:** `confirmed` (format fully implemented in recovered Raven tool source).
**Primary source:** `research/sources/rtsource/vpack/vpack.cpp` (VPACK v2.2, "(c) 1997 Raven Software Corp." — `vpack.cpp:934`).
**Corroborating sources:** `research/sources/vpk2wad/VPK2WAD.TXT` (texture/palette extraction), `research/sources/TakeNoPrisoners_WavExtractor/.../Program.cs` (embedded RIFF/WAVE scan).
**Provenance:** `rtsource.zip` (see `research/notes/sources.md`).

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

## `packindex_t` — 64 bytes (`vpack.cpp:48-54`)

| Off | Size | Field | Notes |
|----:|-----:|-------|-------|
| 0   | 55 | `char name[MAXNAME]` | `MAXNAME`=55 (`vpack.cpp:24`); path uses `\` separators, uppercased via `strupr` (`vpack.cpp:404-408`) |
| 55  | 1  | `char compresstype` | 0 = Stored, 1 = Deflate (RLE, see below); ignored when header `compression==0` (`vpack.cpp:51`, `111`) |
| 56  | 4  | `int filepos` | absolute file offset of the blob (`vpack.cpp:409`) |
| 60  | 4  | `int filelen` | stored (possibly compressed) length (`vpack.cpp:431`, `440`, `455`) |

## Compression (`CCompressor`, `vpack.cpp:736-912`)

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
- `List` reads the uncompressed size as a dword at `filepos+2` for compressed entries (`vpack.cpp:718-719`).

## Contents observed in TNP

- `TNP.VPK` (2169 entries) and `MAPS.VPK` (23 entries) extracted and offset-validated (PROJECT-SPEC §1.4).
- Textures + palette stored in VPK; MIP textures have no embedded name (`VPK2WAD.TXT`).
- Sound effects are raw RIFF/WAVE blobs embedded in the VPK; the wav-extractor finds them by scanning for `WAVEfmt` and back-tracking 7 bytes to the `RIFF` header (`Program.cs:50-72`). This confirms sound blobs are uncompressed PCM/WAV and contiguous.

## Open questions

- Exact set of file extensions present in TNP.VPK vs MageSlayer (`.SFD`/`.TEX` are the compressible set here; TNP may add others). Raise confidence by enumerating `unpacked/TNP` extensions against the index.
- Whether any shipped TNP pack uses `compression==1`. Check the header byte of each shipped `.VPK`.
