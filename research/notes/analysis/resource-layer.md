# Subsystem 1 — Resource / VPK layer

**Phase 2 subsystem 1** (`docs/PROJECT-SPEC.md` §2.2 row 1).
**Target:** `research/bin/tnp_z_extract/tnp.exe` — SHA-256 `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b`, ImageBase `0x400000`, 1,310,208 B.
**Workspace:** `~/tools/ws/tnp_analysis` (4104 functions / 453 named), read via the identical read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/`. **No mutation performed** — no `retrokit names` / `reexport` / `analyze`. Name proposals are in `research/notes/names/resource.csv`.
**Date:** 2026-11-30. Confidence per §0.4 (`confirmed` / `probable` / `hypothesis`).
**Knowledge base:** queried Obsidian MCP (`obsidian_search_notes`, live) for prior VPK / Vampire resource work — no project note exists; the only relevant material is this repository's own Phase 1 notes, which this document builds on rather than repeats (`formats/vpk.md`, `formats/vpack-writer.md`, `analysis/loader-validation.md` §2). Nothing here re-derives Phase 1 results; new material is marked **new** below.

---

## 0. What is new relative to Phase 1

`loader-validation.md` §2 established the shape of the chain (`name → id → fseek/fread → decompress`), the three table strides, and the byte-identity of the decompressor. This pass adds:

1. **The directory "hash table" is not a hash table.** It is a **paged linear array** (1024 records per page, pages chained) searched with a linear `strcmp` scan, and the field previously called `hashId` at `+0x48` is the record's own **array index**, used only for the desynchronization check. §3.2.
2. **The mount table is fully decoded** — 10 descriptors, the `isPack` flag at `+0x38`, a raw **file descriptor** (not a `FILE *`) at `+0x3c`, and the fact that a mount can register **both** a `.VPK` and a same-named loose directory. §3.1, §4.1.
3. **Mount order and precedence are pinned**: `TNP` → registry `PakDirs` → `-game`/`+game` args → `maps.vpk`, and **last mount wins** on a name collision because insertion overwrites the existing record in place. §4.3.
4. **The resource-id layer is a separate table with its own scope/lock model** (`+0x3c` lockcount, `+0x40` scope 0/1/2 = None/Level/Game) that drives the MM tag transitions 12 ↔ 5 ↔ 1. §3.4, §4.5.
5. **The `DEFAULT.` fallback is per-extension** (`DEFAULT.` + the text after the first `.`), not a fixed filename. §4.4.
6. **A second, unrelated RLE codec** exists in the VBM **lightmap / static-map** path (`value|0x80` + count). It is *not* the VPK codec, and — corrected by `verification/resource-zone-audit.md` §5 — it is **not** in `.TEX` mip data either: `.TEX` is raw after VPK decompression (the 5460-byte mip arithmetic is `20+4096+1024+256+64`). §6.
7. **The game reader does not validate `versionMajor`** — only the 3-byte `VPK` marker. §7.
8. `DISK_Load` and `MM_MallocFromZone` have **zero xrefs** in the retail build. §2.

---

## 1. Function inventory

### 1.1 Engine functions in the layer (36)

Sizes and caller counts from `decomp/functions.csv`. "Callers" is the static xref count; `0` means no code or data xref was found.

| addr | name | size | callers | evidence |
|---|---|--:|--:|---|
| `0x470c00` | `RES_Init` | 752 | 1 | Registers `res_idstat`/`res_idlist`/`dir`/`res_fileinfo`/`res_locator`; mounts `TNP`, registry `PakDirs`, `-game` args, `maps.vpk`. Module proven by assert string `MM_CT at Res_man.c:%i` (`0x517578`). **V** |
| `0x470ef0` | `RES_MountPack` | 801 | 1 | Appends `.VPK`, reads 48-byte header, checks marker `VPK`, `packDirLen>>6` entries, iterates 64-byte records. Writer correspondence `vpack.cpp:546-571`. **V** |
| `0x471220` | `RES_AddDirEntry` | 408 | 2 | Writes the 76-byte in-memory record field-by-field (`+0x38/+0x3c/+0x40/+0x44/+0x48`); grows the page list at 1024. **V** |
| `0x4713c0` | `RES_MountDirectory` | 865 | 2 | Self-recursive `findfirst`/`findnext` scan of a loose directory; feeds `RES_AddDirEntry`. **G** |
| `0x471730` | `RES_Shutdown` | 101 | 0 | Walks both page lists and `MM_Free`s every array + header. Not wired. **G** |
| `0x470370` | `VPK_LookupFile` | 414 | 8 | Applied 2026-11-29. Arg order corrected: name is the **4th** argument. **V** |
| `0x46f6f0` | `RES_FindResource` | 806 | 22 | Applied. `DEFAULT.` fallback + id-record append + directory scan. **V** |
| `0x46fa80` | `RES_LoadResource` | 555 | 8 | Applied. Two-pass decompress, tag `0xc`, raw-path branch. **V** |
| `0x46fd50` | `RES_GetData` | 82 | 38 | Applied. **V** |
| `0x46fa20` | `RES_GetSize` | 82 | 1 | Returns `idrec+0x4c`; sole caller `SND_Register` (`0x476aa0`) needs the WAV blob length. **G** |
| `0x46fdb0` | `RES_FindData` | 92 | 0 | `RES_FindResource` + `RES_GetData`. **G** |
| `0x46fe10` | `RES_IsValidId` | 58 | 2 | Silent validity test of `idrec+0x48 == id`. **G** |
| `0x46fe50` | `RES_GetSourcePath` | 140 | 1 | id → dir record → pack descriptor path, only when `desc+0x38 != 0`. **G** |
| `0x46fee0` | `RES_Lock` | 137 | 3 | lockcount++ at `idrec+0x3c`; asserts ZONEID at `data-0x20`; `MM_ChangeTag(data,5)`. Assert line `0x38d`. **G** |
| `0x46ff70` | `RES_Unlock` | 123 | 4 | lockcount--; at 0 → `MM_ChangeTag(data,0xc)`. Assert line `0x3a0`. **G** |
| `0x46fff0` | `RES_LockGame` | 159 | 1 | `MM_ChangeTag(data,1)`, scope `+0x40 = 2`. **G** |
| `0x470090` | `RES_FindGame` | 232 | 4 | `RES_LockGame` + out-pointer. Callers `PC_LoadObject`, `0x481c80`, `0x483c10`. **G** |
| `0x470180` | `RES_LockLevel` | 191 | 1 | `MM_ChangeTag(data,5)`, scope `+0x40 = 1`, warns `Warning: Improper Level Lock '%s'.` **G** |
| `0x470240` | `RES_FindLevel` | 103 | 0 | `RES_LockLevel` + out-pointer. **G** |
| `0x4702c0` | `RES_UnlockLevel` | 172 | 9 | Level-change release: every scope-1 record → tag `0xc`; then `VP_FreeSurfaceCache` and `MM_FreeTag(5,5)`. **G** |
| `0x4702b0` | `RES_BeginLevelScope` | 11 | 1 | Clears `DAT_00517408` (level-lock warning flag). **G** |
| `0x470520` | `RES_IdStatCmd` | 282 | 0 | `res_idstat`; `Statistics for Res entry %d`, `Data pointer: Cached out`. **V** |
| `0x470640` | `RES_IdListCmd` | 128 | 0 | `res_idlist`; `   ID Scope Name` + scope table `None `/`Level`/`Game `. **V** |
| `0x4706c0` | `RES_DirCmd` | 483 | 0 | `dir`; `syntax: dir (subdir)`. **V** |
| `0x470a10` | `RES_FileInfoCmd` | 353 | 0 | `res_fileinfo`; prints `IsPack: %d` = descriptor `+0x38`. **V** |
| `0x470b80` | `RES_LocatorCmd` | 122 | 0 | `res_locator`; Filename/Position/Length. **V** |
| `0x4708d0` | `RES_FindByPrefix` | 316 | 1 | Prefix scan of the directory list (`_strncmp` against `DAT_0051772c`); sole caller is the menu init `0x440ba0`. **G** |
| `0x4708b0` | `RES_DirSortCompare` | 25 | 0 | `__strcmpi(a+4,b+4)` — sort/bsearch callback. Dead. **G** |
| `0x433550` | `DISK_Open` | 87 | 2 | `_open(path, O_BINARY, 0666)` + `_fstat`; stores the fd through the out-ptr, returns size. Fatal `Error fstating %s`. **G** |
| `0x4335f0` | `DISK_Close` | 14 | 4 | thunk → `_close`. **G** |
| `0x433600` | `DISK_Seek` | 21 | 2 | thunk → `_lseek(fd,off,SEEK_SET)`. **G** |
| `0x433620` | `DISK_Read` | 24 | 2 | thunk → `_read(fd,buf,len)`. **G** |
| `0x433660` | `DISK_Load` | 188 | **0** | Applied. **Unreferenced in the retail build** — no code or data xref. **V** |
| `0x433720` | `DISK_AllocLoad` | 309 | 4 | Applied. 3rd arg `0` = raw path (bypasses VPK). Zone tag = the requested filename. **V** |
| `0x46fcb0` | `CCompressor_Decompress` | 150 | 1 | Applied; byte-identical to `vpack.cpp:865-912`. **V** |
| `0x4dd130` | `M_StrUpper` | 182 | 6 | Locale-aware uppercase (`LCMapStringA` when `DAT_00698708` set, else in-place `a-z`→`A-Z`). Normalizes every name before comparison. **G** |

### 1.2 CRT / library wrappers reached from the layer (14)

Listed for completeness; proposals are `G` and marked as CRT in the CSV. `names/resource.csv` carries **52** rows: these 36 + 14, plus the two cross-cutting reporters `Sys_Error` (`0x47f190`) and `Sys_Log` (`0x47f210`) catalogued in §1.4.

| addr | wrapper | role |
|---|---|---|
| `0x4bb870` | `_open` | pack descriptor fd |
| `0x4dcd40` | `_fstat` | size check in `DISK_Open` |
| `0x4b7070` | `_lseek` | seek to `filepos` |
| `0x4b2610` | `_read` | read blob / index |
| `0x4b1e50` | `_close` | close raw-file handle |
| `0x4afa80` | `_findfirst` | pack-exists / is-directory test in `RES_MountPack` |
| `0x4afcd0` | `_findclose` | ditto |
| `0x4ad110` | `fopen` | `DISK_Load`/`DISK_AllocLoad` open the resolved pack with `"rb"` |
| `0x4ad130` | `fread` | ditto; return value drives the truncated-read check |
| `0x4acf10` | `fclose` | ditto |
| `0x4af3b0` | `fseek` | ditto |
| `0x4af200` | `ftell` | raw-file sizing in `DISK_Load` |
| `0x4ae680` | `malloc` | **compressed staging buffer** (CRT heap, not the zone) |
| `0x4ae730` | `free` | ditto |

### 1.3 Consumers (who eats resources)

Derived from the reverse call graph on `DISK_Load`/`DISK_AllocLoad`/`RES_*`/`VPK_LookupFile`. These belong to other subsystems; listed to show the layer's blast radius.

| consumer | subsystem | what it pulls |
|---|---|---|
| `0x493f00` `ParseVBMFile` | 3 map/geometry | `VPK_LookupFile` for the base offset + `RES_FindResource`/`RES_GetData` for textures; 14 `vbm_*` zone tags |
| `0x4973b0` | 3 | `MAPS\%s` level header (`SafeRead` family) |
| `0x473fb0` | 3 | `maps\%s` existence check for the warp command |
| `0x416fa0` | 3/7 | client map load/precache: `VPK_LookupFile` + `RES_FindResource` + `CLACTORS`/`CLEXTRA`/`CLSTATBAR` |
| `0x493b80` `VP_BuildTextureCache` | 5 | `RES_GetData(rec+4)` → `.TEX` blob |
| `0x483c10` | 5 | `colormap.lmp`, `transtbl.lmp`, `tables\*.tbl`, `sprites\lflare.sfd`, liquid tables |
| `0x4862e0` `InitClampTextures` | 5 | `clamp.txt`, `textures\%s.tex` |
| `0x4754d0` | 6 | `anims.seq` → `animHdr`/`soundHdr`/`sfdHdr`/`sfdPrecache` |
| `0x475850` `SEQ_ModelFromHandle` | 6 | `RES_GetData` |
| `0x476aa0` `SND_Register` | 10 | `RES_GetData` + `RES_GetSize` (WAV blob) |
| `0x4a8010`/`0x4a98f0`/`0x4a9ed0` | 10 | MIDI/`.MDS`: `RES_FindResource` + `RES_GetData` + `RES_Lock`/`RES_Unlock` |
| `0x4546c0` `PC_LoadObject` | 8 | `RES_FindGame` + `RES_Unlock` (`.RPC` objects) |
| `0x474bf0` `PushScript` | 8 | `DISK_AllocLoad` raw script file |
| `0x472c30`/`0x4730a0`/`0x473670` | save/load | `DISK_AllocLoad` with `flag=0` (raw filesystem, **bypasses VPK**) |
| `0x440ba0` | 12 menu | `RES_FindResource` for `fonts\menufont.sfd` etc.; `RES_FindByPrefix` |
| `0x47f190` `Sys_Error` / `0x47f210` `Sys_Log` | cross-cutting | every fatal / non-fatal report in this layer |

### 1.4 Cross-cutting reporters (2)

| addr | name | callers | role |
|---|---|--:|---|
| `0x47f190` | `Sys_Error` | 123 | `vsnprintf` into a 200-byte buffer, flush, `MessageBoxA(…, "Fatal Error...Shutting down", MB_OK)`, `exit(1)`. Every fatal in this layer and the allocator goes through it. |
| `0x47f210` | `Sys_Log` | 133 | `vsnprintf` then `WriteConsoleA` / `OutputDebugStringA` / log file per `DAT_0068ece0`. Non-fatal reporting path. |

---

## 2. Globals

| global | role | proven at |
|---|---|---|
| `DAT_006c9fb4` | **directory** page-list **head** | `RES_Init`, `RES_AddDirEntry`, `VPK_LookupFile`, `RES_LoadResource` |
| `DAT_006c9fac` | directory page-list **tail** | `RES_Init`, `RES_AddDirEntry` |
| `DAT_006c9fb8` | **resource-id** page-list **head** | `RES_Init`, `RES_FindResource`, `RES_GetData` |
| `DAT_006c9fb0` | resource-id page-list **tail** | `RES_Init`, `RES_FindResource` |
| `DAT_006c9fc0` | pack-descriptor array base (stride `0x40`, 10 slots) | `RES_Init` init loop, `RES_MountPack` |
| `DAT_006c9ff8` | alias for `desc+0x38` (`isPack`) | `RES_MountPack`, `RES_AddDirEntry`, `RES_LoadResource` |
| `DAT_006c9ffc` | alias for `desc+0x3c` (fd) | `RES_MountPack`, `RES_Init` |
| `DAT_005356c8` | directory record count | `RES_AddDirEntry`, `VPK_LookupFile`, `RES_FindResource` |
| `DAT_005356cc` | directory page count | `RES_AddDirEntry` |
| `DAT_005356bc` | resource-id record count | `RES_FindResource`, `RES_IdListCmd`, `RES_UnlockLevel` |
| `DAT_005356d0` | mounted pack count (max 10) | `RES_MountPack` |
| `DAT_00517408` | level-lock warning enable (init `1`) | `RES_LockLevel`, `RES_BeginLevelScope`, `RES_UnlockLevel` |
| `PTR_DAT_00517400` | `"TNP"` — default game name mounted first | `RES_Init` |
| `PTR_DAT_00517404` | `"VPK"` — extension appended + marker compared | `RES_MountPack` |
| `DAT_004f0ee8` | `"."` | `RES_MountPack` |
| `DAT_004ed664` | `"\\"` — path separator | `VPK_LookupFile`, `RES_LoadResource` |
| `DAT_00698708` | locale handle for `M_StrUpper` | `M_StrUpper` |

`RES_Init` zeroes exactly **10** descriptors (`puVar5` walks `0x6c9ffc → 0x6ca27c` in 64-byte steps), setting `path[0]=0`, `desc+0x38 = -1`, `desc+0x3c = -1`.

---

## 3. Data structures (field offsets)

### 3.1 Pack descriptor — `vpk_packdesc_t`, stride `0x40` (64), 10 slots at `DAT_006c9fc0`

| off | size | field | evidence |
|--:|--:|---|---|
| `0x00` | 56 | `char path[56]` — pack path or loose-directory path; written with `strncpy(dst, src, 0x37)` so at most 55 chars | `RES_MountPack` |
| `0x38` | 4 | `int isPack` — `1` = opened `.VPK` file, `0` = loose directory, `-1` = unused slot | `RES_MountPack` sets 1 / 0; `VPK_LookupFile` and `RES_LoadResource` branch on it; `res_fileinfo` prints it as `IsPack: %d` |
| `0x3c` | 4 | `int fd` — raw **file descriptor** from `_open`, `-1` when unused | `DISK_Open` stores it; `DISK_Seek`/`DISK_Read`/`DISK_Close` take it |

> **Correction to `loader-validation.md` §2.2 and `engine-types.h`:** the field at `+0x3c` is a **file descriptor**, not a `FILE *`. `RES_LoadResource` and `RES_MountPack` use `_lseek`/`_read` on it, never `fseek`/`fread`. `engine-types.h:145` declares it `void *file` — it should be `int fd`.

### 3.2 Directory record — `vpk_indexrec_t`, stride `0x4c` (76)

Pages of **1024** records; page header is 8 bytes `{void *array; struct page *next;}`.

| off | size | field | evidence |
|--:|--:|---|---|
| `0x00` | 56 | `char name[]` — normalized (uppercased) `\`-separated path; `strncpy(..., 0x37)` so ≤55 chars, matching the on-disk `name[55]` | `RES_AddDirEntry`, `VPK_LookupFile` |
| `0x38` | 4 | `int packIdx` — index into the pack-descriptor array | `VPK_LookupFile`, `RES_LoadResource` |
| `0x3c` | 4 | `int compresstype` — `0` stored, `≠0` sentinel-RLE | `RES_LoadResource` |
| `0x40` | 4 | `int filepos` — absolute offset inside the owning pack | `VPK_LookupFile` |
| `0x44` | 4 | `int filelen` — stored (possibly compressed) length | `VPK_LookupFile` |
| `0x48` | 4 | `int dirIndex` — **this record's own index** in the global paged array | written `= DAT_005356c8` at insert; compared in `RES_LoadResource` / `RES_FindResource` |

> **Correction (new):** `loader-validation.md` §2.2 and `vpk.md:56` describe this as a *"chained hash table … linked via `rec[1]`"* and call `+0x48` a *"hash-slot id"*. Neither is right. `RES_AddDirEntry` and `VPK_LookupFile` both walk `for (i = 0; i < count; i++) { rec = page->array + (i & 0x3ff) * 0x4c; if (i & 0x3ff) == 0x3ff) page = page->next; }` and compare with `strcmp`. There is **no hash function and no per-record chain link**; `rec[1]` is not used (the page *header* has the `next` pointer, which is what `rec[1]` looked like to a decompiler reading the array base as a record). `+0x48` is a flat array index. Confidence: **confirmed**.

On-disk → in-memory mapping (`packindex_t` 64 B → `vpk_indexrec_t` 76 B):

| on-disk | → | in-memory |
|---|---|---|
| `name[55]` @0 | → | `name` @`0x00` (uppercased by `M_StrUpper`) |
| `compresstype` @55 | → | `compresstype` @`0x3c` |
| `filepos` @56 | → | `filepos` @`0x40` |
| `filelen` @60 | → | `filelen` @`0x44` |
| — | → | `packIdx` @`0x38` (supplied by the mount call) |
| — | → | `dirIndex` @`0x48` (assigned at insert) |

### 3.3 Page header — 8 bytes

| off | field |
|--:|---|
| `0x00` | `void *array` — 1024 records (`0x13000` B for directory pages, `0x14000` B for resource pages) |
| `0x04` | `struct page *next` — `0` = last page |

Fresh directory pages are pre-initialised to `name[0]=0`, `packIdx=-1`, `compresstype=0`, `filepos=0`, `filelen=-1`. Fresh resource pages to `name[0]=0`, `dataPtr=0`, `+0x3c=0`, `+0x40=0`, `+0x44=-1`, `+0x4c=0`.

### 3.4 Resource-id record — `res_idrec_t`, stride `0x50` (80)

| off | size | field | evidence |
|--:|--:|---|---|
| `0x00` | 56 | `char name[]` — normalized resource name | `RES_FindResource` |
| `0x38` | 4 | `void *dataPtr` — loaded blob; `NULL` = not resident ("Cached out") | `RES_GetData`, `RES_IdStatCmd` |
| `0x3c` | 4 | `int lockCount` — `++`/`--` by the lock/unlock API | `RES_Lock`/`RES_Unlock`/`RES_LockGame`/`RES_LockLevel` |
| `0x40` | 4 | `int scope` — `0` None, `1` Level, `2` Game | `res_idlist` prints `None `/`Level`/`Game ` indexed by this field (`0x517410`) |
| `0x44` | 4 | `int dirIndex` — index of the matching directory record, `-1` if the name is not in any pack | `RES_LoadResource`, `RES_GetSourcePath` |
| `0x48` | 4 | `int resId` — this record's own index (same desync-check pattern) | `RES_GetData` |
| `0x4c` | 4 | `int loadedSize` — **uncompressed** size after load | `RES_LoadResource`, `RES_GetSize` |

> `engine-types.h:161-168` labels `+0x3c`/`+0x40` as `pad3c[2]`; they are `lockCount` and `scope`.

### 3.5 Zone tags used by this layer

| tag | meaning | set by |
|--:|---|---|
| `1` | permanent / game scope — never purged, survives level change | `RES_LockGame`, `RES_FindGame` |
| `5` | level scope — bulk-freed by `MM_FreeTag(5,5)` on level change | `RES_Lock`, `RES_LockLevel` |
| `12` (`0xc`) | purgable resource cache | `RES_LoadResource` (initial tag), `RES_Unlock`, `RES_UnlockLevel` |

---

## 4. Control flow

### 4.1 Mount (`RES_MountPack`, `0x470ef0`)

```
RES_Init (0x470c00)
  ├─ zero 10 pack descriptors; DAT_006c9fb4/fac = new directory page list (1024×76 B)
  │  DAT_006c9fb8/b0 = new resource page list (1024×80 B)
  ├─ RES_MountPack("TNP")                       ; PTR_DAT_00517400
  ├─ RegOpenKeyExA(HKLM, "SOFTWARE\Microsoft\DirectPlay\Applications\Take No Prisoners")
  │  RegQueryValueExA("PakDirs") → split on spaces → RES_MountPack(each)
  ├─ -game / +game command-line args → RES_MountPack(each)
  ├─ RES_MountPack("maps.vpk")
  ├─ VPK_LookupFile(..., "maps\company.vbm") == 0 → Sys_Error("You must insert the Take No Prisoners CD to play.")
  ├─ VPK_LookupFile(..., "avis\raven.avi") == 0 → MessageBox "The movies were not found…"
  │     (answer != IDOK → DAT_006bc648 = 1, continue)
  └─ CON_RegisterCommand(res_idstat, res_idlist, dir, res_fileinfo, res_locator)
