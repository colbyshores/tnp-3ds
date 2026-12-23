# Take No Prisoners — Platform Abstraction Layer (PAL)

Phase 3 slice 1 (`docs/PROJECT-SPEC.md` §3.2 item 1). This directory is the
**only** place the engine core is allowed to touch platform APIs. The exit
criterion this design is judged against (PROJECT-SPEC §3.4):

> No platform API outside the PAL; the engine core compiles unmodified for a
> non-Windows target.

Everything here is portable C11. `pal.h` leaks no platform headers.

## Contents

```
src/pal/
  pal.h                 the complete PAL interface (every call cited to a note §)
  desktop/              the desktop backend
    pal_desktop.c       lifecycle, system services, timing, deterministic RNG
    pal_video.c         framebuffer (SDL2) + x87 control-word hook
    pal_audio.c         PCM mixer (SDL2)
    pal_midi.c          MIDI (own synthesiser, common/mds_synth.c)
    pal_cd.c            CD tracks from Music/TrackNN.ogg (SDL2_mixer)
    pal_fs.c            file I/O (POSIX)
    pal_input.c         input (SDL2)
    pal_net.c           transport (BSD UDP, 18-slot vtable)
    pal_avi.c           cutscenes: files and sound for common/avi_play.c
  Makefile              builds libpal.a on Linux
```

## Build

```
cd src/pal
make            # -> libpal.a
make check      # links a tiny driver against libpal.a to prove every symbol resolves
make clean
```

Verified on this host: `gcc (Ubuntu 13.3.0)`, `SDL2 2.30.0`, `SDL2_mixer 2.8.0`,
`make` → `libpal.a` with `-Wall -Wextra` clean, and `make check` prints
`PAL link OK`. The backend also compiles with SDL2/SDL2_mixer **absent** (the
`PAL_HAVE_SDL2` / `PAL_HAVE_SDL2_MIXER` macros are then undefined and those
backends become headless no-ops), so the library always builds.

## Backend choice — why SDL2

The engine is a **software rasteriser** (BSP spans, sprite quads) that writes
8-bit palette indices straight into a surface (renderer.md §4), and a **2-D
DirectSound** mixer (audio-subsystem.md §5). SDL2 is the smallest dependency that
covers both faithfully on a desktop:

- **Framebuffer** — SDL2's `INDEX8` surface + `SDL_Palette` is a direct model of
  the original's palette-indexed DirectDraw primary surface: the rasteriser
  writes `surface->pixels` at `surface->pitch`, and present blits the indexed
  surface to the window with the palette applied. No colour conversion is forced
  on the engine.
- **Audio** — SDL2's audio callback lets the PAL do the real mixing (N mono
  8-bit voices → 16-bit stereo with per-voice gain/pan), which is exactly the
  DirectSound job the original delegated to the API.
- **Input / timing / gamepad** — covered by SDL2 core.
- **File I/O and sockets** — SDL2 deliberately does not do these, so the PAL uses
  POSIX and BSD sockets directly (portable to any POSIX target, and the natural
  seam for a 3DS lwIP/newlib replacement).

Raw X11/Win32 was rejected because it would re-introduce exactly the two-platform
split the PAL exists to remove, and would not give audio/input/gamepad for free.
SDL2 is the standard portable-desktop choice and keeps the engine core
platform-neutral.

## Surface inventory

Each row: the PAL call, the original API it replaces, the Phase 2 note section
that justifies it, and its status in the desktop backend.

### 0. Lifecycle / system

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_Init` / `PAL_Shutdown` | Win32 entry bring-up (WinMain `0x47f7a0`) | renderer.md §2 | impl (SDL_Init) |
| `PAL_FatalError` | `Sys_Error` `0x47f190` (flush + MessageBox + exit) | resource-layer.md §1.4 | impl (stderr + abort; no GUI dialog by design) |
| `PAL_Log` | `Sys_Log` `0x47f210` (console/debug/file) | resource-layer.md §1.4 | impl (SDL_Log) |

### 1. Timing + deterministic RNG

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_Time_Seconds` | `Sys_DoubleTime`; clock `DAT_006bc64c` | renderer.md §2; animation.md §1 | impl |
| `PAL_Time_Milliseconds` | integer clock | renderer.md §2 | impl |
| `PAL_Time_Sleep` | host sleep around the timed loop | renderer.md §2 | impl |
| `PAL_Rand` / `PAL_Srand` | MSVC CRT `rand` `FUN_004aed40` | renderer.md §13.8; animation.md §6.2 | impl (exact MSVC LCG) |

