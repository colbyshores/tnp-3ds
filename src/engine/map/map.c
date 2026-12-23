/*
 * map.c — Take No Prisoners (Vampire engine) MAP subsystem implementation.
 *
 * Port of `ParseVBMFile` 0x493f00 (11172 B, 1 caller), `Grid_InsertFace`
 * 0x496ad0, `BuildFaceCellGrid` 0x496cd0, `Grid_CellRangeForSphere` 0x46dc00 and
 * `Grid_BisectByZ` 0x463a40, per research/notes/analysis/map-geometry.md and
 * research/notes/analysis/loader-validation.md §1. See map.h for the per-field
 * citations; this file repeats them only where a choice was made.
 *
 * No libc beyond <stdarg.h>/<stddef.h>/<stdint.h>. No renderer, no entity
 * subsystem, no platform API beyond PAL_Log.
 *
 * Provenance: spec-derived (GPL v2 posture), see map.h.
 */
#include "map.h"

#include "pal.h"
#include "resource.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

_Static_assert(sizeof (float) == 4u, "VBM floats are IEEE-754 binary32");
_Static_assert(sizeof (int16_t) == 2u, "int16 is 2 bytes");
_Static_assert(sizeof (int32_t) == 4u, "int32 is 4 bytes");

/* ILP32 layout assertions — the offsets the Phase 2 notes pin are Win32 offsets.
 * On LP64 the pointer fields widen the records; field order is unchanged
 * (README PD-1). `make -C tests layout` compiles this file with -m32 to prove
 * them. */
#if UINTPTR_MAX == 0xffffffffu
_Static_assert(sizeof (MapVertex) == 0x0cu, "vertex stride 0x0c");
_Static_assert(sizeof (MapPlane) == 0x18u, "plane stride 0x18");
_Static_assert(offsetof (MapPlane, dist) == 0x0cu, "plane dist at +0x0c");
_Static_assert(offsetof (MapPlane, flag14) == 0x14u, "plane flag at +0x14");
_Static_assert(sizeof (MapTexSys) == 0x1cu, "texsys stride 0x1c");
_Static_assert(sizeof (MapKeyValuePair) == 0x40u, "kv pair stride 0x40");
_Static_assert(offsetof (MapKeyValuePair, value) == 0x20u, "kv value at +0x20");
_Static_assert(sizeof (MapTexture) == 0x20u, "texture record stride 0x20");
_Static_assert(offsetof (MapTexture, resourceId) == 0x04u, "resourceId at +0x04");
_Static_assert(offsetof (MapTexture, invHeight) == 0x08u, "invHeight at +0x08");
_Static_assert(offsetof (MapTexture, invWidth) == 0x0cu, "invWidth at +0x0c");
_Static_assert(offsetof (MapTexture, mip) == 0x10u, "mip[0] at +0x10");
_Static_assert(sizeof (MapFace) == 0x88u, "face stride 0x88");
_Static_assert(offsetof (MapFace, flags) == 0x04u, "face flags at +0x04");
_Static_assert(offsetof (MapFace, mins) == 0x08u, "face mins at +0x08");
_Static_assert(offsetof (MapFace, maxs) == 0x14u, "face maxs at +0x14");
_Static_assert(offsetof (MapFace, plane) == 0x20u, "face plane at +0x20");
_Static_assert(offsetof (MapFace, vertexCount) == 0x24u, "face vertexCount at +0x24");
_Static_assert(offsetof (MapFace, vertices) == 0x28u, "face vertices at +0x28");
_Static_assert(offsetof (MapFace, vertexColors) == 0x2cu, "face vertexColors at +0x2c");
_Static_assert(offsetof (MapFace, triangleIndices) == 0x30u, "face triangles at +0x30");
_Static_assert(offsetof (MapFace, texSys) == 0x34u, "face texsys at +0x34");
_Static_assert(offsetof (MapFace, textureId) == 0x38u, "face textureId at +0x38");
_Static_assert(offsetof (MapFace, lightWidth) == 0x3au, "face samplesU at +0x3a");
_Static_assert(offsetof (MapFace, lightHeight) == 0x3cu, "face samplesV at +0x3c");
_Static_assert(offsetof (MapFace, uv) == 0x40u, "face uv at +0x40");
_Static_assert(offsetof (MapFace, f50) == 0x50u, "face f50 at +0x50");
_Static_assert(offsetof (MapFace, lightmap) == 0x54u, "face lightmap at +0x54");
_Static_assert(offsetof (MapFace, mipCache) == 0x58u, "face mipCache at +0x58");
_Static_assert(offsetof (MapFace, dimCount) == 0x68u, "face dimCount at +0x68");
_Static_assert(offsetof (MapFace, dims) == 0x6cu, "face dims at +0x6c");
_Static_assert(offsetof (MapFace, dimColors) == 0x70u, "face dimColors at +0x70");
_Static_assert(offsetof (MapFace, mungePending) == 0x74u, "face mungePending at +0x74");
_Static_assert(offsetof (MapFace, lightStamp) == 0x78u, "face lightStamp at +0x78");
_Static_assert(offsetof (MapFace, expandedCount) == 0x7du, "face expandedCount at +0x7d");
_Static_assert(offsetof (MapFace, expandedIndices) == 0x80u, "face expandedIndices at +0x80");
_Static_assert(offsetof (MapFace, zeroed_84) == 0x84u, "face zeroed_84 at +0x84");
_Static_assert(sizeof (MapFaceCellRecord) == 0x14u, "cell record is 20 bytes");
_Static_assert(offsetof (MapFaceCellRecord, runMaxZ) == 0x04u, "cell +0x04");
_Static_assert(offsetof (MapFaceCellRecord, runMinZ) == 0x08u, "cell +0x08");
_Static_assert(offsetof (MapFaceCellRecord, bisectZ) == 0x0cu, "cell +0x0c");
_Static_assert(offsetof (MapFaceCellRecord, floorAscZ) == 0x10u, "cell +0x10");
_Static_assert(sizeof (MapWorldActor) == 0x1cu, "world actor stride 0x1c");
_Static_assert(offsetof (MapWorldActor, kvCount) == 0x10u, "actor kvCount at +0x10");
_Static_assert(offsetof (MapWorldActor, kvIndices) == 0x14u, "actor kvIndices at +0x14");
_Static_assert(sizeof (MapDimmer) == 0x30u, "dimmer stride 0x30");
_Static_assert(offsetof (MapDimmer, name) == 0x08u, "dimmer name at +0x08");
_Static_assert(offsetof (MapDimmer, intensity) == 0x28u, "dimmer intensity at +0x28");
_Static_assert(sizeof (MapBspNode) == 0x5cu, "bsp node stride 0x5c");
_Static_assert(offsetof (MapBspNode, mins) == 0x14u, "bsp mins at +0x14");
_Static_assert(offsetof (MapBspNode, maxs) == 0x20u, "bsp maxs at +0x20");
_Static_assert(sizeof (MapPolyobj) == 0xecu, "polyobj stride 0xec");
_Static_assert(offsetof (MapPolyobj, startFace) == 0xc4u, "polyobj startFace at +0xc4");
_Static_assert(offsetof (MapPolyobj, faceCount) == 0xc8u, "polyobj faceCount at +0xc8");
_Static_assert(sizeof (MapDimRef) == 0x08u, "dim ref stride 8");
_Static_assert(offsetof (MapDimRef, staticMap) == 0x04u, "dim ref staticMap at +0x04");
#endif

/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

#define MAP_MSG_BUF 512

static char g_mapError[MAP_MSG_BUF];

static void mf_push(char *dst, size_t cap, size_t *n, char c)
{
    if (*n + 1u < cap) {
        dst[(*n)++] = c;
    }
}

static size_t mf_digits(char *num, unsigned long v, unsigned base)
{
    char tmp[24];
    size_t n = 0;
    size_t len = 0;

    if (v == 0UL) {
        num[0] = '0';
        return 1u;
    }
    while (v != 0UL) {
        unsigned d = (unsigned) (v % base);
        tmp[n++] = (char) ((d < 10u) ? ('0' + d) : ('a' + (d - 10u)));
        v /= base;
    }
    while (n != 0u) {
        num[len++] = tmp[--n];
    }
    return len;
}

/* Minimal formatter: %s %d %u %x %% only, so no libc <stdio.h> is needed. */
static void map_format(char *dst, size_t cap, const char *fmt, va_list ap)
{
    size_t n = 0;
    char num[24];

    if (cap == 0u) {
        return;
    }
    while (*fmt != '\0') {
        if (*fmt != '%') {
            mf_push(dst, cap, &n, *fmt++);
            continue;
        }
        fmt++;
        switch (*fmt) {
        case '\0':
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL) {
                s = "(null)";
            }
            while (*s != '\0') {
                mf_push(dst, cap, &n, *s++);
            }
            break;
        }
        case 'd': {
            int v = va_arg(ap, int);
            unsigned long u;
            size_t len;
            size_t i;
            if (v < 0) {
                mf_push(dst, cap, &n, '-');
                u = (unsigned long) (-(long) v);
            } else {
                u = (unsigned long) v;
            }
            len = mf_digits(num, u, 10u);
            for (i = 0; i < len; i++) {
                mf_push(dst, cap, &n, num[i]);
            }
            break;
        }
        case 'u': {
            unsigned long u = va_arg(ap, unsigned);
            size_t len = mf_digits(num, u, 10u);
            size_t i;
            for (i = 0; i < len; i++) {
                mf_push(dst, cap, &n, num[i]);
            }
            break;
        }
        case 'x': {
            unsigned long u = va_arg(ap, unsigned);
            size_t len = mf_digits(num, u, 16u);
            size_t i;
            for (i = 0; i < len; i++) {
                mf_push(dst, cap, &n, num[i]);
            }
            break;
        }
        case '%':
            mf_push(dst, cap, &n, '%');
            break;
        default:
            mf_push(dst, cap, &n, '%');
            mf_push(dst, cap, &n, *fmt);
            break;
        }
        if (*fmt != '\0') {
            fmt++;
        }
    }
    dst[(n < cap) ? n : (cap - 1u)] = '\0';
}

static void map_err(Map *map, map_result code, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    map_format(g_mapError, sizeof g_mapError, fmt, ap);
    va_end(ap);
    if (map != NULL) {
        map->status = code;
    }
}

static int g_headerCheck = 1;    /* Map_SetHeaderCheck */

static void map_warn(const char *fmt, ...)
{
    char buf[MAP_MSG_BUF];
    va_list ap;

    va_start(ap, fmt);
    map_format(buf, sizeof buf, fmt, ap);
    va_end(ap);
    PAL_Log(buf);
}

const char *Map_LastError(void)
{
    return g_mapError;
}

const char *Map_StatusText(map_result r)
{
    switch (r) {
    case MAP_OK:           return "ok";
    case MAP_ERR_RESOURCE: return "resource load failed";
    case MAP_ERR_FORMAT:   return "malformed VBM";
    case MAP_ERR_MEMORY:   return "zone allocation failed";
    case MAP_ERR_ARG:      return "bad argument";
    case MAP_ERR_NOZONE:   return "no current zone";
    }
    return "unknown";
}

/* ------------------------------------------------------------------ */
/* Little-endian decode                                                */
/* ------------------------------------------------------------------ */

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t) ((unsigned) p[0] | ((unsigned) p[1] << 8));
}

static int16_t rd_i16(const uint8_t *p)
{
    return (int16_t) rd_u16(p);
}

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t) p[0]
         | ((uint32_t) p[1] << 8)
         | ((uint32_t) p[2] << 16)
         | ((uint32_t) p[3] << 24);
}

static int32_t rd_i32(const uint8_t *p)
{
    return (int32_t) rd_u32(p);
}

static float rd_f32(const uint8_t *p)
{
    float f;
    uint8_t *bits = (uint8_t *) (void *) &f;

    bits[0] = p[0];
    bits[1] = p[1];
    bits[2] = p[2];
    bits[3] = p[3];
    return f;
}

static void map_copy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *) dst;
    const uint8_t *s = (const uint8_t *) src;
    size_t i;

    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
}

static void map_zero(void *dst, size_t n)
{
    uint8_t *d = (uint8_t *) dst;
    size_t i;

    for (i = 0; i < n; i++) {
        d[i] = 0u;
    }
}

static int map_streq_ni(const char *a, const char *b, size_t cap)
{
    size_t i;

    for (i = 0; i < cap; i++) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char) (ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char) (cb + ('a' - 'A'));
        }
        if (ca != cb) {
            return 0;
        }
        if (ca == '\0') {
            return 1;
        }
    }
    return 1;
}

static void map_copy_str(char *dst, size_t dstsz, const uint8_t *src, size_t srcsz)
{
    size_t i = 0;

    while (i + 1u < dstsz && i < srcsz && src[i] != 0u) {
        dst[i] = (char) src[i];
        i++;
    }
    dst[i] = '\0';
}

/* ------------------------------------------------------------------ */
/* Blob reader with bounds checking                                   */
/* ------------------------------------------------------------------ */

/*
 * The original seeked inside the pack to `sectionOffset + base` and read
 * sequentially (SafeRead/SafeReadShort/SafeReadFloat). Here the blob is already
 * in memory, so "seek" is a cursor assignment and every read is bounds-checked
 * against the blob length — the hardening recorded as README PD-5.
 */
typedef struct MapReader {
    const uint8_t *base;
    size_t         size;
    size_t         pos;
    int            bad;
} MapReader;

static int map_seek(MapReader *r, int32_t offset)
{
    if (offset < 0 || (size_t) offset > r->size) {
        r->bad = 1;
        return 0;
    }
    r->pos = (size_t) offset;
    return 1;
}

static const uint8_t *map_take(MapReader *r, size_t n)
{
    const uint8_t *p;

    if (r->bad || n > r->size || r->pos > r->size - n) {
        r->bad = 1;
        return NULL;
    }
    p = r->base + r->pos;
    r->pos += n;
    return p;
}

static int rd_i16_at(MapReader *r, int32_t *out)
{
    const uint8_t *p = map_take(r, 2u);

    if (p == NULL) {
        return 0;
    }
    *out = rd_i16(p);
    return 1;
}

static int rd_u16_at(MapReader *r, uint32_t *out)
{
    const uint8_t *p = map_take(r, 2u);

    if (p == NULL) {
        return 0;
    }
    *out = rd_u16(p);
    return 1;
}

static int rd_i32_at(MapReader *r, int32_t *out)
{
    const uint8_t *p = map_take(r, 4u);

    if (p == NULL) {
        return 0;
    }
    *out = rd_i32(p);
    return 1;
}

