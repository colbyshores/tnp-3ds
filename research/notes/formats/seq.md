# SEQ — Vampire Animation Sequence (`anims.seq`)

**Status:** `confirmed` — header, all four tables, and the frame→`.SFD` indexing validated against (1) the **consumer** loader and playback functions in `tnp.exe` (`seq_man.c`), and (2) full parse of both shipped copies (demo `Anims.seq` 81,095 B and retail `ANIMS.SEQ` 123,444 B, both v4) with every index in range and animations walking cleanly to their `.SFD` frames.
**Consumer evidence:** `research/bin/tnp_z_extract/tnp.exe` (image base `0x400000`), decompiled at `~/tools/ws/tnp_analysis/decomp/`. Source file string `"seq_man.c"` at VA `0x0051809c`; file name `"anims.seq"` at `0x00518090`; version-check string `"MisMatched Sequence file versions! (%d != %d)"` at `0x00518060`. Key functions: `FUN_004754d0` (SEQ loader/init), `FUN_004757d0` (find anim by name), `SEQ_SetState` `0x00475910`, `SEQ_SetStateAtEquivFrame` `0x00475a30`, `SEQ_PlaySounds` `0x00475b60`, `FUN_00475820`/`FUN_00475850` (frame→sfd lookup), `FUN_00475ae0` (advance frame).
**Producer:** *SeqMan* (`TOOLS.DOC`: "SeqMan … anims.seq, anims.h … List and define properties for sounds. Create animations."). SeqMan binary not recovered; layout recovered from the consumer.
**Provenance:** `mtools` (`TOOLS.DOC`), `validation.md` §5.4 (magic/version).
**Method:** throwaway Python under `/tmp/kilo/`. All game data read-only.

---

## 0. What `.seq` is

`anims.seq` is the engine's **animation + asset registry**: it names every sprite sheet (`.sfd`), every sound (`.wav`), and every named animation, and it defines each animation as a **singly-linked list of frame records**, where each frame points at a specific frame of a specific `.sfd`. It is the missing link between `.SFD` frames and named animations that `sfd.md` §7 left open.

There is exactly **one** `.seq` shipped (`ANIMS.SEQ`, stored/uncompressed in the VPK; `validation.md` §0). The whole file is loaded into memory once (`FUN_004754d0` reads it via the resource manager and parses it in place; the in-memory blob is byte-identical to the file).

---

## 1. File layout

```
[ SEQ header (13 × int32 = 52 B) ]
[ sound name table  (sndCount records) ]   each: name\0 + 3 param bytes
[ sfd   name table  (sfdCount  records) ]  each: name\0
[ precache/frame table (precacheCount records, stride 24) ]   <-- the animation frames
[ anim  name table  (animCount records) ]  each: name\0 + int32 startPrecacheIndex
```

All offsets in the header are **absolute byte offsets from the file start**. All integers little-endian. The four tables are laid out in the order sound → sfd → precache → anim (verified: `sfdOff = sndOff + sndTableSpan`, `precacheOff = sfdOff + sfdSz`, `animOff = precacheOff + precacheCount·24`, `animOff + animSz == filesize`).

### 1.1 Header — 13 int32 (52 bytes)

Evidence: `FUN_004754d0` field reads (`tnp_decompiled.c:98480-98580`), base pointer `DAT_006c9cc0`.

| Off | Size | Type | Field | Evidence (demo / retail observed) |
|----:|-----:|------|-------|----------|
| 0x00 | 4 | `char[4]` | `magic` = `".seq"` | `2E 73 65 71`; both files |
| 0x04 | 4 | `int32` | `version` (engine expects **4**) | `!= 4` → `"MisMatched Sequence file versions!"` (`:98482-98483`); both = 4 |
| 0x08 | 4 | `int32` | `sndOff` — sound name table offset | 52 / 52; `pcVar11 = base+[8]` (`:98487`) |
| 0x0C | 4 | `int32` | `sndCount` — number of sounds | 198 / 397; loop bound `:98494,98518` |
| 0x10 | 4 | `int32` | `sndSize` — demo: name-string bytes without the 3 param bytes of each record; retail: the full table span (corrected 2026-12-23, §5 item 4) | 1523 / 4160; **not read by loader** (see §7) |
| 0x14 | 4 | `int32` | `sfdOff` — sfd name table offset | 2169 / 4212; `pcVar10 = base+[0x14]` (`:98488`) |
| 0x18 | 4 | `int32` | `sfdCount` — number of sprite sheets | 291 / 464; loop bound `:98522,98539` |
| 0x1C | 4 | `int32` | `sfdSize` — sfd name-table byte span | 2180 / 3336; **not read by loader** |
| 0x20 | 4 | `int32` | `animOff` — anim name table offset | 65333 / 101676; `puVar13 = base+[0x20]` (`:98486`) |
| 0x24 | 4 | `int32` | `animCount` — number of named animations | 715 / 999; loop bound `:98542,98557` |
| 0x28 | 4 | `int32` | `animSize` — anim name-table byte span (incl. the int32 ids) | 15762 / 21768; **not read by loader** |
| 0x2C | 4 | `int32` | `precacheOff` — frame/precache table offset | 4349 / 7548; `DAT_0068e58c = base+[0x2c]` (`:98485`) |
| 0x30 | 4 | `int32` | `precacheCount` — number of frame records | 2541 / 3922; loop bound `:98560,98580` |

