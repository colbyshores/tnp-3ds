# Subsystem 2 — Zone allocator (`mm_*`)

**Phase 2 subsystem 2** (`docs/PROJECT-SPEC.md` §2.2 row 2).
**Target:** `research/bin/tnp_z_extract/tnp.exe` — SHA-256 `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b`, ImageBase `0x400000`.
**Workspace:** `~/tools/ws/tnp_analysis`, read via the read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/`. **No mutation performed.** Name proposals: `research/notes/names/zone.csv`.
**Date:** 2026-11-30. Confidence per §0.4.
**Knowledge base:** Obsidian MCP queried (`obsidian_search_notes`, live) for prior zone-allocator / `mm_` work — no project note exists; `analysis/foundation.md` and `types/engine-types.h` are the only in-repo prior art and neither covers the allocator internals. This document is the first pass on this subsystem.

---

## 0. Summary

The engine has **one** general-purpose allocator: a Quake-lineage **zone allocator** with named tags, a single main zone allocated once from the Win32 heap, nested sub-zones carved out of it, a **purgable** class (tag ≥ 10) that is destroyed on allocation pressure, and **tag-scoped bulk free** used for level changes. There is no second allocator and no `realloc`; the CRT `malloc` is used separately and only for transient staging buffers (see `resource-layer.md` §4.5).

Every allocation carries a 40-byte header with a `0x1d4a11` magic (`ZONEID`) both in the header and as a footer at `block + size - 4`, and every free/shrink/retag re-validates that magic. This is the engine's primary heap-corruption tripwire and it fires through `Sys_Error`, i.e. a fatal `MessageBoxA` + `exit(1)`.

Module provenance: the assert/log strings are `MM_CT at Res_man.c:%i` (from the resource layer's `MM_ChangeTag` call sites) and `MM_Malloc:` / `MM_Free:` / `MM_Shrink:` / `MM_DumpHeap:` / `MM_CheckHeap:` / `MM_TagMalloc:` / `MM_Reserve:` prefixes on the allocator's own messages. The allocator itself is a distinct translation unit from `res_man.c`; no `.c` filename string survives for it.

---

## 1. Function inventory (27)

| addr | name | size | callers | role / evidence |
|---|---|--:|--:|---|
| `0x43fdc0` | `MM_CreateMainZone` | 81 | 1 | First call in the boot sequence (`0x4812e0`). `MM_AllocZoneMemory` → `DAT_00528194`, `zone[0] = size`, stats zeroed. Fatal `Memory allocation failed\nTry to free hard drive space.` **G** |
| `0x47eb80` | `MM_AllocZoneMemory` | 262 | 1 | `GlobalMemoryStatus`; `size = max(dwAvailPhys, 0xb80000)`, raised to `dwTotalPhys/2`, capped at `0x1000000`; `-maxmem` override; `GlobalAlloc`; then probes `malloc(0x500000)` and frees the zone if the probe fails. **G** |
| `0x47ec90` | `MM_FreeZoneMemory` | 12 | 1 | thunk → `GlobalFree`. **G** |
| `0x43fe20` | `MM_FreeMainZone` | 15 | 1 | `GlobalFree(DAT_00528194)`; called from shutdown `0x481be0`. **G** |
| `0x43fe30` | `MM_Init` | 139 | 1 | Builds the sentinel + first free block, registers `mm_dump` / `mm_avail`, sets `DAT_005281a0 = 1`, returns the zone size (the boot function stores it in `DAT_00691480`). **V** |
| `0x43fd60` | `MM_InitZone` | 82 | 1 | Same sentinel/first-block construction on a parameterised region — used by `VP_InitSurfaceCache` on the `MM_Reserve` result. **G** |
| `0x440010` | `MM_Reserve` | 109 | 1 | Applied. Carves a region off the tail of the main zone: shrinks `zone[0]`, returns a region whose first dword = reserved size. Fatal `MM_Reserve: called after ClearMainZone!` if `DAT_005281a0`. **V** |
| `0x440220` | `MM_Malloc` | 167 | 50 | Applied. `MM_TagMallocCore(size, 1, NULL, tagname)`; resets the search head when the purge flag is set; fatal OOM report. **V** |
| `0x4402d0` | `MM_TagMalloc` | 143 | 6 | Applied. `MM_TagMallocCore(size, tag, &out, tagname)`; fatal OOM report. **V** |
| `0x440360` | `MM_TagMallocCore` | 321 | 4 | Applied. The only real allocator body — first-fit scan, purge, split. **V** |
| `0x440140` | `MM_MallocFromZone` | 100 | **0** | Swaps `DAT_00528194`, allocs tag 1, restores. Dead in retail. **V** |
| `0x4401b0` | `MM_TagMallocFromZone` | 108 | 1 | Zone-swap variant. Sole caller `MungeTexture` (surface cache, tag `0xd`, name `surfcache`). **V** |
| `0x440080` | `MM_Free` | 181 | 67 | Applied. ZONEID + double-free checks, owner-slot nulling, bidirectional coalescing, purge-flag set. **V** |
| `0x4404b0` | `MM_Shrink` | 184 | 2 | Applied. In-place resize with split + coalesce. **V** |
| `0x440b50` | `MM_ChangeTag` | 65 | 6 | Applied. Retag with ZONEID check and purgable-owner requirement. **V** |
| `0x440570` | `MM_FreeTag` | 76 | 1 | Frees every block with `tag ∈ [lo,hi]` in the current zone. Sole caller `RES_UnlockLevel(5,5)`. **G** |
| `0x4405c0` | `MM_FreeTagFromZone` | 94 | 1 | Zone-swap variant. Sole caller `VP_FreeSurfaceCache(zone,0xd,0xd)`. **G** |
| `0x43fec0` | `MM_Avail` | 223 | 7 | Full walk → free / purgable / largest-contig-freeable / largest-free-block stats; returns `free + purgable`. Its format string is reused verbatim by both OOM messages. **G** |
| `0x43ffa0` | `MM_AvailCmd` | 103 | 0 | Console command `mm_avail`. **V** |
| `0x440620` | `MM_DumpHeap` | 293 | 0 | Applied. Integrity walk (see §6). Dead in retail. **V** |
| `0x440760` | `MM_DumpCmd` | 460 | 2 | Console command `mm_dump`, optional depth limit from `argv`. **V** |
| `0x440750` | `MM_DumpAll` | 13 | 0 | thunk → `MM_DumpCmd(1, 0)`. Dead. **G** |
| `0x440930` | `MM_DumpToFile` | 295 | 0 | Dump variant writing to a stream handle. Dead. **G** |
| `0x440a60` | `MM_CheckHeap` | 204 | 1 | Applied. Holds the four integrity strings. **V** |
| `0x440b30` | `MM_CheckHeapFromZone` | 29 | 0 | Zone-swap wrapper. Dead. **G** |
| `0x4a0570` | `VP_InitSurfaceCache` | 80 | 1 | Applied. Cross-listed: `MM_Reserve` + `MM_InitZone`. **V** |
| `0x4a05c0` | `VP_FreeSurfaceCache` | 19 | 1 | Cross-listed: `MM_FreeTagFromZone(DAT_006920c8, 0xd, 0xd)`. **G** |

Four of the 27 (`MM_DumpHeap`, `MM_DumpAll`, `MM_DumpToFile`, `MM_CheckHeapFromZone`) plus `MM_MallocFromZone` have **zero callers** — the diagnostic surface is compiled in but not wired, which is consistent with a shipped retail build that dropped its debug hooks.

---

## 2. Zone layout

`DAT_00528194` is the current zone pointer. A zone is one contiguous block laid out as:

```
zone + 0x00  uint32   totalSize          (shrinks as MM_Reserve carves regions off the tail)
zone + 0x04  ┌──────────────── sentinel block header (40 B, spans +0x04..+0x2b) ────────────────┐
             │ size = 0 | tag = 1 | zoneid = 0 | prev = zone+0x30 | user = **zone + 0x00** │
