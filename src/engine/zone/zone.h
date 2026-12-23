/*
 * zone.h — Take No Prisoners (Vampire engine) zone allocator, subsystem 2.
 *
 * Phase 3 port of the engine's `MM_*` zone allocator. Evidence (all Phase 2,
 * read-only):
 *   research/notes/analysis/zone-allocator.md   (behaviour, §2 layout, §3 header,
 *                                                §4 allocation, §5 free/coalesce,
 *                                                §6 integrity, §8 error paths)
 *   research/notes/types/zone.md                (ZoneDescriptor / MemBlock field
 *                                                tables with per-field evidence)
 *   docs/PHASE2-FINDINGS.md §5 "Zone allocator" row
 * Anchors in `tnp.exe` (sha256 1b67aba5…af92b, ImageBase 0x400000):
 *   MM_CreateMainZone 0x43fdc0, MM_Init 0x43fe30, MM_InitZone 0x43fd60,
 *   MM_Reserve 0x440010, MM_Free 0x440080, MM_Malloc 0x440220,
 *   MM_TagMalloc 0x4402d0, MM_TagMallocCore 0x440360, MM_Shrink 0x4404b0,
 *   MM_FreeTag 0x440570, MM_FreeTagFromZone 0x4405c0, MM_Avail 0x43fec0,
 *   MM_DumpHeap 0x440620, MM_CheckHeap 0x440a60, MM_ChangeTag 0x440b50.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled bodies are specification only — this file and zone.c restate the
 * pinned behaviour and copy nothing from the binary. The zone-allocation *shape*
 * (arena + doubly-linked address-ordered block chain + tag-scoped bulk free) is
 * Quake-lineage and the naming convention follows the GPL v2 Raven lineage tree
 * (research/sources/hexen2/H2W/Client/zone.{c,h}); the `Zone_` prefix is this
 * port's, chosen so it cannot collide with the `MM_*` stub already declared in
 * src/engine/engine_subsystems.h.
 *
 * Platform surface: PAL only. Backing storage comes from PAL_Mem_Alloc /
 * PAL_Mem_Free (src/pal/pal.h "Memory"), fatal reporting from PAL_FatalError and
 * PAL_Log. zone.c includes no libc header except <stddef.h>/<stdint.h>/
 * <stdarg.h> (freestanding, no link-time symbols), so the engine-object PAL
 * boundary check (`make -C src/engine boundary`) still passes with zone.o added.
 *
 * Portable C11.
 */
#ifndef TNP_ZONE_H
#define TNP_ZONE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned constants                                                    */
/* ------------------------------------------------------------------ */

/*
 * ZONEID magic. Proving functions: MM_Free 0x440080 (`*(int*)(user-0x20) !=
 * 0x1d4a11` -> "MM_Free: freed a pointer without ZONEID"), MM_Shrink 0x4404b0,
 * MM_ChangeTag 0x440b50, MM_DumpHeap 0x440620 (footer check), and
 * FUN_0046ff70's `*(int*)(data-0x20) == 0x1d4a11` (independent confirmation,
 * research/notes/types/backing-audit.md:64).
 */
#define ZONE_ID 0x1d4a11u

/*
 * Tag classes. Proving functions: MM_TagMallocCore 0x440360 (`tag >= 10` purge
 * test, `tag == 0` rejected), MM_Free 0x440080 (`tag == 0` -> double free),
 * MM_FreeTag 0x440570 (range free), and the tag census in
 * research/notes/analysis/zone-allocator.md §7.
 */
#define ZONE_TAG_FREE      0u    /* free block, or the double-free tripwire   */
#define ZONE_TAG_PERMANENT 1u    /* game scope; Zone_Alloc's implicit tag     */
#define ZONE_TAG_LEVEL     5u    /* level scope; bulk-freed on level change   */
#define ZONE_TAG_RESOURCE 12u    /* purgable resource cache (RES_LoadResource)*/
#define ZONE_TAG_SURFACE  13u    /* purgable surface cache (MungeTexture)     */
#define ZONE_TAG_PURGABLE 10u    /* tag >= this is destroyed under pressure   */

