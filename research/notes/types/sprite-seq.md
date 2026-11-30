# Sprite / SEQ Runtime Types

Evidence: `FUN_004754d0` (SEQ precache build, 1 caller), `FUN_004757d0` (anim lookup by
name), `FUN_00475820` (frame accessor), `SEQ_ModelFromHandle` @ `0x475850` (12 callers),
`SEQ_SetState` @ `0x475910`, `SEQ_SetStateAtEquivFrame` @ `0x475a30`, `FUN_00475ae0`
(next-frame), `SEQ_PlaySounds` @ `0x475b60`, plus the entity-array accessors around
`DAT_005245d0`.

`.SEQ` is the **animation registry**: one blob (`anims.seq`) that indexes every sound,
every `.SFD` sprite file, every named animation state, and a flat table of sprite frames
that link into `.SFD` resources.

## `SeqHeader` — `.SEQ` blob header

`DAT_006c9cc0 = RES_GetData(FUN_0046fff0("anims.seq"))`. Version is checked immediately:
`if (*(int*)(DAT_006c9cc0 + 4) != 4) → "MisMatched Sequence file versions! (%d != %d)"`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | — | — | never read | open |
| `+0x04` | 4 | `int32` | `version` (must be 4) | `0x4754d0`, version check | confirmed |
| `+0x08` | 4 | `int32` | `soundNameOffset` | `pcVar11 = *(int*)(DAT_006c9cc0 + 8) + DAT_006c9cc0` | confirmed |
| `+0x0c` | 4 | `int32` | `soundCount` | `MM_Malloc(*(DAT_006c9cc0 + 0xc) << 3, "soundHdr")` | confirmed |
| `+0x10` | 4 | — | — | never read | open |
| `+0x14` | 4 | `int32` | `sfdNameOffset` | `pcVar10 = *(int*)(DAT_006c9cc0 + 0x14) + DAT_006c9cc0` | confirmed |
| `+0x18` | 4 | `int32` | `sfdCount` | `MM_Malloc(*(DAT_006c9cc0 + 0x18) << 3, "sfdHdr")` | confirmed |
| `+0x1c` | 4 | — | — | never read | open |
| `+0x20` | 4 | `int32` | `animNameOffset` | `puVar13 = *(int*)(DAT_006c9cc0 + 0x20) + DAT_006c9cc0` | confirmed |
| `+0x24` | 4 | `int32` | `animCount` | `MM_Malloc(*(DAT_006c9cc0 + 0x24) << 3, "animHdr")` | confirmed |
| `+0x28` | 4 | — | — | never read | open |
| `+0x2c` | 4 | `int32` | `frameTableOffset` | `DAT_0068e58c = *(int*)(DAT_006c9cc0 + 0x2c) + DAT_006c9cc0` | confirmed |
| `+0x30` | 4 | `int32` | `frameCount` | `MM_Malloc(*(DAT_006c9cc0 + 0x30), "sfdPrecache")` (one flag byte per frame) and every frame loop bound | confirmed |

```c
typedef struct SeqHeader {         /* all offsets blob-relative */
    int32_t unknown_00;
    int32_t version;               /* +0x04  == 4 */
    int32_t soundNameOffset;       /* +0x08 */  int32_t soundCount;  /* +0x0c */
    int32_t unknown_10;
    int32_t sfdNameOffset;         /* +0x14 */  int32_t sfdCount;    /* +0x18 */
    int32_t unknown_1c;
    int32_t animNameOffset;        /* +0x20 */  int32_t animCount;   /* +0x24 */
    int32_t unknown_28;
    int32_t frameTableOffset;      /* +0x2c */  int32_t frameCount;  /* +0x30 */
} SeqHeader;
```

## Runtime tables built from the blob

| global | table | stride | alloc tag | count source |
| --- | --- | --- | --- | --- |
| `DAT_0068e594` | sound entries | `0x8` | `"soundHdr"` | `SeqHeader.soundCount` |
| (local `puVar6`, freed) | sfd entries | `0x8` | `"sfdHdr"` | `SeqHeader.sfdCount` |
| `DAT_0068e590` | anim entries | `0x8` | `"animHdr"` | `SeqHeader.animCount` |
| `DAT_0068e58c` | frame records (in-blob, not a copy) | `0x18` | — | `SeqHeader.frameCount` |
| `DAT_0068e588` | frame "used this level" flags | `0x1` | `"sfdPrecache"` | `SeqHeader.frameCount` |

