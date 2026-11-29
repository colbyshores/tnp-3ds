# Audio subsystem — `tnp.exe` (Vampire engine)

**Date:** 2026-11-29
**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Workspace:** `~/tools/ws/tnp_analysis` (Ghidra 12.1.4, retrokit 0.2.1). Names applied via
`notes/names_audio.csv`.
**Evidence standard:** PROJECT-SPEC §0.4. Confidence `confirmed` / `probable` / `hypothesis`.
**Companion:** `formats/mds-music.md` (the `.MDS` container + MIDI play path in detail).

---

## 0. Architecture summary

Three **independent** audio subsystems, each with its own `Name:` log-string prefix, cvars, and console
commands. They do not share a mixer — each talks to a different OS API:

| prefix | role | OS API | data |
|---|---|---|---|
| `SND_` / `DS_` | sound effects | **DirectSound** (`DSOUND`, 1 import) | 427 `.WAV` (PCM) |
| `MIDI_` | background music | **WinMM MIDI streaming** (`WINMM`) | 21 `.MDS` (RIFF/MIDS) |
| `CD_` | background music (alt) | **WinMM MCI** (`WINMM`) | Red-Book CD audio tracks |

`MIDI_` and `CD_` are two realisations of the *same* "background music" concept: `TEXT/MUSIC.TXT`
maps each song number to **both** a CD track and a `.MDS` file, and the engine plays whichever of
`midi_active` / `cd_active` is enabled (CD present → Red Book; hard-drive install → MIDI). This is
the classic 1997 dual-music design. There is **no** DirectMusic/DirectSound3D music path and **no**
streamed-WAV music path (the one large music-quality WAV, `SOUNDS/CRYPTMUZ.WAV` 12.3 s, is just a
long SFX loop through DirectSound).

Imports (from `import-surface.md`, re-verified): `DSOUND!DirectSoundCreate` (×1); `WINMM` MIDI set
(`midiStreamOpen/Out/Stop/Pause/Restart/Close/Position/Property`, `midiOutShortMsg/PrepareHeader/
UnprepareHeader/Reset`) + aux set (`auxGetNumDevs/GetVolume/SetVolume/GetDevCapsA`) + MCI
(`mciSendCommandA`, `mciGetErrorStringA`) + `timeGetTime`. **No** `dxmusic`/`dmusic`/`quartz`/
`winmm waveOut*` imports — SFX are not played via `waveOut`, music is not DirectMusic.

---

## 1. Named functions (addresses module-relative)

`V` = anchored by a unique embedded log string; `G` = derived from API call-graph + control flow.
Names applied in `notes/names_audio.csv`.

### DirectSound (SFX)

| addr | name | conf | evidence |
|---|---|--:|---|
| `0x4a5700` | `DS_Init` | G | `DirectSoundCreate` → `SetCooperativeLevel(hwnd, DSSCL_PRIORITY=2)` → primary `CreateSoundBuffer` (`DSCAPS_PRIMARY\|DSCAPS_CONTROL`); registers `ds_play`, `snd_volume` (default 0.5, clamp 0..1); reads `-3dsound` cmdline → `DAT_006990c4`. |
| `0x4a67a0` | `DS_LoadSound` | V | log strings `"DS_LoadSound: original filled"` / `"too many instances"`; reads PCM size from WAV `+0x28`, data `+0x2c`; `CreateSoundBuffer` (hardcoded WAVEFORMATEX 11025/mono/8-bit) + `Lock`/copy/`Unlock`; `DuplicateSoundBuffer` ×N (≤10) for polyphony. |
| `0x4a5af0` | `DS_Play` | V | log string `"DS_Play: sound %i doesn't exist"`; picks a free instance, `Play` with loop flag, handles `DSERR_BUFFERLOST` (`0x88780096`) → `Restore`. |
| `0x4a7190` | `DS_SetVolume` | G | per-instance `IDirectSoundBuffer::SetVolume`, arg clamped to `[-10000, 0]` (hundredths-of-bel). |
| `0x476aa0` | `SND_Register` | V | log string `"SND_Register: error loading %s (#%d)"`; stores name/flags into sound-record table (`DAT_006c1aa0`, 0x48-byte stride), then `DS_LoadSound`. |

