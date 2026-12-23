# tools/assets — VPK reader, writer, format validators and authoring tools

Portable C11, no dependencies beyond libc, no bundled game content. Every asset
path is a command-line argument; nothing in `src/` names a file on disk.

```
make                      # build build/vpktool and build/test_core
make test                 # synthetic checks, no assets needed
make asan                 # the authoring and pack tests under address + undefined sanitizers
make author               # made-up inputs -> every tool -> a pack -> the engine's readers
make verify PACK=x.vpk    # decode and re-encode a real pack, compare bytes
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
vpktool pack          <dir> <out.vpk> [--no-compress]
```

`pack` stores every plain file below a directory under its relative path, in the
order of the stored names (upper case, `\` between directories). Files and
directories that start with `.` are left out. Symbolic links and special files
are skipped with a message. It stops at an empty file, at a pack over 2 GB, at
two names that differ only in case, at a file named like a directory, and at a
name that `extract` would refuse. A pack made this way loads in the engine next
to, or in front of, the shipped ones.

`extract` writes only below the output directory. It refuses names that are
absolute, hold a drive letter, a `..`, an empty part, a part that ends in a dot
or blank, or anything but printable ASCII. Of entries that would be one file the
first is written and the others are refused, which is also what the game's lookup
does. A symbolic link below the output directory is never followed, and an
existing file is replaced, not written through. Everything else in the pack is
still extracted; the exit code is then 1. On Windows only the name rules apply.

`EXT` filters are bare extensions (`-e TEX -e SFD`). `validate` decompresses in
memory, so it works on archives whose entries are still RLE-packed — unlike the
extracted trees in `research/bin/`, which can hold still-compressed payloads.

## Authoring tools (`assettool`)

These replace the original tools of PROJECT-SPEC 3.2.4. `assettool` without
arguments lists the commands. Pictures are BMP (1/4/8/24/32 bit, RLE8), PCX
(8 bit, 3x8 bit) or TGA (mapped, grey, 16/24/32 bit, RLE). The originals were
Animator Pro scripts working on the open `.flc`; FLC is not read, so export the
frames first.

A picture whose palette equals the game's keeps its indices. Any other picture
is matched to the nearest palette colour, never to index 0, which is the
transparent one: `-k RRGGBB` (or alpha below half in a 32-bit TGA) selects what
becomes transparent, whatever the palette. `--keep` takes the indices of a foreign
palette as they are.

| original | command | state |
| --- | --- | --- |
| MIPGEN | `mipgen IMAGE OUT.TEX`, back: `tex2img` | done |
| SPRCLIP | `sprclip CLIP.TXT OUT.SFD`, back: `sfd2img` | done |
| SeqMan | `txt2seq IN.TXT OUT.SEQ`, back: `seq2txt` | done; `anims.h` is not written |
| MID2STRM | `mid2strm IN.MID OUT.MDS`, back: `strm2mid` | done; no `-c`, the game refuses such files |
| BSPBIN | `bspbin IN.RA3 OUT.VBM`, back: `vbm2ra3` | done |
| BSP | `bsp IN.RA1 OUT.RA2` | done |
| FACIFY | `facify IN.RA2 OUT.RA3` | done, with simpler lighting (below) |
| all three | `level IN.RA1 OUT.VBM` | the same bytes as the single steps |
| VMDEXP | none | a 3ds Max plug-in; its output, `.ra1`, is the way in: `research/notes/formats/ra1.md` |
| MnuGen | none | not built: neither the source nor the output format is known, and the game reads no `.mnu` (`research/notes/formats/authoring-tools.md` section 5) |

### What has been checked, and what that shows

`make verify` decodes every file of the shipped packs with these tools, encodes
it again and compares bytes. Then `engine_check` loads the pack with the engine's
readers.

```
TEX  container rebuilt from its four mips    1033/1033 identical
TEX  rebuilt from mip 0 alone                213/1033 identical
SFD  through sheet + clip description        650/650 identical
SEQ  through text                            1/1 identical
MDS  through a MIDI file                     21/21 identical
VBM  through .ra3 + .rb3                     23/23 identical
     recomputed mip texels equal: 3758160/3995397
     frames trimmed without loss: 6730/6730, of which trimmed already: 6714
engine loads .TEX 1033/1033   .SFD 650/650   .SEQ 1/1   .MDS 21/21   .VBM 23/23
```

An identical round trip shows that nothing in the shipped files is lost and that
the writer lays a file out as the original did. It does not show that a field
means what these tools say: reader and writer come from one hand, and a shared
misreading would cancel out. In detail:

| line | shows | does not show |
| --- | --- | --- |
| TEX, four mips | offsets and layout | anything about making mips |
| TEX, mip 0 alone | the averaging, against the original's own output | why 820 files differ |
| SFD | layout, the clip-description parser, BMP writer and reader; trimming, checked on the pixels | the `marked` form, tested on made-up pictures only |
| SEQ | the text form holds all of the one shipped file | what flags and types do |
| MDS | layout, block filling, the leftover byte rule | files with stream ids or long events; none ships |
| VBM | the text form holds all of a compiled map | light and geometry; for those see `make demo` |
| engine loads | the engine's checks of size, range and structure pass | how it looks or sounds |

Independent of these tools are the comparison with the original's `DEMO1.VBM`
(below) and one manual run of the port with a made-up level: it loaded, placed the
player and drew the level textured, lit and with shadows. The picture formats were
also checked once against the Pillow library, both ways, on 42 of the shipped
textures (378 of 378 comparisons equal). No picture was compared with the original
game, and no MIDI file was opened in another program.

The 820 textures whose smaller mips differ do so in 5.9 % of all smaller-mip
texels. The likely cause is that MIPGEN averaged with the palette of the
artist's own picture, which is not in the file; no colour weighting tried came
closer than the plain distance used here.

### mipgen

`assettool mipgen [-p PAL] [-k RRGGBB] [--mipN IMG] IMAGE OUT.TEX`. Sides are
powers of two from 8 to 512. Without `-p` the picture's own palette is used for
averaging, as the original did. `--mip1` to `--mip3` replace a computed level by
a drawn one.

### sprclip

A clip description is a text file; `#` starts a comment:

```
image "ball.pcx"               # used by the lines below it
frame 0 0 32 32 15 31          # x y width height, then the anchor inside it
frame 32 0 32 32 15 31 notrim  # keep the transparent border
marked                         # the original's way, one box per picture; see below
```

Transparent borders are cut and the anchor moved with them, so an anchor can
become negative. With `notrim` a frame may be empty. Images are looked up relative
to the description, or by absolute path. `marked` finds the frame in the picture as SPRCLIP did: a
one-pixel box in colour 255, one more such pixel directly below its lower edge
(anchor x) and one directly right of its right edge (anchor y).

### SeqMan text

The original was an editor over a database that does not survive, so this form is
this project's own:

```
seq 4
sound "boing" 5 2 0            # priority, instances, flags (1 = loop)
sheet "ball"                   # sprites\ball.sfd
anim "bounce" loop             # or once, or once 0
  frame "ball" 0 0.1 sound "boing"
  frame "ball" 1 0.1 flags 0x40 type 9
```

`frame` takes a sheet (or `default`), a frame number and seconds. Numbering
follows file order. Where two records share a name, `@N` picks one by number.

The engine ends a chain at any link below 1. `once` writes -1; `once 0` writes 0
and exists because the shipped file uses it. The first animation cannot `loop`, as its
first frame has number 0. A file whose animations are not stored one after the
other is refused.

### mid2strm

Reads format 0 and 1 files with ticks-per-quarter timing; format 2 and SMPTE timing
are refused. SysEx, names, signatures and markers are left out and counted.
`strm2mid` drops stream ids, block limits and the unused third byte of short
messages. Only files that `mid2strm` could have written come back unchanged.

### Levels

```
assettool level -i yard.ra1 pack/maps/yard.vbm
vpktool pack pack yard.vpk
tnp_engine --vpk yard.vpk --vpk TNP.VPK --map maps/yard.vbm
```

Options: `-l N` and `-L N` limit the light samples of a face and of a floor
(1000, which is also the largest found in the shipped maps), `-f X` is FACIFY's own
`-f`, the light multiplier (512), `-i` lights with blended corner normals, `--keep-down` keeps
world faces that look down (dropped by default, since the camera is above),
`-b` prefers an even tree. Texture names in the `.ra1` are file names without
`.tex`. The game draws one texel per unit: of the texture coordinates only the
direction and the offset survive, not the scale.

Where the result differs from the original tools on purpose:

- Polyentity faces stay out of the tree, so world planes do not cut them.
- The light grid is fixed to the texture mapping and faces are cut on it before
  they are lit, so faces that share a mapping read the same samples at a seam.
- Vertex colours average the samples of the faces that meet at the vertex in one
  plane. The original also takes the next ring of faces.
- Oversampling (`-o`), smoothing (`-s`), MEAT mode (`-m`) and `-c` do not exist.
  The two options of `FINAL.BAT` that matter are `-i` and the sample limits.
- Texture vectors are written at unit length and marked `bad` in the `.ra3`, so
  BSPBIN does not scale them again. The `.ra3` carries only what BSPBIN reads.

Limits, most of them the original's:

- Vertices are joined within 1 unit, and a cut leaves a corner that is within 1
  unit of the plane where it is. Surfaces can therefore be up to 1 unit off.
- Gaps on edges are closed only between faces of one plane, and only for vertices
  within 0.01 unit of the edge. Elsewhere a hairline can show.
- A cut may leave a thin triangle; it is kept so that no hole opens, and usually
  merges with its neighbour. Finished faces under 0.1 square unit are dropped.
- Planes and nodes are searched one by one, so time grows with the square of the
  level. `DEMO1` takes about a second; a hostile file near the limit of a million
  triangles would run for hours.
- A level without a start spot compiles.

The one level that survives in source form, MageSlayer's `DEMO1.RA1`, with its
original compilation `DEMO1.VBM` (`make demo DEMO1=/dir/with/both`):

```
A: 6137 faces, 6053 lit, 754144 light samples, 2453 nodes, 39 polyentities
B: 6643 faces, 6643 lit, 801677 light samples, 3237 nodes, 39 polyentities
key/value section identical: True
actor section identical:     True
same texture names:          True
points: 6053 on both, 6053 of them with the same texture, 0 only in A
light (0-255): median difference 0.0, mean 3.1, within 2 at 91.4 %, within 8 at 94.0 %
```

A is this chain, B the original's. The unlit faces in A are those of `nodraw`
objects; the version that made B did not know the key. `DEMO1.VBM` itself goes
through `vbm2ra3` and `bspbin` unchanged.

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

`test_core` reports `167 checks, 0 failures`. Built with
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
- The compressor refuses an empty input: the original codec cannot round-trip a
  zero-length stream. The container can hold an empty entry, and `repack` keeps
  one; `pack` does not make them.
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
src/assettool.c                CLI of the authoring tools
src/safepath.*                 entry names as paths below a directory
src/common.*   src/image.*     buffers, text lines; BMP, PCX, TGA and palettes
src/mipgen.*   src/sprclip.*   .TEX, .SFD
src/seqman.*   src/mid2strm.*  .SEQ, .MDS
src/tri.*      src/geom.h      the level text format; vectors
src/bsp.*      src/facify.*    .ra1 to .ra2; merging and lighting
src/level.*                    a compiled level: .ra3 + .rb3 and .VBM, both ways
tests/test_core.c              synthetic unit tests (no assets)
tests/test_author.c            the same for the authoring tools, with corrupted input
tests/run_pack_tests.sh        pack and extract against hostile names and links
tests/engine_check.c           loads a pack with the engine's own readers
tests/run_author_tests.sh      new content end to end
tests/compare_levels.py        two compilations of one level, side by side
tests/run_asset_tests.sh       asset oracles: validate, byte-exact repack, extract
```
