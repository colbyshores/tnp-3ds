/*
 * object.h — Take No Prisoners (Vampire engine) RCC pcode OBJECT loader: the
 * `.RPC` / `RCC-OBJ` object reader, Phase 3 slice 3, C11.
 *
 * A `.RPC` member of TNP.VPK is one compiled unit of the Raven C Compiler (RCC)
 * scripting VM: a flat image holding bytecode, a string heap, and an info table
 * that names every entry point the interpreter can reach. Two ship in the game:
 * `DEFAULT.RPC` (version 2.1) and `SCRIPTS.RPC` (version 2.17). This lane turns
 * one such blob into a validated, indexed `PcodeObject`. It does NOT execute
 * pcode — the interpreter is a later slice.
 *
 * EVIDENCE. `research/notes/formats/rcc-pcode.md` gives the format at note level
 * and `research/notes/analysis/loader-validation.md` §6.2 pins the version gate;
 * the byte-exact layout below was re-derived from the retail loader
 * `PC_LoadObject` = `FUN_004546c0` (read-only export
 * `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c:78209-78430`) and then
 * confirmed by a full parse of both shipped objects that lands exactly on EOF.
 * Where this header and `doc/rccobj.txt` (the recovered 0.7 doc) disagree, the
 * loader and the data win: the doc predates four of the six sub-tables and the
 * extra per-record field, and states major 0 / minor 7 where `rccobj.h`
 * (`OBJECT_MAJOR_VERSION 2`, `OBJECT_MINOR_VERSION 17`) and the shipped files
 * agree on 2.x.
 *
 * FILE LAYOUT AS IMPLEMENTED (all integers little-endian, decoded byte-by-byte
 * so host byte order is irrelevant):
 *
 *   +0x00  char magic[8]      "RCC-OBJ\0"                       (magic check)
 *   +0x08  uint32 major       must be exactly 2, else hard error
 *   +0x0c  uint32 minor       17 preferred; anything else is a WARNING and the
 *                             object still loads (this is why DEFAULT.RPC 2.1
 *                             loads in the retail engine)
 *   +0x10  uint32 infoOffset  offset of the info table, from the object base
 *   +0x14  ...    pcode       bytecode, addressed by base-relative offsets
 *   .......    string heap    NUL-terminated strings, strictly increasing,
 *                             tiled with no slack from the first string offset
 *                             to infoOffset (verified on both shipped objects)
 *   infoOffset:
 *     uint32 serviceCount    then serviceCount records
 *     uint32 routineCount    then routineCount records
 *     uint32 primCount       then primCount records
 *     uint32 natCount        then natCount records
 *     uint32 entitySize      this object's entity-table size (see below)
 *     uint32 globalCount     COUNT ONLY — no per-global bytes exist in the file
 *     uint32 stringCount     then stringCount x uint32 heap offsets
 *   <EOF>
 *
 * RECORD LAYOUTS (they are NOT uniform; the notes' "name\0 + u32 + u16" applies
 * to Services and Routines only):
 *
 *   Service  name\0  uint32 codeAddr  uint16 sourceFileIndex
 *   Routine  name\0  uint32 codeAddr  uint16 sourceFileIndex
 *   Prim     name\0  uint16 nativeId  uint8  arity
 *   Nat      name\0  uint8  valueType
 *   Global   (nothing — the table is a count)
 *   String   uint32 heapOffset
 *
 * THE 2-BYTE FIELD, RESOLVED. `rcc-pcode.md` lists the u16 after the address as
 * "meaning unknown". It is an index into the object's string table, and the
 * string it names is the SOURCE SCRIPT FILE the routine was compiled from.
 * Proof: the retail symbolicator (decomp:78791) formats
 * `DAT_0052e5e4 + *(short*)(record+8) * 4` as a file name, and on shipped data
 * every routine from one source file shares the value — SCRIPTS.RPC `A1_In` ->
 * 1120 -> "prison.s", DEFAULT.RPC `SearchItems` -> 564 -> "invent.s". The same
 * slot on a Prim record instead holds the native's code identity, which is
 * exactly `0xffff - i` for the i'th prim in both files (the VM's convention that
 * native code pointers are negative), and the following byte is the declared
 * argument count — the retail `pcode` console command prints it as `name(%d)`
 * (decomp:78602). Arity values observed: 0..9.
 *
 * THE RUNTIME STRING TABLE IS LONGER THAN THE STRING TABLE. The retail loader
 * allocates `(stringNats + stringCount + serviceCount) * 4` and appends every
 * SERVICE NAME after the strings (decomp:78419-78428), so a source-file index
 * may address either range. `Object_String` reproduces that extended table; the
 * string-typed-nat slots the retail allocation reserves are filled at runtime,
 * never from the file, and are not modelled here.
 *
 * ENTITY SIZE. `loader-validation.md` §6.2 says the loader "asserts an entity
 * size of 0x1bc = 444". It does not: the loader `Sys_DPrintf`s
 * "entsize is %d, actual is %d" with the file's value against the engine's
 * compiled-in 444 and continues either way (decomp:78397). The shipped objects
 * carry 332 (DEFAULT.RPC) and 400 (SCRIPTS.RPC), i.e. both "mismatch". The port
 * reports the difference as a diagnostic and never rejects on it.
 *
 * STRICTER THAN THE ORIGINAL, ON PURPOSE. The retail loader trusts the blob
 * completely: it never bounds-checks a count, a name terminator, a string offset
 * or a code address, and it reads the info table wherever `infoOffset` points.
 * Every one of those is checked here, so a truncated or hostile `.RPC` becomes
 * an `object_result` instead of an out-of-bounds read. The extra rules are
 * listed at each `Object_Load` step and none of them fires on shipped data.
 *
 * LIFETIME. The object BORROWS the blob: every `name`, string and code pointer
 * points into the caller's buffer, which must outlive the `PcodeObject` (the
 * retail engine is the same — `DAT_0052e5f8` is the resource-manager blob and
 * the tables hold pointers into it). `Object_Free` releases only the index
 * arrays this loader allocates, never the blob.
 *
 * Platform surface: PAL_Mem_Alloc / PAL_Mem_Free only. No libc beyond
 * <stddef.h>/<stdint.h> (the name scan and the case-insensitive compare are
 * hand-rolled, so `make -C src/engine boundary` stays clean). Case-insensitive
 * name lookup is not a convenience: the retail lookups use `__strcmpi`
 * (decomp:71908, 71998, 72153, 78188), so `Object_Find*` must be too.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_PCODE_OBJECT_H
#define TNP_PCODE_OBJECT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned constants                                                    */
/* ------------------------------------------------------------------ */

