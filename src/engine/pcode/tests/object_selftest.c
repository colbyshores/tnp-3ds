/*
 * object_selftest.c — synthetic, asset-less validation of the `.RPC` object
 * loader (src/engine/pcode/object.c). No game data is read: every object here is
 * built in memory, including deliberately broken ones, so the loader's rejection
 * paths are exercised without a pack.
 *
 *   make check
 *
 * The happy-path fixture mirrors the shipped layout exactly (pcode, then a string
 * heap tiled to the info table, then the six sub-tables closing at EOF) so the
 * closure arithmetic is proven on a small image whose numbers can be checked by
 * hand. The builder records the offset of every field a case patches, so no case
 * hardcodes a hand-counted record size.
 *
 * Provenance: original.
 */
#include "object.h"

#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_fails;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_fails++;                                                       \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
        }                                                                    \
    } while (0)

#define CHECK_EQ(a, b)                                                       \
    do {                                                                     \
        unsigned long long va_ = (unsigned long long)(a);                    \
        unsigned long long vb_ = (unsigned long long)(b);                    \
        g_checks++;                                                          \
        if (va_ != vb_) {                                                    \
            g_fails++;                                                       \
            printf("FAIL %s:%d  %s == %s (%llu vs %llu)\n", __FILE__,       \
                   __LINE__, #a, #b, va_, vb_);                             \
        }                                                                    \
    } while (0)

/* ------------------------------------------------------------------ */
/* Fixture builder                                                     */
/* ------------------------------------------------------------------ */

#define MAXOBJ 4096

typedef struct Buf {
    uint8_t d[MAXOBJ];
    size_t  n;
} Buf;

static void b_u8(Buf *b, uint8_t v) { b->d[b->n++] = v; }
static void b_u16(Buf *b, uint16_t v)
{
    b_u8(b, (uint8_t)(v & 0xffu));
    b_u8(b, (uint8_t)(v >> 8));
}
static void b_u32(Buf *b, uint32_t v)
{
    b_u8(b, (uint8_t)(v & 0xffu));
    b_u8(b, (uint8_t)((v >> 8) & 0xffu));
    b_u8(b, (uint8_t)((v >> 16) & 0xffu));
    b_u8(b, (uint8_t)((v >> 24) & 0xffu));
}
static void b_str(Buf *b, const char *s)
{
    size_t i;

    for (i = 0; s[i] != '\0'; i++) {
        b_u8(b, (uint8_t)s[i]);
    }
    b_u8(b, 0u);
}
static void b_pad(Buf *b, size_t n)
{
    while (n-- > 0u) {
        b_u8(b, 0x2eu); /* filler bytecode; content is irrelevant here */
    }
}
static void patch_u32(Buf *b, size_t at, uint32_t v)
{
    b->d[at] = (uint8_t)(v & 0xffu);
    b->d[at + 1u] = (uint8_t)((v >> 8) & 0xffu);
    b->d[at + 2u] = (uint8_t)((v >> 16) & 0xffu);
    b->d[at + 3u] = (uint8_t)((v >> 24) & 0xffu);
}
static void patch_u16(Buf *b, size_t at, uint16_t v)
{
    b->d[at] = (uint8_t)(v & 0xffu);
    b->d[at + 1u] = (uint8_t)(v >> 8);
}

/* Everything a test case needs to know about the fixture, recorded while it is
 * built rather than counted by hand afterwards. */
typedef struct Fixture {
    uint32_t infoOffset;
    uint32_t heapStart;
    uint32_t strNull;       /* string 0 -> "NULL"  */
    uint32_t strSource;     /* string 1 -> "ai.s"  */
    uint32_t strHello;      /* string 2 -> "hello" */
    uint32_t codeAddrA;     /* service "Start", routine "think" */
    uint32_t codeAddrB;     /* service "Stop"                   */
    size_t   offServices;   /* the serviceCount field           */
    size_t   offFirstSvcAddr;
    size_t   offFirstSvcField2;
    size_t   offFirstNatType;
    size_t   offStrings;    /* the first string offset          */
} Fixture;

/*
 * Layout produced (all offsets base-relative, as the format is):
 *   0x00 header (magic, major 2, minor, infoOffset)
 *   0x14 16 bytes of pcode          codeAddrA = 0x14, codeAddrB = 0x1c
 *   ....   string heap "NULL","ai.s","hello", tiled with no slack
 *   info:  services 2, routines 2, prims 2, nats 2, entsize, globals 3,
 *          strings 3 + 3 offsets      -> ends exactly at EOF
 */
static size_t build(Buf *b, Fixture *f, uint32_t minor, uint32_t entsize)
{
    memset(b, 0, sizeof *b);
    b_str(b, OBJECT_MAGIC);
    b_u32(b, 2u);
    b_u32(b, minor);
    b_u32(b, 0u);                    /* infoOffset, patched at the end */

    f->codeAddrA = OBJECT_HEADER_SIZE;
    f->codeAddrB = OBJECT_HEADER_SIZE + 8u;
    b_pad(b, 16u);

    f->heapStart = (uint32_t)b->n;
    f->strNull = (uint32_t)b->n;   b_str(b, "NULL");
    f->strSource = (uint32_t)b->n; b_str(b, "ai.s");
    f->strHello = (uint32_t)b->n;  b_str(b, "hello");

    f->infoOffset = (uint32_t)b->n;
    patch_u32(b, 0x10u, f->infoOffset);

    f->offServices = b->n;
    b_u32(b, 2u);
    f->offFirstSvcAddr = b->n + 6u;  /* after "Start\0" */
    f->offFirstSvcField2 = f->offFirstSvcAddr + 4u;
    b_str(b, "Start"); b_u32(b, f->codeAddrA); b_u16(b, 1u);
    b_str(b, "Stop");  b_u32(b, f->codeAddrB); b_u16(b, 1u);

    b_u32(b, 2u);
    b_str(b, "think");  b_u32(b, f->codeAddrA); b_u16(b, 1u);
    b_str(b, "nocode"); b_u32(b, OBJECT_CODEADDR_NONE); b_u16(b, 0u);

    b_u32(b, 2u);
    b_str(b, "print"); b_u16(b, 0xffffu); b_u8(b, 1u);
    b_str(b, "rand");  b_u16(b, 0xfffeu); b_u8(b, 0u);

    b_u32(b, 2u);
    f->offFirstNatType = b->n + 6u;  /* after "skill\0" */
    b_str(b, "skill"); b_u8(b, OBJECT_VTYPE_INT);
    b_str(b, "name");  b_u8(b, OBJECT_VTYPE_STRING);

    b_u32(b, entsize);
    b_u32(b, 3u);
    b_u32(b, 3u);
    f->offStrings = b->n;
    b_u32(b, f->strNull);
    b_u32(b, f->strSource);
    b_u32(b, f->strHello);

    return b->n;
}

/* ------------------------------------------------------------------ */
/* Cases                                                               */
/* ------------------------------------------------------------------ */

static void test_happy_path(void)
{
    Buf            b;
    Fixture        f;
    size_t         len = build(&b, &f, OBJECT_MINOR_PREFERRED,
                               OBJECT_ENTITY_SIZE_ENGINE);
    PcodeObject   *o = NULL;
    ObjectWarnings w;
    char           desc[256];

    CHECK_EQ(Object_Load(b.d, len, &o, &w), (int)OBJECT_OK);
    CHECK(o != NULL);
    if (o == NULL) {
        return;
    }

    CHECK_EQ(w.minorMismatch, 0);
    CHECK_EQ(w.entitySizeMismatch, 0);
    CHECK_EQ(w.trailingBytes, 0);
    CHECK_EQ(w.unknownNatType, 0);
    CHECK_EQ(w.unresolvableSource, 0);
    CHECK_EQ(strlen(w.text), 0u);

    CHECK_EQ(o->majorVersion, 2u);
    CHECK_EQ(o->minorVersion, OBJECT_MINOR_PREFERRED);
    CHECK_EQ(o->infoOffset, f.infoOffset);
    CHECK_EQ(o->entitySize, OBJECT_ENTITY_SIZE_ENGINE);
    CHECK_EQ(Object_ServiceCount(o), 2u);
    CHECK_EQ(Object_RoutineCount(o), 2u);
    CHECK_EQ(Object_PrimCount(o), 2u);
    CHECK_EQ(Object_NatCount(o), 2u);
    CHECK_EQ(Object_GlobalCount(o), 3u);
    CHECK_EQ(Object_StringCount(o), 3u);

    /* The tables close on EOF and the regions tile the object. */
    CHECK_EQ(o->consumed, len);
    CHECK_EQ(o->blobSize, len);
    CHECK(o->code == o->blob + OBJECT_HEADER_SIZE);
    CHECK_EQ(o->codeSize, f.heapStart - OBJECT_HEADER_SIZE);
    CHECK(o->stringHeap == o->blob + f.heapStart);
    CHECK_EQ(o->stringHeapSize, f.infoOffset - f.heapStart);
    CHECK_EQ(OBJECT_HEADER_SIZE + o->codeSize + o->stringHeapSize, o->infoOffset);

    /* Records. */
    CHECK(strcmp(o->services[0].name, "Start") == 0);
    CHECK_EQ(o->services[0].codeAddr, f.codeAddrA);
    CHECK_EQ(o->services[0].field2, 1u);
    CHECK_EQ(o->services[0].aux, 0u);
    CHECK(strcmp(Object_SourceFile(o, &o->services[0]), "ai.s") == 0);
    CHECK(strcmp(o->routines[1].name, "nocode") == 0);
    CHECK_EQ(o->routines[1].codeAddr, OBJECT_CODEADDR_NONE);
    /* field2=0 means no source file recorded -> the CONTRACT returns NULL
     * (object.h), not the literal "NULL" string (audit: the old assertion
     * encoded the contract violation). */
    CHECK(Object_SourceFile(o, &o->routines[1]) == NULL);
    /* a Prim/Nat is not a source record at all -> always NULL */
    CHECK(Object_SourceFile(o, &o->prims[0]) == NULL);
    CHECK_EQ(o->prims[0].codeAddr, 0u);
    CHECK_EQ(o->prims[0].field2, 0xffffu);
    CHECK_EQ(o->prims[0].aux, 1u);
    CHECK_EQ(o->nats[0].aux, OBJECT_VTYPE_INT);
    CHECK_EQ(o->nats[1].aux, OBJECT_VTYPE_STRING);
    /* Names and strings point into the caller's blob, not into a copy. */
    CHECK(o->services[0].name == (const char *)b.d + f.infoOffset + 4u);
    CHECK(Object_String(o, 1) == (const char *)b.d + f.strSource);

    /* Generic table access. */
    CHECK(Object_Table(o, OBJECT_TABLE_SERVICES, NULL) == o->services);
    CHECK_EQ(Object_TableCount(o, OBJECT_TABLE_ROUTINES), 2u);
    CHECK(Object_Table(o, OBJECT_TABLE_GLOBALS, NULL) == NULL);
    CHECK_EQ(Object_TableCount(o, OBJECT_TABLE_GLOBALS), 3u);
    CHECK_EQ(Object_TableCount(o, OBJECT_TABLE_STRINGS), 3u);
    CHECK_EQ(Object_TableCount(o, (object_table)99), 0u);
    CHECK(Object_Table(NULL, OBJECT_TABLE_SERVICES, NULL) == NULL);

    /* Strings, including the service names appended after the heap strings. */
    CHECK(strcmp(Object_String(o, 0), "NULL") == 0);
    CHECK(strcmp(Object_String(o, 1), "ai.s") == 0);
    CHECK(strcmp(Object_String(o, 2), "hello") == 0);
    CHECK(strcmp(Object_String(o, 3), "Start") == 0);
    CHECK(strcmp(Object_String(o, 4), "Stop") == 0);
    CHECK(Object_String(o, 5) == NULL);
    CHECK(Object_String(o, -1) == NULL);
    CHECK(Object_String(NULL, 0) == NULL);
    CHECK(Object_StringIndex(o, "hello") == 2);
    CHECK(Object_StringIndex(o, "HELLO") == 2);
    CHECK(Object_StringIndex(o, "Start") == 3);
    CHECK(Object_StringIndex(o, "missing") == 0);
    CHECK(Object_StringIndex(NULL, "hello") == 0);
    CHECK_EQ(Object_StringOffset(o, 1), f.strSource);
    CHECK_EQ(Object_StringOffset(o, 99), 0u);

    /* The code seam never leaves the blob. */
    {
        size_t         avail = 0u;
        const uint8_t *p = Object_CodeAt(o, f.codeAddrA, &avail);

        CHECK(p == o->code);
        CHECK_EQ(avail, o->codeSize);
        CHECK_EQ(avail, f.heapStart - f.codeAddrA);
        /* The seam stops at the string heap, not at the info table. */
        CHECK(Object_CodeAt(o, f.heapStart, &avail) == NULL);
        CHECK_EQ(avail, 0u);
        CHECK(Object_CodeAt(o, f.heapStart - 1u, &avail) != NULL);
        CHECK_EQ(avail, 1u);
        CHECK(Object_CodeAt(o, o->infoOffset, NULL) == NULL);
        CHECK(Object_CodeAt(o, OBJECT_CODEADDR_NONE, NULL) == NULL);
        CHECK(Object_CodeAt(o, 0u, NULL) == NULL);
        CHECK(Object_CodeAt(NULL, 0u, &avail) == NULL);
        CHECK_EQ(avail, 0u);
    }

    CHECK(Object_Describe(o, desc, sizeof desc) == desc);
    CHECK(strstr(desc, "major 2.17") != NULL);
    CHECK(strstr(desc, "services:2") != NULL);
    CHECK(strstr(desc, "globals:3") != NULL);

    Object_Free(o);
    Object_Free(NULL);
}

static void test_lookup(void)
{
    Buf            b;
    Fixture        f;
    size_t         len = build(&b, &f, OBJECT_MINOR_PREFERRED,
                               OBJECT_ENTITY_SIZE_ENGINE);
    PcodeObject   *o = NULL;

    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_OK);
    if (o == NULL) {
        return;
    }

    /* Case-insensitive, like the retail __strcmpi scans. */
    CHECK(Object_FindService(o, "Start") == &o->services[0]);
    CHECK(Object_FindService(o, "START") == &o->services[0]);
    CHECK(Object_FindService(o, "stop") == &o->services[1]);
    CHECK(Object_FindService(o, "nope") == NULL);
    CHECK(Object_FindService(o, "") == NULL);
    CHECK(Object_FindService(o, NULL) == NULL);
    CHECK(Object_FindService(NULL, "Start") == NULL);
    CHECK_EQ(Object_IndexOfService(o, "Stop"), 1);
    CHECK_EQ(Object_IndexOfService(o, "nope"), -1);

    CHECK(Object_FindRoutine(o, "THINK") == &o->routines[0]);
    CHECK(Object_FindPrim(o, "PRINT") == &o->prims[0]);
    CHECK_EQ(Object_IndexOfPrim(o, "rand"), 1);
    CHECK(Object_FindNat(o, "Skill") == &o->nats[0]);
    CHECK_EQ(Object_IndexOfNat(o, "name"), 1);
    CHECK_EQ(Object_IndexOfRoutine(o, "nocode"), 1);
    CHECK_EQ(Object_IndexOfService(NULL, "Start"), -1);

    /* By address. */
    CHECK(Object_FindServiceByAddr(o, f.codeAddrA) == &o->services[0]);
    CHECK(Object_FindServiceByAddr(o, f.codeAddrB) == &o->services[1]);
    CHECK(Object_FindServiceByAddr(o, 0x1000u) == NULL);
    CHECK(Object_FindRoutineByAddr(o, f.codeAddrA) == &o->routines[0]);
    /* The codeless routine must not claim address 0xffffffff. */
    CHECK(Object_FindRoutineByAddr(o, OBJECT_CODEADDR_NONE) == NULL);

    /* Nearest-preceding symbolication, as the retail whatis command computes. */
    CHECK(Object_RoutineContaining(o, f.codeAddrA) == &o->routines[0]);
    CHECK(Object_RoutineContaining(o, f.codeAddrA + 4u) == &o->routines[0]);
    CHECK(Object_RoutineContaining(o, f.codeAddrA - 1u) == NULL);
    CHECK(Object_RoutineContaining(o, OBJECT_CODEADDR_NONE) == NULL);

    /* Prim identity. */
    CHECK(Object_FindPrimByIdentity(o, 0xffffu) == &o->prims[0]);
    CHECK(Object_FindPrimByIdentity(o, 0xfffeu) == &o->prims[1]);
    CHECK(Object_FindPrimByIdentity(o, 0xfffdu) == NULL);

    Object_Free(o);
}