```

Inside `RES_MountPack(name)`:

1. If the name has no `.` after the last `\`, build `name + "." + "VPK"` in a zone block tagged `"new game"`; otherwise copy the name verbatim.
2. `_findfirst(candidate)`: if it exists **and is not a directory** and `packCount < 10` →
   `strncpy(desc.path, candidate, 0x37)`, `desc.isPack = 1`, `desc.fd = DISK_Open(candidate)` (`_open` + `_fstat`), `packCount++`, `bVar3 = true`.
3. `_findclose`. `_findfirst(originalName)`: if it exists **and is a directory** and `packCount < 10` →
   `strncpy(desc.path, name, 0x37)`, `desc.isPack = 0`, `desc.fd = -1`, `packCount++`, `bVar4 = true`.
   **A single mount can therefore register two descriptors** — the pack file and a same-named loose directory.
4. If `bVar3` (pack file): `DISK_Seek(fd, 0)`, `DISK_Read(fd, &hdr, 0x30)`.
   Check `hdr.marker[0..2] == "VPK"` — **nothing else is validated**.
   `n = hdr.packDirLen >> 6`; `tmp = MM_Malloc(hdr.packDirLen, "pack index")`;
   `DISK_Seek(fd, hdr.packDirPos)`; `DISK_Read(fd, tmp, hdr.packDirLen)`.
   For each of the `n` 64-byte records: `RES_AddDirEntry(packIdx, rec+0, dword[rec+56], dword[rec+60], byte[rec+55])`.
   `MM_Free(tmp)`.
5. Else if `bVar4`: `RES_MountDirectory(path, dirIdx, 0)` — recursive loose-file scan.
6. Else: `CON_Printf` + `Sys_Log` `"WARNING: Couldn't locate game \"%s\".\n"` — **non-fatal**.
7. `MM_Free(candidateString)`.

### 4.2 Directory insertion (`RES_AddDirEntry`, `0x471220`)

```
name = M_StrUpper(name)                       ; uppercased IN PLACE
for i in 0 .. dirCount-1:                     ; linear scan across pages
    rec = page->array + (i & 0x3ff) * 0x4c
    if strcmp(rec.name, name) == 0:
        rec.packIdx = packIdx; rec.filepos = pos; rec.filelen = len; rec.compresstype = ct
        return                                ; LAST MOUNT WINS — dirIndex is NOT rewritten