/*
 * State marks written into MemBlock.name[0] by the allocator itself. Proving
 * functions: MM_Free 0x440080 (`*(char*)(user-0x10) = 0x40`), MM_TagMallocCore
 * 0x440360 (split tail `tagname[0] = '*'`), MM_Shrink 0x4404b0 (coalesced tail
 * `tagname[0] = '$'`). See zone-allocator.md §3 "Markers".
 */
#define ZONE_MARK_FREE   '@'     /* 0x40 — block released by Zone_Free        */
#define ZONE_MARK_SPLIT  '*'     /* 0x2a — freshly split remainder            */
#define ZONE_MARK_MERGED '$'     /* 0x24 — split remainder that then coalesced*/

/*
 * `name` is 16 bytes and the original fills it with `strncpy(dst, name, 0xf)`
 * (MM_TagMallocCore 0x440360), so 15 characters are stored and the 16th byte is
 * always NUL. Seven shipped tag names are silently truncated and two collide
 * (`ph actorpoolface` / `ph actorpoolface vlist` both store
 * `ph actorpoolfac`) — zone-allocator.md §7. Reproduced, not fixed.
 */
#define ZONE_NAME_CHARS  16u
#define ZONE_NAME_STORED 15u

/*
 * Block alignment and the size formula. The original rounds with
 * `(size + 0x33) & ~7` (MM_TagMallocCore 0x440360, MM_Shrink 0x4404b0); 0x33 is
 * header (0x28) + footer (4) + 7 alignment slack. ZONE_BLOCK_SIZE() below
 * expands to exactly that expression when the header is 0x28 bytes (32-bit
 * target) and tracks the header size on hosts with 8-byte pointers.
 */
#define ZONE_ALIGN        8u
#define ZONE_FOOTER_SIZE  4u
#define ZONE_HEADER_SIZE  ((size_t)sizeof (ZoneBlock))
#define ZONE_BLOCK_SIZE(userSize)                                           \
    (((userSize) + ZONE_HEADER_SIZE + ZONE_FOOTER_SIZE + (ZONE_ALIGN - 1u)) \
     & ~(size_t)(ZONE_ALIGN - 1u))
#define ZONE_MIN_BLOCK ZONE_BLOCK_SIZE (0u)

/*
 * Split thresholds, reproduced verbatim including the one-byte asymmetry
 * between the two paths (zone-allocator.md §4.3: "a real one-byte asymmetry
 * between the two paths, not a decompiler artifact").
 */
#define ZONE_SPLIT_MIN_ALLOC  0x40u /* MM_TagMallocCore: split if slack > 0x40 */
#define ZONE_SPLIT_MIN_SHRINK 0x3fu /* MM_Shrink:         split if slack > 0x3f */

/* ------------------------------------------------------------------ */
/* MemBlock — the 0x28 block header (user data at +0x28)               */
/* ------------------------------------------------------------------ */

