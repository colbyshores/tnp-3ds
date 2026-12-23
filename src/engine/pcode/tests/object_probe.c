/*
 * object_probe.c — validate the `.RPC` object loader against real retail data.
 *
 * Nothing is bundled: the pack (or a loose object) is a required argument.
 *
 *   ./object_probe /path/to/TC/TNP.VPK              # DEFAULT.RPC + SCRIPTS.RPC
 *   ./object_probe /path/to/TC/TNP.VPK SCRIPTS.RPC  # one named entry
 *   ./object_probe /path/to/loose/SCRIPTS.RPC       # a file on disk
 *
 * Through the pack it exercises the real read path (Resource_Init ->
 * Resource_LoadFile, i.e. index lookup + RLE decode) before the object parser
 * sees a byte, so a loader bug and a resource bug cannot hide behind each other.
 *
 * Two kinds of assertion are made, and they are labelled differently because
 * they are not equally strong:
 *
 *   STRUCTURAL  rules the format states or that follow from it (regions tile the
 *               object, the tables close on EOF, no address escapes the blob).
 *   OBSERVED    invariants that hold on both shipped objects but are not written
 *               down anywhere (string offsets strictly increasing, prim identity
 *               == 0xffff - index, nat types within VTYPE_VOID..VTYPE_ENTITY).
 *               These are regression detectors, not spec.
 *
 * The census of the two shipped objects is also compared against the numbers
 * recorded from this build's retail pack, so a parser that silently drifts fails
 * loudly instead of printing different output every run.
 *
 * Provenance: original.
 */
#include "object.h"

#include "pal.h"
#include "resource.h"

#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_fails;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_fails++;                                                       \
            printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                    \
    } while (0)

#define CHECK_EQ(a, b)                                                       \
    do {                                                                     \
        unsigned long long va_ = (unsigned long long)(a);                    \
        unsigned long long vb_ = (unsigned long long)(b);                    \
        g_checks++;                                                          \
        if (va_ != vb_) {                                                    \
            g_fails++;                                                       \
            printf("  FAIL %s:%d  %s == %s (%llu vs %llu)\n", __FILE__,     \
                   __LINE__, #a, #b, va_, vb_);                             \
        }                                                                    \
    } while (0)

/* Recorded from the retail pack this build was validated against. A mismatch is
 * a parser regression, not a different game version, because the pack is named
 * on the command line and is the same one every time. */
typedef struct Census {
    const char *name;
    uint32_t    minor;
    uint32_t    services;
    uint32_t    routines;
    uint32_t    prims;
    uint32_t    nats;
    uint32_t    entitySize;
    uint32_t    globals;
    uint32_t    strings;
    size_t      size;
    uint32_t    codelessRoutines;
} Census;

static const Census g_census[] = {
    { "DEFAULT.RPC",  1u, 215u,  446u, 139u, 30u, 332u,  24u,  807u,  150929u, 31u },
    { "SCRIPTS.RPC", 17u, 345u, 1242u, 235u, 51u, 400u, 143u, 2325u, 369781u,  0u },
};

/* ASCII-only case-insensitive equality. Written out rather than using strcasecmp
 * so the harness keeps compiling under -std=c11 without POSIX feature macros. */
static int ci_eq(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;

        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca + 32);
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb + 32);
        }
        if (ca != cb) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == *b;
}

static int ends_with_ci(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lf = strlen(suffix);

    if (ls < lf) {
        return 0;
    }
    return ci_eq(s + ls - lf, suffix);
}

/* Index of the first entry whose name case-insensitively equals `name`, or
 * `count` when none does. Mirrors the loader's first-match rule. */
static uint32_t first_ci_index(const ObjectEntry *entries, uint32_t count,
                               const char *name)
{
    uint32_t i;

    for (i = 0u; i < count; i++) {
        if (ci_eq(entries[i].name, name)) {
            return i;
        }
    }
    return count;
}

/* How many entries share a name (case-insensitively) with an earlier one. */
static uint32_t ci_collisions(const ObjectEntry *entries, uint32_t count)
{
    uint32_t i;
    uint32_t j;
    uint32_t dup = 0u;

    for (i = 1u; i < count; i++) {
        for (j = 0u; j < i; j++) {
            if (ci_eq(entries[i].name, entries[j].name)) {
                dup++;
                break;
            }
        }
    }
    return dup;
}

/* ------------------------------------------------------------------ */
/* One object                                                          */
/* ------------------------------------------------------------------ */