static int rd_f32_at(MapReader *r, float *out)
{
    const uint8_t *p = map_take(r, 4u);

    if (p == NULL) {
        return 0;
    }
    *out = rd_f32(p);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Zone allocation: live blocks, scratch blocks, rolling arenas        */
/* ------------------------------------------------------------------ */

/*
 * Every section is one tagged block, exactly as map-geometry.md §2 records
 * (`MM_TagMalloc(size, 5, 0, "<name>")`), and the tag strings are reproduced
 * verbatim because they are the loader's own labels. The port also records each
 * block so Map_Free can release precisely this level (README PD-2).
 *
 * The ledger array is deliberately NOT on its own list: it is allocated and
 * released by hand, so releasing a level can never free the bookkeeping that is
 * still being walked.
 */
static int blocklist_add(Map *map, MapBlockList *list, void *block)
{
    if (list->count == list->cap) {
        uint32_t cap = (list->cap == 0u) ? 64u : list->cap * 2u;
        void **fresh = (void **) Zone_TagAlloc(map->zone, (size_t) cap * sizeof (void *),
                                               ZONE_TAG_LEVEL, NULL, "map blocklist");
        uint32_t i;

        if (fresh == NULL) {
            return 0;
        }
        for (i = 0; i < list->count; i++) {
            fresh[i] = list->items[i];
        }
        if (list->items != NULL) {
            Zone_Free(map->zone, list->items);
        }
        list->items = fresh;
        list->cap = cap;
    }
    list->items[list->count++] = block;
    return 1;
}

static void blocklist_remove(Map *map, MapBlockList *list, void *block)
{
    uint32_t i;

    for (i = 0; i < list->count; i++) {
        if (list->items[i] == block) {
            list->items[i] = list->items[list->count - 1u];
            list->count--;
            return;
        }
    }
}

static void blocklist_release(Map *map, MapBlockList *list)
{
    while (list->count != 0u) {
        list->count--;
        if (list->items[list->count] != NULL) {
            Zone_Free(map->zone, list->items[list->count]);
        }
    }
    if (list->items != NULL) {
        Zone_Free(map->zone, list->items);
        list->items = NULL;
    }
    list->cap = 0u;
}

static void *map_alloc(Map *map, size_t count, size_t elem, const char *tag)
{
    size_t bytes;
    void *block;

    if (count != 0u && elem > (size_t) -1 / count) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': section '%s' size overflow",
                map->name, tag);
        return NULL;
    }
    bytes = count * elem;
    if (bytes == 0u) {
        return NULL;
    }
    block = Zone_TagAlloc(map->zone, bytes, ZONE_TAG_LEVEL, NULL, tag);
    if (block == NULL) {
        map_err(map, MAP_ERR_MEMORY, "map '%s': zone refused %u bytes for '%s'",
                map->name, (unsigned) bytes, tag);
        return NULL;
    }
    map_zero(block, bytes);
    if (!blocklist_add(map, &map->live, block)) {
        map_err(map, MAP_ERR_MEMORY, "map '%s': zone refused bookkeeping", map->name);
        Zone_Free(map->zone, block);
        return NULL;
    }
    map->bytesAllocated += bytes;
    return block;
}

/*
 * Scratch allocations (README PD-16). Same zone and tag as the level data — so
 * the original's `MM_FreeTags(5,5)` would still have reclaimed them — but kept
 * on a separate ledger because they die during the load, not with the level.
 * That is the port's answer to map-geometry.md §9's caveat: the original's parse
 * transients lived on the CRT heap and were freed inside BuildFaceCellGrid, not
 * in VP_FreeLevel, so a port must free them explicitly and early.
 */
static void *map_scratch(Map *map, size_t count, size_t elem, const char *tag)
{
    size_t bytes;
    void *block;

    if (count != 0u && elem > (size_t) -1 / count) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': scratch '%s' size overflow",
                map->name, tag);
        return NULL;
    }
    bytes = count * elem;
    if (bytes == 0u) {
        return NULL;
    }
    block = Zone_TagAlloc(map->zone, bytes, ZONE_TAG_LEVEL, NULL, tag);
    if (block == NULL) {
        map_err(map, MAP_ERR_MEMORY, "map '%s': zone refused %u scratch bytes for '%s'",
                map->name, (unsigned) bytes, tag);
        return NULL;
    }
    map_zero(block, bytes);
    if (!blocklist_add(map, &map->scratch, block)) {
        map_err(map, MAP_ERR_MEMORY, "map '%s': zone refused scratch bookkeeping",
                map->name);
        Zone_Free(map->zone, block);
        return NULL;
    }
    return block;
}

static void map_scratch_drop(Map *map, void *block)
{
    if (block == NULL) {
        return;
    }
    blocklist_remove(map, &map->scratch, block);
    Zone_Free(map->zone, block);
}

static void map_scratch_release(Map *map)
{
    blocklist_release(map, &map->scratch);
}

/*
 * Rolling arena. The loader carved the per-face sub-arrays out of rolling
 * arenas ("vbm_vertList", "vbm_vertColors", "vbm_triangles", "vbm_expverts",
 * "vbm_dimcolors", "vbm_dim", "vbm_staticMap", "vbm_wactors", "vbm_kvLists")
 * and the cell grid out of a 20000-byte rolling arena ("vp_FaceCell"), each
 * `MM_Shrink`ed and re-`MM_TagMalloc`ed on overflow (types/vbm.md "VbmFace",
 * map-geometry.md §5.1). Reproduced: the exhausted block is shrunk to what was
 * used and a fresh block is taken.
 *
 * `transient` arenas (only the cell-list nodes) take their blocks from the
 * scratch ledger instead of the live one, because nothing points into them once
 * the grid has been built.
 */
typedef struct MapArena {
    const char *name;
    uint8_t    *base;
    size_t      used;
    size_t      chunk;
    int         transient;
} MapArena;

static void arena_init(MapArena *a, const char *name, size_t chunk, int transient_)
{
    a->name = name;
    a->base = NULL;
    a->used = 0u;
    a->chunk = chunk;
    a->transient = transient_;
}

static void *arena_alloc(Map *map, MapArena *a, size_t size)
{
    size_t need = (size + 7u) & ~(size_t) 7u;

    if (size == 0u) {
        return NULL;
    }
    if (a->base == NULL || a->used + need > a->chunk) {
        size_t chunk = (a->chunk < need) ? need : a->chunk;
        uint8_t *fresh;

        if (a->base != NULL && a->used != 0u) {
            Zone_Shrink(map->zone, a->base, a->used);
        }
        fresh = a->transient
                    ? (uint8_t *) map_scratch(map, chunk, 1u, a->name)
                    : (uint8_t *) map_alloc(map, chunk, 1u, a->name);
        if (fresh == NULL) {
            a->base = NULL;
            a->used = 0u;
            return NULL;
        }
        a->base = fresh;
        a->used = 0u;
        a->chunk = chunk;
    }
    {
        void *out = a->base + a->used;

        a->used += need;
        return out;
    }
}

/* Keep the live arena's tail block, trimmed to what was used (the original's
 * MM_Shrink of the remainder before moving on). */
static void arena_finish(Map *map, MapArena *a)
{
    if (a->base != NULL && a->used != 0u) {
        Zone_Shrink(map->zone, a->base, a->used);
    }
    a->base = NULL;
    a->used = 0u;
    a->chunk = 0u;
}

/* ------------------------------------------------------------------ */
/* Cell geometry                                                       */
/* ------------------------------------------------------------------ */

static long floor_to_long(double v)
{
    long n = (long) v;

    if ((double) n > v) {
        n -= 1L;
    }
    return n;
}

static long ceil_to_long(double v)
{
    long n = (long) v;

    if ((double) n < v) {
        n += 1L;
    }
    return n;
}

/*
 * Unclamped inclusive cell span covered by [lo, hi]: the low edge takes floor(),
 * the high edge takes ceil() minus one, so a span of exactly one cell width
 * occupies exactly one cell (README PD-6). Both edges use the same
 * `(coord - origin) * 0.00390625` transform as the engine's insert and query
 * paths (map-geometry.md §5.2, §5.3).
 */
static void cell_span(float lo, float hi, float origin, long *outLo, long *outHi)
{
    double a = (double) (lo - origin) * (double) MAP_CELL_SCALE;
    double b = (double) (hi - origin) * (double) MAP_CELL_SCALE;
    long loIdx = floor_to_long(a);
    long hiIdx = ceil_to_long(b) - 1L;

    if (hiIdx < loIdx) {
        hiIdx = loIdx;
    }
    *outLo = loIdx;
    *outHi = hiIdx;
}

/* Clamped inclusive span over `n` cells. Returns 0 when [lo, hi] misses the
 * grid on this axis entirely. */
static int cell_rect(float lo, float hi, uint32_t n, float origin,
                     uint32_t *outLo, uint32_t *outHi)
{
    long a;
    long b;

    if (n == 0u) {
        return 0;
    }
    cell_span(lo, hi, origin, &a, &b);
    if (b < 0L || a >= (long) n) {
        return 0;
    }
    if (a < 0L) {
        a = 0L;
    }
    if (b >= (long) n) {
        b = (long) n - 1L;
    }
    if (b < a) {
        b = a;
    }
    *outLo = (uint32_t) a;
    *outHi = (uint32_t) b;
    return 1;
}

int Map_CellIndex(float x, float y, uint32_t cols, uint32_t rows,
                  float originX, float originY)
{
    long ix;
    long iy;

    if (cols == 0u || rows == 0u) {
        return -1;
    }
    ix = floor_to_long((double) (x - originX) * (double) MAP_CELL_SCALE);
    iy = floor_to_long((double) (y - originY) * (double) MAP_CELL_SCALE);
    if (ix < 0L || iy < 0L) {
        return -1;
    }
    if (ix >= (long) cols || iy >= (long) rows) {
        return -1;
    }
    return (int) (iy * (long) cols + ix);
}

/* ------------------------------------------------------------------ */
/* Transient per-cell lists (Grid_InsertFace)                          */
/* ------------------------------------------------------------------ */

/*
 * map-geometry.md §5.2: for each parsed face, convert mins/maxs minus the world
 * origin times 1/256 through the floor/ceil helpers, clamp to the grid, and
 * insert the face into the doubly-linked list at heads[cell]. Nodes are 12
 * bytes {face, next, prev}, the list is kept sorted by face mid-Z
 * ((mins.z + maxs.z) * 0.5), and a duplicate check skips faces already in the
 * cell.
 *
 * §9 caveat: in the original these heads and nodes lived on the CRT heap, not in
 * tag 5, and were freed inside BuildFaceCellGrid rather than in VP_FreeLevel.
 * The port puts them on the scratch ledger and releases that ledger at the same
 * point, so an abort between parse and grid build cannot leak them
 * (README PD-10).
 */
typedef struct GridNode {
    struct GridNode *next;
    struct GridNode *prev;
    MapFace         *face;
} GridNode;

typedef struct GridTransient {
    GridNode **heads;
    uint32_t   cols;
    uint32_t   rows;
    MapArena   nodes;
} GridTransient;

static float face_mid_z(const MapFace *face)
{
    return (face->mins[2] + face->maxs[2]) * 0.5f;
}

float Map_FacePlaneZ(const MapFace *face)
{
    float z;

    if (face->plane == NULL) {
        return 0.0f;
    }
    z = face->plane->normal[2];
    return ((face->flags & MAP_FF_DISAGREE) != 0u) ? -z : z;
}

