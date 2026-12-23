/*
 * zone.c — Take No Prisoners zone allocator (subsystem 2, Phase 3).
 *
 * Faithful port of the Vampire engine's `MM_*` zone allocator. Every rule below
 * cites the Phase 2 note section and/or the `tnp.exe` function that pins it;
 * where the notes are silent the choice is recorded as a numbered port decision
 * in zone/README.md (PD-n) rather than presented as reverse-engineered fact.
 *
 * Evidence: research/notes/analysis/zone-allocator.md §2..§8,
 * research/notes/types/zone.md, docs/PHASE2-FINDINGS.md §5.
 * GPL v2 posture per docs/PROJECT-SPEC.md §3.1.1 — the decompiled bodies are
 * specification only and nothing here is copied from the binary.
 *
 * PAL-only: PAL_Mem_Alloc / PAL_Mem_Free for storage, PAL_FatalError / PAL_Log
 * for the error seams. No libc header beyond the freestanding set, so the engine
 * object boundary check keeps passing with this file added.
 *
 * Provenance: spec-derived (GPL v2 posture), see zone.h.
 */
#include "zone.h"
#include "pal.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Error seams                                                         */
/* ------------------------------------------------------------------ */

#define ZONE_MSG_BUF 512
#define ZONE_LINE_BUF 160

static Zone *zone_current;
static void (*zone_on_fatal) (const char *msg);
static void (*zone_on_log) (const char *msg);

void Zone_SetFatalHandler(void (*fn) (const char *msg))
{
    zone_on_fatal = fn;
}

void Zone_SetLogHandler(void (*fn) (const char *msg))
{
    zone_on_log = fn;
}

/*
 * The original's fatal path is Sys_Error (FUN_0047f190: format, Sys_Shutdown,
 * MessageBoxA "Fatal Error...Shutting down", exit(1)); the non-fatal path is
 * Sys_Log (FUN_0047f210). Both are routed through the PAL, and through a
 * replaceable hook so a test or validation harness can observe the tripwire
 * instead of losing the process.
 */
static void zone_fatal(const char *msg)
{
    if (zone_on_fatal != NULL) {
        zone_on_fatal(msg);
        return;
    }
    PAL_FatalError(msg);
}

static void zone_log(const char *msg)
{
    if (zone_on_log != NULL) {
        zone_on_log(msg);
        return;
    }
    PAL_Log(msg);
}

/* ------------------------------------------------------------------ */
/* Minimal formatter                                                   */
/*                                                                     */
/* The engine core may not reach for libc (src/engine/README.md "PAL     */
/* boundary"), so the handful of conversions the allocator's own         */
/* messages need are done here: %s, %d, %u, %x, with optional '-'/'0'    */
/* flags and a decimal width. Same reason engine_frame.c hand-rolls its  */
/* number printing.                                                      */
/* ------------------------------------------------------------------ */

static void zf_push(char *dst, size_t cap, size_t *n, char c)
{
    if (*n + 1 < cap) {
        dst[*n] = c;
    }
    (*n)++;
}

static void zf_text(char *dst, size_t cap, size_t *n, const char *s, size_t len)
{
    while (len-- > 0u) {
        zf_push(dst, cap, n, *s++);
    }
}

static size_t zf_digits(char *out, unsigned long value, unsigned base)
{
    static const char digits[] = "0123456789abcdef";
    char tmp[24];
    size_t n = 0;
    size_t i;

    if (value == 0) {
        tmp[n++] = '0';
    }
    while (value != 0) {
        tmp[n++] = digits[value % base];
        value /= base;
    }
    for (i = 0; i < n; i++) {
        out[i] = tmp[n - 1 - i];
    }
    return n;
}

static void zf_field(char *dst, size_t cap, size_t *n, const char *text, size_t len,
                     int width, int zero, int left)
{
    int pad = width - (int) len;

    while (pad > 0 && !left) {
        zf_push(dst, cap, n, zero ? '0' : ' ');
        pad--;
    }
    zf_text(dst, cap, n, text, len);
    while (pad > 0) {
        zf_push(dst, cap, n, ' ');
        pad--;
    }
}