`PAL_Rand` reproduces the MSVC LCG (`seed*0x343fd + 0x269ec3`, `(seed>>16)&0x7fff`)
bit-for-bit so view jitter, light flicker, surface-colour jitter and animation
desynchronisation stay identical across platforms. glibc `rand()` differs, so the
engine core must call `PAL_Rand` and never libc `rand()`.

### 2. Framebuffer (DirectDraw: framebuffer only)

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_Video_Init` / `_Shutdown` | DirectDraw Create + SetCooperativeLevel + primary surface | renderer.md §4 | impl (offscreen-capable) |
| `PAL_Video_ListModes` | `VID_EnumModes` `0x443fc0` | renderer.md §4 | impl |
| `PAL_Video_SetMode` | `VID_SetMode` `0x47e660` | renderer.md §4 | impl |
| `PAL_Video_GetFramebuffer` | primary-surface lock/pointer | renderer.md §4 | impl |
| `PAL_Video_SetPalette` | `IDirectDrawPalette::SetEntries` | PROJECT-SPEC §4.1 colour model | impl |
| `PAL_Video_Update` | present thunk `0x4a47a0` → flip/blit | renderer.md §4 | impl |
| `PAL_Video_ReadPixels` | `M_ScreenShot` `0x43e280` readback | renderer.md §4 | impl |
| `PAL_FpuBeginRender` / `_EndRender` | `VID_BeginFrame` `0x47e360` / `VID_EndFrame` `0x47e380` | renderer.md §3, §13.1 | impl on x86; **no-op on non-x86** (see open questions) |

### 3. PCM audio (DirectSound, 2-D only)

The PAL is the **DirectSound seam** (the `DS_*` layer), not the mixer policy. The
mixer policy (priority preemption, per-(actor,sound) dedup, per-emitter cap,
Manhattan attenuation, 10 Hz refresh — audio §3/§4/§6) is engine-side and drives
these primitives.

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_Audio_Init` / `_Shutdown` | `DS_Init` `0x4a5700` (DirectSoundCreate + primary) | audio §5 | impl (SDL mixer) |
| `PAL_Audio_LoadSound` | `DS_LoadSound` `0x4a67a0` (static buffer + N `DuplicateSoundBuffer`) | audio §5 | impl (rejects >10 instances — see deviations) |
| `PAL_Audio_FreeSound` | per-slot release in `DS_Shutdown` | audio §5 | impl |
| `PAL_Audio_Play` | `DS_Play` `0x4a5af0` (free-instance search + rewind + Play) | audio §5 | impl |
| `PAL_Audio_Stop` | `DS_StopInstance` `0x4a5f00` | audio §5 | impl |
| `PAL_Audio_SetVolume` | `DS_SetVolume` `0x4a7190` (clamp −10000) | audio §5 | impl (centibels) |
| `PAL_Audio_SetPan` | `DS_SetPan` `0x4a7350` | audio §5 | impl |
| `PAL_Audio_IsPlaying` | `DS_IsPlaying` `0x4a78d0` | audio §5 | impl |
| `PAL_Audio_SetMasterVolume` | `DS_SetPrimaryVolume` `0x4a7040` (`snd_volume`) | audio §5, §11 | impl |