/* "RCC-OBJ\0" — the 8 bytes the retail loader strcmp's against DAT_005160b8. */
#define OBJECT_MAGIC "RCC-OBJ"
#define OBJECT_MAGIC_SIZE 8u

/*
 * Header size: magic(8) + major(4) + minor(4) + infoOffset(4). The bytecode
 * region starts here; the retail loader never reads bytes 0..0x13 as code.
 */
#define OBJECT_HEADER_SIZE 0x14u

/*
 * major must equal 2 exactly (retail: "ERROR: Old object file (%d.%d) != (2,17)"
 * and the load is abandoned). minor 17 is preferred, not required (retail prints
 * "WARNING: Old object file ..." and continues) — DEFAULT.RPC 2.1 depends on it.
 */
#define OBJECT_MAJOR_REQUIRED  2u
#define OBJECT_MINOR_PREFERRED 17u

/*
 * The retail loader materialises every Services/Routines/Prims/Nats record at a
 * 0x10 stride (decomp:78299, 78326, 78352, 78394). Kept as a documented constant
 * so the interpreter lane can share the retail record slots if it wants to; this
 * port's own record is `ObjectEntry` and is host-sized.
 */
#define OBJECT_RECORD_STRIDE 0x10u

/*
 * The engine's own compiled-in entity size, used by the retail loader only in
 * its "entsize is %d, actual is %d" debug print. NOT an assertion and NOT the
 * value any shipped object carries (332 and 400).
 */