static void zone_format(char *dst, size_t cap, const char *fmt, va_list ap)
{
    size_t n = 0;

    if (cap == 0) {
        return;
    }
    dst[0] = '\0';
    while (*fmt != '\0') {
        char num[24];
        size_t len = 0;
        int width = 0;
        int zero = 0;
        int left = 0;
        unsigned long value;

        if (*fmt != '%') {
            zf_push(dst, cap, &n, *fmt++);
            continue;
        }
        fmt++;
        if (*fmt == '-') {
            left = 1;
            fmt++;
        }
        if (*fmt == '0') {
            zero = 1;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        switch (*fmt) {
        case '\0':
            break;
        case '%':
            zf_push(dst, cap, &n, '%');
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            size_t slen;
            if (s == NULL) {
                s = "(null)";
            }
            for (slen = 0; s[slen] != '\0'; slen++) {
                /* measure only */
            }
            zf_field(dst, cap, &n, s, slen, width, zero, left);
            break;
        }
        case 'd':
        case 'i': {
            int v = va_arg(ap, int);
            if (v < 0) {
                zf_push(dst, cap, &n, '-');
                value = (unsigned long) (-(long) v);
            } else {
                value = (unsigned long) v;
            }
            len = zf_digits(num, value, 10);
            zf_field(dst, cap, &n, num, len, width, zero, left);
            break;
        }
        case 'u':
            value = va_arg(ap, unsigned);
            len = zf_digits(num, value, 10);
            zf_field(dst, cap, &n, num, len, width, zero, left);
            break;
        case 'x':
            value = va_arg(ap, unsigned);
            len = zf_digits(num, value, 16);
            zf_field(dst, cap, &n, num, len, width, zero, left);
            break;
        default:
            /* Unsupported conversion: emit it literally so a message is never
             * silently mangled. Only %s/%d/%i/%u/%x/%% are used in this file. */
            zf_push(dst, cap, &n, '%');
            zf_push(dst, cap, &n, *fmt);
            break;
        }
        if (*fmt != '\0') {
            fmt++;
        }
    }
    dst[(n < cap) ? n : (cap - 1)] = '\0';
}

static void zone_fmt(char *dst, size_t cap, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    zone_format(dst, cap, fmt, ap);
    va_end(ap);
}

static void zone_fatal_fmt(const char *fmt, ...)
{
    char buf[ZONE_MSG_BUF];
    va_list ap;

    va_start(ap, fmt);
    zone_format(buf, sizeof buf, fmt, ap);
    va_end(ap);
    zone_fatal(buf);
}

/* ------------------------------------------------------------------ */
/* Zone descriptor                                                     */
/* ------------------------------------------------------------------ */

/*
 * Original zone layout (zone-allocator.md §2, types/zone.md "ZoneDescriptor"),
 * 0x30 header with the block arena starting at zone + 0x30:
 *
 *   +0x00 uint32   totalSize        MM_CreateMainZone 0x43fdc0 `zone[0] = size`;
 *                                   MM_Reserve 0x440010 `*zone -= rounded`
 *   +0x04 MemBlock sentinel block  — size 0, tag 1, zoneId 0, next/prev = the
 *                                   first block, ownerSlot = zone itself.
 *                                   MM_Init 0x43fe30 writes exactly
 *                                   zone[1..6] and zone[0xb]; the sentinel's
 *                                   name bytes (+0x1c..+0x2b) are never
 *                                   written by any MM_* function.
 *   +0x2c MemBlock *searchHead     — the sentinel's user slot. MM_TagMallocCore
 *                                   starts its scan at *(zone + 0x2c); MM_Free
 *                                   and MM_Shrink patch it.
 *   +0x30 MemBlock first block     — size = totalSize - 0x30, tag 0, zoneId
 *                                   ZONE_ID, next/prev = sentinel.
 *   totalSize-4 uint32 footer      — ZONE_ID, written by MM_Init.
 *
 * The port keeps the same three values (totalSize, sentinel block, search head)
 * plus bookkeeping the original held in globals (DAT_00528190/98 reserve census,
 * DAT_0052819c purge flag) and a name the original did not have. Because the
 * descriptor is bigger than 0x30 and the pointer fields widen on LP64, the port
 * does not reproduce the original's overlap between the sentinel's user slot and
 * the search head — see README PD-2.
 */
struct Zone {
    uint32_t totalSize;      /* original zone+0x00                        */
    uint32_t headerSize;     /* PORT: offset of the first block           */
    uint32_t purgeNeeded;    /* PORT of DAT_0052819c, now per-zone        */
    uint32_t reservedTotal;  /* PORT of DAT_00528190                      */
    uint32_t reserveCount;   /* PORT of DAT_00528198                      */
    uint32_t ownsMemory;     /* PORT: 1 when base came from PAL_Mem_Alloc */
    char zoneName[24];       /* PORT: the original zone was unnamed       */
    ZoneBlock sentinel;      /* original zone+0x04                        */
    ZoneBlock *searchHead;   /* original zone+0x2c                        */
};

