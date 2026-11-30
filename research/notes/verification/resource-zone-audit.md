# Independent verification — Resource/VPK layer + Zone allocator

**Auditor:** verifier (`litellm/deepseek-v4.1-flash-th`), read-only.
**Under audit:** `analysis/resource-layer.md`, `analysis/zone-allocator.md`; cross-checked `types/vpk.md`, `types/zone.md`, `types/engine-types.h`, `analysis/loader-validation.md` §2, `formats/vpk.md`, `names/resource.csv`, `names/zone.csv`.
**Evidence:** `~/tools/ws/tnp_snapshot_v1/decomp/` (`tnp_decompiled.c` 213163 lines — not truncated), `functions.csv`, `calls.txt`, `strings.txt`, `fixups.txt`, `data_symbols.txt`; `research/bin/tnp_z_extract/{tnp.exe,TNP.VPK}`, `unpacked/{TNP,MAPS}`. Scratch: `/tmp/kilo/{vpk_codec.py,lightmap_codec.py}`.
**Target:** `tnp.exe` SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`.
**Note on citations:** the hash-table claim the task attributes to `types/vpk.md:56` is **not** in that file — `types/vpk.md:34` already says "chained linear list, not a hash-bucket array". The wrong wording is in `formats/vpk.md:45,54,56,71` and `loader-validation.md:108,117,120,261`. `engine-types.h` was mid-correction when read: the cited lines are now 176/195, and `res_idrec_t`/`vpk_indexrec_t` have already been renamed.

## Verdict summary

| verdict | count |
|---|--:|
| upheld | 33 |
| refuted | 15 |
| upheld with correction (partial) | 5 |
| insufficient | 0 |

Headline rulings: **the VPK directory is a paged linear array (1024/page), scanned with inline `strcmp`; there is no hash at all, and `+0x48` is the record's own flat index (`dirIndex`)** — `resource-layer.md` is right, `loader-validation.md` §2.2 and `formats/vpk.md:56` are wrong. **`vpk_packdesc_t.+0x3c` is an `int fd`** (`_open`/`_lseek`/`_read`/`_close`), not `FILE *`. **All 108 literal tags and their numeric tag classes are confirmed.** The VPK codec is byte-exact on 1184/1184 shipped entries. The `file`-handle and directory rulings require type/note edits before any read path is written.

---

## 1. Verdict table

Evidence format: `FUN_xxxx @ addr`, string `0xADDR`. "LD" = `loader-validation.md`, "RL" = `resource-layer.md`, "ZA" = `zone-allocator.md`, "FVPK" = `formats/vpk.md`.

| # | claim | evidence | verdict |
|--:|---|---|---|
| 1 | VPK directory is a "chained hash table" (LD:108, FVPK:56) | `VPK_LookupFile` `0x470370`: `pbVar10=*param_4+(uVar8&0x3ff)*0x4c` … inline byte compare … `if((uVar8&0x3ff)==0x3ff) param_4=(int*)param_4[1]` | **refuted** |
| 2 | directory is a paged linear array, 1024 records/page | `MM_Malloc(0x13000,"directory array")` @ `0x470c00` (0x13000/0x4c = 1024); page advance at `&0x3ff==0x3ff` | upheld |
| 3 | lookup is linear `strcmp`, no hash function | `VPK_LookupFile`/`RES_AddDirEntry`/`RES_FindResource` all scan `0..count-1`; no modulo/multiply/shift beyond `>>10`/`&0x3ff` page split | upheld |
| 4 | `+0x48` is a "hash-slot id" (LD:117) | `RES_AddDirEntry` `0x471220`: `*(uint*)(rec+0x48)=DAT_005356c8` (running count) | **refuted** |
| 5 | `+0x48` is the record's own flat array index | same store; `RES_LoadResource` `0x46fa80`: `*(uint*)(dirrec+0x48)!=dirIndex ⇒ Sys_Error("RES_MAN: Dir List Desynchronized.")` `0x517554` | upheld |
| 6 | pages linked "via `rec[1]`" (LD:108) | `rec[1]` never read; the **page node** is `{records@0,next@4}`, `param_4=(int*)param_4[1]` | **refuted** |
| 7 | 76 B dir stride / 80 B id stride | `RES_AddDirEntry` `0x4c`; `RES_GetData` `0x50`; `MM_Malloc(0x14000)` = 1024×0x50 | upheld |
| 8 | last mount wins; `dirIndex` not rewritten on overwrite | `RES_AddDirEntry`: match ⇒ write `+0x38/+0x3c/+0x40/+0x44`, `return` before `+0x48` | upheld |
| 9 | mount order TNP→PakDirs→-game→maps.vpk | `0x470c00` calls in that order | upheld |
| 10 | registry hive HKCU | `0x470c00`: `RegOpenKeyExA((HKEY)0x80000002,…)` — `0x80000002` = **HKEY_LOCAL_MACHINE** | **refuted** (`types/vpk.md` already says HKLM) |
| 11 | `DEFAULT.<first-dot-ext>` fallback | `RES_FindResource` `0x46f6f0`: `_strchr(name,'.')+1`, prefix `"DEFAULT."`, recursive | upheld |
| 12 | bad magic silent; `versionMajor` never validated | `RES_MountPack` `0x470ef0` only compares `local_125/124/123` to `VPK`; no header[38] read | upheld |
| 13 | pack descriptor `+0x3c` is `FILE *` (LD:117, `engine-types.h`) | `RES_LoadResource` passes `(&DAT_006c9ffc)[idx*0x10]` to `FUN_00433600`(=`_lseek`)/`FUN_00433620`(=`_read`); `RES_MountPack` stores `FUN_00433550`(=`_open`) result there | **refuted** |
| 14 | pack descriptor `+0x3c` is `int fd` | `DISK_Open` `0x433550`: `_open(path,0x8000,0x1b6)`→`*out=fd`; `_fstat(fd,…)`; `DISK_Close`→`_close(fd)` | upheld |
| 15 | `isPack @ +0x38` (1=pack, 0=dir, -1=free) | `0x470ef0`: `(&DAT_006c9ff8)[n*0x10]=1/0`; init `-1` in `0x470c00` | upheld |
| 16 | pack descriptor `path[60]` (RL §3.1) | `strncpy(desc,src,0x37)` occupies `0x00..0x37`; `isPack` is at `+0x38` — 60 B would overlap it | **refuted** (must be `path[56]`) |
| 17 | `res_idrec_t.pad3c[2]` | `0x3c` is `++/--` lock count (`0x46fee0`/`0x46ff70`); `0x40` is 0/1/2 scope (`0x46fff0`/`0x470180`/`0x46ff70`) | **refuted** |
| 18 | `+0x3c lockCount`, `+0x40 scope` (None/Level/Game) | as #17; `res_idlist` indexes `"None " + scope*6` | upheld |
| 19 | `vpk_indexrec_t.hashId` | see #4/#5 | **refuted** |
| 20 | `hashId`→`dirIndex` rename | see #5 | upheld |
| 21 | on-disk→memory mapping (`compresstype@55→0x3c`, `filepos@56→0x40`, `filelen@60→0x44`) | `0x470ef0`: `FUN_00471220(idx, rec+0, *(rec+0x38), *(rec+0x3c), *(rec+0x37))` | upheld |
| 22 | 48 B packheader, `packDirPos@40`, `packDirLen@44`, marker @35 | `DISK_Read(fd,&hdr,0x30)`; TNP.VPK: `"VPK"`@35, dirpos@40=31133998, dirlen@44=138816=2169×64, dirpos+dirlen==filesize | upheld |
| 23 | `CCompressor_Decompress` byte-exact to `vpack.cpp:865-912` | body `0x46fcb0` identical; 1184/1184 round-trip (§5) | upheld |
| 24 | sentinel 4 occurs in 76 entries and decodes | histogram over 1184 compressed blobs: sentinel4 = 76 | upheld |
| 25 | second codec lives "inside `.TEX` mip data" | `.TEX` after VPK decode is raw: DEFAULT.TEX 5460 = 20+4096+1024+256+64, no RLE layer; only texel-decoder `&0xffffff7f` sites are `MungeTexture` `0x4a05e0` and `VP_RenderSpriteQuad` `0x491000` (lightmaps) | **refuted** (`VBM` lightmap only) |
| 26 | second codec encoder "capped at 0xfe" | `ParseVBMFile` `0x493f00`: `if ((0xfe<iVar11)||…) break;` lets `iVar11` reach **0xff** | **refuted** (cap 0xff) |
| 27 | lightmap codec round-trips | KAW1.VBM 200 faces, encoder→decoder exact (§5) | upheld |
| 28 | 40-byte block header layout | `MM_Free` `0x440080`/`MM_TagMallocCore` `0x440360`: size@0,tag@4,zoneid@8,next@0xc,prev@0x10,userptr@0x14,tagname@0x18,user@+0x28 | upheld |
| 29 | sentinel `user = zone+0x30` (ZA §2 diagram) | `MM_Init` `0x43fe30`: `piVar2[6]=(int)piVar2` ⇒ sentinel->userptr = **zone base**, not zone+0x30 | **refuted** |
| 30 | sentinel block ends at `zone+0x28` (ZA §2) | header is `zone+0x04..zone+0x2b`; searchHead at `zone+0x2c` | **refuted** (cosmetic) |
| 31 | `need=(size+0x33)&~7`, 8-byte aligned, footer always | `0x440360`: `param_1+0x33U & 0xfffffff8`; footer `*(block+size-4)=0x1d4a11` | upheld |
| 32 | first-fit circular scan from a moving cursor | `0x440360`: `p=*(zone+0x2c); end=p->prev`; wraps; on success `*(zone+0x2c)=block->next` | upheld |
| 33 | purge-on-scan destroys purgable blocks | `0x440360`: `9<tag ⇒ MM_Free(p+0x28)` | upheld |
| 34 | ZA §4.2 pseudocode exact | wrap-point purgable block is freed once (`if(p==end){ if(9<p->tag){…MM_Free…} }`); purge branch sets `last=restart->next; p=last->next` (note says `p=last=…`) | **partial** |
| 35 | split `>0x40` alloc / `>0x3f` shrink; bidirectional coalesce | `0x440360` / `0x4404b0`; `MM_Free` merges prev+next | upheld |
| 36 | owner-slot nulling only `>0x100`; `userptr=2` sentinel | `MM_Free`: `if(0x100<userptr) *userptr=0`; `0x440360`: `puVar5[5]=2` | upheld |
| 37 | `MM_Malloc` resets head on purge flag, `MM_TagMalloc` does not | `0x440220`: `if(DAT_0052819c){zone[0xb]=zone[4];…}`; `0x4402d0` has no such block | upheld |
| 38 | `MM_ChangeTag` purgable requires owner `>=0x100` | `0x440b50`: `if(9<tag && userptr<0x100) Sys_Error(...)` `0x4f15fc` | upheld |
| 39 | boot order CreateMainZone→VP_InitSurfaceCache→MM_Init | `0x4812e0`: `0x43fdc0()`; `VP_InitSurfaceCache()`; `0x43fe30()` | upheld |
| 40 | surface cache 512 KiB or 2 MiB | `VP_InitSurfaceCache` `0x4a0570`: `((avail<0x200001)-1 & 0x180000)+0x80000` | upheld |
| 41 | malloc(0x500000) probe failure = "no formatted message" | `0x47eb80` returns 0 ⇒ `MM_CreateMainZone` `0x43fdc0` fatals `"Memory allocation failed\nTry to free hard drive space.\n"` | **refuted** |
| 42 | `MM_CheckHeap` four assertions are live error paths | `MM_CheckHeap` `0x440a60` only caller `0x440b30` (`MM_CheckHeapFromZone`, **0 callers**) ⇒ transitively dead. Live walker is `MM_DumpCmd` `0x440760` (`mm_dump`), 3 of 4 checks non-fatal `ERROR:` strings | **refuted** |
| 43 | `MM_DumpHeap` dead | `0x440620` callers=0 | upheld |
| 44 | 108 distinct literal tag names + 3 dynamic sites | mechanical extraction = exactly 108; 3 dynamic functions (DISK_AllocLoad, RES_LoadResource, FUN_0042fc70) | upheld |
| 45 | 7 truncated tags, 2 collide | 7 names len≥16; `ph actorpoolface`/`ph actorpoolface vlist` both → `ph actorpoolfac` | upheld |
| 46 | tag 5 = 30 `MM_TagMalloc` + 2 `MM_ChangeTag` | measured 30 + 2 | upheld |
| 47 | tag 12 = 3 + 3 `MM_ChangeTag` | measured 3 `MM_TagMalloc` + **2** `MM_ChangeTag` (`0x46ff70`,`0x4702c0`) | **partial** |
| 48 | tag 13 = 1 (`MungeTexture`, `surfcache`) | `MM_TagMallocFromZone(DAT_006920c8,…,0xd,…,"surfcache")` @ `0x4a05e0` | upheld |
| 49 | `MM_FreeTag(zone, lo, hi)` (ZA §5) | `0x440570(int lo,int hi)` — **2 args**, current zone; only `MM_FreeTagFromZone(zone,lo,hi)` has the zone arg | **refuted** |
| 50 | resource layer 18 error paths | table has **19** rows; 2 (`DISK_Load` open/read) are unreachable (0 callers) | **partial** |
| 51 | zone 17 error paths | 17 rows; 3 dead (`MM_CheckHeap`), 4 unreachable defensive guards, 1 double-count (probe) | **partial** |
| 52 | 15 `V` in `resource.csv` decisive | all 15 role-verified; see §9 | upheld |
| 53 | 15 `V` in `zone.csv` decisive | 14 upheld; `MM_Init` demoted (see §9) | **partial** |

---

## 2. VPK directory conflict — ruling and corrected wording

### Ruling

`VPK_LookupFile` `0x470370` (body at `tnp_decompiled.c:98820`) is:

```c
param_4 = DAT_006c9fb4;                      // head page node
if (DAT_005356c8 < 1) return 0;
do {
    pbVar10 = (byte *)(*param_4 + (uVar8 & 0x3ff) * 0x4c);   // record in page
    /* inline strcmp(pbVar10, name) */
    if (equal) { *outPos = *(u32*)(pbVar10+0x40); *outLen = *(u32*)(pbVar10+0x44);
                 /* pack path from &DAT_006c9fc0[packIdx*0x40] */ }
    if ((uVar8 & 0x3ff) == 0x3ff) param_4 = (int *)param_4[1];  // next page
    uVar8++;
} while ((int)uVar8 < DAT_005356c8);
```

- **No hash computation exists anywhere in the layer.** All three consumers (`VPK_LookupFile`, `RES_AddDirEntry` `0x471220`, `RES_FindResource` `0x46f6f0`) do `i = 0 .. count-1`, `rec = page->array + (i & 0x3ff)*stride`, with the page advanced when `(i & 0x3ff) == 0x3ff`.
- **Page size is exactly 1024**: `MM_Malloc(0x13000,"directory array")` / `MM_Malloc(0x14000,"resource array")` = 1024×0x4c / 1024×0x50.
- **`+0x48` is the record's own flat index**: assigned `= DAT_005356c8` at insert and compared to the id/index derived from `id>>10` / `id&0x3ff` for the desync assertion (`0x517554` "Dir List Desynchronized", `0x5174b4` "Id List Desynchronized").
- **`rec[1]` was a misread**: `rec[1]` is never accessed. The page node is `{void *records; ResPage *next;}`, and `param_4[1]` is the *page node's* `next` (`types/vpk.md:24-25` has this right).
- Correct field name: **`dirIndex`** (dense, own index). `dirId` is an acceptable synonym; `hashId` is wrong.

### Exact corrected wording

**`research/notes/formats/vpk.md`**

Replace line 56:
> The mounted index is a **paged linear array of 76-byte records**, not a hash table: 1024 records per page, pages chained through the 8-byte page header `ResPage { void *records; ResPage *next; }` (`next` at `+0x04`). Lookup (`VPK_LookupFile`, `0x470370`) is an O(n) linear scan over all `DAT_005356c8` records with an inline `strcmp`; there is no hash function and no per-record chain link. `rec[1]` was a misread of the *page node's* `next`, not a record field.

Replace the line-54 row:
> `| 0x48 | 4 | int dirIndex |` **This record's own dense index in the paged array** (assigned `= DAT_005356c8` at insert); compared by `RES_LoadResource` for the `"RES_MAN: Dir List Desynchronized."` identity check. Not a hash slot.

Also replace "adds … a hash-slot id" (line 45) → "adds … the record's own dense directory index", and "scans the mounted-pack chained hash table" (line 71) → "scans the mounted-pack paged linear array".

**`research/notes/analysis/loader-validation.md` §2.2**

- Line 108: replace "a chained hash table of **76-byte (0x4c) records** (head `DAT_006c9fb4`, pages of 1024 linked via `rec[1]`)" with "a **paged linear array** of **76-byte (0x4c) records** (head page `DAT_006c9fb4`, 1024 records/page, pages chained via the page header's `next` at `+0x04`; lookup is a linear inline `strcmp`, **no hash**)".
- Line 117 table: `hashId @0x48` → `dirIndex @0x48 (record's own dense index)`; pack descriptor row → `path[56] @0, int isPack @0x38, int fd @0x3c`; resource row → `name@0, dataPtr@0x38, lockCount@0x3c, scope@0x40, dirIndex@0x44, resId@0x48, loadedSize@0x4c`.
- Line 120: "adds the owning-pack index and a hash-slot id" → "adds the owning-pack index and the record's own dense directory index".
- Line 261 (corrections list): `hashId@0x48`→`dirIndex@0x48`; `FILE*@0x3c`→`path[56]@0, isPack@0x38, fd@0x3c`; `indexHashId@0x44`→`dirIndex@0x44`, plus `lockCount@0x3c`, `scope@0x40`.
- §2.1 item 1: `VPK_LookupFile(name, &filepos, &filelen, &pathbuf)` → `VPK_LookupFile(&pathbuf, &filepos, &filelen, name)` (name is arg 4; verified by `DISK_AllocLoad` `0x433720`: `VPK_LookupFile(local_80,&local_88,&local_84,param_1)`).

---

## 3. Struct-layout verdicts (`engine-types.h` + notes)

### `vpk_packdesc_t.file` — **refuted; it is `int fd`**

The stored value is the result of `_open` (`FUN_004bb870` at `0x4bb870`, `_open(path,0x8000,0x1b6)` inside `DISK_Open` `0x433550`) and is consumed only by raw-fd syscalls:

| use | call | API |
|---|---|---|
| store | `FUN_00433550(_Source,&DAT_006c9ffc+iVar11)` @ `0x470ef0` | `_open` + `_fstat` |
| seek | `FUN_00433600(fd, filepos)` @ `0x46fa80` | `_lseek` (`0x4b7070`) |
| read | `FUN_00433620(fd, buf, len)` @ `0x46fa80` | `_read` (`0x4b2610`) |
| close | `FUN_004335f0(fd)` @ `0x46fa80` | `_close` (`0x4b1e50`) |

No `fread`/`fseek`/`fopen` ever touches the descriptor. (`DISK_Load`/`DISK_AllocLoad` use stdio `FILE *` for their *own* temporary handles — a genuinely mixed I/O model, but those handles are never stored in the descriptor.)

**Current `engine-types.h:176-179` is also structurally wrong** — it declares `char path[60]; void *file;`, which swallows `isPack@0x38` and mislabels `fd`. Correct:

```c
typedef struct vpk_packdesc_t {   /* 0x40 */
    char  path[56];   /* +0x00  strncpy(...,0x37) */
    int   isPack;     /* +0x38  1=pack, 0=loose dir, -1=free */
    int   fd;         /* +0x3c  _open descriptor, -1 if unused */
} vpk_packdesc_t;     /* 64 bytes */
```

### `res_idrec_t.pad3c[2]` — **refuted; it is `lockCount` / `scope`**

`0x3c` is `++` on lock (`0x46fee0`,`0x46fff0`,`0x470090`,`0x470180`) and `--` on unlock (`0x46ff70`), with tag transitions at the 0↔1 boundaries. `0x40` is written `2` (Game), `1` (Level), `0` (None) and indexes the `"None "/"Level"/"Game "` table at `0x517410` (`RES_IdListCmd` `0x470640`). `engine-types.h` is already corrected (`refCount`/`state`); the field semantics stand.

### `vpk_indexrec_t.hashId` — **refuted; rename to `dirIndex`**

See §2. `engine-types.h` is already renamed to `dirId`; that is fine — the value is a dense own-index (`= DAT_005356c8`), not a hash.

---

## 4. Byte-exact record layouts

Verified against write sites, not just reads.

| struct | claim | verification |
|---|---|---|
| `vpk_packdesc_t` 64 B | path@0, isPack@0x38, fd@0x3c | `0x470ef0` write sequence; `0x470c00` init `+0x38=-1,+0x3c=-1,name[0]=0`. **path is 56 B, not 60** |
| `vpk_indexrec_t` 76 B | name@0, packIdx@0x38, compresstype@0x3c, filepos@0x40, filelen@0x44, dirIndex@0x48 | `0x471220` writes all six; `0x470370`/`0x46fa80` read them. Stride 0x4c exact |
| `res_idrec_t` 80 B | name@0, dataPtr@0x38, lockCount@0x3c, scope@0x40, dirIndex@0x44, resId@0x48, loadedSize@0x4c | `0x46f6f0` writes name/resId/dirIndex(-1)/lockCount(0)/scope(0); `0x46fa80` writes dataPtr(+0x38) and loadedSize(+0x4c). Stride 0x50 exact |
| `packheader_t` 48 B | title[34]@0, 0x1a@34, `"VPK"`@35, ver@38/39, dirPos@40, dirLen@44 | TNP.VPK bytes; `DISK_Read(fd,&hdr,0x30)`; `0x13000`/`0x14000` page sizes |

Page header: 8 B `{records@0, next@4}` (`*puVar6=array; puVar6[1]=0`; `param_4=param_4[1]`). No change to the 76/80 strides.

---

## 5. Codec audit — round-trip evidence

**VPK sentinel RLE (`CCompressor_Decompress` `0x46fcb0`).** Body matches `vpack.cpp:865-912` op-for-op (`sentinel<8 && in[1]==1`, `oSize=*(int*)(in+2)`, cursor 6, run iff `b>>5==sentinel`, count `b&0x1f` literal otherwise, terminator `in[n]==0x97 && out==end`).

Round-trip over **all 1184 compressed TNP.VPK entries** (`/tmp/kilo/vpk_codec.py`):
- size-query pass returns the stored `oSize`; decode succeeds for **1184/1184**; the `0x97` terminator and `out==end` hold for all.
- re-encoding each decoded buffer with the writer's exact `CCompressor::Compress` algorithm reproduces the **stored blob byte-for-byte: 1184/1184**.
- sentinel histogram: `{0:2, 1:248, 2:69, 3:191, 4:76, 5:328, 6:54, 7:216}` — sentinel 4 = 76 entries (note's claim upheld).
- compressed set is exactly `{SFD:594, TEX:590}`; `max(filepos+filelen)==packDirPos`, dirpos+dirlen==filesize.
- `DEFAULT.TEX`: 3392 B stored → 5460 B decoded; `w=64,h=64,mipOfs={20,4116,5140,5396}`; deltas `4096/1024/256/64` = an exact raw mip chain.

**Second (texel/lightmap) codec.** Decoder `MungeTexture` `0x4a05e0` (`b&0x80 ? (b&0x7f, count=p[1]) : (b,1)`), encoder `ParseVBMFile` `0x493f00` (halve `>>1`, run≥2 → `value|0x80,count`, else literal). This is an **in-memory, load-time representation** (the `vbm_staticMap` block): on-disk VBM lightmaps are raw, so the codec has no on-disk occurrence. Round-trip on **KAW1.VBM**: 200 faces, encode→decode recovers `raw>>1` **200/200** (`/tmp/kilo/lightmap_codec.py`). The halving keeps literals ≤0x7f so bit 7 is an unambiguous run flag.

Boundary corrections: this codec is **not** in `.TEX` mips (`.TEX` is raw after VPK decode — see the 5460-byte mip arithmetic; the only texel-decoder `&0xffffff7f` sites are `MungeTexture` and `VP_RenderSpriteQuad` `0x491000`, both on `VbmFace` lightmaps — the two other hits are flag-mask operations). The encoder run cap is **0xff**, not 0xfe.

---

## 6. Zone allocator

- **Header (40 B)** — confirmed: `size@0`, `tag@4`, `zoneid@8`, `next@0xc`, `prev@0x10`, `userptr@0x14`, `tagname[16]@0x18`; user = `block+0x28`; footer `0x1d4a11` at `block+size-4`. Evidence: `MM_Free` `0x440080`, `MM_TagMallocCore` `0x440360`, `MM_Shrink` `0x4404b0`.
- **First-fit** is a circular scan from the moving cursor `*(zone+0x2c)` to `cursor->prev`; on success the cursor advances to `block->next` (`0x440360`).
- **Purge** is inline and destructive during the scan (`9 < tag ⇒ MM_Free`). Two deviations from the note's pseudocode: (a) when the scan reaches the wrap point and that block is purgable, it is freed once before returning NULL; (b) the purge branch sets `last = restart->next; p = last->next`, not `p = last = restart->next`.
- **Split/coalesce** confirmed (`>0x40` alloc, `>0x3f` shrink, bidirectional merge, owner nulling only `>0x100`, `userptr=2` sentinel, `'@'`/`'*'`/`'$'` markers).
- **Boot order** confirmed: `0x4812e0` → `0x43fdc0` (CreateMainZone) → `VP_InitSurfaceCache` → `0x43fe30` (Init). `MM_Reserve` before `MM_Init` (fatal `0x4f103c` if after).
- **Surface cache** `((avail<0x200001)-1 & 0x180000)+0x80000` = 512 KiB or 2 MiB (`0x4a0570`).
- **Sentinel diagram errors:** sentinel->userptr = **zone base** (`piVar2[6]=(int)piVar2`), not `zone+0x30`; the header spans `zone+0x04..0x2b`, so the "zone+0x28" end marker should be `zone+0x2c`.
- The malloc-probe failure is not message-less: it returns NULL into `MM_CreateMainZone` `0x43fdc0`, which fatals `"Memory allocation failed\nTry to free hard drive space.\n"`.
- `MM_CheckHeap` `0x440a60` is **dead** (sole caller `0x440b30` has 0 callers); `MM_DumpCmd` `0x440760` is the live `mm_dump` walker and emits 3 non-fatal `ERROR:` checks plus one fatal footer check.

---

## 7. Tag-census spot-check

Mechanical extraction from the decompilation found **exactly 108 distinct literal tag names** (162 literal call sites) plus 3 dynamic functions (`DISK_AllocLoad`, `RES_LoadResource`, `FUN_0042fc70`) — matching ZA §7. The table's 108 rows were diffed against the binary: **no fabricated or missing names**, and **107/108 tag rows name a caller that matches the binary** (at least one listed caller is the enclosing function; the 108th, `surfcache`, is the `MM_TagMallocFromZone` site in `MungeTexture`, verified separately). The 7 truncations and the single `ph actorpoolfac` collision are exact.

Spot-check (32 tags): each row = tag name, enclosing function, API, numeric tag read from arg 2 (`MM_Malloc` = implicit 1 via `0x440220`).

| tag | function | API | tag# |
|---|---|---|---|
| textures | ParseVBMFile | TagMalloc | 5 |
| kvpairs | ParseVBMFile | TagMalloc | 5 |
| Vertices | ParseVBMFile | TagMalloc | 5 |
| Planes | ParseVBMFile | TagMalloc | 5 |
| TextureSystems | ParseVBMFile | TagMalloc | 5 |
| Faces | ParseVBMFile | TagMalloc | 5 |
| BSPnodes | ParseVBMFile | TagMalloc | 5 |
| buildsurface | ParseVBMFile | TagMalloc | 5 |
| vbm_staticMap | ParseVBMFile | TagMalloc | 5 |
| vbm_wactors | ParseVBMFile | TagMalloc | 5 |
| vbm_dimStaticMap | ParseVBMFile | TagMalloc | 5 |
| vp_FaceCellGrid / vp_FaceCellCounts / vp_FaceGridHasCeiling | BuildFaceCellGrid | TagMalloc | 5 |
| polyData | InitializePolyobjData | TagMalloc | 5 |
| PCsav | PC_Interpret / FUN_00454d00 | TagMalloc | 5 |
| (resource name) | RES_LoadResource (×3) | TagMalloc | 0xc |
| surfcache | MungeTexture | TagMallocFromZone | 0xd |
| directory array/list, resource array/list | RES_Init | Malloc | 1 |
| pack index, new game | RES_MountPack | Malloc | 1 |
| CLACTORS, CLSTATBAR, CLEXTRA | FUN_00416fa0 | Malloc | 1 |
| Liquid | FUN_00483c10 | Malloc | 1 |
| midistream | MID_LoadMDS | Malloc | 1 |
| gammatable | FUN_00481c80 | Malloc | 1 |
| screenshot | FUN_0043e280 | Malloc | 1 |
| ph actorpoolface | FUN_00463b50 | Malloc | 1 |

Numeric class totals: 30 `MM_TagMalloc(tag=5)` + 3 `(tag=0xc)` + 1 `(tag=0xd)`; `MM_ChangeTag` 2×5, 2×0xc, 2×1. **Tag numbers are confirmed, not guessed.** One count error only: ZA §7 says tag 12 has "3 + 3 `MM_ChangeTag`"; measured **3 + 2**.

---

## 8. Error-path reachability

**Resource (19 rows in the table, not 18).** Reachable and confirmed: CD-missing (`0x5178cc`, `RES_Init`), movies modal (`0x517850`), DEFAULT-missing (`0x51742c`), Id/Dir desync (`0x5174b4`/`0x517554`), `Memory error decompressing!` (`0x517538`), `Error in compressed file` (`0x51750c`), `Unable to open raw listed source` (`0x5174d8`), `Error fstating` (`0x4f0650`), `MM_CT at Res_man.c` (5 sites), `Improper Level Lock` (`0x517590`), `DISK_AllocLoad: Error reading` (`0x4f06b8`), silent bad magic, `WARNING: Couldn't locate game` (`0x5179a4`). **Dead:** both `DISK_Load` paths (`0x4f0678`/`0x4f0698`) — `DISK_Load` `0x433660` has 0 callers, so these are unreachable in retail.

**Zone (17 rows).** Live: OOM report, `MM_Free` ZONEID/double-free, `MM_Shrink` ZONEID/freed/newsize, `MM_ChangeTag` ZONEID, footer check via `mm_dump`. **Dead (transitively):** the three `MM_CheckHeap:` assertions (`0x4f1484`/`0x4f14f8` + back-link) — only reachable through `MM_CheckHeap` `0x440a60`, whose sole caller `0x440b30` has 0 callers. **Unreachable defensive guards** (no call site exercises them): `tag 0 invalid` (`0x4f1288`), `purgable block w/o user` (`0x4f1264`), `MM_ChangeTag: an owner is required` (`0x4f15fc`), `MM_Reserve: called after ClearMainZone!` (`0x4f103c`). **Double-counted:** the `malloc(0x500000)` probe failure is not a separate message — it funnels into the `MM_CreateMainZone` fatal.

---

## 9. Name-CSV verdicts

**`resource.csv` 52 rows, 15 V — all 15 upheld, 0 demotions, 0 wrong.** Every V is anchored to a unique behaviour and, for 7 of them, a literal string (`DISK_Load:`/`DISK_AllocLoad:` at `0x4f0678`/`0x4f06b8`; the five console-command names registered at `0x470c00`; the `CCompressor` identity via byte-equality). Caveats, not demotions: (a) `RES_Init`'s V comment says the `MM_CT at Res_man.c:%i` assert "proves the module is res_man.c" — it proves the *translation unit*, not this specific symbol; the function's role (zero descriptors, allocate both page lists, mount, register commands) is decisive on its own. (b) `RES_GetSourcePath` (G) returns a `vpk_packdesc_t*` (`&DAT_006c9fc0+idx*0x40`), not a `char *` path — the name is misleading; prefer `RES_GetPackDesc`. (c) `RES_DirSortCompare` (G) is **not** dead: it is the `qsort` comparator passed to `FUN_004ae850` inside `RES_FindByPrefix` (`0x4708d0`); the static xref count is 0 only because it is a function pointer.

**`zone.csv` 27 rows, 15 V — 14 upheld, 1 demotion.**
- **Demote `MM_Init` (0x43fe30) V → G.** No `MM_Init` string exists in the binary (the only allocator strings are `MM_Reserve/MM_Malloc/MM_TagMalloc/MM_Free/MM_Shrink/MM_ChangeTag/MM_DumpHeap/MM_CheckHeap/MM_MallocFromZone/MM_TagMallocFromZone/MM_CT`). The function sets the "initialised" flag, and `MM_Reserve`'s own fatal text is `"MM_Reserve: called after ClearMainZone!"` (`0x4f103c`), which points at **`MM_ClearMainZone`** as the probable original name. The role is verified; the literal name is not.
- `MM_TagMallocCore`, `MM_AvailCmd`, `MM_DumpCmd` have no exact-string anchor either, but their roles are decisive (common allocator body with 4 callers; the registered `mm_avail`/`mm_dump` handlers). Keep V; note the suffix is conventional.
- `MM_DumpHeap` (V) and `MM_CheckHeap` (V) names are string-anchored and correct, but both are dead code (see §8); liveness is not part of a name verdict.

---

## 10. Prioritized corrections

**P0 — will break read paths if left:**
1. `engine-types.h` `vpk_packdesc_t`: `char path[60]; void *file;` → `char path[56]; int isPack; int fd;`. The current struct omits `isPack`, overlaps it with `path`, and types the descriptor as a pointer.
2. `loader-validation.md` §2.2 / `formats/vpk.md:56` / §8 line 261: "chained hash table … linked via `rec[1]`" → "paged linear array, 1024/page, page-header `next`, linear `strcmp`, no hash". `hashId@0x48` → `dirIndex@0x48` (dense own index); `FILE*@0x3c` → `int fd@0x3c`; `indexHashId@0x44` → `dirIndex@0x44` (+ `lockCount@0x3c`, `scope@0x40`).
3. `loader-validation.md` §2.1.1: fix `VPK_LookupFile` arg order (name is arg 4).

**P1 — factual errors:**
4. `resource-layer.md` §3.1: `path[60]` → `path[56]`; add `isPack@0x38` to the field table (it is currently missing from the struct row list, present only in prose).
5. `resource-layer.md` §4.1 / §10 Q4: registry hive is **HKLM** (`0x80000002`), not HKCU.
6. `resource-layer.md` §6.2: the second codec is **VBM lightmap/static-map only**, not `.TEX` mip data; encoder run cap is **0xff**, not 0xfe.
7. `zone-allocator.md` §2: sentinel `userptr` = zone base (not `zone+0x30`); sentinel spans `+0x04..+0x2b` (diagram end `0x28`→`0x2c`).
8. `zone-allocator.md` §7: tag 12 = 3 `MM_TagMalloc` + **2** `MM_ChangeTag` (not 3).
9. `zone-allocator.md` §5: `MM_FreeTag(lo,hi)` has **2** arguments; only `MM_FreeTagFromZone(zone,lo,hi)` takes a zone.
10. `zone-allocator.md` §4.2: add the wrap-point purge and fix `p = last = restart->next` → `last = restart->next; p = last->next`.

**P2 — dead-code / liveness labelling:**
11. `resource-layer.md` §7: mark the two `DISK_Load` error rows **unreachable** (0 callers).
12. `zone-allocator.md` §6/§8: `MM_CheckHeap` is transitively dead (only caller `0x440b30` is dead); the live `mm_dump` walker is `MM_DumpCmd` with `ERROR:`-prefixed non-fatal checks (footer check remains fatal). Mark the four "unreachable defensive guards" and merge the malloc-probe row into the `MM_CreateMainZone` fatal.
13. `zone.csv`: demote `MM_Init` → `G`, propose `MM_ClearMainZone` (probable, string `0x4f103c`); note `RES_DirSortCompare` is a live `qsort` callback, not dead.