zone + 0x2c  └──────────────────────────────────────────────────────────────┘
zone + 0x2c  block *searchHead          (first-fit cursor, initially zone+0x30)
zone + 0x30  block 0 header (40 B) ─┐
             ...                    ├─ allocation arena
             block N header         │
zone + totalSize - 4  uint32 footer ZONEID (0x1d4a11)
```

The sentinel at `zone+0x04` is a real block header with `tag = 1` and `size = 0`, so the scan treats it as an allocated non-purgable block and never frees it. Its `prev` points at the first real block, and that is what terminates a full lap of the scan (§4.2).

| global | role |
|---|---|
| `DAT_00528194` | current zone pointer (swapped by the `*FromZone` wrappers) |
| `DAT_0052818c` | saved zone pointer across a swap |
| `DAT_0052819c` | **purge-needed flag** — set by every `MM_Free`, consumed by `MM_Malloc` |
| `DAT_005281a0` | zone-initialised flag (`1` after `MM_Init`) |
| `DAT_00528190` | total bytes carved by `MM_Reserve` |
| `DAT_00528198` | number of `MM_Reserve` calls |
| `DAT_00691480` | main-zone size — written twice by the boot function, from `MM_CreateMainZone` then `MM_Init` |
| `DAT_006914d4` | surface-cache size, returned by `VP_InitSurfaceCache` |
| `DAT_006920c8` | surface-cache zone pointer |
| `DAT_006d9464` | `MM_Avail`: total free |
| `DAT_006d946c` | `MM_Avail`: total purgable |
| `DAT_006d9468` | `MM_Avail`: largest contiguous freeable run (free + purgable) |
| `DAT_006d9470` | `MM_Avail`: largest single free block |

---

## 3. Block header — 40 bytes (`0x28`), user pointer = `block + 0x28`

| off | size | field | evidence |
|--:|--:|---|---|
| `0x00` | 4 | `int size` — total block size **including** the 40-byte header and the 4-byte footer | `MM_Free` coalescing, `MM_TagMallocCore` split |
| `0x04` | 4 | `int tag` — `0` = free; `1` = permanent; `5` = level scope; `10+` = **purgable** | `MM_TagMallocCore` (`tag >= 10` purge test), `MM_Free` (`tag == 0` ⇒ double free) |
| `0x08` | 4 | `int zoneid` = `0x1d4a11` | checked in `MM_Free` (`user-0x20`), `MM_Shrink`, `MM_ChangeTag`, `MM_DumpHeap`, `MM_CheckHeap` |
| `0x0c` | 4 | `struct block *next` — **all** blocks, in address order (not a free list) | scan walks `next` through allocated blocks too |
| `0x10` | 4 | `struct block *prev` | `MM_Free` coalescing, `MM_TagMallocCore` purge restart |
| `0x14` | 4 | `void **userptr` — the owner's pointer slot; `2` when there is no owner | `MM_Free` nulls `*userptr` when the value is `> 0x100`; `MM_ChangeTag` requires `>= 0x100` for purgable |
| `0x18` | 16 | `char tagname[16]` — `strncpy(..., 0xf)`, so **names longer than 15 chars are silently truncated** | `MM_TagMallocCore` zeroes `[6..9]` then `strncpy(puVar5+6, tagname, 0xf)` |
| — | — | *user data begins at `+0x28`* | |
| `size-4` | 4 | `uint32` footer = `0x1d4a11` | written in `MM_Init`, `MM_TagMallocCore`, `MM_Shrink`; checked by `MM_DumpHeap`/`MM_CheckHeap` as *"block overwrote sentinal"* |

Markers written into `tagname[0]` by the allocator itself: `'@'` (`0x40`) = freed block, `'*'` (`0x2a`) = freshly split remainder, `'$'` (`0x24`) = split remainder that then coalesced with a free neighbour.

---

## 4. Allocation

### 4.1 Size formula

```
need = (size + 0x33) & ~7
```

`0x33` = 51 = 40-byte header + 4-byte footer + 7 alignment slack, so `need` = header + user size + footer rounded up to 8. **All blocks are 8-byte aligned and always carry a footer**, even a minimum block (`need` for `size = 0` is `0x38` = 56 bytes).

### 4.2 First-fit scan with a moving cursor (`MM_TagMallocCore`)

```c
if (tag == 0) Sys_Error("MM_TagMalloc: tag 0 invalid");
p    = *(zone + 0x2c);              // searchHead
end  = p->prev;                     // wrap point (the sentinel, if head is block 0)
need = (size + 0x33) & ~7;
last = p;                           // last allocated block seen
for (;;) {
    if (p == end) return NULL;      // full lap, nothing found
    if (p->tag == 0)        p = p->next;                       // free: skip
    else if (p->tag < 10)   { last = p; p = p->next; }         // permanent: skip
    else {                                              // purgable: DESTROY IT
        restart = last->prev;
        MM_Free(p + 0x28);
        p = last = *(restart + 0xc);
        if (need <= last->size) break;
    }
    if (last->tag != 0 || last->size >= need) break;
}
```

The purge is **not** "fail, purge, retry". Purgable blocks are destroyed *inline, during the scan*, and the scan stops at the first block that is big enough *after* purging whatever stood in the way. Consequences that a reimplementation must preserve:

* A purge only destroys blocks the scan walked **past** — content behind the cursor is untouched, so purging is partial and order-dependent.
* A successful allocation **advances the cursor**: `*(zone + 0x2c) = block->next`.
* Purging is therefore **silent and destructive**: a caller holding a purgable block without a registered owner slot loses its pointer with no diagnostic. That is exactly why `MM_ChangeTag` and `MM_TagMallocCore` make an owner slot mandatory for `tag >= 10` (`MM_Malloc: purgable block w/o user`).

### 4.3 Split

```c
if (block->size - need > 0x40) {
    tail = block + need;
    tail->size = block->size - need;  tail->tag = 0;  tail->userptr = 0;
    tail->zoneid = 0x1d4a11;  tail->tagname[0] = '*';  tail->tagname[1] = 0;
    link tail between block and block->next;
    block->size = need;
}
```

Remainder must be **strictly greater than 64 bytes** to split; otherwise the slack is wasted as internal fragmentation. `MM_Shrink` uses `> 0x3f` (63) for the same decision — a real one-byte asymmetry between the two paths, not a decompiler artifact.

### 4.4 Owner slot

```c
if (out == NULL) { if (tag >= 10) Sys_Error("MM_Malloc: purgable block w/o user"); block->userptr = 2; }
else { block->userptr = out; *out = block + 0x28; }
block->tag = tag;  *(zone + 0x2c) = block->next;  block->zoneid = 0x1d4a11;
zero tagname[0..15]; strncpy(tagname, name, 15);
*(block + block->size - 4) = 0x1d4a11;          // footer
return block + 0x28;
```

`userptr = 2` is a deliberate non-pointer sentinel: `MM_Free` only dereferences it when the stored value is `> 0x100`, so an unowned block is safely skipped.

### 4.5 Out of memory

Both public wrappers call `MM_Avail` and then `Sys_Error` with a full zone report:

```
 %8d Free
