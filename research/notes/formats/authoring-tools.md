# Authoring tools: what the writers must do

Companion to `tools/assets/README.md`. This note holds only what the format notes
did not already say, or said wrongly. (The passages named below as wrong were corrected on 2026-12-23.) "Shipped" means `TC/TNP.VPK` and
`TC/MAPS.VPK`. Checked 2026-12-22 with `make verify`.

## 1. MIPGEN

- Level n+1 is made from level n after its colours were matched to the palette,
  not from the full-size picture.
- A 2x2 block averages only the texels that are not index 0, with truncating
  division, and picks the first palette entry with the least squared RGB
  distance. Entry 0 is black, so a black average selects 0 and is changed to 1.
- With `VAMPIRE.PAL` this gives 213 of 1033 shipped files exactly and 94.06 % of
  the smaller-mip texels. Weighted distances and a 6-bit palette did worse on a
  one in ten sample. The differences gather on a few dark entries (144, 192, 32),
  which fits MIPGEN having read the palette of the source picture; that palette
  is not in the file, so this stays a guess.

## 2. SPRCLIP

- The anchor is taken before the frame is trimmed. `sfd.md` section 1.3 says the
  original only writes anchors that are not negative and so credits the negative
  ones to other tools. That is wrong: trimming moves the anchor past the new edge.
- A frame with no visible pixel becomes one transparent pixel, the lower right
  one of the box. `DEFAULT.SFD` (1x1, anchor -4,-3) is that case.
- 6714 of 6730 shipped frames are trimmed as SPRCLIP trims; 16 keep a clear
  border.

## 3. SEQ

- `sndSize` (header +0x10) in the shipped file is 4160, the full span of the sound
  table with the three parameter bytes of each record. `seq.md` section 1.1 says
  they are excluded, which holds for its demo figures only. The loader ignores
  the field.
- The shipped tables are strictly sequential: animation k starts where k-1 ends,
  and every frame's link is the next record, -1, or the animation's start. The
  text form relies on this and refuses a file where it does not hold.
- The first animation, `-NIL-`, links to frame 0, its own first frame. The engine
  ends a chain at any link below 1, so it plays once.
- Two names occur twice when case is ignored (sound `feet2`, sheet `fx`).

## 4. MDS event stream

`mds-music.md` section 4 leaves the inside of a block open and calls the first
block word a stream id. Measured on all 21 shipped files:

```
block   u32 start      time in ticks at which the block begins
        u32 bytes      at most 4092 = 341 events
        events
event   u32 delta      ticks since the event before, across blocks
        u32 stream id  0; 0xffffffff on the tempo event
        u32 event      top byte 0: MIDI message, status in the low byte
                       top byte 1: tempo, microseconds per quarter
```

- The start word equals the running tick count in every block.
- No file holds a long event, SysEx or a second tempo change. The stream id of a
  later tempo event is therefore an assumption.
- A program change or channel pressure message has one data byte. Its third byte
  is not zero but that of the last message before it that had two. All 21 files
  come back identical under this rule.
- The leftover byte is kept across tracks here. Whether the original does that when
  it merges several tracks cannot be seen in its output alone.
- The end of a track is not stored, so silence after the last event is lost.

## 5. MnuGen

Not built. What is known: `MNUGEN.EXE` 1.2 is a flex-based compiler from `.mtx` to
`.mnu`, "used by MageSlayer" (`TOOLS.DOC`). Its messages name menus, choices,
macros, typed parameters and a "reserved command". No `.mtx` or `.mnu` sample
survives, `tnp.exe` has no loader (`analysis/menu-ui.md` section 3), and the
port's menus are code. A writer would have nothing to be checked against and
nothing to read its output. Recovering the grammar would mean disassembling the
tool; the result would matter only for MageSlayer.

## 6. BSP, FACIFY, BSPBIN

Read from the recovered sources and measured on the 23 shipped maps and `DEMO1`.

### 6.1 The compiled file

- Byte 31 of every texture and dimmer name is 0xcd. BSPBIN copies 31 bytes into
  memory it never clears, and its debug heap filled that memory. Names therefore
  hold at most 30 characters. Written the same way, all 23 maps and `DEMO1.VBM`
  come back byte for byte from their text form.
- Every shipped face flag is one that the `transparency` bits produce, plus
  FLOOR and DISAGREE, which follow from the plane. Bits 0 to 10 give 0x2, 0x4,
  0x80000, 0x800, 0x100000, 0x10000, 0x80, 0x2000000, 0x4000000, 0x8000000 and
  0x1000.
- Face i uses light map i. Equal key/value pairs are stored once, in order of
  first use.
- Faces run clockwise seen from their visible side.
- Light samples stand every 16 units along the texture axes, and the grid begins
  one step before the face. The texture axes are stored at unit length, so the
  scale of a mapping is lost; `originU` and `originV` keep the offset, in repeats.
- A face without a usable mapping or with `lightmap 0` has a 0x0 map, texture 0,
  texture system 0 and vertex colours 1,1,1.
- The largest light map in the shipped maps has 1000 samples, FACIFY's default
  limit. `mtools-findings.md` section 2.4 takes the 384 of `FINAL.BAT` for the
  shipping value. That holds for `DEMO1.VBM` (largest: 384), not for this game.

### 6.2 BSP

- Dropped: edges under 1 unit, area under 1, aspect over 1000, perimeter over ten
  times the area, area over 36,000,000 on lit faces, and world faces with a normal
  z under -0.708 unless `keep_down_faces` is set.
- The winding decides the visible side. 1919 of the 10034 triangles in `DEMO1.RA1`
  wind against the normal the exporter wrote, probably mirrored objects.
- V is stored as 1 - v.
- Everything within 1 unit of a plane counts as on it. A node takes the plane that
  cuts the fewest triangles, then the one that holds the largest area. Faces of
  the texture or type `bsphint` pick planes first and leave no face.
- Difference: a small triangle within 1 unit of a plane that faces another way
  goes to a side. The original moves it onto the plane.
- Difference: `nodraw 0` is off. The original only asks whether the key exists.

### 6.3 FACIFY

- light = |ambient + sum of lights| x 512, each channel cut at 240, kept in 1..255.
- A light gives intensity x color x cos(angle), falling linearly from the first to
  the second `attenuation` distance. A spot light also fades from `hotspot` to
  `falloff`, both full cone angles in degrees; with `aspect` the cone is a
  rectangle about `normal`.
- A face throws a shadow only where its visible side looks at the light, and not
  within 6 units of the lit point.
- A light named `DIM_...` goes into maps of its own, one per face it reaches.
- Faces of one polyentity stand together after all world faces. Pieces with the
  same `name` are one polyentity and the first one's keys are used.