### MIDI music (`.MDS`)

| addr | name | conf | evidence |
|---|---|--:|---|
| `0x4a94a0` | `MID_LoadMDS` | V | log strings `"Invalid MDS file!"` / `"Compressed streams not supported"`; parses RIFF/MIDS `fmt`+`data` → `MIDIHDR` chain tagged `"midistream"` (see `mds-music.md` §5). |
| `0x4a8010` | `MID_PlayCurrent` | G | plays `DAT_006e8fc0` + `".mds"`; full `midiStreamOpen/Property/Out/Restart` sequence; 21 callees, entered via command table. |
| `0x4a98f0` | `MID_PlayFile` | G | `midistream` command (`"usage: %s midifile"`); same parse+stream sequence, explicit path arg. |
| `0x4a8470` | `MID_SetChannelVolumes` | G | loops `midiOutShortMsg` CC7 (`0x7b0\|ch`) per channel after play; `"channel vol"` error label. |
| `0x4a8dc0` | `MID_Reset` | G | `midiOutReset` + `midiOutUnprepareHeader` over the chain + `MM_Free`. |
| `0x4a95c0` | `MID_Status` | G | `midiStreamPosition` query (backs `midi_status`). |
| `0x4a97e0` | `MID_MmError` | G | `MMRESULT`→string switch + `" (%s)\n"` label (Open/Close/Reset/Stop/PlayPrepare/PlayQueue/PlayRestart). |
| `0x4a8f10` | *(stream callback)* | G | `midiStreamOpen` `CALLBACK_FUNCTION` target; services `MOM_DONE` to requeue finished `MIDIHDR`s (Ghidra leaves it as an unnamed region between `MID_Reset` and `MID_LoadMDS`). |
| `0x41b010` | `MID_PlaySongNet` | G | netcode song dispatcher: `MSG_RL` song num → song table → `"MUSIC\%s"` → `MID_PlayFile` (if `midi_active`) + `CD_Play` (if `cd_active`). |
| `0x452010` | `CON_PlayMusic` | G | `playMusic` console command → `FUN_00479290(songnum)`. |

### CD audio (MCI)

| addr | name | conf | evidence |
|---|---|--:|---|
| `0x4a19a0` | `CD_Init` | V | log string `"CD_Init: No CD with audio tracks found"`; `mciSendCommandA(0, MCI_OPEN=0x803, …, "cdaudio")`; `auxGetNumDevs`/`auxGetDevCapsA`/`auxGetVolume` (finds `wTechnology==1` aux device); `MCI_SET`/`MCI_STATUS` track count; registers `cd_play/stop/next/status/pause`, `cd_repeat`. |
| `0x4a1ef0` | `CD_Play` | V | log string `"CD_Play: Unable to start track %d"`; `MCI_STATUS` (track count + length) then `MCI_PLAY=0x802` with FROM/TO; gated by `cd_active` (`_DAT_0069928c`) + `DAT_00691454` (CD ready). |

### Loader / table

| addr | name | conf | evidence |
|---|---|--:|---|
| `0x4174b0` | *(client init + music.txt)* | G | `PushScript("text\\music.txt")` → `songTable[128]` `{midifile, cdTrack}` tagged `"midi"`; also registers `cl_*` cvars (so not named `MID_*`). |

---

## 2. Sound-effect path (DirectSound) — confirmed

1. `SND_Register(slot, …, name)` fills a sound record (name, flags, instance count) and, if
   DirectSound is up (`DAT_00691444`), reads the `.WAV` (`FUN_0046fd50`) and calls `DS_LoadSound`.
2. `DS_LoadSound` creates **one "original" secondary buffer** per slot from the WAV PCM and
   **`DuplicateSoundBuffer`s it up to 10 times** for polyphony (the `"too many instances"` cap).
   Buffers are **fully resident in memory** (whole PCM copied in via `Lock`/`Unlock`); there is no
   `DSBCAPS_` streaming notification pump for SFX.
