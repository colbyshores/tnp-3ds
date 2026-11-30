# VPK / Resource Manager Runtime Types

Evidence: `FUN_00470c00` @ `0x470c00` (subsystem init, 1 caller), `FUN_00471220`
(directory insert), `VPK_LookupFile` @ `0x470370` (8 callers), `RES_FindResource`
@ `0x46f6f0` (21 callers), `RES_LoadResource` @ `0x46fa80` (8 callers), `FUN_0046fe10`
@ `0x46fe10`, `FUN_0046ff70` @ `0x46ff70`, `FUN_00470090` @ `0x470090`.

There are **two parallel paged lists** plus a pack table:

| list | head global | count global | record stride | records/page | backing alloc |
| --- | --- | --- | --- | --- | --- |
| directory (file index) | `DAT_006c9fb4` (also `DAT_006c9fac`) | `DAT_005356c8` | `0x4c` (76) | 1024 | `MM_Malloc(8,"directory list")` + `MM_Malloc(0x13000,"directory array")` |
| resource (id table) | `DAT_006c9fb8` (also `DAT_006c9fb0`) | `DAT_005356bc` | `0x50` (80) | 1024 | `MM_Malloc(8,"resource list")` + `MM_Malloc(0x14000,"resource array")` |

`0x13000 = 1024 * 0x4c` and `0x14000 = 1024 * 0x50`, so each list starts as exactly one
page and grows by chaining.

## `ResPage` — 0x8 (page node)

Both lists use the same node. Allocated as `MM_Malloc(8, "… list")`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `void*` | `records` | `*puVar6 = (uint)puVar7` in `FUN_00470c00`; dereferenced as `*param_4 + slot*stride` in `VPK_LookupFile` | confirmed |
| `+0x04` | 4 | `ResPage*` | `next` | `piVar1 = (int *)piVar1[1]` page-walk in `FUN_0046fe10` / `FUN_0046ff70`; `param_4 = (int *)param_4[1]` when `(uVar8 & 0x3ff) == 0x3ff` in `VPK_LookupFile` | confirmed |

```c
typedef struct ResPage {   /* 0x8 */
    void      *records;    /* +0x00  1024 records of the list's stride */
    ResPage   *next;       /* +0x04  0 when last */
} ResPage;
```

**This is a chained linear list, not a hash-bucket array.** Lookup walks every record of
every page in order (`RES_FindResource` is O(n) by name). The `>> 10` / `& 0x3ff` split
is *page and slot within the page*, not a hash.

## `VpkDirEntry` — 0x4c (76 bytes)

Written by `FUN_00471220` (insert) and read by `VPK_LookupFile`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 56 | `char[56]` | `name` | byte-compared against the normalised lookup name in `VPK_LookupFile`; `*(byte*)(rec) = 0` at init in `FUN_00470c00`; `*(undefined1*)((*puVar6 - 0x4c) + iVar8) = 0` per record | confirmed |
| `+0x38` | 4 | `int32` | `packIndex` | `*(pbVar1 + 0x38) = param_1` in `FUN_00471220`; used to index the pack table `&DAT_006c9fc0 + idx*0x40` | confirmed |
| `+0x3c` | 4 | `int32` | `compressionType` | `*(pbVar1 + 0x3c) = param_5`; `if (*(iVar4 + 0x3c) != 0)` selects the `CCompressor_Decompress` path in `RES_LoadResource` | confirmed |
| `+0x40` | 4 | `int32` | `filePos` | `*(pbVar1 + 0x40) = param_3`; `*param_2 = *(pbVar10 + 0x40)` in `VPK_LookupFile`; `FUN_00433600(handle, *(iVar4 + 0x40))` (fseek) in `RES_LoadResource` | confirmed |
| `+0x44` | 4 | `int32` | `fileLen` | `*(pbVar1 + 0x44) = param_4`; `*param_3 = *(pbVar10 + 0x44)`; size passed to `MM_TagMalloc` | confirmed |
| `+0x48` | 4 | `int32` | `dirId` | `*(iVar7 + 0x48 + uVar3*0x4c) = DAT_005356c8` (the running count) in `FUN_00471220`; desync assert `*(dirRec + 0x48) != id` in `RES_LoadResource` / `VPK_LookupFile` | confirmed |
| `+0x4c` | — | — | — | next record (stride is exactly `0x4c`) | n/a |

