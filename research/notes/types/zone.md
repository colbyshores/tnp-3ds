# Zone Memory Manager Runtime Types

Evidence: `MM_Reserve` @ `0x440010`, `MM_Free` @ `0x440080` (65 callers),
`MM_MallocFromZone` @ `0x440140`, `MM_TagMallocFromZone` @ `0x4401b0`,
`MM_Malloc` @ `0x440220` (50 callers), `MM_TagMalloc` @ `0x4402d0`,
`MM_TagMallocCore` @ `0x440360`, `MM_Shrink` @ `0x4404b0`, `MM_DumpHeap` @ `0x440620`,
`MM_ChangeTag` @ `0x440b50`, `FUN_0043fd60` (zone init), `FUN_0043fec0` (free-memory
query).

This is a Quake-derived zone allocator: a doubly-linked block list inside one contiguous
arena, with a 40-byte header, a `ZONEID` sentinel at `+0x08` and a second `ZONEID` in the
block footer.

## Globals

| global | meaning | evidence |
| --- | --- | --- |
| `DAT_00528194` | current `ZoneDescriptor*` (main zone unless a `…FromZone` call swapped it) | `MM_TagMallocFromZone` saves/restores it via `DAT_0052818c` |
| `DAT_0052818c` | saved zone pointer during a `…FromZone` allocation | `0x4401b0` |
| `DAT_00528190` | total bytes reserved out of the raw arena | `MM_Reserve`: `DAT_00528190 += size` |
| `DAT_00528198` | number of `MM_Reserve` calls | `MM_Reserve`: `DAT_00528198++`; printed as `rsrvd:%i` |
| `DAT_0052819c` | "heap changed since last purge" flag | `MM_Free` sets it to `1` |
| `*DAT_00528194` | main zone size (decremented by `MM_Reserve`) | `MM_Reserve`: `*DAT_00528194 -= size` |

## `ZoneDescriptor` — 0x30 header, blocks start at `+0x30`

Written entirely by `FUN_0043fd60` (called once, from `VP_InitSurfaceCache`'s sibling
path and the main init) plus `MM_Reserve`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `size` | `MM_Reserve`: `*DAT_00528194 -= uVar3`; `FUN_0043fd60`: first block size = `*param_1 - 0x30` | confirmed |
| `+0x04` | 4 | `MemBlock*` | `listSentinel` | `param_1[0xf] = param_1[0x10] = param_1 + 1`; `MM_DumpHeap` terminates the walk on `next == DAT_00528194 + 1` | confirmed |
| `+0x08` | 4 | `int32` | `flag08` | `param_1[2] = 1` | confirmed (value) / open (meaning) |
| `+0x0c` | 4 | `int32` | `flag0c` | `param_1[3] = 0` | confirmed (value) / open (meaning) |
| `+0x10` | 4 | `MemBlock*` | `firstBlock` | `param_1[4] = param_1 + 0xc` (i.e. `zone + 0x30`); `MM_DumpHeap` starts at `DAT_00528194[4]`; `MM_TagMallocCore` starts at `DAT_00528194[4]` | confirmed |
| `+0x14` | 4 | `MemBlock*` | `initialFreeHead` | `param_1[5] = zone + 0x30` | confirmed (value) / probable (name) |
| `+0x18` | 4 | `ZoneDescriptor*` | `self` | `param_1[6] = param_1` | confirmed |
| `+0x1c` | 16 | — | — | `+0x1c..+0x2b` — never written by any `MM_*` function (`FUN_0043fd60` writes `+0x00..+0x18` and `+0x2c`, then jumps to the first block at `+0x30`) | open |
| `+0x2c` | 4 | `MemBlock*` | `freeHead` | `param_1[0xb] = zone + 0x30`; `MM_TagMallocCore` starts its first-fit scan at `*(DAT_00528194 + 0x2c)`; `MM_Free`/`MM_Shrink` update it when the freed block *was* the free head | confirmed |
| `+0x30` | — | `MemBlock` | `firstBlock` header | see below | confirmed |

