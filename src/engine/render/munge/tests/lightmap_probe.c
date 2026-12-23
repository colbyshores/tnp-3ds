/*
 * lightmap_probe.c — measure the per-texel light range a real map carries, two
 * ways, so the SURFACE-CACHE LIGHTING bake can be pinned to data instead of to
 * the decompiler's `value = pixel >> 1` comment alone.
 *
 *   lightmap_probe <MAPS.vpk> <MAPS\MAP.VBM>
 *
 * Two independent reads of the same faces:
 *
 *   RAW     — parse the .VBM blob straight out of the pack (header faceCount
 *             @+44, faceOffset @+52; face record 42 + 5*nV + 3*nV*nD, per
 *             loader-validation.md §1.2) and histogram the su*sv bytes at each
 *             face's back-patched lightmapFileOffset. This is the byte the
 *             retail loader freads BEFORE any encoding, i.e. the true source
 *             range.
 *
 *   DECODED — Map_Load the same map and run Map_LightmapDecode, which returns
 *             the stored (already halved) texels the bake formula consumes.
 *
 * If RAW spans ~0..255 and DECODED spans ~0..127, the `>>1` is a faithful
 * halving of a full-range source and the bake row = (255 - v) >> 2 lands in the
 * upper half of the 64-row COLORMAP.LMP. If RAW is itself only 0..127, the
 * halving is throwing away the top half of the source and the bake must be
 * re-derived. The probe decides which world we are in; it changes nothing.
 *
 * Test harness: stdio for reporting only. The subsystems it links (map/resource/
 * zone) are the engine's own, unchanged.
 *
 * Provenance: original.
 */
#include "map.h"
#include "resource.h"
#include "zone.h"
#include "pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FF_BLOCKS_LIGHTMAP 0x0000000eu   /* MAP_FF_BLOCKS_LIGHTMAP (flags & 0x0e) */

static int16_t rd_i16(const uint8_t *p) { return (int16_t) (p[0] | (p[1] << 8)); }
static uint16_t rd_u16(const uint8_t *p) { return (uint16_t) (p[0] | (p[1] << 8)); }
static int32_t rd_i32(const uint8_t *p)
{
    return (int32_t) ((uint32_t) p[0] | ((uint32_t) p[1] << 8) |
                      ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24));
}

static void hist_report(const char *label, const uint32_t *hist, uint64_t total,
                        int lo, int hi)
{
    int b;

    printf("\n%s histogram (value: count), total %llu texels, range [%d..%d]\n",
           label, (unsigned long long) total, lo, hi);
    for (b = 0; b < 256; b += 16) {
        int c;
        uint64_t bucket = 0;

        for (c = b; c < b + 16 && c < 256; c++) {
            bucket += hist[c];
        }
        if (bucket != 0) {
            uint64_t bars = bucket * 60u / (total ? total : 1u);

            if (bars > 60u) { bars = 60u; }
            printf("  %3d-%3d : %10llu  ", b, b + 15, (unsigned long long) bucket);
            for (c = 0; (uint64_t) c < bars; c++) {
                putchar('#');
            }
            putchar('\n');
        }
    }
}