+%8d Purgable
 ========
%.1fM Avail out of %.1fM

 %8d Largest contig freeable
 %8d Largest Free block

MM_Malloc: %i FREE - failed on %u bytes [%s]
```

(`MM_TagMalloc:` variant prints the tag name in the last `[%s]`.) The scale factor is `9.536743e-07` = 1/1048576, i.e. bytes → MiB. **OOM is fatal**; there is no graceful failure path anywhere in the engine.

---

## 5. Free, coalescing, and the purge flag

```c
void MM_Free(void *user) {
    b = user - 0x28;
    if (*(int*)(user - 0x20) != 0x1d4a11) Sys_Error("MM_Free: freed a pointer without ZONEID");
    if (*(int*)(user - 0x24) == 0)        Sys_Error("MM_Free: freed a freed pointer");
    if (*(void***)(user - 0x14) > (void*)0x100) *owner = 0;   // null the owner's slot
    *owner_slot_field = 0;  b->tag = 0;  b->tagname[0] = '@';
    if (b->prev->tag == 0) {                       // merge backwards
        b->prev->size += b->size;  b->prev->next = b->next;  b->next->prev = b->prev;
        b = b->prev;
        if (searchHead == old_b) searchHead = b->prev;
    }
    if (b->next->tag == 0) {                       // merge forwards
        b->size += b->next->size;  b->next = b->next->next;  b->next->prev = b;
        if (searchHead == old_next) searchHead = b;
    }
    DAT_0052819c = 1;                              // purge-needed / rescan flag
}
```

Two behaviours worth calling out:

1. **Coalescing is unconditional and bidirectional**, so the chain never holds two adjacent free blocks — which is precisely the invariant `MM_DumpHeap`/`MM_CheckHeap` assert.
2. **`DAT_0052819c` is set by every free** and consumed only by `MM_Malloc` (not `MM_TagMalloc`), which resets the search head back to `zone+0x30`. Net effect: *any* free causes the next `MM_Malloc` to restart its first-fit scan from the beginning of the zone, which is how fragmentation is gradually reclaimed. `MM_TagMalloc` callers do **not** get this reset — an asymmetry with real fragmentation consequences that a reimplementation should either reproduce exactly or fix deliberately.

`MM_Shrink(user, newSize)` re-checks ZONEID and the not-free condition, treats `newSize > oldSize` as a **non-fatal** `Sys_Log` warning and returns unchanged, and otherwise splits off the tail (threshold `> 0x3f`), sets the search head to the new tail, coalesces the tail forward if that neighbour is free (marking it `'$'`), and rewrites the footer.

`MM_ChangeTag(user, newTag)` checks ZONEID, then refuses `newTag >= 10` when `userptr < 0x100` (`MM_ChangeTag: an owner is required for purgable blocks`), then writes the tag. This is the mechanism by which the resource layer moves a block between the permanent / level / purgable classes — see `resource-layer.md` §3.5 and §4.7.

`MM_FreeTag(lo, hi)` takes **2** arguments and always operates on the main zone; only `MM_FreeTagFromZone(zone, lo, hi)` takes a zone. Both walk from `zone+0x10` and free every block whose tag falls in the inclusive range. Only two uses exist, both scope-based: `RES_UnlockLevel → MM_FreeTag(5,5)` and `VP_FreeSurfaceCache → MM_FreeTagFromZone(surfcache, 0xd, 0xd)`.

---

## 6. Integrity checking

`MM_DumpHeap` (`0x440620`) and `MM_CheckHeap` (`0x440a60`) implement the same four assertions over the block chain:

| assertion | message |
|---|---|
| `block + block->size == block->next` | `MM_CheckHeap: block+size does not touch the next block` |
| `block->next->prev == block` | `MM_CheckHeap: next block doesn't have proper back link` |
| no two adjacent free blocks | `MM_CheckHeap: two consecutive free blocks` |
| footer at `block + size - 4` == `0x1d4a11` | `MM_DumpHeap: block overwrote sentinal` / `block overwrote sentinal.  Block: %s` |