static void test_duplicate_names(void)
{
    Buf         b;
    PcodeObject *o = NULL;

    /*
     * DEFAULT.RPC really does contain case-variant duplicates — services
     * "Rhoid" (140) / "RHOID" (158), routines "Rhoid_Init" / "RHOID_Init" and
     * "RhoidAI" / "RHOIDAI" — and the retail compare is __strcmpi, so the first
     * record in table order wins for every spelling. Reproduce that here rather
     * than relying on the shipped pack.
     */
    memset(&b, 0, sizeof b);
    b_str(&b, OBJECT_MAGIC);
    b_u32(&b, 2u);
    b_u32(&b, OBJECT_MINOR_PREFERRED);
    b_u32(&b, 0u);
    b_pad(&b, 16u);                       /* code at 0x14 and 0x1c */
    {
        uint32_t strNull = (uint32_t)b.n; /* the heap starts right after it */
        uint32_t info;

        b_str(&b, "NULL");
        info = (uint32_t)b.n;
        patch_u32(&b, 0x10u, info);
        b_u32(&b, 2u);
        b_str(&b, "Rhoid"); b_u32(&b, 0x14u); b_u16(&b, 0u);
        b_str(&b, "RHOID"); b_u32(&b, 0x1cu); b_u16(&b, 0u);
        b_u32(&b, 0u);                    /* routines */
        b_u32(&b, 0u);                    /* prims    */
        b_u32(&b, 0u);                    /* nats     */
        b_u32(&b, OBJECT_ENTITY_SIZE_ENGINE);
        b_u32(&b, 0u);                    /* globals */
        b_u32(&b, 1u);                    /* strings */
        b_u32(&b, strNull);
    }

    CHECK_EQ(Object_Load(b.d, b.n, &o, NULL), (int)OBJECT_OK);
    if (o == NULL) {
        return;
    }
    CHECK_EQ(Object_ServiceCount(o), 2u);
    CHECK(Object_FindService(o, "Rhoid") == &o->services[0]);
    CHECK(Object_FindService(o, "RHOID") == &o->services[0]);
    CHECK(Object_FindService(o, "rHOiD") == &o->services[0]);
    CHECK_EQ(Object_IndexOfService(o, "RHOID"), 0);
    Object_Free(o);
}