slot = tail->array + (dirCount & 0x3ff) * 0x4c
slot.dirIndex = dirCount; strncpy(slot.name, name, 0x37)
slot.packIdx/filepos/filelen/compresstype = args
dirCount++
if (dirCount & 0x3ff) == 0: allocate a new 1024-record page, link tail->next, tail = new, pageCount++
```

### 4.3 Search order and precedence — `MAPS.VPK` vs `TNP.VPK`

* **Mount order:** `TNP.VPK` first, then registry `PakDirs`, then `-game`/`+game` overlays, then `maps.vpk` **last**.
* **Lookup order:** `VPK_LookupFile` scans the directory array from index 0 and returns the **first** name match.
* **Precedence rule:** because §4.2 overwrites an existing record's `packIdx`/`filepos`/`filelen`/`compresstype` in place, the **last mount that contains a name wins**. `MAPS.VPK` therefore overrides `TNP.VPK` for any shared name, and a `-game` overlay overrides `TNP.VPK` but is itself overridden by `maps.vpk`.
* In practice the two shipped archives are disjoint by type — `TNP.VPK` = 2169 entries with **zero** `.VBM`, `MAPS.VPK` = 23 entries all `.VBM` (`vpack-writer.md` §4.1) — so no collision occurs with retail data. The precedence rule is still load-bearing for any overlay/pak-dir content.
* Loose-directory mounts are registered **after** the pack of the same name within one `RES_MountPack` call, so a loose directory overrides its own `.VPK`.

### 4.4 Name → resource id (`RES_FindResource`, `0x46f6f0`)

```
name = M_StrUpper(name)
isDefault = (strncmp(name, "DEFAULT.", 8) == 0)
for i in 0 .. idCount-1:                       ; linear scan of the id table
    if strcmp(idrec.name, name) == 0: return idrec.resId