`DAT_0068e58c` points **into the `.SEQ` blob**; the loader patches it in place, replacing
frame `+0x00` indices with resource ids and frame `+0x16` sprtypes with remapped values.
That is why the frame record is documented as both on-disk and runtime.

## `SeqSoundEntry` — runtime 0x8

Let `L = strlen(name)`. The three runtime parameter bytes are read from
`name[L+1]`, `name[L+2]`, `name[L+3]` — the bytes **after** the terminator, not the
terminator itself.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `char*` | `name` | `DAT_0068e594[iVar8*2] = (uint)pcVar11` | confirmed |
| `+0x04` | 1 | `byte` | `param04` | asm `0x4755ea` `mov 0x1(%esi,%ecx,1),%al` with `ecx = L` ⇒ `name[L+1]`, stored by `mov %al,0x4(%ecx,%ebx,8)` (`0x4755fa`). In the decompiler the scan variable is `strlen+1`, so `pcVar11[uVar5]` *is* `name[L+1]`. Forwarded to `SND_Register` `param_3` → `SoundRecord.+0x04` | confirmed (offset) / open (meaning) |
| `+0x05` | 1 | `byte` | `instances` | `mov -0x1(%esi),%dl` after two `inc %esi` (`0x475603`) ⇒ `name[L+2]`; passed as `param_4` to `SND_Register`, which forwards it to `DS_LoadSound` as the `DuplicateSoundBuffer` count | confirmed |
| `+0x06` | 1 | `byte` | `flags06` | `mov -0x1(%esi),%cl` (`0x475611`) ⇒ `name[L+3]`; `SND_Register` `param_5` → sound record `+0x07` | confirmed (offset) / open (meaning) |
| `+0x07` | 1 | — | — | | open |

**On-disk encoding is variable-length and self-delimiting:**
`char name[]; u8 nul; u8 param04; u8 instances; u8 flags06;` — the cursor advances by
`strlen(name) + 4` (`0x4755f8`–`0x475606`: `lea esi,[esi+ecx+1]` then three `inc esi`,
i.e. `name + L + 4`; the decompiler renders the same as `pcVar11 + uVar5 + 3` where
`uVar5 = L + 1`). The three parameter bytes sit *after* the terminator, which is why the
record has no separate terminator field. (The earlier claim that `+0x04` was the
terminator and therefore "always 0" came from reading the decompiler's `uVar5` as
`strlen`; it is `strlen + 1`.)

The resource name is built as `"sounds\<name>.wav"` (`FUN_004ae2d0(local_40, "sounds\\%s.wav", name)`)
and resolved with `RES_FindResource`.

## `SeqSfdEntry` — runtime 0x8 (temporary)

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `resourceId` | `*puVar9 = RES_FindResource("sprites\<name>.sfd")` | confirmed |
| `+0x04` | 4 | `char*` | `name` | `puVar9[1] = (uint)pcVar10` | confirmed |

Freed with `MM_Free(puVar6)` at the end of `FUN_004754d0`; only the resolved resource ids
survive, copied into the frame table.

## `SeqAnimEntry` — runtime 0x8

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `char*` | `name` | `DAT_0068e590[iVar8*2] = (uint)puVar13`; compared case-insensitively by `FUN_004757d0` (`__strcmpi`) | confirmed |
| `+0x04` | 4 | `int32` | `startFrame` | `DAT_0068e590[iVar8*2+1] = *puVar9` — dword at `name + strlen + 1` (asm `0x4756d9` `lea 0x1(%edx,%ecx,1),%edx; mov (%edx),%ecx`); used as a frame index by `SEQ_SetState` (`piVar1[2] = *(DAT_0068e590 + 4 + state*8)`) | confirmed |

**On-disk encoding:** `char name[]; u8 nul; u8 b0; u8 b1; u8 b2; u8 b3;` — the dword is
read from the four bytes immediately after the terminator and the cursor advances by
`strlen + 5` (`0x4756d9`–`0x4756df`: `lea 0x1(%edx,%ecx,1),%edx` then `add 0x4,%edx`).
Only the dword as a whole is ever read, and only as a frame index, so the individual
bytes `b0..b3` are not separable from the code. Marked `open`.