static void test_header_errors(void)
{
    Buf            b;
    Fixture        f;
    size_t         len = build(&b, &f, OBJECT_MINOR_PREFERRED,
                               OBJECT_ENTITY_SIZE_ENGINE);
    PcodeObject   *o = NULL;

    CHECK_EQ(Object_Load(NULL, len, &o, NULL), (int)OBJECT_ERR_NULL);
    CHECK_EQ(Object_Load(b.d, len, NULL, NULL), (int)OBJECT_ERR_NULL);
    CHECK_EQ(Object_Load(NULL, 0u, &o, NULL), (int)OBJECT_ERR_NULL);
    CHECK_EQ(Object_Load(b.d, OBJECT_HEADER_SIZE - 1u, &o, NULL),
             (int)OBJECT_ERR_SHORT);

    b.d[0] = 'X';
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_MAGIC);
    b.d[0] = 'R';
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_OK);
    Object_Free(o);
    o = NULL;

    /* The NUL that terminates the magic is part of the 8-byte compare. */
    b.d[7] = 'Z';
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_MAGIC);
    b.d[7] = 0;

    patch_u32(&b, 8u, 3u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_VERSION);
    patch_u32(&b, 8u, 1u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_VERSION);
    patch_u32(&b, 8u, 2u);

    patch_u32(&b, 0x10u, (uint32_t)len);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    patch_u32(&b, 0x10u, 0u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    patch_u32(&b, 0x10u, OBJECT_HEADER_SIZE - 1u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    patch_u32(&b, 0x10u, f.infoOffset);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_OK);
    Object_Free(o);
    o = NULL;
}