#define OBJECT_ENTITY_SIZE_ENGINE 0x1bcu

/*
 * Observed on 31 of the 446 routines in DEFAULT.RPC: codeAddr 0xffffffff with
 * sourceFileIndex 0, and string 0 of that object is "NULL". Read as an
 * undefined / forward-declared routine — the pairing is the evidence, the
 * interpretation is not proven, so it is treated as "no code" and never
 * dereferenced.
 */
#define OBJECT_CODEADDR_NONE 0xffffffffu

/*
 * Nat valueType values, matching `RCCVarType_t` in rccobj.h (VTYPE_VOID=0 ..
 * VTYPE_ENTITY=5). Shipped objects use only 1 (int), 2 (float) and 3 (string);
 * the retail loader special-cases 3 when sizing its string array, which is what
 * pins 3 = VTYPE_STRING.
 */
#define OBJECT_VTYPE_VOID    0u
#define OBJECT_VTYPE_INT     1u
#define OBJECT_VTYPE_FLOAT   2u
#define OBJECT_VTYPE_STRING  3u
#define OBJECT_VTYPE_CODE    4u
#define OBJECT_VTYPE_ENTITY  5u

/* Buffer size for ObjectWarnings::text. */
#define OBJECT_WARN_TEXT 160u

/* ------------------------------------------------------------------ */
/* Result codes                                                        */
/* ------------------------------------------------------------------ */

/*
 * OBJECT_ERR_VERSION is the only error the retail engine also treats as fatal by
 * version (major != 2). OBJECT_ERR_TRUNCATED covers "a record, a name terminator
 * or the table run does not fit in the bytes supplied" — the class of failure the
 * original silently reads past. OBJECT_ERR_RANGE covers values that fit but are
 * impossible: a string offset outside the heap, a code address inside the info
 * table, a string offset inside the header.
 */
typedef enum object_result {
    OBJECT_OK            =  0,
    OBJECT_ERR_NULL      = -1,  /* NULL blob or NULL out-pointer            */
    OBJECT_ERR_SHORT     = -2,  /* blob smaller than the 0x14 header        */
    OBJECT_ERR_MAGIC     = -3,  /* not "RCC-OBJ\0"                          */
    OBJECT_ERR_VERSION   = -4,  /* major != 2 (retail: hard error)          */
    OBJECT_ERR_TRUNCATED = -5,  /* a table or name runs past the end        */
    OBJECT_ERR_RANGE     = -6,  /* an offset/address points where it cannot */
    OBJECT_ERR_MEMORY    = -7   /* PAL_Mem_Alloc failed                     */
} object_result;

/* Stable text for an object_result. Static storage, never NULL. */
const char *Object_StatusText(object_result r);

/* ------------------------------------------------------------------ */
/* The six sub-tables                                                  */
/* ------------------------------------------------------------------ */

/*
 * Which of the six info-table sub-tables is meant in the generic accessors.
 * GLOBALS and STRINGS are listed for completeness but have no `ObjectEntry`
 * array — the first is a bare count, the second an array of heap offsets — so
 * `Object_Table` returns NULL for both and `Object_TableCount` still answers.
 */
typedef enum object_table {
    OBJECT_TABLE_SERVICES = 0,
    OBJECT_TABLE_ROUTINES = 1,
    OBJECT_TABLE_PRIMS    = 2,
    OBJECT_TABLE_NATS     = 3,
    OBJECT_TABLE_GLOBALS  = 4,
    OBJECT_TABLE_STRINGS  = 5,
    OBJECT_TABLE_COUNT    = 6
} object_table;