static int grid_insert_face(GridTransient *g, Map *map, MapFace *face)
{
    uint32_t x0 = 0u;
    uint32_t x1 = 0u;
    uint32_t y0 = 0u;
    uint32_t y1 = 0u;
    uint32_t y;
    float mid;

    if (!cell_rect(face->mins[0], face->maxs[0], g->cols, map->worldMins[0], &x0, &x1)) {
        return 1;   /* face lies entirely outside the grid: nothing to insert */
    }
    if (!cell_rect(face->mins[1], face->maxs[1], g->rows, map->worldMins[1], &y0, &y1)) {
        return 1;
    }
    mid = face_mid_z(face);

    for (y = y0; y <= y1; y++) {
        uint32_t x;

        for (x = x0; x <= x1; x++) {
            uint32_t cell = y * g->cols + x;
            GridNode *node;
            GridNode *it;
            GridNode *prev = NULL;

            for (it = g->heads[cell]; it != NULL; it = it->next) {
                if (it->face == face) {
                    prev = NULL;
                    break;
                }
                if (face_mid_z(it->face) > mid) {
                    break;
                }
                prev = it;
            }
            if (it != NULL && it->face == face) {
                continue;   /* duplicate: already in this cell */
            }
            node = (GridNode *) arena_alloc(map, &g->nodes, sizeof (GridNode));
            if (node == NULL) {
                return 0;
            }
            node->face = face;
            if (prev == NULL) {
                node->prev = NULL;
                node->next = g->heads[cell];
                if (g->heads[cell] != NULL) {
                    g->heads[cell]->prev = node;
                }
                g->heads[cell] = node;
            } else {
                node->prev = prev;
                node->next = prev->next;
                if (prev->next != NULL) {
                    prev->next->prev = node;
                }
                prev->next = node;
            }
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* BuildFaceCellGrid                                                   */
/* ------------------------------------------------------------------ */

/*
 * map-geometry.md §5.1, corrected cell table from the audit (§2.3):
 *
 *   forward pass (ascending mid-Z): assert midZ > running - 0.001
 *     ("BuildFaceCellGrid: verifymidZ failure"); planeZ = normal.z *
 *     (flags & 0x20 ? -1 : 1); planeZ < -0.001 -> hasCeiling[cell] = 1;
 *     +0x08 = running min of face->mins.z; +0x10 = ascending floor accumulator,
 *     updated only when planeZ > 0.001.
 *   backward pass (descending): +0x04 = running max of face->maxs.z; +0x0c =
 *     descending floor accumulator, same gate. +0x0c is the bisect key.
 *
 * The recurrence behind the two accumulators is not pinned beyond direction and
 * gate; this port uses running maxima of the floor face's own bounds (PD-7).
 */
static int build_face_cell_grid(Map *map, GridTransient *g)
{
    MapFaceGrid *grid = &map->faceGrid;
    MapArena records;
    uint32_t cells = g->cols * g->rows;
    uint32_t cell;
    uint32_t midzWarnings = 0;

    arena_init(&records, "vp_FaceCell", 20000u, 0);

    grid->cols = g->cols;
    grid->rows = g->rows;
    grid->originX = map->worldMins[0];
    grid->originY = map->worldMins[1];
    grid->cells = (MapFaceCellRecord **) map_alloc(map, cells, sizeof (MapFaceCellRecord *),
                                                   "vp_FaceCellGrid");
    grid->counts = (uint32_t *) map_alloc(map, cells, sizeof (uint32_t), "vp_FaceCellCounts");
    grid->hasCeiling = (uint8_t *) map_alloc(map, cells, sizeof (uint8_t), "vp_FaceGridHasCeiling");
    if (grid->cells == NULL || grid->counts == NULL || grid->hasCeiling == NULL) {
        if (map->status == MAP_OK) {
            map_err(map, MAP_ERR_MEMORY, "map '%s': cell grid allocation failed", map->name);
        }
        return 0;
    }

    for (cell = 0; cell < cells; cell++) {
        GridNode *node;
        uint32_t n = 0;
        MapFaceCellRecord *recs;
        float running;
        float acc;
        uint32_t i;

        for (node = g->heads[cell]; node != NULL; node = node->next) {
            n++;
        }
        grid->counts[cell] = n;
        if (n == 0u) {
            grid->cells[cell] = NULL;
            continue;
        }
        recs = (MapFaceCellRecord *) arena_alloc(map, &records,
                                                 (size_t) n * sizeof (MapFaceCellRecord));
        if (recs == NULL) {
            if (map->status == MAP_OK) {
                map_err(map, MAP_ERR_MEMORY, "map '%s': cell record arena failed", map->name);
            }
            return 0;
        }

        /* forward pass (list is already mid-Z ascending) */
        running = MAP_Z_NONE;
        acc = MAP_Z_NONE;
        i = 0;
        for (node = g->heads[cell]; node != NULL; node = node->next, i++) {
            MapFace *face = node->face;
            float mid = face_mid_z(face);
            float planeZ = Map_FacePlaneZ(face);

            if (running != MAP_Z_NONE && !(mid > running - MAP_Z_EPS)) {
                midzWarnings++;
            }
            running = mid;
            if (planeZ < -MAP_Z_EPS) {
                grid->hasCeiling[cell] = 1;
            }
            if (i == 0u || face->mins[2] < recs[i - 1u].runMinZ) {
                recs[i].runMinZ = face->mins[2];
            } else {
                recs[i].runMinZ = recs[i - 1u].runMinZ;
            }
            if (planeZ > MAP_Z_EPS && (acc == MAP_Z_NONE || face->mins[2] > acc)) {
                acc = face->mins[2];
            }
            recs[i].floorAscZ = acc;
            recs[i].face = face;
        }

        /* backward pass */
        acc = MAP_Z_NONE;
        for (i = n; i > 0u; i--) {
            MapFace *face = recs[i - 1u].face;
            float planeZ = Map_FacePlaneZ(face);

            if (i == n || face->maxs[2] > recs[i].runMaxZ) {
                recs[i - 1u].runMaxZ = face->maxs[2];
            } else {
                recs[i - 1u].runMaxZ = recs[i].runMaxZ;
            }
            if (planeZ > MAP_Z_EPS && (acc == MAP_Z_NONE || face->maxs[2] > acc)) {
                acc = face->maxs[2];
            }
            recs[i - 1u].bisectZ = acc;
        }
        grid->cells[cell] = recs;
        grid->totalRecords += n;
    }

    if (midzWarnings != 0u) {
        map_warn("BuildFaceCellGrid: verifymidZ failure (%u out-of-order records in map '%s')",
                 (unsigned) midzWarnings, map->name);
    }
    arena_finish(map, &records);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Actor / polyobj grids                                               */
/* ------------------------------------------------------------------ */

/*
 * Dense per-cell index arrays. The engine's actor and polyobj grids are intrusive
 * lists threaded through live entities (actor-entity.md §2, map-geometry.md §12
 * item 3); the map-side equivalent is a static membership built once, so the
 * port counts first, allocates second and fills third (README PD-8).
 *
 * `pointMode` selects the key: an actor contributes the single cell holding its
 * origin (x, y), a polyobj contributes every cell its face-derived AABB spans —
 * the same difference as `Actor_GridLink` versus `Grid_InsertFace`.
 */
typedef struct GridItemSpan {
    uint32_t x0;
    uint32_t x1;
    uint32_t y0;
    uint32_t y1;
    int      valid;
} GridItemSpan;

static GridItemSpan item_span(const MapIndexGrid *g, const float *lo,
                              const float *hi, int pointMode, uint32_t i)
{
    GridItemSpan s;

    s.valid = 0;
    s.x0 = s.x1 = s.y0 = s.y1 = 0u;
    if (pointMode) {
        int cell = Map_CellIndex(lo[i * 3u], lo[i * 3u + 1u], g->cols, g->rows,
                                 g->originX, g->originY);

        if (cell < 0) {
            return s;
        }
        s.x0 = s.x1 = (uint32_t) (cell % (int) g->cols);
        s.y0 = s.y1 = (uint32_t) (cell / (int) g->cols);
        s.valid = 1;
        return s;
    }
    if (!cell_rect(lo[i * 3u], hi[i * 3u], g->cols, g->originX, &s.x0, &s.x1)) {
        return s;
    }
    if (!cell_rect(lo[i * 3u + 1u], hi[i * 3u + 1u], g->rows, g->originY, &s.y0, &s.y1)) {
        return s;
    }
    s.valid = 1;
    return s;
}

static int build_index_grid(Map *map, MapIndexGrid *grid, const float *lo,
                            const float *hi, int pointMode, uint32_t count,
                            const char *tag)
{
    uint32_t cells = grid->cols * grid->rows;
    MapArena arena;
    uint32_t *cursor;
    uint32_t i;

    arena_init(&arena, tag, 20000u, 0);

    grid->counts = (uint32_t *) map_alloc(map, cells, sizeof (uint32_t), tag);
    grid->cells = (uint32_t **) map_alloc(map, cells, sizeof (uint32_t *), tag);
    if (grid->counts == NULL || grid->cells == NULL) {
        if (map->status == MAP_OK) {
            map_err(map, MAP_ERR_MEMORY, "map '%s': '%s' grid allocation failed",
                    map->name, tag);
        }
        return 0;
    }

    /* pass 1 — membership counts */
    for (i = 0; i < count; i++) {
        GridItemSpan s = item_span(grid, lo, hi, pointMode, i);
        uint32_t y;

        if (!s.valid) {
            continue;
        }
        for (y = s.y0; y <= s.y1; y++) {
            uint32_t x;

            for (x = s.x0; x <= s.x1; x++) {
                grid->counts[y * grid->cols + x]++;
            }
        }
    }

    /* pass 2 — one array per non-empty cell */
    for (i = 0; i < cells; i++) {
        if (grid->counts[i] == 0u) {
            grid->cells[i] = NULL;
            continue;
        }
        grid->cells[i] = (uint32_t *) arena_alloc(map, &arena,
                                                  (size_t) grid->counts[i] * sizeof (uint32_t));
        if (grid->cells[i] == NULL) {
            if (map->status == MAP_OK) {
                map_err(map, MAP_ERR_MEMORY, "map '%s': '%s' cell array failed",
                        map->name, tag);
            }
            return 0;
        }
    }

    /* pass 3 — fill. The write cursor is a transient, not level data. */
    cursor = (uint32_t *) map_scratch(map, cells, sizeof (uint32_t), tag);
    if (cursor == NULL) {
        if (map->status == MAP_OK) {
            map_err(map, MAP_ERR_MEMORY, "map '%s': grid cursor allocation failed", map->name);
        }
        return 0;
    }
    for (i = 0; i < count; i++) {
        GridItemSpan s = item_span(grid, lo, hi, pointMode, i);
        uint32_t y;

        if (!s.valid) {
            continue;
        }
        for (y = s.y0; y <= s.y1; y++) {
            uint32_t x;

            for (x = s.x0; x <= s.x1; x++) {
                uint32_t cell = y * grid->cols + x;

                grid->cells[cell][cursor[cell]++] = i;
                grid->totalEntries++;
            }
        }
    }
    map_scratch_drop(map, cursor);
    arena_finish(map, &arena);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Section parsers                                                     */
/* ------------------------------------------------------------------ */

static int parse_header(Map *map, MapReader *r)
{
    const uint8_t *h = map_take(r, MAP_HEADER_DISK_SIZE);
    MapHeader *hdr = &map->header;

    if (h == NULL) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': blob shorter than the %u-byte header",
                map->name, MAP_HEADER_DISK_SIZE);
        return 0;
    }
    hdr->nameId[0] = (char) h[0];
    hdr->nameId[1] = (char) h[1];
    hdr->nameId[2] = (char) h[2];
    hdr->nameId[3] = (char) h[3];
    if (h[0] != MAP_MAGIC0 || h[1] != MAP_MAGIC1 || h[2] != MAP_MAGIC2 || h[3] != MAP_MAGIC3) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': bad magic '%c%c%c%c' (expecting 'VBM ')",
                map->name, h[0], h[1], h[2], h[3]);
        return 0;
    }
    hdr->majorVersion = rd_i16(h + 4);
    hdr->minorVersion = rd_i16(h + 6);
    if (hdr->majorVersion != MAP_VERSION_MAJOR) {
        map_err(map, MAP_ERR_FORMAT, "Invalid VBM version: %d (expecting %d)",
                (int) hdr->majorVersion, MAP_VERSION_MAJOR);
        return 0;
    }
    hdr->fileSize            = rd_i32(h + 8);
    hdr->textureCount        = rd_i32(h + 12);
    hdr->textureNameOffset   = rd_i32(h + 16);
    hdr->kvCount             = rd_i32(h + 20);
    hdr->kvOffset            = rd_i32(h + 24);
    hdr->vertexCount         = rd_i32(h + 28);
    hdr->vertexOffset        = rd_i32(h + 32);
    hdr->planeCount          = rd_i32(h + 36);
    hdr->planeOffset         = rd_i32(h + 40);
    hdr->faceCount           = rd_i32(h + 44);
    hdr->lightMapOffset      = rd_i32(h + 48);   /* DEAD: never used to seek */
    hdr->faceOffset          = rd_i32(h + 52);
    hdr->textureSystemCount  = rd_i32(h + 56);
    hdr->textureSystemOffset = rd_i32(h + 60);
    hdr->bspCount            = rd_i32(h + 64);
    hdr->bspOffset           = rd_i32(h + 68);
    hdr->actorCount          = rd_i32(h + 72);
    hdr->actorOffset         = rd_i32(h + 76);
    hdr->polyCount           = rd_i32(h + 80);
    hdr->polyOffset          = rd_i32(h + 84);
    hdr->dimmerCount         = rd_i32(h + 88);
    hdr->dimmerOffset        = rd_i32(h + 92);
    hdr->dimMapCount         = rd_i32(h + 96);
    hdr->dimMapOffset        = rd_i32(h + 100);
    /* +104 lies past the 104 bytes the engine reads (loader-validation.md
     * §1.1). Read only for check_dead_fields: BSPBIN writes -1 and a vbmcoll
     * 10.5->11 conversion would fill it in, and the engine ignores the result
     * either way (map-geometry.md §0.3). */
    hdr->collDataOffset      = rd_i32(h + 104);

    /* The engine trusts these completely; the port does not (README PD-5). A
     * negative count would become a huge size_t the moment it is cast, and a
     * negative offset with a non-zero count is a seek into nothing. */
    {
        static const char *const names[12] = {
            "textures", "kvpairs", "Vertices", "Planes", "Faces", "TextureSystems",
            "BSPnodes", "vbm_wactors", "vbm_polyobjs", "vbm_dimmers", "vbm_dimMapFaces",
            "collData"
        };
        const int32_t counts[10] = {
            hdr->textureCount, hdr->kvCount, hdr->vertexCount, hdr->planeCount,
            hdr->faceCount, hdr->textureSystemCount, hdr->bspCount, hdr->actorCount,
            hdr->polyCount, hdr->dimmerCount
        };
        const int32_t *const offsets[10] = {
            &hdr->textureNameOffset, &hdr->kvOffset, &hdr->vertexOffset,
            &hdr->planeOffset, &hdr->faceOffset, &hdr->textureSystemOffset,
            &hdr->bspOffset, &hdr->actorOffset, &hdr->polyOffset, &hdr->dimmerOffset
        };
        int i;

        for (i = 0; i < 10; i++) {
            if (counts[i] < 0) {
                map_err(map, MAP_ERR_FORMAT, "map '%s': negative count %d for '%s'",
                        map->name, (int) counts[i], names[i]);
                return 0;
            }
            if (counts[i] > 0 && *offsets[i] < 0) {
                map_err(map, MAP_ERR_FORMAT, "map '%s': '%s' has count %d but offset %d",
                        map->name, names[i], (int) counts[i], (int) *offsets[i]);
                return 0;
            }
        }
        if (hdr->dimMapCount < 0) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': negative count %d for '%s'",
                    map->name, (int) hdr->dimMapCount, names[10]);
            return 0;
        }
        if (hdr->dimMapCount > 0 && hdr->dimMapOffset < 0) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': '%s' has count %d but offset %d",
                    map->name, names[10], (int) hdr->dimMapCount, (int) hdr->dimMapOffset);
            return 0;
        }
    }

    /* Published before any section is parsed: parse_dimmers range-checks its
     * records against it, and the engine's own allocation order (dimMapFaces is
     * allocated from the same header field) makes that the intended bound. */
    map->dimMapCount = (uint32_t) hdr->dimMapCount;

    return 1;
}

/* Remember the lowest lightmap of the file, for check_dead_fields. */
static void note_lightmap(Map *map, int32_t offset)
{
    if (offset >= 0 && (map->lowestLightmap < 0 || offset < map->lowestLightmap)) {
        map->lowestLightmap = offset;
    }
}

/*
 * The two header fields nothing reads (map.h, Map_SetHeaderCheck): do they agree
 * with the file they stand in? A report only; the map is the same either way.
 */
static void check_dead_fields(Map *map)
{
    const MapHeader *hdr = &map->header;

    if (!g_headerCheck) {
        return;
    }
    if (hdr->collDataOffset != -1) {
        map->headerMismatch |= MAP_HEADER_COLLDATA;
        map_warn("map '%s': collDataOffset is %d, not -1; the engine has no use for "
                 "collision data and ignores it", map->name, (int) hdr->collDataOffset);
    }
    if (map->lowestLightmap >= 0 && hdr->lightMapOffset != map->lowestLightmap) {
        map->headerMismatch |= MAP_HEADER_LIGHTMAP;
        map_warn("map '%s': lightMapOffset is %d, but the first lightmap is at %d; the "
                 "faces' own offsets are used", map->name, (int) hdr->lightMapOffset,
                 (int) map->lowestLightmap);
    }
}

void Map_SetHeaderCheck(int on)
{
    g_headerCheck = on ? 1 : 0;
}

int Map_HeaderCheck(void)
{
    return g_headerCheck;
}

unsigned Map_HeaderMismatch(const Map *map)
{
    return map != NULL ? map->headerMismatch : 0u;
}

static int section_range(Map *map, MapReader *r, int32_t offset, int32_t count,
                         size_t stride, const char *tag)
{
    if (count < 0 || offset < 0) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': negative count/offset for '%s'",
                map->name, tag);
        return 0;
    }
    if (count == 0) {
        return 1;
    }
    if ((size_t) count > (size_t) -1 / stride) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': '%s' count overflows", map->name, tag);
        return 0;
    }
    if (!map_seek(r, offset)) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': '%s' offset %d is past the blob",
                map->name, tag, offset);
        return 0;
    }
    if ((size_t) count * stride > r->size - (size_t) offset) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': '%s' (%u records x %u) runs past "
                "the end of the blob", map->name, tag, (unsigned) count,
                (unsigned) stride);
        return 0;
    }
    return 1;
}