#define ZONE_HEADER_OFFSET                                                     \
    ((size_t) (offsetof (Zone, searchHead) + sizeof (ZoneBlock *)))

static size_t zone_header_size(void)
{
    return (ZONE_HEADER_OFFSET + ZONE_ALIGN - 1u) & ~(size_t) (ZONE_ALIGN - 1u);
}

static size_t zone_min_size(void)
{
    return zone_header_size() + ZONE_MIN_BLOCK;
}

static ZoneBlock *zone_first_block(Zone *zone)
{
    return (ZoneBlock *) ((char *) zone + zone->headerSize);
}

/* Number of blocks in the chain (sentinel excluded). Used to bound the
 * first-fit scan so an inline purge that coalesces the cached wrap point can
 * never hang it (audit D5). Coalescing only reduces the count, so an initial
 * count is a safe over-estimate. */
static size_t zone_block_count(Zone *zone)
{
    size_t n = 0;
    ZoneBlock *b = zone_first_block(zone);
    while (b != &zone->sentinel && n < 0x10000000u) {
        n++;
        b = b->next;
    }
    return n;
}

static ZoneBlock *zone_block_of(void *user)
{
    return (ZoneBlock *) ((char *) user - ZONE_HEADER_SIZE);
}

static void *zone_user_of(ZoneBlock *block)
{
    return (char *) block + ZONE_HEADER_SIZE;
}

static uint32_t *zone_footer_of(ZoneBlock *block)
{
    return (uint32_t *) ((char *) block + block->size - ZONE_FOOTER_SIZE);
}

static size_t zone_round(size_t size)
{
    return (size + ZONE_ALIGN - 1u) & ~(size_t) (ZONE_ALIGN - 1u);
}

/*
 * Guard the size arithmetic (audit D1/D2). ZONE_BLOCK_SIZE() adds header +
 * footer + alignment; if that wraps size_t the rounded need becomes 0 and a
 * split self-references the block, corrupting the heap. block->size is also a
 * uint32_t, so the rounded value must stay under 2^32. Reject anything that
 * cannot satisfy both.
 */
static int zone_size_fits(size_t size)
{
    const size_t overhead = ZONE_HEADER_SIZE + ZONE_FOOTER_SIZE + (ZONE_ALIGN - 1u);
    return size <= (size_t) 0xFFFFFFFFu - overhead;
}

static Zone *zone_require(Zone *zone)
{
    if (zone == NULL) {
        zone = zone_current;
    }
    if (zone == NULL) {
        zone_fatal("Zone: no zone");
    }
    return zone;
}

/* ------------------------------------------------------------------ */
/* Accessors                                                           */
/* ------------------------------------------------------------------ */

int Zone_ValidPointer(const void *user)
{
    const ZoneBlock *block;

    if (user == NULL) {
        return 0;
    }
    block = (const ZoneBlock *) ((const char *) user - ZONE_HEADER_SIZE);
    return block->zoneId == ZONE_ID;
}

size_t Zone_BlockSize(const void *user)
{
    if (!Zone_ValidPointer(user)) {
        return 0;
    }
    return zone_block_of((void *) user)->size;
}

uint32_t Zone_BlockTag(const void *user)
{
    if (!Zone_ValidPointer(user)) {
        return ZONE_TAG_FREE;
    }
    return zone_block_of((void *) user)->tag;
}

const char *Zone_TagName(const void *user)
{
    if (!Zone_ValidPointer(user)) {
        return "";
    }
    return zone_block_of((void *) user)->name;
}

size_t Zone_TotalSize(const Zone *zone)
{
    return (zone != NULL) ? (size_t) zone->totalSize : 0u;
}

size_t Zone_HeaderSize(const Zone *zone)
{
    return (zone != NULL) ? (size_t) zone->headerSize : 0u;
}

size_t Zone_Reserved(const Zone *zone)
{
    return (zone != NULL) ? (size_t) zone->reservedTotal : 0u;
}

size_t Zone_ReserveCount(const Zone *zone)
{
    return (zone != NULL) ? (size_t) zone->reserveCount : 0u;
}

const char *Zone_ZoneName(const Zone *zone)
{
    return (zone != NULL) ? zone->zoneName : "";
}

Zone *Zone_Current(void)
{
    return zone_current;
}

void Zone_SetCurrent(Zone *zone)
{
    zone_current = zone;
}

/* ------------------------------------------------------------------ */
/* Construction                                                        */
/* ------------------------------------------------------------------ */

static void zone_store_name(char *dst, size_t cap, const char *name)
{
    size_t i = 0;

    if (name != NULL) {
        for (; i + 1 < cap && name[i] != '\0'; i++) {
            dst[i] = name[i];
        }
    }
    dst[i] = '\0';
}