/* Stable name for a sub-table ("Services", "Routines", ...). Never NULL. */
const char *Object_TableName(object_table table);

/*
 * One parsed record, shared by the four name-keyed tables. Which fields carry
 * data depends on the table; the on-disk record determines it:
 *
 *   Services  name, codeAddr, sourceFileIndex (aux unused, 0)
 *   Routines  name, codeAddr, sourceFileIndex (aux unused, 0)
 *   Prims     name, nativeId in `field2`, arity in `aux`; codeAddr is 0 because
 *             the file stores no code address — the retail loader zeroes that
 *             slot (decomp:78339) and the engine fills it with the host
 *             function pointer when it registers the native.
 *   Nats      name, valueType in `aux`; codeAddr and field2 are 0.
 */
typedef struct ObjectEntry {
    const char *name;    /* points into the blob, never NULL            */
    uint32_t    codeAddr; /* base-relative bytecode offset, or NONE     */
    uint16_t    field2;   /* Services/Routines: string index (source
                             file). Prims: native identity 0xffff-i.    */
    uint8_t     aux;      /* Prims: declared arity. Nats: OBJECT_VTYPE_*.
                             Otherwise 0 (no third on-disk field).      */
    uint8_t     isSource; /* 1 for Services/Routines (field2 is a source-file
                             string index); 0 for Prims/Nats/others          */
} ObjectEntry;

/* ------------------------------------------------------------------ */
/* PcodeObject                                                         */
/* ------------------------------------------------------------------ */

typedef struct PcodeObject {
    /* --- header ---------------------------------------------------- */
    uint32_t majorVersion;      /* always OBJECT_MAJOR_REQUIRED on success */
    uint32_t minorVersion;      /* 17 for SCRIPTS.RPC, 1 for DEFAULT.RPC   */
    uint32_t infoOffset;        /* info table, from the object base        */
    uint32_t entitySize;        /* the object's own entity-table size      */
    uint32_t globalCount;       /* globals declared; no per-global bytes   */

    /* --- name-keyed tables ----------------------------------------- */
    ObjectEntry *services;  uint32_t serviceCount;
    ObjectEntry *routines;  uint32_t routineCount;
    ObjectEntry *prims;     uint32_t primCount;
    ObjectEntry *nats;      uint32_t natCount;

    /* --- string table ---------------------------------------------- */
    const uint32_t *stringOffsets; /* raw base-relative heap offsets       */
    uint32_t        stringCount;

    /* --- regions ---------------------------------------------------- */
    const uint8_t *blob;        /* the caller's buffer, borrowed           */
    size_t         blobSize;
    const uint8_t *code;        /* blob + OBJECT_HEADER_SIZE               */
    size_t         codeSize;    /* stringHeap - (blob + OBJECT_HEADER_SIZE)*/
    const uint8_t *stringHeap;  /* first string offset                     */
    size_t         stringHeapSize; /* infoOffset - stringHeap              */

    /* --- closure ---------------------------------------------------- */
    size_t consumed;            /* bytes the parse accounted for           */
} PcodeObject;

/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

/*
 * Non-fatal findings, filled by Object_Load (the argument may be NULL). Each
 * flag is 0 or 1; `text` holds one line per finding, in the order below, and ""
 * when there is none. The first two reproduce the retail wording (the minor
 * mismatch via CON_Printf, the entity size via the level-1 debug print), so a
 * port log can be diffed against the original's; the rest are this port's own
 * integrity checks and none of them fires on shipped data.
 */
typedef struct ObjectWarnings {
    int      minorMismatch;      /* minor != 17 (retail warns, loads)      */
    int      entitySizeMismatch; /* entitySize != OBJECT_ENTITY_SIZE_ENGINE */
    int      trailingBytes;      /* the tables stopped before EOF          */
    int      unknownNatType;     /* a nat valueType > OBJECT_VTYPE_ENTITY  */
    int      unresolvableSource; /* a sourceFileIndex outside the table    */
    char     text[OBJECT_WARN_TEXT];
} ObjectWarnings;

