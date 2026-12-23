/*
 * trace_writer.c — `.tnptrace` writer core. Byte layout authority:
 * tools/parity/parity/trace_format.py and tools/parity/DESIGN.md §3.
 *
 * Container (DESIGN.md §3.1):
 *   u32   crc32 of everything after this field
 *   Header 160 B fixed (HEADER_FMT "<8sHH64s32sfIiifIIIII12s")
 *   meta   metaLen bytes UTF-8 JSON
 *   body   record_count records, each: u8 kind | u8 flags | u32 tick |
 *          u32 payloadLen | payloadLen bytes   (RECORD_HEADER "<BBHI")
 *
 * CRC32 is the standard reflected CRC-32 (poly 0xEDB88320, init/xorout
 * 0xFFFFFFFF) — identical to zlib.crc32, which is what TraceReader validates.
 *
 * All multi-byte fields are serialised little-endian explicitly (no host-endian
 * assumption, no libc), so the writer is portable C11. I/O and memory are PAL
 * only; the only libc calls are ISO C getenv/atexit for enablement + flush.
 *
 * Provenance: original.
 */
#include "trace.h"

#include "pal.h"

#include <stdlib.h>   /* getenv, atexit (ISO C, not stdio) */
#include <stdint.h>

/* --- format constants (must match trace_format.py) ----------------------- */

#define TRACE_MAGIC   "TNPTRACE"
#define FORMAT_MAJOR  1
#define FORMAT_MINOR  0
#define HEADER_SIZE   160
#define REC_META      0x01
#define REC_ENTITY    0x02

#define ENTITY_STRIDE 444      /* PC_LoadObject stride (DESIGN.md §3.2)      */
#define GRID_CELL     256.0f   /* collision grid cell (DESIGN.md §3.2)       */
#define FPU_CW_DEFAULT 0x037F  /* 64-bit mantissa / round-to-nearest (§6.3)  */

/* meta JSON written verbatim; the reader only json.loads() it. */
static const char TRACE_META_JSON[] = "{}";

/* --- writer state -------------------------------------------------------- */

static int      tr_enabled;       /* 1 while a trace is open                  */
static int      tr_closed;        /* finalize done (guards double close)      */
static int      tr_env_checked;   /* lazy TNP_TRACE read done                 */
static char    *tr_path;          /* PAL-allocated copy of the output path    */
static uint8_t *tr_body;          /* growable body buffer                     */
static size_t   tr_body_len;
static size_t   tr_body_cap;
static uint32_t tr_record_count;  /* records appended                         */
static uint32_t tr_distinct;      /* distinct ticks (non-decreasing emission) */
static uint32_t tr_last_tick;
static int      tr_have_last;
static float    tr_frametime;     /* header frametime, last Trace_Frame value */

/* --- little-endian serialisation (no libc, no host-endian assumption) ----- */