/*
 * MM_Init 0x43fe30 / MM_InitZone 0x43fd60: sentinel block, one free block
 * covering the rest of the arena, and the arena footer. The backing memory is
 * zero-filled by PAL_Mem_Alloc, which is what leaves the sentinel's name bytes
 * and the first block's name bytes at zero — the original relied on the same
 * property of GlobalAlloc.
 */
static void zone_init(Zone *zone, size_t size, const char *name, uint32_t ownsMemory)
{
    ZoneBlock *first;

    zone->totalSize = (uint32_t) size;
    zone->headerSize = (uint32_t) zone_header_size();
    zone->purgeNeeded = 0;
    zone->reservedTotal = 0;
    zone->reserveCount = 0;
    zone->ownsMemory = ownsMemory;
    zone_store_name(zone->zoneName, sizeof zone->zoneName, name);

    first = zone_first_block(zone);
    zone->sentinel.size = 0;
    zone->sentinel.tag = ZONE_TAG_PERMANENT; /* non-zero: the scan never frees it */
    zone->sentinel.zoneId = 0;               /* original leaves it 0, not ZONE_ID */
    zone->sentinel.next = first;
    zone->sentinel.prev = first;
    zone->sentinel.ownerSlot = (void **) zone;
    zone->searchHead = first;

    first->size = (uint32_t) (size - zone->headerSize);
    first->tag = ZONE_TAG_FREE;
    first->zoneId = ZONE_ID;
    first->next = &zone->sentinel;
    first->prev = &zone->sentinel;
    first->ownerSlot = NULL;
    *zone_footer_of(first) = ZONE_ID;
}

Zone *Zone_Create(const char *name, size_t size)
{
    Zone *zone;
    size_t rounded;

    if (!zone_size_fits(size)) {
        return NULL;
    }
    rounded = zone_round(size);
    if (rounded < zone_min_size()) {
        return NULL;
    }
    zone = (Zone *) PAL_Mem_Alloc(rounded);
    if (zone == NULL) {
        /* Verbatim from MM_CreateMainZone 0x43fdc0 (zone-allocator.md §8). */
        zone_fatal("Memory allocation failed\nTry to free hard drive space.\n");
        return NULL;
    }
    zone_init(zone, rounded, name, 1u);
    if (zone_current == NULL) {
        zone_current = zone;
    }
    return zone;
}

Zone *Zone_Reserve(Zone *parent, const char *name, size_t size)
{
    Zone *child;
    ZoneBlock *first;
    size_t rounded;
    size_t room;

    parent = zone_require(parent);
    if (parent == NULL) {
        return NULL;
    }
    if (!zone_size_fits(size)) {
        zone_fatal_fmt("MM_Reserve: size overflow for %u bytes", (unsigned) size);
        return NULL;
    }
    rounded = zone_round(size);
    if (rounded < zone_min_size()) {
        zone_fatal("MM_Reserve: zero-size reservation");
        return NULL;
    }
    first = zone_first_block(parent);
    /*
     * MM_Reserve 0x440010 is fatal once the zone has been initialised
     * ("MM_Reserve: called after ClearMainZone!"), because MM_Init sizes the
     * first free block from the zone size and a later carve would overlap it.
     * The port's Zone_Create initialises immediately, so the equivalent guard is
     * "the parent must still be one whole free block" (README PD-4).
     */
    if (!(first->tag == ZONE_TAG_FREE && first->ownerSlot == NULL
          && first->size == parent->totalSize - parent->headerSize)) {
        zone_fatal("Zone_Reserve: parent zone already allocated from");
        return NULL;
    }
    if (rounded >= (size_t) parent->totalSize
        || (size_t) parent->totalSize - rounded < zone_min_size()) {
        zone_fatal_fmt("MM_Reserve: failed for %u bytes", (unsigned) rounded);
        return NULL;
    }
    room = (size_t) parent->totalSize - rounded;

    parent->reservedTotal += (uint32_t) rounded;
    parent->reserveCount += 1u;
    parent->totalSize = (uint32_t) room;
    /* Re-close the parent's arena: shrink its free block and move its footer. */
    first->size = (uint32_t) (room - parent->headerSize);
    *zone_footer_of(first) = ZONE_ID;

    child = (Zone *) ((char *) parent + room);
    zone_init(child, rounded, name, 0u);
    return child;
}

void Zone_Destroy(Zone *zone)
{
    if (zone == NULL) {
        return;
    }
    if (zone_current == zone) {
        zone_current = NULL;
    }
    if (zone->ownsMemory != 0) {
        PAL_Mem_Free(zone);
    }
}

