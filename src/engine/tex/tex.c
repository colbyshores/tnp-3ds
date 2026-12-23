/*
 * tex.c — Take No Prisoners (Vampire engine) TEX subsystem implementation.
 *
 * Port of the `.TEX` reader and the shared colour-table loader documented in
 * research/notes/analysis/textures.md and research/notes/formats/tex.md. See
 * tex.h for the per-field citations; this file repeats them only where a choice
 * was made.
 *
 * No libc beyond <stdarg.h>/<stddef.h>/<stdint.h>. No renderer, no map loader,
 * no platform API beyond PAL_Log.
 *
 * Provenance: spec-derived (GPL v2 posture), see tex.h.
 */
#include "tex.h"

#include <math.h>

#include "pal.h"
#include "resource.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

_Static_assert(sizeof (int16_t) == 2u, "int16 is 2 bytes");
_Static_assert(sizeof (int32_t) == 4u, "int32 is 4 bytes");
_Static_assert(TEX_COLORMAP_BYTES == 16384u, "colormap is 64*256 = 16384 bytes");
_Static_assert(TEX_PALETTE_BYTES == 768u, "palette is 256*3 = 768 bytes");
_Static_assert(TEX_TRANSTBL_SIZE == 65536u, "transtbl is 256*256 = 65536 bytes");

/* The resource names, exactly as they appear in the shipped pack index. The
 * resource layer normalises case and separators, so these match regardless. */
#define TEX_PALETTE_NAME   "VAMPIRE.PAL"
#define TEX_COLORMAP_NAME  "COLORMAP.LMP"
#define TEX_TRANSTBL_NAME  "TRANSTBL.LMP"

/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

#define TEX_MSG_BUF 512

static char g_texError[TEX_MSG_BUF];

static void tf_push(char *dst, size_t cap, size_t *n, char c)
{
    if (*n + 1u < cap) {
        dst[(*n)++] = c;
    }
}

static size_t tf_digits(char *num, unsigned long v, unsigned base)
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
static void tex_format(char *dst, size_t cap, const char *fmt, va_list ap)
{
    size_t n = 0;
    char num[24];

    if (cap == 0u) {
        return;
    }
    while (*fmt != '\0') {
        if (*fmt != '%') {
            tf_push(dst, cap, &n, *fmt++);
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
                tf_push(dst, cap, &n, *s++);
            }
            break;
        }
        case 'd': {
            int v = va_arg(ap, int);
            unsigned long u;
            size_t len;
            size_t i;
            if (v < 0) {
                tf_push(dst, cap, &n, '-');
                u = (unsigned long) (-(long) v);
            } else {
                u = (unsigned long) v;
            }
            len = tf_digits(num, u, 10u);
            for (i = 0; i < len; i++) {
                tf_push(dst, cap, &n, num[i]);
            }
            break;
        }
        case 'u': {
            unsigned long u = va_arg(ap, unsigned);
            size_t len = tf_digits(num, u, 10u);
            size_t i;
            for (i = 0; i < len; i++) {
                tf_push(dst, cap, &n, num[i]);
            }
            break;
        }
        case 'x': {
            unsigned long u = va_arg(ap, unsigned);
            size_t len = tf_digits(num, u, 16u);
            size_t i;
            for (i = 0; i < len; i++) {
                tf_push(dst, cap, &n, num[i]);
            }
            break;
        }
        case '%':
            tf_push(dst, cap, &n, '%');
            break;
        default:
            tf_push(dst, cap, &n, '%');
            tf_push(dst, cap, &n, *fmt);
            break;
        }
        if (*fmt != '\0') {
            fmt++;
        }
    }
    dst[(n < cap) ? n : (cap - 1u)] = '\0';
}

static tex_result g_texResult;

static void tex_err(tex_result code, const char *fmt, ...)
{
    va_list ap;

    g_texResult = code;
    va_start(ap, fmt);
    tex_format(g_texError, sizeof g_texError, fmt, ap);
    va_end(ap);
}

static void tex_warn(const char *fmt, ...)
{
    char buf[TEX_MSG_BUF];
    va_list ap;

    va_start(ap, fmt);
    tex_format(buf, sizeof buf, fmt, ap);
    va_end(ap);
    PAL_Log(buf);
}

const char *Tex_LastError(void)
{
    return g_texError;
}