### 1.2 Sound name table (`sndCount` records @ `sndOff`)

Record = `name\0` + **3 param bytes**. Loader advances `strlen+4` (`:98507-98517`); the 3 bytes are read as `pcVar11[strlen+1..+3]` and passed to `SND_Register(id, resid, b0, b1, b2, name)`.

| Off (rel.) | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| 0 | `len+1` | `char[]` | `name\0` — sound base name (loaded as `sounds\<name>.wav`) | `:98498` `"sounds\%s.wav"` |
| len+1 | 3 | `byte[3]` | sound params (volume / attenuation / flags — semantics not resolved) | `:98508-98515`; demo first record `swim2\0 05 05 02` |

Demo observed: `swim2\0 05 05 02`, `cr_bit\0 05 05 02`, `cr_chrg3\0 05 05 02`, … (198 records, tiles exactly to `sfdOff`).

### 1.3 SFD name table (`sfdCount` records @ `sfdOff`)

Record = `name\0` only. Loader advances `strlen+1` (`:98537`), builds `sprites\<name>.sfd`, resolves it to a resource id, stores `{resid, nameptr}` in an 8-byte `sfdHdr` array (`:98524-98527`).

| Off (rel.) | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| 0 | `len+1` | `char[]` | `name\0` — sprite sheet name (loaded as `sprites\<name>.sfd`) | `:98525` `"sprites\%s.sfd"` |

Demo observed: `Flakjak`, `Heatarmr`, `Expl_1`…`Expl_6`, `Fragsmk`, `Fx`, `Implsn`, `Kick`, … (291 records).

### 1.4 Precache / frame table (`precacheCount` records @ `precacheOff`, stride 24)

This is the **animation frame array**. Each 24-byte record is one frame of one animation. Field reads from `FUN_00475820` (`:98652-98653`), `FUN_00475850` (`:98675-98676`), `SEQ_SetStateAtEquivFrame` (`:98786`), `SEQ_PlaySounds` (`:98901-98908`), `FUN_00475ae0` (`:98835`), and the loader's sprtype remap (`:98570-98577`).

| Off | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| +0 | 4 | `int32` | `sfdIndex` — index into the SFD name table; **−1 = `default.sfd`** | loader `:98563-98569` (−1→`default.sfd`, else `sfdHdr[idx]`); `FUN_00475820` returns it as the sprite |
| +4 | 4 | `int32` | `frameIndex` — frame index **within that `.sfd`** | `FUN_00475820` returns it; `FUN_00475850` `getFrame(sfdData, +4)` at `seq_man.c:0xb1` (`:98676`) |
| +8 | 4 | `int32` | `soundId` — sound to trigger on this frame; **−1 = none** | `SEQ_PlaySounds`: `if (+8 >= 0) play sound (+8)` (`:98901-98906`) |
| +12 | 4 | `int32` | `next` — precache index of the next frame; **−1 = end/loop** | `FUN_00475ae0` advance (`:98835`); `SEQ_SetStateAtEquivFrame` walks `+12` (`:98786`) |
| +16 | 4 | `float` | `duration` — seconds this frame is shown | `SEQ_SetState` timing `*(float*)(+0x10)*…` (`:98722`); demo values 0.01…0.1 |
| +20 | 4 | `int32` | render flags: **low 16 bits** = render flag bits; **high 16 bits** = `sprtype` index (0..14) remapped via a 15-entry table at VA `0x00517fd0` | loader reads `short@+0x16` (high word), maps if `<0xf` (`:98570-98577`); table = `[0,0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,8,9,0xa,0xb,0xc,0xd,0xe]` |