/* ------------------------------------------------------------------ */
/* Free and coalescing (MM_Free 0x440080)                              */
/* ------------------------------------------------------------------ */

static void (*g_onPurge)(void);
void Zone_OnPurge(void (*fn)(void)) { g_onPurge = fn; }

static void zone_free_block(Zone *zone, void *user)
{
    ZoneBlock *block = zone_block_of(user);
    ZoneBlock *prev;
    ZoneBlock *merged;
    ZoneBlock *next;

    if (block->zoneId != ZONE_ID) {
        zone_fatal("MM_Free: freed a pointer without ZONEID");
        return;
    }
    if (block->tag == ZONE_TAG_FREE) {
        zone_fatal("MM_Free: freed a freed pointer");
        return;
    }
    if (block->tag >= ZONE_TAG_PURGABLE && g_onPurge != NULL)
        g_onPurge();                        /* while the block is still whole */
    /*
     * Owner-slot nulling: `2` is the deliberate no-owner sentinel, so the field
     * is only dereferenced when it looks like a real pointer (> 0x100). The
     * resource layer depends on this: RES_GetData treats a nulled dataPtr as
     * "load on demand", so without it a purge is a use-after-free
     * (zone-allocator.md §9 item 4).
     */
    if ((uintptr_t) block->ownerSlot > 0x100u) {
        *block->ownerSlot = NULL;
    }
    prev = block->prev;
    block->ownerSlot = NULL;
    block->tag = ZONE_TAG_FREE;
    block->name[0] = ZONE_MARK_FREE;

    /* Coalescing is unconditional and bidirectional: the chain never holds two
     * adjacent free blocks, which is the invariant Zone_CheckHeap asserts. */
    merged = block;
    if (prev->tag == ZONE_TAG_FREE) {
        prev->size += block->size;
        prev->next = block->next;
        block->next->prev = prev;
        merged = prev;
        if (zone->searchHead == block) {
            zone->searchHead = prev;
        }
    }
    next = merged->next;
    if (next->tag == ZONE_TAG_FREE) {
        merged->size += next->size;
        merged->next = next->next;
        next->next->prev = merged;
        if (zone->searchHead == next) {
            zone->searchHead = merged;
        }
    }
    zone->purgeNeeded = 1u; /* DAT_0052819c: rescan from the start next Zone_Alloc */
}

void Zone_Free(Zone *zone, void *user)
{
    zone = zone_require(zone);
    if (zone == NULL || user == NULL) {
        return;
    }
    zone_free_block(zone, user);
}

/* ------------------------------------------------------------------ */
/* Allocation (MM_TagMallocCore 0x440360)                              */
/* ------------------------------------------------------------------ */

static void zone_report_oom(Zone *zone, const char *label, size_t size, const char *name)
{
    ZoneStats st;
    uint32_t avail = (uint32_t) Zone_Avail(zone, &st);

    /*
     * Shape and wording of the original's OOM report (zone-allocator.md §4.5).
     * The original prints the two MiB rows with `%.1fM` and a 1/1048576 scale
     * factor; the port prints whole MiB because it carries no float formatter
     * (README PD-10). The last line is kept verbatim.
     */
    zone_fatal_fmt(" %8u Free\n+%8u Purgable\n ========\n%u M Avail out of %u M\n\n\n"
                   " %8u Largest contig freeable\n %8u Largest Free block\n\n\n"
                   "%s: %u FREE - failed on %u bytes [%s]",
                   st.freeBytes, st.purgableBytes,
                   (unsigned) (avail >> 20), (unsigned) (zone->totalSize >> 20),
                   st.largestContigFreeable, st.largestFreeBlock,
                   label, avail, (unsigned) size, (name != NULL) ? name : "");
}