### 4. MIDI (WinMM MIDI streaming)

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_MIDI_Init` / `_Shutdown` | `MID_Init` `0x4a7b30` | audio §9 | impl (SDL2_mixer) |
| `PAL_MIDI_Play` | `MID_PlayFile` `0x4a98f0` | audio §9 | **partial** — loads standard MIDI; `.MDS` RIFF/MIDS extraction is an open question (see below) |
| `PAL_MIDI_Stop` | `MID_Stop` `0x4a7e80` | audio §9 | impl |
| `PAL_MIDI_Pause` | `midi_pause` `0x4aa580` | audio §9 | impl |
| `PAL_MIDI_SetVolume` | `MID_SetChannelVolumes` `0x4a8470` | audio §9 | impl (whole-stream volume — see deviations) |
| `PAL_MIDI_IsPlaying` | `MID_Status` fields | audio §9 | impl |

### 5. CD audio (MCI cdaudio)

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_CD_SetSource` | the drive | - | directory of the `TrackNN.ogg` files |
| `PAL_CD_Init` / `_Shutdown` | `CD_Init` `0x4a19a0` | audio §10 | SDL2_mixer; `PAL_NOTAVAILABLE` without tracks and on the 3DS |
| `PAL_CD_TrackCount` | `MCI_STATUS MMS_NUMBER` | audio §10 | number of the last track, 0 without; `PAL_CD_Track` is the one playing |
| `PAL_CD_Play` / `_Stop` / `_Pause` / `_Next` | `CD_Play` `0x4a1ef0` etc. | audio §10 | yes; repeat and next are the engine's (`0x4a2380`) |
| `PAL_CD_SetVolume` | `CD_SetVolume` `0x4a2e90` (`auxSetVolume`) | audio §10 | yes |
| `PAL_CD_IsPlaying` | `MCI_STATUS MMS_MODE` | audio §10 | yes |

SDL2_mixer 2.x removed CD-ROM audio, and 3DS drops CD entirely (PROJECT-SPEC
§4.1). Returning `PAL_NOTAVAILABLE` reproduces the original's hard-drive-install
fall-through to MIDI (audio §10).

### 6. File I/O (user-supplied assets only)

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_FS_Open` / `_Close` / `_Seek` / `_Read` | `DISK_Open/Close/Seek/Read` `0x433550`–`0x433620` | resource §1.1 | impl (POSIX fd) |
| `PAL_FS_Write` | raw `fopen` config/save writes | PHASE2-FINDINGS §4 (console config) | impl |
| `PAL_FS_LoadFile` / `_FreeFile` | `DISK_AllocLoad` `0x433720` (flag 0, raw path) | resource §4.6 | impl |
| `PAL_FS_Exists` | `_findfirst` existence test | resource §4.1 | impl |
| `PAL_FS_FindFirst` / `_Next` / `_Close` | `_findfirst`/`_findnext` loose-dir scan | resource §4.1 step 3 | impl (POSIX opendir) |

### 7. Input (keyboard / mouse / gamepad)

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_Input_Init` / `_Shutdown` | DirectInput + Win32 message pump | PROJECT-SPEC §4.1; hexen2 `in_win.c` | impl |
| `PAL_Input_SetKeyHandler` / `_CharHandler` / `_MouseHandler` | `Key_Event` / `Key_Text` split | menu-ui.md (console/chat key grab) | impl |
| `PAL_Input_Pump` | per-frame input phase | renderer.md §2 ("Input") | impl |
| `PAL_Input_SetGrab` | `in_grab` / `VID_HandlePause` mouse capture | menu-ui.md | impl |
| `PAL_Input_Gamepad` | (none — original was kbd+mouse) | PROJECT-SPEC §4.1 input row | impl (SDL gamecontroller) |

The PAL delivers a portable `pal_key` enum; the engine maps it to its own
Quake-derived `K_*` codes (ASCII for printable, `K_* >= 0x70` for specials). The
key-code/text split mirrors Quake's `Key_Event`/`Key_Text`.