slot = idTail->array + (idCount & 0x3ff) * 0x50
slot.resId = idCount; strncpy(slot.name, name, 0x50-ish)
slot.dirIndex = -1; slot.dataPtr = 0; slot.lockCount = 0; slot.scope = 0
for i in 0 .. dirCount-1:                      ; linear scan of the directory array
    if strcmp(dirrec.name, name) == 0: slot.dirIndex = dirrec.dirIndex; break
if slot.dirIndex != -1:
    idCount++   (new page at 1024)
    return slot.resId
if isDefault: Sys_Error("RES_MAN: Unable to locate default resource '%s'.\n")
else: recurse with "DEFAULT." + (text after the first '.')   ; per-extension default
```

The fallback is therefore **`DEFAULT.<extension>`** — e.g. a miss on `sprites\foo.sfd` retries as `DEFAULT.SFD`. This matches the shipped `default.sfd` / `default.tex` / `default.tbl` / `default.pal` (`formats/demo-samples.md`). A miss on the default itself is fatal.

Note the record slot is **not committed** (`idCount` not incremented) when the name is absent from every pack, so a failed lookup does not consume an id.

### 4.5 Lazy load (`RES_GetData` → `RES_LoadResource`, `0x46fd50` → `0x46fa80`)

```
RES_GetData(id):
    rec = idPage(id>>10)->array + (id & 0x3ff) * 0x50
    if rec.resId != id: Sys_Error("RES_MAN: Id List Desynchronized.\n")
    if rec.dataPtr == 0: RES_LoadResource(rec)
    return rec.dataPtr