`MM_DumpCmd` (`mm_dump`) prints `block:%p size:%7i tag:%3i name:%s` per block with an optional depth limit; `MM_AvailCmd` (`mm_avail`) prints the four `DAT_006d94*` statistics. Both are registered by `MM_Init`, so the shipped game does have a live heap inspector — useful for a Wine-based validation harness in Phase 3.

**Original defect worth noting:** the reserve report prints the reserve location as `zone + DAT_00528190 * 0xc`, which is arithmetically meaningless (the real location is `zone + zone[0]` after shrinking). Cosmetic only.

---

## 7. Memory configuration

| region | size | source |
|---|---|---|
| main zone | `max(dwAvailPhys, 0xb80000)`, raised to `dwTotalPhys/2`, capped at `0x1000000` (16 MiB); `-maxmem <n>` command-line override | `MM_AllocZoneMemory` via `GlobalAlloc`; a further `malloc(0x500000)` probe is made and the zone is released if the probe fails, so the game refuses to start rather than run without CRT headroom |
| surface cache | `0x80000` (512 KiB), plus `0x180000` when `MM_Avail() > 0x200000` → **512 KiB or 2 MiB** | `VP_InitSurfaceCache`: `MM_Reserve` then `MM_InitZone` on the carved region |
| resource blobs | per-entry uncompressed size | tag `0xc` in the main zone |
| map / geometry / script data | per-entry | tag `5` in the main zone |
| CRT staging buffers | compressed pack blobs, etc. | CRT `malloc`, **not** the zone |