/* ------------------------------------------------------------------ */
/* Load / free                                                         */
/* ------------------------------------------------------------------ */

/*
 * Object_Load — validate `blob` (len bytes) as an RCC object and build the
 * index. `outObject` receives a heap `PcodeObject` owned by the caller; release
 * it with Object_Free. `outWarnings` may be NULL.
 *
 * Checks, in order: non-NULL arguments; len >= 0x14; the magic; major == 2;
 * infoOffset inside the blob and at or past the header; every sub-table count
 * small enough that its minimum-size records fit in what is left; every name
 * NUL-terminated before the end; the three trailing counts and the string
 * offsets; then, per record, that a code address is either OBJECT_CODEADDR_NONE
 * or below infoOffset, and that every string offset lies in
 * [OBJECT_HEADER_SIZE, infoOffset) and terminates before infoOffset.
 *
 * A minor version other than 17, an entity size other than 444, trailing bytes
 * after the last table, an out-of-range nat valueType or source-file index are
 * diagnostics, not errors: the object still loads.
 */
object_result Object_Load(const void *blob, size_t len,
                          PcodeObject **outObject, ObjectWarnings *outWarnings);

/* Release a PcodeObject and its index arrays. The blob is not touched.
 * NULL is a no-op. */
void Object_Free(PcodeObject *object);

/* ------------------------------------------------------------------ */
/* Counts                                                              */
/* ------------------------------------------------------------------ */

uint32_t Object_ServiceCount(const PcodeObject *o);
uint32_t Object_RoutineCount(const PcodeObject *o);
uint32_t Object_PrimCount(const PcodeObject *o);
uint32_t Object_NatCount(const PcodeObject *o);
uint32_t Object_GlobalCount(const PcodeObject *o);
uint32_t Object_StringCount(const PcodeObject *o);

/*
 * Generic table access for reporting/validation. `Object_Table` returns the
 * entry array (NULL for Globals and Strings, which have no records) and stores
 * the count in `*outCount` (0 for those two). `Object_TableCount` is the count
 * alone. Both tolerate a NULL object and an out-of-range table.
 */
const ObjectEntry *Object_Table(const PcodeObject *o, object_table table,
                                uint32_t *outCount);
uint32_t Object_TableCount(const PcodeObject *o, object_table table);

/* ------------------------------------------------------------------ */
/* Lookup                                                              */
/* ------------------------------------------------------------------ */

/*
 * Name lookups are linear scans that return the FIRST case-insensitive match,
 * exactly like the retail scans over DAT_0052e5e8/e5e0/e5ec/e5f0. NULL when the
 * name is absent. A NULL `name` yields NULL rather than matching an empty name.
 *
 * "First" is not academic: DEFAULT.RPC contains case-variant collisions —
 * services "Rhoid" (140) and "RHOID" (158), routines "Rhoid_Init" (373) /
 * "RHOID_Init" (398) and "RhoidAI" (374) / "RHOIDAI" (399). A lookup for
 * "RHOID" answers record 140, the mixed-case one, because the retail compare is
 * __strcmpi and stops at the first hit. A reimplementation that compares
 * case-sensitively, or that prefers the exactly-cased record, resolves those
 * three names to different code than the original does. SCRIPTS.RPC has no
 * collisions in any table.
 */
const ObjectEntry *Object_FindService(const PcodeObject *o, const char *name);
const ObjectEntry *Object_FindRoutine(const PcodeObject *o, const char *name);
const ObjectEntry *Object_FindPrim(const PcodeObject *o, const char *name);
const ObjectEntry *Object_FindNat(const PcodeObject *o, const char *name);

/* Index of the matching record within its table, or -1. */
int Object_IndexOfService(const PcodeObject *o, const char *name);
int Object_IndexOfRoutine(const PcodeObject *o, const char *name);
int Object_IndexOfPrim(const PcodeObject *o, const char *name);
int Object_IndexOfNat(const PcodeObject *o, const char *name);