/*
 * Field-by-field proof (ILP32 offsets, i.e. the original Win32 build; the
 * `sizeof`/`offsetof` assertions at the bottom of this header pin them):
 *
 *  off    field        proving function / decompiler read
 *  -----  -----------  ------------------------------------------------------
 *  +0x00  size         MM_Free 0x440080 coalesce `prev->size += b->size`;
 *                      MM_TagMallocCore 0x440360 split `block->size = need`;
 *                      MM_DumpHeap 0x440620 prints `*piVar2` as `size`.
 *                      Total block size INCLUDING header and footer.
 *  +0x04  tag          MM_Free sets 0 and tests 0 ("freed a freed pointer");
 *                      MM_TagMallocCore tests `tag >= 10` (purgable) and
 *                      `tag == 0` ("tag 0 invalid"); MM_DumpHeap prints
 *                      `piVar2[1]` as `tag`.
 *  +0x08  zoneId       MM_Free `*(int*)(user-0x20) != 0x1d4a11`; MM_Shrink and
 *                      MM_ChangeTag repeat the check; MM_TagMallocCore rewrites
 *                      it on every split.
 *  +0x0c  next         MM_Free `*(void**)(user-0x1c)`; MM_TagMallocCore links
 *                      the split tail; MM_DumpHeap asserts
 *                      `block + size == next`. Chain is address-ordered and
 *                      includes allocated blocks — it is not a free list.
 *  +0x10  prev         MM_Free `*(int**)(user-0x18)`; MM_DumpHeap asserts
 *                      `next->prev == block`.
 *  +0x14  ownerSlot    MM_Free `if ((void**)0x100 < *(void***)(user-0x14))
 *                      **(void***)… = 0` (nulls the owner's pointer slot), then
 *                      clears the field; MM_TagMallocCore stores `2` when there
 *                      is no owner; MM_ChangeTag requires `>= 0x100` before a
 *                      purgable retag ("an owner is required for purgable
 *                      blocks").
 *  +0x18  name[16]     MM_TagMallocCore zeroes 16 bytes then
 *                      `strncpy(tagname, name, 0xf)`; MM_DumpHeap prints
 *                      `piVar2 + 6` as `name`. name[0] doubles as a state mark
 *                      (ZONE_MARK_*) and name[1] is forced to 0 alongside it.
 *  +0x28  user data    every entry point derives the header as `user - 0x28`.
 *  size-4 footer       MM_Init 0x43fe30 / MM_TagMallocCore / MM_Shrink write
 *                      `0x1d4a11` at `block + size - 4`; MM_DumpHeap checks it
 *                      ("block overwrote sentinal" — original misspelling kept).
 */
typedef struct ZoneBlock ZoneBlock;
struct ZoneBlock {
    uint32_t size;              /* +0x00  total block size, header + user + footer */
    uint32_t tag;               /* +0x04  0 free, 1 permanent, 5 level, >=10 purgable */
    uint32_t zoneId;            /* +0x08  ZONE_ID while the header is live         */
    ZoneBlock *next;            /* +0x0c  next block in address order              */
    ZoneBlock *prev;            /* +0x10  previous block in address order          */
    void **ownerSlot;           /* +0x14  owner's pointer slot, or (void **)2     */
    char name[ZONE_NAME_CHARS]; /* +0x18  tag name; name[0] doubles as state mark */
};

/*
 * Layout assertions. On a 32-bit target (the original's ABI) the header is
 * byte-exact: 40 bytes with the offsets above, which is what
 * research/notes/types/zone.md pins and what `make -C src/engine/zone m32`
 * proves with a real 32-bit compile. On a 64-bit host the same field order is
 * kept but the pointers widen the header to 0x38; every size computation in
 * zone.c is derived from ZONE_HEADER_SIZE rather than a hardcoded 0x28, so the
 * allocator's behaviour is unchanged. See zone/README.md "Port decision PD-1".
 */
#if UINTPTR_MAX == 0xffffffffu
_Static_assert(sizeof (ZoneBlock) == 40u, "MemBlock header must be 0x28 on ILP32");
_Static_assert(offsetof (ZoneBlock, size) == 0x00u, "size at +0x00");
_Static_assert(offsetof (ZoneBlock, tag) == 0x04u, "tag at +0x04");
_Static_assert(offsetof (ZoneBlock, zoneId) == 0x08u, "zoneId at +0x08");
_Static_assert(offsetof (ZoneBlock, next) == 0x0cu, "next at +0x0c");
_Static_assert(offsetof (ZoneBlock, prev) == 0x10u, "prev at +0x10");
_Static_assert(offsetof (ZoneBlock, ownerSlot) == 0x14u, "ownerSlot at +0x14");
_Static_assert(offsetof (ZoneBlock, name) == 0x18u, "name at +0x18");
_Static_assert(ZONE_BLOCK_SIZE (0u) == 0x30u, "size formula must be (n+0x33)&~7");
_Static_assert(ZONE_BLOCK_SIZE (100u) == 0x90u, "size formula must be (n+0x33)&~7");
#else
_Static_assert(ZONE_BLOCK_SIZE (0u) == 0x40u, "LP64 min block is (n+0x43)&~7");
_Static_assert(ZONE_BLOCK_SIZE (100u) == 0xa0u, "LP64 rounding is (n+0x43)&~7");
#endif

/* ------------------------------------------------------------------ */
/* Zone statistics (MM_Avail 0x43fec0 outputs DAT_006d9464/6c/68/70)   */
/* ------------------------------------------------------------------ */