static void *zone_tag_malloc_core(Zone *zone, size_t size, uint32_t tag,
                                  void **ownerSlot, const char *name, int *hardfail)
{
    ZoneBlock *rover;
    ZoneBlock *end;
    ZoneBlock *last;
    ZoneBlock *alloc;
    ZoneBlock *tail;
    size_t need;
    size_t slack;
    size_t i;
    size_t guard;

    if (tag == ZONE_TAG_FREE) {
        zone_fatal("MM_TagMalloc: tag 0 invalid");
        *hardfail = 1;
        return NULL;
    }
    if (!zone_size_fits(size)) {
        zone_fatal("MM_TagMalloc: size overflow");
        *hardfail = 1;
        return NULL;
    }
    need = ZONE_BLOCK_SIZE(size);
    rover = zone->searchHead;
    end = rover->prev; /* wrap point: the sentinel when the head is block 0 */
    last = rover;
    /* D5: inline purge can coalesce the block `end` points at, making it
     * interior so `rover == end` never fires. Bound the scan by the block count
     * taken now (coalescing only shrinks it), so it always terminates. */
    guard = zone_block_count(zone) + 2u;

    /*
     * First-fit scan with a moving cursor. Purgable blocks are destroyed inline,
     * during the scan, and only those the scan walks past — purge is partial and
     * cursor-relative, not "fail, purge, retry" (zone-allocator.md §4.2). The
     * loop terminates because coalescing guarantees no two adjacent free blocks,
     * so `rover` strictly advances on every iteration.
     */
    for (;;) {
        if (guard == 0u) {
            return NULL; /* D5 safety: wrap point invalidated by a purge merge */
        }
        guard--;
        if (rover == end) {
            if (rover->tag >= ZONE_TAG_PURGABLE) {
                ZoneBlock *restart = last->prev;
                zone_free_block(zone, zone_user_of(rover));
                last = restart->next;
                if (need <= (size_t) last->size) {
                    break;
                }
            }
            return NULL; /* full lap, nothing found */
        }
        if (rover->tag == ZONE_TAG_FREE) {
            rover = rover->next;
        } else if (rover->tag < ZONE_TAG_PURGABLE) {
            rover = rover->next;
            last = rover;
        } else {
            ZoneBlock *restart = last->prev;
            zone_free_block(zone, zone_user_of(rover));
            last = restart->next;
            rover = last->next;
        }
        if (last->tag == ZONE_TAG_FREE && (size_t) last->size >= need) {
            break;
        }
    }

    alloc = last;
    slack = (size_t) alloc->size - need;
    if (slack > ZONE_SPLIT_MIN_ALLOC) {
        tail = (ZoneBlock *) ((char *) alloc + need);
        tail->size = (uint32_t) slack;
        tail->tag = ZONE_TAG_FREE;
        tail->zoneId = ZONE_ID;
        tail->next = alloc->next;
        tail->prev = alloc;
        tail->ownerSlot = NULL;
        tail->name[0] = ZONE_MARK_SPLIT;
        tail->name[1] = '\0';
        tail->next->prev = tail;
        alloc->next = tail;
        alloc->size = (uint32_t) need;
    }

    if (ownerSlot == NULL) {
        if (tag >= ZONE_TAG_PURGABLE) {
            zone_fatal("MM_Malloc: purgable block w/o user");
            *hardfail = 1;
            return NULL;
        }
        alloc->ownerSlot = (void **) (uintptr_t) 2;
    } else {
        alloc->ownerSlot = ownerSlot;
        *ownerSlot = zone_user_of(alloc);
    }
    alloc->tag = tag;
    zone->searchHead = alloc->next;
    alloc->zoneId = ZONE_ID;
    for (i = 0; i < ZONE_NAME_CHARS; i++) {
        alloc->name[i] = '\0';
    }
    for (i = 0; i < ZONE_NAME_STORED && name != NULL && name[i] != '\0'; i++) {
        alloc->name[i] = name[i];
    }
    *zone_footer_of(alloc) = ZONE_ID;
    return zone_user_of(alloc);
}

void *Zone_Alloc(Zone *zone, size_t size, const char *tag)
{
    void *user;
    int hardfail = 0;

    zone = zone_require(zone);
    if (zone == NULL) {
        return NULL;
    }
    /* DAT_0052819c: any free restarts the next MM_Malloc scan from block 0,
     * which is how fragmentation is gradually reclaimed. MM_TagMalloc
     * deliberately does not do this (zone-allocator.md §5 note 2). */
    if (zone->purgeNeeded != 0) {
        zone->searchHead = zone_first_block(zone);
        zone->purgeNeeded = 0;
    }
    user = zone_tag_malloc_core(zone, size, ZONE_TAG_PERMANENT, NULL, tag, &hardfail);
    if (user == NULL && hardfail == 0) {
        zone_report_oom(zone, "MM_Malloc", size, tag);
    }
    return user;
}

void *Zone_TagAlloc(Zone *zone, size_t size, uint32_t tag, void **ownerSlot,
                    const char *name)
{
    void *user;
    int hardfail = 0;

    zone = zone_require(zone);
    if (zone == NULL) {
        return NULL;
    }
    user = zone_tag_malloc_core(zone, size, tag, ownerSlot, name, &hardfail);
    if (user == NULL && hardfail == 0) {
        zone_report_oom(zone, "MM_TagMalloc", size, name);
    }
    return user;
}