```c
typedef struct ZoneDescriptor {   /* 0x30 header */
    int32_t   size;          /* +0x00 */
    MemBlock *listSentinel;  /* +0x04  next-of-last and prev-of-first point here */
    int32_t   flag08;        /* +0x08  1 */
    int32_t   flag0c;        /* +0x0c  0 */
    MemBlock *firstBlock;    /* +0x10  == zone + 0x30 */
    MemBlock *initialFree;   /* +0x14  == zone + 0x30 */
    ZoneDescriptor *self;    /* +0x18 */
    byte      unknown_1c[16];/* +0x1c  16 bytes: +0x1c..+0x2b, never written */
    MemBlock *freeHead;      /* +0x2c  param_1[0xb] */
    /* MemBlock firstBlock at +0x30 */
} ZoneDescriptor;
```

> The gap is **16 bytes**, not 12. Declaring `unknown_1c[12]` puts `freeHead` at
> `+0x28` and silently mis-types every free-list access. The init function writes
> `param_1[0..6]` and `param_1[0xb]` inside the header and nothing in between,
> then continues at `param_1[0xc]` (the first block header).

The block list is **terminated**, not circular: the last block's `next` and the first
block's `prev` both point at `zone + 0x04`. That sentinel dword is `0`, which is exactly
the value the coalescing code reads as "tag 0 = free" — so a free first block will try to
coalesce backwards into the sentinel. This is inherited Quake behaviour, not a
reconstruction error, and is worth remembering when writing a heap validator.

## `MemBlock` — 0x28 header (40 bytes), user data at `+0x28`

Derived from `MM_Free` (`param_1` = user pointer, header = `param_1 - 0x28`) and
`MM_TagMallocCore`'s split code (`piVar1[N]` dword indices).

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `size` | `MM_DumpHeap` prints `*piVar2` as `size`; `MM_Shrink` compares and rewrites it; `MM_Free` adds it during coalesce | confirmed |
| `+0x04` | 4 | `int32` | `tag` | `MM_DumpHeap` prints `piVar2[1]` as `tag`; `MM_Free` sets `0`; `MM_Free`/`MM_TagMallocCore` test `tag == 0` for "free" | confirmed |
| `+0x08` | 4 | `int32` | `zoneId` = `0x1d4a11` | `MM_Free`: `"MM_Free: freed a pointer without ZONEID"`; `MM_Shrink`, `MM_ChangeTag` same assert; `MM_TagMallocCore` writes it on split | confirmed |
| `+0x0c` | 4 | `MemBlock*` | `next` | `piVar2[3]` / `piVar1[3]` throughout `MM_Free`, `MM_Shrink`, `MM_TagMallocCore`; `MM_DumpHeap` checks `block + size == next` | confirmed |
| `+0x10` | 4 | `MemBlock*` | `prev` | `piVar2 = *(int**)(param_1 - 0x18)` in `MM_Free`; `MM_DumpHeap` checks `*(next + 0x10) == block` | confirmed |
| `+0x14` | 4 | `void**` | `ownerSlot` | `MM_Free`: `if (0x100 < *(param_1 - 0x14)) **(void**)(param_1 - 0x14) = 0;` then clears it. `MM_TagMallocCore` writes it from `param_3`. `MM_ChangeTag` requires it for purgable tags | confirmed |
| `+0x18` | 16 | `char[16]` | `name` | `MM_DumpHeap` prints `piVar2 + 6` as `name`; `MM_TagMallocCore` `strncpy(puVar5 + 6, param_4, 0xf)` | confirmed |
| `+0x18` | 1 | `char` | `stateMark` | overwritten with a state byte whenever the block is not live: `'@'` (`0x40`) on free (`MM_Free`, `*(char*)(param_1 - 0x10) = 0x40`), `'*'` (`0x2a`) on split (`MM_TagMallocCore`), `'$'` (`0x24`) on coalesce-merge (`MM_Shrink`) | confirmed |
| `+0x19` | 1 | `char` | — | forced to `0` alongside the state mark in `MM_Shrink` and `MM_TagMallocCore`, truncating the name to one character | confirmed |
| `+0x1a` | 14 | — | — | remainder of the 16-byte name field | open |
| `+0x28` | `size - 0x28` | `u8[]` | `user` | `MM_Free(puVar4 + 10)` = header + `0x28` | confirmed |
| `size - 4` | 4 | `int32` | `footerZoneId` | `MM_DumpHeap`: `*(int*)((int)block + *block - 4) != 0x1d4a11` ⇒ `"block overwrote sentinal"`; `MM_Shrink` relocates it | confirmed |