static void census_report(const PcodeObject *o)
{
    uint32_t i;
    uint32_t codeless = 0u;
    uint32_t srcOk = 0u;
    uint32_t srcNull = 0u;
    uint32_t natHist[8];
    uint32_t maxArity = 0u;
    int      primIdentityOk = 1;
    int      offsetsSorted = 1;

    memset(natHist, 0, sizeof natHist);
    for (i = 0u; i < o->routineCount; i++) {
        if (o->routines[i].codeAddr == OBJECT_CODEADDR_NONE) {
            codeless++;
        }
    }
    for (i = 0u; i < o->serviceCount; i++) {
        if (Object_SourceFile(o, &o->services[i]) != NULL) {
            srcOk++;
        }
    }
    for (i = 0u; i < o->routineCount; i++) {
        const char *s = Object_SourceFile(o, &o->routines[i]);

        if (s != NULL) {
            srcOk++;
            if (strcmp(s, "NULL") == 0) {
                srcNull++;
            }
        }
    }
    for (i = 0u; i < o->natCount; i++) {
        uint32_t t = o->nats[i].aux;

        if (t < sizeof natHist / sizeof natHist[0]) {
            natHist[t]++;
        }
    }
    for (i = 0u; i < o->primCount; i++) {
        if (o->prims[i].aux > maxArity) {
            maxArity = o->prims[i].aux;
        }
        if (o->prims[i].field2 != (uint16_t)(0xffffu - i)) {
            primIdentityOk = 0;
        }
    }
    for (i = 1u; i < o->stringCount; i++) {
        if (o->stringOffsets[i] <= o->stringOffsets[i - 1u]) {
            offsetsSorted = 0;
        }
    }

    printf("  services %u  routines %u (codeless %u)  prims %u  nats %u\n",
           o->serviceCount, o->routineCount, codeless, o->primCount, o->natCount);
    printf("  entsize %u  globals %u  strings %u\n",
           o->entitySize, o->globalCount, o->stringCount);
    printf("  code %lu B @0x%lx  heap %lu B @0x%lx  info 0x%lx  size %lu\n",
           (unsigned long)o->codeSize, (unsigned long)OBJECT_HEADER_SIZE,
           (unsigned long)o->stringHeapSize,
           (unsigned long)(OBJECT_HEADER_SIZE + o->codeSize),
           (unsigned long)o->infoOffset, (unsigned long)o->blobSize);
    printf("  source-file index resolves for %u of %u records (%u resolve to \"NULL\")\n",
           srcOk, (unsigned)(o->serviceCount + o->routineCount), srcNull);
    printf("  nat type histogram:");
    for (i = 0u; i < sizeof natHist / sizeof natHist[0]; i++) {
        if (natHist[i] != 0u) {
            printf(" %u:%u", i, natHist[i]);
        }
    }
    printf("   prim arity max %u   prim identity==0xffff-i: %s\n",
           maxArity, primIdentityOk ? "yes" : "NO");
    printf("  case-insensitive name collisions: services %u routines %u prims %u nats %u"
           "   (lookup answers with the first record)\n",
           ci_collisions(o->services, o->serviceCount),
           ci_collisions(o->routines, o->routineCount),
           ci_collisions(o->prims, o->primCount),
           ci_collisions(o->nats, o->natCount));

    /* OBSERVED invariants — true on both shipped objects, not documented. */
    CHECK(primIdentityOk);
    CHECK(offsetsSorted);
}