### 8. Network transport (Winsock / DirectPlay seam)

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_Net_Init` / `_Shutdown` | Winsock `WSAStartup` | netcode §4 | impl |
| `PAL_Net_Transport` → `pal_transport_t` (18 slots) | DirectPlay 18-slot vtable, 3 drivers | netcode §4 | impl (BSD UDP driver) |

The 18-slot vtable is copied slot-for-slot from netcode §4 so a 3DS driver can
drop in without touching anything above it (netcode §9 "Clean seams"). The
Huffman coder, reliable layer, entity delta and message taxonomy are engine-side
(netcode §3/§5/§6/§7) and are **not** in the PAL.

### 9. AVI cutscenes (AVIFIL32 / MSVFW32)

| PAL call | Replaces | Note § | Status |
|---|---|---|---|
| `PAL_AVI_Init` / `_Open` / `_DecodeFrame` / `_Close` / `_Shutdown` | `AVIFIL32`/`MSVFW32` | PROJECT-SPEC §3.2.1, §4.1; resource §4.1 (`avis\raven.avi`) | yes, both backends: `common/avi.c` (raw and Microsoft Video 1, 8-bit), `common/avi_play.c` (time) |
| `PAL_AVI_Info` / `_Start` / `_Time` / `_Frame` | `0x414750`, `0x414e10`, `0x414b60` | - | 8-bit picture and palette due at a time, sound; see `pal.h` §9 |

Movies come from the user's `AVIS/` (`src/engine/engine_flic.h` says where that is looked for);
one that is missing is skipped with a log line (`0x404c40`). `tests/avi_ffmpeg.py` compares
every picture and sample with ffmpeg, `tests/avi_selftest.c` covers damaged files and time.

## Deliberately NOT abstracted (the engine keeps these live)

These are things the engine touches directly that a port must **keep**, not move
into the PAL:

- **The 64×256 colormap table (`DAT_006b8460`).** Baked lighting survives for
  world faces only; sprites compute a per-object colormap row and seven live
  sibling drawers read `colormap[row + texel]` per pixel (renderer.md §8
  correction, PHASE2-FINDINGS §4 "Baked lighting"). The colormap stays live at
  runtime for sprites. It is an engine table, not a platform surface.
- **The 16-bit Z-buffer (`DAT_006b8448`) and its row-pointer table
  (`DAT_006b840c`).** Engine-owned; the PAL only hands back the colour surface
  (renderer.md §4, §10).
- **The letterbox row-pointer math (`DAT_00691560`).** The engine centres the
  render rectangle in the framebuffer itself (renderer.md §4); the PAL just
  reports stride/height.
- **VPK container parse + both codecs.** The 48-byte header, the sentinel-RLE
  codec (`CCompressor_Decompress`) and the separate texel-run codec are asset
  format, applied at different layers (resource §6). The PAL gives byte access
  only.
- **Name normalisation, `DEFAULT.<ext>` fallback, mount precedence.** Engine
  resource logic (resource §4.2–§4.4).
- **The Huffman coder, reliable layer, entity delta, message taxonomy.** Engine
  netcode (netcode §3/§5/§6/§7). The wire format is not self-describing and must
  stay byte-identical (netcode §9.3/§9.5).
- **The mixer policy** (priority preemption, dedup, per-emitter cap, Manhattan
  attenuation, 10 Hz refresh). Engine `SND_*` logic (audio §3/§4/§6); the PAL
  exposes the per-instance volume/pan/instance primitives it drives.
- **The WAV `data`-chunk scan.** `DS_LoadSound` was the engine's only WAV parser
  (audio §5); the engine extracts PCM and hands the PAL raw samples.
- **The console/cvar system, `CON_Printf`, the `K_*` key enum.** Engine-side.

## Deviations from the original (deliberate, flagged)

- **`PAL_Audio_LoadSound` rejects `instances > 10`.** The original logged then
  overran past `instances[10]` (audio §5 latent overrun, unreachable with retail
  content ≤5). The PAL returns `PAL_ERROR` instead of reproducing the overrun.
- **`PAL_MIDI_SetVolume` sets whole-stream volume.** The original applied CC#7 to
  channels `0..blockCount-1` (block count misused as channel count — an original
  bug, audio §9/§12.11). The PAL applies volume to the stream instead.
- **`PAL_FatalError` prints + aborts, no modal dialog.** A headless/CI build must
  not block on a dialog; the engine still never resumes after a fatal.
- **`PAL_FpuBeginRender` is a no-op on non-x86.** See open questions.

## Where the Phase 2 notes were insufficient to decide

These are recorded rather than invented:

1. **`.MDS` container parsing (MIDI).** `PAL_MIDI_Play` takes the whole `.MDS`
   blob, but the `.MDS` RIFF/MIDS container's `data` chunk holds a **raw MIDI
   event stream**, not a standard MThd/MTrk file (audio §9), and PROJECT-SPEC
   "Status / Queued" records that the `.MDS` repeating record is **not a flat
   struct**. So the desktop backend attempts a direct MIDI load and returns
   `PAL_ERROR` when the container is not loadable. **Decision needed:** whether
   the RIFF/MIDS `data`-chunk extraction belongs in the PAL MIDI seam or the
   engine's resource layer, and whether a software synth (for 3DS) changes that
   boundary. The interface is real; the synth path is the open item.

2. **x87 24-bit/chop bracket on non-x86.** renderer.md §13.1 calls this "the
   single largest port risk in the subsystem." The PAL exposes the bracket as
   `PAL_FpuBeginRender`/`PAL_FpuEndRender` (impl on x86, no-op elsewhere), but
   **the notes do not settle** whether the port will (a) emulate 24-bit precision
   (slow), (b) re-derive the rasteriser's fixed-point setup in integer
   arithmetic, or (c) accept the divergence. That is a renderer-lane decision,
   not a PAL decision; the PAL only provides the hook so the choice can be made
   in one place.

3. **CD end-of-track / `cd_repeat` consumer.** Closed. The poller is `0x4a2380` (called through
   `0x47e350` once a frame): a stopped track is played again, or with `cd_repeat 0` the next
   one. `src/engine/engine_players.c` does the same.

4. **Volume scale (PCM attenuation).** audio §14 open item 1: the distance→dB
   multiplier and cutoff distance are folded into an x87 expression Ghidra
   elided. This is engine mixer policy (not PAL), but it means the engine cannot
   yet compute the exact centibel values it will pass to `PAL_Audio_SetVolume`.

## GPL-derived naming provenance

Per PROJECT-SPEC §3.1.1 (GPL v2 derivative posture), the seam names that mirror
Raven's own engine are GPL-derived from `research/sources/hexen2/H2W` (Raven's
1997 Quake engine, GPL v2). Specific citations:

- `Sys_FileOpenRead/Close/Seek/Read/Write` → `PAL_FS_*` — `Client/sys.h:10-17`.
- `Sys_DoubleTime` → `PAL_Time_Seconds` — `Client/sys.h:38`.
- `VID_Init/SetMode/Update/SetPalette/HandlePause`, `viddef_t` (`colormap`
  `256*VID_GRADES`, `VID_CBITS 6` = the 64-level colormap) → `PAL_Video_*` and
  the "colormap stays live" note — `Client/vid.h:1-60`.
- `S_Update` / `S_StartSound` / `SNDDMA_*` (11025 Hz) → `PAL_Audio_*` mixer seam —
  `Client/snd_dma.c:738,444`, `Client/snd_win.c:178`.
- `CDAudio_Play/Stop/Pause/Resume/Update/Init/Shutdown` → `PAL_CD_*` —
  `Client/cd_win.c:84-453`.
- `Key_Event` / `Key_Text` / `IN_Init` / mouse accumulation → `PAL_Input_*` —
  `Client/in_win.c:460,538,659`.
- `NET_Init` / `UDP_OpenSocket` / `NET_SendPacket` (BSD UDP) → `PAL_Net_*` —
  `Client/net_wins.c:941,913,990`.

No decompiled `tnp.exe` body was copied (PROJECT-SPEC §3.1.1: decompiled output is
specification only). The behaviour each call replaces is cited to a Phase 2 note
section, and the note sections are themselves derived from the binary.