**Ordering constraint:** `MM_Reserve` must run **before** `MM_Init` — `MM_Reserve` is fatal (`MM_Reserve: called after ClearMainZone!`) once `DAT_005281a0` is set. The boot function `0x4812e0` confirms the order directly:

```c
_DAT_006bc644 = FUN_0043e090("-msg");
FUN_0043e230();
_DAT_00691480 = MM_CreateMainZone();      // GlobalAlloc the main zone
_DAT_006914d4 = VP_InitSurfaceCache();    // MM_Reserve + MM_InitZone  (must precede MM_Init)
_DAT_00691480 = MM_Init();                // sentinel + free block + mm_dump/mm_avail
CON_Init();
...
CON_Printf("%.1f MB free memory\n",  DAT_00691480 / 1048576.0);
CON_Printf("%.1f MB surface cache\n", DAT_006914d4 / 1048576.0);
```

### Tag census

Numeric tags in use:

| tag | class | sites | set by |
|--:|---|--:|---|
| `0` | free | — | `MM_Free`, split |
| `1` | permanent / game scope | all `MM_Malloc` calls (implicit) | `MM_Malloc`, `RES_LockGame` |
| `5` | level scope — bulk-freed on level change | 30 `MM_TagMalloc` sites + 2 `MM_ChangeTag` | `ParseVBMFile`, `BuildFaceCellGrid`, `InitializePolyobjData`, `PC_Interpret`, `FUN_00454d00` (PC save) |
| `0xc` (12) | purgable resource cache | 3 + 3 `MM_ChangeTag` | `RES_LoadResource`, `RES_Unlock`, `RES_UnlockLevel` |
| `0xd` (13) | purgable surface cache | 1 | `MungeTexture` in the reserved zone |

**108 distinct literal tag names** are passed to the allocator, plus 3 dynamic sites: `DISK_AllocLoad` (tag = the requested filename), `RES_LoadResource` (tag = the resource name), and `FUN_0042fc70` (tag = `"varstring"` or a caller-supplied name). Because `tagname` is 16 bytes and filled with `strncpy(..., 0xf)`, **seven tags are silently truncated** and two collide:

| literal | length | stored as |
|---|--:|---|
| `ph actorpoolface` | 16 | `ph actorpoolfac` |
| `ph actorpoolface vlist` | 22 | `ph actorpoolfac` ← **collides with the row above** |
| `vp_FaceGridHasCeiling` | 21 | `vp_FaceGridHasC` |
| `vp_FaceCellCounts` | 17 | `vp_FaceCellCoun` |
| `vid_ScreenOffset` | 16 | `vid_ScreenOffse` |
| `vp_ZBufferOffset` | 16 | `vp_ZBufferOffse` |
| `vbm_dimStaticMap` | 16 | `vbm_dimStaticMa` |

So `mm_dump` cannot distinguish the two `ph actorpoolface*` pools — a real limitation for any validation harness that diffs heap dumps.

Full tag table (tag / stored length / API / allocating function), generated from the decompilation:

| tag | len | API | caller |
|---|--:|---|---|
| `BSPnodes` | 8 | `MM_TagMalloc` | ParseVBMFile |
| `CLACTORS` | 8 | `MM_Malloc` | FUN_00416fa0 |
| `CLEXTRA` | 7 | `MM_Malloc` | FUN_00416fa0 |
| `CLSTATBAR` | 9 | `MM_Malloc` | FUN_00416fa0 |
| `COMBUFFER` | 9 | `MM_Malloc` | FUN_0042b5a0, FUN_0042b680 |
| `Faces` | 5 | `MM_TagMalloc` | ParseVBMFile |
| `Liquid` | 6 | `MM_Malloc` | FUN_00483c10 |
| `PC_Globals` | 10 | `MM_Malloc` | PC_LoadObject |
| `PC_Nats` | 7 | `MM_Malloc` | PC_LoadObject |
| `PC_PrimCmds` | 11 | `MM_Malloc` | FUN_00450e20, FUN_00459980 |
| `PC_Prims` | 8 | `MM_Malloc` | PC_LoadObject |
| `PC_Routines` | 11 | `MM_Malloc` | PC_LoadObject |
| `PC_Services` | 11 | `MM_Malloc` | PC_LoadObject |
| `PC_Strings` | 10 | `MM_Malloc` | PC_LoadObject |
| `PCsav` | 5 | `MM_TagMalloc` | FUN_00454d00, PC_Interpret |
| `Planes` | 6 | `MM_TagMalloc` | ParseVBMFile |
| `SpanCount` | 9 | `MM_Malloc` | FUN_00498fd0 |
| `SpanList` | 8 | `MM_Malloc` | FUN_00484640 |
| `TextureSystems` | 14 | `MM_TagMalloc` | ParseVBMFile |
| `TrigTbl` | 7 | `MM_Malloc` | FUN_0043e530 |
| `Vertices` | 8 | `MM_TagMalloc` | ParseVBMFile |
| `a_actorgrid` | 11 | `MM_Malloc` | FUN_00401000 |
| `a_actors` | 8 | `MM_Malloc` | FUN_00401000 |
| `a_polygrid` | 10 | `MM_Malloc` | FUN_00401000 |
| `alias` | 5 | `MM_Malloc` | FUN_0042d8c0 |
| `aliasname` | 9 | `MM_Malloc` | FUN_0042d8c0 |
| `animHdr` | 7 | `MM_Malloc` | FUN_004754d0 |
| `bind` | 4 | `MM_Malloc` | FUN_0043b0d0 |
| `binddef` | 7 | `MM_Malloc` | FUN_0043b0d0 |
| `buildsurface` | 12 | `MM_TagMalloc` | ParseVBMFile |
| `clampflags` | 10 | `MM_Malloc` | InitClampTextures |
| `clampresids` | 11 | `MM_Malloc` | InitClampTextures |
| `concmds` | 7 | `MM_Malloc` | CON_Init, FUN_0042f810 |
| `conoutput` | 9 | `MM_Malloc` | CON_Init |
| `directory array` | 15 | `MM_Malloc` | FUN_00470c00, FUN_00471220 |
| `directory list` | 14 | `MM_Malloc` | FUN_00470c00, FUN_00471220 |
| `dplconnection` | 13 | `MM_Malloc` | FUN_00447120 |
| `dr_textbuf` | 10 | `MM_Malloc` | FUN_0041f830 |
| `drawspanend` | 11 | `MM_Malloc` | FUN_00498fd0 |
| `drawspansegs` | 12 | `MM_Malloc` | FUN_00498fd0 |
| `dynvar` | 6 | `MM_Malloc` | FUN_0042d5a0 |
| `fixedstack` | 10 | `MM_Malloc` | FUN_004631f0 |
| `framecmd` | 8 | `MM_Malloc` | CON_StuffCmd, FUN_0042e570 |
| `gammatable` | 10 | `MM_Malloc` | FUN_00481c80 |
| `joybind` | 7 | `MM_Malloc` | FUN_0047e900 |
| `joypovbind` | 10 | `MM_Malloc` | FUN_0047ea50 |
| `kvpairs` | 7 | `MM_TagMalloc` | ParseVBMFile |
| `liquidamps` | 10 | `MM_Malloc` | FUN_00483c10 |
| `liquidframes` | 12 | `MM_Malloc` | FUN_00483c10 |
| `liquidresids` | 12 | `MM_Malloc` | FUN_00483c10 |
| `liquidscrollu` | 13 | `MM_Malloc` | FUN_00483c10 |
| `liquidscrollv` | 13 | `MM_Malloc` | FUN_00483c10 |
| `liquidspeeds` | 12 | `MM_Malloc` | FUN_00483c10 |
| `liquidtex` | 9 | `MM_Malloc` | FUN_00483c10 |
| `liquidtexinfo` | 13 | `MM_Malloc` | FUN_00483c10 |
| `midi` | 4 | `MM_Malloc` | FUN_004174b0 |
| `midistream` | 10 | `MM_Malloc` | MID_LoadMDS |
| `mousebind` | 9 | `MM_Malloc` | FUN_0047e7b0 |
| `new game` | 8 | `MM_Malloc` | FUN_00470ef0 |
| `notebuffer` | 10 | `MM_Malloc` | FUN_0041c1e0 |
| `pack index` | 10 | `MM_Malloc` | FUN_00470ef0 |
| `palette` | 7 | `MM_Malloc` | FUN_00481c80 |
| `particle` | 8 | `MM_Malloc` | FUN_00487450 |
| `pc_cstk` | 7 | `MM_Malloc` | FUN_00450e20 |
| `pc_estk` | 7 | `MM_Malloc` | FUN_00450e20 |
| `ph actorpoolface` | 16 | `MM_Malloc` | FUN_00463b50 |
| `ph actorpoolface vlist` | 22 | `MM_Malloc` | FUN_00463b50 |
| `polyData` | 8 | `MM_TagMalloc` | InitializePolyobjData |
| `ptclethink` | 10 | `MM_Malloc` | FUN_00487450 |
| `qmessage` | 8 | `MM_Malloc` | FUN_00448e40, FUN_0044a820 |
| `resource array` | 14 | `MM_Malloc` | FUN_00470c00, RES_FindResource |
| `resource list` | 13 | `MM_Malloc` | FUN_00470c00, RES_FindResource |
| `screenshot` | 10 | `MM_Malloc` | FUN_0043e280 |
| `sfdHdr` | 6 | `MM_Malloc` | FUN_004754d0 |
| `sfdPrecache` | 11 | `MM_Malloc` | FUN_004754d0 |
| `soundHdr` | 8 | `MM_Malloc` | FUN_004754d0 |
| `string` | 6 | `MM_Malloc` | FUN_00480300, FUN_00480890 |
| `surfcache` | 9 | `MM_TagMallocFromZone` | MungeTexture |
| `talkbuffer` | 10 | `MM_Malloc` | FUN_0041c1e0 |
| `textures` | 8 | `MM_TagMalloc` | ParseVBMFile |
| `timeoutmes` | 10 | `MM_Malloc` | FUN_00449190 |
| `traceactors` | 11 | `MM_Malloc` | FUN_0047bee0, FUN_0047c030 |
| `tracestats` | 10 | `MM_Malloc` | FUN_0047bee0, FUN_0047c030 |
| `unnatural` | 9 | `MM_Malloc` | FUN_00459a60 |
| `unsentactors` | 12 | `MM_Malloc` | FUN_0047bee0, FUN_0047c030 |
| `varname` | 7 | `MM_Malloc` | FUN_0042d5a0 |
| `varstring` | 9 | `MM_Malloc` | FUN_0042d5a0, FUN_0042e570, FUN_0042f9e0, FUN_0042fc70, PC_Interpret |
| `vbm_dim` | 7 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_dimMapFaces` | 15 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_dimStaticMap` | 16 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_dimcolors` | 13 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_dimmers` | 11 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_expverts` | 12 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_kvLists` | 11 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_polyobjs` | 12 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_staticMap` | 13 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_triangles` | 13 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_vertColors` | 14 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_vertList` | 12 | `MM_TagMalloc` | ParseVBMFile |
| `vbm_wactors` | 11 | `MM_TagMalloc` | ParseVBMFile |
| `vbmstuff` | 8 | `MM_TagMalloc` | ParseVBMFile |
| `vid_ScreenOffset` | 16 | `MM_Malloc` | FUN_0047e660 |
| `vp_FaceCell` | 11 | `MM_TagMalloc` | BuildFaceCellGrid |
| `vp_FaceCellCounts` | 17 | `MM_TagMalloc` | BuildFaceCellGrid |
| `vp_FaceCellGrid` | 15 | `MM_TagMalloc` | BuildFaceCellGrid |
| `vp_FaceGridHasCeiling` | 21 | `MM_TagMalloc` | BuildFaceCellGrid |
| `vp_RenderOffset` | 15 | `MM_Malloc` | FUN_00484640 |
| `vp_ZBufferOffset` | 16 | `MM_Malloc` | FUN_00484640 |

---

## 8. Error paths

| condition | site | severity | message |
|---|---|---|---|
| Zone `GlobalAlloc` fails | `MM_CreateMainZone` | fatal | `Memory allocation failed` + `Try to free hard drive space.` |
| `malloc(0x500000)` probe fails | `MM_AllocZoneMemory` | refuses to start | *(zone released, no formatted message)* |
| `MM_Reserve` after `MM_Init` | `MM_Reserve` | fatal | `MM_Reserve: called after ClearMainZone!` |
| `tag == 0` requested | `MM_TagMallocCore` | fatal | `MM_TagMalloc: tag 0 invalid` |
| Purgable tag with no owner slot | `MM_TagMallocCore` | fatal | `MM_Malloc: purgable block w/o user` |
| `MM_ChangeTag` to purgable with no owner | `MM_ChangeTag` | fatal | `MM_ChangeTag: an owner is required for purgable blocks` |
| Allocation fails after purging | `MM_Malloc` / `MM_TagMalloc` | fatal | `MM_Malloc: %i FREE - failed on %u bytes [%s]` (full zone report) |
| Free a pointer with no ZONEID | `MM_Free` | fatal | `MM_Free: freed a pointer without ZONEID` |
| Double free | `MM_Free` | fatal | `MM_Free: freed a freed pointer` |
| Shrink a pointer with no ZONEID | `MM_Shrink` | fatal | `MM_Shrink: shrank a pointer without ZONEID` |
| Shrink a freed pointer | `MM_Shrink` | fatal | `MM_Shrink: shrank a freed pointer` |
| `MM_Shrink` with `newSize > oldSize` | `MM_Shrink` | **non-fatal**, returns unchanged | `MM_Shrink: newsize > oldsize` |
| Retag a pointer with no ZONEID | `MM_ChangeTag` | fatal | `MM_ChangeTag: got a pointer without ZONEID` |
| Heap walk: broken back link | `MM_CheckHeap` | fatal | `MM_CheckHeap: next block doesn't have proper back link` |
| Heap walk: adjacent free blocks | `MM_CheckHeap` | fatal | `MM_CheckHeap: two consecutive free blocks` |
| Heap walk: footer overwritten | `MM_CheckHeap` / `MM_DumpHeap` | fatal | `block overwrote sentinal.  Block: %s` |
| Heap walk: `block+size` ≠ next | `MM_CheckHeap` | fatal | `MM_CheckHeap: block+size does not touch the next block` |

