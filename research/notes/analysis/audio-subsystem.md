# Audio subsystem — `tnp.exe` (Vampire engine) — Phase 2

**Date:** 2026-11-30
**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Evidence base:** read-only decompilation snapshot `~/tools/ws/tnp_snapshot_v1/decomp/`
(`tnp_decompiled.c`, `calls.txt`, `imports.txt`, `strings.txt`) plus retail data under
`unpacked/TNP/`. No names were applied to the binary; proposals live in `names/audio.csv`.
**Evidence standard:** PROJECT-SPEC §0.4. `V` = a unique embedded string names that function;
`G` = derived from API call-graph / control flow / data layout. No function in this note is `V`
unless it says so.
**Supersedes:** the Phase 1 draft of this file. Corrections are listed in §13.
**Companions:** `types/audio.md` (record layouts), `analysis/resource-layer.md`,
`analysis/zone-allocator.md`, `analysis/subsystem-inventory.md`, `formats/mds-music.md`.

**Scope boundary.** This note covers the audio subsystem from the mixer downward: the channel
mixer, the DirectSound effect layer, the WinMM MIDI layer, and the WinMM MCI CD layer. It stops at
the animation→audio boundary (§8), which is owned by the animation agent. It does not re-derive
`.SEQ`/`.SFD` trigger semantics, the VPK/RES resource loader internals, or the zone allocator.

---

## 0. Architecture

Three **independent** subsystems, each with its own cvars, console commands, ready-flag, and log
prefix. They share no mixer and no code path; each talks to a different OS API.

| layer | role | OS API | game data | ready flag |
|---|---|---|---|---|
| `SND_` + `DS_` | positional sound effects | **DirectSound 1.0** (`DSOUND!DirectSoundCreate`, ×1 import) | `.WAV` PCM via `RES_*` | `DAT_00691444` |
| `MID_` | background music | **WinMM MIDI streaming** | `.MDS` (RIFF/`MIDS`) | `DAT_00691450` |
| `CD_` | background music (alt) | **WinMM MCI** + `aux*` | Red-Book CD tracks | `DAT_00691454` |

`MID_` and `CD_` are two realisations of one concept. `TEXT\MUSIC.TXT` maps a song number to a
filename; `MID_PlaySongNet` (`0x41b010`) resolves the number and plays the `.MDS` when
`midi_active` is set and the CD track when `cd_active` is set. There is no DirectMusic, no
DirectSound3D (no `IDirectSound3D*` vtable call anywhere — see §5), no `waveOut*` import, and no
streamed-music path.

### DirectSound version — **REFUTED as stated** (`verification/audio-audit.md`)

> **The draft's headline claim does not survive audit.** The claimed vtable offsets are **identical from DX2
> through DX9**, so they cannot date the SDK, and the argument that the four-argument
> `Play(this,0,0,loop)` shape is "unexplainable" under later layouts is **false**. What the evidence does
> support is narrower: the binary calls a **pre-`IDirectSoundBuffer`-v6-style** interface set whose offsets
> match the recovered period header. The image itself says **"DirectX 3 required for network play"**, and
> `TC/README.TXT` requires **DX 3.0a** while mentioning DX 5.0 — so the honest reading is **DX3-era, version
> not pinned by the vtable**. A port must not assume DX2 on the strength of this note.

The vtable layout is nevertheless not the DX5+ layout most modern readers assume. The recovered period header
`research/sources/hexen2/H2W/dxsdk/sdk/inc/dsound.h` (GUIDs `IID_IDirectSound`
`279AFA83-4981-11CE-A521-0020AF0BE560`) declares the DX1 interfaces, and every indirect call site
in the binary matches that order exactly:

`IDirectSound` (byte offsets into `lpVtbl`):

| off | method | observed in |
|---|---|---|
| `0x08` | `Release` | `DS_Init`, `DS_Shutdown` |
| `0x0C` | `CreateSoundBuffer` | `DS_Init`, `DS_LoadSound` |
| `0x14` | `DuplicateSoundBuffer` | `DS_LoadSound` |
| `0x18` | `SetCooperativeLevel` | `DS_Init` |

`IDirectSoundBuffer`:

| off | method | observed in |
|---|---|---|
| `0x08` | `Release` | `DS_Shutdown` |
| `0x24` | `GetStatus` | `DS_Play`, `DS_IsPlaying` |
| `0x2C` | `Lock` | `DS_LoadSound` |
| `0x30` | `Play(offset, 0, flags)` | `DS_Play`, `DS_PlayInstance` |
| `0x34` | `SetCurrentPosition` | `DS_Play` (rewind before play) |
| `0x3C` | `SetVolume` | `DS_SetVolume`, `SND_SndVolume_f`, `DS_SetPrimaryVolume` |
| `0x40` | `SetPan` | `DS_SetPan` |
| `0x44` | **`SetFrequency`** — **corrected by the audit**; `GetVolume` is `+0x18`, not `+0x44` | `DS_GetVolume` |
| `0x48` | `Stop` | `DS_StopInstance`, `DS_StopSlot` |
| `0x4C` | `Unlock` | `DS_LoadSound` |
| `0x50` | `Restore` | `DS_Play`, `DS_PlayInstance` (buffer-lost recovery) |

Under the DX5+ layout these offsets would decode as `SetVolume`/`GetPan`/`Play`/`SetCurrentPosition`
/`SetFormat`/`SetPan`/`SetFrequency`/`Stop`/`Unlock`/`Restore`. **The audit withdrew the inference drawn
from this table:** the offset set is shared across DX2–DX9, so it dates nothing, and the four-argument
`Play(this, 0, 0, loop)` shape is not the decisive discriminator the draft claimed. The table is still the
correct map of *this* binary's calls — only the version conclusion is withdrawn. Note also that `+0x44` is
`SetFrequency` and `GetVolume` is `+0x18`. The DX1-era reading is consistent with
the observed argument counts.

