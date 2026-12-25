/*
 * gpu_pack.c - see gpu_pack.h.
 *
 * The file, little-endian: "TNPTEX01"; u32 count, u32 bytes of the whole file; 256 bytes of tone; count entries of 40 bytes,
 * sorted by key: u64 key (FNV-1a of the name in lower case), u64 what the original picture was (for the tools), u16 w, h,
 * u16 original w, h, u8 alpha, u8 levels, u16 0, u32 at, u32 bytes, u32 CRC-32 (for the tools). Then the pictures. All sizes
 * are there down to a short side of 8, or of 16 in an ETC1 picture that is not square, whose next one the PICA200 misreads.
 *
 * Provenance: original.
 */
#include "gpu_pack.h"

#include <stddef.h>
#include <string.h>

#include "pal.h"

#define HEAD  272u
#define ENTRY 40u
#define MOST  8192u

struct GpuPack {
    pal_file  file;
    uint32_t  count, size;
    uint8_t   tone[256];
    uint8_t  *entry;
};

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0u;

    while (n-- > 0)
        v = v << 8 | p[n];
    return v;
}

static uint64_t key_of(const uint8_t *e) { return le(e, 4) | (uint64_t) le(e + 4, 4) << 32; }

static int read_at(pal_file f, uint32_t at, void *to, uint32_t n)
{
    return PAL_FS_Seek(f, (long) at) == PAL_OK && PAL_FS_Read(f, to, n) == n;
}

GpuPack *GpuPack_Open(const char *path)
{
    uint8_t  head[HEAD];
    size_t   size = 0u;
    GpuPack *p = (GpuPack *) PAL_Mem_Alloc(sizeof *p);

    if (p == NULL)
        return NULL;
    if (PAL_FS_Open(path, &p->file, &size) != PAL_OK) {
        PAL_Mem_Free(p);
        return NULL;
    }
    if (size >= HEAD && size <= 0x7fffffffu && read_at(p->file, 0u, head, HEAD) && memcmp(head, "TNPTEX01", 8) == 0 &&
        (p->count = le(head + 8, 4)) >= 1u && p->count <= MOST && (p->size = le(head + 12, 4)) == size &&
        size >= HEAD + p->count * ENTRY && (p->entry = (uint8_t *) PAL_Mem_Alloc(p->count * ENTRY)) != NULL &&
        read_at(p->file, HEAD, p->entry, p->count * ENTRY)) {
        uint32_t i, good = 1u;

        memcpy(p->tone, head + 16, 256);
        for (i = 1u; i < 256u; i++)
            good &= p->tone[i] >= p->tone[i - 1u];
        for (i = 1u; i < p->count; i++)
            good &= key_of(p->entry + i * ENTRY) > key_of(p->entry + (i - 1u) * ENTRY);
        if (good != 0u)
            return p;
    }
    PAL_Log("GPU: this is no texture pack, or not all of it");
    GpuPack_Close(p);
    return NULL;
}

void GpuPack_Close(GpuPack *p)
{
    if (p == NULL)
        return;
    PAL_FS_Close(p->file);
    PAL_Mem_Free(p->entry);
    PAL_Mem_Free(p);
}

const uint8_t *GpuPack_Tone(const GpuPack *p) { return p->tone; }

static uint32_t level_bytes(const GpuPackItem *i, int k)
{
    return (uint32_t) ((i->w >> k) * (i->h >> k)) >> (i->alpha ? 0 : 1);
}

int GpuPack_Find(const GpuPack *p, const char *name, GpuPackItem *out)
{
    uint64_t key = 0xcbf29ce484222325u;
    uint32_t low = 0u, high = p->count, all = 0u;
    int      k;

    for (; *name != '\0'; name++)
        key = (key ^ (uint8_t) (*name >= 'A' && *name <= 'Z' ? *name + 32 : *name)) * 0x100000001b3u;
    while (low < high) {
        const uint32_t mid = (low + high) / 2u;

        if (key_of(p->entry + mid * ENTRY) < key)
            low = mid + 1u;
        else
            high = mid;
    }
    if (low >= p->count || key_of(p->entry + low * ENTRY) != key)
        return 0;
    {
        const uint8_t *e = p->entry + low * ENTRY;

        *out = (GpuPackItem) { .w = (int) le(e + 16, 2), .h = (int) le(e + 18, 2), .originalW = (int) le(e + 20, 2),
                               .originalH = (int) le(e + 22, 2), .alpha = e[24] != 0, .levels = e[25], .at = le(e + 28, 4),
                               .bytes = le(e + 32, 4) };
    }
    if (out->levels < 1 || out->levels > 8 || out->originalW < 1 || out->originalH < 1 || out->originalW > 1024 ||
        out->originalH > 1024 || out->w > 1024 || out->h > 1024 || (out->w & (out->w - 1)) != 0 || (out->h & (out->h - 1)) != 0)
        return 0;
    k = out->w < out->h ? out->w : out->h;
    if (k < 8 || k >> (out->levels - 1) != (out->alpha || out->w == out->h || k < 16 ? 8 : 16))
        return 0;
    for (k = 0; k < out->levels; k++)
        all += level_bytes(out, k);
    return all == out->bytes && out->at >= HEAD + p->count * ENTRY && out->at <= p->size && out->bytes <= p->size - out->at;
}

void GpuPack_Limit(GpuPackItem *item, int most)
{
    while (item->levels > 1 && (item->w > most || item->h > most)) {
        const uint32_t top = level_bytes(item, 0);

        item->at += top;
        item->bytes -= top;
        item->w >>= 1;
        item->h >>= 1;
        item->levels--;
    }
}

int GpuPack_Read(GpuPack *p, const GpuPackItem *item, void *to) { return read_at(p->file, item->at, to, item->bytes); }