static void test_truncation(void)
{
    Buf          b;
    Fixture      f;
    size_t       len = build(&b, &f, OBJECT_MINOR_PREFERRED,
                             OBJECT_ENTITY_SIZE_ENGINE);
    PcodeObject *o = NULL;
    size_t       cut;
    int          before = g_fails;

    /* No truncation of a valid object may load: each one has to be caught, and
     * none may read past `cut` (the ASan build proves the second half). */
    for (cut = OBJECT_HEADER_SIZE; cut < len; cut++) {
        Buf t;

        memcpy(&t, &b, sizeof t);
        if (Object_Load(t.d, cut, &o, NULL) == OBJECT_OK) {
            g_fails++;
            printf("FAIL truncated to %lu loaded as OK (consumed %lu)\n",
                   (unsigned long)cut, (unsigned long)o->consumed);
            Object_Free(o);
            o = NULL;
        }
    }
    g_checks += (int)(len - OBJECT_HEADER_SIZE);
    CHECK(g_fails == before);

    /* An absurd count is rejected before it can drive a huge allocation. */
    patch_u32(&b, f.offServices, 0x0fffffffu);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_TRUNCATED);

    /* A name whose terminator is missing must not walk off the image. Blank
     * every NUL from the first service name to EOF (the count field is already
     * read by then, so the failure is the name scan, not the count bound). */
    (void)build(&b, &f, OBJECT_MINOR_PREFERRED, OBJECT_ENTITY_SIZE_ENGINE);
    {
        size_t i;
        int    found = 0;

        for (i = f.offServices + 4u; i < len; i++) {
            if (b.d[i] == 0u) {
                b.d[i] = 'q';
                found = 1;
            }
        }
        CHECK(found);
    }
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_TRUNCATED);
}