static int parse_textures(Map *map, MapReader *r)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->textureCount = (uint32_t) hdr->textureCount;
    if (map->textureCount == 0u) {
        return 1;
    }
    if (!section_range(map, r, hdr->textureNameOffset, hdr->textureCount,
                       MAP_TEXTURENAME_LEN, "textures")) {
        return 0;
    }
    /* The runtime record is the pinned 0x20 TextureRecord and holds no name
     * (types/vbm.md VbmTextureName); the on-disk name lives beside it so this
     * lane can still report and re-derive the resource path (PD-15). */
    map->textures = (MapTexture *) map_alloc(map, map->textureCount, sizeof (MapTexture),
                                             "textures");
    map->textureNames = (char *) map_alloc(map, map->textureCount, MAP_TEXTURENAME_LEN,
                                           "texture names");
    if (map->textures == NULL || map->textureNames == NULL) {
        return 0;
    }
    map_seek(r, hdr->textureNameOffset);
    for (i = 0; i < hdr->textureCount; i++) {
        const uint8_t *name = map_take(r, MAP_TEXTURENAME_LEN);

        if (name == NULL) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': texture name %d truncated",
                    map->name, (int) i);
            return 0;
        }
        map_copy_str(map->textureNames + (size_t) i * MAP_TEXTURENAME_LEN,
                     MAP_TEXTURENAME_LEN, name, MAP_TEXTURENAME_LEN);
        /* The loader fills +0x04 from RES_FindResource("textures\<name>.TEX");
         * resolving it is the texture subsystem's job, so the port records the
         * record index here and leaves the texture-layer fields zero. */
        map->textures[i].resourceId = i;
    }
    return 1;
}

static int parse_kvpairs(Map *map, MapReader *r)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->kvCount = (uint32_t) hdr->kvCount;
    if (map->kvCount == 0u) {
        return 1;
    }
    if (!section_range(map, r, hdr->kvOffset, hdr->kvCount, sizeof (MapKeyValuePair),
                       "kvpairs")) {
        return 0;
    }
    map_seek(r, hdr->kvOffset);
    map->kvpairs = (MapKeyValuePair *) map_alloc(map, map->kvCount, sizeof (MapKeyValuePair),
                                                 "kvpairs");
    if (map->kvpairs == NULL) {
        return 0;
    }
    for (i = 0; i < hdr->kvCount; i++) {
        const uint8_t *rec = map_take(r, sizeof (MapKeyValuePair));

        if (rec == NULL) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': kv pair %d truncated", map->name, (int) i);
            return 0;
        }
        map_copy_str(map->kvpairs[i].key, MAP_KV_LEN, rec, MAP_KV_LEN);
        map_copy_str(map->kvpairs[i].value, MAP_KV_LEN, rec + MAP_KV_LEN, MAP_KV_LEN);
    }
    return 1;
}

static int parse_vertices(Map *map, MapReader *r)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->vertexCount = (uint32_t) hdr->vertexCount;
    if (map->vertexCount == 0u) {
        return 1;
    }
    if (!section_range(map, r, hdr->vertexOffset, hdr->vertexCount, sizeof (MapVertex),
                       "Vertices")) {
        return 0;
    }
    map_seek(r, hdr->vertexOffset);
    map->vertices = (MapVertex *) map_alloc(map, map->vertexCount, sizeof (MapVertex),
                                            "Vertices");
    if (map->vertices == NULL) {
        return 0;
    }
    for (i = 0; i < hdr->vertexCount; i++) {
        MapVertex *v = &map->vertices[i];

        if (!rd_f32_at(r, &v->x) || !rd_f32_at(r, &v->y) || !rd_f32_at(r, &v->z)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': vertex %d truncated", map->name, (int) i);
            return 0;
        }
    }
    return 1;
}

static int parse_planes(Map *map, MapReader *r)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->planeCount = (uint32_t) hdr->planeCount;
    if (map->planeCount == 0u) {
        return 1;
    }
    if (!section_range(map, r, hdr->planeOffset, hdr->planeCount, 16u, "Planes")) {
        return 0;
    }
    map_seek(r, hdr->planeOffset);
    map->planes = (MapPlane *) map_alloc(map, map->planeCount, sizeof (MapPlane), "Planes");
    if (map->planes == NULL) {
        return 0;
    }
    for (i = 0; i < hdr->planeCount; i++) {
        MapPlane *p = &map->planes[i];

        if (!rd_f32_at(r, &p->normal[0]) || !rd_f32_at(r, &p->normal[1])
            || !rd_f32_at(r, &p->normal[2]) || !rd_f32_at(r, &p->dist)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': plane %d truncated", map->name, (int) i);
            return 0;
        }
        /* The original force-clears bit 0 of +0x14 in an uninitialised byte
         * (types/vbm.md VbmPlane, asm 0x494559). The port zeroes the tail first
         * (PD-4), so the mask is now a no-op but is kept for fidelity. */
        p->flag14 = (uint8_t) (p->flag14 & (uint8_t) 0xfeu);
    }
    return 1;
}

static int parse_texsystems(Map *map, MapReader *r)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->texSystemCount = (uint32_t) hdr->textureSystemCount;
    if (map->texSystemCount == 0u) {
        return 1;
    }
    if (!section_range(map, r, hdr->textureSystemOffset, hdr->textureSystemCount, 24u,
                       "TextureSystems")) {
        return 0;
    }
    map_seek(r, hdr->textureSystemOffset);
    map->texSystems = (MapTexSys *) map_alloc(map, map->texSystemCount, sizeof (MapTexSys),
                                              "TextureSystems");
    if (map->texSystems == NULL) {
        return 0;
    }
    for (i = 0; i < hdr->textureSystemCount; i++) {
        int k;

        for (k = 0; k < 6; k++) {
            if (!rd_f32_at(r, &map->texSystems[i].uv[k])) {
                map_err(map, MAP_ERR_FORMAT, "map '%s': texsystem %d truncated",
                        map->name, (int) i);
                return 0;
            }
        }
    }
    return 1;
}

static int parse_bspnodes(Map *map, MapReader *r)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->bspCount = (uint32_t) hdr->bspCount;
    if (map->bspCount == 0u) {
        return 1;
    }
    /* On-disk node = 12 shorts + 10 short-as-float = 44 bytes
     * (loader-validation.md §1.3). */
    if (!section_range(map, r, hdr->bspOffset, hdr->bspCount, 44u, "BSPnodes")) {
        return 0;
    }
    map_seek(r, hdr->bspOffset);
    map->bspNodes = (MapBspNode *) map_alloc(map, map->bspCount, sizeof (MapBspNode),
                                             "BSPnodes");
    if (map->bspNodes == NULL) {
        return 0;
    }
    for (i = 0; i < hdr->bspCount; i++) {
        MapBspNode *n = &map->bspNodes[i];
        const uint8_t *rec = map_take(r, 44u);
        int k;

        if (rec == NULL) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': bsp node %d truncated", map->name, (int) i);
            return 0;
        }
        n->childFront      = rd_i16(rec + 0);
        n->childBack       = rd_i16(rec + 2);
        n->planeNum        = rd_i16(rec + 4);
        n->numFacesSubtree = rd_i16(rec + 6);
        /*
         * The eight face-range shorts split into two pairs of (first,count)
         * lists. The writer emits them in the order
         *   front.first front.num back.first back.num
         *   agree.first agree.num disagree.first disagree.num
         * (bspbin.c:1135-1142, struct bsp_node_t in vr_defs.h:246-260). The
         * runtime loader reads front/back into a throwaway temp and DISCARDS
         * them (ParseVBMFile BSP loop, decomp 129135-129150: four SafeReadShort
         * calls into local_764), then stores agree at node +0x08/+0x0a and
         * disagree at +0x0c/+0x0e (decomp 129151-129171). Those two lists are
         * the coplanar faces the renderer walks, selected per node by the camera
         * side (R_RecursiveWorldNode 0x483000); front/back are zero in every
         * shipped node. So countA/countB = agree (first,count) and
         * countC/countD = disagree (first,count) — the same slots
         * render/world/world.c reads for the front/back camera side.
         */
        n->countA          = rd_i16(rec + 16);
        n->countB          = rd_i16(rec + 18);
        n->countC          = rd_i16(rec + 20);
        n->countD          = rd_i16(rec + 22);
        for (k = 0; k < 3; k++) {
            n->mins[k] = (float) rd_i16(rec + 24 + 2 * k);
            n->maxs[k] = (float) rd_i16(rec + 30 + 2 * k);
        }
        /* rec+36..rec+43: bsCenter.xyz + bsRadius, also discarded (PD-13). */
    }
    return 1;
}

uint32_t Map_ConvexOutline(const MapFace *face, uint8_t *out, uint32_t cap)
{
    uint32_t n = face->vertexCount;
    uint32_t i;
    double sign = (face->flags & MAP_FF_DISAGREE) != 0u ? -1.0 : 1.0;

    /* 253: the count is stored plus 2, in a byte. */
    if (n > 255u || n > cap || face->plane == NULL || face->vertices == NULL) {
        return 0u;
    }
    for (i = 0; i < n; i++) {
        out[i] = (uint8_t) (n - 1u - i);
    }
    for (i = 0; n > 3u && i < n;) {
        const MapVertex *c = face->vertices[out[i]];
        const MapVertex *a = face->vertices[out[(i + n - 1u) % n]];
        const MapVertex *b = face->vertices[out[(i + 1u) % n]];
        const float *pn = face->plane->normal;
        double ax = (double) a->x - (double) c->x, bx = (double) b->x - (double) c->x;
        double ay = (double) a->y - (double) c->y, by = (double) b->y - (double) c->y;
        double az = (double) a->z - (double) c->z, bz = (double) b->z - (double) c->z;
        double turn = sign * ((by * az - bz * ay) * (double) pn[0]
                              + (bz * ax - bx * az) * (double) pn[1]
                              + (bx * ay - by * ax) * (double) pn[2]);

        if (turn < -0.01) {
            for (n--; i < n; i++) {
                out[i] = out[i + 1u];
            }
            i = 0u;
        } else {
            i++;
        }
    }
    return (n <= 253u) ? n : 0u;
}

static Map_FaceFlagsHook g_faceFlagsHook;

void Map_SetFaceFlagsHook(Map_FaceFlagsHook hook)
{
    g_faceFlagsHook = hook;
}

/*
 * Faces — the variable-length record confirmed at the loader
 * (loader-validation.md §1.2):
 *
 *   short plane | int flags | short texsys | short nV | nV*short verts |
 *   nV*rgb | short -nDimmers | nV*nD*rgb | short lmTex | short su | short sv |
 *   5 floats | int lightmapFileOffset
 *
 * fixed 42 B + 5*nV + 3*nV*nD.
 */
