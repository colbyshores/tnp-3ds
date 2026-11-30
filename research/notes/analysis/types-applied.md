# Types Applied — Phase 2 (runtime structs → decompiler)

Date: 2026-11-30. Workspace `~/tools/ws/tnp_analysis`, Ghidra 12.1.4, `tnp.exe`.
Baseline snapshot: `~/tools/ws/tnp_snapshot_v1` (untouched). New snapshot: `~/tools/ws/tnp_snapshot_v2`.

This step takes the audited struct library (`research/notes/types/engine-types.h`,
16 structs) and applies the high-confidence structs to function **parameters and locals**
so Ghidra emits named field accesses instead of raw `*(int *)(p + 0xNN)` offsets.
Only changes that were verified to render as real field names (and not introduce a
confidently-wrong type) were kept.

## 0. Prerequisite fix — `vpk_packdesc_t`

The audited header had `vpk_packdesc_t` wrong. Corrected in
`research/notes/types/engine-types.h` to the on-disk layout proven in
`research/notes/verification/resource-zone-audit.md`:

```c
typedef struct { /* size 64 (0x40) */
    char path[56];   /* +0x00 pack path */
    int  isPack;     /* +0x38 */
    int  fd;         /* +0x3c open file handle */
} vpk_packdesc_t;
```

`ApplyEngineTypes.java` re-imported the header; DTM confirms `vpk_packdesc_t size=64`.

## Method

- `ApplyEngineTypes.java` — imports `engine-types.h` into the Ghidra DTM (structs only).
- `ApplyLocalTypes.java` — decompiles each target, finds the high symbol by name, and
  calls `HighFunctionDBUtil.updateDBVariable(...)` to set the struct pointer type. Ghidra
  then propagates the type to derived locals automatically.
- `retrokit reexport .` — full re-decompile + export (4104 functions, entries pass,
  prototype recovery, RTTI naming). Output `decomp/*` copied to v2.

`APPLY SUMMARY: applied=7 propagated=4 failed=0` (7 explicit anchors, 4 auto-derived).

## Applied (kept — verified field names, no bogus access)

| Function | Addr | Variable | Type | Evidence |
|---|---|---|---|---|
| `MungeTexture` | `004a05e0` | `param_1` | `rface_t *` | VBM face record; `+0x04` flags, `+0x3a/0x3c` w/h, `+0x54` lightmap, `+0x58` mipCache[], `+0x68` dimCount, `+0x74` mungePending — all match `rface_t` |
| `MM_Free` | `00440080` | `piVar1/piVar2/piVar4` | `zone_block_t *` | block header at `user-0x28`; `+0x04` size, `+0x08` tag, `+0x10/0x14` next/prev free-list |
| `MM_TagMallocCore` | `00440360` | `puVar4` (+`pzVar2/pzVar5/pcVar1`) | `zone_block_t *` | same header layout; `->tag`, `->size`, `->next` |
| `MM_Shrink` | `004404b0` | `puVar1/piVar2` (+`piVar3`) | `zone_block_t *` | split/next block, `->size`, `->next` |

Bonus (free propagation): typing `MungeTexture(param_1)` flowed `rface_t *` back to the
global `DAT_006b5ca8` (the proven "Faces"-array cursor, `(base-…)/0x88`), so its consumer
`FUN_00499780` now renders `DAT_006b5ca8->flags / ->textureId / ->mipCache[]` (6 field
accesses, was raw offsets).

### Before / after — `MungeTexture` (VBM texture path)

v1 (raw offsets):
```c
void MungeTexture(int param_1)
  *(uint *)(param_1 + 4)   = *(uint *)(param_1 + 4) & ~(0x10000000 << (...));
  DAT_006b5d4c = DAT_006afc00 * *(short *)(param_1 + 0x3a);
  _DAT_006b5d50 = DAT_006afc00 * *(short *)(param_1 + 0x3c);
  piVar1 = (int *)(param_1 + 0x58 + DAT_006afc38 * 4);
  puVar5 = *(ushort **)(param_1 + 0x54);
  if ((*(short *)(param_1 + 0x68) != 0) && ...)
```
v2 (named fields):
```c
void MungeTexture(rface_t *param_1)
  param_1->flags = param_1->flags & ~(0x10000000 << (...));
  DAT_006b5d4c  = DAT_006afc00 * param_1->width;
  _DAT_006b5d50 = DAT_006afc00 * param_1->height;
  if (param_1->mipCache[DAT_006afc38] == (void *)0x0) { ... }
  puVar4 = param_1->lightmap;
  if ((param_1->dimCount != 0) && ...)
```

