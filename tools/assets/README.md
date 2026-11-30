# tools/assets — VPK reader, writer and format validators

Portable C11, no dependencies beyond libc, no bundled game content. Every asset
path is a command-line argument; nothing in `src/` names a file on disk.

```
make                      # build build/vpktool and build/test_core
make test                 # 157 synthetic checks, no assets needed
make assets ASSETS=/dir   # oracles against user-supplied .VPK archives
```

## Commands

```
vpktool info          <pack.vpk>
vpktool list          <pack.vpk> [-e EXT]...
vpktool extract       <pack.vpk> <outdir> [-e EXT]... [-n NAME] [-r]
vpktool get           <pack.vpk> <NAME> [-o OUT]
vpktool validate      <pack.vpk> [-e EXT]... [-v]
vpktool validate-dir  <dir> [-e EXT]... [-v]
vpktool repack        <in.vpk> <out.vpk> [--keep-title] [--no-compress] [-v]
```

`EXT` filters are bare extensions (`-e TEX -e SFD`). `validate` decompresses in
memory, so it works on archives whose entries are still RLE-packed — unlike the
extracted trees in `research/bin/`, which can hold still-compressed payloads.

## Verified against real archives

Both archives were supplied as arguments; neither path is compiled in.

| archive | size | entries | validators |
| --- | --- | --- | --- |
| `TNP.VPK` | 31,272,814 B | 2,169 | TEX 1033/1033, SFD 650/650, SEQ 1/1, RPC 2/2 — 1686/1686 |
| `MAPS.VPK` | 48,112,350 B | 23 | VBM 23/23 |

`TNP.VPK` carries 1,184 RLE-compressed entries (590 TEX, 594 SFD); the rest are
stored. `MAPS.VPK` has no compressible extensions, so all 23 entries are stored.

**Repack is byte-exact.** `vpktool repack in.vpk out.vpk --keep-title` reproduces
both archives bit for bit — all 31,133,950 and 48,110,830 payload bytes and the
whole index. Without `--keep-title` the only differing bytes are inside the
34-byte title field, which holds uninitialised stack residue after the NUL in the
originals; the writer zero-pads it. Both archives differ in exactly 11 bytes, all
inside those 34 bytes — and both carry the *same* residue, so the two packs were
written by one run of the original tool.

That byte-exactness is the load-bearing result: the ported codec, the sentinel
choice, the 25 % gate and the index layout all have to be right simultaneously
for it to hold.

`make test` reports `157 checks, 0 failures`. Built with
`-fsanitize=address,undefined` the unit tests and all real-archive paths
(validate, extract, repack) are leak-free and raise no undefined-behaviour
reports.

## Codec notes

The sentinel RLE codec is a port of the recovered original in
`research/sources/vpacksrc/VPACK.CPP`; see the provenance note in `src/vpk.h`.
Three behaviours are load-bearing and are pinned by unit tests:

- The sentinel byte is the *least* populated top-3-bit bucket, ties going to the
  lowest index (`VPACK.CPP:757-763`). A tie over 256 distinct bytes yields 0.
- Compression is applied only to `.SFD`/`.TEX`, and only when it saves strictly
  more than 25 % (`VPACK.CPP:420-421`, integer arithmetic). `.VBM` is stored
  even when its payload is 8192 identical bytes.
- An empty input is refused rather than emitted: the original codec cannot
  round-trip a zero-length stream.

## Correction to the SEQ frame-list rule

`research/notes/formats/seq.md` treats a frame list as a singly-linked chain
ended by `next == -1`. The shipped `ANIMS.SEQ` contradicts that: **207 of its 999
animations are rings** whose last frame points back at the animation's own start
record — that is how a looping animation is stored (`pdd_bodyarmor` is a 16-frame
ring; `-NIL-` is a 1-frame self-loop). The remaining 792 end in `-1`.

The validator now accepts a walk that ends at `-1` *or* returns to its own start,
and rejects anything else — a tail that merges into a foreign ring, or a walk
longer than the table. Under that rule all 999 animations parse cleanly; under the
old rule `ANIMS.SEQ` failed.

## Coverage and limits

Validated structurally: **TEX, SFD, VBM, SEQ, RPC**. Everything else in the
archives (`WAV` 427, `MDS` 21, `TBL` 13, `TXT` 14, `LMP` 3, `AVI` 1, `PAL` 1, `CFG` 1,
`ME` 1, and one extensionless entry) is read, extracted and repacked, but has no
content validator.

- TEX: power-of-two dimensions, four mip offsets, tiling must end exactly at EOF.
- SFD: contiguous frame offsets, final frame ends at EOF.
- VBM: full section walk from the 108-byte header — texture names, KVs, vertices,
  planes, texture systems, faces (variable size from `nVertices`/`nDimmers`),
  BSP, actors, polys, dimmers, lightmaps, dim lightmaps — accounting for every
  byte. `MAPS\COMPANY.VBM` exercises the dimmer and dim-lightmap paths.
- SEQ: table layout arithmetic plus the frame-list rule above.
- RPC: info-table grammar recovered from `PC_LoadObject` (`tnp.exe` `0x4546c0`);
  the walk must land exactly on EOF. `majorVersion` 0 is rejected — the shipped
  objects are 2.17.

The validators are structural, not semantic: they will not tell you a texture is
the wrong one, only that a file cannot be parsed as its extension claims.

## Files

```
src/vpk.h      src/vpk.c        container, RLE codec, reader, writer
src/formats.h  src/formats.c    the five validators
src/vpktool.c                  CLI
tests/test_core.c              synthetic unit tests (no assets)
tests/run_asset_tests.sh       asset oracles: validate, byte-exact repack, extract
```