static int parse_faces(Map *map, MapReader *r, MapArena *aVerts, MapArena *aColors,
                       MapArena *aTris, MapArena *aDimColors, MapArena *aDims,
                       MapArena *aStaticMap, GridTransient *grid)
{
    const MapHeader *hdr = &map->header;
    int32_t i;
    uint8_t *scratch = NULL;
    size_t scratchSize = 0u;
    uint32_t wideFanWarnings = 0;

    map->faceCount = (uint32_t) hdr->faceCount;
    if (map->faceCount == 0u) {
        return 1;
    }
    map_seek(r, hdr->faceOffset);
    if (r->bad) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': face offset %d is past the blob",
                map->name, hdr->faceOffset);
        return 0;
    }
    map->faces = (MapFace *) map_alloc(map, map->faceCount, sizeof (MapFace), "Faces");
    if (map->faces == NULL) {
        return 0;
    }

    for (i = 0; i < hdr->faceCount; i++) {
        MapFace *face = &map->faces[i];
        int32_t planeIdx;
        int32_t texSysIdx;
        int32_t flagsRaw;
        uint32_t nV;
        uint32_t v;
        int32_t dimRaw;
        uint32_t dimCount;
        int32_t lmTex;
        uint32_t su;
        uint32_t sv;
        int32_t lmFileOffset;
        int hasDimColors;
        int32_t k;

        if (!rd_i16_at(r, &planeIdx) || !rd_i32_at(r, &flagsRaw)
            || !rd_i16_at(r, &texSysIdx) || !rd_u16_at(r, &nV)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': face %d header truncated",
                    map->name, (int) i);
            return 0;
        }
        face->flags = (uint32_t) flagsRaw;
        if (planeIdx < 0 || (uint32_t) planeIdx >= map->planeCount) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': face %d has invalid plane %d (count %u)",
                    map->name, (int) i, (int) planeIdx, map->planeCount);
            return 0;
        }
        if (texSysIdx < 0 || (uint32_t) texSysIdx >= map->texSystemCount) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': face %d has invalid textureSystem %d "
                    "(count %u)", map->name, (int) i, (int) texSysIdx, map->texSystemCount);
            return 0;
        }
        if (nV == 0u) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': face %d has no vertices",
                    map->name, (int) i);
            return 0;
        }
        face->vertexCount = (uint16_t) nV;
        face->plane = &map->planes[planeIdx];
        face->texSys = &map->texSystems[texSysIdx];

        face->vertices = (MapVertex **) arena_alloc(map, aVerts, (size_t) nV * sizeof (MapVertex *));
        if (face->vertices == NULL) {
            return 0;
        }
        face->vertexColors = (uint8_t *) arena_alloc(map, aColors, (size_t) nV * 3u);
        if (face->vertexColors == NULL) {
            return 0;
        }
        {
            const uint8_t *idxRaw = map_take(r, (size_t) nV * 2u);
            const uint8_t *colRaw;

            if (idxRaw == NULL) {
                map_err(map, MAP_ERR_FORMAT, "map '%s': face %d vertex list truncated",
                        map->name, (int) i);
                return 0;
            }
            for (v = 0; v < nV; v++) {
                int32_t vi = rd_i16(idxRaw + 2u * v);

                if (vi < 0 || (uint32_t) vi >= map->vertexCount) {
                    map_err(map, MAP_ERR_FORMAT,
                            "map '%s': face %d vertex %u is out of range (%d, count %u)",
                            map->name, (int) i, v, (int) vi, map->vertexCount);
                    return 0;
                }
                face->vertices[v] = &map->vertices[vi];
            }
            colRaw = map_take(r, (size_t) nV * 3u);
            if (colRaw == NULL) {
                map_err(map, MAP_ERR_FORMAT, "map '%s': face %d vertex colours truncated",
                        map->name, (int) i);
                return 0;
            }
            /* types/vbm.md records the colours as "stored backwards" without
             * pinning whether that is byte order or vertex order, so the port
             * copies them verbatim (PD-11). */
            map_copy(face->vertexColors, colRaw, (size_t) nV * 3u);
        }

        /* Triangle fan: (0, t+1, t+2) for t in [0, nV-2). The note pins the
         * size, 3 bytes per (vertexCount-2), and "fan order", not the encoding
         * (PD-11). The field is a byte array, so a face with more than 255
         * vertices cannot be indexed at all; the engine would store the low
         * byte, and so does the port — but it says so once per map. */
        if (nV >= 3u) {
            face->triangleIndices = (uint8_t *) arena_alloc(map, aTris, (size_t) (nV - 2u) * 3u);
            if (face->triangleIndices == NULL) {
                return 0;
            }
            if (nV > 255u) {
                wideFanWarnings++;
            }
            for (k = 0; k + 2 < (int32_t) nV; k++) {
                face->triangleIndices[k * 3] = 0u;
                face->triangleIndices[k * 3 + 1] = (uint8_t) (k + 1);
                face->triangleIndices[k * 3 + 2] = (uint8_t) (k + 2);
            }
        }

        /* Collision outline (+0x7d / +0x80). Retail stores it for every face; the port
         * only where a corner went, which is a few KB per map instead of some 45, and
         * takes the bytes from the triangle arena rather than open one more. */
        {
            uint8_t  keep[255];
            uint32_t kept = Map_ConvexOutline(face, keep, (uint32_t) sizeof keep);

            if (kept != 0u && kept < nV) {
                face->expandedIndices = (uint8_t *) arena_alloc(map, aTris, kept);
                if (face->expandedIndices == NULL) {
                    return 0;
                }
                map_copy(face->expandedIndices, keep, kept);
                face->expandedCount = (uint8_t) (kept + 2u);
            }
        }

        if (!rd_i16_at(r, &dimRaw)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': face %d dimmer count truncated",
                    map->name, (int) i);
            return 0;
        }
        /* On disk the count is negative when dim colours follow; the runtime
         * field holds abs() (loader-validation.md §1.2). The nV*nD*3 colour
         * bytes are part of the record size either way, so they are consumed
         * unconditionally; only the +0x70 pointer is conditional
         * (types/vbm.md VbmFace +0x70: "0 when dimCount was not negative").
         * The +0x6c dims array is sized by dimCount regardless of sign
         * (types/vbm.md VbmFace +0x6c: "dimCount * 8 bytes, zeroed"), because
         * that is what the dim-map loop later claims slots from. */
        hasDimColors = (dimRaw < 0);
        dimCount = (uint32_t) ((dimRaw < 0) ? -dimRaw : dimRaw);
        face->dimCount = (uint16_t) dimCount;
        {
            const uint8_t *dimColorBytes = map_take(r, (size_t) dimCount * nV * 3u);

            if (dimColorBytes == NULL) {
                map_err(map, MAP_ERR_FORMAT, "map '%s': face %d dim colours truncated",
                        map->name, (int) i);
                return 0;
            }
            if (dimCount != 0u) {
                face->dims = (MapDimRef *) arena_alloc(map, aDims,
                                                       (size_t) dimCount * sizeof (MapDimRef));
                if (face->dims == NULL) {
                    return 0;
                }
            }
            if (hasDimColors && dimCount != 0u) {
                face->dimColors = (uint8_t *) arena_alloc(map, aDimColors,
                                                          (size_t) dimCount * nV * 3u);
                if (face->dimColors == NULL) {
                    return 0;
                }
                map_copy(face->dimColors, dimColorBytes, (size_t) dimCount * nV * 3u);
            }
        }

        if (!rd_i16_at(r, &lmTex) || !rd_u16_at(r, &su) || !rd_u16_at(r, &sv)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': face %d lightmap header truncated",
                    map->name, (int) i);
            return 0;
        }
        if (lmTex < 0 || (uint32_t) lmTex >= map->textureCount) {
            map_err(map, MAP_ERR_FORMAT, "ParseVBMFile: Invalid textureId: %d", (int) lmTex);
            return 0;
        }
        face->textureId = (uint16_t) lmTex;
        face->lightWidth = (uint16_t) su;
        face->lightHeight = (uint16_t) sv;
        for (k = 0; k < 4; k++) {
            if (!rd_f32_at(r, &face->uv[k])) {
                map_err(map, MAP_ERR_FORMAT, "map '%s': face %d uv truncated",
                        map->name, (int) i);
                return 0;
            }
        }
        if (!rd_f32_at(r, &face->f50) || !rd_i32_at(r, &lmFileOffset)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': face %d tail truncated",
                    map->name, (int) i);
            return 0;
        }

        /* Bounding box. The notes show +0x08..+0x1c as zeroed by the loader and
         * read by Grid_InsertFace, so the box must exist before the insert; the
         * only source available at that point is the face's own vertices, which
         * is what this port uses (PD-14). */
        {
            uint32_t j;

            face->mins[0] = face->maxs[0] = face->vertices[0]->x;
            face->mins[1] = face->maxs[1] = face->vertices[0]->y;
            face->mins[2] = face->maxs[2] = face->vertices[0]->z;
            for (j = 1; j < nV; j++) {
                const MapVertex *p = face->vertices[j];
                int c;

                for (c = 0; c < 3; c++) {
                    float val = ((const float *) (const void *) p)[c];

                    if (val < face->mins[c]) {
                        face->mins[c] = val;
                    }
                    if (val > face->maxs[c]) {
                        face->maxs[c] = val;
                    }
                }
            }
        }

        /* Before the lightmap is looked at, as in retail (decomp 124411-124424). */
        if (g_faceFlagsHook != NULL && map->textureNames != NULL)
            face->flags = g_faceFlagsHook(map->textureNames +
                                          (size_t) face->textureId * MAP_TEXTURENAME_LEN,
                                          face->flags);
        if (su != 0u && sv != 0u) {
            note_lightmap(map, lmFileOffset);
        }
        /* Lightmap: reached only through the per-face back-patched offset
         * (loader-validation.md §1.4). Skipped when samplesU*samplesV == 0 or
         * flags & 0x0e != 0, which is when the loader sets FF_NOLIGHTMAP. */
        if (su == 0u || sv == 0u || (face->flags & MAP_FF_BLOCKS_LIGHTMAP) != 0u
            || lmFileOffset < 0) {
            face->flags |= MAP_FF_NOLIGHTMAP;
        } else {
            size_t texels = (size_t) su * (size_t) sv;
            size_t cells = (size_t) sv + 1u;
            size_t need = 2u * cells + 2u * texels;
            int16_t *rowOffset;
            size_t out;
            uint32_t row;

            /* "buildsurface" element count = max lightmap area over faces that
             * actually have one (map-geometry.md §12 item 1). */
            if (texels > map->maxLightmapArea) {
                map->maxLightmapArea = (uint32_t) texels;
            }
            if (need > scratchSize) {
                uint8_t *fresh = (uint8_t *) map_scratch(map, need, 1u, "vbm_lightmap scratch");

                if (fresh == NULL) {
                    return 0;
                }
                if (scratch != NULL) {
                    map_scratch_drop(map, scratch);
                }
                scratch = fresh;
                scratchSize = need;
            }
            {
                const uint8_t *raw;
                size_t saved = r->pos;

                if (!map_seek(r, lmFileOffset)) {
                    map_err(map, MAP_ERR_FORMAT,
                            "map '%s': face %d lightmapFileOffset %d is past the blob",
                            map->name, (int) i, lmFileOffset);
                    return 0;
                }
                raw = map_take(r, texels);
                if (raw == NULL) {
                    map_err(map, MAP_ERR_FORMAT, "map '%s': face %d lightmap texels truncated",
                            map->name, (int) i);
                    return 0;
                }
                /* Encode per row into scratch: value = pixel >> 1, literal run
                 * of 1 is one byte, a run of 2..255 is (value|0x80), n
                 * (types/vbm.md LightmapBlob). */
                rowOffset = (int16_t *) (void *) scratch;
                out = 0u;
                for (row = 0; row < sv; row++) {
                    uint32_t col = 0u;

                    rowOffset[row] = (int16_t) out;
                    while (col < su) {
                        uint8_t value = (uint8_t) (raw[(size_t) row * su + col] >> 1);
                        uint32_t run = 1u;

                        while (col + run < su
                               && (uint8_t) (raw[(size_t) row * su + col + run] >> 1) == value
                               && run < 255u) {
                            run++;
                        }
                        if (run == 1u) {
                            scratch[cells * 2u + out] = value;
                            out += 1u;
                        } else {
                            scratch[cells * 2u + out] = (uint8_t) (value | 0x80u);
                            scratch[cells * 2u + out + 1u] = (uint8_t) run;
                            out += 2u;
                        }
                        col += run;
                    }
                }
                rowOffset[sv] = (int16_t) out;
                face->lightmap = (uint8_t *) arena_alloc(map, aStaticMap, cells * 2u + out);
                r->pos = saved;
                if (face->lightmap == NULL) {
                    return 0;
                }
                map_copy(face->lightmap, scratch, cells * 2u + out);
            }
        }

        if (grid != NULL && !grid_insert_face(grid, map, face)) {
            if (map->status == MAP_OK) {
                map_err(map, MAP_ERR_MEMORY, "map '%s': cell insert failed at face %d",
                        map->name, (int) i);
            }
            return 0;
        }
    }

    if (wideFanWarnings != 0u) {
        map_warn("map '%s': %u face(s) have more than 255 vertices, so the byte-wide "
                 "triangle-fan indices wrap (PD-11)", map->name, (unsigned) wideFanWarnings);
    }
    if (scratch != NULL) {
        map_scratch_drop(map, scratch);
    }
    /* "buildsurface" is the lightmap staging buffer the renderer composites
     * through; its element count is the maximum lightmap area over faces that
     * have one (map-geometry.md §12 item 1), not the face or BSP count. */
    if (map->maxLightmapArea != 0u) {
        map->buildSurface = (uint8_t *) map_alloc(map, (size_t) map->maxLightmapArea * 8u,
                                                  1u, "buildsurface");
        if (map->buildSurface == NULL) {
            return 0;
        }
    }
    return 1;
}

static int parse_world_actors(Map *map, MapReader *r, MapArena *aActors, MapArena *aKvLists)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->worldActorCount = (uint32_t) hdr->actorCount;
    if (map->worldActorCount == 0u) {
        return 1;
    }
    /* On disk each actor is variable length: int polyIndex, float origin[3],
     * int kvCount, kvCount * int kvIndex (formats/vbm.md "Actors"), so the
     * section cannot be range-checked from the count alone; every read is
     * bounds-checked instead. */
    map_seek(r, hdr->actorOffset);
    if (r->bad) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': actor offset %d is past the blob",
                map->name, hdr->actorOffset);
        return 0;
    }
    arena_init(aActors, "vbm_wactors", 200000u, 0);
    arena_init(aKvLists, "vbm_kvLists", 200000u, 0);

    map->worldActors = (MapWorldActor *) arena_alloc(map, aActors,
                                                     (size_t) map->worldActorCount * sizeof (MapWorldActor));
    if (map->worldActors == NULL) {
        return 0;
    }
    for (i = 0; i < hdr->actorCount; i++) {
        MapWorldActor *wa = &map->worldActors[i];
        int32_t kvIdx;
        int32_t k;

        if (!rd_i32_at(r, &wa->polyIndex) || !rd_f32_at(r, &wa->origin[0])
            || !rd_f32_at(r, &wa->origin[1]) || !rd_f32_at(r, &wa->origin[2])
            || !rd_i32_at(r, &wa->kvCount)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': world actor %d truncated",
                    map->name, (int) i);
            return 0;
        }
        if (wa->kvCount < 0) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': world actor %d has kvCount %d",
                    map->name, (int) i, (int) wa->kvCount);
            return 0;
        }
        if (wa->kvCount > 0) {
            wa->kvIndices = (int32_t *) arena_alloc(map, aKvLists,
                                                    (size_t) wa->kvCount * sizeof (int32_t));
            if (wa->kvIndices == NULL) {
                return 0;
            }
            for (k = 0; k < wa->kvCount; k++) {
                if (!rd_i32_at(r, &kvIdx)) {
                    map_err(map, MAP_ERR_FORMAT, "map '%s': world actor %d kv list truncated",
                            map->name, (int) i);
                    return 0;
                }
                if (kvIdx < 0 || (uint32_t) kvIdx >= map->kvCount) {
                    map_err(map, MAP_ERR_FORMAT,
                            "map '%s': world actor %d kv index %d out of range (pool %u)",
                            map->name, (int) i, (int) kvIdx, map->kvCount);
                    return 0;
                }
                wa->kvIndices[k] = kvIdx;
            }
        }
    }
    return 1;
}

static int parse_polyobjs(Map *map, MapReader *r)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->polyobjCount = (uint32_t) hdr->polyCount;
    if (map->polyobjCount == 0u) {
        return 1;
    }
    /* on-disk polyentity: short startFace, short faceCount = 4 bytes */
    if (!section_range(map, r, hdr->polyOffset, hdr->polyCount, 4u, "vbm_polyobjs")) {
        return 0;
    }
    map_seek(r, hdr->polyOffset);
    map->polyobjs = (MapPolyobj *) map_alloc(map, map->polyobjCount, sizeof (MapPolyobj),
                                             "vbm_polyobjs");
    /* The 0xec stride is pinned by VP_GetPolyFromActor's `base + i*0xec`, so the
     * derived bounds go in parallel arrays instead of the record (PD-9). */
    map->polyobjMins = (float *) map_alloc(map, map->polyobjCount, 3u * sizeof (float),
                                           "polyobj bounds");
    map->polyobjMaxs = (float *) map_alloc(map, map->polyobjCount, 3u * sizeof (float),
                                           "polyobj bounds");
    if (map->polyobjs == NULL || map->polyobjMins == NULL || map->polyobjMaxs == NULL) {
        return 0;
    }
    for (i = 0; i < hdr->polyCount; i++) {
        MapPolyobj *po = &map->polyobjs[i];
        int32_t start;
        int32_t count;
        int32_t f;

        if (!rd_i16_at(r, &start) || !rd_i16_at(r, &count)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': polyobj %d truncated", map->name, (int) i);
            return 0;
        }
        /* The loader's own bounds check, "Bad polyentity face index"
         * (types/vbm.md VbmPolyObj). */
        if (start < 0 || count < 0 || (uint32_t) (start + count) > map->faceCount) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': Bad polyentity face index (%d + %d, "
                    "face count %u)", map->name, (int) i, (int) count, map->faceCount);
            return 0;
        }
        po->startFace = start;
        po->faceCount = count;
        /* Bounds from the member faces so the polyobj grid can be built at load
         * time; the engine computes polyobj bounds later, in
         * InitializePolyobjData (PD-9). */
        if (count > 0) {
            const MapFace *first = &map->faces[start];
            int c;

            for (c = 0; c < 3; c++) {
                map->polyobjMins[i * 3u + (unsigned) c] = first->mins[c];
                map->polyobjMaxs[i * 3u + (unsigned) c] = first->maxs[c];
            }
            for (f = start + 1; f < start + count; f++) {
                const MapFace *face = &map->faces[f];

                for (c = 0; c < 3; c++) {
                    if (face->mins[c] < map->polyobjMins[i * 3u + (unsigned) c]) {
                        map->polyobjMins[i * 3u + (unsigned) c] = face->mins[c];
                    }
                    if (face->maxs[c] > map->polyobjMaxs[i * 3u + (unsigned) c]) {
                        map->polyobjMaxs[i * 3u + (unsigned) c] = face->maxs[c];
                    }
                }
            }
        } else {
            int c;

            for (c = 0; c < 3; c++) {
                map->polyobjMins[i * 3u + (unsigned) c] = 0.0f;
                map->polyobjMaxs[i * 3u + (unsigned) c] = 0.0f;
            }
        }
    }
    return 1;
}