3. `DS_Play(slot, loopFlag, …)` scans the slot's instances for a free one and calls `Play`
   (`DSBPLAY_LOOPING` when looping), recovering lost buffers via `Restore`.
4. `DS_SetVolume` applies a per-instance scalar volume (hundredths-of-bel, `[-10000,0]`).

**Sound slot table:** `DAT_00693180` (original buffer ptr) / `DAT_00693184` (instance ptrs) /
`DAT_006931ac` (instance count), 0xc-dword (48-byte) stride per slot, spanning to `0x69860c`.

### 3D / positional attenuation — **not implemented** (probable, negative)

- `DS_LoadSound` creates secondary buffers **without `DSCAPS_3D`** (dwFlags `0xe2`, no `0x1000`).
- No `IDirectSound3DListener`/`IDirectSound3DBuffer`/`SetAllParameters`/`SetPosition`/`SetVelocity`/
  `SetRolloffFactor`/`SetDistanceFactor` call appears anywhere in the decompiled image.
- The `-3dsound` command-line flag is stored (`DAT_006990c4`) in `DS_Init` but **never read**
  anywhere in the binary — vestigial.
- Attenuation is therefore a **flat per-sound scalar volume** (`DS_SetVolume`), computed by game
  logic (distance) and applied as a single number — not hardware 3D. Confidence: **probable**
  (exhaustive negative over the decompiled image + unconsumed flag).

---

## 3. Music path — confirmed

### MIDI (`.MDS`)
See `formats/mds-music.md` §5 for the full trace. In short: `MUSIC.TXT` song table →
`MID_PlaySongNet`/`playMusic` → `MID_PlayFile` → `MID_LoadMDS` (RIFF/MIDS → `MIDIHDR` chain) →
`midiStreamOpen` + `midiStreamProperty(TIMEDIV=384)` + per-block `midiOutPrepareHeader`/
`midiStreamOut` + `midiStreamRestart`; `MOM_DONE` callback (`0x4a8f10`) pumps the stream.
`MID_SetChannelVolumes` sets per-channel CC7.

### CD (Red Book)
`CD_Init` opens the MCI `cdaudio` device and an aux volume device; `CD_Play(track)` issues
`MCI_PLAY` with FROM/TO. `cd_play/stop/pause/next/status` commands + `cd_repeat` cvar drive it.

### Song selection
`TEXT/MUSIC.TXT` (`unpacked/TNP/TEXT/MUSIC.TXT`, 521 B) maps `songNum → cdTrack + "midifile"`
(20 songs, e.g. `3 4 "downtown"`). `MID_PlaySongNet` plays MIDI when `midi_active`≠0 **and** CD when
`cd_active`≠0 — both may fire; the audible one depends on hardware.

---

## 4. Volume / level model — confirmed

| control | mechanism | where |
|---|---|---|
| SFX master | `snd_volume` cvar (0..1) → primary buffer `SetVolume` | `DS_Init` (`0x4a5700`) |
| SFX per-sound | `DS_SetVolume` (`0x4a7190`), hundredths-of-bel `[-10000,0]` | per instance |
| MIDI master | `midi_volume` cvar → WinMM **`auxSetVolume`** (wavetable/FM synth aux bus) | aux device found in `CD_Init` |
| MIDI per-channel | `MID_SetChannelVolumes` (`0x4a8470`) → `midiOutShortMsg` CC7 | after play |
| CD master | `cd_volume` cvar → aux volume / MCI | `CD_*` |
| enable gates | `midi_active` (`_DAT_006990ac`), `cd_active` (`_DAT_0069928c`), `snd_active` | song dispatcher |

The `*_ACTIVE`/`*_VOLUME` cvar names appear as a contiguous string block (`MIDI_ACTIVE`,
`MIDI_VOLUME`, `CD_ACTIVE`, `CD_VOLUME`, `SND_ACTIVE`, `SND_VOLUME` @ `0x50bac8`–`0x50bf50`).

---

## 5. Audio data census