### Before / after — `MM_Free` (zone allocator)

v1 (raw offsets):
```c
piVar1 = (int *)(param_1 + -0x28);
piVar2 = *(int **)(param_1 + -0x18);
if (piVar2[1] == 0) {
  piVar2[3] = iVar3;
  *(int **)(iVar3 + 0x10) = piVar2;
```
v2 (named fields):
```c
zone_block_t *pzVar1 = (zone_block_t *)(param_1 + -0x28);
zone_block_t *pzVar2 = *(zone_block_t **)(param_1 + -0x18);
if (pzVar2->tag == 0) {
  pzVar2->size = pzVar2->size + pzVar1->size;
  pzVar2->next = pvVar3;
  *(zone_block_t **)((int)pvVar3 + 0x10) = pzVar2;
```

## Rejected candidates (probed, not kept)

Main failure mode: the decompiler **merges a record-base pointer with a byte/stride cursor
into one high variable**, so typing the record corrupts the other role.

| Candidate | Addr | Why rejected |
|---|---|---|
| `ParseVBMFile` face/plane/texsys cursors | `004a0a??` | one high var reused across sections with different strides (texsys 7 dwords, zero-loop 1 dword, faces 0x22 dwords); typing corrupts the other loops |
| `VPK_LookupFile` dir-record base | `00470370` | same var is also the byte-wise strcpy cursor (`p+=4` / `p+=1`); typing breaks the copy loop |
| `RES_FindResource` rec cursors | `0046f??` | used as **byte** ptrs for inline strcmp + byte-wise field init (`p[0x44]=0xff`); `res_idrec_t*` breaks byte indexing |
| `RES_LoadResource` `param_1` | `0046fa80` | **overloaded**: record ptr in the mounted path, but its slot is reused as an **fd** via `FUN_00433550(local_50,&param_1)` then `_read/_close`. Typing makes the fd path confidently wrong → reverted to `char*` |
| `RES_AddDirEntry` `pbVar1` | `00471220` | defining assignment carries an explicit `(byte*)` cast the decompiler re-applies, so the override never renders as fields (ineffective) → reverted to `byte*` |
| `Grid_InsertFace` `param_1` | — | reads face bbox floats `+0x08..0x1c` that are unnamed (`unknown_08[6]`) in `rface_t`; typing yields `unknown_08[n]`, no real gain |
| Grid cell records (`BuildFaceCellGrid`/`Grid_InsertFace`/`Grid_BisectByZ`) | — | 20-byte per-cell records are not in the 16-struct set; no struct to apply |
| Renderer BSP cluster | `00482a70–00483ac0` | BSP nodes reached via inline `DAT_006b5d94 + idx*0x5c + off` on a **global**, not a clean local pointer (out of locals/params scope) |
| `MM_ChangeTag` | `0047f??` | no block-pointer local; all access is `param_1 + -0xNN` from the user ptr (`param_1` is user, not block) |
| `VP_FreeLevel` | `004702c0` | walks a 0x50-stride record array via a computed `int` address (`iVar3=(uVar1&0x3ff)*0x50+*piVar2`), not a typed pointer local |

## What still needs manual work

- **Multi-role cursor variables** (ParseVBMFile, VPK_LookupFile, RES_FindResource): need the
  decompiler to split the record-base from the byte cursor (storage split / manual rename +
  separate locals) before a struct type is safe. Not a one-line type set.
- **Grid cell record struct** (20-byte) and **face bbox float fields** (`rface_t` `+0x08..0x1c`)
  are not yet modeled — add to the struct library first, then apply.
- **Renderer BSP / global-array bases** (BSP nodes, Faces array): type the **global** symbol,
  not a local; needs global-symbol typing (out of scope for this locals/params pass).
- `RES_LoadResource` fd/record overload: split the variable before typing.

## Verification

- Functions whose decompilation changed: **5 semantic** (`MungeTexture`, `MM_Free`,
  `MM_TagMallocCore`, `MM_Shrink`, `FUN_00499780`) + **1 cosmetic** (`RES_AddDirEntry`
  local-variable renaming from the probe/revert; types restored, logic identical).
- `RES_LoadResource` reverted cleanly (no diff vs v1).
- No new bogus accesses or size mismatches: every kept change renders named fields that
  match the audited struct offsets.
- Exported C grew 5,931,712 → 5,932,723 bytes (field names).
- v2 md5-verified against workspace `decomp/*` (all 9 files match).
- **v1 untouched**: `md5sum -c` on the v1 baseline → all 9 files OK.

Snapshot: `~/tools/ws/tnp_snapshot_v2/decomp/` (9 files).