RES_LoadResource(rec):
    drec = dirPage(rec.dirIndex>>10)->array + (rec.dirIndex & 0x3ff) * 0x4c
    if drec.dirIndex != rec.dirIndex: Sys_Error("RES_MAN: Dir List Desynchronized.\n")
    desc = &packs[drec.packIdx]
    if desc.isPack:                                   ; ---------- pack path ----------
        DISK_Seek(desc.fd, drec.filepos)
        if drec.compresstype != 0:                    ; two-pass decompress
            tmp = malloc(drec.filelen)                ; CRT heap, NOT the zone
            if tmp == 0: Sys_Error("Memory error decompressing!")
            DISK_Read(desc.fd, tmp, drec.filelen)
            oSize = CCompressor_Decompress(tmp, 0, drec.filelen, 0)     ; pass 1: size query
            if oSize == 0: Sys_Error("RES_MAN: Error in compressed file '%s'.\n", rec.name)
            MM_TagMalloc(oSize, 0xc, &rec.dataPtr, rec.name)            ; tag 12, purgable
            rec.loadedSize = oSize
            if CCompressor_Decompress(tmp, rec.dataPtr, drec.filelen, 1) == 0:  ; pass 2: fill
                Sys_Error("RES_MAN: Error in compressed file '%s'.\n", rec.name)
            free(tmp)
        else:
            MM_TagMalloc(drec.filelen, 0xc, &rec.dataPtr, rec.name)
            rec.loadedSize = drec.filelen
            DISK_Read(desc.fd, rec.dataPtr, drec.filelen)
    else:                                             ; ---------- loose-directory path ----------
        path = desc.path + "\\" + rec.name
        fd = DISK_Open(path)                          ; fatal "RES_MAN: Unable to open raw listed source '%s'."
        MM_TagMalloc(drec.filelen, 0xc, &rec.dataPtr, rec.name)
        rec.loadedSize = drec.filelen
        DISK_Read(fd, rec.dataPtr, drec.filelen)
        DISK_Close(fd)