int main(int argc, char **argv)
{
    const char *packPath;
    const char *mapName;
    void *blob = NULL;
    size_t blobLen = 0;
    Zone *zone;
    Map *map;
    uint32_t faceCount, faceOffset, i;
    size_t pos;
    uint32_t rawHist[256];
    uint32_t decHist[256];
    uint64_t rawTotal = 0, decTotal = 0;
    int rawLo = 255, rawHi = 0, decLo = 255, decHi = 0;
    uint32_t facesWithLm = 0;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <MAPS.vpk> <MAPS\\MAP.VBM>\n", argv[0]);
        return 2;
    }
    packPath = argv[1];
    mapName = argv[2];

    memset(rawHist, 0, sizeof(rawHist));
    memset(decHist, 0, sizeof(decHist));

    if (PAL_Init() != PAL_OK) {
        fprintf(stderr, "PAL_Init failed\n");
        return 1;
    }
    if (Resource_Init(packPath) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init('%s') failed\n", packPath);
        PAL_Shutdown();
        return 1;
    }
    zone = Zone_Create("lightmap_probe", 64u * 1024u * 1024u);
    if (zone == NULL) {
        fprintf(stderr, "Zone_Create failed\n");
        Resource_Shutdown();
        PAL_Shutdown();
        return 1;
    }
    Zone_SetCurrent(zone);

    /* ---- RAW pass: parse the blob directly, histogram the source bytes ---- */
    if (Resource_LoadFile(mapName, &blob, &blobLen) != RESOURCE_OK || blob == NULL) {
        fprintf(stderr, "Resource_LoadFile('%s') failed\n", mapName);
        Zone_SetCurrent(NULL);
        Resource_Shutdown();
        PAL_Shutdown();
        return 1;
    }
    faceCount = (uint32_t) rd_i32((const uint8_t *) blob + 44);
    faceOffset = (uint32_t) rd_i32((const uint8_t *) blob + 52);
    printf("RAW parse: blob %zu bytes, faceCount %u, faceOffset %u\n",
           blobLen, faceCount, faceOffset);

    pos = faceOffset;
    for (i = 0; i < faceCount; i++) {
        int32_t flags;
        int nV, nD, su, sv, lmFileOffset;
        size_t texels, t;

        if (pos + 10 > blobLen) { break; }
        pos += 2;                       /* plane */
        flags = rd_i32((const uint8_t *) blob + pos); pos += 4;
        pos += 2;                       /* texsys */
        nV = rd_i16((const uint8_t *) blob + pos); pos += 2;
        if (nV < 0 || pos + (size_t) 5 * (size_t) nV > blobLen) { break; }
        pos += (size_t) 5 * (size_t) nV;   /* verts + colors */
        nD = rd_i16((const uint8_t *) blob + pos);
        if (nD < 0) { nD = -nD; }
        pos += 2;
        if (nD < 0 || pos + (size_t) 3 * (size_t) nV * (size_t) nD > blobLen) { break; }
        pos += (size_t) 3 * (size_t) nV * (size_t) nD;   /* dim colors */
        pos += 2;                       /* lmTex */
        su = rd_u16((const uint8_t *) blob + pos); pos += 2;
        sv = rd_u16((const uint8_t *) blob + pos); pos += 2;
        pos += 20;                      /* 5 floats */
        lmFileOffset = rd_i32((const uint8_t *) blob + pos); pos += 4;

        if (su == 0 || sv == 0 || (flags & FF_BLOCKS_LIGHTMAP) != 0 || lmFileOffset < 0) {
            continue;
        }
        texels = (size_t) su * (size_t) sv;
        if ((size_t) lmFileOffset + texels > blobLen) { continue; }
        for (t = 0; t < texels; t++) {
            uint8_t v = ((const uint8_t *) blob)[lmFileOffset + t];

            rawHist[v]++;
            rawTotal++;
            if (v < rawLo) { rawLo = v; }
            if (v > rawHi) { rawHi = v; }
        }
        facesWithLm++;
    }
    printf("RAW: %u faces carry a lightmap\n", facesWithLm);
    if (rawTotal != 0) { hist_report("RAW", rawHist, rawTotal, rawLo, rawHi); }

    /* ---- DECODED pass: Map_Load + Map_LightmapDecode ---- */
    map = Map_Load(mapName);
    if (map == NULL) {
        fprintf(stderr, "Map_Load('%s') failed: %s\n", mapName, Map_LastError());
    } else {
        uint32_t nf = Map_FaceCount(map);
        uint8_t *dec = (uint8_t *) malloc(65536u);

        for (i = 0; i < nf; i++) {
            const MapFace *f = Map_FaceAt(map, i);
            size_t need = (size_t) f->lightWidth * (size_t) f->lightHeight;
            int n, k;

            if (f->lightmap == NULL || need == 0 || need > 65536u) { continue; }
            n = Map_LightmapDecode(f, dec, need);
            for (k = 0; k < n; k++) {
                uint8_t v = dec[k];

                decHist[v]++;
                decTotal++;
                if (v < decLo) { decLo = v; }
                if (v > decHi) { decHi = v; }
            }
        }
        printf("\nDECODED (stored, halved) texels: %llu, range [%d..%d]\n",
               (unsigned long long) decTotal, decLo, decHi);
        if (decTotal != 0) { hist_report("DECODED", decHist, decTotal, decLo, decHi); }

        /* Implied bake row range for the two MINLIGHT candidates. */
        if (decTotal != 0) {
            int ml;
            printf("\nImplied bake row = (255 - clamp(v, MINLIGHT)) >> 2 over the\n"
                   "64-row COLORMAP.LMP (row 0 = brightest, row 63 = darkest):\n");
            for (ml = 0; ml <= 16; ml += 16) {
                int vlo = decLo < ml ? ml : decLo;
                int rowBright = (255 - decHi) >> 2;
                int rowDark = (255 - vlo) >> 2;

                printf("  MINLIGHT=%2d -> rows %d (brightest) .. %d (darkest)\n",
                       ml, rowBright, rowDark);
            }
        }
        free(dec);
        Map_Free(map);
    }

    Zone_SetCurrent(NULL);
    Resource_Free(blob);
    Resource_Shutdown();
    PAL_Shutdown();
    return 0;
}