static int parse_dimmers(Map *map, MapReader *r)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    map->dimmerCount = (uint32_t) hdr->dimmerCount;
    if (map->dimmerCount == 0u) {
        return 1;
    }
    /* on-disk dimmer: short dimMapStart, short dimMapCount, char name[32] = 36 */
    if (!section_range(map, r, hdr->dimmerOffset, hdr->dimmerCount, 36u, "vbm_dimmers")) {
        return 0;
    }
    map_seek(r, hdr->dimmerOffset);
    map->dimmers = (MapDimmer *) map_alloc(map, map->dimmerCount, sizeof (MapDimmer),
                                           "vbm_dimmers");
    if (map->dimmers == NULL) {
        return 0;
    }
    for (i = 0; i < hdr->dimmerCount; i++) {
        const uint8_t *rec = map_take(r, 36u);

        if (rec == NULL) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': dimmer %d truncated", map->name, (int) i);
            return 0;
        }
        map->dimmers[i].dimMapStart = rd_i16(rec);
        map->dimmers[i].dimMapCount = rd_i16(rec + 2);
        map_copy_str(map->dimmers[i].name, MAP_DIMMER_NAME_LEN, rec + 4, 32u);
        if (map->dimmers[i].dimMapStart < 0 || map->dimmers[i].dimMapCount < 0
            || (uint32_t) map->dimmers[i].dimMapCount > map->dimMapCount
            || (uint32_t) map->dimmers[i].dimMapStart
               > map->dimMapCount - (uint32_t) map->dimmers[i].dimMapCount) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': dimmer %d range [%d,%d) exceeds the "
                    "dim map face count %u", map->name, (int) i,
                    (int) map->dimmers[i].dimMapStart,
                    (int) (map->dimmers[i].dimMapStart + map->dimmers[i].dimMapCount),
                    map->dimMapCount);
            return 0;
        }
    }
    return 1;
}

/*
 * Dim maps. On disk: short faceIndex, short dimmerIndex, int lightMapOffset
 * (formats/vbm.md "DimMaps"). The runtime array is a flat list of face pointers
 * ("vbm_dimMapFaces", stride 4) that the dimmer system indexes into
 * (map-geometry.md §8.1), and each entry also claims the first free slot in the
 * referenced face's `dims` array and fills it with a halved texel block read
 * from that record's own lightMapOffset — the only path by which dim lightmaps
 * are reached (loader-validation.md §1.4, types/vbm.md VbmDimRef).
 */
static int parse_dimmaps(Map *map, MapReader *r, MapArena *aDimMaps)
{
    const MapHeader *hdr = &map->header;
    int32_t i;

    if (map->dimMapCount == 0u) {
        return 1;
    }
    if (!section_range(map, r, hdr->dimMapOffset, (int32_t) map->dimMapCount, 8u,
                       "vbm_dimMapFaces")) {
        return 0;
    }
    map->dimMapFaces = (MapFace **) map_alloc(map, map->dimMapCount, sizeof (MapFace *),
                                              "vbm_dimMapFaces");
    if (map->dimMapFaces == NULL) {
        return 0;
    }
    map_seek(r, hdr->dimMapOffset);
    for (i = 0; i < (int32_t) map->dimMapCount; i++) {
        int32_t faceIndex;
        int32_t dimmerIndex;
        int32_t lmOffset;
        MapFace *face;
        size_t texels;
        uint8_t *blob;
        const uint8_t *raw;
        size_t saved;
        size_t j;
        uint32_t slot;

        if (!rd_i16_at(r, &faceIndex) || !rd_i16_at(r, &dimmerIndex) || !rd_i32_at(r, &lmOffset)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': dim map %d truncated", map->name, (int) i);
            return 0;
        }
        if (faceIndex < 0 || (uint32_t) faceIndex >= map->faceCount) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': dim map %d references face %d, "
                    "out of range", map->name, (int) i, (int) faceIndex);
            return 0;
        }
        if (dimmerIndex < 0 || (uint32_t) dimmerIndex >= map->dimmerCount) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': dim map %d references dimmer %d, "
                    "out of range", map->name, (int) i, (int) dimmerIndex);
            return 0;
        }
        face = &map->faces[faceIndex];
        map->dimMapFaces[i] = face;
        if (lmOffset < 0 || face->lightWidth == 0u || face->lightHeight == 0u) {
            continue;
        }
        note_lightmap(map, lmOffset);
        texels = (size_t) face->lightWidth * (size_t) face->lightHeight;
        saved = r->pos;
        if (!map_seek(r, lmOffset)) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': dim map %d lightMapOffset %d is past "
                    "the blob", map->name, (int) i, lmOffset);
            return 0;
        }
        raw = map_take(r, texels);
        if (raw == NULL) {
            map_err(map, MAP_ERR_FORMAT, "map '%s': dim map %d lightmap truncated",
                    map->name, (int) i);
            return 0;
        }
        blob = (uint8_t *) arena_alloc(map, aDimMaps, texels);
        if (blob == NULL) {
            r->pos = saved;
            return 0;
        }
        for (j = 0; j < texels; j++) {
            blob[j] = (uint8_t) (raw[j] >> 1);   /* dim lightmaps are halved */
        }
        /* Claim the first free dims slot, exactly as the loader's scan for the
         * first entry whose +0x00 is 0 (types/vbm.md VbmDimRef). */
        slot = 0u;
        while (face->dims != NULL && slot < face->dimCount && face->dims[slot].dimmer != NULL) {
            slot++;
        }
        if (face->dims == NULL || slot >= face->dimCount) {
            map_warn("map '%s': dim map %d has no free slot in face %d (dimCount %u)",
                     map->name, (int) i, (int) faceIndex, (unsigned) face->dimCount);
            r->pos = saved;
            continue;
        }
        face->dims[slot].dimmer = &map->dimmers[dimmerIndex];
        face->dims[slot].staticMap = blob;
        r->pos = saved;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Load                                                                */
/* ------------------------------------------------------------------ */

static int compute_world_bounds(Map *map)
{
    uint32_t i;
    int have = 0;

    map->worldMins[0] = map->worldMins[1] = map->worldMins[2] = 0.0f;
    map->worldMaxs[0] = map->worldMaxs[1] = map->worldMaxs[2] = 0.0f;

    /* Union of the face bounding boxes.
     *
     * PD-17 (open): the notes pin the grid transform — origin at "the world mins
     * corner" `DAT_006b5dc0`/`DAT_006b5dc4`, cell size 1/256 (map-geometry.md
     * §5.2) — but not how the engine obtains that corner and the cell counts.
     * This port derives both from the union of the face boxes, which is the only
     * extent the face grid is ever queried through.
     *
     * The obvious candidate, the BSP root node's bbox, was measured against this
     * union over all 23 shipped maps and does NOT match it: the on-disk BSP bbox
     * fields are int16, so the root box is this union truncated toward zero on
     * 8 maps and within one world unit of it on 13 more, while on 2 maps its Z
     * extent (and on one of those its X extent) is materially larger than
     * anything the faces reach. It is therefore not used as the datum here, and
     * `map_selftest` reports the comparison as information rather than asserting
     * it. Whether the engine's grid datum differs from this one on those two maps
     * is unresolved and is the open half of PD-17. */
    for (i = 0; i < map->faceCount; i++) {
        const MapFace *face = &map->faces[i];
        int c;

        for (c = 0; c < 3; c++) {
            if (!have || face->mins[c] < map->worldMins[c]) {
                map->worldMins[c] = face->mins[c];
            }
            if (!have || face->maxs[c] > map->worldMaxs[c]) {
                map->worldMaxs[c] = face->maxs[c];
            }
        }
        have = 1;
    }
    if (!have) {
        for (i = 0; i < map->vertexCount; i++) {
            const MapVertex *v = &map->vertices[i];
            int c;

            for (c = 0; c < 3; c++) {
                float val = ((const float *) (const void *) v)[c];

                if (!have || val < map->worldMins[c]) {
                    map->worldMins[c] = val;
                }
                if (!have || val > map->worldMaxs[c]) {
                    map->worldMaxs[c] = val;
                }
            }
            have = 1;
        }
    }
    return 1;
}

static int grid_dimensions(Map *map, uint32_t *outCols, uint32_t *outRows)
{
    double spanX = (double) map->worldMaxs[0] - (double) map->worldMins[0];
    double spanY = (double) map->worldMaxs[1] - (double) map->worldMins[1];
    long cols = floor_to_long(spanX * (double) MAP_CELL_SCALE) + 1L;
    long rows = floor_to_long(spanY * (double) MAP_CELL_SCALE) + 1L;

    if (cols < 1L) {
        cols = 1L;
    }
    if (rows < 1L) {
        rows = 1L;
    }
    if (cols > 8192L || rows > 8192L || cols * rows > (1L << 22)) {
        map_err(map, MAP_ERR_FORMAT, "map '%s': derived cell grid %ld x %ld is implausible",
                map->name, cols, rows);
        return 0;
    }
    *outCols = (uint32_t) cols;
    *outRows = (uint32_t) rows;
    return 1;
}

/* The loader's last step (0x496994 to 0x496a22): an upright face is a wall, which changes to its
 * coarser mips nearer by, and never a floor. Brush faces lose that mark again (0x498200). It is not
 * in the files. Bits 0x100 and 0x200 are set there, too; they pick faster routines for the same
 * picture, which the port does not have. */
static void mark_walls(Map *map)
{
    uint32_t i, k;

    for (i = 0; i < map->faceCount; i++) {
        MapFace *f = &map->faces[i];

        if (f->plane != NULL && f->plane->normal[2] < 0.0001f && f->plane->normal[2] > -0.0001f)
            f->flags = (f->flags & ~MAP_FF_ISFLOOR) | MAP_FF_ISWALL;
    }
    for (i = 0; i < map->polyobjCount; i++)
        for (k = 0; k < (uint32_t) map->polyobjs[i].faceCount; k++)
            if ((uint32_t) map->polyobjs[i].startFace + k < map->faceCount)
                map->faces[(uint32_t) map->polyobjs[i].startFace + k].flags &= ~MAP_FF_ISWALL;
}

