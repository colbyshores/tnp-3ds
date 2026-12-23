/*
 * test_zone.c — functional tests for the Phase 3 zone allocator (subsystem 2).
 *
 * Run with `make -C src/engine/zone test`. Each CHECK names the rule it pins and
 * cites the Phase 2 note section or the tnp.exe function that establishes it.
 * The fatal seam is replaced by a longjmp hook so the original's fatal tripwires
 * (double free, missing ZONEID, purgable-without-owner, OOM) are observable
 * instead of ending the process.
 *
 * Provenance: original.
 */
#include "../zone.h"

#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int checks_total;
static int checks_failed;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        checks_total++;                                                        \
        if (!(cond)) {                                                         \
            checks_failed++;                                                   \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                      \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)

static int verbose;

static void section(const char *name)
{
    if (verbose) {
        printf("== %s\n", name);
    }
}

/* ------------------------------------------------------------------ */
/* fatal / log seams                                                   */
/* ------------------------------------------------------------------ */

static jmp_buf fatal_jmp;
static int fatal_armed;
static char fatal_msg[1024];
static char last_log[1024];

static void fatal_hook(const char *msg)
{
    snprintf(fatal_msg, sizeof fatal_msg, "%s", msg ? msg : "");
    if (fatal_armed != 0) {
        longjmp(fatal_jmp, 1);
    }
}

static void log_hook(const char *msg)
{
    snprintf(last_log, sizeof last_log, "%s", msg ? msg : "");
}

typedef void (*action_fn) (void *ctx);

typedef struct {
    Zone *zone;
    void *ptr;
    size_t size;
} action_ctx;

static void act_free(void *ctxv)
{
    action_ctx *c = (action_ctx *) ctxv;

    Zone_Free(c->zone, c->ptr);
}

static void act_shrink(void *ctxv)
{
    action_ctx *c = (action_ctx *) ctxv;

    Zone_Shrink(c->zone, c->ptr, c->size);
}

static void act_changetag(void *ctxv)
{
    action_ctx *c = (action_ctx *) ctxv;

    Zone_ChangeTag(c->zone, c->ptr, (uint32_t) c->size);
}

static void act_tag_zero(void *ctxv)
{
    action_ctx *c = (action_ctx *) ctxv;

    Zone_TagAlloc(c->zone, c->size, 0, NULL, "badtag");
}

static void act_purgable_no_owner(void *ctxv)
{
    action_ctx *c = (action_ctx *) ctxv;

    Zone_TagAlloc(c->zone, c->size, ZONE_TAG_RESOURCE, NULL, "noowner");
}

static void act_oom(void *ctxv)
{
    action_ctx *c = (action_ctx *) ctxv;

    Zone_Alloc(c->zone, c->size, "toobig");
}

static void act_reserve_late(void *ctxv)
{
    action_ctx *c = (action_ctx *) ctxv;

    Zone_Reserve(c->zone, "late", 1024u);
}

