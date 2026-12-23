/*
 * sfd_pixels.c — pixel-level evidence for the `.SFD` compression question.
 *
 * research/notes/verification/phase3-sprite-seq-audit.md item 1 claimed
 * `Sprite1r` "renders garbage — no RLE handling". This decides it from real
 * bytes rather than from the source: it loads a sheet through the engine's own
 * path (Resource_Init -> Resource_LoadFile -> Sprite_LoadSFD) and reports what
 * the pixels actually are.
 *
 *   ./sfd_pixels /path/TNP.VPK --verify
 *   ./sfd_pixels /path/TNP.VPK 'SPRITES\SPRITE1R.SFD' 0 [--png out.png]
 *                                                       [--ref extracted.sfd]
 *
 * What each number settles:
 *   `compresstype` — which layer compresses the sheet: 1 = the archive's
 *     sentinel RLE, 0 = stored. The container itself has no magic, no version
 *     and no flags field at all (sfd.md §1), so there is nowhere for a
 *     per-sheet compression flag to live.
 *   `container size` — for a compressed entry the bytes Resource_LoadFile
 *     returns must equal 4 + 4*count + sum(8 + w*h) EXACTLY. If a second,
 *     per-sheet RLE existed, the decompressed blob would be larger than the
 *     frames it decodes to and the loader's tiling rule (off[i+1] ==
 *     off[i] + 8 + w*h, last frame ends at EOF) would reject the sheet.
 *   `distinct indices` / histogram shape — a real 8-bit indexed sprite uses a
 *     small set of palette indices over a dominant transparent background; a
 *     mis-decoded stream is near-uniform over 0..255 with no cropped silhouette.
 *   `--ref` — byte equality with an independent copy of the same sheet proves
 *     the sprite loader is handed the same bytes another decoder gives. Two
 *     independent references exist: `vpktool extract` output, and the demo ISO
 *     (research/artifacts/TNP_DEMO_I.ISO, extracted to
 *     /tmp/kilo/tnp_demo_iso/data32/tnp/sprites/) which ships `.SFD` files
 *     LOOSE and never compressed — the strongest ground truth available.
 *   `--coherence` — decode every `.SFD` in the pack and compare the archive-
 *     compressed bucket against the stored bucket.
 *   `--verify` — asserts the two cases the audit cited on shipped data.
 *
 * PNG output is an indexed (colour type 3) PNG whose PLTE is the shipped
 * VAMPIRE.PAL, so frames appear in the game's own palette. Deflate uses stored
 * blocks only: no zlib dependency, byte-reproducible output.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sprite.h"
#include "../../../resource/resource.h"
#include "../../../../asset/vpk.h"
#include "../../../../pal/pal.h"

#define PAL_BYTES 768 /* VAMPIRE.PAL: 256 * RGB */

/* ================================================================== */
/* Indexed PNG writer (stored-deflate zlib stream, no external deps)   */
/* ================================================================== */

static uint32_t g_crc[256];
static int g_crc_ready;