---

## 1. Layer stack

```
animation / gameplay / demo / pcode
        │
        ├─ SEQ_PlaySounds(entityIdx, soundListIdx)      0x475b60   §8  (animation-owned)
        ├─ SEQ frame walker FUN_00475c70 ──► PC_QueueEntityMessage 0x459ba0   event queue
        ├─ pcode prim playSoundsOnSeq 0x45dca0 ──► SEQ_PlaySounds
        ├─ pcode prim soundIdForName  0x45dc70 ──► SEQ_SoundIndexFromName 0x475f30
        │
        ▼
SND_  mixer      SND_Play 0x4766e0 · SND_AllocChannel 0x476600 · SND_Update 0x476390
        │        32 channel records @ DAT_006c9940, stride 0x1c
        ▼
DS_   DirectSound DS_Play 0x4a5af0 · DS_SetVolume 0x4a7190 · DS_SetPan 0x4a7350
        │        450 DsSlot records @ DAT_00693180, stride 0x30
        ▼
      IDirectSoundBuffer (DX1 vtable)

MID_  MIDI       MID_PlayFile 0x4a98f0 · MID_PlayCurrent 0x4a8010 · MID_LoadMDS 0x4a94a0
        │        MIDIHDR chain @ DAT_006985ec (zone tag "midistream")
        ▼
      winmm midiStream* / midiOut*

CD_   CD         CD_Init 0x4a19a0 · CD_Play 0x4a1ef0 · CD_Stop 0x4a2af0
        │
        ▼
      winmm mciSendCommandA("cdaudio") + auxSetVolume
```

---

## 2. Verified data structures

Cross-checked against `types/audio.md`; the layouts there are correct and are not restated in full.
Points that the disassembly pins down beyond it:

**`SoundRecord` — 450 entries @ `DAT_006c1aa0`, stride `0x48`** (`.data`, **not** zone-allocated).
Written only by `SND_Register`:

| off | field | written by |
|---|---|---|
| `+0x00` | resource id (`RES_*` handle) | `SND_Register` arg 2 |
| `+0x04` | **priority**, 1–10, lower = more important | arg 4 |
| `+0x05` | **instanceCount**, 1–5 | arg 5 → forwarded to `DS_LoadSound` |
| `+0x06` | loaded flag, set to 1 unconditionally | `SND_Register` |
| `+0x07` | bit0 = **loop** | arg 6 |
| `+0x08` | name, `MAX_QPATH`-ish, copied inline | arg 7 |

The `0x48` stride is confirmed twice independently: `param_1 * 0x48` in `SND_Register` and
`(int)&DAT_006c1aa4 + idx * 0x12` (dword arithmetic, `0x12 * 4 = 0x48`) in `SND_Play` /
`SND_AllocChannel`.

**`DsSlot` — 450 entries @ `DAT_00693180`, stride `0x30`** (`.data`). `+0x00` template buffer,
`+0x04 … +0x28` = `instances[10]`, `+0x2c` = `instanceCount`. `DS_Shutdown` walks
`&DAT_00693180` up to `0x6985e0` in `0x30` steps, releasing `instances[0..9]` then the template —
which independently confirms the stride, the array length, and the field order.

**Channel record — 32 entries @ `DAT_006c9940`, stride `0x1c`** (`.data`). This is the mixer's
voice table and is the core new structure of this pass:

| off | field | notes |
|---|---|---|
| `+0x00` | origin.x (float) | live-tracked from the emitter while playing |
| `+0x04` | origin.y (float) | |
| `+0x08` | origin.z (float) | |
| `+0x0c` | **emitter client-actor index**, `-1` = unpositioned | |
| `+0x10` | **sound index** (index into `SoundRecord`), `-1` = free | the allocator tests this field |
| `+0x14` | **DS instance index** (index into `DsSlot.instances`), `-1` = free | |
| `+0x18` | last computed volume (integer dB) | recomputed at 10 Hz |

Scan bound `(0x6c9cd0 − 0x6c9940) / 0x1c = 32` ✓. **Channel 0 is never allocated**: the allocator
starts at `&DAT_006c996c` = channel 1's `+0x10`, so channel 0 is a permanent reserved slot and the
game has **31 usable voices**.

**Listener state** — written by the client frame update, read by the mixer:
`DAT_006b8090/94/98` = listener x/y/z, `DAT_006b8088` = listener yaw (radians).

**Clock** — `DAT_006bc64c` = global game time in seconds (float). Used by `SND_Update`'s rate
limiter and by `CD_Play`'s track-end estimate.

---

## 3. The mixer — `SND_Play` (`0x4766e0`)

`SND_Play(int actorIndex, int soundIndex, float *origin)`, 14 call sites. This is the single
entry point through which every sound effect in the game flows.