```c
#define ZONEID 0x1d4a11

typedef struct MemBlock {          /* 0x28 header */
    int32_t   size;                /* +0x00  total block size incl. header */
    int32_t   tag;                 /* +0x04  0 = free */
    int32_t   zoneId;              /* +0x08  ZONEID */
    struct MemBlock *next;         /* +0x0c */
    struct MemBlock *prev;         /* +0x10 */
    void    **ownerSlot;           /* +0x14  nulled on free if > 0x100 */
    char      name[16];            /* +0x18  name[0] doubles as a state mark */
    /* user data at +0x28 */
    /* int32 footerZoneId at (size - 4) */
} MemBlock;
```

## Size rounding

`MM_TagMallocCore` / `MM_Shrink` round with `size + 0x33 & ~7`:

* minimum block = `0x28` (header) — a `0x28` request rounds to `0x58`
* a block is only split when the remainder is `> 0x40`
* `MM_Shrink` only splits off a remainder when it is `> 0x3f`

`MM_Reserve` rounds with `size + 7 & ~7`.

## Tag registry

Tags `> 9` are **purgable** and must carry an owner: `MM_ChangeTag` asserts
`"MM_ChangeTag: an owner is required for purgable blocks"` when `tag > 9` and the block's
`ownerSlot < 0x100`. `MM_TagMallocCore` asserts `"MM_TagMalloc: tag 0 invalid"`.

| tag | name | allocated by | evidence |
| --- | --- | --- | --- |
| `0` | free | `MM_Free` | `*(param_1 - 0x24) = 0` |
| `1` | permanent / caller-pinned | `FUN_00470090` via `MM_ChangeTag(data, 1)` | `0x470090` |
| `5` | level / static map data | every `ParseVBMFile` table | `MM_TagMalloc(n, 5, 0, "Faces")` etc. |
| `0xc` (12) | purgeable resource data | `RES_LoadResource` | `MM_TagMalloc(len, 0xc, &rec->data, name)` |
| `0xd` (13) | surface cache | `MungeTexture` | `MM_TagMallocFromZone(DAT_006920c8, w*h, 0xd, mipSlot, "surfcache")` |

Tags `10` and `11` are unobserved; `0xd` is the highest seen.

## `MM_Reserve` — carving a zone out of the raw arena

`0x440010`. Asserts `"MM_Reserve: called after ClearMainZone!"` when `DAT_005281a0 != 0`,
and `"MM_Reserve: failed for %i bytes"` when the request exceeds what is left. It
decrements `*DAT_00528194` (main zone size), bumps `DAT_00528190` / `DAT_00528198`,
writes the new zone's size at the top of the carved region, and returns the zone pointer.

`VP_InitSurfaceCache` (`0x4a0570`) is the one caller: it sizes the surface-cache zone as
`0x80000`, `0x180000`, or `0x200000` depending on free memory, then
`DAT_006920c8 = MM_Reserve(size)`.

## Open questions

1. `ZoneDescriptor.+0x1c..+0x2b` — sixteen bytes never written by any `MM_*`
   function we read. Possibly high-water statistics or a zone name pointer.
   (`FUN_0043fd60` writes `param_1[0]`..`[6]` and `param_1[0xb]`, then
   `param_1[0xc]`..`[0x11]`, which are the first block's own header fields.)
2. `MemBlock.name` beyond the first two bytes: `strncpy(..., 0xf)` writes 15 bytes, so
   the field is at least 16 bytes, but nothing proves the declared size.
3. Whether `DAT_005281a0` (the `ClearMainZone` flag) has a writer we have not extracted.
4. `FUN_0043fec0` (free-memory query) treats `block->ownerSlot == 0` and `tag < 10`
   specially when accumulating free runs; its exact accounting model is not fully
   characterised, so we do not document it as a field semantic here.