typedef struct ZoneStats {
    uint32_t freeBytes;            /* DAT_006d9464 — sum of free blocks          */
    uint32_t purgableBytes;        /* DAT_006d946c — sum of tag >= 10 blocks     */
    uint32_t largestFreeBlock;     /* DAT_006d9470 — largest single free block   */
    uint32_t largestContigFreeable;/* DAT_006d9468 — longest free+purgable run   */
} ZoneStats;

/* Opaque zone handle (layout is private; see zone.c for the descriptor). */
typedef struct Zone Zone;

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

/*
 * Zone_Create — main zone: one PAL_Mem_Alloc of `size` bytes, sentinel block and
 * a single free block covering the rest (MM_CreateMainZone 0x43fdc0 + MM_Init
 * 0x43fe30). Returns NULL for a `size` too small to hold a header plus one
 * minimum block; a backing-allocation failure is fatal, matching the original's
 * "Memory allocation failed\nTry to free hard drive space.\n". The first zone
 * created becomes the current zone.
 */
Zone *Zone_Create(const char *name, size_t size);

/*
 * Zone_Reserve — carve a self-contained sub-zone off the tail of `parent`
 * (MM_Reserve 0x440010 + MM_InitZone 0x43fd60, the surface-cache path
 * VP_InitSurfaceCache 0x4a0570). Legal only while `parent` is still one whole
 * free block — the original's "MM_Reserve: called after ClearMainZone!"
 * ordering constraint, restated for a model where create and init are one step
 * (README PD-4). The sub-zone does not own its memory: Zone_Destroy on it never
 * calls PAL_Mem_Free.
 */
Zone *Zone_Reserve(Zone *parent, const char *name, size_t size);

/* Release a zone's backing storage (MM_FreeMainZone 0x43fe20). */
void Zone_Destroy(Zone *zone);

/* Current zone — the original's DAT_00528194, swapped by the *FromZone wrappers. */
Zone *Zone_Current(void);
void  Zone_SetCurrent(Zone *zone);

/* ------------------------------------------------------------------ */
/* Allocation                                                          */
/* ------------------------------------------------------------------ */

/*
 * Zone_Alloc — MM_Malloc 0x440220: tag ZONE_TAG_PERMANENT, no owner slot. If the
 * purge/rescan flag is set the first-fit cursor restarts at the first block
 * (DAT_0052819c behaviour); Zone_TagAlloc deliberately does not get that reset,
 * an asymmetry reproduced on purpose (zone-allocator.md §5 note 2).
 * Out of memory is fatal with the original's zone report.
 */
void *Zone_Alloc(Zone *zone, size_t size, const char *tag);

/*
 * Zone_TagAlloc — MM_TagMalloc 0x4402d0 / MM_TagMallocCore 0x440360. `tag` must
 * be non-zero. `ownerSlot`, when non-NULL, receives the user pointer and is
 * nulled again if the block is freed or purged — the resource layer depends on
 * that (zone-allocator.md §9 item 4). A purgable tag with a NULL ownerSlot is
 * fatal ("MM_Malloc: purgable block w/o user"). Returns NULL only if a fatal
 * handler installed with Zone_SetFatalHandler returns.
 */
void *Zone_TagAlloc(Zone *zone, size_t size, uint32_t tag,
                    void **ownerSlot, const char *name);

/* PORT SEAM: fn is called before a purgable block goes, for whatever reason: somebody may still be
 * reading it on another processor. It must not allocate or free here. NULL = nobody. */
void Zone_OnPurge(void (*fn)(void));

/*
 * Zone_Free — MM_Free 0x440080. ZONEID check, double-free check, owner-slot
 * nulling, unconditional bidirectional coalescing, purge/rescan flag. The
 * original took only the pointer and used the current zone; the port passes the
 * owning zone explicitly (README PD-3).
 */
void Zone_Free(Zone *zone, void *user);