/* ------------------------------------------------------------------ */
/* Retag, shrink, bulk free                                            */
/* ------------------------------------------------------------------ */

void Zone_ChangeTag(Zone *zone, void *user, uint32_t newTag)
{
    ZoneBlock *block;

    zone = zone_require(zone);
    if (zone == NULL || user == NULL) {
        return;
    }
    block = zone_block_of(user);
    if (block->zoneId != ZONE_ID) {
        zone_fatal("MM_ChangeTag: got a pointer without ZONEID");
        return;
    }
    if (newTag >= ZONE_TAG_PURGABLE && (uintptr_t) block->ownerSlot < 0x100u) {
        zone_fatal("MM_ChangeTag: an owner is required for purgable blocks");
        return;
    }
    block->tag = newTag;
}

void Zone_Shrink(Zone *zone, void *user, size_t newSize)
{
    ZoneBlock *block;
    ZoneBlock *tail;
    size_t need;
    size_t slack;

    zone = zone_require(zone);
    if (zone == NULL || user == NULL) {
        return;
    }
    block = zone_block_of(user);
    if (block->zoneId != ZONE_ID) {
        zone_fatal("MM_Shrink: shrank a pointer without ZONEID");
        return;
    }
    if (block->tag == ZONE_TAG_FREE) {
        zone_fatal("MM_Shrink: shrank a freed pointer");
        return;
    }
    if (!zone_size_fits(newSize)) {
        zone_log("MM_Shrink: new size overflow");
        return;
    }
    need = ZONE_BLOCK_SIZE(newSize);
    if ((size_t) block->size < need) {
        /* Non-fatal in the original (Sys_Log) and the block is left alone. */
        zone_log("MM_Shrink: newsize > oldsize");
        return;
    }
    slack = (size_t) block->size - need;
    if (slack <= ZONE_SPLIT_MIN_SHRINK) {
        return;
    }
    tail = (ZoneBlock *) ((char *) block + need);
    zone->searchHead = tail;
    tail->size = (uint32_t) slack;
    tail->tag = ZONE_TAG_FREE;
    tail->zoneId = ZONE_ID;
    /*
     * The original leaves the new tail's ownerSlot as whatever bytes were there;
     * MM_Avail counts a block as free only when ownerSlot == 0, so inheriting
     * user data would skew the statistics. The port clears it (README PD-5).
     */
    tail->ownerSlot = NULL;
    tail->prev = block;
    tail->next = block->next;
    tail->next->prev = tail;
    block->next = tail;
    block->size = (uint32_t) need;
    if (tail->next->tag == ZONE_TAG_FREE) {
        tail->size += tail->next->size;
        tail->next = tail->next->next;
        tail->next->prev = tail;
        tail->zoneId = ZONE_ID;
        tail->name[0] = ZONE_MARK_MERGED;
        tail->name[1] = '\0';
    }
    *zone_footer_of(block) = ZONE_ID;
}

size_t Zone_TagFree(Zone *zone, uint32_t lo, uint32_t hi)
{
    ZoneBlock *block;
    ZoneBlock *next;
    size_t count = 0;

    zone = zone_require(zone);
    if (zone == NULL) {
        return 0;
    }
    block = zone_first_block(zone);
    while (block != &zone->sentinel) {
        next = block->next;
        if (block->tag != ZONE_TAG_FREE && lo <= block->tag && block->tag <= hi) {
            zone_free_block(zone, zone_user_of(block));
            count++;
        }
        block = next;
    }
    return count;
}

size_t Zone_Purge(Zone *zone)
{
    return Zone_TagFree(zone, ZONE_TAG_PURGABLE, 0xffffffffu);
}

/* ------------------------------------------------------------------ */
/* Statistics (MM_Avail 0x43fec0)                                      */
/* ------------------------------------------------------------------ */