`FUN_004757d0(name)` returns the anim index by case-insensitive linear scan, `-1` if
absent.

## `SeqFrame` — 0x18 (in-blob, patched in place)

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `sfdIndex` → `resourceId` | loader: `< 0` ⇒ `RES_FindResource("default.sfd")`, else `sfdTable[sfdIndex].resourceId`; result written back over the field | confirmed |
| `+0x04` | 4 | `int32` | `modelArg` | `FUN_00439c00("seq_man.c", 0xb1, RES_GetData(rec+0), *(int*)(DAT_0068e58c + 4 + handle*0x18))` in `SEQ_ModelFromHandle`; also returned by `FUN_00475820` | confirmed (presence) / probable (name) |
| `+0x08` | 4 | `int32` | `soundIndex` | `SEQ_PlaySounds`: `if (-1 < *(int*)(DAT_0068e58c + 8 + i*0x18)) FUN_00459ba0(ent, 1, (float)*(int*)(rec+8), …)` | confirmed |
| `+0x0c` | 4 | `int32` | `nextFrame` | `SEQ_SetAtEquivFrame` / `SEQ_PlaySounds` follow it and stop when `< 0`; `FUN_00475ae0` returns `rec+0x0c` when `>= 0` else the current index | confirmed |
| `+0x10` | 4 | `float` | `duration` | `SEQ_SetState`: `piVar1[3] = *(float*)(DAT_0068e58c + 0x10 + frame*0x18) * ent[0x5d] + DAT_006bc64c - …` | confirmed |
| `+0x14` | 2 | — | — | never written | open |
| `+0x16` | 2 | `int16` | `sprType` | loader: `sVar2 = *(short*)(DAT_0068e58c + 0x16 + i); if (sVar2 < 0xf) v = *(short*)(&DAT_00517fd0 + sVar2*4); else v = 0;` then written back | confirmed (mechanism) / probable (name) |

```c
typedef struct SeqFrame {          /* 0x18, in the .SEQ blob, patched in place */
    int32_t sfdResource;           /* +0x00  was an sfd table index on disk */
    int32_t modelArg;              /* +0x04 */
    int32_t soundIndex;            /* +0x08  -1 = silent */
    int32_t nextFrame;             /* +0x0c  -1 = last frame of the state */
    float   duration;              /* +0x10 */
    int16_t unknown_14;
    int16_t sprType;               /* +0x16  remapped through DAT_00517fd0 */
} SeqFrame;
```

Frame chains are **linked lists, not runs**: `nextFrame` at `+0x0c` may point anywhere,
and `SEQ_SetStateAtEquivFrame` walks it `n` times to land on an equivalent frame after an
animation switch, falling back to the start frame if the chain ends early.

`DAT_00517fd0` is a 15-entry (`< 0xf`) dword table mapping on-disk sprtype values to the
renderer's sprite-blend enum; out-of-range values are forced to `0`. The enum values
themselves are not derivable from this code.

`SEQ_ModelFromHandle(handle)` is the hot path (12 callers): it resolves
`RES_GetData(frame->sfdResource)` plus `frame->modelArg` through `FUN_00439c00`, and when
`DAT_006e8b44 != 0` and the frame's `DAT_0068e588` flag is clear it marks every frame
sharing that resource id as used and calls `FUN_0041bf80(FUN_0046fe10(id))` — i.e. it
pins the `.SFD` resource on first touch.

## `Entity` — stride 0x1bc (444 bytes), array at `DAT_005245d0`

The entity size is asserted by the PCode loader:
`FUN_00438d10(1, "entsize is %d, actual is %d\n", *puVar7, 0x1bc)` in `PC_LoadObject`
(`0x4546c0`), where `*puVar7` is the `entsize` field of the `.OBJ` header. See
[`pcode.md`](pcode.md).