```

Two-pass decompress: **pass 1 with `out == NULL` and 4th arg `0` returns the stored uncompressed size** (the dword at `in+2`); the block is then allocated in the zone with **tag `0xc`** and the caller's slot (`&rec.dataPtr`) registered as the block's *user pointer* so a purge can null it; **pass 2 with 4th arg `1` fills it**. The staging buffer for the compressed bytes is CRT `malloc`, never the zone — so a failed decompress leaks no zone memory but does leak the staging buffer on the fatal paths (the `Sys_Error` calls after `malloc` do not `free`).

The `MM_TagMalloc(size, tag, &rec.dataPtr, rec.name)` call also means **the zone block's tag name is the resource name**, truncated to 15 characters — which is why `mm_dump` shows file names for cached resources.

### 4.6 Raw-file paths (`DISK_Load` / `DISK_AllocLoad`)

`DISK_AllocLoad(name, &out, flag)` — `flag != 0` resolves through `VPK_LookupFile`; `flag == 0` treats `name` as a plain filesystem path and sizes the read with `fseek(END)`/`ftell`. Then `fopen(path,"rb")`, `fseek(filepos)`, `MM_Malloc(size, name)` (**tag 1**, tag name = the filename), `fread`. On a short read: `MM_Free`, `Sys_Log("DISK_AllocLoad:  Error reading %s")`, return `-1` — **non-fatal**.

`DISK_Load(name, buf)` (unreferenced) resolves via `VPK_LookupFile`, sizes the file with `fseek(END)`/`ftell`, `fread`s into the caller's buffer, and treats a short read as **fatal** (`Sys_Error("DISK_Load:  Error reading %s")`). The asymmetry in error severity between the two entry points is real, not a decompiler artifact.

### 4.7 Level change / purge interaction

`RES_UnlockLevel` (`0x4702c0`, 9 callers) is the level-change memory release and is the only place the resource layer and the zone allocator's bulk-free meet:

```
for every res_idrec with scope == 1:
    lockCount = 0; scope = 0
    if dataPtr: assert ZONEID at dataPtr-0x20; MM_ChangeTag(dataPtr, 0xc)