static void w_u16(uint8_t *b, size_t off, uint16_t v)
{
    b[off]     = (uint8_t)(v & 0xFFu);
    b[off + 1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void w_u32(uint8_t *b, size_t off, uint32_t v)
{
    b[off]     = (uint8_t)(v & 0xFFu);
    b[off + 1] = (uint8_t)((v >> 8) & 0xFFu);
    b[off + 2] = (uint8_t)((v >> 16) & 0xFFu);
    b[off + 3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void w_i32(uint8_t *b, size_t off, int32_t v)
{
    w_u32(b, off, (uint32_t)v);
}

static void w_f32(uint8_t *b, size_t off, float f)
{
    /* Union type-punning: the IEEE-754 binary32 bit pattern of f. gcc/clang
     * define this; it avoids memcpy and any host float assumption beyond the
     * format's own "f32" definition. */
    union { float f; uint32_t u; } bits;
    bits.f = f;
    w_u32(b, off, bits.u);
}

/* --- CRC32 (reflected, == zlib.crc32) ------------------------------------ */

static uint32_t crc_table[256];
static int      crc_ready;

static void crc_init(void)
{
    uint32_t n;
    for (n = 0; n < 256; n++) {
        uint32_t c = n;
        int k;
        for (k = 0; k < 8; k++)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[n] = c;
    }
    crc_ready = 1;
}

static uint32_t crc32_buf(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    if (!crc_ready)
        crc_init();
    for (i = 0; i < n; i++)
        c = crc_table[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* --- small helpers (no libc) --------------------------------------------- */

static size_t tr_strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

static int tr_body_reserve(size_t extra)
{
    size_t need = tr_body_len + extra;
    size_t ncap;
    void *np;
    if (need <= tr_body_cap)
        return 1;
    ncap = tr_body_cap ? tr_body_cap : 1024u;
    while (ncap < need)
        ncap *= 2;
    np = tr_body ? PAL_Mem_Realloc(tr_body, ncap) : PAL_Mem_Alloc(ncap);
    if (!np)
        return 0;
    tr_body = (uint8_t *)np;
    tr_body_cap = ncap;
    return 1;
}

static int tr_append(const uint8_t *src, size_t n)
{
    size_t i;
    if (!tr_body_reserve(n))
        return 0;
    for (i = 0; i < n; i++)
        tr_body[tr_body_len + i] = src[i];
    tr_body_len += n;
    return 1;
}

/* Append one framed record and update counts. */
static void tr_emit(uint8_t kind, uint8_t flags, uint32_t tick,
                    const uint8_t *payload, size_t plen)
{
    uint8_t rh[8];
    rh[0] = kind;
    rh[1] = flags;
    w_u32(rh, 2, tick);
    w_u32(rh, 4, (uint32_t)plen);
    if (!tr_append(rh, 8))
        return;
    if (plen && !tr_append(payload, plen))
        return;
    tr_record_count++;
    if (!tr_have_last || tick != tr_last_tick) {
        tr_distinct++;
        tr_have_last = 1;
        tr_last_tick = tick;
    }
}

/* --- public -------------------------------------------------------------- */

int Trace_Enabled(void)
{
    if (!tr_env_checked) {
        const char *p;
        tr_env_checked = 1;
        p = getenv("TNP_TRACE");
        if (p && *p)
            Trace_Open(p);
    }
    return tr_enabled && !tr_closed;
}

int Trace_Open(const char *path)
{
    size_t n;
    size_t i;

    if (tr_enabled)
        return 1;
    if (!path || !*path)
        return 0;

    n = tr_strlen(path);
    tr_path = (char *)PAL_Mem_Alloc(n + 1);
    if (!tr_path)
        return 0;
    for (i = 0; i <= n; i++)
        tr_path[i] = path[i];

    tr_enabled = 1;
    tr_closed = 0;
    tr_body_len = 0;
    tr_record_count = 0;
    tr_distinct = 0;
    tr_have_last = 0;
    tr_last_tick = 0;
    tr_frametime = 0.0f;

    /* Flush at normal process exit so an engine run that never calls
     * Trace_Close explicitly still writes a complete trace. */
    atexit(Trace_Close);
    return 1;
}

void Trace_Meta(int tick, float time, int rng_calls, int rng_value, int collisions)
{
    uint8_t p[20];
    if (!tr_enabled || tr_closed)
        return;
    /* META_FMT "<ifiii": rng_calls, time, rng_value, collisions, pad */
    w_i32(p, 0, (int32_t)rng_calls);
    w_f32(p, 4, time);
    w_i32(p, 8, (int32_t)rng_value);
    w_i32(p, 12, (int32_t)collisions);
    w_i32(p, 16, 0);
    tr_emit(REC_META, 0, (uint32_t)tick, p, sizeof(p));
}

void Trace_Entity(int tick, int ent, unsigned int model, int health,
                  unsigned int flags, int frame,
                  float x, float y, float z,
                  float vx, float vy, float vz,
                  float yaw, float pitch, float roll,
                  float scale_x, float scale_y)
{
    uint8_t p[62];
    if (!tr_enabled || tr_closed)
        return;
    /* ENTITY_FMT "<iHiiifffffffffff" — field order is the specification. */
    w_i32(p, 0,  (int32_t)ent);
    w_u16(p, 4,  (uint16_t)model);
    w_i32(p, 6,  (int32_t)health);
    w_u32(p, 10, (uint32_t)flags);
    w_i32(p, 14, (int32_t)frame);
    w_f32(p, 18, x);
    w_f32(p, 22, y);
    w_f32(p, 26, z);
    w_f32(p, 30, vx);
    w_f32(p, 34, vy);
    w_f32(p, 38, vz);
    w_f32(p, 42, yaw);
    w_f32(p, 46, pitch);
    w_f32(p, 50, roll);
    w_f32(p, 54, scale_x);
    w_f32(p, 58, scale_y);
    tr_emit(REC_ENTITY, 0, (uint32_t)tick, p, sizeof(p));
}

void Trace_Frame(int tick, float time, float frametime)
{
    float t;
    if (!tr_enabled || tr_closed)
        return;
    tr_frametime = frametime;
    Trace_Meta(tick, time, 0, 0, 0);
    /* Synthetic entity with deterministic motion so every float field is
     * exercised (position, velocity, orientation, scale). */
    t = (float)tick;
    Trace_Entity(tick, 1, 0u, 100, 0u, 0,
                 t, 2.0f, 3.0f,
                 0.5f, 0.5f, 0.5f,
                 t * 0.01f, 0.0f, 0.0f,
                 1.0f, 1.0f);
}

void Trace_Close(void)
{
    uint8_t hdr[HEADER_SIZE];
    uint8_t crcbytes[4];
    const size_t meta_len = tr_strlen(TRACE_META_JSON);
    size_t blob_len;
    size_t off = 0;
    size_t i;
    uint32_t crc;
    uint8_t *blob;
    pal_file f = PAL_FILE_NONE;
    size_t sz = 0;

    if (!tr_enabled || tr_closed)
        return;
    tr_closed = 1;

    for (i = 0; i < HEADER_SIZE; i++)
        hdr[i] = 0;

    /* magic 8s @0 */
    for (i = 0; i < 8; i++)
        hdr[i] = (uint8_t)TRACE_MAGIC[i];
    w_u16(hdr, 8, FORMAT_MAJOR);
    w_u16(hdr, 10, FORMAT_MINOR);
    /* build sha256 64s @12 -> zeros (port build, no oracle hash) */
    /* map 32s @76 -> zeros */
    w_f32(hdr, 108, tr_frametime);
    w_u32(hdr, 112, 0u);                 /* rng seed */
    w_i32(hdr, 116, (int32_t)FPU_CW_DEFAULT);
    w_i32(hdr, 120, (int32_t)ENTITY_STRIDE);
    w_f32(hdr, 124, GRID_CELL);
    w_u32(hdr, 128, tr_distinct);        /* tick count */
    w_u32(hdr, 132, tr_record_count);    /* record count */
    w_u32(hdr, 136, (uint32_t)meta_len);
    /* reserved @140 (8 B) and @148 (12 B) stay zero */

    /* Assemble blob = header | meta | body, CRC32 over it, then write
     * [u32 crc][blob]. The CRC field itself is excluded (it is prepended). */
    blob_len = HEADER_SIZE + meta_len + tr_body_len;
    blob = (uint8_t *)PAL_Mem_Alloc(blob_len ? blob_len : 1);
    if (!blob)
        goto cleanup;
    for (i = 0; i < HEADER_SIZE; i++)
        blob[off++] = hdr[i];
    for (i = 0; i < meta_len; i++)
        blob[off++] = (uint8_t)TRACE_META_JSON[i];
    for (i = 0; i < tr_body_len; i++)
        blob[off++] = tr_body[i];

    crc = crc32_buf(blob, blob_len);
    w_u32(crcbytes, 0, crc);

    if (PAL_FS_OpenMode(tr_path, &f, &sz, PAL_FS_WRITE) == PAL_OK) {
        PAL_FS_Write(f, crcbytes, 4);
        PAL_FS_Write(f, blob, blob_len);
        PAL_FS_Close(f);
    }
    PAL_Mem_Free(blob);

cleanup:
    PAL_Mem_Free(tr_body);
    tr_body = 0;
    tr_body_cap = 0;
    tr_body_len = 0;
    PAL_Mem_Free(tr_path);
    tr_path = 0;
    tr_enabled = 0;
}