### `.WAV` (427 files, 6,539,860 B) — **correction to `validation.md` §5.2**
All 427 are `RIFF`/`WAVE`, 0 parse failures. Format is **not** perfectly uniform:

| fmt | ch | rate | bits | count |
|---|--:|--:|--:|--:|
| PCM (1) | 1 | 11025 | **8** | **425** |
| PCM (1) | 1 | 11025 | **16** | **2** |

The two 16-bit exceptions: `SOUNDS/ROCKS.WAV`, `SOUNDS/SURVDETH.WAV` (mono 11025 **16-bit**,
byterate 22050). `validation.md` §5.2 claimed "bits=8 for all 427" — **corrected**: 425/427.
Durations 0.1 s–12.3 s; smallest `CLICK.WAV` (944 B), largest `CRYPTMUZ.WAV` (135,804 B).

**Constraint:** `DS_LoadSound` **hardcodes** the buffer WAVEFORMATEX to 11025/mono/8-bit and copies
`data` size from WAV offset `0x28` (data at `0x2c`, i.e. a canonical 44-byte header). A 16-bit WAV
would be misinterpreted as 8-bit by this path — either those two files are unused, or the engine has
a path not exercised here. Flagged as an open question.

### Audio outside the VPKs
- `TC/Music/Track02..20.ogg` (19 files, ~3 MB each, dated **2022**) are the **GOG re-release's**
  replacement for the original Red-Book CD audio — **not** original 1997 game data and **not**
  referenced by `tnp.exe` (which uses MCI `cdaudio`, not `.ogg`). The original disc shipped CD
  audio tracks (the `cdTrack` column of `MUSIC.TXT`), not files.
- `TC/TNP/` holds `tnp.z` (the self-extracting archive containing `tnp.exe`/`TNP.VPK`), not loose
  audio. All in-game SFX/MIDI live inside `TNP.VPK` (`SOUNDS/*.WAV`, `MUSIC/*.MDS`, `DEFAULT.MDS`).

---

## 6. Reconstruction constraints (DirectSound feature set)

- **DirectSound ≥ 3** (only `DirectSoundCreate` is imported; everything else is COM vtable calls).
- Cooperative level `DSSCL_PRIORITY`; one primary buffer with `DSCAPS_PRIMARY|DSCAPS_CONTROL`.
- Secondary buffers: **fixed 11025 Hz mono 8-bit PCM**, full-resident (no streaming notifications),
  each duplicated up to **10×** for polyphony (`DuplicateSoundBuffer`).
- Buffer-lost/`Restore` handling required (`DSERR_BUFFERLOST`).
- **No 3D** — a reconstruction needs only scalar per-buffer volume, not `IDirectSound3D*`.
- MIDI: a WinMM MIDI stream device (`midiStream*`), `MIDIPROP_TIMEDIV=384`, `CALLBACK_FUNCTION`
  requeue pump, per-channel CC7 + `auxSetVolume` master.
- CD: MCI `cdaudio` + an aux volume device (`wTechnology==1`).
- Mixing model: **no software mixer** — SFX mixed by DirectSound/primary buffer; MIDI and CD are
  separate hardware/OS buses. Levels are per-bus (aux/primary) + per-sound, not a unified graph.

---

## 7. Open questions

| # | Question | Confidence | Resolve by |
|---|---|---|---|
| 1 | How the two 16-bit WAVs are handled given the hardcoded 8-bit `DS_LoadSound` format | hypothesis | trace `SND_Register` callers for `ROCKS`/`SURVDETH`; runtime check |
| 2 | Exact `MOM_DONE` requeue logic at callback `0x4a8f10` | probable | disassemble the unnamed region |
| 3 | Whether `midi_active` and `cd_active` can both be set at runtime (double music) | probable | runtime / config default inspection (`TNP.CFG`) |
| 4 | `SND_Register` instance-count source (where ≤10 comes from per sound) | probable | trace `SND_Register` callers / sound-record table init |
| 5 | MIDI output device id source (`DAT_0051bd98`) and default mapping | hypothesis | inspect init writing `DAT_0051bd98` |