DAT_00517408 = 1
VP_FreeSurfaceCache()          ; MM_FreeTagFromZone(surfcacheZone, 0xd, 0xd)
MM_FreeTag(5, 5)               ; free every tag-5 block in the main zone
DAT_00691ba8 = 0
```

---

## 5. Archive layout cross-check (unchanged from Phase 1, cited not re-derived)

`packheader_t` = **48 B** (`vpack-writer.md` §1 — `packDirPos − Σ filelen == 48` in both shipped archives), `packindex_t` = 64 B on disk, index appended at `packDirPos`, no padding. Sentinel-RLE codec per `vpack-writer.md` §5. Only `.SFD`/`.TEX` are compressed, gated at >25 % savings (`vpack-writer.md` §4). All of this is re-confirmed by the reader's own arithmetic in `RES_MountPack` (`packDirLen >> 6`, seek to `packDirPos`, read `packDirLen`) — no contradiction found.

---

## 6. Codecs present

### 6.1 VPK sentinel RLE — `CCompressor_Decompress` `0x46fcb0` — **confirmed**

Byte-for-byte identical to `vpack.cpp:865-912` (see `vpack-writer.md` §5, `vpk.md` §Compression). Binary form of the contract:

```c
int CCompressor_Decompress(byte *in, byte *out, int inLen, int writeOutput)
{
    sentinel = in[0];
    if (sentinel >= 8) return 0;
    if (in[1] != 1)    return 0;
    oSize = *(int *)(in + 2);
    if (!writeOutput) return oSize;                 // size-query pass
    byte *end = out + oSize;  int n = 6;
    while (out < end) {
        if (inLen <= n) return 0;                   // ran off the input
        b = in[n];
        if ((b >> 5) == sentinel) {                 // run token
            v = in[n+1];  cnt = b & 0x1f;
            for (i = 0; i < cnt; i++) *out++ = v;   // cnt == 0 emits nothing
            n += 2;
        } else { *out++ = b; n += 1; }              // literal
    }
    if (in[n] == 0x97 && out == end) return oSize;  // terminator + exact size
    return 0;
}
```

Container: `[0] sentinel 0..7`, `[1] marker 1`, `[2..5] dword uncompressed size`, `[6..] tokens`, `[last] 0x97`.
Only caller: `RES_LoadResource`. Sentinel `4` occurs in 76 shipped entries and decodes fine (`vpack-writer.md` §5.5) — do **not** "fix" a reader to reject it.

### 6.2 Texel run codec — a **second, unrelated** codec — **confirmed**

Present in the VBM lightmap / static-map payloads, i.e. applied *after* VPK decompression. **Corrected:** an earlier draft said this codec also appears in `.TEX` mip payloads — it does not. `.TEX` is raw once the VPK layer is decoded; the only texel-decoder `&0xffffff7f` sites are `MungeTexture` and `VP_RenderSpriteQuad` `0x491000`, both operating on `VbmFace` lightmaps.

* **Decoder** — `MungeTexture` `0x4a05e0`:
  ```c
  while (p < mipEnd) {
      b = *p;
      if ((b & 0x80) == 0) { value = b;        count = 1; p += 1; }
      else                 { value = b & 0x7f; count = p[1]; p += 2; }
      for (i = 0; i < count; i++) *dst++ = value;
  }
  ```
* **Encoder** — `ParseVBMFile` `0x493f00` (lightmap path, halving each texel with `>>1` first): a run of ≥2 identical values emits `(value | 0x80)` then the count byte, capped at **`0xff`** (not `0xfe` — audit §5); a single value emits the literal byte.

This is the Quake-lineage `value|0x80` + count RLE, **not** the VPK sentinel RLE: different escape rule (high bit vs a chosen sentinel bucket), different count width (byte vs 5 bits), no header, no terminator. A reimplementation needs both codecs and must apply them at different layers. Confidence: **confirmed** (both directions read directly).

No third codec was found in the layer: `CCompressor_Decompress` is the only decompressor reachable from `RES_LoadResource`, and the census in `vpack-writer.md` §4.1 shows exactly `{TEX, SFD}` compressed.

---

## 7. Error paths

| condition | site | severity | message |
|---|---|---|---|
| Pack/directory does not exist | `RES_MountPack` | **non-fatal** (console + log) | `WARNING: Couldn't locate game "%s".` |
| Bad magic | `RES_MountPack` | **silent** — index is simply not read, no message | *(none)* |
| `versionMajor != 1` | — | **not checked by the game reader at all** | *(none)* |
| `maps\company.vbm` missing | `RES_Init` | fatal | `You must insert the Take No Prisoners CD to play.` |
| `avis\raven.avi` missing | `RES_Init` | modal, user may continue | `The movies were not found.…` |
| Resource name absent from every pack | `RES_FindResource` | retry as `DEFAULT.<ext>` | — |
| `DEFAULT.<ext>` itself absent | `RES_FindResource` | fatal | `RES_MAN: Unable to locate default resource '%s'.` |
| `idrec.resId != id` | `RES_GetData`/`RES_GetSize`/`RES_Lock`/… | fatal | `RES_MAN: Id List Desynchronized.` |
| `dirrec.dirIndex != idrec.dirIndex` | `RES_LoadResource` | fatal | `RES_MAN: Dir List Desynchronized.` |
| Staging `malloc` fails | `RES_LoadResource` | fatal | `Memory error decompressing!` |
| Decompressor rejects the stream (either pass) | `RES_LoadResource` | fatal | `RES_MAN: Error in compressed file '%s'.` |
| Loose-directory entry's file is gone | `RES_LoadResource` | fatal | `RES_MAN: Unable to open raw listed source '%s'.` |
| Truncated read via `DISK_Load` | `DISK_Load` | **fatal** | `DISK_Load:  Error reading %s` |
| Truncated read via `DISK_AllocLoad` | `DISK_AllocLoad` | **non-fatal**, returns `-1`, block freed | `DISK_AllocLoad:  Error reading %s` |
| `fopen` fails in `DISK_AllocLoad` | `DISK_AllocLoad` | silent, returns `-1` | *(none)* |
| `fopen` fails in `DISK_Load` | `DISK_Load` | fatal | `DISK_Load:  Unable to open %s` |
| `_fstat` fails | `DISK_Open` | fatal | `Error fstating %s` |
| Zone block lost its ZONEID | `RES_Lock`/`RES_Unlock`/`RES_LockGame`/`RES_LockLevel`/`RES_UnlockLevel` | fatal | `MM_CT at Res_man.c:%i` (lines `0x38d`, `0x3a0`, `0x3b9`, `0x3de`, `0x40c`) |
| Double level-lock | `RES_LockLevel` | **non-fatal** (log only, gated by `DAT_00517408`) | `Warning: Improper Level Lock '%s'.` |

`Sys_Error` (`0x47f190`) formats into a 200-byte buffer, flushes, shows `MessageBoxA(…, "Fatal Error...Shutting down", MB_OK|…)`, then `exit(1)`. `Sys_Log` (`0x47f210`) routes to `WriteConsoleA` / `OutputDebugStringA` / a log file per `DAT_0068ece0`.