Only the offsets below are pinned by code we have read. The array base is
`DAT_005245d0`, the allocation cursor is `DAT_005245e0`, and the live count is computed as
`((int)DAT_005245e0 - (int)DAT_005245d0) / 0x1bc`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `prevAnimIndex` | `SEQ_SetState`: `*piVar1 = piVar1[1]` before overwriting `+0x04` | confirmed |
| `+0x04` | 4 | `int32` | `animIndex` | `piVar1[1] = param_2`; used to index `DAT_0068e590` (anim table) | confirmed |
| `+0x08` | 4 | `int32` | `animTime` | `SEQ_PlaySounds`: `(float)(*(int*)(ent+8) - *(int*)(DAT_0068e590 + 4 + *(int*)(ent+4)*8))` | confirmed (usage) / probable (name) |
| `+0x0c` | 100 | — | — | | open |
| `+0x70` | 4 | `float` | `f70` | read as a `double` in a distance comparison in the entity-list walk | confirmed (presence) / open (meaning) |
| `+0x74` | 172 | — | — | | open |
| `+0x11c` | 4 | `uint32` | `flags` | bit `0x8000` ⇒ `"SEQ_SetState: Invalid on polyobj"` / `"SEQ_PlaySounds: Invalid on polyobj"`; bit `0x80000000` gates visibility in the entity walk | confirmed (bits) / probable (name) |
| `+0x120` | 40 | — | — | | open |
| `+0x148` | 4 | `int32` | `linkedEntityIndex` | `DAT_005245d0 + *(int*)(ent + 0x148) * 0x1bc` in the entity walk | confirmed (usage) / hypothesis (name) |
| `+0x14c` | 40 | — | — | | open |
| `+0x174` | 4 | `int32` | `frameRateScale` | `SEQ_SetState`: `*(float*)(frame + 0x10) * ent[0x5d]` (`0x5d * 4 = 0x174`) | confirmed (usage) / probable (name) |
| `+0x178` | 68 | — | — | | open |

```c
typedef struct Entity {            /* 0x1bc — PARTIALLY CHARACTERISED */
    int32_t  prevAnimIndex;        /* +0x00 */
    int32_t  animIndex;            /* +0x04 */
    int32_t  animTime;             /* +0x08 */
    byte     unknown_0c[100];
    float    f70;                  /* +0x70 */
    byte     unknown_74[172];
    uint32_t flags;                /* +0x11c  0x8000 = polyobj, 0x80000000 = free/inactive */
    byte     unknown_120[40];
    int32_t  linkedEntityIndex;    /* +0x148 */
    byte     unknown_14c[40];
    int32_t  frameRateScale;       /* +0x174 */
    byte     unknown_178[68];
} Entity;
```

**This is the least complete structure in the library.** The remaining ~400 bytes are
owned by the PCode interpreter, which addresses entity fields with offsets supplied by
the bytecode stream, so static extraction cannot name them. The realistic path to
finishing this is to recover the field names from the `.OBJ` file's `Nats` table
(see [`pcode.md`](pcode.md)) and cross-reference against the interpreter's offset
dispatch.

## Related observations (not yet structured)

* `DAT_006d4c90` is a render/sort list whose elements are spaced `0x4c` dwords
  (`0x130` bytes) apart and whose first field is an `Entity*` — the code recovers the
  entity index with `(&DAT_006d4c90)[i * 0x4c] - DAT_005245d0) / 0x1bc`. The rest of the
  element is not characterised.
* `DAT_006e8b44` gates the "pin sprite on first use" behaviour in `SEQ_ModelFromHandle`.
* `DAT_006bc64c` is a global time base added in `SEQ_SetState`'s end-time computation.
* `FUN_00401310(index)` converts an entity index to an `Entity*` (used by every
  `SEQ_*` function).

## Open questions

1. `SeqHeader.+0x00`, `+0x10`, `+0x1c`, `+0x28` — four unread dwords. Possibly table
   sizes or a previous-version field.
2. `SeqAnimEntry.+0x04` upper three bytes — packed parameters that are only ever consumed
   as part of a dword read. Need a `.SEQ` sample and a byte-level dump to separate them.
3. `SeqFrame.+0x04` (`modelArg`) — what `FUN_00439c00` does with it. It is the second
   argument after the `.SFD` data pointer, so it is probably a frame or group index inside
   the `.SFD` blob, but that function is not yet extracted.
4. **The `.SFD` per-frame sprite descriptor is entirely undocumented here.** We know how
   to get from a SEQ frame to a `.SFD` resource, but not what is inside the resource.
5. `DAT_00517fd0` contents — the 15 sprtype→blend-mode values.
6. `Entity` — see above; the bulk of the structure.