static void crc_init(void)
{
    uint32_t i, j;
    for (i = 0; i < 256; i++) {
        uint32_t c = i;
        for (j = 0; j < 8; j++)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        g_crc[i] = c;
    }
    g_crc_ready = 1;
}

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    if (!g_crc_ready) crc_init();
    for (i = 0; i < n; i++)
        c = g_crc[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static uint32_t adler32_of(const uint8_t *p, size_t n)
{
    uint32_t s1 = 1, s2 = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        s1 = (s1 + p[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void wr(pal_file f, const uint8_t *p, size_t n)
{
    if (n) (void)PAL_FS_Write(f, p, n);
}

/* One PNG chunk: length, type, payload, CRC over type+payload. */
static void wr_chunk(pal_file f, const char *type, const uint8_t *data,
                     size_t n)
{
    uint8_t hdr[8];
    uint8_t cbe[4];
    uint8_t *buf = (uint8_t *)malloc(n + 4);

    if (!buf) return;
    be32(hdr, (uint32_t)n);
    memcpy(hdr + 4, type, 4);
    memcpy(buf, type, 4);
    if (n) memcpy(buf + 4, data, n);
    be32(cbe, crc32_of(buf, n + 4));
    wr(f, hdr, 4);
    wr(f, hdr + 4, 4);
    wr(f, data, n);
    wr(f, cbe, 4);
    free(buf);
}

/* zlib stream of stored (uncompressed) deflate blocks over `raw`. */
static uint8_t *zlib_stored(const uint8_t *raw, size_t n, size_t *outSize)
{
    size_t blocks = (n + 65534u) / 65535u;
    size_t total = 2 + blocks * 5 + n + 4;
    uint8_t *z = (uint8_t *)malloc(total);
    size_t o = 0, pos = 0;

    if (!z) return NULL;
    z[o++] = 0x78; /* CMF: deflate, 32K window */
    z[o++] = 0x01; /* FLG: no preset dictionary, FCHECK valid */
    for (;;) {
        size_t remain = n - pos;
        size_t len = remain > 65535u ? 65535u : remain;
        int last = (len == remain);
        z[o++] = (uint8_t)(last ? 1 : 0);       /* BFINAL, BTYPE=00 (stored) */
        z[o++] = (uint8_t)(len & 0xFF);
        z[o++] = (uint8_t)((len >> 8) & 0xFF);
        z[o++] = (uint8_t)(~len & 0xFF);
        z[o++] = (uint8_t)((~len >> 8) & 0xFF);
        memcpy(z + o, raw + pos, len);
        o += len;
        pos += len;
        if (last) break;
    }
    be32(z + o, adler32_of(raw, n));
    o += 4;
    *outSize = o;
    return z;
}

static int write_png(const char *path, int w, int h, const uint8_t *indices,
                     const uint8_t *pal)
{
    pal_file f = PAL_FILE_NONE;
    size_t rowBytes = (size_t)w + 1;
    size_t rawSize = (size_t)h * rowBytes;
    uint8_t *raw = (uint8_t *)malloc(rawSize);
    uint8_t *z = NULL;
    size_t zSize = 0;
    uint8_t ihdr[13];
    uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    uint8_t trns[1] = { 0 }; /* index 0 fully transparent */
    size_t y;
    int rc = 1;

    if (!raw) return 1;
    for (y = 0; y < (size_t)h; y++) {
        raw[y * rowBytes] = 0; /* filter: None */
        memcpy(raw + y * rowBytes + 1, indices + y * (size_t)w, (size_t)w);
    }
    z = zlib_stored(raw, rawSize, &zSize);
    free(raw);
    if (!z) return 1;

    if (PAL_FS_OpenMode(path, &f, NULL, PAL_FS_WRITE) == PAL_OK &&
        f != PAL_FILE_NONE) {
        wr(f, sig, 8);
        memset(ihdr, 0, sizeof(ihdr));
        be32(ihdr, (uint32_t)w);
        be32(ihdr + 4, (uint32_t)h);
        ihdr[8] = 8; /* bit depth    */
        ihdr[9] = 3; /* colour type: indexed */
        wr_chunk(f, "IHDR", ihdr, sizeof(ihdr));
        wr_chunk(f, "PLTE", pal, PAL_BYTES);
        wr_chunk(f, "tRNS", trns, 1);
        wr_chunk(f, "IDAT", z, zSize);
        wr_chunk(f, "IEND", NULL, 0);
        PAL_FS_Close(f);
        rc = 0;
    }
    free(z);
    return rc;
}

/* ================================================================== */
/* Pixel statistics                                                    */
/* ================================================================== */

static const char DENSITY[] = " .:-=+*#%@";

static int lum_of(const uint8_t *pal, int idx)
{
    const uint8_t *p = pal + (size_t)idx * 3;
    return (p[0] * 77 + p[1] * 151 + p[2] * 28) >> 8;
}

static void ascii_preview(const SpriteFrame *f, const uint8_t *pal, int cols)
{
    int w = f->width, h = f->height;
    int bw, bh, oy, ox;

    if (cols > w) cols = w;
    if (cols < 1) cols = 1;
    bw = (w + cols - 1) / cols;
    bh = bw * 2; /* terminal cells are roughly 1:2 */
    if (bh < 1) bh = 1;

    printf("  ASCII preview (density = palette luminance, ' ' = index 0):\n");
    for (oy = 0; oy < h; oy += bh) {
        char line[128];
        int n = 0;
        for (ox = 0; ox < w && n < (int)sizeof(line) - 2; ox += bw) {
            int sum = 0, cnt = 0, y, x, v;
            for (y = oy; y < oy + bh && y < h; y++)
                for (x = ox; x < ox + bw && x < w; x++) {
                    uint8_t idx = f->pixels[(size_t)y * (size_t)w + (size_t)x];
                    if (idx == SPRITE_TRANS_INDEX) continue;
                    sum += lum_of(pal, idx);
                    cnt++;
                }
            if (!cnt) {
                line[n++] = ' ';
            } else {
                v = (sum / cnt) * 9 / 255;
                if (v < 0) v = 0;
                if (v > 9) v = 9;
                line[n++] = DENSITY[v];
            }
        }
        line[n] = '\0';
        printf("  |%s|\n", line);
    }
}

/* Top-N indices by count, printed as "idx:count(pct)". */
static void print_top(const SpriteFrame *f, int n)
{
    size_t hist[256];
    size_t total = (size_t)f->width * (size_t)f->height;
    int pass;

    memset(hist, 0, sizeof(hist));
    {
        size_t i;
        for (i = 0; i < total; i++) hist[f->pixels[i]]++;
    }
    printf("    top indices        ");
    for (pass = 0; pass < n; pass++) {
        size_t best = 0;
        int bestI = -1, k;
        for (k = 0; k < 256; k++)
            if (hist[k] > best) { best = hist[k]; bestI = k; }
        if (bestI < 0) break;
        printf("%d:%zu(%.1f%%) ", bestI, best,
               total ? 100.0 * (double)best / (double)total : 0.0);
        hist[bestI] = 0;
    }
    printf("\n");
}

/* Fraction (0..100) of pixels that equal their left or above neighbour.
 * This is the decisive structure test: a mis-decoded / still-compressed byte
 * stream matches a neighbour ~2/256 = 0.8% of the time (two independent draws
 * agreeing), real 8-bit sprite art is dominated by flat runs and typically
 * scores 30..80%. */
static double neighbour_match(const SpriteFrame *f)
{
    size_t hits = 0, pairs = 0;
    int x, y;
    for (y = 0; y < f->height; y++)
        for (x = 0; x < f->width; x++) {
            uint8_t v = f->pixels[(size_t)y * (size_t)f->width + (size_t)x];
            if (x + 1 < f->width) {
                pairs++;
                if (f->pixels[(size_t)y * (size_t)f->width + (size_t)x + 1] == v)
                    hits++;
            }
            if (y + 1 < f->height) {
                pairs++;
                if (f->pixels[(size_t)(y + 1) * (size_t)f->width + (size_t)x] == v)
                    hits++;
            }
        }
    return pairs ? 100.0 * (double)hits / (double)pairs : 0.0;
}

/* log2 by repeated doubling — no libm beyond what the loader already avoids. */
static double log2_of(double p)
{
    double bits = 0.0, v;
    if (p <= 0.0) return 0.0;
    for (v = p; v < 1.0; v *= 2.0) bits -= 1.0;
    for (v = p; v > 2.0; v *= 0.5) bits += 1.0;
    return bits;
}

/* The three numbers that separate a decoded image from a mis-decoded stream. */
typedef struct {
    double nbr;       /* neighbour-match %, uniform noise ~0.8    */
    double entropy;   /* bits/px, uniform noise ~8.0              */
    int    distinct;  /* distinct palette indices, noise ~250     */
    size_t total;     /* w*h                                      */
    size_t opaque;    /* non-transparent pixels                   */
} Metrics;

static void frame_metrics(const SpriteFrame *f, Metrics *m)
{
    size_t hist[256];
    size_t total = (size_t)f->width * (size_t)f->height;
    size_t i;

    memset(hist, 0, sizeof(hist));
    for (i = 0; i < total; i++) hist[f->pixels[i]]++;

    m->distinct = 0;
    m->entropy = 0.0;
    for (i = 0; i < 256; i++) {
        if (!hist[i]) continue;
        m->distinct++;
        m->entropy += -((double)hist[i] / (double)total) * log2_of(
            (double)hist[i] / (double)total);
    }
    m->total = total;
    m->opaque = total - hist[SPRITE_TRANS_INDEX];
    m->nbr = neighbour_match(f);
}

/*
 * The positive test for a mis-decoded stream. All four must hold, because each
 * alone has a legitimate counterexample in the shipped data:
 *   total >= 64      a 1x1 placeholder or a 5x5 HUD dot has no neighbours and
 *                    cannot show spatial structure (DEFAULT.SFD, SAMAPDOT.SFD)
 *   distinct > 200   a 10-frame digit font uses a handful of indices
 *   nbr < 3.0        real art is dominated by flat runs (measured mean ~50%)
 *   entropy > 7.0    the maximum is 8.00; the shipped sheets average 2.3-3.4
 * A frame that trips all four is noise, not art.
 */
static int looks_like_noise(const Metrics *m)
{
    return m->total >= 64 && m->distinct > 200 &&
           m->nbr < 3.0 && m->entropy > 7.0;
}

/* Returns 1 when the frame looks like a real indexed sprite rather than a
 * mis-decoded byte stream. */
static int frame_stats(const Sprite *s, int index, const uint8_t *pal,
                       int showPreview)
{
    SpriteFrame f;
    size_t hist[256];
    size_t total, zeros = 0, opaque;
    size_t i;
    int distinct = 0, minv = 256, maxv = -1, top1 = 0, top5 = 0, pass;
    int haveBBox = 0, x, y;
    int minX = 0, maxX = 0, minY = 0, maxY = 0;
    double shannon = 0.0, nbr;
    Metrics m;

    if (!Sprite_GetFrame(s, index, &f)) {
        printf("  frame %d: NOT AVAILABLE\n", index);
        return 0;
    }
    total = (size_t)f.width * (size_t)f.height;
    if (total == 0 || (size_t)f.pixelBytes != total) {
        printf("  frame %d: pixelBytes %u != w*h %zu — INCONSISTENT\n",
               index, (unsigned)f.pixelBytes, total);
        return 0;
    }

    memset(hist, 0, sizeof(hist));
    for (i = 0; i < total; i++) hist[f.pixels[i]]++;
    for (i = 0; i < 256; i++) {
        if (!hist[i]) continue;
        distinct++;
        if ((int)i < minv) minv = (int)i;
        if ((int)i > maxv) maxv = (int)i;
    }
    zeros = hist[SPRITE_TRANS_INDEX];
    opaque = total - zeros;
    frame_metrics(&f, &m);
    nbr = m.nbr;
    shannon = m.entropy;

    for (pass = 0; pass < 5; pass++) {
        size_t best = 0;
        int bestI = -1, k;
        for (k = 0; k < 256; k++)
            if (hist[k] > best) { best = hist[k]; bestI = k; }
        if (bestI < 0) break;
        if (pass == 0) top1 = (int)best;
        top5 += (int)best;
        hist[bestI] = 0;
    }

    for (y = 0; y < f.height; y++)
        for (x = 0; x < f.width; x++)
            if (f.pixels[(size_t)y * (size_t)f.width + (size_t)x] !=
                SPRITE_TRANS_INDEX) {
                if (!haveBBox) {
                    minX = maxX = x;
                    minY = maxY = y;
                    haveBBox = 1;
                } else {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }

    printf("  frame %d: %dx%d origin(%d,%d) pixelBytes=%u\n",
           index, f.width, f.height, f.originX, f.originY,
           (unsigned)f.pixelBytes);
    printf("    distinct indices   %d (values %d..%d; all are valid 0..255 "
           "palette indices)\n", distinct, minv, maxv);
    printf("    transparent idx0   %zu / %zu = %.1f%%   opaque %zu px\n",
           zeros, total, 100.0 * (double)zeros / (double)total, opaque);
    printf("    entropy            %.2f bits/px (a uniform/noise stream would "
           "be ~8.00)\n", shannon);
    printf("    neighbour match    %.1f%% of pixels equal their left or above "
           "neighbour (uniform noise ~0.8%%)\n", nbr);
    printf("    dominant index     %.1f%% of pixels; top-5 cover %.1f%%\n",
           total ? 100.0 * (double)top1 / (double)total : 0.0,
           total ? 100.0 * (double)top5 / (double)total : 0.0);
    if (haveBBox)
        printf("    opaque bbox        (%d,%d)..(%d,%d) of %dx%d\n",
               minX, minY, maxX, maxY, f.width, f.height);
    else
        printf("    opaque bbox        fully transparent\n");
    print_top(&f, 6);

    if (showPreview) ascii_preview(&f, pal, 64);

    /* Coherence = the frame does not carry the noise signature. None of these
     * numbers is a guess about the codec: they are what a decoded image has and
     * a mis-decoded stream does not. */
    return !looks_like_noise(&m);
}

/* ================================================================== */
/* VPK index access (compresstype evidence + full sweep)               */
/* ================================================================== */

typedef struct {
    uint8_t       *dir;   /* [header][index], malloc'd */
    size_t         dirSize;
    vpk_archive_t  arch;
} Index;

static int index_open(const char *vpkPath, Index *ix)
{
    void *image = NULL;
    size_t imageSize = 0;
    vpk_header_t hdr;

    memset(ix, 0, sizeof(*ix));
    if (PAL_FS_LoadFile(vpkPath, &image, &imageSize) != PAL_OK || !image)
        return 0;
    if (vpk_parse_header((const uint8_t *)image, imageSize, &hdr) != VPK_OK) {
        PAL_FS_FreeFile(image);
        return 0;
    }
    ix->dirSize = VPK_HEADER_SIZE + (size_t)hdr.packDirLen;
    ix->dir = (uint8_t *)malloc(ix->dirSize);
    if (!ix->dir) {
        PAL_FS_FreeFile(image);
        return 0;
    }
    memcpy(ix->dir, image, VPK_HEADER_SIZE);
    memcpy(ix->dir + VPK_HEADER_SIZE,
           (const uint8_t *)image + hdr.packDirPos, hdr.packDirLen);
    PAL_FS_FreeFile(image);
    if (vpk_parse_index(ix->dir, ix->dirSize, &ix->arch) != VPK_OK) {
        free(ix->dir);
        memset(ix, 0, sizeof(*ix));
        return 0;
    }
    return 1;
}

static void index_close(Index *ix)
{
    free(ix->dir);
    memset(ix, 0, sizeof(*ix));
}

static int index_entry(const Index *ix, const char *name, vpk_entry_t *out)
{
    return vpk_archive_find(&ix->arch, name, out) == VPK_OK;
}

static int ends_with_sfd(const char *name)
{
    size_t n = strlen(name);
    return n >= 4 && strcmp(name + n - 4, ".SFD") == 0;
}

/* ================================================================== */
/* Whole-pack coherence sweep                                          */
/* ================================================================== */

/*
 * The decisive aggregate: decode EVERY `.SFD` in the pack through the engine's
 * own path and compare the sheets the archive compressed (compresstype 1) with
 * the sheets it stored raw (compresstype 0). If a second, per-sheet compression
 * existed, the compressed bucket would decode to noise while the stored bucket
 * decoded to art. Two distributions that agree is the proof that the archive
 * layer is the only layer.
 */
typedef struct {
    int    sheets;
    int    frames;
    int    sizeMismatch;  /* sheets whose Resource size != container size */
    int    tiny;          /* frames too small for the neighbour test      */
    int    empty;         /* fully transparent frames (placeholders)       */
    int    measured;      /* frames the noise test applies to              */
    int    noise;         /* frames tripping all four noise tests          */
    double nbrSum, nbrMin, entSum, entMax;
    int    distinctMax;
    struct {
        char   name[64];
        int    frame;
        double nbr, ent;
        int    distinct;
        size_t total;
    } worst[5];
    int worstN;
} Bucket;

static void bucket_note(Bucket *b, const char *name, int frame,
                        const Metrics *m)
{
    int i, j;
    if (b->worstN < 5 || m->nbr < b->worst[b->worstN - 1].nbr) {
        i = b->worstN < 5 ? b->worstN : 4;
        for (j = i; j > 0 && b->worst[j - 1].nbr > m->nbr; j--)
            b->worst[j] = b->worst[j - 1];
        strncpy(b->worst[j].name, name, sizeof(b->worst[j].name) - 1);
        b->worst[j].name[sizeof(b->worst[j].name) - 1] = '\0';
        b->worst[j].frame = frame;
        b->worst[j].nbr = m->nbr;
        b->worst[j].ent = m->entropy;
        b->worst[j].distinct = m->distinct;
        b->worst[j].total = m->total;
        if (b->worstN < 5) b->worstN++;
    }
}

static void bucket_add(Bucket *b, const char *name, int frame, const Metrics *m)
{
    b->frames++;
    if (m->total < 64) { b->tiny++; return; }
    if (m->opaque == 0) { b->empty++; return; }
    if (b->measured == 0) {
        b->nbrMin = m->nbr;
        b->entMax = m->entropy;
    }
    b->measured++;
    b->nbrSum += m->nbr;
    b->entSum += m->entropy;
    if (m->nbr < b->nbrMin) b->nbrMin = m->nbr;
    if (m->entropy > b->entMax) b->entMax = m->entropy;
    if (m->distinct > b->distinctMax) b->distinctMax = m->distinct;
    if (looks_like_noise(m)) b->noise++;
    else bucket_note(b, name, frame, m);
}

static void bucket_report(const char *label, const Bucket *b)
{
    printf("  %-26s sheets %4d  frames %5d\n", label, b->sheets, b->frames);
    printf("    excluded from the noise test: %d too small (<64 px), "
           "%d fully transparent\n", b->tiny, b->empty);
    if (!b->measured) { printf("    (nothing measurable)\n"); return; }
    printf("    over the %d measurable frames:\n", b->measured);
    printf("      neighbour-match  mean %.1f%%   worst %.1f%%   "
           "(uniform noise ~0.8%%)\n",
           b->nbrSum / b->measured, b->nbrMin);
    printf("      entropy          mean %.2f bits/px  worst %.2f   "
           "(uniform noise ~8.00)\n",
           b->entSum / b->measured, b->entMax);
    printf("      max distinct indices %d   (uniform noise ~250)\n",
           b->distinctMax);
    printf("      frames with the full noise signature: %d\n", b->noise);
    printf("      lowest-structure frames (disclosure, all still art):\n");
    {
        int i;
        for (i = 0; i < b->worstN; i++)
            printf("        %-44s f%-3d %6zu px  nbr %5.1f%%  ent %.2f  "
                   "distinct %d\n",
                   b->worst[i].name, b->worst[i].frame, b->worst[i].total,
                   b->worst[i].nbr, b->worst[i].ent, b->worst[i].distinct);
    }
}

static int coherence_sweep(const Index *ix)
{
    Bucket stored, compressed;
    uint32_t i;
    int parseFailures = 0;

    memset(&stored, 0, sizeof(stored));
    memset(&compressed, 0, sizeof(compressed));

    for (i = 0; i < ix->arch.count; i++) {
        vpk_entry_t e;
        Sprite *s;
        void *raw = NULL;
        size_t rawSize = 0;
        size_t container;
        int k, n;
        Bucket *b;

        vpk_index_record_parse(vpk_archive_record(&ix->arch, i), &e);
        if (!ends_with_sfd(e.name)) continue;
        b = e.compresstype ? &compressed : &stored;

        if (Resource_LoadFile(e.name, &raw, &rawSize) != RESOURCE_OK || !raw) {
            printf("  LOAD FAIL %s\n", e.name);
            parseFailures++;
            continue;
        }
        s = Sprite_LoadSFD(e.name);
        if (!s) {
            printf("  PARSE FAIL %s: %s\n", e.name, Sprite_LastError());
            Resource_Free(raw);
            parseFailures++;
            continue;
        }
        n = Sprite_FrameCount(s);
        container = 4 + 4 * (size_t)n;
        for (k = 0; k < n; k++) {
            SpriteFrame f;
            Metrics m;
            Sprite_GetFrame(s, k, &f);
            container += 8 + (size_t)f.width * (size_t)f.height;
            frame_metrics(&f, &m);
            bucket_add(b, e.name, k, &m);
        }
        if (container != rawSize) b->sizeMismatch++;
        b->sheets++;
        Sprite_Free(s);
        Resource_Free(raw);
    }

    printf("\n--- every .SFD in the pack, decoded through Resource + "
           "Sprite_LoadSFD ---\n");
    bucket_report("stored (compresstype 0)", &stored);
    bucket_report("RLE (compresstype 1)", &compressed);
    printf("\n  container-size identity (Resource bytes == plain container): "
           "%s\n",
           (stored.sizeMismatch == 0 && compressed.sizeMismatch == 0)
               ? "HOLDS for every sheet" : "VIOLATED");
    printf("  frames with the full noise signature: stored %d, compressed %d\n",
           stored.noise, compressed.noise);
    printf("  parse failures: %d\n", parseFailures);
    printf("\n%s\n",
           (parseFailures == 0 && stored.sizeMismatch == 0 &&
            compressed.sizeMismatch == 0 && stored.noise == 0 &&
            compressed.noise == 0)
               ? "SWEEP PASSED — one compression layer, every sheet decodes "
                 "to a coherent image"
               : "SWEEP FAILED");
    return (parseFailures == 0 && stored.sizeMismatch == 0 &&
            compressed.sizeMismatch == 0 && stored.noise == 0 &&
            compressed.noise == 0) ? 0 : 1;
}

/* ================================================================== */
/* Modes                                                               */
/* ================================================================== */

static int report_sheet(const Index *ix, const char *name, int frame,
                        const uint8_t *pal, const char *pngPath,
                        const char *refPath)
{
    void *raw = NULL;
    size_t rawSize = 0;
    resource_result rr;
    Sprite *s;
    vpk_entry_t e;
    int i, count, coherent = 1;
    size_t container;

    printf("== %s (frame %d) ==\n", name, frame);
    if (index_entry(ix, name, &e))
        printf("  VPK index: compresstype=%d (%s), stored %d bytes\n",
               e.compresstype,
               e.compresstype ? "sentinel RLE by the archive" : "stored raw",
               e.filelen);
    else
        printf("  VPK index: entry not found\n");

    rr = Resource_LoadFile(name, &raw, &rawSize);
    if (rr != RESOURCE_OK || !raw) {
        printf("  Resource_LoadFile FAILED: %s\n", Resource_StatusText(rr));
        return 1;
    }
    printf("  Resource_LoadFile returned %zu bytes\n", rawSize);

    if (refPath) {
        void *ref = NULL;
        size_t refSize = 0;
        if (PAL_FS_LoadFile(refPath, &ref, &refSize) == PAL_OK && ref) {
            printf("  vs reference file %s (%zu bytes): %s\n",
                   refPath, refSize,
                   (refSize == rawSize && memcmp(ref, raw, refSize) == 0)
                       ? "BYTE-IDENTICAL" : "DIFFERS");
            PAL_FS_FreeFile(ref);
        } else {
            printf("  vs reference: could not read %s\n", refPath);
        }
    }

    s = Sprite_LoadSFD(name);
    if (!s) {
        printf("  Sprite_LoadSFD FAILED: %s\n", Sprite_LastError());
        Resource_Free(raw);
        return 1;
    }
    count = Sprite_FrameCount(s);
    printf("  Sprite_LoadSFD OK: %d frames, no error\n", count);

    container = 4 + 4 * (size_t)count;
    for (i = 0; i < count; i++) {
        SpriteFrame f;
        Sprite_GetFrame(s, i, &f);
        container += 8 + (size_t)f.width * (size_t)f.height;
    }
    printf("  container size from parsed frames = 4 + 4*%d + sum(8+w*h) = %zu\n",
           count, container);
    printf("  equals Resource_LoadFile size: %s -> %s\n",
           container == rawSize ? "YES, exactly" : "NO",
           container == rawSize
               ? "the archive produced the plain container, so there is no "
                 "second, per-sheet compression"
               : "MISMATCH — a second layer would be present");

    coherent = frame_stats(s, frame, pal, 1);
    for (i = 0; i < count; i++)
        if (i != frame) frame_stats(s, i, pal, 0);

    if (pngPath) {
        SpriteFrame f;
        if (Sprite_GetFrame(s, frame, &f)) {
            if (write_png(pngPath, f.width, f.height, f.pixels, pal) == 0)
                printf("  wrote PNG %s (%dx%d indexed, PLTE = VAMPIRE.PAL)\n",
                       pngPath, f.width, f.height);
            else
                printf("  FAILED to write PNG %s\n", pngPath);
        }
    }

    printf("  verdict: %s\n",
           coherent ? "coherent indexed image — decodes correctly"
                    : "NOT coherent — investigate the decode");

    Sprite_Free(s);
    Resource_Free(raw);
    return coherent ? 0 : 1;
}

static int verify(const Index *ix, const uint8_t *pal)
{
    /* The two cases phase3-sprite-seq-audit.md cited, with the values pinned in
     * research/notes/analysis/actor-defs.md §3.1/§3.2. */
    struct Case { const char *name; int frame, w, h, ox, oy; };
    static const struct Case cases[] = {
        { "SPRITES\\SPRITE1R.SFD", 0,  45,  53, 22, 29 }, /* p_toilet, ct=1 */
        { "SPRITES\\SPRITE2C.SFD", 2, 110, 166, 58, 82 }  /* b_gurney_pillow, ct=0 */
    };
    size_t c;
    int fails = 0;

    for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const struct Case *kase = &cases[c];
        Sprite *s = Sprite_LoadSFD(kase->name);
        SpriteFrame f;
        vpk_entry_t e;
        size_t hist[256], total, zeros;
        size_t i;
        int distinct = 0, j;

        printf("== verify %s frame %d ==\n", kase->name, kase->frame);
        if (index_entry(ix, kase->name, &e))
            printf("  VPK index: compresstype=%d (%s), stored %d bytes\n",
                   e.compresstype,
                   e.compresstype ? "sentinel RLE by the archive" : "stored raw",
                   e.filelen);
        if (!s) {
            printf("  FAIL load: %s\n", Sprite_LastError());
            fails++;
            continue;
        }
        if (!Sprite_GetFrame(s, kase->frame, &f)) {
            printf("  FAIL frame index\n");
            Sprite_Free(s);
            fails++;
            continue;
        }
        printf("  dims %dx%d origin(%d,%d) vs pinned %dx%d origin(%d,%d): %s\n",
               f.width, f.height, f.originX, f.originY,
               kase->w, kase->h, kase->ox, kase->oy,
               (f.width == kase->w && f.height == kase->h &&
                f.originX == kase->ox && f.originY == kase->oy)
                   ? "MATCH" : "MISMATCH");
        if (!(f.width == kase->w && f.height == kase->h &&
              f.originX == kase->ox && f.originY == kase->oy))
            fails++;

        total = (size_t)f.width * (size_t)f.height;
        memset(hist, 0, sizeof(hist));
        for (i = 0; i < total; i++) hist[f.pixels[i]]++;
        for (j = 0; j < 256; j++)
            if (hist[j]) distinct++;
        zeros = hist[SPRITE_TRANS_INDEX];

        /* The decisive container test: the bytes Resource_LoadFile hands the
         * sprite loader must be exactly the plain SFD container. */
        {
            void *raw = NULL;
            size_t rawSize = 0;
            int n = Sprite_FrameCount(s), k;
            size_t container = 4 + 4 * (size_t)n;
            for (k = 0; k < n; k++) {
                SpriteFrame ff;
                Sprite_GetFrame(s, k, &ff);
                container += 8 + (size_t)ff.width * (size_t)ff.height;
            }
            if (Resource_LoadFile(kase->name, &raw, &rawSize) == RESOURCE_OK &&
                raw) {
                printf("  Resource_LoadFile %zu bytes vs container 4+4*%d+sum(8+w*h)"
                       " = %zu: %s\n", rawSize, n, container,
                       rawSize == container
                           ? "EXACT — no second, per-sheet compression"
                           : "MISMATCH");
                if (rawSize != container) fails++;
                Resource_Free(raw);
            }
        }

        printf("  distinct indices %d, transparent %.1f%%, opaque %zu px\n",
               distinct, 100.0 * (double)zeros / (double)total, total - zeros);
        /* A mis-decoded stream is near-uniform: ~250+ distinct values with
         * index 0 appearing on only ~1/256 of the pixels. */
        if (distinct > 240 || zeros * 64 < total) {
            printf("  FAIL near-uniform byte values, no transparent background\n");
            fails++;
        }
        if (!frame_stats(s, kase->frame, pal, 1)) {
            printf("  FAIL frame not coherent\n");
            fails++;
        }
        Sprite_Free(s);
    }
    printf("\n%s\n", fails ? "VERIFY FAILED" : "VERIFY PASSED");
    return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
    const char *vpkPath;
    uint8_t pal[PAL_BYTES];
    void *palRaw = NULL;
    size_t palSize = 0;
    Index ix;
    int rc, i;

    if (argc < 2) {
        fprintf(stderr,
                "usage: %s /path/TNP.VPK --verify\n"
                "       %s /path/TNP.VPK 'SPRITES\\SHEET.SFD' FRAME"
                " [--png out.png] [--ref extracted.sfd]\n",
                argv[0], argv[0]);
        return 2;
    }
    vpkPath = argv[1];
    if (PAL_Init() != PAL_OK) { fprintf(stderr, "PAL_Init failed\n"); return 1; }
    if (Resource_Init(vpkPath) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init(%s) failed\n", vpkPath);
        return 1;
    }
    memset(pal, 0, sizeof(pal));
    if (Resource_LoadFile("VAMPIRE.PAL", &palRaw, &palSize) == RESOURCE_OK &&
        palRaw && palSize >= PAL_BYTES) {
        memcpy(pal, palRaw, PAL_BYTES);
        printf("palette: VAMPIRE.PAL (%zu bytes) through Resource\n\n", palSize);
    } else {
        printf("palette: VAMPIRE.PAL not found — grey ramp substituted\n\n");
        for (i = 0; i < 256; i++) {
            pal[i * 3 + 0] = (uint8_t)i;
            pal[i * 3 + 1] = (uint8_t)i;
            pal[i * 3 + 2] = (uint8_t)i;
        }
    }
    if (palRaw) Resource_Free(palRaw);

    if (!index_open(vpkPath, &ix)) {
        fprintf(stderr, "cannot read the index of %s\n", vpkPath);
        return 1;
    }
    if (argc >= 3 && strcmp(argv[2], "--verify") == 0) {
        rc = verify(&ix, pal);
    } else if (argc >= 3 && strcmp(argv[2], "--coherence") == 0) {
        rc = coherence_sweep(&ix);
    } else if (argc >= 4) {
        const char *pngPath = NULL, *refPath = NULL;
        for (i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--png") == 0 && i + 1 < argc)
                pngPath = argv[++i];
            else if (strcmp(argv[i], "--ref") == 0 && i + 1 < argc)
                refPath = argv[++i];
        }
        rc = report_sheet(&ix, argv[2], atoi(argv[3]), pal, pngPath, refPath);
    } else {
        fprintf(stderr,
                "usage: SHEET FRAME | --verify | --coherence\n");
        rc = 2;
    }
    index_close(&ix);
    return rc;
}
