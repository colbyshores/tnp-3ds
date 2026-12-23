/*
 * object.c — implementation of the `.RPC` / `RCC-OBJ` object loader declared in
 * object.h. Layout, evidence and the deliberate deviations from the retail loader
 * are documented there; this file is the parse itself.
 *
 * Every read goes through the cursor helpers, which refuse to advance past the
 * end of the caller's blob, so no count, name or offset in a malformed object can
 * produce an out-of-bounds access. Little-endian fields are assembled byte-by-byte
 * so the port does not care about host byte order.
 *
 * No libc beyond <stddef.h>/<stdint.h>: the case-insensitive compare, the length
 * scan and the summary formatter are local (see object.h "Platform surface").
 *
 * Provenance: spec-derived (GPL v2 posture), see object.h.
 */
#include "object.h"

#include "pal.h"

#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Little-endian field decode                                          */
/* ------------------------------------------------------------------ */

static uint32_t obj_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint16_t obj_rd_u16(const uint8_t *p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

/* ------------------------------------------------------------------ */
/* Bounded cursor                                                      */
/* ------------------------------------------------------------------ */

typedef struct Cursor {
    const uint8_t *base;
    size_t         size;
    size_t         pos;
} Cursor;

static int cur_u32(Cursor *c, uint32_t *out)
{
    if (c->size - c->pos < 4u) {
        return 0;
    }
    *out = obj_rd_u32(c->base + c->pos);
    c->pos += 4u;
    return 1;
}

static int cur_u16(Cursor *c, uint16_t *out)
{
    if (c->size - c->pos < 2u) {
        return 0;
    }
    *out = obj_rd_u16(c->base + c->pos);
    c->pos += 2u;
    return 1;
}

static int cur_u8(Cursor *c, uint8_t *out)
{
    if (c->pos >= c->size) {
        return 0;
    }
    *out = c->base[c->pos];
    c->pos += 1u;
    return 1;
}

/*
 * Consume one NUL-terminated name. The retail loader scans for the terminator
 * with no bound at all (decomp:78288-78293); here a name without a terminator
 * before the end of the blob is a parse failure, which is what keeps the record
 * loop from walking off the image.
 */
static int cur_name(Cursor *c, const char **out)
{
    size_t start = c->pos;

    while (c->pos < c->size) {
        if (c->base[c->pos] == 0u) {
            *out = (const char *)(c->base + start);
            c->pos += 1u;
            return 1;
        }
        c->pos += 1u;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Small string helpers (no libc)                                      */
/* ------------------------------------------------------------------ */

static int ascii_lower(int ch)
{
    if (ch >= 'A' && ch <= 'Z') {
        return ch + ('a' - 'A');
    }
    return ch;
}

/*
 * ASCII case-insensitive equality, matching the retail `__strcmpi` lookups. Both
 * operands are parser-produced (NUL-terminated inside the blob) or caller-supplied
 * literals, so no bound is needed here.
 */
static int name_equal_ci(const char *a, const char *b)
{
    for (;;) {
        int ca = ascii_lower((unsigned char)*a);
        int cb = ascii_lower((unsigned char)*b);

        if (ca != cb) {
            return 0;
        }
        if (ca == 0) {
            return 1;
        }
        a++;
        b++;
    }
}

static size_t str_len(const char *s)
{
    const char *p = s;

    while (*p != '\0') {
        p++;
    }
    return (size_t)(p - s);
}

/* Append `src` (at most `n` bytes) to out[*len], truncating, keeping NUL. */
static void text_append(char *out, size_t cap, size_t *len, const char *src, size_t n)
{
    size_t i;

    for (i = 0; i < n && *len + 1u < cap; i++) {
        out[*len] = src[i];
        *len += 1u;
    }
    if (cap > 0u) {
        out[*len < cap ? *len : cap - 1u] = '\0';
    }
}

static void text_u32(char *out, size_t cap, size_t *len, uint32_t value)
{
    char     digits[10];
    size_t   n = 0u;
    uint32_t v = value;

    do {
        digits[n] = (char)('0' + (int)(v % 10u));
        v /= 10u;
        n++;
    } while (v != 0u && n < sizeof digits);

    while (n > 0u) {
        n--;
        text_append(out, cap, len, &digits[n], 1u);
    }
}

static void warn_puts(ObjectWarnings *w, size_t *len, const char *s)
{
    text_append(w->text, sizeof w->text, len, s, str_len(s));
}

/* Append one warning line and set its flag. The retail loader prints every
 * finding it hits (each with its own CON_Printf / Sys_DPrintfStub call), so the
 * port keeps them all instead of only the first. */
static void warn_note(ObjectWarnings *w, int *flag, const char *msg)
{
    size_t len = str_len(w->text);

    *flag = 1;
    warn_puts(w, &len, msg);
    warn_puts(w, &len, "\n");
}

/*
 * Retail wording, so a port log can be diffed against the original's:
 *   CON_Printf("WARNING: Old object file (%d.%d) != (%d.%d)\n", 2, minor, 2, 17)
 * at tnp_decompiled.c:78272. The major half never reaches here: a wrong major is
 * a hard refusal (line 78264), not a warning.
 */
static void warn_version(ObjectWarnings *w, uint32_t minor)
{
    size_t len = str_len(w->text);

    w->minorMismatch = 1;
    warn_puts(w, &len, "WARNING: Old object file (2.");
    text_u32(w->text, sizeof w->text, &len, minor);
    warn_puts(w, &len, ") != (2.17)");
    warn_puts(w, &len, "\n");
}

/*
 * Retail prints this one through the level-1 debug channel, not as an error:
 *   Sys_DPrintfStub(1, "entsize is %d, actual is %d\n", fileValue, 0x1bc)
 * at tnp_decompiled.c:78398 — which is why a mismatch is a warning here too.
 */
static void warn_entsize(ObjectWarnings *w, uint32_t value)
{
    size_t len = str_len(w->text);

    w->entitySizeMismatch = 1;
    warn_puts(w, &len, "entsize is ");
    text_u32(w->text, sizeof w->text, &len, value);
    warn_puts(w, &len, ", actual is ");
    text_u32(w->text, sizeof w->text, &len, OBJECT_ENTITY_SIZE_ENGINE);
    warn_puts(w, &len, "\n");
}

/* The retail loader strcmp's the "RCC-OBJ\0" literal at DAT_005160b8 byte by
 * byte; the trailing NUL of the literal is part of the 8-byte comparison. */
static int magic_matches(const uint8_t *blob)
{
    const char *magic = OBJECT_MAGIC;
    size_t      i;

    for (i = 0u; i < OBJECT_MAGIC_SIZE; i++) {
        if (blob[i] != (uint8_t)magic[i]) {
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Status and table names                                              */
/* ------------------------------------------------------------------ */

const char *Object_StatusText(object_result r)
{
    switch (r) {
    case OBJECT_OK:            return "ok";
    case OBJECT_ERR_NULL:      return "null argument";
    case OBJECT_ERR_SHORT:     return "blob shorter than the object header";
    case OBJECT_ERR_MAGIC:     return "not a valid pcode object file";
    case OBJECT_ERR_VERSION:   return "old object file (major != 2)";
    case OBJECT_ERR_TRUNCATED: return "object truncated inside a table";
    case OBJECT_ERR_RANGE:     return "object offset or code address out of range";
    case OBJECT_ERR_MEMORY:    return "out of memory loading pcode object";
    default:                   return "unknown pcode object error";
    }
}

const char *Object_TableName(object_table table)
{
    switch (table) {
    case OBJECT_TABLE_SERVICES: return "Services";
    case OBJECT_TABLE_ROUTINES: return "Routines";
    case OBJECT_TABLE_PRIMS:    return "Primaries";
    case OBJECT_TABLE_NATS:     return "Nats";
    case OBJECT_TABLE_GLOBALS:  return "Globals";
    case OBJECT_TABLE_STRINGS:  return "Strings";
    default:                    return "Unknown";
    }
}

/* ------------------------------------------------------------------ */
/* Record tables                                                       */
/* ------------------------------------------------------------------ */

/*
 * A live code address must lie inside the code region, i.e. between the end of
 * the header and the start of the string heap. OBJECT_CODEADDR_NONE is the
 * "declared but has no code" marker and is always allowed.
 */
static int code_addr_in_range(uint32_t addr, uint32_t heapStart)
{
    if (addr == OBJECT_CODEADDR_NONE) {
        return 1;
    }
    return addr >= OBJECT_HEADER_SIZE && addr < heapStart;
}

/* The three on-disk record shapes (see object.h "RECORD LAYOUTS"). */
#define KIND_CODE 0  /* name\0 + u32 codeAddr + u16 sourceFileIndex */
#define KIND_PRIM 1  /* name\0 + u16 nativeId   + u8  arity         */
#define KIND_NAT  2  /* name\0 + u8  valueType                      */

/*
 * Smallest possible record for each shape, used to reject a count that cannot
 * possibly fit in the bytes left. A zero-length name is legal on the wire, so the
 * name contributes one byte (its terminator).
 */
static size_t kind_min_record(int kind)
{
    if (kind == KIND_CODE) {
        return 1u + 4u + 2u;
    }
    if (kind == KIND_PRIM) {
        return 1u + 2u + 1u;
    }
    return 1u + 1u;
}

static object_result parse_named_table(Cursor *c, int kind,
                                       ObjectEntry **outEntries,
                                       uint32_t *outCount)
{
    uint32_t     count = 0u;
    uint32_t     i;
    size_t       room;
    size_t       need = 0u;
    size_t       minRecord = kind_min_record(kind);
    ObjectEntry *entries = NULL;

    *outEntries = NULL;
    *outCount = 0u;

    if (!cur_u32(c, &count)) {
        return OBJECT_ERR_TRUNCATED;
    }
    room = c->size - c->pos;
    if (count > room / minRecord) {
        return OBJECT_ERR_TRUNCATED;
    }
    need = (size_t)count * sizeof (ObjectEntry);
    if (need / sizeof (ObjectEntry) != (size_t)count) {
        return OBJECT_ERR_MEMORY;
    }
    if (count == 0u) {
        return OBJECT_OK;
    }

    entries = (ObjectEntry *)PAL_Mem_Alloc(need);
    if (entries == NULL) {
        return OBJECT_ERR_MEMORY;
    }
    /* PAL_Mem_Alloc zero-fills; the zeroing below is explicit so the invariants
     * do not depend on that promise. */
    for (i = 0; i < count; i++) {
        ObjectEntry *e = &entries[i];
        uint16_t     u16 = 0u;
        uint8_t      u8 = 0u;

        e->name = NULL;
        e->codeAddr = 0u;
        e->field2 = 0u;
        e->aux = 0u;
        e->isSource = 0u;

        if (!cur_name(c, &e->name)) {
            PAL_Mem_Free(entries);
            return OBJECT_ERR_TRUNCATED;
        }
        if (kind == KIND_CODE) {
            if (!cur_u32(c, &e->codeAddr) || !cur_u16(c, &u16)) {
                PAL_Mem_Free(entries);
                return OBJECT_ERR_TRUNCATED;
            }
            e->field2 = u16;
            e->isSource = 1u;   /* Services/Routines: field2 is a string index */
        } else if (kind == KIND_PRIM) {
            if (!cur_u16(c, &u16) || !cur_u8(c, &u8)) {
                PAL_Mem_Free(entries);
                return OBJECT_ERR_TRUNCATED;
            }
            e->field2 = u16;
            e->aux = u8;
        } else {
            if (!cur_u8(c, &u8)) {
                PAL_Mem_Free(entries);
                return OBJECT_ERR_TRUNCATED;
            }
            e->aux = u8;
        }
    }

    *outEntries = entries;
    *outCount = count;
    return OBJECT_OK;
}

/* ------------------------------------------------------------------ */
/* Load                                                                */
/* ------------------------------------------------------------------ */

object_result Object_Load(const void *blob, size_t len,
                          PcodeObject **outObject, ObjectWarnings *outWarnings)
{
    PcodeObject     *o;
    Cursor           c;
    uint32_t         infoOffset;
    uint32_t         i;
    uint32_t         heapStart;
    object_result    res = OBJECT_OK;
    ObjectWarnings   local;

    if (outObject == NULL || blob == NULL) {
        return OBJECT_ERR_NULL;
    }
    *outObject = NULL;
    if (len < OBJECT_HEADER_SIZE) {
        return OBJECT_ERR_SHORT;
    }
    if (!magic_matches((const uint8_t *)blob)) {
        return OBJECT_ERR_MAGIC;
    }
    if (obj_rd_u32((const uint8_t *)blob + 8u) != OBJECT_MAJOR_REQUIRED) {
        return OBJECT_ERR_VERSION;
    }

    local.minorMismatch = 0;
    local.entitySizeMismatch = 0;
    local.trailingBytes = 0;
    local.unknownNatType = 0;
    local.unresolvableSource = 0;
    local.text[0] = '\0';

    infoOffset = obj_rd_u32((const uint8_t *)blob + 0x10u);
    if (infoOffset < OBJECT_HEADER_SIZE || (size_t)infoOffset >= len) {
        return OBJECT_ERR_RANGE;
    }

    o = (PcodeObject *)PAL_Mem_Alloc(sizeof *o);
    if (o == NULL) {
        return OBJECT_ERR_MEMORY;
    }
    o->blob = (const uint8_t *)blob;
    o->blobSize = len;
    o->majorVersion = OBJECT_MAJOR_REQUIRED;
    o->minorVersion = obj_rd_u32((const uint8_t *)blob + 0x0cu);
    o->infoOffset = infoOffset;

    c.base = o->blob;
    c.size = len;
    c.pos = infoOffset;

    res = parse_named_table(&c, KIND_CODE, &o->services, &o->serviceCount);
    if (res == OBJECT_OK) {
        res = parse_named_table(&c, KIND_CODE, &o->routines, &o->routineCount);
    }
    if (res == OBJECT_OK) {
        res = parse_named_table(&c, KIND_PRIM, &o->prims, &o->primCount);
    }
    if (res == OBJECT_OK) {
        res = parse_named_table(&c, KIND_NAT, &o->nats, &o->natCount);
    }
    if (res == OBJECT_OK) {
        res = cur_u32(&c, &o->entitySize) ? OBJECT_OK : OBJECT_ERR_TRUNCATED;
    }
    if (res == OBJECT_OK) {
        res = cur_u32(&c, &o->globalCount) ? OBJECT_OK : OBJECT_ERR_TRUNCATED;
    }
    if (res == OBJECT_OK) {
        res = cur_u32(&c, &o->stringCount) ? OBJECT_OK : OBJECT_ERR_TRUNCATED;
    }
    if (res == OBJECT_OK && o->stringCount > 0u) {
        size_t need = (size_t)o->stringCount * sizeof (uint32_t);

        if (o->stringCount > (c.size - c.pos) / 4u
            || need / sizeof (uint32_t) != (size_t)o->stringCount) {
            res = OBJECT_ERR_TRUNCATED;
        } else {
            uint32_t *offsets = (uint32_t *)PAL_Mem_Alloc(o->stringCount
                                                          * sizeof (uint32_t));
            if (offsets == NULL) {
                res = OBJECT_ERR_MEMORY;
            } else {
                for (i = 0u; i < o->stringCount; i++) {
                    if (!cur_u32(&c, &offsets[i])) {
                        res = OBJECT_ERR_TRUNCATED;
                        break;
                    }
                }
                o->stringOffsets = offsets;
            }
        }
    }

    if (res != OBJECT_OK) {
        Object_Free(o);
        return res;
    }

    /* --- semantic validation (all of it stricter than the original) --- */

    /*
     * String offsets are base-relative, must terminate before the info table,
     * and the lowest of them is where the string heap starts — which is also
     * where the code region ends. Both shipped objects tile their heap exactly,
     * so the last string ends on infoOffset.
     */
    heapStart = infoOffset;
    for (i = 0u; i < o->stringCount; i++) {
        uint32_t off = o->stringOffsets[i];
        size_t   scan;

        /* Ascending: Object_StringIdentity searches on it, and the compiler writes the
         * heap in table order. */
        if (off < OBJECT_HEADER_SIZE || off >= infoOffset ||
            (i > 0u && off <= o->stringOffsets[i - 1u])) {
            Object_Free(o);
            return OBJECT_ERR_RANGE;
        }
        scan = off;
        while (scan < infoOffset && o->blob[scan] != 0u) {
            scan++;
        }
        if (scan >= infoOffset) {
            Object_Free(o);
            return OBJECT_ERR_RANGE;
        }
        if (off < heapStart) {
            heapStart = off;
        }
    }

    /*
     * Code addresses are base-relative too. Pointing into the header is
     * impossible (the header is not code) and pointing at or past the string
     * heap lands in the heap or the info table, so a live address must lie in
     * [OBJECT_HEADER_SIZE, heapStart). The lowest address either shipped object
     * uses is exactly OBJECT_HEADER_SIZE, and the highest is below heapStart.
     */
    for (i = 0u; i < o->serviceCount; i++) {
        if (!code_addr_in_range(o->services[i].codeAddr, heapStart)) {
            Object_Free(o);
            return OBJECT_ERR_RANGE;
        }
    }
    for (i = 0u; i < o->routineCount; i++) {
        if (!code_addr_in_range(o->routines[i].codeAddr, heapStart)) {
            Object_Free(o);
            return OBJECT_ERR_RANGE;
        }
    }

    o->code = o->blob + OBJECT_HEADER_SIZE;
    o->codeSize = heapStart - OBJECT_HEADER_SIZE;
    o->stringHeap = o->blob + heapStart;
    o->stringHeapSize = infoOffset - heapStart;
    o->consumed = c.pos;

    /* --- diagnostics -------------------------------------------------- */

    if (o->minorVersion != OBJECT_MINOR_PREFERRED) {
        warn_version(&local, o->minorVersion);
    }
    if (o->entitySize != OBJECT_ENTITY_SIZE_ENGINE) {
        warn_entsize(&local, o->entitySize);
    }
    if (o->consumed != len) {
        warn_note(&local, &local.trailingBytes,
                  "object has bytes after the last table");
    }
    for (i = 0u; i < o->natCount; i++) {
        if (o->nats[i].aux > (uint8_t)OBJECT_VTYPE_ENTITY) {
            warn_note(&local, &local.unknownNatType,
                      "nat valueType is outside VTYPE_VOID..VTYPE_ENTITY");
            break;
        }
    }
    for (i = 0u; i < o->serviceCount; i++) {
        if (Object_String(o, (int16_t)o->services[i].field2) == NULL) {
            warn_note(&local, &local.unresolvableSource,
                      "service source-file index does not resolve");
            break;
        }
    }
    for (i = 0u; i < o->routineCount; i++) {
        if (Object_String(o, (int16_t)o->routines[i].field2) == NULL) {
            warn_note(&local, &local.unresolvableSource,
                      "routine source-file index does not resolve");
            break;
        }
    }

    if (outWarnings != NULL) {
        *outWarnings = local;
    }
    *outObject = o;
    return OBJECT_OK;
}

void Object_Free(PcodeObject *object)
{
    if (object == NULL) {
        return;
    }
    PAL_Mem_Free(object->services);
    PAL_Mem_Free(object->routines);
    PAL_Mem_Free(object->prims);
    PAL_Mem_Free(object->nats);
    PAL_Mem_Free((void *)object->stringOffsets);
    PAL_Mem_Free(object);
}

/* ------------------------------------------------------------------ */
/* Counts                                                              */
/* ------------------------------------------------------------------ */

uint32_t Object_ServiceCount(const PcodeObject *o)
{
    return (o != NULL) ? o->serviceCount : 0u;
}

uint32_t Object_RoutineCount(const PcodeObject *o)
{
    return (o != NULL) ? o->routineCount : 0u;
}

uint32_t Object_PrimCount(const PcodeObject *o)
{
    return (o != NULL) ? o->primCount : 0u;
}

uint32_t Object_NatCount(const PcodeObject *o)
{
    return (o != NULL) ? o->natCount : 0u;
}

uint32_t Object_GlobalCount(const PcodeObject *o)
{
    return (o != NULL) ? o->globalCount : 0u;
}

uint32_t Object_StringCount(const PcodeObject *o)
{
    return (o != NULL) ? o->stringCount : 0u;
}

const ObjectEntry *Object_Table(const PcodeObject *o, object_table table,
                                uint32_t *outCount)
{
    if (outCount != NULL) {
        *outCount = 0u;
    }
    if (o == NULL) {
        return NULL;
    }
    switch (table) {
    case OBJECT_TABLE_SERVICES:
        if (outCount != NULL) { *outCount = o->serviceCount; }
        return o->services;
    case OBJECT_TABLE_ROUTINES:
        if (outCount != NULL) { *outCount = o->routineCount; }
        return o->routines;
    case OBJECT_TABLE_PRIMS:
        if (outCount != NULL) { *outCount = o->primCount; }
        return o->prims;
    case OBJECT_TABLE_NATS:
        if (outCount != NULL) { *outCount = o->natCount; }
        return o->nats;
    default:
        return NULL;
    }
}

uint32_t Object_TableCount(const PcodeObject *o, object_table table)
{
    uint32_t count = 0u;

    (void)Object_Table(o, table, &count);
    if (o != NULL && table == OBJECT_TABLE_GLOBALS) {
        count = o->globalCount;
    } else if (o != NULL && table == OBJECT_TABLE_STRINGS) {
        count = o->stringCount;
    }
    return count;
}

/* ------------------------------------------------------------------ */
/* Lookup                                                              */
/* ------------------------------------------------------------------ */

static const ObjectEntry *find_by_name(const PcodeObject *o, object_table table,
                                       const char *name)
{
    const ObjectEntry *entries;
    uint32_t           count;
    uint32_t           i;

    if (o == NULL || name == NULL) {
        return NULL;
    }
    entries = Object_Table(o, table, &count);
    for (i = 0; i < count; i++) {
        if (name_equal_ci(entries[i].name, name)) {
            return &entries[i];
        }
    }
    return NULL;
}

static int index_of(const PcodeObject *o, object_table table, const char *name)
{
    const ObjectEntry *entries;
    const ObjectEntry *hit;
    uint32_t           count;
    uint32_t           i;

    hit = find_by_name(o, table, name);
    if (hit == NULL) {
        return -1;
    }
    entries = Object_Table(o, table, &count);
    for (i = 0; i < count; i++) {
        if (&entries[i] == hit) {
            return (int)i;
        }
    }
    return -1;
}

const ObjectEntry *Object_FindService(const PcodeObject *o, const char *name)
{
    return find_by_name(o, OBJECT_TABLE_SERVICES, name);
}

const ObjectEntry *Object_FindRoutine(const PcodeObject *o, const char *name)
{
    return find_by_name(o, OBJECT_TABLE_ROUTINES, name);
}

const ObjectEntry *Object_FindPrim(const PcodeObject *o, const char *name)
{
    return find_by_name(o, OBJECT_TABLE_PRIMS, name);
}

const ObjectEntry *Object_FindNat(const PcodeObject *o, const char *name)
{
    return find_by_name(o, OBJECT_TABLE_NATS, name);
}

int Object_IndexOfService(const PcodeObject *o, const char *name)
{
    return index_of(o, OBJECT_TABLE_SERVICES, name);
}

int Object_IndexOfRoutine(const PcodeObject *o, const char *name)
{
    return index_of(o, OBJECT_TABLE_ROUTINES, name);
}

int Object_IndexOfPrim(const PcodeObject *o, const char *name)
{
    return index_of(o, OBJECT_TABLE_PRIMS, name);
}

int Object_IndexOfNat(const PcodeObject *o, const char *name)
{
    return index_of(o, OBJECT_TABLE_NATS, name);
}

static const ObjectEntry *find_by_addr(const PcodeObject *o, object_table table,
                                       uint32_t addr)
{
    const ObjectEntry *entries;
    uint32_t           count;
    uint32_t           i;

    if (o == NULL || addr == OBJECT_CODEADDR_NONE) {
        return NULL;
    }
    entries = Object_Table(o, table, &count);
    for (i = 0; i < count; i++) {
        if (entries[i].codeAddr == addr) {
            return &entries[i];
        }
    }
    return NULL;
}

const ObjectEntry *Object_FindServiceByAddr(const PcodeObject *o, uint32_t addr)
{
    return find_by_addr(o, OBJECT_TABLE_SERVICES, addr);
}

const ObjectEntry *Object_FindRoutineByAddr(const PcodeObject *o, uint32_t addr)
{
    return find_by_addr(o, OBJECT_TABLE_ROUTINES, addr);
}

const ObjectEntry *Object_FindPrimByIdentity(const PcodeObject *o, uint16_t identity)
{
    const ObjectEntry *entries;
    uint32_t           count;
    uint32_t           i;

    if (o == NULL) {
        return NULL;
    }
    entries = Object_Table(o, OBJECT_TABLE_PRIMS, &count);
    for (i = 0; i < count; i++) {
        if (entries[i].field2 == identity) {
            return &entries[i];
        }
    }
    return NULL;
}

const ObjectEntry *Object_RoutineContaining(const PcodeObject *o, uint32_t addr)
{
    const ObjectEntry *entries;
    const ObjectEntry *best = NULL;
    uint32_t           count;
    uint32_t           i;

    if (o == NULL || addr == OBJECT_CODEADDR_NONE) {
        return NULL;
    }
    entries = Object_Table(o, OBJECT_TABLE_ROUTINES, &count);
    for (i = 0; i < count; i++) {
        uint32_t a = entries[i].codeAddr;

        if (a == OBJECT_CODEADDR_NONE || a > addr) {
            continue;
        }
        if (best == NULL || a > best->codeAddr) {
            best = &entries[i];
        }
        if (a == addr) {
            break;
        }
    }
    return best;
}

/* ------------------------------------------------------------------ */
/* Strings, source files, code                                         */
/* ------------------------------------------------------------------ */

static int obj_strcaseeq(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb)
            return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

int32_t Object_StringIndex(const PcodeObject *o, const char *text)
{
    uint32_t i, n;

    if (o == NULL || text == NULL)
        return 0;
    /* The runtime table is strings then service names (Object_String). */
    n = o->stringCount + o->serviceCount;
    for (i = 0; i < n; i++) {
        const char *s = Object_String(o, (int32_t)i);
        if (s != NULL && obj_strcaseeq(s, text))
            return (int32_t)i;
    }
    return 0;                              /* retail interner miss is 0 */
}

int32_t Object_StringIdentity(const PcodeObject *o, const char *s)
{
    uint32_t i, n;

    if (o == NULL || s == NULL)
        return -1;
    /* Object_Load refuses a table whose offsets do not ascend. */
    if (o->stringCount > 0 &&
        (uintptr_t)s >= (uintptr_t)(o->blob + o->stringOffsets[0]) &&
        (uintptr_t)s <= (uintptr_t)(o->blob + o->stringOffsets[o->stringCount - 1])) {
        uint32_t off = (uint32_t)((uintptr_t)s - (uintptr_t)o->blob);
        uint32_t lo = 0, hi = o->stringCount - 1;

        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (o->stringOffsets[mid] < off) lo = mid + 1;
            else hi = mid;
        }
        if (o->stringOffsets[lo] == off)
            return (int32_t)lo;
    }
    n = o->stringCount + o->serviceCount;
    for (i = o->stringCount; i < n; i++)
        if (Object_String(o, (int32_t)i) == s)
            return (int32_t)i;
    return -1;
}

const char *Object_String(const PcodeObject *o, int32_t index)
{
    uint32_t i;

    if (o == NULL || index < 0) {
        return NULL;
    }
    i = (uint32_t)index;
    if (i < o->stringCount) {
        return (const char *)(o->blob + o->stringOffsets[i]);
    }
    i -= o->stringCount;
    if (i < o->serviceCount) {
        return o->services[i].name;
    }
    return NULL;
}

const char *Object_SourceFile(const PcodeObject *o, const ObjectEntry *entry)
{
    if (o == NULL || entry == NULL || !entry->isSource) {
        return NULL;   /* Prim/Nat: field2 is not a string index (contract) */
    }
    if ((int16_t)entry->field2 <= 0) {
        return NULL;   /* no source file recorded */
    }
    return Object_String(o, (int16_t)entry->field2);
}

uint32_t Object_StringOffset(const PcodeObject *o, uint32_t index)
{
    if (o == NULL || index >= o->stringCount) {
        return 0u;
    }
    return o->stringOffsets[index];
}

const uint8_t *Object_CodeAt(const PcodeObject *o, uint32_t addr, size_t *avail)
{
    size_t end;

    if (avail != NULL) {
        *avail = 0u;
    }
    if (o == NULL) {
        return NULL;
    }
    /* The code region is [OBJECT_HEADER_SIZE, stringHeap); see Object_Load.
     * OBJECT_CODEADDR_NONE is a table marker, never a dereferenceable address. */
    end = (size_t)OBJECT_HEADER_SIZE + o->codeSize;
    if (addr == OBJECT_CODEADDR_NONE
        || !code_addr_in_range(addr, (uint32_t)end)) {
        return NULL;
    }
    if (avail != NULL) {
        *avail = end - (size_t)addr;
    }
    return o->blob + addr;
}

char *Object_Describe(const PcodeObject *o, char *out, size_t outCap)
{
    size_t len = 0u;

    if (out == NULL || outCap == 0u) {
        return out;
    }
    out[0] = '\0';
    if (o == NULL) {
        text_append(out, outCap, &len, "(no object)", 11u);
        return out;
    }
    text_append(out, outCap, &len, "major ", 6u);
    text_u32(out, outCap, &len, o->majorVersion);
    text_append(out, outCap, &len, ".", 1u);
    text_u32(out, outCap, &len, o->minorVersion);
    text_append(out, outCap, &len, " services:", 10u);
    text_u32(out, outCap, &len, o->serviceCount);
    text_append(out, outCap, &len, " routines:", 10u);
    text_u32(out, outCap, &len, o->routineCount);
    text_append(out, outCap, &len, " prims:", 7u);
    text_u32(out, outCap, &len, o->primCount);
    text_append(out, outCap, &len, " nats:", 6u);
    text_u32(out, outCap, &len, o->natCount);
    text_append(out, outCap, &len, " globals:", 9u);
    text_u32(out, outCap, &len, o->globalCount);
    text_append(out, outCap, &len, " strings:", 9u);
    text_u32(out, outCap, &len, o->stringCount);
    text_append(out, outCap, &len, " code:", 6u);
    text_u32(out, outCap, &len, (uint32_t)o->codeSize);
    text_append(out, outCap, &len, " heap:", 6u);
    text_u32(out, outCap, &len, (uint32_t)o->stringHeapSize);
    if (outCap > 0u) {
        out[len < outCap ? len : outCap - 1u] = '\0';
    }
    return out;
}