Note the consistent misspelling **`sentinal`** in the original strings — preserve it verbatim in any reimplementation that wants string-level fidelity.

---

## 9. Reconstruction constraints

**Must be reproduced (behaviourally observable):**

1. **Tag classes and their lifecycle**: `1` permanent, `5` level-scoped (bulk-freed by `RES_UnlockLevel`), `≥10` purgable. Gameplay-visible: a level change must release map geometry, script data and the surface cache while game-scope resources survive.
2. **Purgable blocks must be destroyed under allocation pressure**, and must register an owner slot so the owner's pointer is nulled. Any reimplementation that keeps purgable blocks alive changes peak memory and will OOM where the original did not.
3. **The purge is partial and cursor-relative**, not a global sweep. Reproduce the cursor semantics or document the deviation.
4. **Owner-slot nulling on free** — the resource layer depends on `res_idrec.dataPtr` becoming `0` when its block is purged, because `RES_GetData` treats `0` as "load on demand". Without nulling, a purge becomes a use-after-free.
5. **8-byte alignment** of user pointers (several subsystems assume natural alignment of structs they place in the zone).
6. **OOM is fatal** with a zone report; there is no in-engine recovery.
7. **`MM_Reserve` before `MM_Init`**, and the surface-cache size rule (512 KiB / 2 MiB by available memory).
8. **Zone size heuristic** (`max(availPhys, 12 MiB)`, `totalPhys/2`, 16 MiB cap, `-maxmem`) — observable on low-memory machines and via the `-maxmem` switch.

