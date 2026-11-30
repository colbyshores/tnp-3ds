# tools/assets — VPK reader, writer and format validators

Portable C11, no dependencies beyond libc, no bundled game content. Every asset
path is a command-line argument; nothing in `src/` names a file on disk.

```
make                      # build build/vpktool and build/test_core
make test                 # 167 synthetic checks, no assets needed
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

**Repack is byte-exact, and now measured.** `vpktool repack --keep-title` was run
against both shipped archives and compared with `cmp`:

```
$ vpktool repack --keep-title TC/TNP.VPK  /tmp/kilo/TNP.out.vpk
repacked 2169 entries from TC/TNP.VPK into /tmp/kilo/TNP.out.vpk (verbatim title, SFD/TEX gate compression), 0 failed
$ vpktool repack --keep-title TC/MAPS.VPK /tmp/kilo/MAPS.out.vpk
repacked 23 entries from TC/MAPS.VPK into /tmp/kilo/MAPS.out.vpk (verbatim title, SFD/TEX gate compression), 0 failed
$ cmp /tmp/kilo/TNP.out.vpk  TC/TNP.VPK    # no output, exit 0
$ cmp /tmp/kilo/MAPS.out.vpk TC/MAPS.VPK   # no output, exit 0
```

Both outputs are the same size as their source and `cmp` finds no differing byte
in either: all 31,133,950 and 48,110,830 payload bytes and the whole index
round-trip.

Without `--keep-title` the writer zero-pads the 34-byte title field, which in the
originals holds stack residue after the title NUL. `cmp -l` reports exactly 11
differing bytes per archive, at 1-based offsets 11, 13, 14, 15, 18, 21, 22, 23,
24, 33, 34 — every one inside those 34 bytes, and the repacked byte is `0x00` in
every case. The two archives' title fields are byte-identical to each other
(`cmp -n 34 TC/TNP.VPK TC/MAPS.VPK` is silent), so those 11 bytes really are one
shared residue and dismissing them is correct. What that evidence does *not*
establish is the stronger inference that a single run of the original tool wrote
both packs: identical residue is consistent with that, but a deterministic stack
or a copied header would look the same.

That byte-exactness is the load-bearing result: the ported codec, the sentinel
choice, the 25 % gate and the index layout all have to be right simultaneously
for it to hold.

`make test` reports `167 checks, 0 failures`. Built with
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
- The decoder is **output-driven**, like the original. `CCompressor::Decompress`
  (`VPACK.CPP:865-910`) loops while the *output* pointer is short of
  `sptr + oSize`, then tests `(input[n] != 0x97) || (ptr != sptr + oSize)`. Both
  operands describe the output stream: it never compares the input cursor against
  `iSize`, so bytes stored after the `0x97` terminator are ignored, not rejected.
  An earlier revision of this port required the terminator to be the final stored
  byte and attributed that rule to the original, which does not support it. All
  1,184 compressed entries in the shipped archives do put the terminator last, so
  the two rules agree on real data; the port now follows the original so it cannot
  refuse a pack the original would read.

## The SEQ frame-list rule

`research/notes/formats/seq.md` treats a frame list as a singly-linked chain
ended by `next == -1`. The shipped `ANIMS.SEQ` contradicts that: **207 of its 999
animations are structurally rings** whose last frame points back at the
animation's own start record — that is how a looping animation is stored
(`pdd_bodyarmor` is a 16-frame ring; `-NIL-` is a 1-frame self-link at frame 0).
The remaining 792 end in `-1`.

The engine's own test is `if (next < 1) break;` (`analysis/animation.md:285`), so
`-1` **and** `0` both terminate a chain. Structural self-start is therefore the
wrong classification: frame 0's self-link terminates, and the runtime census is
**206 loops / 793 one-shots**, not 207/792. The validator classifies the way the
engine does and prints the runtime split.

It also proves the partition. Every frame a walk touches is marked in a `visited`
set: a frame reached twice (a tail merging into a foreign ring) fails during the
walk, and any frame left unmarked after all 999 chains is an orphan and fails
too. On retail `ANIMS.SEQ`:

```
ANIMS.SEQ  PASS v4, 397 sounds, 464 sfd sheets, 3922 frame records, 999
animations (793 one-shot, 206 looping), partition 3922/3922 frames visited
exactly once, longest chain 22, name pools 4160/3336/21768
```

The 999 chains partition the 3,922 frame records exactly: no orphans, no sharing.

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
- SEQ: table layout arithmetic, the frame-list rule above, and the exact-once
  partition of the frame table by the animation chains.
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