size_t Zone_Avail(Zone *zone, ZoneStats *outStats)
{
    ZoneBlock *block;
    ZoneStats st;
    uint32_t run = 0;
    int inRun = 0;

    zone = zone_require(zone);
    st.freeBytes = 0;
    st.purgableBytes = 0;
    st.largestFreeBlock = 0;
    st.largestContigFreeable = 0;
    if (zone == NULL) {
        if (outStats != NULL) {
            *outStats = st;
        }
        return 0;
    }
    for (block = zone_first_block(zone); block != &zone->sentinel; block = block->next) {
        /* MM_Avail's free test is `ownerSlot == 0`, not `tag == 0`. */
        if (block->ownerSlot == NULL) {
            if (st.largestFreeBlock < block->size) {
                st.largestFreeBlock = block->size;
            }
            st.freeBytes += block->size;
        }
        if (block->tag < ZONE_TAG_PURGABLE) {
            if (block->tag == ZONE_TAG_FREE) {
                inRun = 1;
                run += block->size;
            } else {
                if (inRun != 0) {
                    if (st.largestContigFreeable < run) {
                        st.largestContigFreeable = run;
                    }
                    run = 0;
                }
                inRun = 0;
            }
        } else {
            if (block->tag != ZONE_TAG_FREE) {
                st.purgableBytes += block->size;
            }
            inRun = 1;
            run += block->size;
        }
    }
    if (st.largestContigFreeable < run) {
        st.largestContigFreeable = run;
    }
    if (outStats != NULL) {
        *outStats = st;
    }
    return (size_t) st.freeBytes + (size_t) st.purgableBytes;
}

/* ------------------------------------------------------------------ */
/* Integrity walk (MM_CheckHeap 0x440a60 / MM_DumpHeap 0x440620)        */
/* ------------------------------------------------------------------ */

static int zone_fail(char *outMsg, size_t cap, const char *msg)
{
    size_t i;

    if (outMsg != NULL && cap > 0) {
        for (i = 0; i + 1 < cap && msg[i] != '\0'; i++) {
            outMsg[i] = msg[i];
        }
        outMsg[i] = '\0';
    }
    return 1;
}

int Zone_CheckHeap(Zone *zone, char *outMsg, size_t msgCap)
{
    ZoneBlock *block;
    ZoneBlock *next;
    ZoneBlock *first;
    char *limit;

    zone = zone_require(zone);
    if (outMsg != NULL && msgCap > 0) {
        outMsg[0] = '\0';
    }
    if (zone == NULL) {
        return zone_fail(outMsg, msgCap, "Zone_CheckHeap: no zone");
    }
    first = zone_first_block(zone);
    limit = (char *) zone + zone->totalSize;
    for (block = first; block != &zone->sentinel; block = next) {
        next = block->next;
        if ((char *) block < (char *) first || (char *) block >= limit) {
            return zone_fail(outMsg, msgCap, "Zone_CheckHeap: block chain left the zone");
        }
        if (*zone_footer_of(block) != ZONE_ID) {
            /* Original spelling kept (zone-allocator.md §8 note). */
            return zone_fail(outMsg, msgCap, "MM_DumpHeap: block overwrote sentinal");
        }
        if (next == &zone->sentinel) {
            break;
        }
        if ((char *) block + block->size != (char *) next) {
            return zone_fail(outMsg, msgCap,
                             "MM_CheckHeap: block+size does not touch the next block");
        }
        if (next->prev != block) {
            return zone_fail(outMsg, msgCap,
                             "MM_CheckHeap: next block doesn't have proper back link");
        }
        if (block->tag == ZONE_TAG_FREE && next->tag == ZONE_TAG_FREE) {
            return zone_fail(outMsg, msgCap,
                             "MM_CheckHeap: two consecutive free blocks");
        }
    }
    return 0;
}

void Zone_Dump(Zone *zone, void (*emit) (const char *line, void *ctx), void *ctx)
{
    ZoneBlock *block;
    ZoneStats st;
    char line[ZONE_LINE_BUF];

    zone = zone_require(zone);
    if (zone == NULL || emit == NULL) {
        return;
    }
    Zone_Avail(zone, &st);
    zone_fmt(line, sizeof line, "zone:%s size:%u reserved:%u reserves:%u",
             zone->zoneName, (unsigned) zone->totalSize,
             (unsigned) zone->reservedTotal, (unsigned) zone->reserveCount);
    emit(line, ctx);
    /* Guard against a corrupted chain: a sound zone cannot hold more blocks than
     * that fit at the minimum block size. */
    for (block = zone_first_block(zone); block != &zone->sentinel; block = block->next) {
        zone_fmt(line, sizeof line, "block:+0x%08x size:%7u tag:%3u name:%s",
                 (unsigned) ((char *) block - (char *) zone),
                 (unsigned) block->size, (unsigned) block->tag, block->name);
        emit(line, ctx);
        if (block->next == &zone->sentinel || block->next->size == 0
            || (char *) block->next >= (char *) zone + zone->totalSize) {
            break;
        }
    }
    zone_fmt(line, sizeof line, "free:%u purgable:%u largestFree:%u largestRun:%u",
             st.freeBytes, st.purgableBytes, st.largestFreeBlock,
             st.largestContigFreeable);
    emit(line, ctx);
}