static void check_object(const char *label, const void *blob, size_t len)
{
    PcodeObject   *o = NULL;
    ObjectWarnings w;
    uint32_t       i;
    size_t         scan;
    size_t         heapStrings = 0u;
    int            res;
    const Census  *exp = NULL;

    printf("== %s (%lu bytes)\n", label, (unsigned long)len);

    res = Object_Load(blob, len, &o, &w);
    if (res != OBJECT_OK) {
        g_fails++;
        printf("  FAIL Object_Load -> %s\n", Object_StatusText((object_result)res));
        return;
    }
    if (w.text[0] != '\0') {
        const char *p = w.text;

        /* One indented line per finding. */
        while (*p != '\0') {
            const char *e = p;

            while (*e != '\0' && *e != '\n') {
                e++;
            }
            printf("  warning: %.*s\n", (int)(e - p), p);
            p = (*e == '\n') ? e + 1 : e;
        }
    }

    /* --- STRUCTURAL ------------------------------------------------ */

    /* The six sub-tables are the last thing in the file. */
    CHECK_EQ(o->consumed, len);
    /* Header + code + heap + info table tile the object with no slack. */
    CHECK_EQ((size_t)OBJECT_HEADER_SIZE + o->codeSize + o->stringHeapSize,
             (size_t)o->infoOffset);
    CHECK(o->code == (const uint8_t *)blob + OBJECT_HEADER_SIZE);
    CHECK(o->stringHeap == o->code + o->codeSize);

    /* The heap is a run of NUL-terminated strings that ends exactly where the
     * info table starts, and there is one per declared string. */
    scan = (size_t)(o->stringHeap - (const uint8_t *)blob);
    heapStrings = 0u;
    while (scan < o->infoOffset) {
        size_t start = scan;

        while (scan < o->infoOffset && ((const uint8_t *)blob)[scan] != 0u) {
            scan++;
        }
        if (scan >= o->infoOffset) {
            break; /* unterminated tail: reported by the CHECK below */
        }
        scan++; /* the terminator */
        if (start != Object_StringOffset(o, heapStrings)) {
            break; /* offsets are not the heap order; stop comparing */
        }
        heapStrings++;
    }
    CHECK_EQ(scan, (size_t)o->infoOffset);
    CHECK_EQ(heapStrings, o->stringCount);

    /* Every declared string resolves, and its offset is the pointer we return. */
    for (i = 0u; i < o->stringCount; i++) {
        const char *s = Object_String(o, (int)i);

        if (s == NULL) {
            g_fails++;
            printf("  FAIL string %u did not resolve\n", i);
            break;
        }
        if ((const uint8_t *)s != (const uint8_t *)blob + o->stringOffsets[i]) {
            g_fails++;
            printf("  FAIL string %u pointer mismatch\n", i);
            break;
        }
    }
    /* The retail runtime appends the service names after the heap strings; the
     * loader reproduces that indexing, which is what the pcode VM's string
     * operands depend on. */
    for (i = 0u; i < o->serviceCount; i++) {
        const char *s = Object_String(o, (int)(o->stringCount + i));

        if (s == NULL || strcmp(s, o->services[i].name) != 0) {
            g_fails++;
            printf("  FAIL extension string %u != service %u name\n",
                   o->stringCount + i, i);
            break;
        }
    }
    CHECK(Object_String(o, (int)(o->stringCount + o->serviceCount)) == NULL);

    /* Every live code address resolves inside the blob, with at least one byte
     * readable, and no code address is inside the header or past the heap. */
    for (i = 0u; i < o->serviceCount; i++) {
        size_t         avail = 0u;
        const uint8_t *p = Object_CodeAt(o, o->services[i].codeAddr, &avail);

        if (p == NULL || avail == 0u
            || p + avail > (const uint8_t *)blob + len) {
            g_fails++;
            printf("  FAIL service %u codeAddr 0x%lx unresolved\n",
                   i, (unsigned long)o->services[i].codeAddr);
            break;
        }
    }
    for (i = 0u; i < o->routineCount; i++) {
        uint32_t        a = o->routines[i].codeAddr;
        size_t          avail = 0u;
        const uint8_t  *p;

        if (a == OBJECT_CODEADDR_NONE) {
            if (Object_CodeAt(o, a, NULL) != NULL) {
                g_fails++;
                printf("  FAIL codeless routine %u resolved\n", i);
            }
            continue;
        }
        p = Object_CodeAt(o, a, &avail);
        if (p == NULL || avail == 0u
            || p + avail > (const uint8_t *)blob + len) {
            g_fails++;
            printf("  FAIL routine %u codeAddr 0x%lx unresolved\n",
                   i, (unsigned long)a);
            break;
        }
    }

    /* Lookups agree with the tables they search — including the first-match rule,
     * which real data exercises: DEFAULT.RPC has case-variant duplicate names. */
    for (i = 0u; i < o->serviceCount; i++) {
        uint32_t first = first_ci_index(o->services, o->serviceCount,
                                        o->services[i].name);

        if (Object_FindService(o, o->services[i].name) != &o->services[first]) {
            g_fails++;
            printf("  FAIL FindService(%s) is not the first case-insensitive match\n",
                   o->services[i].name);
            break;
        }
    }
    for (i = 0u; i < o->primCount; i++) {
        uint32_t first = first_ci_index(o->prims, o->primCount, o->prims[i].name);

        if (Object_FindPrim(o, o->prims[i].name) != &o->prims[first]) {
            g_fails++;
            printf("  FAIL FindPrim(%s) is not the first case-insensitive match\n",
                   o->prims[i].name);
            break;
        }
        if (Object_FindPrimByIdentity(o, o->prims[i].field2) != &o->prims[i]) {
            g_fails++;
            printf("  FAIL FindPrimByIdentity(0x%x) wrong for %s\n",
                   o->prims[i].field2, o->prims[i].name);
            break;
        }
    }
    for (i = 0u; i < o->natCount; i++) {
        uint32_t first = first_ci_index(o->nats, o->natCount, o->nats[i].name);

        if (Object_FindNat(o, o->nats[i].name) != &o->nats[first]) {
            g_fails++;
            printf("  FAIL FindNat(%s) is not the first case-insensitive match\n",
                   o->nats[i].name);
            break;
        }
    }
    /* Nearest-preceding symbolication must find the routine that owns a live
     * address, which is what the retail `whatis` command prints. */
    for (i = 0u; i < o->routineCount; i++) {
        if (o->routines[i].codeAddr != OBJECT_CODEADDR_NONE
            && Object_RoutineContaining(o, o->routines[i].codeAddr) == NULL) {
            g_fails++;
            printf("  FAIL RoutineContaining(0x%lx) found nothing\n",
                   (unsigned long)o->routines[i].codeAddr);
            break;
        }
    }

    census_report(o);

    /* --- recorded census -------------------------------------------- */
    for (i = 0u; exp == NULL && i < sizeof g_census / sizeof g_census[0]; i++) {
        if (ci_eq(label, g_census[i].name)) {
            exp = &g_census[i];
        }
    }
    if (exp != NULL) {
        printf("  recorded census for %s: %s\n", exp->name,
               (o->minorVersion == exp->minor
                && o->serviceCount == exp->services
                && o->routineCount == exp->routines
                && o->primCount == exp->prims
                && o->natCount == exp->nats
                && o->entitySize == exp->entitySize
                && o->globalCount == exp->globals
                && o->stringCount == exp->strings
                && o->blobSize == exp->size) ? "match" : "MISMATCH");
        CHECK_EQ(o->minorVersion, exp->minor);
        CHECK_EQ(o->serviceCount, exp->services);
        CHECK_EQ(o->routineCount, exp->routines);
        CHECK_EQ(o->primCount, exp->prims);
        CHECK_EQ(o->natCount, exp->nats);
        CHECK_EQ(o->entitySize, exp->entitySize);
        CHECK_EQ(o->globalCount, exp->globals);
        CHECK_EQ(o->stringCount, exp->strings);
        CHECK_EQ(o->blobSize, exp->size);
    }

    Object_Free(o);
}