```c
typedef struct VpkDirEntry {   /* 0x4c, stride 0x4c */
    char   name[56];           /* +0x00  e.g. "maps\\company.vbm" */
    int32_t packIndex;         /* +0x38  index into the pack table */
    int32_t compressionType;   /* +0x3c  0 = stored, !=0 = CCompressor stream */
    int32_t filePos;           /* +0x40  byte offset inside the pack file */
    int32_t fileLen;           /* +0x44  on-disk (possibly compressed) length */
    int32_t dirId;             /* +0x48  == page<<10 | slot, dense */
} VpkDirEntry;
```

`dirId` is a **dense index**, not a hash: `page = dirId >> 10`, `slot = dirId & 0x3ff`,
and the engine asserts `dirRec->dirId == expected` after every page walk
(`"RES_MAN: Dir List Desynchronized."`).

## `VpkPack` — 0x40 (64 bytes), table of 10 at `DAT_006c9fc0`

Initialised by the first loop of `FUN_00470c00`:
`puVar5 = &DAT_006c9ffc; do { *(puVar5 - 0xf) = 0; *puVar5 = 0xffffffff; puVar5[-1] = 0xffffffff; puVar5 += 0x10; } while (puVar5 < 0x6ca27c);`
— `0x10` dwords = `0x40` stride, `(0x6ca27c - 0x6c9ffc)/0x40 = 10` entries.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 56 | `char[56]` | `path` | `*(puVar5 - 0xf)` = `+0x00` zeroed at init; copied out and concatenated with the entry name in `VPK_LookupFile` / `RES_LoadResource` | confirmed |
| `+0x38` | 4 | `int32` | `mounted` | init `0xffffffff`; `if ((&DAT_006c9ff8)[packIdx * 0x10] != 0)` selects the "open pack file" branch, else the "raw loose file" branch | confirmed |
| `+0x3c` | 4 | `int32` | `fileHandle` | init `0xffffffff`; `(&DAT_006c9ffc)[packIdx*0x10]` passed to `FUN_00433600` (seek) / `FUN_00433620` (read) | probable |

```c
typedef struct VpkPack {   /* 0x40, 10 slots at DAT_006c9fc0 */
    char    path[56];      /* +0x00 */
    int32_t mounted;       /* +0x38  0xffffffff = free slot */
    int32_t fileHandle;    /* +0x3c  opaque handle for FUN_004336xx */
} VpkPack;
```

Mount sources, in order, from `FUN_00470c00`: the default game dir
(`FUN_00470ef0(PTR_s_TNP_00517400)`), the registry value
`HKLM\SOFTWARE\Microsoft\DirectPlay\Applications\Take No Prisoners\PakDirs`
(space-separated list), each `-game` / `+game` command-line argument, then `"maps.vpk"`.
The same function probes `maps\company.vbm` and `avis\raven.avi` and shows
*"You must insert the Take No Prisoners CD to play."* when the first probe fails.

## `ResRecord` — 0x50 (80 bytes)

