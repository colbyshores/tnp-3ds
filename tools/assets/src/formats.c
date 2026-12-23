/* formats.c — structural validators. See formats.h.
 * Provenance: spec-derived, see formats.h. */
#include "formats.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAIL(...)                                   \
    do {                                            \
        r->ok = 0;                                  \
        snprintf(r->msg, sizeof(r->msg), __VA_ARGS__); \
        return -1;                                  \
    } while (0)

/* As FAIL, but unwinds the VBM scratch buffers through the shared cleanup. */
#define VFAIL(...)                                  \
    do {                                            \
        r->ok = 0;                                  \
        snprintf(r->msg, sizeof(r->msg), __VA_ARGS__); \
        goto failed;                                \
    } while (0)

/* As FAIL, but unwinds the .SEQ visited set through the shared cleanup. */
#define SFAIL(...)                                  \
    do {                                            \
        r->ok = 0;                                  \
        snprintf(r->msg, sizeof(r->msg), __VA_ARGS__); \
        goto seq_failed;                            \
    } while (0)

#define OKF(...)                                    \
    do {                                            \
        r->ok = 1;                                  \
        snprintf(r->msg, sizeof(r->msg), __VA_ARGS__); \
        return 0;                                   \
    } while (0)

static uint16_t rd16u(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int32_t rd16s(const uint8_t *p) { return (int32_t)(int16_t)rd16u(p); }

static uint32_t rd32u(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t rd32s(const uint8_t *p) { return (int32_t)rd32u(p); }

static int is_pow2(int32_t v)
{
    return v > 0 && (v & (v - 1)) == 0;
}

/* Length of `s` including its NUL, or 0 when no NUL appears before `end`. */
static size_t cstr_span(const uint8_t *d, size_t off, size_t n)
{
    size_t i = off;
    while (i < n && d[i] != 0) i++;
    if (i >= n) return 0;
    return (i - off) + 1;
}

static const char *ext_only(const char *ext)
{
    const char *dot = strrchr(ext, '.');
    return dot ? dot + 1 : ext;
}

static int ext_is(const char *ext, const char *want)
{
    const char *e = ext_only(ext);
    size_t i;
    for (i = 0; want[i]; i++) {
        char a = e[i], b = want[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (a != b) return 0;
    }
    return e[i] == '\0';
}

/* --- .TEX — miptex_t + 4-level mip chain (formats/tex.md) ----------------- */

int tex_validate(const uint8_t *d, size_t n, fmt_result_t *r)
{
    int32_t w, h, ofs[4];
    size_t sz[4];
    int i;

    if (n < 20) FAIL("file is %zu bytes, smaller than the 20-byte miptex_t", n);
    w = rd16s(d + 0);
    h = rd16s(d + 2);
    for (i = 0; i < 4; i++) ofs[i] = rd32s(d + 4 + 4 * i);

    if (w <= 0 || h <= 0) FAIL("width/height are %dx%d", w, h);
    if (!is_pow2(w) || !is_pow2(h))
        FAIL("dimensions %dx%d are not powers of two", w, h);
    if ((w >> 3) < 1 || (h >> 3) < 1)
        FAIL("dimensions %dx%d collapse mip 3 to zero", w, h);
    if (ofs[0] != 20) FAIL("texOfs[0] is %d, expected 20", ofs[0]);

    sz[0] = (size_t)w * (size_t)h;
    for (i = 1; i < 4; i++)
        sz[i] = (size_t)(w >> i) * (size_t)(h >> i);

    for (i = 0; i < 3; i++) {
        if (ofs[i + 1] != ofs[i] + (int32_t)sz[i])
            FAIL("texOfs[%d] is %d, expected texOfs[%d] (%d) + mip%d size (%lu)",
                 i + 1, ofs[i + 1], i, ofs[i], i, (unsigned long)sz[i]);
    }
    if ((size_t)ofs[3] + sz[3] != n)
        FAIL("mip 3 ends at %lu but the file is %lu bytes",
             (unsigned long)((size_t)ofs[3] + sz[3]), (unsigned long)n);

    OKF("%dx%d, mips %lu/%lu/%lu/%lu", w, h,
        (unsigned long)sz[0], (unsigned long)sz[1],
        (unsigned long)sz[2], (unsigned long)sz[3]);
}

/* --- .SFD — sprite frame definition (formats/sfd.md) ---------------------- */

int sfd_validate(const uint8_t *d, size_t n, fmt_result_t *r)
{
    int32_t count, i;
    int32_t minDim = 1 << 30, maxDim = 0;
    long totalPixels = 0;
    int negativeOrigin = 0;

    if (n < 4) FAIL("file is %zu bytes, too small for a frame count", n);
    count = rd32s(d);
    if (count <= 0) FAIL("frameCount is %d (expected 1..)", count);
    if ((size_t)4 + (size_t)4 * (size_t)count > n)
        FAIL("frameCount %d needs %lu bytes of offset table, file is %lu",
             count, (unsigned long)(4 + 4 * (size_t)count), (unsigned long)n);

    if ((int64_t)rd32s(d + 4) != 4 + 4 * (int64_t)count)
        FAIL("frameOffset[0] is %d, expected %ld (immediately after the table)",
             rd32s(d + 4), (long)(4 + 4 * (int64_t)count));

    for (i = 0; i < count; i++) {
        int32_t off = rd32s(d + 4 + 4 * i);
        int32_t w, h, ox, oy;
        size_t end;

        if (off < 0 || (size_t)off + 8 > n)
            FAIL("frame %d offset %d is outside the file (%lu bytes)",
                 i, off, (unsigned long)n);
        w = rd16s(d + off + 0);
        h = rd16s(d + off + 2);
        ox = rd16s(d + off + 4);
        oy = rd16s(d + off + 6);
        if (w < 0 || h < 0) FAIL("frame %d has negative size %dx%d", i, w, h);
        if (w > 0 && w < minDim) minDim = w;
        if (h > 0 && h < minDim) minDim = h;
        if (w > maxDim) maxDim = w;
        if (h > maxDim) maxDim = h;
        if (ox < 0 || oy < 0) negativeOrigin++;
        end = (size_t)off + 8 + (size_t)w * (size_t)h;
        if (end > n)
            FAIL("frame %d (%dx%d at %d) runs to %lu, past the %lu-byte file",
                 i, w, h, off, (unsigned long)end, (unsigned long)n);
        if (i + 1 < count) {
            int32_t next = rd32s(d + 4 + 4 * (i + 1));
            if (next != (int32_t)end)
                FAIL("frame %d ends at %lu but frameOffset[%d] is %d",
                     i, (unsigned long)end, i + 1, next);
        } else if (end != n) {
            FAIL("last frame ends at %lu but the file is %lu bytes",
                 (unsigned long)end, (unsigned long)n);
        }
        totalPixels += (long)w * (long)h;
    }

    OKF("%d frame(s), %ld pixel(s), dims %d..%d, %d negative origin(s)",
        count, totalPixels, minDim, maxDim, negativeOrigin);
}

/* --- .VBM — runtime map (formats/vbm.md, bspbin.c OutputModel) ------------ */

#define VBM_HDR_SIZE 108

static int vbm_expect(const uint8_t *d, size_t n, size_t p, int32_t off,
                      const char *what, fmt_result_t *r)
{
    (void)d; (void)n;
    if (off < 0) FAIL("%s offset is negative (%d)", what, off);
    if ((int64_t)p != (int64_t)off)
        FAIL("%s: section ends at %lu but the header says %d",
             what, (unsigned long)p, off);
    return 0;
}

int vbm_validate(const uint8_t *d, size_t n, fmt_result_t *r)
{
    int32_t major, minor, fileSize;
    int32_t texCount, kvCount, vertCount, planeCount, faceCount, texSysCount;
    int32_t bspCount, actorCount, polyCount, dimmerCount, dimMapCount;
    int32_t texNameOfs, kvOfs, vertOfs, planeOfs, faceOfs, texSysOfs;
    int32_t lightMapOfs, bspOfs, actorOfs, polyOfs, dimmerOfs, dimMapOfs;
    int32_t collDataOfs;
    size_t p;
    int32_t i;
    uint32_t *lmSize = NULL;
    int32_t *dmFace = NULL;
    size_t lmTotal = 0, dlmTotal = 0;
    long faceBytes = 0;

    if (n < VBM_HDR_SIZE)
        FAIL("file is %zu bytes, smaller than the %d-byte vbmheader_t",
             n, VBM_HDR_SIZE);
    if (memcmp(d, "VBM ", 4) != 0)
        FAIL("magic is '%c%c%c%c', expected 'VBM '",
             d[0], d[1], d[2], d[3]);

    major = rd16s(d + 4);
    minor = rd16s(d + 6);
    fileSize = rd32s(d + 8);
    texCount = rd32s(d + 12);
    texNameOfs = rd32s(d + 16);
    kvCount = rd32s(d + 20);
    kvOfs = rd32s(d + 24);
    vertCount = rd32s(d + 28);
    vertOfs = rd32s(d + 32);
    planeCount = rd32s(d + 36);
    planeOfs = rd32s(d + 40);
    faceCount = rd32s(d + 44);
    lightMapOfs = rd32s(d + 48);
    faceOfs = rd32s(d + 52);
    texSysCount = rd32s(d + 56);
    texSysOfs = rd32s(d + 60);
    bspCount = rd32s(d + 64);
    bspOfs = rd32s(d + 68);
    actorCount = rd32s(d + 72);
    actorOfs = rd32s(d + 76);
    polyCount = rd32s(d + 80);
    polyOfs = rd32s(d + 84);
    dimmerCount = rd32s(d + 88);
    dimmerOfs = rd32s(d + 92);
    dimMapCount = rd32s(d + 96);
    dimMapOfs = rd32s(d + 100);
    collDataOfs = rd32s(d + 104);

    if (major != 10) FAIL("majorVersion is %d, expected 10", major);
    if (texCount < 0 || kvCount < 0 || vertCount < 0 || planeCount < 0 ||
        faceCount < 0 || texSysCount < 0 || bspCount < 0 || actorCount < 0 ||
        polyCount < 0 || dimmerCount < 0 || dimMapCount < 0)
        FAIL("a section count is negative");
    if ((size_t)fileSize != n)
        FAIL("header fileSize is %d but the file is %lu bytes",
             fileSize, (unsigned long)n);

    lmSize = (uint32_t *)calloc((size_t)(faceCount > 0 ? faceCount : 1),
                                sizeof(uint32_t));
    dmFace = (int32_t *)calloc((size_t)(dimMapCount > 0 ? dimMapCount : 1),
                               sizeof(int32_t));
    if (lmSize == NULL || dmFace == NULL) {
        free(lmSize);
        free(dmFace);
        FAIL("out of memory walking %d faces / %d dimMaps", faceCount, dimMapCount);
    }

    p = VBM_HDR_SIZE;
    if (vbm_expect(d, n, p, texNameOfs, "textureName", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)texCount * 32) goto truncated;
    p += (size_t)texCount * 32;

    if (vbm_expect(d, n, p, kvOfs, "kv", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)kvCount * 64) goto truncated;
    p += (size_t)kvCount * 64;

    if (vbm_expect(d, n, p, vertOfs, "vertex", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)vertCount * 12) goto truncated;
    p += (size_t)vertCount * 12;

    if (vbm_expect(d, n, p, planeOfs, "plane", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)planeCount * 16) goto truncated;
    p += (size_t)planeCount * 16;

    if (vbm_expect(d, n, p, texSysOfs, "textureSystem", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)texSysCount * 24) goto truncated;
    p += (size_t)texSysCount * 24;

    /* faces: 42 + 5*nV + 3*nV*nD bytes each */
    if (vbm_expect(d, n, p, faceOfs, "face", r) != 0) goto failed;
    for (i = 0; i < faceCount; i++) {
        size_t base = p, q;
        int32_t nV, negND, nD, lmTex, su, sv;

        if (base + 10 > n) goto truncated;
        nV = rd16s(d + base + 8);
        if (nV < 0) { VFAIL("face %d has nVertices %d", i, nV); }
        q = base + 10 + (size_t)2 * (size_t)nV + (size_t)3 * (size_t)nV;
        if (q + 2 > n) goto truncated;
        negND = rd16s(d + q);
        nD = -negND;
        if (nD < 0) VFAIL("face %d stores -nDimmers = %d", i, negND);
        q += 2 + (size_t)3 * (size_t)nV * (size_t)nD;
        if (q + 6 + 20 + 4 > n) goto truncated;
        lmTex = rd16s(d + q);
        su = rd16s(d + q + 2);
        sv = rd16s(d + q + 4);
        if (su < 0 || sv < 0) VFAIL("face %d has negative lightmap samples %dx%d", i, su, sv);
        if (lmTex < 0 || lmTex >= texCount)
            VFAIL("face %d lightmap texture index %d is outside 0..%d - 1",
                 i, lmTex, texCount);
        q += 6 + 20 + 4;
        if ((int64_t)(q - base) != 42 + 5 * (int64_t)nV + 3 * (int64_t)nV * nD)
            VFAIL("face %d sized %lu, expected 42 + 5*%d + 3*%d*%d", i,
                 (unsigned long)(q - base), nV, nV, nD);
        lmSize[i] = (uint32_t)su * (uint32_t)sv;
        lmTotal += lmSize[i];
        faceBytes += (long)(q - base);
        p = q;
    }

    if (vbm_expect(d, n, p, bspOfs, "bsp", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)bspCount * 44) goto truncated;
    p += (size_t)bspCount * 44;

    if (vbm_expect(d, n, p, actorOfs, "actor", r) != 0) goto failed;
    for (i = 0; i < actorCount; i++) {
        int32_t kv;
        if (p + 20 > n) goto truncated;
        kv = rd32s(d + p + 16);
        if (kv < 0) VFAIL("actor %d has kvCount %d", i, kv);
        if ((int64_t)n - (int64_t)p < 20 + (int64_t)4 * kv) goto truncated;
        p += 20 + (size_t)4 * (size_t)kv;
    }

    if (vbm_expect(d, n, p, polyOfs, "polyentity", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)polyCount * 4) goto truncated;
    p += (size_t)polyCount * 4;

    if (vbm_expect(d, n, p, dimmerOfs, "dimmer", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)dimmerCount * 36) goto truncated;
    p += (size_t)dimmerCount * 36;

    if (vbm_expect(d, n, p, dimMapOfs, "dimMap", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)dimMapCount * 8) goto truncated;
    for (i = 0; i < dimMapCount; i++) {
        int32_t fi = rd16s(d + p + (size_t)8 * i + 0);
        int32_t di = rd16s(d + p + (size_t)8 * i + 2);
        if (fi < 0 || fi >= faceCount)
            VFAIL("dimMap %d faceIndex %d is outside 0..%d", i, fi, faceCount - 1);
        if (di < 0 || di >= dimmerCount)
            VFAIL("dimMap %d dimmerIndex %d is outside 0..%d", i, di, dimmerCount - 1);
        dmFace[i] = fi;
    }
    p += (size_t)dimMapCount * 8;

    if (vbm_expect(d, n, p, lightMapOfs, "lightMap", r) != 0) goto failed;
    if ((int64_t)n - (int64_t)p < (int64_t)lmTotal) goto truncated;
    p += lmTotal;

    for (i = 0; i < dimMapCount; i++) dlmTotal += lmSize[dmFace[i]];
    if ((int64_t)n - (int64_t)p < (int64_t)dlmTotal) goto truncated;
    p += dlmTotal;

    if (p != n)
        VFAIL("sections account for %lu bytes but the file is %lu bytes",
             (unsigned long)p, (unsigned long)n);

    free(lmSize);
    free(dmFace);
    OKF("v%d.%d, %d faces (%ld B), %d verts, %d planes, %d bsp, %d actors, "
        "%d polys, %d dimmers, %d dimMaps, lightmaps %lu+%lu B, collData=%d",
        major, minor, faceCount, faceBytes, vertCount, planeCount, bspCount,
        actorCount, polyCount, dimmerCount, dimMapCount,
        (unsigned long)lmTotal, (unsigned long)dlmTotal, collDataOfs);

failed:
    free(lmSize);
    free(dmFace);
    return -1;

truncated:
    free(lmSize);
    free(dmFace);
    FAIL("file truncated: section walk needs more than the %lu available bytes",
         (unsigned long)n);
}

/* --- .SEQ — animation sequence (formats/seq.md) --------------------------- */

int seq_validate(const uint8_t *d, size_t n, fmt_result_t *r)
{
    int32_t version, sndOff, sndCount, sndSize, sfdOff, sfdCount, sfdSize;
    int32_t animOff, animCount, animSize, pcOff, pcCount;
    size_t p;
    int32_t i;
    uint8_t *visited = NULL;
    long longestWalk = 0, loops = 0, one_shots = 0, visitedFrames = 0;

    if (n < 52) FAIL("file is %zu bytes, smaller than the 52-byte header", n);
    if (memcmp(d, ".seq", 4) != 0)
        FAIL("magic is '%c%c%c%c', expected '.seq'", d[0], d[1], d[2], d[3]);
    version = rd32s(d + 4);
    if (version != 4) FAIL("version is %d, the engine requires 4", version);
    sndOff = rd32s(d + 0x08);
    sndCount = rd32s(d + 0x0c);
    sndSize = rd32s(d + 0x10);
    sfdOff = rd32s(d + 0x14);
    sfdCount = rd32s(d + 0x18);
    sfdSize = rd32s(d + 0x1c);
    animOff = rd32s(d + 0x20);
    animCount = rd32s(d + 0x24);
    animSize = rd32s(d + 0x28);
    pcOff = rd32s(d + 0x2c);
    pcCount = rd32s(d + 0x30);
    if (sndCount < 0 || sfdCount < 0 || animCount < 0 || pcCount < 0)
        FAIL("a table count is negative");
    /* Every table lies between the header and the end; the walks below rely on
     * it before they turn an offset into a pointer. */
    if (sndOff < 52 || sfdOff < 52 || pcOff < 52 || animOff < 52 ||
        (size_t)sndOff > n || (size_t)sfdOff > n || (size_t)pcOff > n ||
        (size_t)animOff > n)
        FAIL("a table offset (%d, %d, %d, %d) is outside the %lu-byte file",
             sndOff, sfdOff, pcOff, animOff, (unsigned long)n);

    p = (size_t)sndOff;
    for (i = 0; i < sndCount; i++) {
        size_t span = cstr_span(d, p, n);
        if (span == 0) FAIL("sound name %d is not NUL-terminated", i);
        if (p + span + 3 > n) FAIL("sound record %d runs past EOF", i);
        p += span + 3;
    }
    if (p != (size_t)sfdOff)
        FAIL("sound table ends at %lu but sfdOff is %d", (unsigned long)p, sfdOff);

    for (i = 0; i < sfdCount; i++) {
        size_t span = cstr_span(d, p, n);
        if (span == 0) FAIL("sfd name %d is not NUL-terminated", i);
        if (p + span > n) FAIL("sfd record %d runs past EOF", i);
        p += span;
    }
    if (p != (size_t)pcOff)
        FAIL("sfd table ends at %lu but precacheOff is %d", (unsigned long)p, pcOff);

    if ((int64_t)pcOff + (int64_t)pcCount * 24 != (int64_t)animOff)
        FAIL("precacheOff(%d) + %d*24 != animOff(%d)", pcOff, pcCount, animOff);
    if ((int64_t)pcOff + (int64_t)pcCount * 24 > (int64_t)n)
        FAIL("precache table runs past EOF");

    for (i = 0; i < pcCount; i++) {
        size_t rec = (size_t)pcOff + (size_t)24 * (size_t)i;
        int32_t sfdIndex = rd32s(d + rec + 0);
        int32_t frameIndex = rd32s(d + rec + 4);
        int32_t soundId = rd32s(d + rec + 8);
        int32_t next = rd32s(d + rec + 12);
        if (sfdIndex < -1 || sfdIndex >= sfdCount)
            FAIL("precache %d sfdIndex %d is outside -1..%d", i, sfdIndex, sfdCount - 1);
        if (frameIndex < 0) FAIL("precache %d frameIndex %d is negative", i, frameIndex);
        if (soundId < -1 || soundId >= sndCount)
            FAIL("precache %d soundId %d is outside -1..%d", i, soundId, sndCount - 1);
        if (next < -1 || next >= pcCount)
            FAIL("precache %d next %d is outside -1..%d", i, next, pcCount - 1);
    }

    /* The frame records must be partitioned by the animation chains: every frame
     * is reachable from exactly one animation start. `visited` is that proof —
     * a frame reached twice fails the walk, and any frame left clear after all
     * chains is an orphan. Verified against retail ANIMS.SEQ: 999 chains cover
     * all 3,922 frame records exactly once, with no orphans and no sharing. */
    visited = (uint8_t *)calloc((size_t)(pcCount > 0 ? pcCount : 1),
                                sizeof(uint8_t));
    if (visited == NULL)
        FAIL("out of memory for the %d-record visited set", pcCount);

    p = (size_t)animOff;
    for (i = 0; i < animCount; i++) {
        size_t span = cstr_span(d, p, n);
        int32_t start;
        long chainLen = 0;
        int32_t cur;
        if (span == 0) SFAIL("anim name %d is not NUL-terminated", i);
        if (p + span + 4 > n) SFAIL("anim record %d runs past EOF", i);
        start = rd32s(d + p + span);
        p += span + 4;
        if (start < 0 || start >= pcCount)
            SFAIL("anim %d startPrecacheIndex %d is outside 0..%d",
                  i, start, pcCount - 1);
        /* Classify the way the engine does, not by structural shape. The frame
         * driver (animation.md:285, `if (next < 1) break;`) treats both -1 and 0
         * as termination, so a chain is a one-shot when its walk stops on a
         * `next < 1` and a loop only when it returns to its own start (which is
         * then >= 1). Structural self-start is the wrong test: frame 0 self-links
         * and is a one-shot at runtime, which is why the runtime census is
         * 206 loops / 793 one-shots while the structural census is 207/792.
         * Marking every frame touched also subsumes the old runaway bound: a tail
         * that merges into a foreign ring revisits a frame and fails here. */
        for (cur = start;;) {
            int32_t next;
            if (cur < 0 || cur >= pcCount)
                SFAIL("anim %d walked to precache index %d, outside the table",
                      i, cur);
            if (visited[cur])
                SFAIL("frame %d is reached by anim %d and by an earlier chain: "
                      "the %d chains do not partition the %d frame records",
                      cur, i, animCount, pcCount);
            visited[cur] = 1;
            visitedFrames++;
            chainLen++;
            next = rd32s(d + (size_t)pcOff + (size_t)24 * (size_t)cur + 12);
            if (next < 1) { one_shots++; break; }
            if (next == start) { loops++; break; }
            cur = next;
        }
        if (chainLen > longestWalk) longestWalk = chainLen;
    }
    if (p != n)
        SFAIL("anim table ends at %lu but the file is %lu bytes",
              (unsigned long)p, (unsigned long)n);
    if ((int64_t)animOff + (int64_t)animSize != (int64_t)n)
        SFAIL("animOff(%d) + animSize(%d) != filesize %lu (header size field is "
              "documented as unreliable)", animOff, animSize, (unsigned long)n);

    for (i = 0; i < pcCount; i++) {
        if (!visited[i])
            SFAIL("frame %d is reached by none of the %d animations (%ld of %d "
                  "frames covered): the chains do not partition the table",
                  i, animCount, visitedFrames, pcCount);
    }

    free(visited);
    OKF("v%d, %d sounds, %d sfd sheets, %d frame records, %d animations "
        "(%ld one-shot, %ld looping), partition %ld/%d frames visited exactly "
        "once, longest chain %ld, name pools %d/%d/%d",
        version, sndCount, sfdCount, pcCount, animCount, one_shots, loops,
        visitedFrames, pcCount, longestWalk, sndSize, sfdSize, animSize);

seq_failed:
    free(visited);
    return -1;
}

/* --- .RPC — compiled pcode object (formats/rcc-pcode.md) ------------------ */

/* Info-table grammar recovered from PC_LoadObject (tnp.exe 0x4546c0) and
 * verified to land exactly on EOF for both shipped objects:
 *   int32 nServices;  nServices x { cstr name; int32 addr; int16 field }
 *   int32 nRoutines;  nRoutines x { cstr name; int32 addr; int16 field }
 *   int32 nPrims;     nPrims     x { cstr name; int16 field; int8  b }
 *   int32 nNats;      nNats      x { cstr name; int8  type }
 *   int32 entsize; int32 nGlobals; int32 nStrings;
 *   nStrings x int32 string-heap offset
 */
int rpc_validate(const uint8_t *d, size_t n, fmt_result_t *r)
{
    int32_t major, minor, infoOff;
    int32_t nSvc, nRou, nPri, nNat, entsize, nGlob, nStr;
    size_t p;
    int32_t i;

    if (n < 20) FAIL("file is %zu bytes, too small for an RCC-OBJ header", n);
    if (memcmp(d, "RCC-OBJ\0", 8) != 0) FAIL("magic is not \"RCC-OBJ\\0\"");
    major = rd32s(d + 8);
    minor = rd32s(d + 12);
    infoOff = rd32s(d + 16);
    if (major != 2)
        FAIL("major version is %d; the engine rejects anything but 2", major);
    if (infoOff < 0 || (size_t)infoOff >= n)
        FAIL("info table offset %d is outside the %lu-byte file",
             infoOff, (unsigned long)n);

    p = (size_t)infoOff;
#define RPC_COUNT(dst, label)                                     \
    do {                                                          \
        if (p + 4 > n) FAIL("%s count runs past EOF", label);     \
        dst = rd32s(d + p);                                       \
        p += 4;                                                   \
        if (dst < 0) FAIL("%s count is negative (%d)", label, dst); \
    } while (0)

    RPC_COUNT(nSvc, "Services");
    for (i = 0; i < nSvc; i++) {
        size_t span = cstr_span(d, p, n);
        if (span == 0) FAIL("service %d name is not NUL-terminated", i);
        if (p + span + 6 > n) FAIL("service %d record runs past EOF", i);
        p += span + 6;
    }
    RPC_COUNT(nRou, "Routines");
    for (i = 0; i < nRou; i++) {
        size_t span = cstr_span(d, p, n);
        if (span == 0) FAIL("routine %d name is not NUL-terminated", i);
        if (p + span + 6 > n) FAIL("routine %d record runs past EOF", i);
        p += span + 6;
    }
    RPC_COUNT(nPri, "Prims");
    for (i = 0; i < nPri; i++) {
        size_t span = cstr_span(d, p, n);
        if (span == 0) FAIL("prim %d name is not NUL-terminated", i);
        if (p + span + 3 > n) FAIL("prim %d record runs past EOF", i);
        p += span + 3;
    }
    RPC_COUNT(nNat, "Nats");
    for (i = 0; i < nNat; i++) {
        size_t span = cstr_span(d, p, n);
        if (span == 0) FAIL("nat %d name is not NUL-terminated", i);
        if (p + span + 1 > n) FAIL("nat %d record runs past EOF", i);
        p += span + 1;
    }
#undef RPC_COUNT

    if (p + 12 > n) FAIL("entsize/nGlobals/nStrings run past EOF");
    entsize = rd32s(d + p);
    nGlob = rd32s(d + p + 4);
    nStr = rd32s(d + p + 8);
    p += 12;
    if (nGlob < 0 || nStr < 0) FAIL("nGlobals/nStrings are negative");
    if ((int64_t)nStr * 4 > (int64_t)n - (int64_t)p)
        FAIL("%d string offsets do not fit in the remaining %lu bytes",
             nStr, (unsigned long)(n - p));
    for (i = 0; i < nStr; i++) {
        int32_t so = rd32s(d + p + (size_t)4 * i);
        if (so < 0 || (size_t)so >= n)
            FAIL("string %d heap offset %d is outside the file", i, so);
    }
    p += (size_t)4 * (size_t)nStr;

    if (p != n)
        FAIL("info table ends at %lu but the file is %lu bytes (delta %ld)",
             (unsigned long)p, (unsigned long)n, (long)(p - n));

    OKF("v%d.%d, %d services, %d routines, %d prims, %d nats, %d globals, "
        "%d strings, entsize %d, infoTable @%d",
        major, minor, nSvc, nRou, nPri, nNat, nGlob, nStr, entsize, infoOff);
}

/* --- dispatch ------------------------------------------------------------- */

int format_has_validator(const char *ext)
{
    return ext_is(ext, "TEX") || ext_is(ext, "SFD") || ext_is(ext, "VBM") ||
           ext_is(ext, "SEQ") || ext_is(ext, "RPC");
}

int format_validate_ext(const char *ext, const uint8_t *d, size_t n,
                        fmt_result_t *r)
{
    r->ok = 0;
    r->msg[0] = '\0';
    if (ext_is(ext, "TEX")) return tex_validate(d, n, r);
    if (ext_is(ext, "SFD")) return sfd_validate(d, n, r);
    if (ext_is(ext, "VBM")) return vbm_validate(d, n, r);
    if (ext_is(ext, "SEQ")) return seq_validate(d, n, r);
    if (ext_is(ext, "RPC")) return rpc_validate(d, n, r);
    snprintf(r->msg, sizeof(r->msg), "no validator for extension '%s'", ext);
    return -2;
}