**Latent defects worth flagging for Phase 3:** (a) the silent bad-magic path means a truncated or non-VPK file mounted as a pack produces no diagnostic and simply contributes no entries; (b) the fatal paths after `malloc` in `RES_LoadResource` leak the staging buffer (moot, since the process exits); (c) `RES_MountPack` never validates `packDirPos + packDirLen == filesize`, so a pack truncated mid-write (the crash scenario in `vpack-writer.md` §2) will `DISK_Read` garbage or short-read without a clear message.

---

## 8. Reconstruction constraints

**Must be reproduced bit-for-bit (observable / asset-visible):**

1. The on-disk reader rules: 48-byte header, `packDirLen/64` entries, no padding, branch on `compresstype` not `header.compression`, ignore `title` past the first NUL (`vpack-writer.md` §6, §8).
2. The sentinel-RLE decoder exactly as §6.1, including the `sentinel == 4` behaviour and the exact-`oSize` + `0x97` acceptance rule — the shipped 1184 compressed entries depend on it.
3. The texel run codec §6.2, applied at the `.TEX`/lightmap layer, independently of the VPK layer.
4. Name normalization: uppercase `A-Z` folding of the whole path, `\` separators, comparison over the full string. Names are stored and compared uppercased; a case-sensitive reader will miss every entry.
5. The `DEFAULT.<extension>` fallback and its fatal-on-missing-default behaviour, because shipped content relies on `default.sfd`/`default.tex`/`default.tbl`.
6. The two-pass decompress contract (size query then fill) — a streaming decoder that cannot report the size first must be given a different sizing path, but the *result* (uncompressed size known before allocation, block allocated in one piece) must hold, because `res_idrec.loadedSize` and every consumer assume a single contiguous buffer.
7. The scope/lock semantics: tag 1 (game) survives level change, tag 5 (level) is bulk-freed, tag 12 (cache) is purgable under pressure. Gameplay-visible: a texture locked as `Game` must not disappear on `map` change.

**May be replaced:**

* The paged 1024-record linear arrays and the linear `strcmp` scans — a real hash table is a pure win (the current lookup is O(n) over ~2192 entries and the insert is O(n) per file, so mounting is O(n²)). The only externally visible property to preserve is **last-mount-wins precedence** and the `dirIndex`-based desync checks (or an equivalent identity check).
* The 10-pack limit (raise it, but keep the mount order).
* The mixed I/O model (pack descriptors hold raw fds from `_open`, `DISK_*` uses stdio `FILE *`). A single portable handle type is fine.
* The CRT staging `malloc` for compressed blobs — a scratch arena is fine.
* The `res_idrec` 80-byte stride and the 76-byte directory stride — internal only.
* The console commands (`dir`, `res_idlist`, `res_idstat`, `res_fileinfo`, `res_locator`) — keep as debug tools, no behavioural requirement.
* `DISK_Load` and `RES_Shutdown` are dead in the retail build; a reimplementation need not keep them.

---

## 9. Confidence

| claim | confidence |
|---|---|
| Table layouts (§3.1–§3.4), mount flow (§4.1), insertion/precedence (§4.2–§4.3), lookup and load (§4.4–§4.5), error paths (§7) | **confirmed** — direct field-by-field reads |
| Both codecs (§6) | **confirmed** — reader + writer/source + shipped-data agreement |
| `DEFAULT.<ext>` per-extension fallback semantics | **confirmed** in code; **probable** in intent (matches shipped `default.*` files) |
| Loose-directory mount (`RES_MountDirectory`) details | **probable** — recursive scan and `RES_AddDirEntry` hand-off confirmed, per-field values inferred from the shared insert path |
| Mount precedence with real overlay packs | **probable** — mechanism confirmed, never exercised by retail data (archives are disjoint by type) |
| `RES_FindByPrefix`, `RES_DirSortCompare`, `RES_Shutdown` roles | **hypothesis** for the exact intent (names are `G`); their bodies are read, their callers are absent |

---

## 10. Open questions

1. **Why is `DISK_Load` unreferenced?** No code or data xref in the retail build, yet it is the only place the `DISK_Load:` strings appear, so it is compiled-in, not dead-stripped. A demo-build comparison (`~/tools/ws/tnp_demo_analysis`) would show whether it is used there. *Raises:* cross-build string-xref match per §2.1.3.
2. **Is `RES_Shutdown` ever reached?** Same question; it is the only zone-teardown of the resource tables.
3. **`RES_FindByPrefix` prefix value** — `DAT_0051772c`/`DAT_00517730` are written by the menu subsystem; the exact prefix (and therefore which asset family the menu enumerates) is unresolved. Owned by subsystem 12.
4. **Registry `PakDirs`** — read from **`HKLM`** (`0x80000002`, corrected by audit §P1.5 — an earlier draft said HKCU), `SOFTWARE\Microsoft\DirectPlay\Applications\Take No Prisoners`. Never set by the installer on this copy, so the multi-root search is untested with real data. *Would raise to confirmed:* a retail install that sets it.
5. **`DAT_00691ba8`** cleared by `RES_UnlockLevel` — purpose unknown (outside this layer).
6. **`res_idrec+0x3c` lockCount vs `+0x40` scope** — the interaction when a record is locked at Game scope and then Level scope (or vice versa) is only guarded by a non-fatal warning; whether the retail content ever hits `Warning: Improper Level Lock` is unobserved. *Would resolve:* a Wine trace of a level change.
7. **`RES_DirSortCompare`** — a comparator with no caller. Either a removed sort or a callback reached through a pointer Ghidra did not resolve. `retrokit entries`/`fixups` review needed.
8. **`engine-types.h` corrections pending** — `vpk_packdesc_t.file` → `int fd`; `res_idrec_t.pad3c[2]` → `lockCount`/`scope`; `vpk_indexrec_t.hashId` → `dirIndex`. These are type-library edits (foundation owner), not applied here.