Demo sprtype census (high word): mostly 0; low-word flag values seen: 0, 2, 4, 16, 64, 66, 80, and combined like `0x90002`, `0xb0000`.

### 1.5 Anim name table (`animCount` records @ `animOff`)

Record = `name\0` + **int32 `startPrecacheIndex`**. Loader advances `strlen+5` (`:98553-98554`), stores `{nameptr, startPrecacheIndex}` in an 8-byte `animHdr` array.

| Off (rel.) | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| 0 | `len+1` | `char[]` | `name\0` — animation name (case-insensitive lookup) | `FUN_004757d0` `__strcmpi` over `animHdr` (`:98634`) |
| len+1 | 4 | `int32` | `startPrecacheIndex` — first frame record of this animation | `SEQ_SetState`: `curFrame = animHdr[i].id` (`:98720`); ids range 0..precacheCount−1 |

Demo observed: `-NIL-`→0, `I_body_armor`→1, `I_energy_armor`→2, `I_flak_jacket`→3, … (715 records).

---

## 2. The `.SEQ` → `.SFD` indexing answer

**An animation is a singly-linked list of precache frame records.** Resolution:

```
animName --(FUN_004757d0, case-insensitive)--> animIndex
animIndex --animHdr[].startPrecacheIndex--> precache[i0]
precache[i]:  sfdIndex  -> sfdHdr[sfdIndex] -> sprites\<name>.sfd   (−1 => default.sfd)
              frameIndex -> frame frameIndex inside that .sfd        (sfd.md layout)
              next       -> precache[next]  (−1 => end of animation)
              duration   -> seconds to hold this frame
              soundId    -> sound to fire on this frame (−1 => none)
```

`FUN_00475850` (`seq_man.c:0xb1`) is the concrete frame fetch: it takes the resource id stored at `precache[i].+0`, gets the `.sfd` blob, and returns frame `precache[i].+4` from it. `FUN_00475820` exposes the pair `(sfdIndex, frameIndex)` directly. So **frame N of a `.SEQ` animation = frame `frameIndex` of the `.sfd` named by `sfdHdr[sfdIndex]`**, and the frame sequence is followed through the `next` links. This closes `sfd.md` open-question #1 (frame→animation indexing lives in `.SEQ`, not in `.SFD`).

### 2.1 Fully decoded animation — demo `Anims.seq`, anim `pdd_flak_jacket`

`animHdr['pdd_flak_jacket'].startPrecacheIndex = 6`. Walking `next`:

```
pc[6]  sfd=0(Flakjak) frame=0  next=7  dur=0.1  sprtype=0
pc[7]  sfd=0(Flakjak) frame=1  next=8  dur=0.1  sprtype=0
pc[8]  sfd=0(Flakjak) frame=2  next=9  dur=0.1  sprtype=0
pc[9]  sfd=0(Flakjak) frame=3  next=10 dur=0.1  sprtype=0
pc[10] sfd=0(Flakjak) frame=4  next=11 dur=0.1  sprtype=0
pc[11] sfd=0(Flakjak) frame=5  next=12 dur=0.1  sprtype=0
pc[12] sfd=0(Flakjak) frame=6  next=13 dur=0.1  sprtype=0
pc[13] sfd=0(Flakjak) frame=7  next=14 dur=0.1  sprtype=0
pc[14] sfd=0(Flakjak) frame=8  next=15 dur=0.1  sprtype=0
pc[15] sfd=0(Flakjak) frame=9  next=16 dur=0.1  sprtype=0
pc[16] sfd=0(Flakjak) frame=10 next=17 dur=0.1  sprtype=0
pc[17] sfd=0(Flakjak) frame=11 next=18 dur=0.1  sprtype=0
... (16 frames total, frames 0..15 of sprites\flakjak.sfd at 10 fps)
```

### 2.2 Fully decoded animation — retail `ANIMS.SEQ`, anim `pdd_bodyarmor`

```
pc[6]  sfd=0(Bodyarm) frame=0  next=7  dur=0.1
pc[7]  sfd=0(Bodyarm) frame=1  next=8  dur=0.1
... frames 0..15 of sprites\bodyarm.sfd at 10 fps (16 frames)
```

### 2.3 Frame with a sound trigger — demo `pc[39]`

