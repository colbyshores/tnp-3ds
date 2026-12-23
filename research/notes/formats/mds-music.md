# `.MDS` — verdict: Microsoft `mid2strm` RIFF/MIDS MIDI stream (loaded by `tnp.exe`)

**Date:** 2026-11-29
**Scope:** settle the open `.MDS` question from `mtools-findings.md` §8 / §10 (#1, #2, #5).
**Evidence standard:** PROJECT-SPEC §0.4. Confidence vocabulary `confirmed` / `probable` / `hypothesis`.
**Companion:** `analysis/audio-subsystem.md` (the playback path that consumes `.MDS`).

---

## 0. Headline verdict

`.MDS` is **not** a flat struct, **not** a Standard MIDI File, and **not** a multi-song bank. It is a
**Microsoft "MIDI Stream" container**: a `RIFF`/`MIDS` wrapper with exactly two chunks — a 12-byte
`fmt ` format descriptor and a `data` chunk holding a **block-framed Windows MIDI event stream** —
produced by `MID2STRM.EXE` from a Standard MIDI File, and **loaded and played by `tnp.exe` itself**
via the WinMM MIDI streaming API (`midiStreamOpen`/`midiStreamOut`).

Confidence: **confirmed** — established four independent ways (§1–§5): exhaustive RIFF parse of all
21 shipped files, the producer tool's own strings, the consumer loader in the binary, and the
`TEXT/MUSIC.TXT` song table that names the files.

The prior pass's "repeating 12-byte record with ~30 % invalid status nibbles" was a **framing
misread**: it strode a fixed 12 bytes through a structure that is actually an 8-byte block header
followed by a variable-length MIDI payload (§4). There is no flat 12-byte record.

---

## 1. RIFF chunk tree — all 21 shipped `.MDS` (confirmed)

Parsed every `.MDS` in `unpacked/TNP/` (`DEFAULT.MDS` + `MUSIC/*.MDS`, 21 files, 944,372 B total).
**Every file has the identical top-level shape:**

```
RIFF <size> MIDS
  fmt  <12>          (identical bytes in all 21)
  data <size-40>     (the MIDI stream)
```

- Chunk-ID census across all 21 files: `{fmt: 21, data: 21}` — **no other chunk IDs, no LIST, no
  nesting, no `MThd`/`MTrk` anywhere** (re-confirms `mtools-findings.md` §8 and `validation.md` §5.3).
- `fmt ` size is **12** in all 21 (not the 16 of a GUID/WAVEFORMATEX).
- `data` size = filesize − 40 (40 = 12 RIFF hdr + 8 fmt hdr + 12 fmt body + 8 data hdr).

Per-file table (size / `data` size / block count `n` read from `data[0]`):

| file | filesize | data | n (blocks) |
|---|--:|--:|--:|
| DEFAULT.MDS | 39,292 | 39,252 | 10 |
| MUSIC/ALAMO.MDS | 39,292 | 39,252 | 10 |
| MUSIC/BAMC.MDS | 52,396 | 52,356 | 13 |
| MUSIC/CAMPUS.MDS | 39,808 | 39,768 | 10 |
| MUSIC/CATHEDRL.MDS | 43,260 | 43,220 | 11 |
| MUSIC/COLOSSUS.MDS | 42,708 | 42,668 | 11 |
| MUSIC/COMPANY.MDS | 41,184 | 41,144 | 11 |
| MUSIC/DISTRICT.MDS | 34,292 | 34,252 | 9 |
| MUSIC/DOME.MDS | 38,788 | 38,748 | 10 |
| MUSIC/DOWNTOWN.MDS | 39,292 | 39,252 | 10 |
| MUSIC/LABS.MDS | 36,488 | 36,448 | 9 |
| MUSIC/MALL.MDS | 54,960 | 54,920 | 14 |
| MUSIC/MDEPOT.MDS | 41,700 | 41,660 | 11 |
| MUSIC/MISCTRL.MDS | 50,536 | 50,496 | 13 |
| MUSIC/NUCLEAR.MDS | 62,668 | 62,628 | 16 |
| MUSIC/PRISON.MDS | 65,284 | 65,244 | 16 |
| MUSIC/PROVING.MDS | 45,476 | 45,436 | 12 |
| MUSIC/RIVERWLK.MDS | 31,548 | 31,508 | 8 |
| MUSIC/SEWERS.MDS | 46,688 | 46,648 | 12 |
| MUSIC/TRANSITM.MDS | 40,876 | 40,836 | 10 |
| MUSIC/ZOO.MDS | 57,836 | 57,796 | 15 |

`n` ranges 8–16; `data` size ≈ `n·4100` minus the tail shortfall (§4). Demo `default.mds`
(65,284 B) and `music/downtown.mds` (39,292 B, byte-identical to retail `DEFAULT.MDS`) share the
same shape (`demo-samples.md` §8).

---

## 2. `fmt ` chunk layout (confirmed)

The 12 `fmt ` bytes are **identical in all 21 files**:

```
80 01 00 00 | 00 10 00 00 | 00 00 00 00
```

Three little-endian dwords, decoded against the consumer `MID_LoadMDS` (`0x4a94a0`, §5):

| dword | value | meaning | evidence |
|---|--:|---|---|
| `fmt[0]` @0 | `0x180` = **384** | SMF **time division** (delta ticks per quarter note) | loader copies it to `DAT_006985f8`; play path sets `MIDIPROP_TIMEDIV` `dwFormat = DAT_006985f8 & 0xffff` = 384 (`midiStreamProperty`, `0x80000001` = `MIDIPROP_SET\|MIDIPROP_TIMEDIV`). 384 is the canonical SMF PPQ. |
| `fmt[1]` @4 | `0x1000` = **4096** | per-block **buffer capacity** | loader allocs `n·(fmt[1] + 0x40)` bytes tagged `"midistream"`; each `MIDIHDR.cbBuffer` sized from it. Matches `MID2STRM`'s `"maximum configured buffer size is %lu"`. |
| `fmt[2]` @8 | `0` | **flags**, bit0 = compressed | loader tests `(fmt[2] & 1)` → logs `"Compressed streams not supported\n"`. Bit0 is the `mid2strm -c` "No-stream-id compression" flag (§3). All shipped files have it clear. |

This is **not** a GUID and **not** a `WAVEFORMATEX` — the earlier "GUID-shaped header" reading in
`mtools-findings.md` §8 was the `{384, 4096, 0}` triple misread as `{n,0,0x0FFC,…}`. (The `0x0FFC`
the prior pass saw at `data+8` is the first **block** size, §4, not part of `fmt`.)

---

## 3. Producer: `MID2STRM.EXE` (confirmed)

`research/sources/mtools/MID2STRM.EXE` (Microsoft, PE32 console, ts 1996-08-28, linker 3.10,
26,112 B). Its own strings pin the conversion:

- Banner: `Midi to Stream Conversion Utility (C) Microsoft 1995`.
- Usage: `Format is mid2strm [-c] infile outfile`; `-c  No-stream-id compression`.
- **Input** = Standard MIDI File: strings `MThd`, `MTrk`, `MIDI file is corrupt!`,
  `pMe->abEvent[0] == MIDI_META`, `pMe->cbEvent == 3`, `NOTE: Ignoring SysEx for now.`
- **Output** = the RIFF/MIDS container: strings `RIFF`, `MIDS`, `fmt `, `data`.
- Internal source path `..\mid2strm.c`; assertion `cbUncompressed >= cbNeeded` (the `-c` path).

So `MID2STRM` reads an `.mid` (SMF, `MThd`/`MTrk`) and emits `RIFF/MIDS` — it **strips the SMF
framing and re-encodes the track events as a delta-time MIDI stream** in the `data` block records,
carrying the SMF time division into `fmt[0]`. The `-c` flag compresses the per-block stream-ids
away (setting `fmt[2]` bit0), which `tnp.exe` refuses to play. This matches the asset pipeline in
`mtools-findings.md` §0 (`MIDI (.mid) ──MID2STRM.EXE──▶ .MDS`).

---

## 4. `data` chunk layout — the block-framed MIDI stream (confirmed)

> **Corrected 2026-12-23** (`authoring-tools.md` section 4, measured on all 21 files). The first
> word of a block is not a stream id. It is the time in ticks at which the block begins, and
> equals the running tick count in every block. The payload is no longer open: 12-byte events
> `{u32 delta, u32 stream id, u32 event}`, where the top byte of `event` is 0 for a MIDI message
> and 1 for a tempo. The stream id lives in the event. So the "12-byte record" of an earlier pass
> was right about the size and wrong only in starting at the block header. Read `streamId` below as
> `start`.

`data` is **not** a flat record array. Layout:

```
data:
  u32 blockCount                       ; = n (§1)
  repeat blockCount times:
    u32 streamId                       ; per-block stream id (mid2strm -c removes these)
    u32 size                           ; payload length (0x0FFC = 4092 for full blocks)
    u8  payload[size]                  ; Windows MIDI stream: [u32 delta][midi bytes]…
```

Evidence (loader `MID_LoadMDS` `0x4a94a0`, §5): it reads `blockCount = data[0]`, then walks records
at `data+4`, taking `size = rec[1]` and payload at `rec+2`, advancing `rec = payload + size`. The
`streamId` (`rec[0]`) is read but **not used** by the game (it only matters to `-c`).

This explains every anomaly the prior pass hit:

- **`0x0FFC` every 4100 bytes** = block stride `8 (header) + 4092 (payload) = 4100`; `0x0FFC` is the
  per-block `size`. `DEFAULT.MDS`: 9 full blocks (9·4100 = 36,900) + tail block of `39,252 − 36,900
  = 2,352` (header 8 + payload 2,344). Arithmetic exact.
- **"12-byte record, ~30 % invalid status nibbles"** = the prior pass strode a fixed 12 bytes
  through `streamId(4)+size(4)+payload`, so most "records" landed mid-payload on MIDI data bytes,
  which are not status bytes. There is no 12-byte struct; the header is 8 bytes and the payload is
  variable.
- The payload itself is the standard WinMM MIDI-stream event encoding (4-byte delta then the MIDI
  message), which is exactly what `midiStreamOut` consumes verbatim — the game copies each block
  payload into a `MIDIHDR` and hands it to the driver without parsing individual events.

Confidence: block framing **confirmed** (loader + arithmetic on all 21 files). Per-event delta/MIDI
encoding inside a payload is **probable** (standard WinMM stream format; not byte-decoded event by
event — not needed, the driver parses it).

---

## 5. Does `tnp.exe` load `.MDS`? — YES (confirmed)

Decisive. The loader and full play path are in the binary (addresses are module-relative, ImageBase
`0x400000`; see `analysis/audio-subsystem.md` for the wider map).

1. **Song table from `TEXT/MUSIC.TXT`** (`MID_InitMusic` region, `0x4174b0`): `PushScript("text\\music.txt")`
   parses `songNum  cdTrack  "midifile"` lines into `struct { char* midifile; int cdTrack; }
   songTable[128]` (`DAT_006e9040` / `DAT_006e9044`), tagged `"midi"`. The shipped
   `unpacked/TNP/TEXT/MUSIC.TXT` maps e.g. `3 4 "downtown"` — i.e. song 3 → CD track 4 →
   `downtown.mds`. Header comment: *"these map song nums used in scripts to midi files and CD Tracks"*.
2. **Path build + play** (`MID_PlaySongNet` `0x41b010`, and local `playMusic`→`0x479290`): looks up
   the song, `sprintf(DAT_006e8fc0, "MUSIC\\%s", midifile)`, then calls `MID_PlayFile`
   (`0x4a98f0`) when `midi_active`≠0 (and `CD_Play(cdTrack)` when `cd_active`≠0).
3. **`MID_PlayFile` `0x4a98f0` / `MID_PlayCurrent` `0x4a8010`**: append `"mds"`, open+read the file
   (`FUN_0046f6f0`/`FUN_0046fd50`), `midiStreamOpen(..., callback 0x4a8f10, CALLBACK_FUNCTION)`,
   `midiOutReset`, then `MID_LoadMDS`, then `midiStreamProperty(MIDIPROP_TIMEDIV, fmt[0])`, then for
   each `MIDIHDR`: `midiOutPrepareHeader` + `midiStreamOut`, then `midiStreamRestart`.
4. **`MID_LoadMDS` `0x4a94a0`** (the parser): checks `*buf == 'RIFF'`; on mismatch logs
   `"Invalid MDS file!\n"`; reads `fmt`/`data` per §2/§4; rejects `fmt[2]&1` with
   `"Compressed streams not supported\n"`; builds the `MIDIHDR` linked list tagged `"midistream"`.

The presence of the loader, the `"Invalid MDS file!"`/`"Compressed streams not supported"` strings,
the `MUSIC\%s` path builder, and the `MUSIC.TXT` mapping together make this **confirmed**, not
hypothesis. The `mtools-findings.md` §10 open questions #1/#2/#5 are resolved: the loader is traced,
the container is characterised, and the files are genuinely consumed (not MageSlayer leftovers).

**Playback device:** WinMM MIDI streaming to a `HMIDISTRM` (device id from `DAT_0051bd98`), i.e. the
system MIDI synth / wavetable (a `midiMap`/soft-synth or hardware MPU-401). No DirectMusic is
imported, so the RIFF/MIDS is parsed by the game and streamed as raw MIDI — it is **not** handed to
a DirectMusic/DMUS object (the `mtools-findings.md` §8 "resembles DMUS_IOID" hypothesis is
**rejected**: the header is `{PPQ, blockSize, flags}`, not a GUID).

---

## 6. Corrections to prior notes

1. **`mtools-findings.md` §8** — "GUID-shaped header `{n,0,0x0FFC,…}`" and "resembles DMUS_IOID":
   superseded. The 16 bytes at `data+0` are `{blockCount, streamId0, size0, …}` (block framing), and
   `fmt` is `{384, 4096, 0}`. No GUID, no DirectMusic.
2. **`mtools-findings.md` §8** — "fmt (size 12)": correct; now fully decoded (§2).
3. **`mtools-findings.md` §10** — open questions #1 (record layout), #2 (RIFF→midiStreamOut), #5
   (are `.MDS` loaded): all **resolved** here.
4. **`validation.md` §5.3** — "`.MDS` = MIDI (RIFF/MIDS)": confirmed and extended (it is specifically
   the `mid2strm` stream container, not a generic SMF-in-RIFF).

---

## 7. Reconstruction constraints (`.MDS` side)

- A reader must accept `fmt` = `{timeDivision, blockSize, flags}` and **reject** `flags & 1`
  (compressed) — or implement `mid2strm -c` decompression to be complete.
- `data` blocks are `8 + size` with `size` up to `blockSize` (4096); the last block is short.
- Each block payload is fed to `midiStreamOut` as one `MIDIHDR`; `MIDIPROP_TIMEDIV` must be set to
  `fmt[0]` (384) before streaming so delta times are interpreted as PPQ ticks.
- MIDI device is opened with a `CALLBACK_FUNCTION` callback (`0x4a8f10`) that services `MOM_DONE` to
  requeue finished headers (streaming pump). A reconstruction needs an equivalent requeue pump.
- Music is **dual-path**: the same song number maps to both a CD track and a `.MDS`; the engine plays
  whichever of `midi_active`/`cd_active` is enabled (see `analysis/audio-subsystem.md`).

## 8. Open questions

| # | Question | Confidence now | What would raise it |
|---|---|---|---|
| 1 | ~~Per-event encoding inside a block payload~~ | resolved 2026-12-23, see the note at the top of §4 | - |
| 2 | Exact `MOM_DONE` requeue behaviour at callback `0x4a8f10` | probable | disassemble the callback (Ghidra has it as an unnamed region) |
| 3 | Whether any `.MDS` ships with `fmt[2]&1` set (compressed) | confirmed none in the 21 shipped | none needed for shipped set |