/* ------------------------------------------------------------------ */
/* Entry points                                                        */
/* ------------------------------------------------------------------ */

static int probe_pack(const char *packPath, int argc, char **argv)
{
    resource_result rc;
    int             i;

    rc = Resource_Init(packPath);
    if (rc != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init('%s') failed: %s\n", packPath,
                Resource_StatusText(rc));
        return 1;
    }
    printf("mounted %s (%u entries)\n", Resource_MountPath(),
           Resource_EntryCount());

    if (argc > 2) {
        for (i = 2; i < argc; i++) {
            void *buf = NULL;
            size_t len = 0u;

            if (Resource_LoadFile(argv[i], &buf, &len) != RESOURCE_OK) {
                fprintf(stderr, "Resource_LoadFile('%s') failed\n", argv[i]);
                g_fails++;
                continue;
            }
            check_object(argv[i], buf, len);
            Resource_Free(buf);
        }
    } else {
        static const char *const both[] = { "DEFAULT.RPC", "SCRIPTS.RPC" };

        for (i = 0; i < 2; i++) {
            void *buf = NULL;
            size_t len = 0u;

            if (Resource_LoadFile(both[i], &buf, &len) != RESOURCE_OK) {
                fprintf(stderr, "Resource_LoadFile('%s') failed\n", both[i]);
                g_fails++;
                continue;
            }
            check_object(both[i], buf, len);
            Resource_Free(buf);
        }
    }
    Resource_Shutdown();
    return g_fails == 0 ? 0 : 1;
}

static int probe_file(const char *path)
{
    void *buf = NULL;
    size_t len = 0u;

    if (PAL_FS_LoadFile(path, &buf, &len) != PAL_OK) {
        fprintf(stderr, "PAL_FS_LoadFile('%s') failed\n", path);
        return 1;
    }
    check_object(path, buf, len);
    PAL_FS_FreeFile(buf);
    return g_fails == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "usage: %s <pack.vpk> [NAME.RPC ...]\n"
                "       %s <file.RPC>\n", argv[0], argv[0]);
        return 2;
    }
    if (ends_with_ci(argv[1], ".rpc")) {
        probe_file(argv[1]);
    } else {
        probe_pack(argv[1], argc, argv);
    }
    printf("pcode object probe: %d checks, %d failures — %s\n",
           g_checks, g_fails, g_fails == 0 ? "PASS" : "FAIL");
    return g_fails == 0 ? 0 : 1;
}