`sfd=5 frame=1 soundId=50 next=40 dur=0.1 sprtype=0x90002` — on this frame the engine fires sound id 50 (index into the sound name table) via `SEQ_PlaySounds`.

---

## 3. Census

| Metric | demo `Anims.seq` | retail `ANIMS.SEQ` |
|---|--:|--:|
| size (B) | 81,095 | 123,444 |
| magic / version | `.seq` / 4 | `.seq` / 4 |
| sounds | 198 | 397 |
| sfd sheets | 291 | 464 |
| frame records | 2,541 | 3,922 |
| named animations | 715 | 999 |
| `precacheOff + count·24 == animOff` | ✓ | ✓ |
| `animOff + animSize == filesize` | ✓ | ✓ |
| sfdIndex out of range (≠−1) | 0 | 0 |
| `next` out of range (≠−1) | 0 | 0 |
| frameIndex ≥ that sfd's frameCount (name-matched sample) | 0 | 0 |

---

## 4. Confidence per claim (§0.4)

| Claim | Confidence | Basis |
|---|---|---|
| `.seq` = animation + sfd + sound registry, single shipped file | **confirmed** | loader `FUN_004754d0` + both shipped files parse |
| Header 13 int32; magic `.seq`, version 4 | **confirmed** | `:98480-98485` + version check string |
| Sound record = `name\0` + 3 param bytes | **confirmed** | loader advance `strlen+4` (`:98517`) + tiling |
| SFD record = `name\0` | **confirmed** | loader advance `strlen+1` (`:98537`) + tiling |
| Anim record = `name\0` + int32 startPrecacheIndex | **confirmed** | loader `:98553-98555` + `SEQ_SetState` `:98720` |
| Frame record stride 24; `+0`=sfdIndex, `+4`=frameIndex | **confirmed** | `FUN_00475820`/`FUN_00475850` (`:98652-98676`) |
| `+12` = next-frame link (−1 = end) | **confirmed** | `FUN_00475ae0` `:98835`, `SEQ_SetStateAtEquivFrame` `:98786` |
| `+16` float = frame duration | **confirmed** | `SEQ_SetState` timing `:98722` |
| `+8` = per-frame sound id (−1 = none) | **confirmed** | `SEQ_PlaySounds` `:98901-98906` |
| `+20` render flags; high word = sprtype index remapped via `0x00517fd0` | **probable** | loader `:98570-98577` + table read; exact render-flag bit meanings not traced |
| Animation = linked list of frame records → `.SFD` frames | **confirmed** | end-to-end decode of demo+retail animations |
| `sndSize`/`sfdSize`/`animSize` header fields | **probable** | values match name-pool / table-span; **not read by loader** |

---

## 5. Open questions

1. **Sound param bytes — RESOLVED 2026-12-04.** The 3 bytes after each sound name (`05 05 02` in the demo) are the three variadic arguments to `SND_Register(index, resid, p0, p1, p2, name)` at the loader call site (decomp `tnp_decompiled.c:106894`). `SND_Register` stores them at `SoundRecord` `+0x04` (priority, 1–10), `+0x05` (instanceCount, forwarded to `DS_LoadSound`) and `+0x07` (flags; only bit0 is read, as `loop`) (decomp `tnp_decompiled.c:108095`). Retail distribution confirms the ranges: p0 1–10, p1 1–5, p2 ∈ {0,1,2,3} with bit0 distinguishing loop. The earlier "volume / attenuation / channel / flags" reading is superseded.
2. **Render-flag bits in `+20` low word.** Values 0,2,4,16,64,66,80 and combined high/low (`0x90002`, `0xb0000`) map to sprite render modes; the blitter dispatch that consumes them is not traced. The 15-entry sprtype table (`0x00517fd0`) values `0x48..0x4e` are ASCII 'H'..'N' — likely render-mode enum tags.
3. **`+8` vs `+12` interaction.** `+8` is a sound id and `+12` is the next-frame link; a frame can carry both. Whether `+8` can also encode a "loop back" or branch (distinct from `+12`) is untested.
4. ~~**Header size fields.**~~ Resolved 2026-12-23 (`authoring-tools.md` section 3): in the shipped file `sndSize` is the full span of the table, parameter bytes included (4160 = `sfdOff` 4212 - `sndOff` 52), like `animSize`. Only the demo's file has the smaller figure. The loader ignores the fields; a reader should use offset and count.
5. **SeqMan producer.** SeqMan's binary/source was not recovered; the `.h` ("anims.h") companion mentioned in `TOOLS.DOC` does not ship.
