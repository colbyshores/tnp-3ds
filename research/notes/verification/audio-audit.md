# Audio subsystem audit — `audio-subsystem.md` (Phase 2 draft)

**Auditor:** independent verifier
**Date:** 2026-11-30
**Draft under audit:** `research/notes/analysis/audio-subsystem.md` (600 lines, 15 sections)
**Names under audit:** `research/notes/names/audio.csv` (53 rows: 6 V / 47 G)
**Primary evidence:** read-only snapshot `~/tools/ws/tnp_snapshot_v2/decomp/` (`tnp_decompiled.c`, `functions.csv`, `calls.txt`, `strings.txt`, `imports.txt`, `fixups.txt`) plus direct PE disassembly of `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Data checks:** `unpacked/TNP/ANIMS.SEQ`, `unpacked/TNP/SOUNDS/*.WAV` (427 files), `unpacked/TNP/**/*.MDS` (21 files). All scratch scripts were in `/tmp/kilo/`; nothing was written to `/mnt/nas/Vaults` or the live Ghidra workspace.

### Evidence notation

- `decomp:N` = line N of `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`.
- `dis:0xADDR` = instruction at virtual address ADDR in `research/bin/tnp_z_extract/tnp.exe` (objdump).
- `data:0xADDR` = VA in the PE; `.data` VMA is `0x4eb000`, virtual size `0x1ff90c`; `.rdata` VMA `0x4e4000`.
- `imports.txt` line = the import table exported by the snapshot.

### Verdict convention

- **U (upheld):** decisive evidence supports the claim as written.
- **P (partial):** the core is right, but a stated number, mechanism, or interpretation is wrong/unsupported.
- **R (refuted):** the claim as written is false, or its stated justification is false, such that a port that follows it misbehaves.

---

## 0. Verdict tallies

| Class | U | P | R | total |
|---|---:|---:|---:|---:|
| Headline claims (H1–H30) | 13 | 10 | 7 | 30 |
| Sub-claims (S1–S97) | 57 | 14 | 26 | 97 |
| **Total** | **70** | **24** | **33** | **127** |

The draft is substantially correct about *structure* (three layers, table layouts, the 10 Hz mixer, Manhattan distance, the animation→pcode boundary, the MIDI/CD split). It is **wrong or unproven on the highest-stakes items**: the DirectX version inference, the CD MCI mode constants (inverted), the per-emitter cap (off by one), the attenuation formula (which it calls unknown), the "stop everything" negative index (dead code), the 8-bit-only WAV claim (two retail WAVs are 16-bit), and the animation "drainer" model.

---

## 1. Headline claim audit

| # | Headline claim | V | Decisive evidence |
|---|---|:--:|---|
| H1 | Three independent audio subsystems; no shared mixer/code path | U | `SND_*`/`DS_*` at `0x475fb0`–`0x476c40`/`0x4a5510`–`0x4a7a10`; `MID_*` at `0x4a7b30`–`0x4aa5d0`; `CD_*` at `0x4a19a0`–`0x4a3a90`. Separate ready flags `0x691444`, `0x691450`, `0x691454` (`decomp:103947`, `135605`, `140676`, `132821`). No cross-calls between the three layers except `MID_PlaySongNet` (music selection). |
| H2 | SND/DS = DirectSound effects; MID = WinMM MIDI streaming; CD = WinMM MCI + `aux*` | U | `imports.txt`: `DSOUND.DLL DirectSoundCreate`; `WINMM.DLL midiStream*/midiOut*/mciSendCommandA/auxSetVolume/auxGetVolume`; no `DMUSIC`, no `waveOut`. `CD_Play` uses `mciSendCommandA(0x814/0x806)` (`decomp:133009`). |
| H3 | Ready flags `DAT_00691444` / `DAT_00691450` / `DAT_00691454` | U | Set/cleared in `DS_Init` (`dis:0x4a5736`, `0x4a599a`), `MID_Init` (`dis:0x4a7c08`), `CD_Init`/`CD_Shutdown` (`decomp:132821`, `132949`). |
| H4 | DirectSound version is **DirectSound 1.0 on DirectX 2**, not DX3+ | R | No version evidence in the binary: only `DSOUND!DirectSoundCreate`, no import version fields, VERSIONINFO has no DirectX field, the only DX string in the image is `"DirectX 3 required for network play"` at `data:0x514328` (`strings.txt:1126`, xref `0x44649c`), and the shipped `TC/README.TXT` requires `DirectX 3.0a` (line 255) and reports testing with `DirectX5.0` (line 114). The cited vtable offsets are version-stable from DX2 through DX9 (see §2). |
| H5 | `IDirectSound` offsets: Release `+0x08`, CreateSoundBuffer `+0x0C`, DuplicateSoundBuffer `+0x14`, SetCooperativeLevel `+0x18` | U | `dis:0x4a58b4` (`*0x08`), `0x4a57c2` (`*0x0C`), `0x4a6b75` (`*0x14`), `0x4a5770` (`*0x18`). Header `dsound.h:125-141` has the same order. |
| H6 | `IDirectSoundBuffer` offsets: GetStatus `+0x24`, Lock `+0x2C`, Play `+0x30`, SetCurrentPosition `+0x34`, SetVolume `+0x3C`, SetPan `+0x40`, GetVolume `+0x44`, Stop `+0x48`, Unlock `+0x4C`, Restore `+0x50` | P | All correct **except GetVolume**: `DS_GetVolume` calls `*0x18`, not `*0x44` (`dis:0x4a714b`; `decomp:140074`); `+0x44` is `SetFrequency`. The other nine offsets are confirmed at `dis:0x4a5b69`, `0x4a69d4`, `0x4a5d61`, `0x4a5c7c`, `0x4a71c7`, `0x4a7394`, `0x4a5f25`, `0x4a6a59`, `0x4a5d7b`. |
| H7 | Under DX5+ the offsets would decode differently, and `Play(this,0,0,loop)` would be unexplainable | R | `IDirectSoundBuffer::Play` has the same `(DWORD dwReserved1, DWORD dwPriority, DWORD dwFlags)` signature and the same `+0x30` slot from DX2 through DX9. The observed 4-argument call (`this` + 3 args) is exactly the standard call, not a DX1 signature. `dis:0x4a5d59-0x4a5d61` pushes `loop,0,0,inst` and calls `*0x30`. |
| H8 | `SoundRecord` 450 entries at `0x6c1aa0`, stride `0x48`, fields `+0x00` res, `+0x04` priority, `+0x05` instanceCount, `+0x06` loaded, `+0x07` bit0 loop, `+0x08` name | U | `SND_Register` `decomp:104419` writes `+0x04=param_3`, `+0x05=param_4`, `+0x06=1`, `+0x07=param_5`, name at `0x6c1aa8+idx*0x48`; `SND_Init` zeroes `0x1fa4` dwords from `0x6c1aa0` = `450*0x48` (`dis:0x475fb1-0x475fc4`). |
| H9 | `DsSlot` 450 entries at `0x693180`, stride `0x30`; `instances[10]` at `+0x04`; count at `+0x2c` | U | `DS_Init` zero loop `0x693180`…`0x6985dc` step `0x30`, writes `+0`=0 and `+0x2c`=0 (`dis:0x4a58c6-0x4a58e5`); `DS_Shutdown` releases `[+0x04..+0x28]` then `[+0]` stepping `0x30` to `0x6985e0` (`dis:0x4a5a7c-0x4a5abc`). 450×0x30 = 21600 B. |
| H10 | Channel records 32 at `0x6c9940`, stride `0x1c`, fields x/y/z `+0/+4/+8`, emitter `+0x0c`, sound `+0x10`, instance `+0x14`, volume `+0x18` | U | `SND_Play` uses `&DAT_006c9940 + i*7` and `+0x10`/`+0x14` `decomp:104356-104370`; `SND_Update` walks `&0x6c994c` to `<0x6c9ccc` (`decomp:104129-104160`); `SND_Init` initialises `+0x0c`/`+0x10` to `-1` over 32 records (`dis:0x47606c-0x476081`). |
| H11 | Channel 0 is never allocated, giving **31 usable voices** | P | The allocator does scan only channels 1–31 and returns 1–31 (`decomp:104217-104225`). But `SND_Play` **does use channel 0** for `actorIndex < 0` (console `snd_play`) and forces loop off: `dis:0x476881-0x476883` sets `ebx=0, ebp=0`. So the correct statement is "31 *allocatable* voices + channel 0 as the reserved global/unpositioned slot". |
| H12 | `SND_Play` is the single entry point; 14 call sites | P | It is the single positioned-effect mixer entry, but it has **14 caller functions and 49 direct call instructions** (objdump count of `call 0x4766e0`). `functions.csv` says callers=14 (correct); the note's "14 call sites" is wrong. Also `ds_play` (`0x4a7ad0`) calls `DS_Play` directly, bypassing the mixer. |
| H13 | Negative `soundIndex` means stop; `SND_Play(actor,-1,0)` stops everything that actor makes | R | The branch exists only for `soundIndex < 0` (`dis:0x476740-0x476746`), and it stops channels whose sound == `-soundIndex` (`dis:0x476756-0x47675a`). The "or `-soundIndex == -1`" clause (`dis:0x47675c`) is **unreachable** because `-soundIndex > 0` in that branch. So `SND_Play(actor,-1,0)` stops only sound #1, not everything. The "stop everything" helper is `FUN_00476a50` (`decomp:104393`, condition `sound==param_2` OR `param_2==-1`), used by `stopSound`. |
| H14 | Dedup on `(actor,sound)` | U | `dis:0x47678d-0x476794`: if emitter==actor and sound==soundIndex, return. |
| H15 | Per-emitter cap is **2**, raised to **5** when `CLACTORS+0x28` bit `0x04000000` is set | P | The **thresholds** are 2 and 5 (`dis:0x4767e3` `cmp $0x2`; `dis:0x476835` `cmp $0x5`), but the cap runs *before* the new sound is added, so the effective concurrent maximum is **3 / 6** (threshold remaining + the new voice). The animation audit already says 3; it is 6, not 5, for the flagged case. See §4. |
| H16 | `SND_AllocChannel` can only preempt **priority-10** sounds | R | The first victim search finds the first channel whose current sound has priority 10 (`dis:0x47662e-0x476649`), but if none is found the loop exits with `edi=31` and **uses channel 31 as the fallback victim** (`dis:0x476649-0x476675`). A new sound can therefore preempt channel 31 by priority alone. "Priority-9 is untouchable" is false for channel 31. |
| H17 | `SND_Update` runs at most at **10 Hz** | U | `dis:0x4763a8-0x4763d7`: gate `DAT_006bc64c >= _DAT_0068e60c`, then `_DAT_0068e60c = DAT_006bc64c + 0.1` (the `- -0.1` in `decomp:104128`). |
| H18 | Distance is **Manhattan**, exponent is cvar `snd_pow` default **1.039437** (`0x3f851eb8`) | U | `dis:0x476441-0x47648e`: `fabs(dx)+fabs(dy)+fabs(dz)`; `dis:0x476492` loads `[0x68e5f4]` (the value field of the cvar registered at `0x68e5e8` with default `0x3f851eb8` in `SND_Init`, `dis:0x47602a-0x476039`); `dis:0x476498` calls CRT `pow`. |
| H19 | Pan is computed only beyond **48** units; inside 48 the `cos` is skipped and "whatever the preceding expression left in ST(0)" is passed | P | Threshold 2304 = 48² is correct (`dis:0x4769dc`, `0x476533`; `data:0x4e4e50` = 2304.0). But inside the threshold the code **explicitly loads 0.0** (`0x4e4e30`) after popping both deltas (`dis:0x4769e9-0x4769ed`, `0x476540-0x476544`), so pan is 0 (centre), not a leftover. The outside path also multiplies by **1000.0** (`data:0x4e4e58`), not a unit cosine. |
| H20 | The volume scale factor is folded into an elided x87 expression and is **not confirmed** | R | It is resolvable: `dB = -(0.5 + 0.1*priority) * pow(d, snd_pow)`, with `dB < -8000 → -10000`, then `DS_SetVolume` clamps at -10000. `dis:0x4764c4-0x4764e1` and `0x47695f-0x476981`: `fild priority`, `* -0.1` (`0x4e4e38`), `0.5 - st0` (`0x4e4e40`), `* (-pow)`, compare `-8000.0` (`0x4e4e48`), else load `-10000.0` (`0x4e4e4c`). Priority is part of the attenuation; the note never mentions it. |
| H21 | `DS_Init`: DirectSoundCreate, SetCooperativeLevel(DSSCL_PRIORITY), primary flags `0x81`, SetVolume on the primary, 450 slots, `snd_volume` 0.5, ready=1 | P | All true except "SetVolume on the primary": `DS_Init` zeroes `DAT_00691444` on entry and the primary-volume block is gated on `DAT_00691444 != 0`, so it is **always skipped on the first/only init** (`dis:0x4a5736`, `0x4a5949`). The callback `DS_SetPrimaryVolume` is registered but not invoked by registration (`dis:0x42f9d0` only stores the pointer at `cvar+0x1c`). Primary volume therefore starts at the DirectSound default, not 0.5, until the cvar is changed. |
| H22 | `DS_LoadSound`: flags `0xE2` (STATIC\|CTRLDEFAULT, no CTRL3D), fixed 8-bit unsigned mono 11025, locates the `data` chunk by scanning, `DuplicateSoundBuffer` instances, overruns above 10 | P | Flags `0xE2` and the fixed `WAVEFORMATEX` are correct (`decomp:139790-139810`); duplicates and the overrun are correct (§4.1). But it does **not scan for `data`**: it reads size from `param_2+0x28` and payload from `param_2+0x2c` (fixed 44-byte header assumption, `decomp:139775`). And "8-bit only / no 16-bit" is false: `SOUNDS/ROCKS.WAV` and `SOUNDS/SURVDETH.WAV` are 16-bit PCM. `ROCKS.WAV` is registered by `ANIMS.SEQ` (sound index 219, no frame record references it, but the name is in `SCRIPTS.RPC`'s string table), so a script can request it; the hardcoded 8-bit buffer would misplay it. |
| H23 | `DS_Play` selects an instance via GetStatus, rewinds with SetCurrentPosition, calls Play, and on `DSERR_BUFFERLOST` calls Restore but never retries Play; third argument dead | U | `dis:0x4a5b69` (`*0x24`), `0x4a5c7c` (`*0x34`), `0x4a5d61` (`*0x30`), `0x4a5d64-0x4a5d7b` (compare `0x88780096`, log, `call *0x50`, return `edi`). The function never reads `[esp+0x1c]` (arg3); it reads only `[esp+0x14]` and `[esp+0x18]`. |
| H24 | Animation never calls `SND_Play` directly; it enqueues via `PC_QueueEntityMessage` | U | `FUN_00475c70` has one callee, `FUN_00459ba0` (`functions.csv` row `00475c70`: callers=1, callees=1; `decomp:103758-103850`). `dis` of the function has no `SND_Play` call. |
| H25 | The queue is drained by `FUN_00459510` / `FUN_0044ec30`; the exact `kind → SND_Play` dispatch is unconfirmed | R | `FUN_00459510` copies the five message fields into pcode globals and runs **`PC_Interpret`** (`decomp:79920-79943`); it never calls `SND_Play`. `FUN_0044ec30` walks the queue and **discards/unlinks** it (`decomp:69915-69970`), also no `SND_Play`. There is no kind→SND_Play dispatch to find: the sound travels as a pcode message → script prim → net message `0x28` → `CL_StartSound` → `SND_Play` (§7). |
| H26 | MIDI: globals, `MID_Init`, `midi_active` default 0, `FUN_004174b0` is client console init owning the song table, `.MDS` layout, streaming play path | U | `MID_Init` `dis:0x4a7be1-0x4a7c08`; `FUN_004174b0` registers `cl_*` cvars and `target`/`say`/… then `PushScript("text\\music.txt",1)` (`decomp:21176-21250`); `.MDS` scan (§5.1); `MID_PlayFile` `decomp:143451`; `MID_LoadMDS` `decomp:143246`. |
| H27 | `MID_SetChannelVolumes` uses the MIDIHDR **block count** as the channel count, so channels 13–15 never get CC#7 | P | The block-count loop is real (`dis:0x4a84b4-0x4a84e7`; `DAT_00698604`). But retail `blockCount` is **8–16**, not 10–13 (21 files scanned: 8,9,10,11,12,13,14,15,16). Channels above `blockCount-1` miss CC#7; for `NUCLEAR.MDS`/`PRISON.MDS` (blockCount 16) **all 16** get it, so "channels 13–15 never" is false. |
| H28 | CD: globals, `CD_Init`, `CD_Play` gating/fallback, `CD_Stop`, `CD_Shutdown`, `CD_SetVolume`, `cd_next`, single track, end estimate | R | The structure is right, but `CD_Play`'s MCI mode reading is inverted and its constants are wrong: `0x20C = MCI_MODE_NOT_READY`, `0x20D = MCI_MODE_STOP`, `0x20E = MCI_MODE_PLAY`, `0x212 = MCI_MODE_OPEN` (`decomp:133949-133972`, the binary's own labels). The code's `if (uVar3 == 0x20d) { "Unable to start track" } else { success }` treats **STOP** as failure and **PLAY** as success. The note says the opposite. See §8. |
| H29 | Console surface table (snd_*, midi_*, cd_*) | P | Most rows are right. `cd_active` **does** have a callback (`FUN_004a2c90`, `decomp:132943`), contrary to the "—" in the note. The `ds_play` command (`0x4a7ad0`, registered by `DS_Init` at `0x4a58e8` with string `0x51bb80`) is missing. |
| H30 | Portability notes 1–13 | P | Items 2, 3, 4, 5, 8, 10, 11, 12 contain at least one wrong number or interpretation (see the sub-claim table and the ranked corrections). Items 6, 9, 12, 13 are correct. |

---

## 1b. Sub-claim audit (S1–S97)

| # | Sub-claim | V | Evidence |
|---|---|:--:|---|
| S1 | `DSOUND.DLL` contributes only `DirectSoundCreate` (×1) | U | `imports.txt`; `dis:0x4abb5e` thunk |
| S2 | No 3D IID/vtable call, no `waveOut*`, no DirectMusic | U | 16-byte 3D GUIDs absent from the image; no such imports; `DSBCAPS` `0xE2` has no `0x08` |
| S3 | The binary is DX2 (period header proves it) | R | Image string `"DirectX 3 required for network play"` (`data:0x514328`); `TC/README.TXT:255` requires DirectX 3.0a and `:114` reports DirectX 5.0 testing; header provenance is not linkage evidence |
| S4 | `SoundRecord` 450 × 0x48 at `0x6c1aa0` with the listed fields | U | `decomp:104419-104460`; `dis:0x475fb1-0x475fc4` |
| S5 | `DsSlot` 450 × 0x30 at `0x693180`, `instances[10]`, count `+0x2c` | U | `dis:0x4a58c6-0x4a58e5`, `0x4a5a7c-0x4a5abc` |
| S6 | `DS_Shutdown` walks to `0x6985e0`, instances then template | U | `dis:0x4a5a7c-0x4a5abc` |
| S7 | 32 channels × 0x1c at `0x6c9940` with x/y/z/emitter/sound/instance/volume | U | `decomp:104356-104370`, `104129-104160`; `dis:0x47606c-0x476081` |
| S8 | Channel 0 is never allocated → 31 usable voices | P | Allocator scans 1–31 (`dis:0x476608-0x476620`), but `SND_Play` uses channel 0 for `actor<0` (`dis:0x476881-0x476883`) |
| S9 | Listener `0x6b8090/94/98`, yaw `0x6b8088`, clock `0x6bc64c` | U | `dis:0x476441-0x47645d`, `0x476550`, `0x4763a8` |
| S10 | Global gate on `snd_active` value `0x68e5cc` | U | `dis:0x4766e0-0x4766f5` |
| S11 | Loop = `SoundRecord[abs(sound)].+0x07 & 1` | U | `dis:0x476703-0x47671d` |
| S12 | Negative `soundIndex` stops channels whose sound == `-soundIndex` | U | `dis:0x476740-0x47675a` |
| S13 | `SND_Play(actor,-1)` stops everything | R | `-soundIndex == -1` clause at `dis:0x47675c` is unreachable; `-1` stops sound #1 only |
| S14 | Dedup on `(actor,sound)` | U | `dis:0x47678d-0x476794` |
| S15 | Cap thresholds 2 / 5 | U | `dis:0x4767e3`, `0x476835` |
| S16 | Effective cap is 2 / 5 | R | Cap runs before insertion; effective max 3 / 6 |
| S17 | `CLACTORS+0x28` bit `0x04000000` is tested | U | `dis:0x4767b3` |
| S18 | The bit means "rare 5-instance sounds" | R | The same bit value is set on players at `entity+0x11c` (`decomp:68740`/`68747`); no code links the `actor+0x28` bit to `SoundRecord+0x05`. 5 is the common retail instance count (329/397). |
| S19 | `DS_Play` third argument is `(origin != 0)` and dead | U | `dis:0x476889-0x476893`; `DS_Play` never reads `[esp+0x1c]` |
| S20 | `origin == NULL` → emitter `-1`, `DS_SetVolume(...,0)` | U | `decomp:104381-104382` |
| S21 | Channel 0 used for `actor<0`, loop forced 0 | P (omitted) | `dis:0x476881-0x476883` |
| S22 | Allocator free scan is channels 1–31 | U | `dis:0x476608-0x476620` |
| S23 | Victim is the first channel with priority 10 | U | `dis:0x47662c-0x476649` |
| S24 | If none has priority 10, no preemption | R | Falls through with `edi=31` and uses channel 31 (`dis:0x476649-0x476675`) |
| S25 | Refuse if existing priority ≤ new priority | U | `dis:0x476671-0x476673` |
| S26 | A priority-10 new sound can never preempt | U | Existing ≤ 10 always, so `jbe` refuses |
| S27 | A priority-9 sound is untouchable | R | Channel 31 can be preempted by a lower-numbered priority |
| S28 | Retail priorities span 1–10 with all tiers exercised | R | `ANIMS.SEQ` has no priority-4 entry (`{1:62,2:40,3:4,5:255,6:1,7:5,8:3,9:16,10:11}`) |
| S29 | 397 `ANIMS.SEQ` sound entries, instance counts 1–5 | U | Parsed `+0x0c`=397, counts `{1:57,2:1,3:7,4:3,5:329}` |
| S30 | The 5-instance sounds are "rare" | R | 329/397 are 5; 2/3/4 are the rare ones |
| S31 | Victim order is FIFO by channel index | U | `dis:0x47662e-0x476647` scans upward |
| S32 | `DS_Init`: `DirectSoundCreate`; `SetCooperativeLevel(hwnd,2)`; primary flags `0x81` | U | `dis:0x4a573c`, `0x4a5770`, `0x4a57a5-0x4a57c2` |
| S33 | `DS_Init` calls `SetVolume` on the primary | R | Primary-volume block gated on `DAT_00691444 != 0`, but it is zeroed at entry (`dis:0x4a5736`, `0x4a5949`) |
| S34 | `DS_Init` zeroes 450 slots; `snd_volume` 0.5, clamp [0,1] | U | `dis:0x4a58c6-0x4a58e5`, `0x4a5906-0x4a5930` |
| S35 | `ds_play` command registered | P (omitted) | Registered at `dis:0x4a58e8` with string `data:0x51bb80` |
| S36 | `DS_LoadSound` flags `0xE2`, no `CTRL3D` | U | `decomp:139790-139810`; `dis:0x4a688f` |
| S37 | `WAVEFORMATEX` is 1 ch / 11025 / 8-bit PCM | U | `decomp:139790-139810` |
| S38 | Only 8-bit, no 16-bit | R | 425/427 8-bit; `ROCKS.WAV` + `SURVDETH.WAV` 16-bit; `ROCKS` is registered (index 219) and named in `SCRIPTS.RPC` |
| S39 | Payload is found by scanning for the `data` chunk | R | Fixed size at `+0x28`, payload at `+0x2c` (`decomp:139775`) |
| S40 | `DuplicateSoundBuffer` into `instances[0..count-1]`; overrun above 10 | U | `dis:0x4a6b75`; `decomp:139780-139830` |
| S41 | Overrun unreachable with retail data (max 5) | U | `ANIMS.SEQ` max instance count 5 |
| S42 | `DS_Play`: template, count, `GetStatus +0x24`, `SetCurrentPosition +0x34`, `Play +0x30` | U | `dis:0x4a5b0b-0x4a5d61` |
| S43 | `DS_Play` restores on `0x88780096` but does not retry `Play` | U | `dis:0x4a5d64-0x4a5d84` |
| S44 | `DS_PlayInstance` retries `Play` after `Restore` | U | `decomp:137060-137070`; `dis:0x4a6476` |
| S45 | `Stop+0x48`, `SetVolume+0x3C`, `SetPan+0x40`, `IsPlaying+0x24`, `SetVolume` clamp -10000 | U | `dis:0x4a5f25`, `0x4a71c7`, `0x4a7394`, `0x4a78f9`, `0x4a71a1` |
| S46 | `DS_GetVolume` is `+0x44` | R | `dis:0x4a714b` calls `*0x18` on the primary buffer |
| S47 | `DS_Shutdown` releases 450×(10+template); `DS_DirectSoundError` prefix `"DI: "` | U | `dis:0x4a5a7c`; `decomp:135509` |
| S48 | Distance is Manhattan `abs(dx)+abs(dy)+abs(dz)` | U | `dis:0x476441-0x47648e` |
| S49 | `pow(d, snd_pow)`, `snd_pow` default 1.039437 at `0x68e5e8` | U | `dis:0x476492`, `0x47602a-0x476039` (immediate `0x3f851eb8`), `0x47603e` cvar store |
| S50 | The volume scale is unconfirmed | R | `-(0.5+0.1*priority)`, `dis:0x4764c4-0x4764e1` |
| S51 | Volume is clamped at -10000 | P | Computed dB < -8000 is replaced by -10000 before `DS_SetVolume` (`dis:0x4764e3-0x4764f2`) |
| S52 | Pan computed only at squared planar distance ≥ 2304 (48²) | U | `dis:0x476533`, `0x4769dc`; `data:0x4e4e50` |
| S53 | Inside 48 the pan is leftover ST(0) | R | Both deltas popped; `flds 0.0` (`data:0x4e4e30`) then `__ftol` (`dis:0x476540-0x476544`, `0x4769e9-0x4769ed`) |
| S54 | Pan scale | P (omitted) | `* 1000.0` (`data:0x4e4e58`); `DS_SetPan` clamps ±10000 (`dis:0x4a736e`) |
| S55 | Bit 31 gates position refresh; clearing freezes position | U | `dis:0x476428-0x476441` |
| S56 | 10 Hz limiter and completion detection | U | `dis:0x4763a8-0x4763d7`, `0x4763f7-0x476408` |
| S57 | `SND_Register` sole caller and loader allocations | U | `calls.txt`; `decomp:103263-103300` |
| S58 | Zone tags `soundHdr`/`midi`/`midistream`; audio tables static `.data` | U | `zone-allocator.md:357-377`; table VAs inside `.data` |
| S59 | Frame walker emits kind 1 (sound), kind 7 (done), sprtype | U | `decomp:103775-103835` |
| S60 | `a4` is "volume-ish" | P | `a4` is the frame offset `entity->frame - animHdr[state].startFrame` (`decomp:103782-103784`) |
| S61 | Queue 0x200×0x18, 18 callers, savegamed | U | `decomp:80272-80305`, `76088`, `76153` |
| S62 | `FUN_00459510` is an audio drainer with kind→SND_Play | R | It copies fields and calls `PC_Interpret` (`decomp:79920-79943`) |
| S63 | `FUN_0044ec30` drains to audio | R | It unlinks/discards the queue; no `SND_Play` (`decomp:69915-69970`) |
| S64 | Real chain is pcode → `playSound` → opcode 0x28 → `CL_StartSound` → `SND_Play` | U | `decomp:72347`, `106177-106210`, `24167-24195`; `netcode.md:468` |
| S65 | Animation never calls `SND_Play` directly | U | `FUN_00475c70` callees=1 (`PC_QueueEntityMessage`) |
| S66 | `FUN_00475c70` reads/writes the two `CLACTORS+0x28` bits | R | It writes `entity+0x11c` bits `0x200`/`0x400000` (`decomp:103761-103830`) |
| S67 | `MID_Init` defaults: `midi_active` 0, `midi_volume` 1.0, ready=1 | U | `dis:0x4a7be1-0x4a7c08` |
| S68 | Song table built by `FUN_004174b0` (client console init); numbers clamped 0x7f | U | `decomp:21176-21250`, `21242` |
| S69 | `.MDS` `+0x14`=384, `+0x18`=4096, `+0x28`=ceil(dataSize/4096) | U | 21-file scan (`ALAMO` 39252→10, `BAMC` 52356→13, …) |
| S70 | `.MDS` data chunk's first dword is `0x00001000` | R | `ALAMO.MDS`: `+0x2c`=0, `+0x30`=`0xFFC`; `0x1000` is `+0x18` |
| S71 | `MID_LoadMDS` allocates `blockCount*(blockSize+0x40)` and links headers | U | `decomp:143246-143300` |
| S72 | `MID_SetChannelVolumes` loops over `DAT_00698604` (block count) | U | `dis:0x4a84b4-0x4a84e7` |
| S73 | Retail `blockCount` is 10–13 | R | 21 files: 8–16; `NUCLEAR`/`PRISON` 16 |
| S74 | `MID_MidiVolume_f` is a byte-for-byte duplicate | P | 285 B vs 272 B; reads cvar `0x69906c` (`dis:0x4a85f1-0x4a8618`) |
| S75 | `MID_StreamCallback` acts on `0x3C9` and re-queues the loop | U | `decomp:143031`; `dis` callback registered at `0x4a7ff5` |
| S76 | `MID_Status` (`0x4a95c0`) prints File/Device/…/Paused | R | `0x4a95c0` prints only `"Position ..."`; the block is `0x4aa5d0` (`decomp:144641`) |
| S77 | `MID_PlaySongNet` is the single MIDI/CD meeting point | P | `FUN_00416590` has the same pair (`decomp:20541-20560`) |
| S78 | MMRESULT map (2/4/5/7/8/0xB/0x40/0x41) | U | `decomp:143396`; `strings.txt:2541-2548` |
| S79 | CD globals `0x6920dc/0d4/0d0/0fc/2100/2104/2108/210c/2110/2114` | U | `decomp:133009-133160`, `132821-132950` |
| S80 | `CD_Init` probes/registrations/defaults (`cd_volume` 0.2, `cd_active` 1.0) | U | `decomp:132890-132945` |
| S81 | `cd_active` has no callback | P | `FUN_004a2c90` is registered (`decomp:132943`) |
| S82 | `CD_Play` gate and track-1 fallback | U | `decomp:133100-133112` |
| S83 | `0x20D` = PLAY success, `0x20C` = STOP failure, `0x20E` = OPEN | R | Binary labels: `0x20C` Not Ready, `0x20D` Stopped, `0x20E` Playing (`decomp:133949-133972`); `0x20D` is the failure branch |
| S84 | `0x20E` triggers `MCI_RESUME` | R | The command is `0x808` = MCI_STOP, not `0x80A` (`decomp:133170`) |
| S85 | `endTime = frames*60 + seconds + gameTime` | P | Arithmetic is `lowbyte*60 + secondbyte + now`; labels are minutes/seconds, not frames/seconds (`decomp:133144`, `133922`) |
| S86 | `CD_Stop` checks Playing (`0x20E`) then `0x808` | U | `decomp:133445-133447` |
| S87 | `CD_Shutdown` calls `MCI_RESUME` | R | It calls `0x808` (MCI_STOP) (`decomp:132979`) |
| S88 | `CD_Play` silent at `cd_active 0` → falls through to MIDI | R | No fallthrough; MIDI is gated on `midi_active` (`decomp:24256-24266`) |
| S89 | Console table | P | `cd_active` callback missing; `ds_play` missing; everything else matches |
| S90 | `snd_lap` is registered but never read | U | No read of `0x68e5a4` in the snapshot or fixups |
| S91 | Portability items 1–13 | P | Items 1, 3, 5, 7, 8, 10, 11 contain wrong numbers/interpretations |
| S92 | Phase-1 corrections | P | All correct except the DS1.0/DX2 claim and the volume/pan characterization |
| S93 | Open Q1: volume scale unresolved | R | Resolved: `-(0.5+0.1*priority)` |
| S94 | Open Q3: queue dispatch unresolved | R | Resolved: no direct dispatch; net chain via `0x28` |
| S95 | Open Q4: `0x4a70c0`/`0x4a7130` dead | U | `functions.csv` callers=0 |
| S96 | Open Q5: `DAT_00698604` dual use | U | Both the block count and the CC#7 loop bound |
| S97 | Open Q6: CD end-of-track poller unpinned | P | Candidate `FUN_004a2380` compares `_DAT_00692114` and stops, but there are other readers (`0x4a25d0`, `0x4a3e70`, net path) |

---

## 2. The DirectX version claim (highest stakes)

**Determination: the draft's "DirectSound 1.0 on DirectX 2" is not supported and its stated proof is false. The binary exposes a version-agnostic DirectSound buffer API.**

### 2.1 What the binary actually imports

`imports.txt` contains exactly one DirectSound import:

```
DSOUND.DLL  DirectSoundCreate  006eb4b4,004abb5e
```

`DirectSoundCreate` exists with the same three-argument signature in every DirectSound runtime from DirectX 2 through DirectX 9. There is no imported symbol, no ordinal, and no import version field that identifies the SDK. `objdump -p` shows `DLL Name: DSOUND.dll`, member `DirectSoundCreate`, hint 0, no version.

### 2.2 What the version resource says

The PE has a VERSIONINFO resource (`0x6ed3ec`, resource RVA `0x2ed3ec`): `FileVersion 1.0`, `CompanyName Raven Software Inc/Red Orb Entertainment`, `InternalName tnp`, `FileDescription Take No Prisoners Application`. It contains **no DirectX or DirectSound version field**.

### 2.3 The vtable offsets are version-stable

The recovered `dsound.h` in `research/sources/hexen2/H2W/dxsdk/sdk/inc/` (copyright 1995,1996) declares `IDirectSoundBuffer` in the order at lines 165–191. That order is **identical** to the DirectX 5/6/7/8 `IDirectSoundBuffer` order: `QueryInterface, AddRef, Release, GetCaps, GetCurrentPosition, GetFormat, GetVolume, GetPan, GetFrequency, GetStatus, Initialize, Lock, Play, SetCurrentPosition, SetFormat, SetVolume, SetPan, SetFrequency, Stop, Unlock, Restore`. Later SDKs append methods (`SetFX`, `AcquireResources`, `ReleaseResources`, `GetObjectInPath`) to `IDirectSoundBuffer8`; they do not move `GetStatus`, `Play`, `SetCurrentPosition`, `SetVolume`, `SetPan`, `Stop`, or `Restore`. Therefore the offsets `+0x24/+0x30/+0x34/+0x3C/+0x40/+0x48/+0x50` **cannot distinguish DX1 from DX5**.

Real call-site confirmation of the seven offsets the draft lists:

| Offset | Method | Call site |
|---|---|---|
| `+0x24` | `GetStatus` | `dis:0x4a5b69` (`DS_Play`), `dis:0x4a78f9` (`DS_IsPlaying`) |
| `+0x30` | `Play` | `dis:0x4a5d61` (`DS_Play`), `dis:0x4a6260` (`DS_PlayInstance`) |
| `+0x34` | `SetCurrentPosition` | `dis:0x4a5c7c` (`DS_Play`) |
| `+0x3C` | `SetVolume` | `dis:0x4a71c7` (`DS_SetVolume`), `dis:0x4a5984` (primary) |
| `+0x40` | `SetPan` | `dis:0x4a7394` (`DS_SetPan`) |
| `+0x48` | `Stop` | `dis:0x4a5f25` (`DS_StopInstance`), `dis:0x4a60d5` (`DS_StopSlot`) |
| `+0x50` | `Restore` | `dis:0x4a5d7b` (`DS_Play`), `dis:0x4a69ef` (`DS_LoadSound`) |

The draft's **extra** row is wrong: `GetVolume` is `+0x18` (`dis:0x4a714b` in `DS_GetVolume`), and the function operates on the **primary** buffer (`PTR_006985e8`), not a `(slot,inst)` secondary. `+0x44` is `SetFrequency`. A port that follows the draft's table and calls `+0x44` as `GetVolume` would call `SetFrequency`.

### 2.4 The four-argument `Play` argument is a non-argument

`IDirectSoundBuffer::Play` is `HRESULT Play(DWORD dwReserved1, DWORD dwPriority, DWORD dwFlags)` in every DirectSound version that has the interface. The observed `Play(this, 0, 0, loop)` is exactly `this + 3 args`; it is not evidence of DX1, and it is not "unexplainable" under DX5+. The draft's claim that DX5+ would decode `+0x30` as `GetPan` is simply a wrong vtable layout; no DirectX version has `GetPan` at `+0x30`.

### 2.5 Other version-adjacent facts the draft missed

- **`-3dsound` is dead.** `DS_Init` calls `FUN_0043e090("-3dsound")` and, on a hit, sets `DAT_006990c4 = 1` (`dis:0x4a5709-0x4a5725`). No code reads `DAT_006990c4`; the only references are the two writes in `DS_Init`. So the game parses a 3D-sound switch but never uses it. The `USE3DSOUND` string at `data:0x50c038` is also unreferenced.
- **No 3D interface is present.** The binary contains no `IID_IDirectSound3DListener`/`3DBuffer` GUID bytes (searched the 16-byte GUIDs), no `DSBCAPS_CTRL3D` flag (`0xE2` has no `0x08`), and no `QueryInterface` for a 3D interface. This part of the draft is correct.
- **The only DX version strings are DX3-era.** The image contains `"DirectX 3 required for network play\n"` at `data:0x514328` (xref `0x44649c`), and the shipped `TC/README.TXT` requires **DirectX 3.0a** (line 255) and reports **DirectX 5.0** testing for performance (line 114). These are not proof of the exact DirectSound SDK, but they directly contradict the draft's confident "DirectX 2 / not DX5+" framing: the game shipped into the DX3/DX5 era.

**Port consequence:** do not pin the port to a DX1-only SDK or a DX1-only header on the basis of this note. Target the stable `IDirectSoundBuffer` base layout (or `IDirectSoundBuffer8` on modern Windows), and map `GetVolume` to `+0x18`.

---

## 3. Mixer model (Task 3)

### 3.1 Channel table — correct

`DAT_006c9940`, 32 records, stride `0x1c`:

| Off | Field | Evidence |
|---|---|---|
| `+0x00/+0x04/+0x08` | x/y/z float | `decomp:104363-104365`; `SND_Update` copies from `CLACTORS+0/+4/+8` at `decomp:104140-104142` |
| `+0x0c` | emitter actor index, `-1` free | `decomp:104361`, `104381`; `dis:0x476074` in `SND_Init` |
| `+0x10` | sound index, `-1` free | `decomp:104360`; allocator tests it at `decomp:104220` |
| `+0x14` | DS instance index, `-1` free | `decomp:104358` |
| `+0x18` | last dB | `decomp:104369`, `104148` |

The scan bound is the channel-32 `+0x10` pointer `0x6c9cd0` (`dis:0x47677e`, `0x476805`). The draft's arithmetic `(0x6c9cd0 − 0x6c9940)/0x1c = 32` is **wrong**: `0x390/0x1c = 32.57`. The real array ends at `0x6c9cc0`; `(0x6c9cc0 − 0x6c9940)/0x1c = 32`. The conclusion is right, the shown division is not.

### 3.2 `SND_Play` — partially correct

| Claim | V | Evidence |
|---|:--:|---|
| Gate on `snd_active` value `0x68e5cc` | U | `dis:0x4766e0-0x4766f5` |
| Loop = `SoundRecord[abs(sound)].+0x07 & 1` | U | `dis:0x476703-0x47671d` |
| Negative index stops matching `-soundIndex` | U | `dis:0x476740-0x47675a` |
| `SND_Play(actor,-1)` stops **everything** | **R** | The `-soundIndex == -1` clause at `dis:0x47675c` is unreachable (the branch requires `soundIndex < 0`, so `-soundIndex > 0`). `-1` stops only sound #1. The all-stop helper is `FUN_00476a50`. |
| Dedup `(actor,sound)` | U | `dis:0x47678d-0x476794` |
| Cap threshold 2 / 5 on same emitter + loop flag | U | `dis:0x4767e3` (`>2`), `0x476835` (`>5`) |
| Effective cap is 2 / 5 | **R** | Cap runs before insertion; max concurrent = **3 / 6**. |
| Cap bit `0x04000000` at `CLACTORS+0x28` | U (mechanical) | `dis:0x4767b3` `testl $0x4000000,0x28(...)` |
| Bit means "5-instance sounds / rare" | **R** | The same value `0x4000000` is set on players at `entity+0x11c` in `P_SpawnPlayer` (`decomp:68740`, `68747`). No code links the `actor+0x28` bit to `SoundRecord+0x05`; 5 is the *common* retail instance count (329/397), not the rare one. |
| `DS_Play` third arg is `(origin != 0)` and dead | U | `dis:0x476889-0x476893`; `DS_Play` never reads `[esp+0x1c]` |
| `origin == NULL` → emitter `-1`, `DS_SetVolume(...,0)` | U | `decomp:104381-104382` |
| Channel 0 is used for `actor < 0`, loop forced 0 | U (omission in draft) | `dis:0x476881-0x476883` (`ebx=0`, `ebp=0`) |

### 3.3 `SND_AllocChannel` — the priority rule is not "only 10"

The disassembly is decisive:

1. Free scan `0x6c996c` → `<0x6c9cd0` step `0x1c`, returning index 1–31 (`dis:0x476608-0x476620`). Channel 0 is not in the scan.
2. Victim scan `eax=&0x6c996c`, `ecx=1`, `bl=0xa`. It compares `SoundRecord[current sound].priority` to 10 and breaks on equality (`dis:0x47662c-0x47663c`).
3. **If no priority-10 channel exists**, the loop falls through with `edi=31`, and the code compares **channel 31's** priority against the new sound and may stop it (`dis:0x476649-0x476675`). There is no "not found" branch.

Consequences:

- "Only priority-10 sounds are ever preempted" — **R**. Channel 31 is a fallback victim and can be preempted even if its priority is 9, 5, etc., provided the new priority is numerically smaller.
- "A priority-9 sound is untouchable" — **R** for channel 31; true for channels 1–30.
- "A priority-10 sound can never preempt anything" — **U** (existing ≤ new in all reachable cases).
- "First priority-10 channel, FIFO by slot" — **U** (`dis:0x47662e` scans upward).
- "31 usable voices" — **P** (31 allocatable + channel 0 global).

### 3.4 `SND_Update` — rate and distance correct; pan and volume wrong

- **10 Hz** — U (`dis:0x4763a8-0x4763d7`).
- **Manhattan** — U. The code loads listener and channel coordinates and does `fabs` on each delta then `fadds`, i.e. `|dx|+|dy|+|dz|` (`dis:0x476441-0x47648e`).
- **`snd_pow`** — U. Value field `0x68e5f4` = `snd_pow` cvar (`0x68e5e8 + 0x0c`) default `0x3f851eb8` = 1.039437 (`dis:0x476492`, `0x47602a-0x476039`).
- **Volume formula** — **R** as "unconfirmed". It is:

  ```
  dB = -(0.5 + 0.1 * priority) * pow(d, snd_pow)
  if (dB < -8000.0) dB = -10000.0
  DS_SetVolume clamps at -10000
  ```

  Evidence: `dis:0x4764c4-0x4764fd` (`SND_Update`) and `0x47695f-0x476996` (`SND_Play`). Constants: `0x4e4e38` = -0.1 (double), `0x4e4e40` = 0.5 (double), `0x4e4e48` = -8000.0f, `0x4e4e4c` = -10000.0f. `priority` is `SoundRecord+0x04` (the same byte the allocator uses). The draft's "multiplier not confirmed" is refuted; the omission of priority is the single biggest attenuation error in the note.
- **Pan threshold** 2304 (48²) — U (`dis:0x476533`, `0x4769dc`).
- **Pan inside 48** — **R**. The code pops both deltas and loads `0.0` (`0x4e4e30`) before `__ftol` (`dis:0x476540-0x476544`, `0x4769e9-0x4769ed`). Pan is centre, not a leftover ST(0).
- **Pan scale** — the draft omits it: `cos(...) * 1000.0` (`0x4e4e58`), and `DS_SetPan` clamps to ±10000 (`dis:0x4a736e-0x4a7376`). So the original uses only ±10% of DirectSound's pan range.
- **Bit 31 tracking / freeze** — U. `dis:0x476428` tests `0x80000000`; when clear the x/y/z copy is skipped and the old channel position is reused, exactly "freezes at last position".
- **Completion detection** — U. `dis:0x4763f7-0x476408` calls `DS_IsPlaying` and frees on 0.

---

## 4. The four claimed bugs (Task 4)

### 4.1 `DS_LoadSound` overrun above `instanceCount` 10

**Real defect in the original.** `DS_LoadSound` logs `"DS_LoadSound: too many instances"` when `param_4 > 10` but does not clamp (`decomp:139730-139738`); it stores the raw count at `+0x2c` and then loops `DuplicateSoundBuffer` into `instances[0 … param_4-1]` (`decomp:139780-139830`). The instance array is `+0x04…+0x2B` (10 pointers). At `param_4 = 11` the 11th write lands on `+0x2c`, i.e. it **overwrites `instanceCount` itself**; at 12+ it walks into the next `DsSlot`. The draft's "walks past `instances[10]` into the next slot" is right for >11 and slightly off for exactly 11.

**"Unreachable with retail data" is upheld.** The only caller is `SND_Register`, and its only caller is the `.SEQ` loader. `ANIMS.SEQ` is the only shipped `.SEQ` (123,444 B). Parsing its sound table (`+0x08` offset 52, `+0x0c` count 397) gives instance counts `{1:57, 2:1, 3:7, 4:3, 5:329}`, max 5, zero >10. So retail cannot trigger it. A *port* should clamp (fix), because mods can.

**User-visible consequence if triggered:** heap corruption across adjacent `DsSlot` records, then `DS_Play` reads a garbage `instanceCount` and walks arbitrary pointers. **Port: fix, do not replicate.**

### 4.2 Lost buffer calls `Restore` but never retries `Play`

**Real defect in the original, and only in `DS_Play`.** `dis:0x4a5d64-0x4a5d84`: on `0x88780096` it logs `"had to restore"`, calls `*0x50`, then returns `edi` (the instance index) without a second `Play`. `DS_PlayInstance` **does** retry: after a successful `Restore` it jumps to `LAB_004a6476` and calls `*0x30` again (`decomp:136980-137060`).

Consequence: one sound is silently lost when DirectSound purges a buffer; the channel record still points at the instance, and `SND_Update` will free it on the next 10 Hz tick because `GetStatus` says not playing. For a looping sound, the loop is lost. **Port: fix** (retry `Play` once, like `DS_PlayInstance`), or at least log the loss.

### 4.3 `MID_SetChannelVolumes` uses the block count as the channel count

**Real defect in the original.** The loop bound is `DAT_00698604` (the MIDIHDR block count) and the packed word is `(vol<<16) | 0x07B0`, incrementing the status byte per iteration (`dis:0x4a84b4-0x4a84e7`). So it sends CC#7 on channels `0 … blockCount-1`.

**The stated consequence is wrong.** I scanned all 21 retail `.MDS` files: `blockCount` is `{8,9,10,11,12,13,14,15,16}`, not 10–13. `NUCLEAR.MDS` and `PRISON.MDS` have 16, so they set all 16 channels; `ZOO.MDS` has 15 (channel 15 misses); `DISTRICT.MDS`/`LABS.MDS` have 9 (channels 9–15 miss); `RIVERWLK.MDS` has 8 (channels 8–15 miss). The correct statement is: **channels `blockCount … 15` miss CC#7; for the two 16-block files none miss it.** **Port: fix** (loop 0…15, or read a real channel count), because the original's bug is not a behavior worth preserving.

### 4.4 `midi_active` defaults to 0

**Real default, but a policy defect rather than a code bug.** `MID_Init` registers `midi_active` at `0x6990a0` with default `0` (`dis:0x4a7be1-0x4a7bee`; callback `MID_PlayCurrent` `0x4a8010`). `cd_active` defaults to 1.0 (`decomp:132950`). So on a machine with no audio CD, `CD_Play` returns early and MIDI never starts unless the user sets `midi_active 1`. The shipped `tnp.cfg` does not set it, and the launcher `.bat` does not either.

But the draft's §10 sentence "`CD_Play` is silent when `cd_active` is 0, which is why the hard-drive-install case falls through to MIDI" is **false**: `MID_PlaySongNet` calls `MID_PlayFile` only if `midi_active != 0` and `CD_Play` only if `cd_active != 0`; there is no fallback (`decomp:24256-24266`). A HDD install with `cd_active 0` and `midi_active 0` is silent. **Port: default music on** (choose MIDI or pre-rendered), and document the deviation.

### 4.5 Additional defects found (not in the draft's four)

- **Hardcoded 8-bit buffer format vs a 16-bit retail WAV.** `DS_LoadSound` builds a fixed `WAVEFORMATEX` (1 ch, 11025, 8-bit) and never reads the file's `fmt` chunk (`decomp:139790-139810`). `ROCKS.WAV` is 16-bit and is registered (index 219); no frame record references it, but its name is in `SCRIPTS.RPC`, so a script can request it and it would play at half speed/noise. `SURVDETH.WAV` is also 16-bit but is not in the `.SEQ` sound table. A port should parse the WAV format and decide whether to reproduce the original's misplay.
- **Pre-clamp discontinuity.** Any computed dB < -8000 is replaced by -10000, not smoothly clamped (`dis:0x4764e3-0x4764f2`). A port that only applies the DirectSound -10000 clamp will have a different attenuation curve in the -8000…-10000 band.
- **`.MDS` block length mismatch.** `MID_LoadMDS` sets `dwBufferLength = blockSize` (4096) but copies the per-block chunk length (typically 4092, e.g. `0xFFC`) (`decomp:143270-143310`; `ALAMO.MDS` `+0x30 = 0xFFC`). Four uninitialised bytes per block can be queued to the MIDI stream. Not in the draft.
- **`-3dsound` dead flag / `USE3DSOUND` dead string.** See §2.5.

---

## 5. Corrections to prior notes (Task 5)

| Claim | V | Ruling |
|---|:--:|---|
| `DS_Play` is `(sound, loop, unused) -> instance`; third arg dead | U | Confirmed in §2.4/§4.2. |
| `FUN_0041c1e0` is statbar/HUD init, not audio | U | It allocates `"notebuffer"`/`"talkbuffer"`, loads `statbar\*.sfd`, and makes one `SND_Play(-1, DAT_006e8b14, 0)` for a HUD sound (`decomp:24987-25120`). Excluding it is correct. |
| `FUN_004174b0` is client console init, not MIDI | U | It registers `cl_*` cvars and `target`/`printpause`/`cl_dump`/`pause`/`ShowScore`/`say*`/`conbox`/`tr_dump`, then `PushScript("text\\music.txt",1)` (`decomp:21176-21250`). It owns the song table but is not a MIDI function. |
| `SoundRecord+0x04` priority, `+0x05` instanceCount, `+0x07` bit0 loop | U | `SND_Register` `decomp:104456-104460`. |
| All audio tables are static `.data`, not zone-allocated | U | `SoundRecord` `0x6c1aa0`, `DsSlot` `0x693180`, channels `0x6c9940` are inside `.data` (`0x4eb000` + `0x1ff90c`); initialised by `SND_Init`/`DS_Init`, not `MM_Malloc`. Only the WAV payloads, `soundHdr`, `midi` filenames and `midistream` chain are zone allocations (`zone-allocator.md:357-377`). |
| "GetVolume is +0x44" | **R** | `+0x18`, and it is a primary-buffer wrapper (`dis:0x4a714b`). |
| "DirectSound 1.0 / DX2" | **R** | §2. |
| "`midi_active` default 0 means no music on HDD install" | P | Default is 0, but the stated fallthrough is false; CD and MIDI are independent gates. |
| "CD_Play 0x20D=PLAY success, 0x20C=STOP failure, 0x20E=OPEN → RESUME" | **R** | Binary's own labels at `decomp:133949-133972`: `0x20C Not Ready`, `0x20D Stopped`, `0x20E Playing`, `0x212 Open`. The code's `0x20D` branch is the **failure** branch. The command at `dis`/`decomp:133170` is `0x808` = **MCI_STOP**, not `MCI_RESUME` (`0x80A`). |
| "`MID_SetChannelVolumes` retail blockCount 10–13" | **R** | 8–16 across 21 files. |
| "`MID_MidiVolume_f` is a byte-for-byte duplicate" | P | 272 B vs 285 B; it reads the cvar value field `0x69906c` into its argument slot (`dis:0x4a85f1-0x4a8618`) and otherwise duplicates the body. Near-duplicate, not byte-for-byte. |
| "`MID_PlaySongNet` is the single point where MIDI and CD meet" | P | `FUN_00416590` (`decomp:20541`) contains the same MIDI/CD pair for the deferred `DAT_006e95a8` path; it has 0 direct callers, but the claim of uniqueness is not established. |

---

## 6. Regression check against settled facts (Task 6)

| Settled fact | Draft contradiction? | Ruling |
|---|---|---|
| Frame loop is `VP_Frame 0x480a10` | No | `SND_Update`'s only caller is `0x480a10` (`calls.txt`), so the draft's statement is consistent. |
| Lightmap size is per-face from `face+0x3a/+0x3c`, not texture/16 | No | Not mentioned. |
| Texture scroll offsets deterministic, not `qrand` | No | Not mentioned. |
| Sprite tint index `actor+0x2d`; only 3/4/8/9 pinned | No | Not mentioned. |
| `DAT_006b7e50` = `transtbl.lmp`; colormap ramp `DAT_006b8460` | No | Not mentioned. |
| `0x43e510` = MSVC CRT `__ftol`; `0x4aed40` = CRT `rand`; neither is engine code | **Partial** | The draft uses `0x43e510` as an "x87→int helper" in the mixer formula, which is behaviorally correct, but §14 calls it "with a hidden stack argument". `__ftol` takes its input in ST(0) and has no stack argument (`functions.csv:0043e510` signature `longlong FUN_0043e510(void)`). The scale is computed by the caller, not passed. A port should call `lrint`/`floor`-equivalent, not reimplement CRT. |
| `.TEX` mips raw after VPK; `value\|0x80` VBM codec at `face+0x54` | No | Not mentioned. |
| Netcode Huffman MSB-first codewords packed LSB-first; only size-ceiling fatal | No | Not mentioned. |
| Entity `+0x08` class-keyed union gated by polyobj `0x8000` | No | Not mentioned. |
| **Prior project fact:** 425/427 WAVs are 8-bit; `ROCKS.WAV` and `SURVDETH.WAV` are 16-bit | **Yes** | The draft's §5/§12 "8-bit only, no 16-bit" contradicts `PROJECT-SPEC.md` and the shipped files. My scan of all 427 WAVs: 425 × `(PCM,1,11025,8)`, 2 × `(PCM,1,11025,16)`. `ROCKS.WAV` is in `ANIMS.SEQ`. This is a regression against a settled data fact. |

No contradiction was found with the lightmap, texture-scroll, sprite-tint, transtbl/colormap, `.TEX`/VBM, Huffman, or entity-union facts. The only settled-fact conflicts are the WAV bit depth (data fact) and the characterization of `__ftol`.

---

## 7. Animation boundary (Task 7)

### 7.1 Is the agreement genuine?

**Yes, on the part that matters, and independently so.**

- `FUN_00475c70` (`decomp:103758`) has exactly one callee: `FUN_00459ba0` (`functions.csv` row `00475c70` callers=1, callees=1). It never calls `SND_Play`. It enqueues:
  - `kind = frame+0x16` (sprtype) if non-zero (`decomp:103775`);
  - `kind = 1` with `a3 = frame+0x08` (sound index) if `>= 0` (`decomp:103781-103785`);
  - `kind = 7` at chain end (`decomp:103830`).
- `PC_QueueEntityMessage` (`0x459ba0`) only appends to `DAT_0052b5d8`; it calls nothing (`functions.csv` callees=0). The queue is 0x200 × 0x18 and is `fread`/`fwrite`d by the savegame code (`decomp:76088`, `76153`).
- `FUN_00459510` copies the five fields into pcode globals and calls `PC_Interpret` (`decomp:79920-79943`); `FUN_0044ec30` drains/unlinks the queue without interpreting or playing (`decomp:69915-69970`).

So the animation note's "frame events are pcode messages, never direct audio calls" is genuine and independently verified. The audio note's "boundary is `PC_QueueEntityMessage`" is also correct.

### 7.2 The draft's "drainer" model is wrong

The draft says the drainer is `FUN_00459510` / `FUN_0044ec30` and that the `kind → SND_Play` dispatch is "not yet confirmed". In fact:

- `FUN_00459510` is the **entity pcode pump** (`PC_Interpret`), not an audio drainer.
- `FUN_0044ec30` **discards** the queue.
- There is no engine-side `kind → SND_Play` dispatch. The chain is:

  ```
  frame+0x08 → PC_QueueEntityMessage kind=1
             → PC_Interpret → entity script (`msg`/sound prim)
             → playSound 0x451ea0 / forceSound 0x451ef0 / playSoundPlayer 0x451f50
             → FUN_00478fd0 / FUN_004790d0 builds a net sound message (opcode 0x28)
             → FUN_00449190 broadcast → CL_StartSound 0x41aef0 (STARTSOUND handler)
             → SND_Play 0x4766e0
  ```

  Evidence: `FUN_00451ea0` calls `FUN_00478fd0` (`decomp:72347-72377`); `FUN_00478fd0` writes `MSG_WS` records into `DAT_006da450` and sends with `FUN_00449190` (`decomp:106177-106210`); `CL_StartSound` is `FUN_0041aef0`, net message `0x28`, and calls `SND_Play` (`decomp:24167-24195`, `netcode.md:468`); `FUN_00478fd0` writes the opcode `0x28` (`decomp:106190`). The animation note already records this chain (`animation.md:377`), including the correction that the prim does not call `SND_Play` adjacently.

The remaining unverified link is the *script* mapping of message type 1 to `playSound`; that is authored in the entity scripts, not engine code. It is not needed to refute the draft's "drainer" model.

### 7.3 The two `CLACTORS+0x28` bits

| Bit | Claim | V | Evidence |
|---|---|:--:|---|
| `0x80000000` | positioned/valid; clearing freezes position | U | `dis:0x476428` `test ebx,0x28(eax)` with `ebx=0x80000000`; when clear, the x/y/z copy is skipped (`dis:0x47642b-0x476441`). |
| `0x04000000` | 5-instance sound cap | U (effect) / **R** (semantics) | `dis:0x4767b3` tests it and raises the threshold from 2 to 5. The same value is set on players at `entity+0x11c` (`P_SpawnPlayer`, `decomp:68740`/`68747`), and no code links the `actor+0x28` bit to `SoundRecord+0x05`; the draft's "rare 5-instance sounds" is unsupported, and `animation.md`'s "sound-suppress" label is also unsupported (setting it *raises* the cap, not suppresses). |
| — | "The animation frame walker `FUN_00475c70` reads/writes these bits" | **R** | `FUN_00475c70` reads/writes `entity+0x11c`, not `CLACTORS+0x28`: `decomp:103761` (`& 0x80000000`), `103800-103830` (sets `0x200`, `0x400000`, clears them). The bit it toggles is `0x400000` (bit 22), not `0x04000000` (bit 26). The two flags are in different structures and differ by a hex digit. |

---

## 8. CD mode-constant correction (expanded)

This is the single most port-breaking error. The binary's own `CD_Status` switch labels the values:

```
0x20c -> "Not Ready"
0x20d -> "Stopped"
0x20e -> "Playing"
0x20f -> "Recording"
0x210 -> "Seeking"
0x211 -> "Paused"
0x212 -> "Open"
```

(`decomp:133949-133972`)

Therefore:

- `MCI_MODE_NOT_READY = 0x20C`, `MCI_MODE_STOP = 0x20D`, `MCI_MODE_PLAY = 0x20E`, `MCI_MODE_OPEN = 0x212`.
- `CD_Play` queries the mode after `MCI_PLAY` and does `if (uVar3 == 0x20d) { log "CD_Play: Unable to start track %d" ... } else { playing=1; endTime=...; track=... }` (`decomp:133112-133160`). So **STOP is the failure branch and PLAY is the success branch**. The draft says the reverse.
- The inner "resume" call is `mciSendCommandA(dev, 0x808, 2, 0)` (`decomp:133170`). `0x808` is **MCI_STOP**, not `MCI_RESUME` (`0x80A`). The same confusion appears in `CD_Shutdown` (`decomp:132979`, `0x808`) and `CD_Stop` (`0x808`). The draft's "MCI_RESUME" labels are wrong in all three places.
- `CD_Stop` itself checks `local_10c == 0x20e` (Playing) before `0x808` (Stop) (`decomp:133445-133447`), confirming the constants.

A port that implements the draft's mapping will treat a successfully playing CD as a failure and a stopped CD as success; CD music and `cd_next` will not work. **This must be corrected before any CD work.**

Also: the draft's `endTime = frames*60 + seconds + gameTime` is a faithful reading of `uVar5*60 + uVar4 + now`, but the field labels are suspect: the same arithmetic is minutes*60 + seconds if the low byte is minutes, and a `frames*60` term is nonsensical for CD frames (0–74). `CD_Status` prints the same packed status as `[track] mm:ss` (`decomp:133922`), which suggests the two bytes are minutes/seconds, not seconds/frames. Treat the labels as unverified.

---

## 9. Name CSV audit (Task 8)

### 9.1 Mechanical checks

All 53 rows match `functions.csv` on size and caller count. No row is missing from `functions.csv`; no size/caller mismatch was found. `SUPERSEDED_*` rows in other CSVs were ignored, as instructed; they are settled losers and are not part of the apply pass. `calls.txt` and the disassembly confirm the caller counts used in the comments (including the 21/8 site counts for `FUN_00441220`/`FUN_0041dad0`). The remaining issues are behavioral/grade issues, not table issues.

### 9.2 Per-row verdicts

`U` = name, grade and comment all defensible. `P` = name is fine, comment/grade needs a fix. `R` = name or described behavior is wrong.

| # | Addr | Name | Gr | V | Issue |
|---:|---|---|:--:|:--:|---|
| 1 | `00475fb0` | SND_Init | G | P | "Owns no state itself" is false: it zeroes `SoundRecord` (`0x1fa4` dwords at `0x6c1aa0`) and initialises all 32 channel records. |
| 2 | `00476aa0` | SND_Register | V | U | Unique `"SND_Register:"` log; sole writer; fields verified. |
| 3 | `004766e0` | SND_Play | G | P | "or all of them when soundIndex==1" is dead/wrong; "14 call sites" is 14 caller functions / 49 sites; cap is effectively 3/6. |
| 4 | `00476600` | SND_AllocChannel | G | P | "only priority-10 sounds are ever preempted" is false: channel 31 is the fallback victim when no priority-10 exists. |
| 5 | `00476390` | SND_Update | G | U | 10 Hz, bit31, Manhattan, pan threshold all correct. |
| 6 | `00476230` | SND_UpdateChannelVolume | G | P | 0 callers; it is an out-of-line duplicate of the inline body, not the live path. |
| 7 | `00476140` | SND_StopAll | G | U | 5 callers, body matches. |
| 8 | `00476090` | SND_SetActive | G | U | 135 B, 2 callers, `DS_PlayInstance`/`DS_StopSlot` split matches. |
| 9 | `00476120` | SND_SndActive_f | G | U | `ftol` + `SND_SetActive`, 22 B. |
| 10 | `00476b60` | SND_Play_f | G | P | Body matches; has unique `"usage: SNDPLAY"` self-anchor, so its G grade is inconsistent with CD_Play_f's V (see 9.3). |
| 11 | `00476ba0` | SND_Stop_f | G | P | Body matches; unique `"usage: SNDSTOP"` anchor (same grade inconsistency). |
| 12 | `00476be0` | SND_List_f | G | U | Dumps the 450-record table. |
| 13 | `00476c40` | SND_Clist_f | G | U | Dumps the 32 live channels. |
| 14 | `004a5700` | DS_Init | G | P | Primary `SetVolume` branch is dead (see H21); "DirectSound 1.0/DX2" is unproven; the `ds_play` registration is omitted. |
| 15 | `004a5a70` | DS_Shutdown | G | U | Bound `0x6985e0`, instances then template. |
| 16 | `004a67a0` | DS_LoadSound | G | P | Should be **V** (`"DS_LoadSound: ..."` strings); "8-bit only" false (two 16-bit WAVs); "scan for data chunk" false (fixed `+0x28/+0x2c`); overrun U. |
| 17 | `004a5af0` | DS_Play | V | U | Unique `"DS_Play: sound %i doesn't exist"`; instance selection/third-arg/Restore all verified. |
| 18 | `004a6260` | DS_PlayInstance | G | U | Retries `Play` after `Restore`; sole caller `SND_SetActive`. |
| 19 | `004a5f00` | DS_StopInstance | G | U | `+0x48`, 6 SND callers. |
| 20 | `004a60b0` | DS_StopSlot | G | U | `+0x48`, sole caller `SND_SetActive`. |
| 21 | `004a7190` | DS_SetVolume | G | U | `+0x3C`, clamps -10000. |
| 22 | `004a7350` | DS_SetPan | G | P | `+0x40` correct, but it also clamps ±10000 (`dis:0x4a736e-0x4a7376`); comment omits it. |
| 23 | `004a78d0` | DS_IsPlaying | G | U | `+0x24`, DSBSTATUS_PLAYING. |
| 24 | `004a7040` | DS_SetPrimaryVolume | G | U | Primary `SetVolume`; cvar callback; no direct callers. |
| 25 | `004a70c0` | DS_SetPrimaryVolume2 | G | U | Second primary wrapper, no resolvable caller. |
| 26 | `004a7130` | DS_GetVolume | G | R | Wrong offset: `+0x18`, not `+0x44`; operates on the primary buffer; returns `ftol(log2(...))-1`. |
| 27 | `004a5510` | DS_DirectSoundError | G | U | `"DI: "` prefix, 10 callers, HRESULT table. |
| 28 | `004a7b30` | MID_Init | G | U | `midi_active` default 0, `midi_volume` 1.0, ready=1. |
| 29 | `004a98f0` | MID_PlayFile | G | U | Path/stream sequence matches. |
| 30 | `004a8010` | MID_PlayCurrent | G | U | `midi_active` callback. |
| 31 | `004a94a0` | MID_LoadMDS | G | U | Body correct. The snapshot's `[V]` header is not earned by the strings (`"Invalid MDS file!"`/`"Compressed streams..."` do not name the function), so G is right (see 9.3). |
| 32 | `004a8dc0` | MID_Reset | G | U | Reset/unprepare/free. |
| 33 | `004a8470` | MID_SetChannelVolumes | G | P | Block-count loop correct; "retail 10–13" false (8–16). |
| 34 | `004a85f0` | MID_MidiVolume_f | G | P | Near-duplicate (285 vs 272 B), not byte-for-byte; reads `0x69906c`. |
| 35 | `004a8f10` | MID_StreamCallback | G | U | `0x3C9`/`MOM_STREAMDONE`, loop re-queue. |
| 36 | `004a7e80` | MID_Stop | G | U | 7 callers. |
| 37 | `004a97e0` | MID_MmError | G | U | 167 B, 4 callers, MMRESULT map. |
| 38 | `004a95c0` | MID_Status | G | R | Described behavior belongs to `0x4aa5d0`; `0x4a95c0` only queries `midiStreamPosition` and prints `"Position ..."`. |
| 39 | `004a9ed0` | MID_Play_f | G | U | `midi_play` command. |
| 40 | `004aa440` | MID_Stop_f | G | U | `midi_stop` + ready gate. |
| 41 | `004aa580` | MID_Pause_f | G | U | `midi_pause` toggle. |
| 42 | `004aa5d0` | MID_Status_f | G | U | Full status block + position. |
| 43 | `0041b010` | MID_PlaySongNet | G | P | "Single point" false (`FUN_00416590` has the same pair). |
| 44 | `004a19a0` | CD_Init | V | P | Unique `"CD_Init:"` string; V earned. `cd_active` has callback `0x4a2c90` (comment says none). |
| 45 | `004a1ef0` | CD_Play | V | R | Unique `"CD_Play:"` string; V earned. Mode constants/direction/MCI_RESUME all wrong (§8). |
| 46 | `004a2af0` | CD_Stop | G | U | Clears suppressed, `0x20E` play check, `0x808` stop. |
| 47 | `004a1d60` | CD_Shutdown | G | R | Comment says `MCI_RESUME`; the code calls `0x808` = **MCI_STOP** (`decomp:132979`). Restore/close are correct. |
| 48 | `004a2e90` | CD_SetVolume | G | U | `auxSetVolume(dev, ftol(vol*0xffff)*0x10001)`. |
| 49 | `004a30a0` | CD_Play_f | V | P | Unique `"usage: CD_PLAY"`/`"Invalid track"`; V is the same class as SND_Play_f/SND_Stop_f (G). |
| 50 | `004a3380` | CD_Stop_f | G | U | `cd_stop`. |
| 51 | `004a3490` | CD_Next_f | G | U | `cd_next` advances and calls `CD_Play`. |
| 52 | `004a36e0` | CD_Status_f | V | U | Unique `"CDAUDIO Device Status:"`; body supplies the true mode labels. (Strictly the anchor is a banner, not the function name, but the command is unambiguous.) |
| 53 | `004a3a90` | CD_Pause_f | G | U | `cd_pause` toggles `MCI_PAUSE`/`MCI_RESUME`. |

### 9.3 V-grade audit

The six V rows all have a unique string, but the rule is applied inconsistently:

- **Solid V:** `SND_Register` (`"SND_Register:"`), `DS_Play` (`"DS_Play: sound %i doesn't exist"`), `CD_Init` (`"CD_Init: No CD..."`), `CD_Play` (`"CD_Play: Unable to start track..."`).
- **Weak V by the same rule:** `CD_Play_f` (usage string, not a function name) and `CD_Status_f` (banner, not a function name).
- **Missed V:** `DS_LoadSound` has `"DS_LoadSound: original filled"` and `"DS_LoadSound: too many instances"`, i.e. exactly the same self-naming criterion as `SND_Register`/`DS_Play`, yet is graded G. The snapshot itself comments `/* [V] DS_LoadSound ... */`. It should be V.
- **Missed V if usage strings count:** `SND_Play_f` (`"usage: SNDPLAY"`) and `SND_Stop_f` (`"usage: SNDSTOP"`) are the same class as `CD_Play_f` (V) but graded G.
- **Not V despite the snapshot's `[V]`:** `MID_LoadMDS`; its strings do not name the function, so the CSV's G is correct and the snapshot comment is wrong.

**Ruling:** the "6 V / 47 G" tally is not defensible as written. A consistent application gives at least **7 V** (add `DS_LoadSound`), and up to **9 V** if command-usage anchors count (add `SND_Play_f`, `SND_Stop_f`), while `CD_Play_f`/`CD_Status_f` should be demoted to G under the strict "string names the function" reading. The CSV should either adopt a strict rule and re-grade, or document that command strings count and promote the two SND commands.

### 9.4 Dropping `0x475f30` and `0x459ba0` in favour of animation names

**Correct.** `0x475f30` is `SEQ_SoundIndexFromName` (case-insensitive scan of the animation-owned `soundHdr`, `"Too Late!\n"`) and `0x459ba0` is `PC_QueueEntityMessage` (generic 0x200-entry entity-message pool used by 18 callers, including `SEQ_PlaySounds`, `SendCollisionMessages`, and the animation walkers). Neither is audio-owned; the animation names are the right ones. The audio note's exclusion is upheld.

---

## 10. Requested corrections, ranked by port breakage

1. **Fix the CD MCI mode constants and branch direction (highest).** Use `0x20C=NOT_READY`, `0x20D=STOP`, `0x20E=PLAY`, `0x212=OPEN`; the `0x20D` branch is the failure path; `0x808` is `MCI_STOP`, not `MCI_RESUME`. Following the draft as written makes `CD_Play` treat success as failure and breaks all CD music and `cd_next`. Evidence: `decomp:133112-133172`, `133445-133447`, `133949-133972`.
2. **Fix the DirectX version claim and the `GetVolume` offset.** Do not pin a DX1-only SDK; the offsets are version-stable and the binary carries no version evidence. Correct `GetVolume` to `+0x18` (primary buffer), not `+0x44` (`SetFrequency`). The draft's own vtable table is internally inconsistent. Evidence: `imports.txt`, `dis:0x4a714b`, VERSIONINFO at `0x6ed3ec`, `data:0x514328`, `TC/README.TXT:114/255`.
3. **Fix the per-emitter cap model.** The thresholds are 2/5, but the effective concurrent maximum is **3/6** because the cap runs before the new voice is added. The same value is set on players at `entity+0x11c`; nothing links the `actor+0x28` bit to `SoundRecord+0x05`, so "rare 5-instance sounds" is wrong. Evidence: `dis:0x4767b3`, `0x4767e3`, `0x476835`, `decomp:68740`.
4. **Replace the "volume scale unconfirmed" section with the real formula.** `dB = -(0.5 + 0.1*priority) * pow(d, snd_pow)`, pre-clamp `dB < -8000 → -10000`, then `DS_SetVolume` clamp -10000. A port with the wrong multiplier/priority term changes every attenuation and the priority balance. Evidence: `dis:0x4764c4-0x4764fd`, `0x47695f-0x476996`; constants `0x4e4e38/40/48/4c`.
5. **Fix the pan model.** Inside 48 units pan is **0.0**, not leftover ST(0); outside it is `cos(atan2(dy,dx)-yaw)*1000.0`, i.e. only ±10% of DirectSound's ±10000 range. A port using the draft's "leftover" or a full-range pan will be audibly wrong. Evidence: `dis:0x4769e9-0x476a01`, `0x476540-0x476558`, `0x4e4e58`.
6. **Fix the "stop everything" negative index.** `SND_Play(actor,-1,0)` stops only sound #1; the all-stop clause at `dis:0x47675c` is unreachable. The all-stop helper is `FUN_00476a50` (`stopSound`). A port that implements "stops all" changes behavior. Evidence: `dis:0x476740-0x476786`, `decomp:104393`.
7. **Fix the allocator's victim rule.** When no priority-10 channel exists, channel 31 is the fallback victim and can be preempted by priority. "Only priority-10" and "priority-9 untouchable" are false. A port that never preempts channel 31 drops more sounds. Evidence: `dis:0x476622-0x476675`.
8. **Fix the WAV bit-depth claim and decide the `ROCKS.WAV` behavior.** 425/427 WAVs are 8-bit; `ROCKS.WAV` and `SURVDETH.WAV` are 16-bit. `DS_LoadSound` hardcodes 8-bit, so `ROCKS.WAV` (registered, index 219, script-name reachable) is misplayed. A port must either parse the `fmt` chunk (fix) or reproduce the original misplay (deviation). Evidence: `unpacked/TNP/SOUNDS/ROCKS.WAV`, `decomp:139790-139810`.
9. **Fix the `MID_SetChannelVolumes` retail range.** `blockCount` is 8–16, not 10–13; `NUCLEAR`/`PRISON` have 16 and set all channels. The bug is real, but the stated consequence is wrong. Evidence: 21-file scan; `dis:0x4a84b4-0x4a84e7`.
10. **Correct the animation "drainer".** `FUN_00459510` runs `PC_Interpret`; `FUN_0044ec30` discards. The chain is pcode message → `playSound` prim → opcode `0x28` → `CL_StartSound` → `SND_Play`. A port that looks for a direct `kind→SND_Play` dispatch will not find one. Evidence: `decomp:79920-79943`, `69915-69970`, `106190`, `24167-24195`.
11. **Correct the `CLACTORS+0x28` semantics.** Bit 31 and bit 26 are mechanically confirmed, but `FUN_00475c70` touches `entity+0x11c` bits `0x200`/`0x400000`, not `actor+0x28`; the same bit value is set on players at `entity+0x11c`. Drop "rare 5-instance" and the "animation frame walker reads/writes these bits" claim. Evidence: `decomp:103761-103830`, `68740`.
12. **Correct the `midi_active` consequence.** The default 0 is real, but there is no CD→MIDI fallback; a HDD install with both cvars 0 is silent. A port should default music on. Evidence: `dis:0x4a7be1`, `decomp:24256-24266`.
13. **Correct `DS_Init`'s primary-volume claim.** The primary `SetVolume` block is dead on first init; primary volume starts at the DirectSound default, and the 0.5 cvar is only applied when the cvar is set. A port that applies 0.5 at init will be quieter than the original. Evidence: `dis:0x4a5736`, `0x4a5949`, `0x42f9d0`.
14. **Correct the name-CSV grades/comments.** Promote `DS_LoadSound` to V; decide the `SND_Play_f`/`SND_Stop_f` grade; fix `MID_Status` (`0x4a95c0` vs `0x4aa5d0`), `DS_GetVolume`, `SND_Play`/`SND_AllocChannel`, `DS_Init`, `MID_SetChannelVolumes`, `MID_MidiVolume_f`, `MID_PlaySongNet`, `CD_Init`'s callback, and the missing `ds_play` command.
15. **Correct the `.MDS` "first dword 0x1000" and `MID_LoadMDS` block-length details.** The first data dword at `+0x2c` is 0 and the first block length at `+0x30` is `0xFFC` (e.g. `ALAMO.MDS`); `MID_LoadMDS` sets `dwBufferLength=4096` while copying 4092 bytes. Evidence: `ALAMO.MDS` header, `decomp:143270-143310`.
16. **Correct the `MID_Status`/`MID_MidiVolume_f` minor claims and the `__ftol` "hidden stack argument".** `__ftol` takes ST(0), no stack argument; `MID_MidiVolume_f` is a near-duplicate, not byte-for-byte; `MID_Status`'s full block is `0x4aa5d0`.
17. **Correct the "14 call sites" wording for `SND_Play`.** It is 14 caller functions and 49 call instructions; the CSV's "14 callers" is right.

---

## 11. Summary

- **Headline:** 13 U / 10 P / 7 R. **Sub-claims:** 57 U / 14 P / 26 R.
- **DirectX:** the draft's "DirectSound 1.0 on DirectX 2" is **not proven** and its four-argument-Play argument is false. The binary exposes a version-agnostic `IDirectSoundBuffer` API; its image string says DirectX 3 and the shipped README requires DirectX 3.0a / mentions DirectX 5.0. `GetVolume` is `+0x18`, not `+0x44`.
- **Mixer:** the channel table, 10 Hz limiter, Manhattan distance, `snd_pow` 1.039437, and 48-unit pan threshold are correct. The attenuation formula is `-(0.5 + 0.1*priority) * d^snd_pow` with a -8000→-10000 pre-clamp; pan is 0 inside 48 units and scaled by 1000; the per-emitter effective cap is 3/6 (thresholds 2/5); the allocator has a channel-31 fallback; `SND_Play(-1)` does not stop everything.
- **Bugs:** all four are real in some form. The overrun is unreachable in retail (max instance count 5). The Restore path loses one sound. The CC#7 bug is real but the retail block-count range is 8–16, not 10–13. `midi_active` defaults to 0, but there is no CD→MIDI fallback. Additional defects: 16-bit `ROCKS.WAV` loaded as 8-bit, the -8000→-10000 discontinuity, and the `.MDS` buffer-length mismatch.
- **Animation boundary:** the two notes genuinely agree that animation never calls `SND_Play` directly. The audio note's "drainer"/`kind→SND_Play` model is wrong; the real chain is pcode → `playSound` prim → net message `0x28` → `CL_StartSound` → `SND_Play`.
- **Names:** all 53 rows pass the size/caller check. The V grading is inconsistent: `DS_LoadSound` should be V; `CD_Play_f`/`CD_Status_f` are weak V; `SND_Play_f`/`SND_Stop_f` are the same class as `CD_Play_f` but graded G. Dropping `0x475f30`/`0x459ba0` in favour of the animation names was correct.