/*
 * Zone_Shrink — MM_Shrink 0x4404b0. Growing is non-fatal (PAL_Log
 * "MM_Shrink: newsize > oldsize") and leaves the block unchanged; shrinking
 * splits off the slack when it exceeds ZONE_SPLIT_MIN_SHRINK, moves the search
 * head to the new tail, and coalesces that tail forward when the neighbour is
 * free (marking it ZONE_MARK_MERGED).
 */
void Zone_Shrink(Zone *zone, void *user, size_t newSize);

/* Zone_ChangeTag — MM_ChangeTag 0x440b50. Purgable retags need an owner slot. */
void Zone_ChangeTag(Zone *zone, void *user, uint32_t newTag);

/*
 * Zone_TagFree — MM_FreeTag 0x440570 / MM_FreeTagFromZone 0x4405c0: free every
 * block whose tag lies in [lo, hi] (tag 0 is never matched). This is the level
 * change path: RES_UnlockLevel calls MM_FreeTag(5,5). Returns the number of
 * blocks freed (the original returns void; the count is a port addition for
 * tests, README PD-9).
 */
size_t Zone_TagFree(Zone *zone, uint32_t lo, uint32_t hi);

/*
 * Zone_Purge — release every purgable block (tag >= ZONE_TAG_PURGABLE) and
 * return the count. The original has no standalone purge entry point: purging
 * happens inline, during the first-fit scan, and only for purgable blocks the
 * scan walks past (zone-allocator.md §4.2). Zone_Alloc reproduces that inline
 * behaviour exactly; Zone_Purge is the full sweep the engine can call between
 * levels, and is a superset of what the inline purge would have destroyed.
 * README PD-6.
 */
size_t Zone_Purge(Zone *zone);

/* ------------------------------------------------------------------ */
/* Inspection and validation                                           */
/* ------------------------------------------------------------------ */

/* Zone_Avail — MM_Avail 0x43fec0. Fills `outStats` (may be NULL) and returns
 * free + purgable bytes, which is what the original's OOM report prints. */
size_t Zone_Avail(Zone *zone, ZoneStats *outStats);

/*
 * Zone_CheckHeap — the four integrity assertions of MM_CheckHeap 0x440a60 /
 * MM_DumpHeap 0x440620 (block+size touches next, back link, no two consecutive
 * free blocks, footer intact). Returns 0 when the chain is sound, otherwise 1
 * with the first failure described in `outMsg`. Unlike the original, which
 * routes these through Sys_Error, the port's validator is non-fatal so a
 * validation harness can report instead of aborting (README PD-7).
 */
int Zone_CheckHeap(Zone *zone, char *outMsg, size_t msgCap);

/*
 * Zone_Dump — one line per block in address order, `block:+0x%08x size:%7u
 * tag:%3u name:%s`, plus a zone header line. The original's `mm_dump` prints
 * `%p`; the port prints the offset from the zone base so dumps are comparable
 * across runs (README PD-8). `emit` receives a NUL-terminated line each call.
 */
void Zone_Dump(Zone *zone, void (*emit) (const char *line, void *ctx), void *ctx);

/* Accessors used by callers and tests. */
size_t   Zone_TotalSize(const Zone *zone);      /* arena bytes, zone+0x00 field   */
size_t   Zone_HeaderSize(const Zone *zone);     /* offset of the first block      */
size_t   Zone_Reserved(const Zone *zone);       /* bytes carved by Zone_Reserve   */
size_t   Zone_ReserveCount(const Zone *zone);
const char *Zone_ZoneName(const Zone *zone);
int      Zone_ValidPointer(const void *user);   /* ZONEID header check            */
size_t   Zone_BlockSize(const void *user);      /* total block size, 0 if invalid */
uint32_t Zone_BlockTag(const void *user);       /* 0 if invalid                   */
const char *Zone_TagName(const void *user);     /* "" if invalid                  */

/*
 * Error seams. Default: PAL_FatalError (never returns) and PAL_Log. A test or a
 * validation harness may install its own; the allocator then continues as if the
 * fatal call had returned, so callers must handle the NULL/early-return path.
 */
void Zone_SetFatalHandler(void (*fn) (const char *msg));
void Zone_SetLogHandler(void (*fn) (const char *msg));

#ifdef __cplusplus
}
#endif

#endif /* TNP_ZONE_H */