1. **Global gate.** If `snd_active`'s value field (`_DAT_0068e5cc`) is `0.0`, return immediately.
2. Read `loop = SoundRecord[soundIndex].+0x07 & 1`.
3. **If `0 ≤ actorIndex < 0x200`** and the `CLACTORS` array (`DAT_005253cc`) is live:
   - **Negative `soundIndex` means stop.** Scan all 32 channels; for every channel whose emitter
     equals `actorIndex` and whose sound index equals `-soundIndex` — or for which `soundIndex == 1`
     (i.e. the request was `-1`) — call `DS_StopInstance` and free the channel. **Corrected by the audit:**
     `SND_Play(actor, -1)` therefore stops **only sound #1**, not every sound on that emitter — the draft
     over-read this as a stop-all.
     `SND_Play(actor, -1, 0)` is "stop everything this actor is making".
   - **Deduplication.** If a channel already plays `(actorIndex, soundIndex)`, return. A given
     actor cannot start the same sound twice.
   - **Per-emitter concurrency cap.** Count channels with the same emitter *and the same loop flag*.
     If the count exceeds **2**, stop the matching ones. If the emitter's `CLACTORS` record
     (`stride 0xb0`) has flag bit **`0x04000000`** set at `+0x28`. **Corrected by the audit:** the thresholds are 2/5 but the **effective cap is 3/6**, not 2/5.
     This matches the retail data exactly: `ANIMS.SEQ` contains 397 sound entries with instance
     counts 1–5, and the flag bit is what distinguishes the rare 5-instance sounds.
4. **Allocate a voice** — `SND_AllocChannel(soundIndex)` (§4). `-1` → give up.
5. **Start it** — `DS_Play(soundIndex, loop, unused)` returns the `DsSlot` instance index, or `-1`
   if every instance of that sound is busy.
6. Fill the channel: `+0x10 = soundIndex`, `+0x14 = instance`, `+0x0c = actorIndex`.
   - With `origin != NULL`: copy x/y/z, compute distance → volume → `DS_SetVolume`, then pan (§6).
   - With `origin == NULL`: reset `+0x0c` to `-1` and call `DS_SetVolume(…, 0)`. Volume `0` is
     DirectSound's 0 dB = full scale, so unpositioned sounds are always maximum.

`DS_Play`'s third parameter is **never read** inside `DS_Play`; the caller passes
`(origin != 0)` into it and it is discarded. Recorded so a reimplementation does not invent meaning
for it.

---

## 4. Voice allocation and priority — `SND_AllocChannel` (`0x476600`)

```
1. scan channels 1..31 for +0x10 == -1  → return it            (free voice)
2. none free: find the FIRST channel whose SoundRecord.+0x04 (priority) == 10
3. if priority(existing) <= priority(new) → return -1           (refuse)
4. DS_StopInstance(existing); free it; return its index
5. **no priority-10 victim at all → fall back to channel 31** (audit correction: the draft omitted
   this fallback, which is why channel 31 is special rather than merely the last index)
```

Consequences, all directly implied by the code:

- Priority is **inverted**: numeric 1 is most important, 10 is "background". A new sound can only
  steal a voice from a **priority-10** sound, and only if its own priority number is strictly
  smaller. A priority-10 sound can never preempt anything and is simply dropped.
- The victim search only considers priority-10 channels. A priority-9 sound is untouchable, so a
  screen full of priority-9 sounds will silently drop new requests rather than evict them.
- Retail priority distribution over the 397 `ANIMS.SEQ` sound entries spans 1–10, so all tiers are
  exercised by shipped content.
- The "first priority-10 channel" rule is FIFO over channel index, not over play time — the oldest
  *slot*, not the oldest *sound*.

---

## 5. DirectSound layer

**`DS_Init` (`0x4a5700`)** — `DirectSoundCreate(NULL, &PTR_006985e4, 0)`;
`SetCooperativeLevel(hwnd, DSSCL_PRIORITY)`; primary buffer descriptor flags `0x81`
(`DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRLVOLUME`); `SetVolume` on the primary; allocates/zeroes the 450
`DsSlot` records; registers the `snd_volume` cvar (`DAT_006990e0`, default `0.5`, clamp `[0,1]`,
callback `DS_SetPrimaryVolume`); sets `DAT_00691444 = 1`.

**`DS_LoadSound(soundIndex, data, size, instanceCount)` (`0x4a67a0`)** — the only WAV parser in the
engine.
- Secondary descriptor flags `0xE2` = `DSBCAPS_STATIC | DSBCAPS_CTRLDEFAULT`. **No
  `DSBCAPS_CTRL3D`**, and no `IDirectSound3DListener`/`…Buffer` call exists anywhere in the binary:
  all spatialisation is done in software by `SND_Update` (§6). This is a hard constraint on any
  reimplementation that wants to claim behavioural equivalence.
- Fixed PCM format: **8-bit unsigned mono, 11 025 Hz** — hardcoded. **Audit finding:** the shipped
  `ROCKS.WAV` is **16-bit** and is registered and reachable by script name, so it is loaded with the wrong
  format and plays back corrupted. This is an original defect, not a decompiler artifact.
  The WAV payload is located by scanning for
  the `data` chunk and copied into a `Lock`/`Unlock` region.
- Instances are created with **`DuplicateSoundBuffer`**, not a second `CreateSoundBuffer` — the DX1
  way to get several playback cursors over one memory block. `instanceCount` duplicates are made
  into `instances[0 … instanceCount-1]`, and `+0x2c` records the count.
- **Latent overrun.** If `instanceCount > 10` the function logs a complaint but then stores the
  unclamped value into `+0x2c` and iterates that many times, walking past `instances[10]` into the
  next slot. Retail content never exceeds 5, so the bug is unreachable with shipped data. It must
  still be reproduced or explicitly fixed; flag it in the port.

**`DS_Play(soundIndex, loop, unused)` (`0x4a5af0`)** — returns an instance index or `-1`.
- `SoundRecord` slot empty (`DsSlot.+0x00 == 0`) → `"DS_Play: sound %i doesn't exist"` → `-1`.
- For each instance `i` in `0 … instanceCount-1`: `GetStatus(inst, &status)`; skip while
  `status & DSBSTATUS_PLAYING` (`0x1`). On a free instance: `SetCurrentPosition(inst, 0)` then
  `Play(inst, 0, 0, loop ? DSBPLAY_LOOPING : 0)`. If `Play` returns `DSERR_BUFFERLOST`
  (`0x88780096`) print `"had to restore"`, call `Restore()`, and return the index anyway — the
  sound is *not* retried after restore, so a purged buffer loses exactly one sound.