tex_result Tex_LastResult(void)
{
    return g_texResult;
}

const char *Tex_StatusText(tex_result r)
{
    switch (r) {
    case TEX_OK:           return "ok";
    case TEX_ERR_RESOURCE: return "resource load failed";
    case TEX_ERR_FORMAT:   return "malformed .TEX";
    case TEX_ERR_MEMORY:   return "zone allocation failed";
    case TEX_ERR_ARG:      return "bad argument";
    case TEX_ERR_NOZONE:   return "no current zone";
    }
    return "unknown";
}

/* ------------------------------------------------------------------ */
/* Byte helpers (no libc)                                              */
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

static void tex_copy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *) dst;
    const uint8_t *s = (const uint8_t *) src;
    size_t i;

    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
}

static void tex_zero(void *dst, size_t n)
{
    uint8_t *d = (uint8_t *) dst;
    size_t i;

    for (i = 0; i < n; i++) {
        d[i] = 0u;
    }
}

static void tex_copy_str(char *dst, size_t dstsz, const char *src)
{
    size_t i = 0;

    if (dstsz == 0u) {
        return;
    }
    if (src != NULL) {
        while (i + 1u < dstsz && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

/* ------------------------------------------------------------------ */
/* Colour tables (global singletons)                                   */
/* ------------------------------------------------------------------ */

static struct {
    Zone     *zone;
    uint8_t  *palette;     /* TEX_PALETTE_BYTES   */
    uint8_t  *colormap;    /* TEX_COLORMAP_BYTES  */
    uint8_t  *transtbl;    /* TEX_TRANSTBL_SIZE   */
    int       loaded;
} g_tex;

/*
 * Load one colour table into a permanent zone block. `minDisk` is the smallest
 * on-disk size accepted; `keep` is the number of bytes copied into the block
 * (for COLORMAP.LMP, 16384 of the 16640 on disk — textures.md §3.1). Returns 1
 * on success and writes the block to *out, else 0 with g_texError set.
 */
static int load_table(Zone *zone, const char *name, size_t minDisk,
                      size_t keep, const char *tag, uint8_t **out)
{
    void *blob = NULL;
    size_t len = 0u;
    resource_result rr;
    uint8_t *block;

    rr = Resource_LoadFile(name, &blob, &len);
    if (rr != RESOURCE_OK || blob == NULL) {
        tex_err(TEX_ERR_RESOURCE, "Tex_Init: resource '%s' did not load (%s)",
                name, Resource_StatusText(rr));
        return 0;
    }
    if (len < minDisk) {
        tex_err(TEX_ERR_FORMAT, "Tex_Init: '%s' is %u bytes, expected at least %u",
                name, (unsigned) len, (unsigned) minDisk);
        Resource_Free(blob);
        return 0;
    }
    if (len > keep) {
        /* COLORMAP.LMP ships 16,640 B but only 16,384 (rows 0-63) are
         * addressable; row 64 is dead (textures.md §3.1, §10 item 10). */
        tex_warn("Tex_Init: '%s' is %u bytes, keeping %u (extra bytes dropped)",
                 name, (unsigned) len, (unsigned) keep);
    }
    block = (uint8_t *) Zone_Alloc(zone, keep, tag);
    if (block == NULL) {
        tex_err(TEX_ERR_MEMORY, "Tex_Init: zone refused %u bytes for '%s'",
                (unsigned) keep, tag);
        Resource_Free(blob);
        return 0;
    }
    tex_copy(block, blob, keep);
    Resource_Free(blob);
    *out = block;
    return 1;
}

static void free_tables(void)
{
    if (g_tex.zone == NULL) {
        g_tex.palette = g_tex.colormap = g_tex.transtbl = NULL;
        g_tex.loaded = 0;
        return;
    }
    if (g_tex.palette != NULL) {
        Zone_Free(g_tex.zone, g_tex.palette);
    }
    if (g_tex.colormap != NULL) {
        Zone_Free(g_tex.zone, g_tex.colormap);
    }
    if (g_tex.transtbl != NULL) {
        Zone_Free(g_tex.zone, g_tex.transtbl);
    }
    g_tex.palette = g_tex.colormap = g_tex.transtbl = NULL;
    g_tex.zone = NULL;
    g_tex.loaded = 0;
}

tex_result Tex_Init(void)
{
    Zone *zone;

    g_texError[0] = '\0';
    if (g_tex.loaded) {
        return TEX_OK;
    }
    zone = Zone_Current();
    if (zone == NULL) {
        tex_err(TEX_ERR_NOZONE, "Tex_Init: no current zone");
        return TEX_ERR_NOZONE;
    }
    g_tex.zone = zone;

    if (!load_table(zone, TEX_PALETTE_NAME, TEX_PALETTE_BYTES,
                    TEX_PALETTE_BYTES, "palette", &g_tex.palette)) {
        free_tables();
        return TEX_ERR_FORMAT;
    }
    if (!load_table(zone, TEX_COLORMAP_NAME, TEX_COLORMAP_BYTES,
                    TEX_COLORMAP_BYTES, "colormap", &g_tex.colormap)) {
        free_tables();
        return TEX_ERR_FORMAT;
    }
    if (!load_table(zone, TEX_TRANSTBL_NAME, TEX_TRANSTBL_SIZE,
                    TEX_TRANSTBL_SIZE, "transtbl", &g_tex.transtbl)) {
        free_tables();
        return TEX_ERR_FORMAT;
    }
    g_tex.loaded = 1;
    return TEX_OK;
}

void Tex_Shutdown(void)
{
    free_tables();
}

int Tex_ColorTablesLoaded(void)
{
    return g_tex.loaded;
}

const uint8_t *Tex_Palette(void)
{
    return g_tex.palette;
}

const uint8_t *Tex_Colormap(void)
{
    return g_tex.colormap;
}

const uint8_t *Tex_ColormapRow(int row)
{
    if (g_tex.colormap == NULL || row < 0 || (unsigned) row >= TEX_COLORMAP_ROWS) {
        return NULL;
    }
    return g_tex.colormap + (size_t) row * TEX_COLORMAP_COLS;
}

const uint8_t *Tex_ColormapRowForLight(int light)
{
    int v;
    unsigned row;

    if (g_tex.colormap == NULL) {
        return NULL;
    }
    /* Clamp to [0, 255] then apply the pinned law (0xff - light) >> 2. */
    v = light;
    if (v < 0) {
        v = 0;
    } else if (v > 255) {
        v = 255;
    }
    row = (unsigned) ((0xff - v) >> 2);
    if (row > TEX_COLORMAP_MAX_ROW) {
        row = TEX_COLORMAP_MAX_ROW;
    }
    return g_tex.colormap + (size_t) row * TEX_COLORMAP_COLS;
}

const uint8_t *Tex_TransTBL(void)
{
    return g_tex.transtbl;
}

size_t Tex_PaletteSize(void)
{
    return g_tex.palette ? TEX_PALETTE_BYTES : 0u;
}

size_t Tex_ColormapSize(void)
{
    return g_tex.colormap ? TEX_COLORMAP_BYTES : 0u;
}

size_t Tex_TransTBLSize(void)
{
    return g_tex.transtbl ? TEX_TRANSTBL_SIZE : 0u;
}

/* ------------------------------------------------------------------ */
/* Per-texture handle                                                  */
/* ------------------------------------------------------------------ */

struct Tex {
    Zone      *zone;
    char       name[TEX_NAME_MAX];
    TexHeader  header;
    /* Owner slot for the purgable pixel block. The zone nulls this on free or
     * purge (zone.h), so a purged texture reads back as pixels == NULL. */
    void      *pixels;
    size_t     pixelsSize;
    TexMip     mip[TEX_MIP_LEVELS];
};

static void (*g_onChange)(void);

void Tex_OnChange(void (*fn)(void))
{
    g_onChange = fn;
    Zone_OnPurge(fn);                   /* the zone throws out pixels by itself, too */
}

Tex *Tex_Load(const char *name)
{
    Zone *zone;
    void *blob = NULL;
    size_t blobSize = 0u;
    resource_result rr;
    const uint8_t *b;
    Tex *tex;
    void *block;
    int w;
    int h;
    size_t size[TEX_MIP_LEVELS];
    int i;

    if (g_onChange != NULL)
        g_onChange();
    g_texError[0] = '\0';

    zone = Zone_Current();
    if (zone == NULL) {
        tex_err(TEX_ERR_NOZONE, "Tex_Load: no current zone");
        return NULL;
    }

    rr = Resource_LoadFile(name, &blob, &blobSize);
    if (rr != RESOURCE_OK || blob == NULL) {
        tex_err(rr == RESOURCE_ERR_MEMORY ? TEX_ERR_MEMORY : TEX_ERR_RESOURCE,
                "Tex_Load: resource '%s' did not load (%s)",
                name, Resource_StatusText(rr));
        return NULL;
    }
    b = (const uint8_t *) blob;

    if (blobSize < TEX_HEADER_SIZE) {
        tex_err(TEX_ERR_FORMAT, "Tex_Load: '%s' is %u bytes, header needs %u",
                name, (unsigned) blobSize, (unsigned) TEX_HEADER_SIZE);
        Resource_Free(blob);
        return NULL;
    }

    w = rd_i16(b + 0);
    h = rd_i16(b + 2);
    if (w <= 0 || h <= 0) {
        tex_err(TEX_ERR_FORMAT, "Tex_Load: '%s' has bad dimensions %d x %d",
                name, w, h);
        Resource_Free(blob);
        return NULL;
    }

    /*
     * Mip dimensions and sizes. Each mip halves both axes (formats/tex.md §1.2);
     * a halved dimension reaching 0 means the chain is degenerate for this
     * header. The smallest shipped texture is 8x8 (RED.TEX -> mip3 1x1), so the
     * shift chain never reaches 0 on retail data (formats/tex.md §7 OQ3); a
     * header that would produce a 0-sized mip is rejected rather than clamped.
     */
    for (i = 0; i < (int) TEX_MIP_LEVELS; i++) {
        int mw = w >> i;
        int mh = h >> i;
        if (mw <= 0 || mh <= 0) {
            tex_err(TEX_ERR_FORMAT,
                    "Tex_Load: '%s' mip %d is degenerate (%d x %d from %d x %d)",
                    name, i, mw, mh, w, h);
            Resource_Free(blob);
            return NULL;
        }
        size[i] = (size_t) mw * (size_t) mh;
    }

    /* Header offset checks (formats/tex.md §1.1, §2). */
    for (i = 0; i < (int) TEX_MIP_LEVELS; i++) {
        int32_t ofs = rd_i32(b + 4 + i * 4);
        if (ofs < 0 || (size_t) ofs > blobSize) {
            tex_err(TEX_ERR_FORMAT, "Tex_Load: '%s' mipOfs[%d]=%d is out of range",
                    name, i, (int) ofs);
            Resource_Free(blob);
            return NULL;
        }
    }
    if (rd_i32(b + 4) != (int32_t) TEX_HEADER_SIZE) {
        tex_err(TEX_ERR_FORMAT, "Tex_Load: '%s' mipOfs[0]=%d, expected %u",
                name, (int) rd_i32(b + 4), (unsigned) TEX_HEADER_SIZE);
        Resource_Free(blob);
        return NULL;
    }
    for (i = 0; i + 1 < (int) TEX_MIP_LEVELS; i++) {
        int32_t cur = rd_i32(b + 4 + i * 4);
        int32_t nxt = rd_i32(b + 4 + (i + 1) * 4);
        if ((size_t) nxt != (size_t) cur + size[i]) {
            tex_err(TEX_ERR_FORMAT,
                    "Tex_Load: '%s' mipOfs[%d]=%d != mipOfs[%d]+size (%u)",
                    name, i + 1, (int) nxt, i, (unsigned) ((size_t) cur + size[i]));
            Resource_Free(blob);
            return NULL;
        }
    }
    {
        int32_t last = rd_i32(b + 4 + (int) (TEX_MIP_LEVELS - 1u) * 4);
        if ((size_t) last + size[TEX_MIP_LEVELS - 1u] != blobSize) {
            tex_err(TEX_ERR_FORMAT,
                    "Tex_Load: '%s' last mip ends at %u, file is %u (no trailer expected)",
                    name, (unsigned) ((size_t) last + size[TEX_MIP_LEVELS - 1u]),
                    (unsigned) blobSize);
            Resource_Free(blob);
            return NULL;
        }
    }

    /* One purgable block holds the whole blob; the mips are sub-ranges of it. */
    tex = (Tex *) Zone_Alloc(zone, sizeof (Tex), "Tex");
    if (tex == NULL) {
        tex_err(TEX_ERR_MEMORY, "Tex_Load: zone refused the texture handle");
        Resource_Free(blob);
        return NULL;
    }
    tex_zero(tex, sizeof *tex);

    block = Zone_TagAlloc(zone, blobSize, ZONE_TAG_PURGABLE, &tex->pixels, "tex");
    if (block == NULL) {
        tex_err(TEX_ERR_MEMORY, "Tex_Load: zone refused %u bytes for '%s'",
                (unsigned) blobSize, name);
        Zone_Free(zone, tex);
        Resource_Free(blob);
        return NULL;
    }
    tex_copy(block, blob, blobSize);
    Resource_Free(blob);

    tex->zone = zone;
    tex_copy_str(tex->name, sizeof tex->name, name);
    tex->header.width = (int16_t) w;
    tex->header.height = (int16_t) h;
    for (i = 0; i < (int) TEX_MIP_LEVELS; i++) {
        int32_t ofs = rd_i32(((const uint8_t *) block) + 4 + i * 4);
        tex->header.mipOfs[i] = ofs;
        tex->mip[i].pixels = (const uint8_t *) block + ofs;
        tex->mip[i].size = size[i];
    }
    tex->pixelsSize = blobSize;
    return tex;
}

void Tex_Free(Tex *tex)
{
    if (tex == NULL) {
        return;
    }
    if (g_onChange != NULL)
        g_onChange();
    /*
     * The pixel block is purgable with tex->pixels as its owner slot, so a purge
     * already nulled it; only free it when still resident. The handle is
     * permanent and outlives the pixels, so the owner slot is never dangling.
     */
    if (tex->pixels != NULL) {
        Zone_Free(tex->zone, tex->pixels);
    }
    Zone_Free(tex->zone, tex);
}

tex_result Tex_GetMips(const Tex *tex, TexMip out[TEX_MIP_LEVELS])
{
    int i;

    if (tex == NULL || out == NULL) {
        return TEX_ERR_ARG;
    }
    if (tex->pixels == NULL) {
        /* Purged under zone pressure: the data is gone, the caller reloads. */
        return TEX_ERR_MEMORY;
    }
    for (i = 0; i < (int) TEX_MIP_LEVELS; i++) {
        out[i] = tex->mip[i];
    }
    return TEX_OK;
}

int Tex_Width(const Tex *tex)
{
    return (tex != NULL) ? (int) tex->header.width : 0;
}

int Tex_Height(const Tex *tex)
{
    return (tex != NULL) ? (int) tex->header.height : 0;
}

size_t Tex_MipSize(const Tex *tex, int level)
{
    if (tex == NULL || level < 0 || (unsigned) level >= TEX_MIP_LEVELS) {
        return 0u;
    }
    return tex->mip[level].size;
}

const TexHeader *Tex_Header(const Tex *tex)
{
    return (tex != NULL) ? &tex->header : NULL;
}

const char *Tex_Name(const Tex *tex)
{
    return (tex != NULL) ? tex->name : "";
}

size_t Tex_BytesAllocated(const Tex *tex)
{
    return (tex != NULL) ? tex->pixelsSize : 0u;
}

int Tex_PresentPalette(float gamma, float brightness, float contrast, uint8_t out[768])
{
    const uint8_t *pal = Tex_Palette();
    uint8_t        table[256];
    float          c = 1.0f - contrast;
    float          k = powf(c + 0.5f, c > 0.5f ? 3.0f : 0.5f);
    int            i;

    if (pal == NULL || out == NULL)
        return 0;
    /* PINNED constants 0x4e4fd8..0x4e5030: 1/255.5, 255, 0.5, 128, 160, 80. */
    for (i = 0; i < 256; i++) {
        float x = powf(((float) i + 0.5f) * (1.0f / 255.5f), gamma) * 255.0f + 0.5f;
        float d = (x < 128.0f) ? 128.0f - x : x - 128.0f;
        float y = powf(d * (1.0f / 128.0f), k);

        x = ((x < 128.0f ? -y : y) + 1.0f) * 128.0f - (80.0f - 160.0f * brightness);
        x = x < 0.0f ? 0.0f : x > 255.0f ? 255.0f : x;
        table[i] = (uint8_t) lrintf(x);
    }
    for (i = 0; i < 768; i++)
        out[i] = table[pal[i]];
    return 1;
}