/* Returns 1 when `fn` trips a fatal whose message contains `needle`. */
static int expect_fatal(const char *needle, action_fn fn, void *ctx)
{
    int ok;

    fatal_msg[0] = '\0';
    fatal_armed = 1;
    if (setjmp(fatal_jmp) == 0) {
        fn(ctx);
        fatal_armed = 0;
        ok = 0;
    } else {
        fatal_armed = 0;
        ok = (strstr(fatal_msg, needle) != NULL);
    }
    if (!ok && verbose) {
        printf("   (expected fatal \"%s\", got \"%s\")\n", needle, fatal_msg);
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static ZoneBlock *block_of(void *user)
{
    return (ZoneBlock *) ((char *) user - ZONE_HEADER_SIZE);
}

/* Footer ZONEID lives at block + block->size - 4, i.e. past the user area. */
static uint32_t *footer_of(void *user)
{
    return (uint32_t *) ((char *) user + Zone_BlockSize(user) - ZONE_HEADER_SIZE - 4u);
}

static int aligned8(const void *p)
{
    return ((uintptr_t) p % ZONE_ALIGN) == 0;
}

static void fill(void *p, size_t n, int seed)
{
    unsigned char *b = (unsigned char *) p;
    size_t i;

    for (i = 0; i < n; i++) {
        b[i] = (unsigned char) ((i * 31u + (unsigned) seed) & 0xffu);
    }
}

static int verify(const void *p, size_t n, int seed)
{
    const unsigned char *b = (const unsigned char *) p;
    size_t i;

    for (i = 0; i < n; i++) {
        if (b[i] != (unsigned char) ((i * 31u + (unsigned) seed) & 0xffu)) {
            return 0;
        }
    }
    return 1;
}

static size_t dump_lines;

static void dump_emit(const char *line, void *ctx)
{
    (void) ctx;
    dump_lines++;
    if (verbose > 1) {
        printf("   %s\n", line);
    }
}

/* ------------------------------------------------------------------ */
/* 1. header layout                                                    */
/* ------------------------------------------------------------------ */

static void test_layout(void)
{
    section("layout — MemBlock header and size formula");
#if UINTPTR_MAX == 0xffffffffu
    CHECK(sizeof (ZoneBlock) == 40u, "ILP32 header must be 0x28, got %u",
          (unsigned) sizeof (ZoneBlock));
    /* (n + 0x33) & ~7, verbatim from 0x440382/0x440388: lea 0x33(%eax),%edi;
     * and $0xfffffff8,%edi. Note types/zone.md's prose says the minimum block is
     * 0x38; the instruction gives 0x30, and the port follows the instruction. */
    CHECK(ZONE_BLOCK_SIZE (0u) == 0x30u, "min block must be 0x30, got 0x%x",
          (unsigned) ZONE_BLOCK_SIZE (0u));
    CHECK(ZONE_BLOCK_SIZE (100u) == 0x90u, "(100+0x33)&~7 must be 0x90, got 0x%x",
          (unsigned) ZONE_BLOCK_SIZE (100u));
#else
    /* LP64: same field order, widened pointers (README PD-1). */
    CHECK(sizeof (ZoneBlock) == 56u, "LP64 header is 0x38, got %u",
          (unsigned) sizeof (ZoneBlock));
    CHECK(offsetof (ZoneBlock, size) == 0x00u && offsetof (ZoneBlock, tag) == 0x04u
          && offsetof (ZoneBlock, zoneId) == 0x08u,
          "size/tag/zoneId keep +0x00/+0x04/+0x08");
    CHECK(offsetof (ZoneBlock, next) > offsetof (ZoneBlock, zoneId)
          && offsetof (ZoneBlock, prev)
             == offsetof (ZoneBlock, next) + sizeof (void *)
          && offsetof (ZoneBlock, ownerSlot)
             == offsetof (ZoneBlock, prev) + sizeof (void *)
          && offsetof (ZoneBlock, name)
             == offsetof (ZoneBlock, ownerSlot) + sizeof (void *),
          "next/prev/ownerSlot/name keep their relative order");
    CHECK(ZONE_BLOCK_SIZE (0u) == 64u, "min block on LP64 is 0x40, got 0x%x",
          (unsigned) ZONE_BLOCK_SIZE (0u));
#endif
    CHECK(offsetof (ZoneBlock, name) + ZONE_NAME_CHARS == ZONE_HEADER_SIZE,
          "name[16] must end the header");
    CHECK(ZONE_BLOCK_SIZE (1u) == ZONE_BLOCK_SIZE (0u), "rounding must be monotonic");
    CHECK(ZONE_TAG_PURGABLE == 10u && ZONE_TAG_PERMANENT == 1u && ZONE_TAG_LEVEL == 5u,
          "tag classes pinned by zone-allocator.md §7");
    CHECK(ZONE_ID == 0x1d4a11u, "ZONEID");
}

/* ------------------------------------------------------------------ */
/* 2. create / destroy                                                 */
/* ------------------------------------------------------------------ */

static void test_create(void)
{
    Zone *z;
    ZoneStats st;
    char msg[128];

    section("create / destroy — MM_CreateMainZone 0x43fdc0 + MM_Init 0x43fe30");
    z = Zone_Create("main", 64u * 1024u);
    CHECK(z != NULL, "Zone_Create failed");
    if (z == NULL) {
        return;
    }
    CHECK(Zone_TotalSize(z) == 64u * 1024u, "totalSize %zu", Zone_TotalSize(z));
    CHECK(Zone_HeaderSize(z) % ZONE_ALIGN == 0u
          && Zone_HeaderSize(z) >= ZONE_HEADER_SIZE,
          "zone header is aligned and at least one block header (%zu)",
          Zone_HeaderSize(z));
    CHECK(strcmp (Zone_ZoneName(z), "main") == 0, "zone name \"%s\"", Zone_ZoneName(z));
    CHECK(Zone_Current() == z, "first zone becomes the current zone");
    CHECK(Zone_Avail(z, &st) == Zone_TotalSize(z) - Zone_HeaderSize(z),
          "a fresh zone is one free block");
    CHECK(st.freeBytes == Zone_TotalSize(z) - Zone_HeaderSize(z), "free stat");
    CHECK(st.purgableBytes == 0u, "purgable stat");
    CHECK(st.largestFreeBlock == Zone_TotalSize(z) - Zone_HeaderSize(z), "largest free");
    CHECK(st.largestContigFreeable == Zone_TotalSize(z) - Zone_HeaderSize(z),
          "largest contiguous freeable");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "fresh zone must verify: %s", msg);
    CHECK(Zone_Create("tiny", 16u) == NULL, "a zone too small for one block is refused");
    dump_lines = 0;
    Zone_Dump(z, dump_emit, NULL);
    CHECK(dump_lines >= 3u, "dump emits header + block + stats lines (%zu)", dump_lines);
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 3. alloc / free round trip                                          */
/* ------------------------------------------------------------------ */

static void test_roundtrip(void)
{
    Zone *z;
    ZoneStats before;
    ZoneStats after;
    void *p;
    char msg[128];

    section("alloc / free round trip — MM_Malloc 0x440220, MM_Free 0x440080");
    z = Zone_Create("roundtrip", 256u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    Zone_Avail(z, &before);
    p = Zone_Alloc(z, 100u, "roundtrip");
    CHECK(p != NULL, "alloc");
    if (p == NULL) {
        Zone_Destroy(z);
        Zone_SetCurrent(NULL);
        return;
    }
    CHECK(aligned8(p), "user pointer is 8-byte aligned (zone-allocator.md §9.5)");
    CHECK(Zone_ValidPointer(p), "ZONEID header written");
    CHECK(Zone_BlockTag(p) == ZONE_TAG_PERMANENT, "Zone_Alloc uses tag 1");
    CHECK(Zone_BlockSize(p) == ZONE_BLOCK_SIZE (100u), "block size = (100+hdr+4)&~7");
    CHECK(strcmp (Zone_TagName(p), "roundtrip") == 0, "tag name \"%s\"", Zone_TagName(p));
    Zone_Avail(z, &after);
    CHECK(before.freeBytes - after.freeBytes == (uint32_t) Zone_BlockSize(p),
          "free bytes dropped by exactly one block (%u -> %u)",
          before.freeBytes, after.freeBytes);
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap after alloc: %s", msg);

    fill(p, 100u, 7);
    CHECK(verify(p, 100u, 7), "user memory is usable and private");
    CHECK(*footer_of(p) == ZONE_ID, "footer ZONEID at block+size-4");

    Zone_Free(z, p);
    Zone_Avail(z, &after);
    CHECK(after.freeBytes == before.freeBytes, "free restores the arena (%u vs %u)",
          after.freeBytes, before.freeBytes);
    CHECK(block_of(p)->name[0] == ZONE_MARK_FREE, "freed block is marked '@'");
    CHECK(Zone_BlockTag(p) == ZONE_TAG_FREE, "freed block has tag 0");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap after free: %s", msg);
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 4. many small allocations                                           */
/* ------------------------------------------------------------------ */

#define MANY 512

static void test_many_small(void)
{
    Zone *z;
    ZoneStats st;
    void *p[MANY];
    size_t size[MANY];
    size_t i;
    size_t j;
    size_t done = 0;
    int dup = 0;
    char msg[128];

    section("many small allocations");
    z = Zone_Create("many", 1024u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    for (i = 0; i < MANY; i++) {
        size[i] = 1u + (i % 80u);
        p[i] = Zone_Alloc(z, size[i], "small");
        if (p[i] == NULL) {
            break;
        }
        done++;
        fill(p[i], size[i], (int) i);
        if (!aligned8(p[i])) {
            CHECK(0, "allocation %zu is not 8-byte aligned", i);
            break;
        }
    }
    CHECK(done == MANY, "all %d allocations succeeded (%zu)", MANY, done);
    for (i = 0; i < done; i++) {
        if (!verify(p[i], size[i], (int) i)) {
            CHECK(0, "allocation %zu was overwritten by a neighbour", i);
            break;
        }
    }
    for (i = 0; i < done; i++) {
        for (j = i + 1; j < done; j++) {
            if (p[i] == p[j]) {
                dup++;
            }
        }
    }
    CHECK(dup == 0, "no two live allocations share an address (%d duplicates)", dup);
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap under load: %s", msg);

    for (i = 0; i < done; i++) {
        Zone_Free(z, p[i]);
    }
    Zone_Avail(z, &st);
    CHECK(st.largestFreeBlock == Zone_TotalSize(z) - Zone_HeaderSize(z),
          "freeing everything coalesces back to one block (%u)", st.largestFreeBlock);
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap after mass free: %s", msg);
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 5. coalescing and splitting                                         */
/* ------------------------------------------------------------------ */

static void test_coalesce(void)
{
    Zone *z;
    ZoneStats st;
    void *a;
    void *b;
    void *c;
    void *d;
    void *e;
    char msg[128];

    section("free-then-coalesce — MM_Free 0x440080 bidirectional merge");
    z = Zone_Create("coalesce", 256u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    a = Zone_Alloc(z, 200u, "A");
    b = Zone_Alloc(z, 200u, "B");
    c = Zone_Alloc(z, 200u, "C");
    d = Zone_Alloc(z, 200u, "D");
    CHECK(a && b && c && d, "four allocations");
    if (!(a && b && c && d)) {
        Zone_Destroy(z);
        Zone_SetCurrent(NULL);
        return;
    }
    CHECK((char *) b - (char *) a == (ptrdiff_t) ZONE_BLOCK_SIZE (200u),
          "blocks are contiguous and sized (200+hdr+4)&~7");

    /* Structural checks: the arena's free tail is larger than any of these runs,
     * so ZoneStats.largestFreeBlock cannot show the merge. */
    Zone_Free(z, c);
    Zone_Free(z, a);
    CHECK(block_of(a)->tag == ZONE_TAG_FREE && block_of(a)->size == ZONE_BLOCK_SIZE (200u),
          "isolated free keeps its own size (%u)", block_of(a)->size);
    CHECK(block_of(c)->tag == ZONE_TAG_FREE && block_of(c)->size == ZONE_BLOCK_SIZE (200u),
          "isolated free keeps its own size (%u)", block_of(c)->size);
    CHECK(block_of(a)->next == block_of(b), "live block separates the two free runs");

    Zone_Free(z, b); /* b joins a behind it and c ahead of it */
    CHECK(block_of(a)->size == 3u * ZONE_BLOCK_SIZE (200u),
          "middle free block coalesces both ways into one run (%u)", block_of(a)->size);
    CHECK(block_of(a)->next == block_of(d), "merged run ends where the live block starts");
    CHECK(block_of(d)->prev == block_of(a), "merged run's successor links back to its head");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "no adjacent free blocks: %s", msg);

    e = Zone_Alloc(z, 64u, "E");
    CHECK(e != NULL, "alloc from the merged run");
    Zone_Free(z, d);
    Zone_Free(z, e);
    Zone_Avail(z, &st);
    CHECK(st.largestFreeBlock == Zone_TotalSize(z) - Zone_HeaderSize(z),
          "everything coalesces back (%u)", st.largestFreeBlock);
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "final heap: %s", msg);
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

static void test_split(void)
{
    Zone *z;
    ZoneStats st;
    void *keep_before;
    void *keep_after;
    void *big;
    void *small;
    ZoneBlock *tail;
    char msg[128];

    section("split — MM_TagMallocCore 0x440360 splits when slack > 0x40");
    z = Zone_Create("split", 256u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    /* Neighbours on both sides so freeing `big` cannot coalesce. */
    keep_before = Zone_Alloc(z, 64u, "keep_before");
    big = Zone_Alloc(z, 1000u, "big");
    keep_after = Zone_Alloc(z, 64u, "keep_after");
    CHECK(keep_before && big && keep_after, "allocations");
    Zone_Free(z, big);
    /* Structural check: the arena's free tail is bigger than this block, so the
     * ZoneStats largest-free figure cannot show that nothing coalesced. */
    CHECK(block_of(big)->tag == ZONE_TAG_FREE
          && block_of(big)->size == ZONE_BLOCK_SIZE (1000u),
          "freed block stays exactly its own size (%u)", block_of(big)->size);

    small = Zone_Alloc(z, 64u, "small");
    CHECK(small == big, "first-fit reuses the freed block");
    CHECK(Zone_BlockSize(small) == ZONE_BLOCK_SIZE (64u), "block is cut to the request");
    tail = (ZoneBlock *) ((char *) small - ZONE_HEADER_SIZE + ZONE_BLOCK_SIZE (64u));
    CHECK(tail->tag == ZONE_TAG_FREE, "split remainder is free");
    CHECK(tail->name[0] == ZONE_MARK_SPLIT, "split remainder is marked '*'");
    CHECK(tail->size == ZONE_BLOCK_SIZE (1000u) - ZONE_BLOCK_SIZE (64u),
          "remainder size is the slack (%u)", tail->size);
    CHECK(tail->zoneId == ZONE_ID, "split remainder carries ZONEID");
    CHECK(tail->ownerSlot == NULL, "split remainder has no owner");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap after split: %s", msg);

    Zone_Free(z, small);
    Zone_Free(z, keep_after);
    Zone_Free(z, keep_before);
    Zone_Avail(z, &st);
    CHECK(st.largestFreeBlock == Zone_TotalSize(z) - Zone_HeaderSize(z),
          "split blocks coalesce back into the arena (%u)", st.largestFreeBlock);
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap: %s", msg);
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 6. purge                                                            */
/* ------------------------------------------------------------------ */

#define NPURG 10

/* Zone_OnPurge: asked before each block goes, with all of them still whole. */
static void *g_purged[NPURG];
static int   g_purges, g_torn;

static void on_purge(void)
{
    int i, whole = 0;

    for (i = 0; i < NPURG; i++)
        whole += g_purged[i] != NULL && *(void **) g_purged[i] != NULL;
    g_torn += whole != NPURG - g_purges;
    g_purges++;
}

static void test_purge(void)
{
    Zone *z;
    ZoneStats st;
    void *owner[NPURG];
    void *pressure;
    int nulled = 0;
    int i;
    size_t purged;
    char msg[128];

    section("purge — purgable blocks destroyed under allocation pressure (§4.2)");
    z = Zone_Create("purge", 64u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    /* Ten 4 KiB purgable blocks leave less than the 32 KiB request needs, so the
     * allocation can only succeed by destroying purgables inline. */
    for (i = 0; i < NPURG; i++) {
        owner[i] = NULL;
        CHECK(Zone_TagAlloc(z, 4096u, ZONE_TAG_RESOURCE, &owner[i], "res") != NULL,
              "purgable alloc %d", i);
        CHECK(owner[i] != NULL, "owner slot %d was filled in", i);
    }
    Zone_Avail(z, &st);
    CHECK(st.purgableBytes >= NPURG * ZONE_BLOCK_SIZE (4096u),
          "purgable bytes are reported (%u)", st.purgableBytes);
    CHECK(st.freeBytes < ZONE_BLOCK_SIZE (32u * 1024u),
          "the request genuinely does not fit (%u free)", st.freeBytes);
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap: %s", msg);

    for (i = 0; i < NPURG; i++)
        g_purged[i] = &owner[i];
    g_purges = g_torn = 0;
    Zone_OnPurge(on_purge);
    pressure = Zone_Alloc(z, 32u * 1024u, "pressure");
    Zone_OnPurge(NULL);
    CHECK(pressure != NULL, "allocation succeeded by purging");
    for (i = 0; i < NPURG; i++) {
        if (owner[i] == NULL) {
            nulled++;
        }
    }
    CHECK(g_purges == nulled && g_torn == 0, "told before each one (%d/%d, %d late)",
          g_purges, nulled, g_torn);
    CHECK(nulled > 0, "purged blocks nulled their owner slots (%d/%d)", nulled, NPURG);
    CHECK(nulled < NPURG,
          "the purge is partial and cursor-relative, not a global sweep (%d/%d nulled)",
          nulled, NPURG);
    CHECK(Zone_ValidPointer(pressure), "the block that survived the purge is valid");
    CHECK(Zone_BlockTag(pressure) == ZONE_TAG_PERMANENT, "the pressure block is permanent");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap after inline purge: %s", msg);

    /* Zone_Purge is the explicit full sweep (README PD-6). */
    Zone_Free(z, pressure);
    for (i = 0; i < 4; i++) {
        owner[i] = NULL;
        Zone_TagAlloc(z, 1024u, ZONE_TAG_SURFACE, &owner[i], "surfcache");
    }
    purged = Zone_Purge(z);
    CHECK(purged >= 1u, "Zone_Purge freed the remaining purgables (%zu)", purged);
    Zone_Avail(z, &st);
    CHECK(st.purgableBytes == 0u, "nothing purgable is left (%u)", st.purgableBytes);
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap after Zone_Purge: %s", msg);
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 7. tag-scoped bulk free                                             */
/* ------------------------------------------------------------------ */

static void test_tagfree(void)
{
    Zone *z;
    void *lvl[3];
    void *perm[2];
    size_t freed;
    int i;
    char msg[128];

    section("Zone_TagFree — MM_FreeTag 0x440570, the level-change path");
    z = Zone_Create("tagfree", 256u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    for (i = 0; i < 3; i++) {
        lvl[i] = Zone_TagAlloc(z, 300u, ZONE_TAG_LEVEL, NULL, "Faces");
    }
    for (i = 0; i < 2; i++) {
        perm[i] = Zone_TagAlloc(z, 300u, ZONE_TAG_PERMANENT, NULL, "PC_Globals");
    }
    CHECK(lvl[0] && lvl[1] && lvl[2] && perm[0] && perm[1], "allocations");
    for (i = 0; i < 3; i++) {
        fill(lvl[i], 300u, i);
    }
    freed = Zone_TagFree(z, ZONE_TAG_LEVEL, ZONE_TAG_LEVEL);
    CHECK(freed == 3u, "MM_FreeTag(5,5) frees exactly the level blocks (%zu)", freed);
    for (i = 0; i < 2; i++) {
        CHECK(Zone_BlockTag(perm[i]) == ZONE_TAG_PERMANENT, "permanent block survives");
        CHECK(verify(perm[i], 0u, 0), "permanent block untouched");
    }
    CHECK(Zone_BlockTag(lvl[0]) == ZONE_TAG_FREE, "level block is free");
    CHECK(Zone_TagFree(z, ZONE_TAG_LEVEL, ZONE_TAG_LEVEL) == 0u,
          "a second pass frees nothing (tag 0 never matches)");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap after tag free: %s", msg);

    /* Zone_ChangeTag moves a block between classes (MM_ChangeTag 0x440b50). */
    Zone_ChangeTag(z, perm[0], ZONE_TAG_LEVEL);
    CHECK(Zone_BlockTag(perm[0]) == ZONE_TAG_LEVEL, "retag to level scope");
    CHECK(Zone_TagFree(z, ZONE_TAG_LEVEL, ZONE_TAG_LEVEL) == 1u, "retagged block is freed");
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 8. tag names                                                        */
/* ------------------------------------------------------------------ */

static void test_tag_names(void)
{
    Zone *z;
    void *a;
    void *b;
    void *c;

    section("tag names — 16-byte field, strncpy(...,0xf), truncation and collision (§7)");
    z = Zone_Create("names", 64u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    a = Zone_Alloc(z, 16u, "Faces");
    CHECK(strcmp (Zone_TagName(a), "Faces") == 0, "short name stored verbatim");
    b = Zone_Alloc(z, 16u, "ph actorpoolface vlist");
    CHECK(strcmp (Zone_TagName(b), "ph actorpoolfac") == 0,
          "22-char name truncates to 15 (\"%s\")", Zone_TagName(b));
    c = Zone_Alloc(z, 16u, "ph actorpoolface");
    CHECK(strcmp (Zone_TagName(c), "ph actorpoolfac") == 0,
          "16-char name truncates to the same 15 (\"%s\")", Zone_TagName(c));
    CHECK(strcmp (Zone_TagName(b), Zone_TagName(c)) == 0,
          "the documented collision is reproduced");
    CHECK(Zone_TagName(Zone_Alloc(z, 16u, NULL))[0] == '\0', "NULL name stores empty");
    CHECK(Zone_TagName(Zone_Alloc(z, 16u, ""))[0] == '\0', "empty name");
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 9. shrink                                                           */
/* ------------------------------------------------------------------ */

static void test_shrink(void)
{
    Zone *z;
    ZoneStats st;
    void *p;
    void *q;
    ZoneBlock *tail;
    char msg[128];

    section("Zone_Shrink — MM_Shrink 0x4404b0 split, '$' mark, non-fatal grow");
    z = Zone_Create("shrink", 256u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    p = Zone_Alloc(z, 1000u, "shrinkme");
    CHECK(p != NULL, "alloc");
    CHECK(Zone_BlockSize(p) == ZONE_BLOCK_SIZE (1000u), "block sized for 1000");
    last_log[0] = '\0';
    Zone_Shrink(z, p, 100u);
    CHECK(Zone_BlockSize(p) == ZONE_BLOCK_SIZE (100u), "shrunk to the rounded request");
    tail = (ZoneBlock *) ((char *) p - ZONE_HEADER_SIZE + ZONE_BLOCK_SIZE (100u));
    CHECK(tail->tag == ZONE_TAG_FREE, "shrink tail is free");
    CHECK(tail->name[0] == ZONE_MARK_MERGED,
          "tail coalesced with the following free block and is marked '$' (\"%s\")",
          tail->name);
    Zone_Avail(z, &st);
    CHECK(st.freeBytes == Zone_TotalSize(z) - Zone_HeaderSize(z) - ZONE_BLOCK_SIZE (100u),
          "the slack is available again (%u)", st.freeBytes);
    CHECK(*footer_of(p) == ZONE_ID, "footer rewritten at the new end");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap after shrink: %s", msg);

    /* Growing is a non-fatal log and leaves the block alone. */
    last_log[0] = '\0';
    Zone_Shrink(z, p, 1u << 20);
    CHECK(strstr(last_log, "MM_Shrink: newsize > oldsize") != NULL,
          "grow is a non-fatal warning (\"%s\")", last_log);
    CHECK(Zone_BlockSize(p) == ZONE_BLOCK_SIZE (100u), "block unchanged after a grow");

    /* Slack of 0x3f or less is not split off. */
    q = Zone_Alloc(z, 100u, "tiny");
    CHECK(q != NULL, "alloc tiny");
    Zone_Shrink(z, q, 96u);
    CHECK(Zone_BlockSize(q) == ZONE_BLOCK_SIZE (100u),
          "slack <= 0x3f is kept as internal fragmentation");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "heap: %s", msg);
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 10. fatal tripwires                                                 */
/* ------------------------------------------------------------------ */

static void test_tripwires(void)
{
    Zone *z;
    action_ctx ctx;
    void *p;
    char foreign[128];

    section("fatal tripwires — zone-allocator.md §8");
    z = Zone_Create("tripwires", 64u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    memset(foreign, 0, sizeof foreign);
    ctx.zone = z;
    ctx.size = 64u;

    /* Double free: MM_Free's "freed a freed pointer". */
    p = Zone_Alloc(z, 64u, "once");
    Zone_Free(z, p);
    ctx.ptr = p;
    CHECK(expect_fatal("MM_Free: freed a freed pointer", act_free, &ctx),
          "double free is fatal");

    /* Foreign pointer: MM_Free's ZONEID check. */
    ctx.ptr = foreign + 64;
    CHECK(expect_fatal("MM_Free: freed a pointer without ZONEID", act_free, &ctx),
          "freeing a non-zone pointer is fatal");

    /* Shrink checks. */
    ctx.ptr = p;
    ctx.size = 8u;
    CHECK(expect_fatal("MM_Shrink: shrank a freed pointer", act_shrink, &ctx),
          "shrinking a freed pointer is fatal");
    ctx.ptr = foreign + 64;
    CHECK(expect_fatal("MM_Shrink: shrank a pointer without ZONEID", act_shrink, &ctx),
          "shrinking a foreign pointer is fatal");

    /* Retag checks. */
    ctx.ptr = Zone_Alloc(z, 64u, "retag");
    ctx.size = ZONE_TAG_RESOURCE;
    CHECK(expect_fatal("MM_ChangeTag: an owner is required for purgable blocks",
                       act_changetag, &ctx),
          "purgable retag without an owner slot is fatal");
    ctx.ptr = foreign + 64;
    CHECK(expect_fatal("MM_ChangeTag: got a pointer without ZONEID", act_changetag, &ctx),
          "retag of a foreign pointer is fatal");

    /* tag 0 and purgable-without-owner at allocation. */
    ctx.size = 64u;
    CHECK(expect_fatal("MM_TagMalloc: tag 0 invalid", act_tag_zero, &ctx),
          "tag 0 is rejected");
    CHECK(expect_fatal("MM_Malloc: purgable block w/o user", act_purgable_no_owner, &ctx),
          "purgable allocation without an owner slot is fatal");

    /* Out of memory is fatal with the zone report. */
    ctx.size = 1u << 20;
    CHECK(expect_fatal("MM_Malloc:", act_oom, &ctx), "OOM is fatal");
    CHECK(strstr(fatal_msg, "FREE - failed on 1048576 bytes [toobig]") != NULL,
          "OOM report keeps the original last line");
    CHECK(strstr(fatal_msg, "Free") != NULL && strstr(fatal_msg, "Purgable") != NULL,
          "OOM report keeps the zone statistics block");
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 11. owner-slot nulling and the rescan flag                          */
/* ------------------------------------------------------------------ */

static void test_owner_and_rescan(void)
{
    Zone *z;
    void *slot = (void *) (uintptr_t) 0xdeadbeefu;
    void *p;
    void *a;
    void *b;
    void *c;

    section("owner slot and the rescan flag — DAT_0052819c (§5 note 2)");
    z = Zone_Create("owner", 128u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    p = Zone_TagAlloc(z, 128u, ZONE_TAG_RESOURCE, &slot, "res");
    CHECK(slot == p, "owner slot receives the user pointer");
    Zone_Free(z, p);
    CHECK(slot == NULL, "free nulls the owner slot (RES_GetData depends on this)");

    /*
     * Zone_Alloc honours the rescan flag and restarts at block 0, so it reuses
     * the freed head block; Zone_TagAlloc does not reset the cursor and so
     * allocates past it. The asymmetry is the original's and is reproduced.
     */
    a = Zone_Alloc(z, 100u, "A");
    b = Zone_Alloc(z, 100u, "B");
    Zone_Free(z, a);
    c = Zone_Alloc(z, 50u, "C");
    CHECK(c == a, "Zone_Alloc rescans from the first block and reuses the head");
    Zone_Free(z, c);
    Zone_Free(z, b);
    a = Zone_Alloc(z, 100u, "A2");
    b = Zone_Alloc(z, 100u, "B2");
    Zone_Free(z, a);
    c = Zone_TagAlloc(z, 50u, ZONE_TAG_PERMANENT, NULL, "C2");
    CHECK(c != a, "Zone_TagAlloc does not reset the cursor (fragmentation asymmetry)");
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 12. integrity walk                                                  */
/* ------------------------------------------------------------------ */

static void test_checkheap(void)
{
    Zone *z;
    void *p;
    uint32_t *footer;
    uint32_t saved;
    char msg[128];

    section("Zone_CheckHeap — the four assertions of MM_CheckHeap 0x440a60");
    z = Zone_Create("check", 128u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    p = Zone_Alloc(z, 64u, "footer");
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "clean heap: %s", msg);
    footer = footer_of(p);
    saved = *footer;
    *footer = 0u;
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 1, "overwritten footer is detected");
    CHECK(strstr(msg, "block overwrote sentinal") != NULL,
          "footer message keeps the original spelling (\"%s\")", msg);
    *footer = saved;
    CHECK(Zone_CheckHeap(z, msg, sizeof msg) == 0, "restored footer verifies: %s", msg);
    Zone_Destroy(z);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */
/* 13. reserved sub-zones                                              */
/* ------------------------------------------------------------------ */

static void test_reserve(void)
{
    Zone *parent;
    Zone *child;
    void *surfaceSlot;
    void *cp;
    void *pp;
    action_ctx ctx;
    char msg[128];

    section("Zone_Reserve — MM_Reserve 0x440010 + MM_InitZone 0x43fd60 (surface cache)");
    parent = Zone_Create("main", 256u * 1024u);
    CHECK(parent != NULL, "create parent");
    if (parent == NULL) {
        return;
    }
    child = Zone_Reserve(parent, "surfcache", 64u * 1024u);
    CHECK(child != NULL, "reserve");
    if (child == NULL) {
        Zone_Destroy(parent);
        Zone_SetCurrent(NULL);
        return;
    }
    CHECK(Zone_TotalSize(child) == 64u * 1024u, "sub-zone size %zu",
          Zone_TotalSize(child));
    CHECK(Zone_TotalSize(parent) == 192u * 1024u, "parent arena shrank by the reservation");
    CHECK(Zone_Reserved(parent) == 64u * 1024u, "reserve census (DAT_00528190)");
    CHECK(Zone_ReserveCount(parent) == 1u, "reserve count (DAT_00528198)");
    CHECK(Zone_Avail(child, NULL) == Zone_TotalSize(child) - Zone_HeaderSize(child),
          "sub-zone starts as one free block");
    /* A purgable tag requires an owner slot (zone-allocator.md §4.4), so the
     * surface cache hands one over just as RES_GetData's registration does. */
    surfaceSlot = NULL;
    cp = Zone_TagAlloc(child, 2048u, ZONE_TAG_SURFACE, &surfaceSlot, "surfcache");
    pp = Zone_Alloc(parent, 2048u, "PC_Globals");
    CHECK(cp != NULL && pp != NULL, "both zones allocate");
    CHECK(surfaceSlot == cp, "sub-zone owner slot was filled in");
    CHECK((char *) cp >= (char *) child
          && (char *) cp < (char *) child + Zone_TotalSize(child),
          "sub-zone allocation is inside the carved region");
    CHECK((char *) pp < (char *) child, "parent allocation is below the carved region");
    CHECK(Zone_CheckHeap(parent, msg, sizeof msg) == 0, "parent verifies: %s", msg);
    CHECK(Zone_CheckHeap(child, msg, sizeof msg) == 0, "sub-zone verifies: %s", msg);

    /* Reserving after the parent has been allocated from is fatal. */
    ctx.zone = parent;
    ctx.ptr = NULL;
    ctx.size = 0;
    CHECK(expect_fatal("Zone_Reserve: parent zone already allocated from",
                       act_reserve_late, &ctx), "late reserve is fatal");

    /* Destroying a sub-zone must not touch the parent's storage. */
    Zone_Destroy(child);
    CHECK(Zone_CheckHeap(parent, msg, sizeof msg) == 0,
          "parent survives child destroy: %s", msg);
    CHECK(Zone_ValidPointer(pp), "parent block still valid");
    Zone_Destroy(parent);
    Zone_SetCurrent(NULL);
}

/* ------------------------------------------------------------------ */

static void act_reserve_sz(void *ctxv)
{
    action_ctx *c = (action_ctx *) ctxv;

    Zone_Reserve(c->zone, "ovf", c->size);
}

static void test_overflow(void)
{
    Zone *z;
    action_ctx ctx;
    void *p;

    section("size-overflow guards — audit D1/D2: SIZE_MAX must not wrap to a zero-need split");
    z = Zone_Create("overflow", 64u * 1024u);
    CHECK(z != NULL, "create");
    if (z == NULL) {
        return;
    }
    ctx.zone = z;
    ctx.size = (size_t) -1;
    CHECK(expect_fatal("size overflow", act_oom, &ctx),
          "Zone_Alloc(SIZE_MAX) is caught by the guard");
    ctx.size = (size_t) -1;
    CHECK(expect_fatal("size overflow", act_reserve_sz, &ctx),
          "Zone_Reserve(SIZE_MAX) is caught by the guard");
    p = Zone_Alloc(z, 64u, "ovfshrink");
    CHECK(p != NULL, "alloc for shrink");
    ctx.ptr = p;
    ctx.size = (size_t) -1;
    last_log[0] = '\0';
    act_shrink(&ctx);
    CHECK(strstr(last_log, "new size overflow") != NULL,
          "Zone_Shrink(SIZE_MAX) logs and returns (non-fatal)");
    CHECK(Zone_BlockSize(p) == ZONE_BLOCK_SIZE (64u),
          "block unchanged after an overflow shrink");
}

int main(int argc, char **argv)
{
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-v") == 0) {
            verbose = 1;
        } else if (strcmp(argv[i], "-vv") == 0) {
            verbose = 2;
        }
    }
    Zone_SetFatalHandler(fatal_hook);
    Zone_SetLogHandler(log_hook);

    test_layout();
    test_create();
    test_roundtrip();
    test_many_small();
    test_coalesce();
    test_split();
    test_purge();
    test_tagfree();
    test_tag_names();
    test_shrink();
    test_tripwires();
    test_overflow();
    test_owner_and_rescan();
    test_checkheap();
    test_reserve();

    printf("zone tests: %d checks, %d failures — %s\n", checks_total, checks_failed,
           checks_failed == 0 ? "PASS" : "FAIL");
    return checks_failed == 0 ? 0 : 1;
}
