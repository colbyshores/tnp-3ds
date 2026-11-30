# Audio Runtime Types

Evidence: `SND_Register` @ `0x476aa0` (1 caller), `DS_LoadSound` @ `0x4a67a0` (1 caller),
`MID_LoadMDS` @ `0x4a94a0` (2 callers), `MID_PlayFile` / `MID_Reset` region @ `0x4a98f0`
and `0x4a8dc0`, `FUN_004174b0` (song-table build, 1 caller), `MID_PlaySongNet`
@ `0x41b010`.

Two independent systems: DirectSound for effects, WinMM MIDI streaming (+ optional CD
audio) for music.

## `SoundRecord` — 0x48, table at `DAT_006c1aa0`

`SND_Register(slot, resId, p0, instances, p2, name)` fills one entry. The caller in
`FUN_004754d0` (the SEQ precache build) supplies `p0` from the sound entry's `+0x04`,
`instances` from `+0x05`, and `p2` from `+0x06`. Those three bytes are the three
**parameter bytes that follow the name's NUL terminator** in the `.SEQ` blob — they are
real data, not the terminator (see
[`sprite-seq.md`](sprite-seq.md#seqsoundentry--runtime-0x8)).

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `resourceId` | `(&DAT_006c1aa0)[slot * 0x12] = param_2` | confirmed |
| `+0x04` | 1 | `byte` | `flags04` | `*(byte*)(&DAT_006c1aa4 + slot*0x12) = param_3` (`DAT_006c1aa4 == DAT_006c1aa0 + 4`) | confirmed (presence) / open (meaning) |
| `+0x05` | 1 | `byte` | `instances` | `*(byte*)((int)&DAT_006c1aa4 + slot*0x48 + 1) = param_4`; then `uVar4 = (uint)param_4` passed to `DS_LoadSound` as the duplicate count | confirmed |
| `+0x06` | 1 | `byte` | `loaded` | `*(byte*)(… + 2) = 1` unconditionally | confirmed |
| `+0x07` | 1 | `byte` | `flags07` | `*(byte*)(… + 3) = param_5` | confirmed (presence) / open (meaning) |
| `+0x08` | 64 | `char[64]` | `name` | copied to `&DAT_006c1aa8` (`== DAT_006c1aa0 + 8`); stride `0x48` leaves `0x48 - 8 = 64` bytes | confirmed (extent) / probable (declared size) |

```c
typedef struct SoundRecord {   /* 0x48, stride 0x48, table DAT_006c1aa0 */
    int32_t resourceId;        /* +0x00  the .WAV resource */
    byte    flags04;           /* +0x04  first SEQ parameter byte (meaning open) */
    byte    instances;         /* +0x05  polyphony, max 10 */
    byte    loaded;            /* +0x06  set to 1 by SND_Register */
    byte    flags07;           /* +0x07 */
    char    name[64];          /* +0x08 */
} SoundRecord;
```

`SND_Register` bails out entirely when `DAT_00691444 == 0` (audio disabled) but still
records the entry, and logs `"SND_Register: error loading %s (#%d)\n"` when `DS_LoadSound`
returns `0`.

## `DsSlot` — 0x30, table at `DAT_00693180`

One slot per sound index, parallel to `SoundRecord`. **Stride is `0x30`, not
`0xc`**: `DS_LoadSound` computes the slot address with
`lea edi,[eax+eax*2]; shl edi,0x4` (`0x4a67c5`–`0x4a67cd`) ⇒ `slot * 48`, then
`mov eax,[edi+0x693180]`. The earlier `0xc` came from reading Ghidra's
`&DAT_00693180 + slot*0xc` as a byte stride when it is a **dword** index.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `IDirectSoundBuffer*` | `original` | `mov eax,[edi+0x693180]` (`0x4a67d4`); `"DS_LoadSound: original filled"` if already non-null; source of every `DuplicateSoundBuffer` call | confirmed |
| `+0x04` | 40 | `IDirectSoundBuffer*[10]` | `instances` | `lea ebp,[edi+0x693184]` (`0x4a6b5f`) is the destination of `DuplicateSoundBuffer`; the loop tail `add ebp,4; dec esi; jne` (`0x4a6c52`) walks 4-byte slots `instanceCount` times | confirmed |
| `+0x2c` | 4 | `int32` | `instanceCount` | `mov [edi+0x6931ac],esi` (`0x4a6b53`); `cmp esi,0xa` / `jle` (`0x4a6b3a`) guards it, `"DS_LoadSound: too many instances"` | confirmed |

```c
typedef struct DsSlot {                 /* 0x30, stride 0x30, table DAT_00693180 */
    IDirectSoundBuffer *original;       /* +0x00 */
    IDirectSoundBuffer *instances[10];  /* +0x04  duplicates, instanceCount used */
    int32_t             instanceCount;  /* +0x2c  <= 10 */
} DsSlot;
```

`4 + 40 + 4 = 0x30`, which is exactly the stride the address arithmetic produces.

`PTR_006985e4` is the `IDirectSound*`. Polyphony is implemented with
`IDirectSound::DuplicateSoundBuffer`, not by creating independent buffers.

## WAV blob consumed by `DS_LoadSound`

The `.WAV` resource blob is indexed at fixed offsets:

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x28` | 4 | `DWORD` | `dataSize` | `dwBytes = *(DWORD*)(blob + 0x28)` → `DSBUFFERDESC.dwBufferBytes` | confirmed |
| `+0x2c` | `dataSize` | `byte[]` | `data` | `puVar2 = blob + 0x2c`, copied into the locked buffer | confirmed |
| `+0x00` | 40 | — | — | not read — the loader never parses RIFF | open |

The engine does **not** parse the WAV header. It assumes a fixed 44-byte canonical
`RIFF/WAVE fmt data` header and reads the sample count from `+0x28`.

### Hard-coded format descriptor

`DS_LoadSound` builds a `DSBUFFERDESC` (`cbSize = 0x14`) and a `WAVEFORMATEX` on the
stack with fixed values:

| struct | offset | size | value | meaning | confidence |
| --- | --- | --- | --- | --- | --- |
| `DSBUFFERDESC` | `+0x00` | 4 | `0x14` | `cbSize` | confirmed |
| `DSBUFFERDESC` | `+0x04` | 4 | `0xe2` | `dwFlags` (raw value; bit names not asserted) | confirmed |
| `DSBUFFERDESC` | `+0x08` | 4 | `dataSize` | `dwBufferBytes` | confirmed |
| `DSBUFFERDESC` | `+0x0c` | 4 | `0` | `dwReserved` | confirmed |
| `DSBUFFERDESC` | `+0x10` | 4 | `&fmt` | `lpwfxFormat` | confirmed |
| `WAVEFORMATEX` | `+0x00` | 2 | `1` | `wFormatTag` = PCM | confirmed |
| `WAVEFORMATEX` | `+0x02` | 2 | `1` | `nChannels` = mono | confirmed |
| `WAVEFORMATEX` | `+0x04` | 4 | `11025` | `nSamplesPerSec` | confirmed |
| `WAVEFORMATEX` | `+0x08` | 4 | `11025` | `nAvgBytesPerSec` | confirmed |
| `WAVEFORMATEX` | `+0x0c` | 2 | `1` | `nBlockAlign` | confirmed |
| `WAVEFORMATEX` | `+0x0e` | 2 | `8` | `wBitsPerSample` | confirmed |
| `WAVEFORMATEX` | `+0x10` | 2 | `0` | `cbSize` | confirmed |

**Every sound in the game is 8-bit mono 11025 Hz.** Any writer tool that emits `.WAV`
files for this engine must match that exactly; the loader will not adapt.

Buffer filling uses `Lock`/`Unlock` with the two-segment wrap-around pattern, and
`DSERR_BUFFERLOST` (`0x88780096`) triggers `Restore` and an early return.

## `MdsHeader` — `.MDS` / `.MID` music blob

`MID_LoadMDS(int *blob)` at `0x4a94a0`. Rejects anything whose first dword is not
`0x46464952` (`"RIFF"`) with `"Invalid MDS file!"`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `char[4]` | `magic` = `"RIFF"` | `*param_1 == 0x46464952` | confirmed |
| `+0x14` | 4 | `int32` | `timeDivision` | `DAT_006985f8 = param_1[5]`; later `local_44 = DAT_006985f8 & 0xffff` for `midiStreamProperty(…, 0x80000001)` | confirmed |
| `+0x18` | 4 | `int32` | `blockSize` | `uVar1 = param_1[6]`; sizes each MIDIHDR buffer | confirmed |
| `+0x1c` | 4 | `int32` | `flags` | `if ((param_1[7] & 1) != 0) → "Compressed streams not supported"` | confirmed (bit 0) / open (rest) |
| `+0x28` | 4 | `int32` | `blockCount` | `DAT_00698604 = param_1[10]` | confirmed |
| `+0x2c` | — | `MdsBlock[]` | `blocks` | `piVar5 = param_1 + 0xb` | confirmed |

Offsets `+0x04..+0x10`, `+0x20..+0x24` are the RIFF/`fmt `/`data` framing and are never
read — the parser indexes by absolute offset rather than walking chunks.

### `MdsBlock` — variable length

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `streamId` | occupies the space (cursor advances past it) but is **never read** by `MID_LoadMDS` | confirmed (presence) / hypothesis (name) |
| `+0x04` | 4 | `int32` | `size` | `uVar4 = piVar5[1]`; becomes `MidiBlockHdr.cbBytesUsed` and the payload copy length | confirmed |
| `+0x08` | `size` | `byte[]` | `payload` | `puVar6 = piVar5 + 2`, copied to `hdr + 0x40` | confirmed |

Cursor advance: `piVar5 = (int*)((int)puVar6 + uVar4)` ⇒ `record + 8 + size`.

## `MidiBlockHdr` — 0x40, chain allocated as one block

`MM_Malloc(blockCount * (blockSize + 0x40), "midistream")`, stored in `DAT_006985ec`.
Each header is `0x40` bytes followed immediately by `blockSize` bytes of payload; the
stride between headers is `blockSize + 0x40`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `void*` | `lpData` | `*puVar2 = (uint)(puVar2 + 0x10)` ⇒ `hdr + 0x40` | confirmed |
| `+0x04` | 4 | `DWORD` | `cbBuffer` | `puVar2[1] = blockSize` | confirmed |
| `+0x08` | 4 | `DWORD` | `cbBytesUsed` | `puVar2[2] = block size` | confirmed |
| `+0x0c` | 4 | `DWORD` | `zero0c` | `puVar2[3] = 0` | confirmed |
| `+0x10` | 4 | `DWORD` | `zero10` | `puVar2[4] = 0` | confirmed |
| `+0x14` | 4 | `MidiBlockHdr*` | `next` | `puVar2[5] = hdr + blockSize + 0x40`, or `0` on the last; traversed as `pmh->lpNext` in `0x4a98f0` | confirmed |
| `+0x18` | 40 | — | — | `MM_Malloc` does not zero; never written | open |
| `+0x40` | `blockSize` | `byte[]` | `payload` | copy destination `puVar2 + 0x10` | confirmed |

```c
typedef struct MidiBlockHdr {   /* 0x40 header + blockSize payload */
    void              *lpData;        /* +0x00  == this + 0x40 */
    DWORD              cbBuffer;      /* +0x04 */
    DWORD              cbBytesUsed;   /* +0x08 */
    DWORD              zero0c;        /* +0x0c */
    DWORD              zero10;        /* +0x10 */
    struct MidiBlockHdr *next;        /* +0x14  0 = end of chain */
    byte               unknown_18[40];
    /* byte payload[cbBuffer] at +0x40 */
} MidiBlockHdr;
```

> **Discrepancy worth flagging.** Every header is passed to
> `midiOutPrepareHeader` / `midiStreamOut` / `midiOutUnprepareHeader` with
> `cbStruct = 0x40`, so the engine treats this as a WinMM `MIDIHDR`. The documented
> Win95 `MIDIHDR` places `lpData` at `+0x08` (after `hmNext` and a reserved dword), not
> `+0x00`. Either the engine uses a non-standard header that the Win95 driver tolerates,
> or the field roles differ from the published names. The **offsets and widths above are
> confirmed**; the WinMM field *names* are `hypothesis`. Do not rename them to look
> settled.

### MIDI globals

| global | meaning | evidence |
| --- | --- | --- |
| `DAT_006985ec` | `MidiBlockHdr*` chain head | `MID_LoadMDS`; freed with `MM_Free` in `MID_Reset` |
| `DAT_006985f8` | time division | `MID_LoadMDS` |
| `DAT_00698604` | block count | `MID_LoadMDS` |
| `DAT_00698608` | `HMIDISTRM` / `HMIDIOUT` handle | `midiStreamOpen` / `midiStreamClose` |
| `DAT_006985f4` | playing flag | set after `midiStreamRestart`, cleared on stop |
| `DAT_006985fc`, `DAT_006985f0` | state flags | set alongside `DAT_006985f4` |
| `DAT_00698600` | state flag | cleared on stop |
| `DAT_0051bd98` | device id passed to `midiStreamOpen` | `0x4a98f0` |
| `DAT_006985e4`… | callback `0x4a8f10` registered with `midiStreamOpen` | `0x4a98f0` |

Play sequence (`0x4a98f0`): `midiStreamOpen(…, 1, 0x4a8f10, 0, 0x30000)` →
`midiOutReset` → unprepare the old chain → `MID_LoadMDS` →
`midiStreamProperty(…, {8, timeDivision}, 0x80000001)` → for each header
`midiOutPrepareHeader(…, 0x40)` then `midiStreamOut(…, 0x40)` → `midiStreamRestart` →
`MID_SetChannelVolumes()`.

## `SongEntry` — 0x8, parallel arrays `DAT_006e9040` / `DAT_006e9044`

Built by `FUN_004174b0` from the script `text\music.txt` (`PushScript("text\\music.txt", 1)`).
Two parallel arrays indexed by song number, stride `0x8` (dword index `num * 2`).

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `char*` | `fileName` | `(&DAT_006e9040)[num * 2] = MM_Malloc(len, "midi")` then the name is copied in | confirmed |
| `+0x04` | 4 | `int32` | `songNumber` | `(&DAT_006e9044)[num * 2] = DAT_006c9ccc` | confirmed |

Bounds: song numbers `1..0x7f` inclusive; out of range logs
`"Song number(%i) > Max(%d): in %s\n"` and clamps the index to `0`.

`MID_PlaySongNet` (`0x41b010`) is the netcode consumer: `MSG_RL` reads the song number,
the filename is fetched (falling back to the default at `DAT_006c15c8`), prefixed into
`"MUSIC\%s"` in `DAT_006e8fc0`, then:

```c
if (_DAT_006990ac != 0.0) MID_PlayFile(&DAT_006e8fc0);   /* MIDI enabled */
if (_DAT_0069928c != 0.0) CD_Play(songNumber);           /* CD audio enabled */
```

`DAT_005253e0` holds the current song number for the CD path; `DAT_006e95a8` defers the
playback while a level load is in progress.

## Open questions

1. `SoundRecord.+0x04` and `+0x07` — both written from the SEQ parameter bytes, never
   observed being read. Their values come straight from the `.SEQ` blob (first and third
   parameter byte after the name), so a `.SEQ` sample dump is what would name them.
2. `DSBUFFERDESC.dwFlags = 0xe2` — reported raw. The bit decomposition was not verified
   against a DirectX header in this snapshot.
3. `MdsBlock.+0x00` — present in the stream, never read. Its role as a stream selector is
   an assumption from the MIDS format, not from this code.
4. `MidiBlockHdr.+0x18..+0x3f` — 40 uninitialised bytes. If the WinMM driver reads them
   (e.g. `dwFlags`, `dwUser`), the chain is relying on uninitialised memory; worth
   confirming before any reimplementation copies it verbatim.
5. `MID_SetChannelVolumes` and the `0x4a8f10` stream callback are not characterised.
6. CD-audio track table (`CD_Play`) — not extracted.