static void test_range_errors(void)
{
    Buf            b;
    Fixture        f;
    size_t         len = build(&b, &f, OBJECT_MINOR_PREFERRED,
                               OBJECT_ENTITY_SIZE_ENGINE);
    PcodeObject   *o = NULL;

    /* A code address must lie in [OBJECT_HEADER_SIZE, stringHeap). */
    patch_u32(&b, f.offFirstSvcAddr, f.infoOffset);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    patch_u32(&b, f.offFirstSvcAddr, f.heapStart);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    patch_u32(&b, f.offFirstSvcAddr, 0u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    patch_u32(&b, f.offFirstSvcAddr, OBJECT_HEADER_SIZE - 1u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    /* The last byte of the code region is fine. */
    patch_u32(&b, f.offFirstSvcAddr, f.heapStart - 1u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_OK);
    Object_Free(o);
    o = NULL;

    /* OBJECT_CODEADDR_NONE is allowed even though it is past everything — the
     * fixture's "nocode" routine uses it, and so does DEFAULT.RPC. */
    len = build(&b, &f, OBJECT_MINOR_PREFERRED, OBJECT_ENTITY_SIZE_ENGINE);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_OK);
    CHECK_EQ(o->routines[1].codeAddr, OBJECT_CODEADDR_NONE);
    Object_Free(o);
    o = NULL;

    /* String offsets must land inside the heap and terminate before infoOffset. */
    patch_u32(&b, f.offStrings, f.infoOffset);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    patch_u32(&b, f.offStrings, 0u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    patch_u32(&b, f.offStrings, OBJECT_HEADER_SIZE - 1u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
    /* A string that would run past the heap has no terminator to stop on. */
    b.d[f.infoOffset - 1u] = 'x'; /* the heap's last NUL, so nothing terminates */
    patch_u32(&b, f.offStrings, f.infoOffset - 1u);
    CHECK_EQ(Object_Load(b.d, len, &o, NULL), (int)OBJECT_ERR_RANGE);
}

static void test_warnings(void)
{
    Buf            b;
    Fixture        f;
    size_t         len;
    PcodeObject   *o = NULL;
    ObjectWarnings w;

    /* minor 1 (DEFAULT.RPC's version) and entsize != 444: warn, still load. */
    len = build(&b, &f, 1u, 332u);
    CHECK_EQ(Object_Load(b.d, len, &o, &w), (int)OBJECT_OK);
    CHECK(o != NULL);
    if (o != NULL) {
        CHECK_EQ(w.minorMismatch, 1);
        CHECK_EQ(w.entitySizeMismatch, 1);
        CHECK(w.text[0] != '\0');
        /* Both findings are reported, in retail's own wording. */
        CHECK(strstr(w.text, "WARNING: Old object file (2.1) != (2.17)") != NULL);
        CHECK(strstr(w.text, "entsize is 332, actual is 444") != NULL);
        CHECK_EQ(o->minorVersion, 1u);
        Object_Free(o);
        o = NULL;
    }

    /* Trailing bytes after the last table. */
    len = build(&b, &f, OBJECT_MINOR_PREFERRED, OBJECT_ENTITY_SIZE_ENGINE);
    b_u32(&b, 0u);
    CHECK_EQ(Object_Load(b.d, b.n, &o, &w), (int)OBJECT_OK);
    if (o != NULL) {
        CHECK_EQ(w.trailingBytes, 1);
        CHECK_EQ(o->consumed, len);
        CHECK_EQ(o->blobSize, len + 4u);
        Object_Free(o);
        o = NULL;
    }

    /* A nat type outside VTYPE_VOID..VTYPE_ENTITY. */
    len = build(&b, &f, OBJECT_MINOR_PREFERRED, OBJECT_ENTITY_SIZE_ENGINE);
    CHECK(f.offFirstNatType < len);
    b.d[f.offFirstNatType] = 9u;
    CHECK_EQ(Object_Load(b.d, len, &o, &w), (int)OBJECT_OK);
    if (o != NULL) {
        CHECK_EQ(w.unknownNatType, 1);
        CHECK_EQ(o->nats[0].aux, 9u);
        Object_Free(o);
        o = NULL;
    }

    /* A source-file index that does not resolve. */
    len = build(&b, &f, OBJECT_MINOR_PREFERRED, OBJECT_ENTITY_SIZE_ENGINE);
    patch_u16(&b, f.offFirstSvcField2, 0xffffu);
    CHECK_EQ(Object_Load(b.d, len, &o, &w), (int)OBJECT_OK);
    if (o != NULL) {
        CHECK_EQ(w.unresolvableSource, 1);
        CHECK(Object_SourceFile(o, &o->services[0]) == NULL);
        Object_Free(o);
        o = NULL;
    }
}

static void test_empty_tables(void)
{
    Buf         b;
    PcodeObject *o = NULL;
    ObjectWarnings w;
    uint32_t    info;

    memset(&b, 0, sizeof b);
    b_str(&b, OBJECT_MAGIC);
    b_u32(&b, 2u);
    b_u32(&b, OBJECT_MINOR_PREFERRED);
    b_u32(&b, 0u);
    b_pad(&b, 8u);
    info = (uint32_t)b.n;
    patch_u32(&b, 0x10u, info);
    b_u32(&b, 0u);                              /* services */
    b_u32(&b, 0u);                              /* routines */
    b_u32(&b, 0u);                              /* prims    */
    b_u32(&b, 0u);                              /* nats     */
    b_u32(&b, OBJECT_ENTITY_SIZE_ENGINE);       /* entsize  */
    b_u32(&b, 0u);                              /* globals  */
    b_u32(&b, 0u);                              /* strings  */

    CHECK_EQ(Object_Load(b.d, b.n, &o, &w), (int)OBJECT_OK);
    if (o != NULL) {
        CHECK_EQ(Object_ServiceCount(o), 0u);
        CHECK_EQ(Object_StringCount(o), 0u);
        CHECK_EQ(o->codeSize, info - OBJECT_HEADER_SIZE);
        CHECK_EQ(o->stringHeapSize, 0u);
        CHECK_EQ(o->consumed, b.n);
        CHECK_EQ(w.trailingBytes, 0);
        CHECK_EQ(w.minorMismatch, 0);
        CHECK(Object_String(o, 0) == NULL);
        CHECK(Object_FindService(o, "anything") == NULL);
        Object_Free(o);
    }
}

static void test_text_helpers(void)
{
    int i;

    CHECK(Object_StatusText(OBJECT_OK) != NULL);
    CHECK(Object_StatusText(OBJECT_ERR_MEMORY) != NULL);
    CHECK(Object_StatusText((object_result)-99) != NULL);
    CHECK(strcmp(Object_StatusText(OBJECT_ERR_MAGIC),
                  "not a valid pcode object file") == 0);
    for (i = 0; i < (int)OBJECT_TABLE_COUNT; i++) {
        CHECK(Object_TableName((object_table)i) != NULL);
        CHECK(Object_TableName((object_table)i)[0] != '\0');
    }
    CHECK(strcmp(Object_TableName(OBJECT_TABLE_PRIMS), "Primaries") == 0);
    CHECK(Object_Describe(NULL, NULL, 0u) == NULL);
    {
        char tiny[4];
        tiny[0] = 'x';
        CHECK(Object_Describe(NULL, tiny, sizeof tiny) == tiny);
        CHECK(strcmp(tiny, "(no") == 0); /* truncated, still terminated */
    }
}

int main(void)
{
    test_happy_path();
    test_lookup();
    test_duplicate_names();
    test_header_errors();
    test_truncation();
    test_range_errors();
    test_warnings();
    test_empty_tables();
    test_text_helpers();

    printf("pcode object selftest: %d checks, %d failures — %s\n",
           g_checks, g_fails, g_fails == 0 ? "PASS" : "FAIL");
    return g_fails == 0 ? 0 : 1;
}