- All instances busy → `-1`.

**`DS_PlayInstance(slot, inst, loop)` (`0x4a6260`)** — the same `Play` + buffer-lost/`Restore`
retry, without the free-instance search. Only caller is `SND_SetActive`.

**`DS_StopInstance(slot, inst)` (`0x4a5f00`)** / **`DS_StopSlot(slot, inst)` (`0x4a60b0`)** — both
call `Stop` (`+0x48`) and report the error. `DS_StopInstance` is the one used by the mixer (6
callers in `SND_*`); `DS_StopSlot` has a single caller (`SND_SetActive`).

**`DS_SetVolume(slot, inst, dB)` (`0x4a7190`)** — clamps at `-10000` (DirectSound's minimum) before
`SetVolume`. **`DS_SetPan(slot, inst, pan)` (`0x4a7350`)** → `SetPan`.
**`DS_IsPlaying(slot, inst)` (`0x4a78d0`)** → `GetStatus` and test `DSBSTATUS_PLAYING`.
**`DS_GetVolume` (`0x4a7130`)**, **`DS_SetPrimaryVolume` (`0x4a7040`)**, and a second primary-volume
wrapper (`0x4a70c0`) exist; the latter two have no direct callers and are reached only as cvar
callbacks registered by pointer.

**`DS_Shutdown` (`0x4a5a70`)** — release all 450 × (10 instances + template), release
`PTR_006985e4`, clear `DAT_00691444`.

**`DS_DirectSoundError(hr)` (`0x4a5510`)**, 10 callers — decodes HRESULTs to text. Note the prefix
is literally **`"DI: "`** (DirectInput), a copy-paste leftover from the engine's input code; the
separate inline `"DS Error: …"` strings in the callers are what actually appear in the log. Keep
the string verbatim if byte-identical output matters.

---

## 6. Spatialisation

Two call sites share one formula: `SND_Play` (at spawn) and `SND_Update` (10 Hz refresh).

- **Distance** is a **Manhattan metric**: the absolute per-axis deltas are summed, not
  `sqrt(dx²+dy²+dz²)`. The sum is then passed through `pow(distance, snd_pow)` where the cvar
  `snd_pow` (`DAT_0068e5e8`) defaults to **`1.039437`** (`0x3f851eb8`). **The audit recovered the full
  attenuation law the draft left open:**

  ```
  volume_dB = -(0.5 + 0.1 * priority) * pow(distance, snd_pow)
  ```

  with a **`-8000` → `-10000` pre-clamp** before the final clamp at `-10000`. Note the attenuation is
  **priority-scaled**: a priority-1 background sound carries `-(0.6)·d^p` while a priority-10 background
  sound carries `-(1.5)·d^p`, so distant background sounds die roughly 2.5× faster than important ones.
  The draft's "scale factor not confirmed" open question is closed by the `0.5 + 0.1·priority` term.
- **Pan** is computed only when the squared planar distance from the listener is **≥ 2304**
  (i.e. ≥ 48 world units): `pan = cos(atan2(dy, dx) − listenerYaw)`, **scaled by 1000**, converted to
  integer. **Corrected by the audit:** inside 48 units the value handed to `DS_SetPan` is **`0.0`** — a
  centred pan — not "whatever the preceding expression left in `ST(0)`". The draft's leftover-`ST(0)`
  quirk was a misreading, and there is no runtime check outstanding.
- **Emitter tracking.** `SND_Update` re-reads the emitter's position from the `CLACTORS` array
  (`stride 0xb0`) every refresh, but only when the record's flag word at `+0x28` has **bit 31**
  set. A sound whose emitter loses that bit freezes at its last position rather than stopping.
- **Completion detection.** `SND_Update` calls `DS_IsPlaying`; a channel whose buffer has stopped
  playing is freed (`+0x10 = +0x14 = -1`). This is the only path that reclaims non-looping voices.
- **Rate limiter.** `SND_Update` runs at most once per **0.1 s**: it gates on
  `_DAT_0068e60c <= DAT_006bc64c` and then sets `_DAT_0068e60c = DAT_006bc64c + 0.1`. It is called
  from `VP_Frame` (`0x480a10`) every frame but only does work ten times a second. Any port that
  refreshes volumes per-frame will sound subtly different (smoother) than the original.

**`SND_SetActive(on)` (`0x476090`)** — `on == 0`: `DS_StopSlot` every positioned channel.
`on != 0` and `snd_active`: `DS_PlayInstance` every positioned channel with its loop flag. This is
the focus/pause handler (2 callers, one of them the `snd_active` cvar callback `0x476120`).

**`SND_StopAll` (`0x476140`)**, 5 callers — `DS_IsPlaying` then `DS_StopInstance` every channel.

---

## 7. Resource boundary

`SND_Register(index, resId, priority, instanceCount, loop, name)` (`0x476aa0`, `V` — unique
`"SND_Register:"` string) is the only writer of `SoundRecord`. Its **only caller** is
`FUN_004754d0`, the `.SEQ` precache loader owned by animation. That loader:
- `RES_GetData`es the `.SEQ` blob into `DAT_006c9cc0`;
- `MM_Malloc`s `animHdr` (`count@+0x24 × 8`), `soundHdr` (`count@+0x0c × 8`), `sfdHdr`
  (`count@+0x18 × 8`), `sfdPrecache` (`count@+0x30`);
- for each sound entry, `RES_FindResource(name)` then `SND_Register(i, res, name[i], …)`.

`SND_Register` then, if `DAT_00691444`, does `RES_Size(resId)` + `RES_GetData(resId)` and hands the
raw bytes to `DS_LoadSound`. So the WAV bytes come from the ordinary resource zone (tag 12,
purgable) and are **copied into a DirectSound buffer**; nothing keeps the resource alive afterwards.
That is precisely why `DSERR_BUFFERLOST` is reachable and why the `Restore` path exists.

`SEQ_SoundIndexFromName` (`0x475f30`; named in `names/animation.csv`, not in `names/audio.csv`,
because the table it reads is animation-owned) is a linear `__strcmpi` over the `soundHdr` table
(`DAT_0068e594`, stride 8, count `SeqHeader.soundCount @ DAT_006c9cc0+0x0c`), returning `0` on
miss and printing `"Too Late!\n"` if the table has not been built yet. Exposed to scripts as the
`soundIdForName` prim (`0x45dc70`).

**Zone tags touched by audio** (cross-checked against `zone-allocator.md`'s census):

| tag string | allocated by | what |
|---|---|---|
| `soundHdr` | `FUN_004754d0` | sound name/id table (animation-owned alloc, audio-owned data) |
| `midi` | `FUN_004174b0` | per-song filename strings from `TEXT\MUSIC.TXT` |
| `midistream` | `MID_LoadMDS` | the `MIDIHDR` block chain |

Everything else in the audio subsystem — the 450 `SoundRecord`s (32 400 B), the 450 `DsSlot`s
(21 600 B), the 32 channel records (896 B) — is **static `.data`/BSS**, not zone memory. Audio state
therefore survives level changes and is never purged or reloaded; only the WAV payloads move through
the zone.

---

## 8. Animation → audio boundary

Two distinct handoffs, both terminating in the same event appender:

1. **Explicit list play.** `SEQ_PlaySounds(int entityIndex, int soundListIndex)` (`0x475b60`) —
   reached from the `playSoundsOnSeq` pcode prim (`0x45dca0`, 2 sites) and from
   `FUN_0045dc70`/`soundIdForName`. This is the entry point the animation agent should treat as the
   audio API.
2. **Per-frame trigger.** The `SEQ` frame walker `FUN_00475c70` (492 B, 1 caller) advances the
   frame linked list and, for each frame crossed, emits events through
   `PC_QueueEntityMessage(entity, kind, a3, a4, a5, a6)`:
   - `kind = 1` with `a3 = sound index` from frame record `+0x08` when that field is `≥ 0`;
   - `kind = frame+0x16` (sprite/event type) when non-zero;
   - `kind = 7` when the animation runs off the end of its chain.

`PC_QueueEntityMessage` (`0x459ba0`, 193 B, **18 callers**; named in `names/animation.csv`, not in
`names/audio.csv`, because it is a generic entity-message queue rather than an audio function)
appends a fixed-size record `(kind, id, a3, a4, a5, a6)` to a global queue at `DAT_0052b5d8` — a
0x200-entry × 0x18 table that is also `fread`/`fwrite`d by the savegame code (`FUN_004acf90` /
`FUN_004ad130`), i.e. **pending sound events are serialised into savegames**. Besides
`SEQ_PlaySounds`, its callers are the animation walkers `FUN_00461700` (9 sites) and
`FUN_00467c20` (5 sites), `SendCollisionMessages` (6), `FUN_0046f1b0` (6), and `FUN_0043dba0` (4).

**The boundary is `PC_QueueEntityMessage`, not `SND_Play`.** Animation never calls `SND_Play`
directly; it enqueues, and the queue is drained elsewhere. **Corrected by both audits independently:** the
full chain is pcode → `playSound` → **net message `0x28`** → `CL_StartSound` `0x41aef0` → `SND_Play`, so
even single-player sound round-trips through the net layer. The drainer is `FUN_00459510` /
`FUN_0044ec30`, which walk `DAT_0052b5d8`; the exact `kind → SND_Play` dispatch and the meaning of
the three trailing floats (`a4` volume-ish, `a5`/`a6` passed as `0xbf800000` = `-1.0` by the frame
walker) are **not yet confirmed** — see §14.

---

## 9. MIDI subsystem

State globals, all in `.data` around `0x698…`:

| global | meaning | evidence |
|---|---|---|
| `DAT_00691450` | MIDI subsystem ready | set by `MID_Init`, cleared on prop failure |
| `DAT_00698608` | `HMIDISTRM` stream handle | `midiStreamOpen`/`Close` |
| `DAT_006985ec` | head of `MIDIHDR` chain (`lpNext` linked) | `MID_LoadMDS`, `MID_Reset` |
| `DAT_00698604` | **block count** = number of `MIDIHDR` blocks | `MID_LoadMDS` |
| `DAT_006985f8` | time division (ticks/quarter note) | `midiStreamProperty` |
| `DAT_006985f4` | playing | set/cleared around every start/stop |
| `DAT_00698600` | paused | `midi_pause` |
| `DAT_006985fc` | loop enabled | set after successful start |
| `DAT_006985f0` | `MOM_STREAMDONE` counter | incremented in the callback |
| `DAT_0051bd98` | MIDI device id | passed to `midiStreamOpen` |

**`MID_Init` (`0x4a7b30`)** zeroes the state, registers `midi_play` (`0x4a9ed0`), `midi_stop`
(`0x4aa440`), `midi_pause` (`0x4aa580`), `midi_status` (`0x4aa5d0`), the `midi_volume` cvar
(`DAT_00699060`, default `1.0`, clamp `[0,1]`, callback `MID_MidiVolume_f`) and the `midi_active`
cvar (`DAT_006990a0`, **default `0`**, callback is `MID_PlayCurrent` itself, so setting the cvar
immediately starts playback), then sets `DAT_00691450 = 1`.

**Song table.** Built by `FUN_004174b0` — which is the *client* console init, not an audio function;
the BFS misattributed it. It `PushScript("text\music.txt", 1)` and for each `<number> <file>` token
pair stores the number at `DAT_006e9044 + n*8` and an `MM_Malloc(len,"midi")` copy of the filename
at `DAT_006e9040 + n*8`. Song numbers are clamped to `0x7f`; out-of-range prints
`"Song number(%i) > Max(%d): in %s\n"`. The table is a **sparse 128-entry array indexed by song
number**, owned by the client, read by `MID_PlaySongNet`.

**`.MDS` container** — verified against `DEFAULT.MDS` and 6 `MUSIC\*.MDS`:
`RIFF`/`MIDS` with a 12-byte `fmt ` chunk. `+0x14` = time division = **384** in every file;
`+0x18` = block size = **4096** in every file; `+0x24` = data size; `+0x28` = block count, which is
exactly `ceil(dataSize / 4096)` in all seven files. **Audit correction:** retail `blockCount` spans **8–16**,
not the 10–13 the draft reported. The `.MDS` buffer length is **4096 but only 4092 bytes are copied**, so the
tail of each block is uninitialised. The `data`
chunk's first dword is 0x00001000 and the payload is a raw MIDI byte stream.

**`MID_PlayFile(path)` (`0x4a98f0`)** — the whole play path:
1. gate on `DAT_00691450`; copy the path into a 64-byte local and force the extension to `.mds`
   (`FUN_0043e110`); `RES_FindResource`.
2. If already playing: clear playing/paused and `midiStreamStop`.
3. `RES_Lock` (`FUN_0046fee0`) → `RES_GetData` → `midiStreamClose` the old stream.
4. `midiStreamOpen(&h, &DAT_0051bd98, 1, 0x4a8f10, 0, CALLBACK_FUNCTION)` — `0x4a8f10` is the
   stream callback (§ below).
5. `midiOutReset`; then either `midiOutUnprepareHeader` over the old chain (reset-ok path) or
   `MM_Free(DAT_006985ec)` (reset-failed path).
6. `MID_LoadMDS(data)` builds the chain: `MM_Malloc(blockCount * (blockSize + 0x40), "midistream")`,
   i.e. one `MIDIHDR` (0x40 bytes) header per 4096-byte block, `lpNext`-linked.
7. `midiStreamProperty(h, &{8, timeDivision}, MIDIPROP_SET | MIDIPROP_TIMEDIV)`
   (`0x80000001`, struct version 8).
8. `midiOutPrepareHeader(h, hdr, 0x40)` + `midiStreamOut(h, hdr, 0x40)` for every block, then
   `midiStreamRestart`. On success: `MID_SetChannelVolumes()`, `playing = 1`, `loop = 1`,
   `doneCounter = 0`.
9. `RES_Unlock` (`FUN_0046ff70`).

Every WinMM call funnels its `MMRESULT` through a shared nine-case decoder that prints
`"MIDI Error: " + name + " (%s)\n"` with the operation label `Open` / `Close` / `Reset` / `Stop` /
`PrepareProp` / `PlayPrepare` / `PlayQueue` / `PlayRestart` / `channel vol`. The mapping is
`2`=Bad device id, `4`=Device already allocated (reboot), `5`=Invalid handle, `7`=No Memory,
`8`=Not supported, `0xb`=Invalid parameter, `0x40`=Unprepared, `0x41`=Still playing, else Unknown.
`MID_MmError` (`0x4a97e0`) is the extracted helper (4 callers); the other sites are inlined copies.

**`MID_StreamCallback` (`0x4a8f10`)** — `midiStreamOpen`'s callback. It acts only on
`param_2 == 0x3C9` = **`MOM_STREAMDONE`**. Each done message increments `DAT_006985f0`; when the
count reaches `blockCount` **and** looping is on, it re-prepares and re-queues the entire chain and
calls `midiStreamRestart` — that is the seamless loop. On any failure in that path it unwinds with
`midiOutReset` + `UnprepareHeader` + `MM_Free`. Note the callback **duplicates** the body of
`MID_SetChannelVolumes` inline rather than calling it.

**`MID_SetChannelVolumes` (`0x4a8470`)** — `vol = clamp(ftol(midi_volume * 127), 0, 127)` (scale
inferred, clamp confirmed via `FUN_0042c260(v, 0, 0x7f)`), then for `ch = 0 … DAT_00698604-1` sends
`midiOutShortMsg(h, (vol << 16) | 0x0B0 + ch)` — i.e. **CC#7 (channel volume) on channels
0 … blockCount-1**. Using the *block count* as the channel count is an original bug: with retail
files `blockCount` is **8–16** (audit correction, not 10–13), so channels 13–15 never receive the volume CC and keep whatever volume
the MIDI file itself sets. `MID_MidiVolume_f` (`0x4a85f0`, the `midi_volume` cvar callback) is a
byte-for-byte duplicate of this function.

**`MID_Reset` (`0x4a8dc0`)** — `midiOutReset`, then `UnprepareHeader` over the chain (only when
reset succeeded) and `MM_Free` the chain. **`MID_Stop` (`0x4a7e80`)**, 7 callers — `midiStreamStop`
if playing, clears playing + paused. `midi_stop` (`0x4aa440`) is the same plus a ready gate.
`midi_pause` (`0x4aa580`) toggles `midiStreamPause`/`midiStreamRestart` via the paused flag.

**`MID_Status` (`0x4aa5d0`)** — prints `File / Device / Playing / Repeat / Volume / NumBuffs /
Paused` and then `midiStreamPosition`, formatting the `MMTIME` by `wType` (ms / sample / byte /
SMPTE / ptr / ticks). This function is the authority for the field meanings above.

---

## 10. CD subsystem

| global | meaning |
|---|---|
| `DAT_00691454` | CD subsystem ready |
| `DAT_006920dc` | MCI device id (from `MCI_OPEN` on `"cdaudio"`) |
| `DAT_006920d4` | aux device id (digital technology) |
| `DAT_006920d0` | saved original aux volume |
| `DAT_006920fc` | aux volume control available |
| `DAT_00692100` | current track |
| `DAT_00692104` | playing |
| `DAT_00692108` / `+0x0c` | track length seconds / frames |
| `DAT_00692110` | suppressed flag (set by stop paths, cleared by play) |
| `_DAT_00692114` | estimated track end time (game seconds) |

**`CD_Init` (`0x4a19a0`, `V`)** — `mciSendCommandA(0, MCI_OPEN, MCI_OPEN_ELEMENT|MCI_OPEN_TYPE|
MCI_OPEN_SHAREABLE, {lpstrDeviceType="cdaudio"})`. Then `auxGetNumDevs`/`auxGetDevCapsA` looking for
`wTechnology == AUX_TECHDIGITAL`, saving that device's current volume so it can be restored. Then
two `MCI_STATUS` probes (`MMS_NUMBER` = track count, `MMS_LENGTH`) — a zero track count prints
`"CD_Init: No CD with audio tracks found\n"`. Registers `cd_play` (`0x4a30a0`), `cd_stop`
(`0x4a3380`), `cd_next` (`0x4a3490`), `cd_status` (`0x4a36e0`), `cd_pause` (`0x4a3a90`), plus cvars
`cd_repeat` (`DAT_006992c0`, default 1.0), `cd_volume` (`DAT_00699240`, default **0.2**, callback
`CD_SetVolume`) and `cd_active` (`DAT_00699280`, default 1.0). **`0x808` is `MCI_STOP`, not `MCI_RESUME`** (audit correction).
Every MCI failure is reported via
`mciGetErrorStringA` as `"MCI: %s\n"`, with `"Unknown error"` substituted for an empty string.

**`CD_Play(track)` (`0x4a1ef0`, `V`)**, 6 callers — gated on ready ∧ `cd_active != 0` ∧ `track > 0`
∧ track-count known ∧ `!suppressed`. If `track > trackCount`, **fall back to track 1**. Query the
track start with `MCI_STATUS(MCI_STATUS_ITEM|MCI_STATUS_TRACK|MCI_STATUS_TRACK_COUNT,
MMS_FROMTRACK)` in CD-MSD, then `MCI_PLAY(MCI_FROM|MCI_TO)` with the packed CD-MSD range. Verify
with `MCI_STATUS(MMS_MODE)` — **the draft had these constants inverted; corrected by the audit.** The real
MCI mode values are **`0x20C` = NotReady, `0x20D` = Stopped, `0x20E` = Playing, `0x212` = Open**, and
**`0x20D` is the failure branch**, not success: `0x20D` prints `"CD_Play: Unable to start track %d\n"`;
`0x20E` (Playing) is the success path, and `0x212` (Open, no disc) triggers
`MCI_RESUME`. On success record the track, its seconds/frames, and
`endTime = frames*60 + seconds + gameTime`.

**`CD_Stop` (`0x4a2af0`)**, 6 callers — clear suppressed, query mode, `MCI_STOP` if playing.
**`CD_Shutdown` (`0x4a1d60`)**, 1 caller from the engine teardown (`0x47e320`) — restore the saved
aux volume, `MCI_RESUME`, `MCI_CLOSE`, clear ready.
**`CD_SetVolume` (`0x4a2e90`)** — `auxSetVolume(auxDev, ftol(cd_volume * 0xffff) * 0x10001)`, the
standard both-channel stereo packing.

Note the CD layer plays a **single track** and estimates its end from the CD-MSD length against the
game clock; `cd_next` (`0x4a3490`) is the advance path. `CD_Play` is silent when `cd_active` is 0,
which is why the hard-drive-install case falls through to MIDI.

---

## 11. Console surface

| name | kind | default | clamp | callback |
|---|---|---|---|---|
| `snd_active` | cvar | 1.0 | — | `SND_SndActive_f` `0x476120` → `SND_SetActive` |
| `snd_pow` | cvar | 1.039437 | — | — (attenuation exponent) |
| `snd_lap` | cvar | 1.0 | — | — (purpose not determined, §14) |
| `snd_volume` | cvar | 0.5 | [0,1] | `DS_SetPrimaryVolume` `0x4a7040` |
| `snd_play` | cmd | — | — | `0x476b60` → `SND_Play(-1, id, 0)` |
| `snd_stop` | cmd | — | — | `0x476ba0` |
| `snd_list` | cmd | — | — | `0x476be0` |
| `snd_clist` | cmd | — | — | `0x476c40` (dumps channels, priority, loop) |
| `midi_active` | cvar | **0** | — | `MID_PlayCurrent` `0x4a8010` |
| `midi_volume` | cvar | 1.0 | [0,1] | `MID_MidiVolume_f` `0x4a85f0` |
| `midi_play` / `midi_stop` / `midi_pause` / `midi_status` | cmd | — | — | `0x4a9ed0` / `0x4aa440` / `0x4aa580` / `0x4aa5d0` |
| `cd_active` | cvar | 1.0 | — | — |
| `cd_repeat` | cvar | 1.0 | [0,1] | — |
| `cd_volume` | cvar | **0.2** | [0,1] | `CD_SetVolume` `0x4a2e90` |
| `cd_play` / `cd_stop` / `cd_next` / `cd_status` / `cd_pause` | cmd | — | — | `0x4a30a0` / `0x4a3380` / `0x4a3490` / `0x4a36e0` / `0x4a3a90` |

Registrars: `SND_Init` `0x475fb0` (snd cmds + `snd_active`/`snd_pow`/`snd_lap`), `DS_Init`
(`snd_volume`), `MID_Init` `0x4a7b30`, `CD_Init`.

---

## 12. Portability notes

Concrete behaviours a port must preserve or consciously deviate from:

1. **DirectSound 1.0 vtable**, not DX5+ (§0). Any modern-DX port must remap every call.
2. **31 usable voices**, channel 0 permanently reserved.
3. **Priority preemption only against priority 10**, first-channel-in-index order (§4).
4. **Per-emitter cap 2 / 5** keyed on `CLACTORS+0x28` bit `0x04000000`, and the dedup rule (§3).
5. **Manhattan distance**, exponent cvar `snd_pow` ≈ 1.0394, pan only beyond 48 units, and the
   pan-without-`cos` path inside 48 units (§6).
6. **10 Hz mixer refresh**, not per-frame (§6).
7. **8-bit mono 11 025 Hz only.** No 16-bit, no stereo, no rate other than 11 025.
8. **`DuplicateSoundBuffer` instances** and the `instanceCount > 10` overrun (§5).
9. **Buffer-lost handling loses one sound** — `Restore` is called but `Play` is not retried (§5).
10. **`midi_active` defaults to 0** while `cd_active` defaults to 1; a fresh install with no CD
    therefore plays no music until the cvar is set.
11. **`MID_SetChannelVolumes` uses block count as channel count** (§9).
12. **Pending sound events are in savegames** via the `DAT_0052b5d8` queue (§8).
13. **`"DI: "` prefix** in `DS_DirectSoundError` (§5).

---

## 13. Corrections to the Phase 1 draft

- Phase 1 described the layer as generic DirectSound. It is specifically **DirectSound 1.0 /
  DirectX 2**, provable from the vtable offsets and the recovered period header. Every vtable-based
  statement in the draft should be re-read under that layout.
- Phase 1 treated `DS_Play`'s signature as `(sound, instance, loop)`. Correct:
  **`DS_Play(soundIndex, loop, unused)` → instance index or `-1`**; the instance is *selected* by
  `DS_Play` via `GetStatus`, not passed in, and the third parameter is dead.
- Phase 1 did not identify the mixer at all. The 32-channel table at `DAT_006c9940` with stride
  `0x1c`, its allocator, its priority rule, its dedup rule, and its 10 Hz refresh are new and are
  the substance of this pass.
- Phase 1's "listener globals `DAT_006b8090/94/98`, yaw `DAT_006b8088`" is confirmed, but the
  distance metric is **Manhattan**, not Euclidean, and the exponent is the `snd_pow` cvar rather
  than a constant.
- Phase 1 flagged `FUN_0041c1e0` (1621 B) as the largest audio function. It is **not** audio — it is
  the statbar/HUD init that happens to call `SND_Play` once. Likewise `FUN_004174b0` is client
  console init (it does own the `music.txt` song table, but is not a MIDI function). Both are BFS
  misattributions in `subsystem-inventory.md`'s audio bucket and are excluded from `names/audio.csv`.
- The Phase 1 note about `SND_Register`'s argument roles is refined: `+0x04` = priority,
  `+0x05` = instanceCount (forwarded to `DS_LoadSound`), `+0x06` = loaded, `+0x07` bit0 = loop.
- The deleted "`SoundRecord.flags04` always 0" claim stays deleted; `+0x04` is the priority field and
  retail values span 1–10.

---

## 14. Open questions

1. **Volume scale.** The mapping from distance to integer dB is folded into an x87 expression
   Ghidra elides (`FUN_0043e510` with a hidden stack argument). The `pow(d, snd_pow)` shape, the
   `-10000` floor, and the Manhattan metric are confirmed; the multiplier and the cutoff distance
   are not. Needs a runtime probe or careful x87 stack tracing.
2. **`snd_lap`** (`DAT_0068e598`, default 1.0) is registered but no read site was located in the
   audio functions examined. Possibly dead, possibly read through a computed address.
3. **Sound-event queue drain.** The `kind → SND_Play` dispatch in `FUN_00459510` / `FUN_0044ec30`
   and the meaning of the three trailing floats (`a4`, and `a5`/`a6` = `-1.0` from the frame walker)
   are unconfirmed. This is the one gap that blocks a fully specified animation↔audio contract.
4. **`FUN_004a70c0`** (a second primary-volume wrapper) and **`FUN_004a7130`** (`GetVolume`) have no
   resolvable callers; they may be dead code or reached via a table not yet identified.
5. **`DAT_00698604` dual use.** It is both the `MIDIHDR` block count and the CC7 channel count. The
   `.MDS` files prove it is `ceil(dataSize/blockSize)`, so the channel-count use is definitively a
   bug, but whether the original authors intended a separate header field is unknowable from the
   binary.
6. **CD end-of-track handling.** `CD_Play` records an estimated end time in `_DAT_00692114`, but the
   code that compares it against `DAT_006bc64c` and triggers `cd_next` was not pinned to a specific
   poller; `cd_repeat`'s consumer is likewise unconfirmed.