Map *Map_Load(const char *name)
{
    Map *map;
    MapReader reader;
    Zone *zone;
    void *blob = NULL;
    size_t blobSize = 0u;
    resource_result rr;
    MapArena aVerts;
    MapArena aColors;
    MapArena aTris;
    MapArena aDimColors;
    MapArena aDims;
    MapArena aStaticMap;
    MapArena aActors;
    MapArena aKvLists;
    MapArena aDimMaps;
    GridTransient grid;
    uint32_t cols = 1u;
    uint32_t rows = 1u;
    int ok = 1;

    g_mapError[0] = '\0';
    zone = Zone_Current();
    if (zone == NULL) {
        map_err(NULL, MAP_ERR_NOZONE, "Map_Load: no current zone");
        return NULL;
    }
    if (name == NULL || name[0] == '\0') {
        map_err(NULL, MAP_ERR_ARG, "Map_Load: null or empty name");
        return NULL;
    }

    rr = Resource_LoadFile(name, &blob, &blobSize);
    if (rr != RESOURCE_OK || blob == NULL) {
        map_err(NULL, MAP_ERR_RESOURCE, "Map_Load: resource '%s' did not load (%s)",
                name, Resource_StatusText(rr));
        return NULL;
    }

    map = (Map *) Zone_TagAlloc(zone, sizeof (Map), ZONE_TAG_LEVEL, NULL, "Map");
    if (map == NULL) {
        map_err(NULL, MAP_ERR_MEMORY, "Map_Load: zone refused the map handle");
        Resource_Free(blob);
        return NULL;
    }
    map_zero(map, sizeof *map);
    map->zone = zone;
    map->status = MAP_OK;
    map->lowestLightmap = -1;
    {
        size_t i = 0;

        while (i + 1u < sizeof map->name && name[i] != '\0') {
            map->name[i] = name[i];
            i++;
        }
        map->name[i] = '\0';
    }
    /* The handle is deliberately NOT on the live ledger: Map_Free walks that
     * ledger and then releases the handle, so putting it on the list would free
     * the structure while its own fields are still being read. */

    reader.base = (const uint8_t *) blob;
    reader.size = blobSize;
    reader.pos = 0u;
    reader.bad = 0;

    arena_init(&aVerts, "vbm_vertList", 200000u, 0);
    arena_init(&aColors, "vbm_vertColors", 200000u, 0);
    arena_init(&aTris, "vbm_triangles", 200000u, 0);
    arena_init(&aDimColors, "vbm_dimcolors", 200000u, 0);
    arena_init(&aDims, "vbm_dim", 200000u, 0);
    arena_init(&aStaticMap, "vbm_staticMap", 200000u, 0);
    arena_init(&aDimMaps, "vbm_dimStaticMap", 200000u, 0);
    arena_init(&aActors, "vbm_wactors", 0u, 0);
    arena_init(&aKvLists, "vbm_kvLists", 0u, 0);

    grid.heads = NULL;
    grid.cols = 0u;
    grid.rows = 0u;
    arena_init(&grid.nodes, "vbm_cellnodes", 200000u, 1);

    ok = parse_header(map, &reader);
    if (ok) {
        ok = parse_textures(map, &reader)
             && parse_kvpairs(map, &reader)
             && parse_vertices(map, &reader)
             && parse_planes(map, &reader)
             && parse_texsystems(map, &reader)
             && parse_bspnodes(map, &reader);
    }

    if (ok) {
        compute_world_bounds(map);
        ok = grid_dimensions(map, &cols, &rows);
    }
    if (ok) {
        grid.cols = cols;
        grid.rows = rows;
        /* DAT_006b5d78: transient per-cell linked-list heads, rows*cols*4,
         * built during parse and consumed by BuildFaceCellGrid. Transient, so it
         * lives on the scratch ledger and dies with it (PD-10). */
        grid.heads = (GridNode **) map_scratch(map, (size_t) cols * rows, sizeof (GridNode *),
                                               "vbm_cellheads");
        if (grid.heads == NULL) {
            ok = 0;
        }
    }
    if (ok) {
        ok = parse_faces(map, &reader, &aVerts, &aColors, &aTris, &aDimColors,
                         &aDims, &aStaticMap, &grid);
    }
    if (ok) {
        ok = parse_world_actors(map, &reader, &aActors, &aKvLists);
    }
    if (ok) {
        ok = parse_polyobjs(map, &reader);
    }
    if (ok) {
        ok = parse_dimmers(map, &reader);
    }
    if (ok) {
        ok = parse_dimmaps(map, &reader, &aDimMaps);
    }
    if (ok) {
        check_dead_fields(map);
        mark_walls(map);
    }

    /* BuildFaceCellGrid runs after the world actors are spawned in the engine
     * (map-geometry.md §1.2); here the map-side grids are all built together. */
    if (ok) {
        ok = build_face_cell_grid(map, &grid);
    }
    /* The transient heads and their nodes are released here, not at teardown —
     * map-geometry.md §9's caveat, honoured (PD-10). Nothing else is on the
     * scratch ledger at this point: the lightmap staging buffer was dropped at
     * the end of parse_faces. */
    grid.heads = NULL;
    grid.nodes.base = NULL;
    map_scratch_release(map);

    /* Actor grid: keyed on the actor origin point, like Actor_GridLink. The key
     * arrays are transients of the grid build, not level data. */
    if (ok && map->worldActorCount != 0u) {
        float *keys = (float *) map_scratch(map, (size_t) map->worldActorCount * 3u,
                                            sizeof (float), "a_actorgrid");

        map->actorGrid.cols = cols;
        map->actorGrid.rows = rows;
        map->actorGrid.originX = map->worldMins[0];
        map->actorGrid.originY = map->worldMins[1];
        if (keys == NULL) {
            ok = 0;
        } else {
            uint32_t i;

            for (i = 0; i < map->worldActorCount; i++) {
                keys[i * 3u] = map->worldActors[i].origin[0];
                keys[i * 3u + 1u] = map->worldActors[i].origin[1];
                keys[i * 3u + 2u] = map->worldActors[i].origin[2];
            }
            ok = build_index_grid(map, &map->actorGrid, keys, keys, 1,
                                  map->worldActorCount, "a_actorgrid");
            map_scratch_drop(map, keys);
        }
    }

    /* Polyobj grid: keyed on the polyobj's face-derived AABB. */
    if (ok && map->polyobjCount != 0u) {
        map->polyobjGrid.cols = cols;
        map->polyobjGrid.rows = rows;
        map->polyobjGrid.originX = map->worldMins[0];
        map->polyobjGrid.originY = map->worldMins[1];
        ok = build_index_grid(map, &map->polyobjGrid, map->polyobjMins, map->polyobjMaxs,
                              0, map->polyobjCount, "a_polygrid");
    }

    arena_finish(map, &aVerts);
    arena_finish(map, &aColors);
    arena_finish(map, &aTris);
    arena_finish(map, &aDimColors);
    arena_finish(map, &aDims);
    arena_finish(map, &aStaticMap);
    arena_finish(map, &aActors);
    arena_finish(map, &aKvLists);
    arena_finish(map, &aDimMaps);

    Resource_Free(blob);

    /* Safety net: anything still on the scratch ledger is a transient that
     * outlived its use, on either path. */
    map_scratch_release(map);

    if (!ok) {
        char msg[MAP_MSG_BUF];

        map_copy(msg, g_mapError, sizeof msg);
        msg[sizeof msg - 1u] = '\0';
        Map_Free(map);
        map_copy(g_mapError, msg, sizeof g_mapError);
        g_mapError[sizeof g_mapError - 1u] = '\0';
        return NULL;
    }
    map->status = MAP_OK;
    return map;
}

void Map_Free(Map *map)
{
    Zone *zone;

    if (map == NULL) {
        return;
    }
    zone = map->zone;
    map_scratch_release(map);
    blocklist_release(map, &map->live);
    Zone_Free(zone, map);
}

/* ------------------------------------------------------------------ */
/* Accessors and queries                                               */
/* ------------------------------------------------------------------ */

const MapHeader *Map_Header(const Map *map)
{
    return (map != NULL) ? &map->header : NULL;
}

size_t Map_BytesAllocated(const Map *map)
{
    return (map != NULL) ? map->bytesAllocated : 0u;
}

uint32_t Map_FaceCount(const Map *map)
{
    return (map != NULL) ? map->faceCount : 0u;
}

uint32_t Map_VertexCount(const Map *map)
{
    return (map != NULL) ? map->vertexCount : 0u;
}

const MapFace *Map_FaceAt(const Map *map, uint32_t index)
{
    if (map == NULL || index >= map->faceCount) {
        return NULL;
    }
    return &map->faces[index];
}

const MapVertex *Map_VertexAt(const Map *map, uint32_t index)
{
    if (map == NULL || index >= map->vertexCount) {
        return NULL;
    }
    return &map->vertices[index];
}

const MapPlane *Map_PlaneAt(const Map *map, uint32_t index)
{
    if (map == NULL || index >= map->planeCount) {
        return NULL;
    }
    return &map->planes[index];
}

uint32_t Map_TextureCount(const Map *map)
{
    return (map != NULL) ? map->textureCount : 0u;
}

const char *Map_TextureName(const Map *map, uint32_t index)
{
    if (map == NULL || map->textureNames == NULL || index >= map->textureCount) {
        return "";
    }
    return map->textureNames + (size_t) index * MAP_TEXTURENAME_LEN;
}

map_result Map_TexturePath(const Map *map, uint32_t index, char *out, size_t cap)
{
    const char *prefix = "textures\\";
    const char *suffix = ".TEX";
    const char *name;
    size_t n = 0;
    size_t i;

    if (map == NULL || out == NULL || index >= map->textureCount) {
        return MAP_ERR_ARG;
    }
    name = Map_TextureName(map, index);
    for (i = 0; prefix[i] != '\0'; i++) {
        if (n + 1u >= cap) {
            return MAP_ERR_ARG;
        }
        out[n++] = prefix[i];
    }
    for (i = 0; name[i] != '\0'; i++) {
        if (n + 1u >= cap) {
            return MAP_ERR_ARG;
        }
        out[n++] = name[i];
    }
    for (i = 0; suffix[i] != '\0'; i++) {
        if (n + 1u >= cap) {
            return MAP_ERR_ARG;
        }
        out[n++] = suffix[i];
    }
    out[n] = '\0';
    return MAP_OK;
}

const MapKeyValuePair *Map_FindKey(const Map *map, uint32_t actorIndex, const char *key)
{
    const MapWorldActor *wa;
    uint32_t i;

    if (map == NULL || key == NULL || actorIndex >= map->worldActorCount) {
        return NULL;
    }
    wa = &map->worldActors[actorIndex];
    for (i = 0; i < (uint32_t) wa->kvCount; i++) {
        int32_t idx = wa->kvIndices[i];

        if (idx < 0 || (uint32_t) idx >= map->kvCount) {
            continue;
        }
        if (map_streq_ni(map->kvpairs[idx].key, key, MAP_KV_LEN)) {
            return &map->kvpairs[idx];
        }
    }
    return NULL;
}

int Map_LightmapDecode(const MapFace *face, uint8_t *out, size_t cap)
{
    const int16_t *rowOffset;
    const uint8_t *payload;
    size_t w;
    size_t h;
    size_t n = 0;
    size_t row;

    if (face == NULL || out == NULL || face->lightmap == NULL) {
        return -1;
    }
    w = face->lightWidth;
    h = face->lightHeight;
    if (w == 0u || h == 0u || w * h > cap) {
        return -1;
    }
    rowOffset = MAP_LIGHTMAP_ROW_OFFSETS(face->lightmap);
    payload = MAP_LIGHTMAP_PAYLOAD(face->lightmap, face->lightHeight);
    for (row = 0; row < h; row++) {
        size_t p = (size_t) rowOffset[row];
        size_t end = (size_t) rowOffset[row + 1u];
        uint32_t col = 0u;

        if (end < p) {
            return -1;
        }
        while (p < end && col < w) {
            uint8_t b = payload[p];
            uint8_t value;
            uint32_t run;

            if ((b & 0x80u) != 0u) {
                if (p + 1u >= end) {
                    return -1;   /* truncated run header */
                }
                value = (uint8_t) (b & 0x7fu);
                run = payload[p + 1u];
                p += 2u;
            } else {
                value = b;
                run = 1u;
                p += 1u;
            }
            while (run != 0u && col < w) {
                out[n++] = value;
                col++;
                run--;
            }
        }
    }
    return (int) n;
}

const MapFaceGrid *Map_FaceGrid(const Map *map)
{
    return (map != NULL) ? &map->faceGrid : NULL;
}

const MapIndexGrid *Map_ActorGrid(const Map *map)
{
    return (map != NULL) ? &map->actorGrid : NULL;
}

const MapIndexGrid *Map_PolyobjGrid(const Map *map)
{
    return (map != NULL) ? &map->polyobjGrid : NULL;
}

int Map_CellRangeForSphere(const Map *map, float x, float y, float radius,
                           MapCellRange *out)
{
    uint32_t x0;
    uint32_t x1;
    uint32_t y0;
    uint32_t y1;

    if (map == NULL || out == NULL || map->faceGrid.cols == 0u) {
        return 0;
    }
    if (radius < 0.0f) {
        radius = 0.0f;
    }
    /* cell_rect reports a miss on either axis, which is exactly "the sphere is
     * entirely outside the grid" — the one case the engine's 13 callers are
     * written to tolerate (physics-collision.md §5.1). */
    if (!cell_rect(x - radius, x + radius, map->faceGrid.cols, map->faceGrid.originX,
                   &x0, &x1)) {
        return 0;
    }
    if (!cell_rect(y - radius, y + radius, map->faceGrid.rows, map->faceGrid.originY,
                   &y0, &y1)) {
        return 0;
    }
    out->col0 = x0;
    out->col1 = x1;
    out->row0 = y0;
    out->row1 = y1;
    return 1;
}

const MapFaceCellRecord *Map_CellFaces(const MapFaceGrid *grid, uint32_t cell,
                                       uint32_t *outCount)
{
    if (outCount != NULL) {
        *outCount = 0u;
    }
    if (grid == NULL || grid->cells == NULL || cell >= grid->cols * grid->rows) {
        return NULL;
    }
    if (outCount != NULL) {
        *outCount = grid->counts[cell];
    }
    return grid->cells[cell];
}

const uint32_t *Map_CellActors(const MapIndexGrid *grid, uint32_t cell, uint32_t *outCount)
{
    if (outCount != NULL) {
        *outCount = 0u;
    }
    if (grid == NULL || grid->cells == NULL || cell >= grid->cols * grid->rows) {
        return NULL;
    }
    if (outCount != NULL) {
        *outCount = grid->counts[cell];
    }
    return grid->cells[cell];
}

const uint32_t *Map_CellPolyobjs(const MapIndexGrid *grid, uint32_t cell, uint32_t *outCount)
{
    if (outCount != NULL) {
        *outCount = 0u;
    }
    if (grid == NULL || grid->cells == NULL || cell >= grid->cols * grid->rows) {
        return NULL;
    }
    if (outCount != NULL) {
        *outCount = grid->counts[cell];
    }
    return grid->cells[cell];
}

/*
 * Grid_BisectByZ 0x463a40, semantics pinned by map-geometry.md §5.3: the early
 * outs verbatim, and convergence on the descending-crossing bracket — the largest
 * index whose +0x0c key is still >= z, because that key is non-increasing with
 * the record index.
 */
int Map_BisectByZ(const MapFaceGrid *grid, uint32_t cell, float z)
{
    const MapFaceCellRecord *recs;
    uint32_t count = 0u;
    uint32_t lo;
    uint32_t hi;

    if (grid == NULL) {
        return -1;
    }
    recs = Map_CellFaces(grid, cell, &count);
    if (count == 0u || recs == NULL) {
        return -1;
    }
    if (recs[0].bisectZ < z) {
        return -1;
    }
    if (z < recs[count - 1u].bisectZ) {
        return (int) (count - 1u);
    }
    lo = 0u;
    hi = count - 1u;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo + 1u) / 2u;

        if (recs[mid].bisectZ >= z) {
            lo = mid;
        } else {
            hi = mid - 1u;
        }
    }
    return (int) lo;
}

/* ------------------------------------------------------------------ */
/* Semantic validation (test oracle)                                   */
/* ------------------------------------------------------------------ */

/*
 * Map_Validate — see map.h for the full contract. This is the falsifiable oracle
 * the Phase 3 MAP audit (§4) found missing. It never trusts a loader-derived
 * field when it can re-derive it from the raw records: the face 2-D AABB is
 * recomputed from the vertex pointers, the world box from the face vertices, and
 * every cell's membership is re-tested against the recomputed AABB rather than
 * against the grid's own bookkeeping. It reads only; it never mutates the Map.
 */

/* Tolerance for the world-box re-derivation comparison. The union is a min/max
 * over the same float values the loader used, so it agrees exactly; the
 * tolerance only absorbs signed-zero / FP-contraction noise and is far tighter
 * than any real datum error (the BSP-box alternative differs by whole units). */
#define MAP_VALIDATE_TOL 1e-3f

static void val_set(char *err, size_t cap, const char *msg)
{
    size_t i = 0;

    if (cap == 0u) {
        return;
    }
    while (i + 1u < cap && msg[i] != '\0') {
        err[i] = msg[i];
        i++;
    }
    err[i] = '\0';
}

static void val_err(char *err, size_t cap, const char *fmt, ...)
{
    va_list ap;

    if (cap == 0u) {
        return;
    }
    va_start(ap, fmt);
    map_format(err, cap, fmt, ap);
    va_end(ap);
}

static int map_flt_differs(float a, float b, float tol)
{
    float d = a - b;

    if (d < 0.0f) {
        d = -d;
    }
    return d > tol;
}

/* Recompute a face's 2-D (x,y) AABB from its own vertex pointers. Returns 0 when
 * the face has no usable vertices. Safe only after the vertex index-range check
 * has passed, which Map_Validate enforces first. */
static int face_xy_aabb_from_vertices(const MapFace *f, float *minx, float *miny,
                                      float *maxx, float *maxy)
{
    const MapVertex *v0;
    uint32_t v;

    if (f->vertexCount == 0u || f->vertices == NULL) {
        return 0;
    }
    v0 = f->vertices[0];
    *minx = *maxx = v0->x;
    *miny = *maxy = v0->y;
    for (v = 1u; v < f->vertexCount; v++) {
        const MapVertex *p = f->vertices[v];

        if (p->x < *minx) {
            *minx = p->x;
        }
        if (p->x > *maxx) {
            *maxx = p->x;
        }
        if (p->y < *miny) {
            *miny = p->y;
        }
        if (p->y > *maxy) {
            *maxy = p->y;
        }
    }
    return 1;
}