/*
 * Exact code-address lookups. OBJECT_CODEADDR_NONE is never matched: a routine
 * with no code is not the owner of address 0xffffffff. NULL when absent.
 */
const ObjectEntry *Object_FindServiceByAddr(const PcodeObject *o, uint32_t addr);
const ObjectEntry *Object_FindRoutineByAddr(const PcodeObject *o, uint32_t addr);

/*
 * Prim identity lookup: the `field2` value a prim's record carries (0xffff-i for
 * the i'th prim on shipped data). NULL when absent.
 */
const ObjectEntry *Object_FindPrimByIdentity(const PcodeObject *o, uint16_t identity);

/*
 * Symbolication: the routine whose code address is the greatest one at or below
 * `addr`, which is what the retail `whatis`-style command computes
 * (decomp:78774-78793) to print "<routine>+<offset>". Ties resolve to the first
 * such record. NULL when no routine starts at or before `addr`.
 */
const ObjectEntry *Object_RoutineContaining(const PcodeObject *o, uint32_t addr);

/* ------------------------------------------------------------------ */
/* Strings, source files, code                                         */
/* ------------------------------------------------------------------ */

/*
 * The runtime string table: indices [0, stringCount) are the heap strings and
 * indices [stringCount, stringCount + serviceCount) are the service names, in
 * table order — the same extended array the retail loader builds
 * (decomp:78419-78428). Negative or out-of-range indices yield NULL.
 */
const char *Object_String(const PcodeObject *o, int32_t index);

/*
 * Reverse string-table lookup: the index of `text` in the object's extended
 * string table, case-insensitively, or 0 on a miss. This reproduces the retail
 * interner FUN_00459d70 (__strcmpi scan of PC_Strings, 0 on miss). It is the
 * `name -> entity+0x1c` path the spawn-key table defers (PD-E4).
 */
int32_t Object_StringIndex(const PcodeObject *o, const char *text);

/*
 * The index whose Object_String() is exactly the pointer `s`, or -1. For a string the
 * interpreter pushed itself: identity, not a text search, so duplicates stay distinct.
 */
int32_t Object_StringIdentity(const PcodeObject *o, const char *s);

/*
 * The source script file a Services/Routines record was compiled from, i.e. the
 * resolved meaning of ObjectEntry::field2. The retail reader treats the index as
 * a SIGNED short, and so does this. NULL when it does not resolve (also NULL for
 * a Prim or Nat record, whose field2 is not a string index).
 */
const char *Object_SourceFile(const PcodeObject *o, const ObjectEntry *entry);

/* The i'th string's raw base-relative heap offset (0 when i >= stringCount). */
uint32_t Object_StringOffset(const PcodeObject *o, uint32_t index);

/*
 * Resolve a base-relative code address to a pointer. On success returns a
 * pointer into the blob and stores the number of bytes readable from it (up to
 * the end of the code region, i.e. the start of the string heap) in `*avail`;
 * `avail` may be NULL. Returns NULL for OBJECT_CODEADDR_NONE, for an address
 * outside [OBJECT_HEADER_SIZE, stringHeap), and for a NULL object — so a caller
 * can never walk out of the blob through this seam. Object_Load rejects any
 * Service or Routine address this function would refuse.
 */
const uint8_t *Object_CodeAt(const PcodeObject *o, uint32_t addr, size_t *avail);

/*
 * The object's own summary line, `major.minor services:%u routines:%u
 * prims:%u nats:%u globals:%u strings:%u code:%u heap:%u`, into `out`. Returns
 * `out`. Used by the probe and by any console command that wants to print the
 * same census the retail `pcode` command prints (decomp:78125-78130).
 */
char *Object_Describe(const PcodeObject *o, char *out, size_t outCap);

#ifdef __cplusplus
}
#endif

#endif /* TNP_PCODE_OBJECT_H */