**May be replaced:**

* The 40-byte header and the `0x1d4a11` magic — internal, though keeping them makes `mm_dump` output comparable against the original during validation. The 16-byte truncating `tagname` is worth widening (7 tags are currently truncated and 2 collide).
* The doubly-linked address-ordered chain and O(n) first-fit — a segregated free list or a real best-fit is a pure win as long as the *purge and scope* semantics are preserved.
* The `DAT_0052819c` "rescan from start on next `MM_Malloc`" heuristic (and its absence for `MM_TagMalloc`) — fixable, but fix it deliberately and note it.
* The split thresholds (`0x40` / `0x3f`) and the one-byte asymmetry between them.
* The `*FromZone` zone-swap wrappers — a zone handle parameter would be cleaner; `MM_MallocFromZone`, `MM_CheckHeapFromZone` and `MM_DumpAll` are dead code and need not be kept.
* The diagnostic surface (`mm_dump`, `mm_avail`) — keep, they are the cheapest validation tool available.

---

## 10. Confidence

| claim | confidence |
|---|---|
| Block header layout, size formula, split rule, coalescing, ZONEID header+footer, owner-slot nulling (§3–§5) | **confirmed** — direct reads of `MM_Free`, `MM_TagMallocCore`, `MM_Shrink`, `MM_ChangeTag`, `MM_Init` |
| Purge-on-scan semantics and cursor behaviour (§4.2) | **confirmed** in code |
| Zone header / sentinel layout (§2) | **confirmed** from `MM_Init` writes + scan termination test |
| Tag census and truncation table (§7) | **confirmed** — mechanical extraction from the decompilation (108 literals + 3 dynamic sites) |
| Integrity assertions (§6) | **confirmed** — strings + walk logic |
| `MM_AllocZoneMemory` sizing heuristic and the `malloc(0x500000)` probe | **probable** — logic read directly; the *intent* of the probe is inferred |
| Boot ordering `CreateMainZone → VP_InitSurfaceCache → MM_Init` | **confirmed** — read directly from the boot function `0x4812e0` (§7) |
| `MM_InitZone` being a parameterised duplicate of `MM_Init` | **probable** — 82-byte body writes the same sentinel/ZONEID pattern on a parameter |
| Roles of the dead diagnostics (`MM_DumpToFile`, `MM_DumpAll`, `MM_CheckHeapFromZone`, `MM_DumpHeap`) | **hypothesis** for intent; bodies are read, callers are absent |

---

## 11. Open questions

1. **Is there a second zone in play anywhere besides the surface cache?** Only `VP_InitSurfaceCache` calls `MM_Reserve`, and `MM_MallocFromZone` is dead — but `MM_TagMallocFromZone`'s existence implies the pattern was general. A demo-build comparison would settle it.
2. **`DAT_00528190` / `DAT_00528198`** are only touched by `MM_Reserve`, so the "reserve" report is really a reserve census, not an allocation census. The `* 0xc` location expression in that report is wrong — worth confirming against a live `mm_dump` before assuming the printed value is meaningless in all builds.
3. **Why does `MM_TagMalloc` not honour the purge/rescan flag while `MM_Malloc` does?** Possibly a late edit. Observable only by heap-dump diffing across a long session. *Would resolve:* Wine harness driving `mm_dump` before/after a level change.
4. **`MM_Shrink`'s `'$'` marker is only written on the coalescing branch** — the non-coalescing split tail keeps whatever `tagname` bytes it inherited. Whether any consumer distinguishes `'$'` is unknown; no string comparison against `'$'` was found.
5. **`MM_Avail`'s "largest contiguous freeable" run logic** mixes free and purgable runs (`bVar3` state machine). The four `DAT_006d94*` outputs are confirmed, but the exact run-accounting is the least-transparent part of this subsystem and deserves a second pass before it is reimplemented.
6. **`MM_DumpHeap` vs `MM_CheckHeap` duplication** — two near-identical integrity walks, one dead. Which one the developers actually used is unknown.
7. **`engine-types.h` has no zone types at all.** `mmblock_t` / `mmzone_t` should be added from §2–§3 (foundation owner), along with the `vpk_packdesc_t` / `res_idrec_t` corrections listed in `resource-layer.md` §10.