map_result Map_Validate(const Map *map, char *err, size_t errcap)
{
    uint32_t i;

    if (map == NULL) {
        val_set(err, errcap, "Map_Validate: null map");
        return MAP_ERR_ARG;
    }
    val_set(err, errcap, "");

    /* ---- 1. Index ranges: faces ------------------------------------- */
    for (i = 0; i < map->faceCount; i++) {
        const MapFace *f = &map->faces[i];
        uint32_t v;
        int c;

        if (f->vertexCount == 0u || f->vertices == NULL) {
            val_err(err, errcap, "face %u has no vertices", (unsigned) i);
            return MAP_ERR_FORMAT;
        }
        if (map->planeCount == 0u || f->plane < map->planes
            || f->plane >= map->planes + map->planeCount) {
            val_err(err, errcap, "face %u plane pointer is outside the plane array "
                    "(planeCount %u)", (unsigned) i, (unsigned) map->planeCount);
            return MAP_ERR_FORMAT;
        }
        if (map->texSystemCount == 0u || f->texSys < map->texSystems
            || f->texSys >= map->texSystems + map->texSystemCount) {
            val_err(err, errcap, "face %u texsys pointer is outside the texsys array "
                    "(texSystemCount %u)", (unsigned) i, (unsigned) map->texSystemCount);
            return MAP_ERR_FORMAT;
        }
        for (v = 0; v < f->vertexCount; v++) {
            if (map->vertexCount == 0u || f->vertices[v] < map->vertices
                || f->vertices[v] >= map->vertices + map->vertexCount) {
                val_err(err, errcap, "face %u vertex %u is outside the vertex array "
                        "(vertexCount %u)", (unsigned) i, (unsigned) v,
                        (unsigned) map->vertexCount);
                return MAP_ERR_FORMAT;
            }
        }
        /* textureId is unsigned; the loader rejects a negative on-disk id at
         * parse, so there is no -1/none sentinel to allow here. */
        if (f->textureId >= map->textureCount) {
            val_err(err, errcap, "face %u textureId %u is out of range (textureCount %u)",
                    (unsigned) i, (unsigned) f->textureId, (unsigned) map->textureCount);
            return MAP_ERR_FORMAT;
        }
        for (c = 0; c < 3; c++) {
            if (f->mins[c] > f->maxs[c]) {
                val_err(err, errcap, "face %u bounding box is inverted on axis %d",
                        (unsigned) i, c);
                return MAP_ERR_FORMAT;
            }
        }
    }

    /* ---- 1. Index ranges: BSP nodes --------------------------------- *
     * The notes do not pin a leaf encoding (map-geometry.md §10 leaves BSP
     * traversal to the renderer; README PD-13 leaves node semantics open). The
     * shipped data uses child == -1 as the sole leaf/terminal sentinel and
     * non-negative values as node indices, so a child is valid iff it is -1 or
     * in [0, bspCount). numFacesSubtree is the subtree face count (probable,
     * types/vbm.md) and is bounded by faceCount; the front/back face-range
     * shorts are all zero in shipped data and are not asserted. */
    for (i = 0; i < map->bspCount; i++) {
        const MapBspNode *n = &map->bspNodes[i];

        if (n->planeNum < 0 || (uint32_t) n->planeNum >= map->planeCount) {
            val_err(err, errcap, "bsp node %u planeNum %d is out of range (planeCount %u)",
                    (unsigned) i, (int) n->planeNum, (unsigned) map->planeCount);
            return MAP_ERR_FORMAT;
        }
        if (!(n->childFront == -1
              || (n->childFront >= 0 && (uint32_t) n->childFront < map->bspCount))) {
            val_err(err, errcap, "bsp node %u childFront %d is neither the leaf sentinel -1 "
                    "nor a node index < bspCount %u", (unsigned) i, (int) n->childFront,
                    (unsigned) map->bspCount);
            return MAP_ERR_FORMAT;
        }
        if (!(n->childBack == -1
              || (n->childBack >= 0 && (uint32_t) n->childBack < map->bspCount))) {
            val_err(err, errcap, "bsp node %u childBack %d is neither the leaf sentinel -1 "
                    "nor a node index < bspCount %u", (unsigned) i, (int) n->childBack,
                    (unsigned) map->bspCount);
            return MAP_ERR_FORMAT;
        }
        if (n->numFacesSubtree < 0 || (uint32_t) n->numFacesSubtree > map->faceCount) {
            val_err(err, errcap, "bsp node %u numFacesSubtree %d exceeds faceCount %u",
                    (unsigned) i, (int) n->numFacesSubtree, (unsigned) map->faceCount);
            return MAP_ERR_FORMAT;
        }
    }

    /* ---- 1. Index ranges: polyobjs / dimmers / actors / dim-maps ---- */
    for (i = 0; i < map->polyobjCount; i++) {
        const MapPolyobj *p = &map->polyobjs[i];

        if (p->startFace < 0 || p->faceCount < 0
            || (uint32_t) p->startFace + (uint32_t) p->faceCount > map->faceCount) {
            val_err(err, errcap, "polyobj %u face range [%d,%d) is out of range "
                    "(faceCount %u)", (unsigned) i, (int) p->startFace,
                    (int) (p->startFace + p->faceCount), (unsigned) map->faceCount);
            return MAP_ERR_FORMAT;
        }
    }
    for (i = 0; i < map->dimmerCount; i++) {
        const MapDimmer *d = &map->dimmers[i];

        if (d->dimMapStart < 0 || d->dimMapCount < 0
            || (uint32_t) d->dimMapStart + (uint32_t) d->dimMapCount > map->dimMapCount) {
            val_err(err, errcap, "dimmer %u dim-map range [%d,%d) exceeds dimMapCount %u",
                    (unsigned) i, (int) d->dimMapStart,
                    (int) (d->dimMapStart + d->dimMapCount), (unsigned) map->dimMapCount);
            return MAP_ERR_FORMAT;
        }
    }
    for (i = 0; i < map->worldActorCount; i++) {
        const MapWorldActor *a = &map->worldActors[i];
        int32_t k;

        if (a->kvCount < 0) {
            val_err(err, errcap, "world actor %u has negative kvCount %d",
                    (unsigned) i, (int) a->kvCount);
            return MAP_ERR_FORMAT;
        }
        if (a->kvCount > 0 && a->kvIndices == NULL) {
            val_err(err, errcap, "world actor %u has kvCount %d but no kv index array",
                    (unsigned) i, (int) a->kvCount);
            return MAP_ERR_FORMAT;
        }
        for (k = 0; k < a->kvCount; k++) {
            int32_t kv = a->kvIndices[k];

            if (kv < 0 || (uint32_t) kv >= map->kvCount) {
                val_err(err, errcap, "world actor %u kv index %d is out of range "
                        "(kvCount %u)", (unsigned) i, (int) kv, (unsigned) map->kvCount);
                return MAP_ERR_FORMAT;
            }
        }
    }
    for (i = 0; i < map->dimMapCount; i++) {
        if (map->dimMapFaces == NULL || map->faceCount == 0u
            || map->dimMapFaces[i] < map->faces
            || map->dimMapFaces[i] >= map->faces + map->faceCount) {
            val_err(err, errcap, "dim-map face %u is outside the face array", (unsigned) i);
            return MAP_ERR_FORMAT;
        }
    }

    /* ---- 3. Structural world bounds --------------------------------- *
     * Recompute the union of the face vertex AABBs and require it to equal the
     * published world box, then reject any vertex outside it. This is the real
     * oracle the audit asked for, not the tautology of comparing worldMins to the
     * same face boxes it was built from. */
    if (map->faceCount != 0u) {
        float umin[3];
        float umax[3];
        int have = 0;
        int c;

        for (i = 0; i < map->faceCount; i++) {
            const MapFace *f = &map->faces[i];
            uint32_t v;

            for (v = 0; v < f->vertexCount; v++) {
                const float *vc = (const float *) (const void *) f->vertices[v];
                int k;

                for (k = 0; k < 3; k++) {
                    if (!have || vc[k] < umin[k]) {
                        umin[k] = vc[k];
                    }
                    if (!have || vc[k] > umax[k]) {
                        umax[k] = vc[k];
                    }
                }
                have = 1;
            }
        }
        if (have) {
            for (c = 0; c < 3; c++) {
                if (map_flt_differs(umin[c], map->worldMins[c], MAP_VALIDATE_TOL)
                    || map_flt_differs(umax[c], map->worldMaxs[c], MAP_VALIDATE_TOL)) {
                    val_err(err, errcap, "world box does not equal the union of the face "
                            "vertex AABBs on axis %d (world [%d,%d] vs union [%d,%d])",
                            c, (int) map->worldMins[c], (int) map->worldMaxs[c],
                            (int) umin[c], (int) umax[c]);
                    return MAP_ERR_FORMAT;
                }
            }
            /* No separate per-vertex world-box loop: the union check above already
             * forces worldMins/Maxs to equal the union of the face vertex AABBs, so
             * every vertex is inside by construction. A vertex-outside walk here
             * would be dead code (an earlier version had one; removed 2026-12-02). */
        }
    }

    /* NOTE (audit phase3-tex-mapvalidate-audit, 2026-12-02): this face oracle
     * calls the loader's own cell_rect(), so it verifies CONSISTENCY (a face is
     * present in every cell the loader's rect math would place it) and catches
     * a face dropped from its cell. It is NOT independent of the loader's cell
     * convention; a genuinely independent oracle needs the 256-unit ceil-1
     * high-edge convention pinned first (open item). bisectZ and hasCeiling are
     * likewise unvalidated here. */

    /* ---- 2. Cell-grid membership oracle: faces ---------------------- *
     * Recompute each face's 2-D AABB from its vertices and require it to appear
     * in EVERY cell that AABB overlaps, not merely some cell. A face whose AABB
     * misses the grid entirely is not inserted (by design) and is skipped. */
    if (map->faceCount != 0u && map->faceGrid.cells != NULL && map->faceGrid.cols != 0u) {
        const MapFaceGrid *g = &map->faceGrid;

        for (i = 0; i < map->faceCount; i++) {
            const MapFace *f = &map->faces[i];
            float minx;
            float miny;
            float maxx;
            float maxy;
            uint32_t x0 = 0;
            uint32_t x1 = 0;
            uint32_t y0 = 0;
            uint32_t y1 = 0;
            uint32_t y;
            uint32_t x;

            if (!face_xy_aabb_from_vertices(f, &minx, &miny, &maxx, &maxy)) {
                continue;
            }
            if (!cell_rect(minx, maxx, g->cols, g->originX, &x0, &x1)) {
                continue;
            }
            if (!cell_rect(miny, maxy, g->rows, g->originY, &y0, &y1)) {
                continue;
            }
            for (y = y0; y <= y1; y++) {
                for (x = x0; x <= x1; x++) {
                    uint32_t cell = y * g->cols + x;
                    uint32_t n = g->counts[cell];
                    const MapFaceCellRecord *recs = g->cells[cell];
                    uint32_t r;
                    int found = 0;

                    for (r = 0; r < n; r++) {
                        if (recs[r].face == f) {
                            found = 1;
                            break;
                        }
                    }
                    if (!found) {
                        val_err(err, errcap, "face %u is missing from cell (%u,%u) that its "
                                "vertex AABB overlaps", (unsigned) i, x, y);
                        return MAP_ERR_FORMAT;
                    }
                }
            }
        }
    }

    /* ---- 2. Cell-grid membership oracle: actors --------------------- */
    if (map->worldActorCount != 0u && map->actorGrid.cells != NULL && map->actorGrid.cols != 0u) {
        const MapIndexGrid *g = &map->actorGrid;

        for (i = 0; i < map->worldActorCount; i++) {
            int cell = Map_CellIndex(map->worldActors[i].origin[0],
                                     map->worldActors[i].origin[1],
                                     g->cols, g->rows, g->originX, g->originY);
            uint32_t n;
            uint32_t k;
            int found = 0;

            if (cell < 0) {
                continue;   /* origin outside the grid: not linked, by design */
            }
            n = g->counts[cell];
            for (k = 0; k < n; k++) {
                if (g->cells[cell][k] == i) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                val_err(err, errcap, "world actor %u is missing from its origin cell %d",
                        (unsigned) i, cell);
                return MAP_ERR_FORMAT;
            }
        }
    }

    /* ---- 2. Cell-grid membership oracle: polyobjs ------------------- */
    if (map->polyobjCount != 0u && map->polyobjGrid.cells != NULL
        && map->polyobjGrid.cols != 0u) {
        const MapIndexGrid *g = &map->polyobjGrid;

        for (i = 0; i < map->polyobjCount; i++) {
            const MapPolyobj *p = &map->polyobjs[i];
            float minx;
            float miny;
            float maxx;
            float maxy;
            uint32_t x0 = 0;
            uint32_t x1 = 0;
            uint32_t y0 = 0;
            uint32_t y1 = 0;
            uint32_t y;
            uint32_t x;
            int32_t fi;

            if (p->faceCount <= 0) {
                continue;   /* no member faces to derive membership from */
            }
            {
                const MapFace *first = &map->faces[p->startFace];

                minx = first->mins[0];
                maxx = first->maxs[0];
                miny = first->mins[1];
                maxy = first->maxs[1];
                for (fi = p->startFace + 1; fi < p->startFace + p->faceCount; fi++) {
                    const MapFace *mf = &map->faces[fi];

                    if (mf->mins[0] < minx) {
                        minx = mf->mins[0];
                    }
                    if (mf->maxs[0] > maxx) {
                        maxx = mf->maxs[0];
                    }
                    if (mf->mins[1] < miny) {
                        miny = mf->mins[1];
                    }
                    if (mf->maxs[1] > maxy) {
                        maxy = mf->maxs[1];
                    }
                }
            }
            if (!cell_rect(minx, maxx, g->cols, g->originX, &x0, &x1)) {
                continue;
            }
            if (!cell_rect(miny, maxy, g->rows, g->originY, &y0, &y1)) {
                continue;
            }
            for (y = y0; y <= y1; y++) {
                for (x = x0; x <= x1; x++) {
                    uint32_t cell = y * g->cols + x;
                    uint32_t n = g->counts[cell];
                    uint32_t k;
                    int found = 0;

                    for (k = 0; k < n; k++) {
                        if (g->cells[cell][k] == i) {
                            found = 1;
                            break;
                        }
                    }
                    if (!found) {
                        val_err(err, errcap, "polyobj %u is missing from cell (%u,%u) that "
                                "its member-face AABB overlaps", (unsigned) i, x, y);
                        return MAP_ERR_FORMAT;
                    }
                }
            }
        }
    }

    return MAP_OK;
}