Initialised record-by-record in `FUN_00470c00` (`+0x00 = 0`, `+0x38 = 0`, `+0x3c = 0`,
`+0x40 = 0`, `+0x44 = 0xffffffff`, `+0x4c = 0`), filled by `RES_FindResource`
(`0x46f6f0`) and `RES_LoadResource` (`0x46fa80`), ref-counted by `FUN_00470090` (acquire)
and `FUN_0046ff70` (release).

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 56 | `char[56]` | `name` | `RES_FindResource` copies the normalised name here; `RES_LoadResource` uses `pcVar3` (= this record) as both the `%s` in `"RES_MAN: Error in compressed file '%s'."` and the tag name for `MM_TagMalloc(size, 0xc, &rec->data, name)` | confirmed |
| `+0x38` | 4 | `void*` | `data` | `MM_TagMalloc(len, 0xc, (int*)(pcVar3 + 0x38), pcVar3)` — allocator writes the block pointer into this slot; `FUN_00470090` returns `*(rec + 0x38)` to the caller; `FUN_0046ff70` checks `*(data - 0x20) == 0x1d4a11` (zone footer of the block header) | confirmed |
| `+0x3c` | 4 | `int32` | `refCount` | `FUN_00470090`: `++`; `FUN_0046ff70`: `--`, and on reaching 0 the block tag is returned to `0xc` | confirmed |
| `+0x40` | 4 | `int32` | `state` | `FUN_00470090` sets `2` and `MM_ChangeTag(data, 1)` (permanent); `FUN_0046ff70` sets `0` when the count drops to 0 | confirmed (values) / probable (name) |
| `+0x44` | 4 | `int32` | `dirId` | `RES_LoadResource`: `uVar8 = *(param_1 + 0x44)` then walks the **directory** list with it. `RES_FindResource` writes `0xffffffff` for a name-only resource (`pbVar13[0x44..0x47] = 0xff`) | confirmed |
| `+0x48` | 4 | `int32` | `resId` | `RES_FindResource`: `*(pbVar13 + 0x48) = DAT_005356bc`; returned on match; desync assert `"RES_MAN: Id List Desynchronized."` compares it | confirmed |
| `+0x4c` | 4 | `int32` | `loadedSize` | `*(pcVar3 + 0x4c) = *(iVar4 + 0x44)` (stored) or `= iVar6` (decompressed size from `CCompressor_Decompress`) | confirmed |

```c
typedef struct ResRecord {   /* 0x50, stride 0x50 */
    char    name[56];        /* +0x00  also used as the MM tag name */
    void   *data;            /* +0x38  0 = not loaded */
    int32_t refCount;        /* +0x3c */
    int32_t state;           /* +0x40  0 = purgeable, 2 = pinned by caller */
    int32_t dirId;           /* +0x44  0xffffffff for name-only (synthetic) resources */
    int32_t resId;           /* +0x48  == page<<10 | slot in the resource list */
    int32_t loadedSize;      /* +0x4c */
} ResRecord;
```

### Lifecycle

```
RES_FindResource(name)            -> resId          (creates a record if unseen)
FUN_0046fe10(resId)               -> ResRecord*     (page/slot walk, no load)
FUN_00470090(name, &out)          -> resId          (acquire: ++refCount, load if data==0,
                                                     MM_ChangeTag(data, 1), state = 2)
FUN_0046ff70(resId)               -> void           (release: --refCount, on 0
                                                     MM_ChangeTag(data, 0xc), state = 0)
RES_GetData(resId)                -> void*          (37 callers)
RES_LoadResource(rec)             -> void           (fseek filePos, fread fileLen,
                                                     decompress when compressionType != 0)
```

Tag `0xc` is the purgeable resource tag; tag `1` marks a block the caller has pinned.
Both are documented in [`zone.md`](zone.md).

## `CCompressor_Decompress` contract — `0x46fcb0`

Called twice for compressed resources (`RES_LoadResource`):

1. `CCompressor_Decompress(srcBuf, 0, srcLen, 0)` → returns the **uncompressed size**
   (used only to size the `MM_TagMalloc`).
2. `CCompressor_Decompress(srcBuf, dstBuf, srcLen, 1)` → performs the real decode.

Return value `0` ⇒ `"RES_MAN: Error in compressed file '%s'."`

## Open questions

1. `VpkDirEntry.name` and `VpkPack.path` are sized by elimination (stride minus the
   four trailing dwords). The engine only ever byte-compares them as C strings, so the
   exact declared array size is not provable — `56` is the maximum consistent with the
   stride. Marked `confirmed` for *presence and extent*, not for the declared type.
2. `ResRecord.state` — only `0` and `2` are ever written. Is `1` a real state?
3. `VpkPack.fileHandle` type: `FUN_00433600` / `FUN_00433620` / `FUN_004335f0` /
   `FUN_00433550` are the file layer; not yet extracted, so the handle's real type is
   `probable` only.
4. ~~Page growth~~ **closed.** `FUN_00471220` chains a new page when
   `(DAT_005356c8 & 0x3ff) == 0`, allocating exactly the same pair as the first page:
   `MM_Malloc(8,"directory list")` + `MM_Malloc(0x13000,"directory array")`, linked with
   `*newNode = array; newNode[1] = 0` (snapshot lines 99958–99960). Growth is therefore
   one full 1024-record page at a time, with no size variation.
