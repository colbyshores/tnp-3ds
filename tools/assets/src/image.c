/* image.c — see image.h.
 * Provenance: original, from the public format descriptions. */
#include "image.h"

#include <stdlib.h>
#include <string.h>

#define DIM_MAX 8192

static int im_alloc(image_t *im, int w, int h, int indexed, tool_err err)
{
    size_t px;
    if (w <= 0 || h <= 0 || w > DIM_MAX || h > DIM_MAX)
        return tool_fail(err, "bad image size %dx%d", w, h);
    px = (size_t)w * (size_t)h;
    im->w = w;
    im->h = h;
    if (indexed) im->idx = (uint8_t *)calloc(px, 1);
    else im->rgba = (uint8_t *)calloc(px, 4);
    if (im->idx == NULL && im->rgba == NULL) return tool_fail(err, "out of memory");
    return 0;
}

void image_free(image_t *im)
{
    free(im->idx);
    free(im->rgba);
    memset(im, 0, sizeof *im);
}

static void px_rgba(image_t *im, int x, int y, int r, int g, int b, int a)
{
    uint8_t *p = im->rgba + 4 * ((size_t)y * (size_t)im->w + (size_t)x);
    p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b; p[3] = (uint8_t)a;
}

/* --- BMP ------------------------------------------------------------------ */

static int bmp_rle8(const uint8_t *d, size_t n, image_t *im, int flip, tool_err err)
{
    size_t p = 0;
    int    x = 0, y = 0;

    while (p + 2 <= n) {
        int c = d[p], v = d[p + 1], i;
        p += 2;
        if (c == 0 && v == 0) { x = 0; y++; continue; }
        if (c == 0 && v == 1) return 0;
        if (c == 0 && v == 2) {
            if (p + 2 > n) break;
            x += d[p]; y += d[p + 1]; p += 2;
            continue;
        }
        if (c == 0) {                             /* literal run, word padded */
            if ((size_t)v > n - p) break;
            for (i = 0; i < v; i++, x++) {
                if (x >= im->w || y >= im->h) return tool_fail(err, "BMP: RLE data leaves the image");
                im->idx[(size_t)(flip ? im->h - 1 - y : y) * (size_t)im->w + (size_t)x] = d[p + (size_t)i];
            }
            p += (size_t)v + (size_t)(v & 1);
            continue;
        }
        for (i = 0; i < c; i++, x++) {
            if (x >= im->w || y >= im->h) return tool_fail(err, "BMP: RLE data leaves the image");
            im->idx[(size_t)(flip ? im->h - 1 - y : y) * (size_t)im->w + (size_t)x] = (uint8_t)v;
        }
    }
    return tool_fail(err, "BMP: RLE data is truncated");
}

static int bmp_decode(const uint8_t *d, size_t n, image_t *im, tool_err err)
{
    uint32_t off, hdr, comp, used;
    int32_t  w, h;
    int      bpp, flip, x, y, i;
    size_t   stride;

    if (n < 54) return tool_fail(err, "BMP: header is truncated");
    off = rd32(d + 10);
    hdr = rd32(d + 14);
    w = rds32(d + 18);
    h = rds32(d + 22);
    bpp = rd16(d + 28);
    comp = rd32(d + 30);
    used = rd32(d + 46);
    if (hdr < 40 || hdr > n - 14) return tool_fail(err, "BMP: unsupported header size %u", hdr);
    flip = h > 0;
    if (h < 0 && h >= -DIM_MAX) h = -h;
    if (!(comp == 0 || (comp == 1 && bpp == 8) || (comp == 3 && bpp == 32)))
        return tool_fail(err, "BMP: unsupported compression %u at %d bits", comp, bpp);
    if (comp == 3 && (n < 66 || rd32(d + 54) != 0xff0000u || rd32(d + 58) != 0xff00u ||
                      rd32(d + 62) != 0xffu))
        return tool_fail(err, "BMP: unsupported channel masks");
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32)
        return tool_fail(err, "BMP: unsupported depth %d", bpp);
    if (im_alloc(im, w, h, bpp <= 8, err) != 0) return -1;
    if (off > n) return tool_fail(err, "BMP: pixel data starts past the end");
    if (bpp <= 8) {
        if (used == 0 || used > (1u << bpp)) used = 1u << bpp;
        if (14 + (size_t)hdr + 4 * (size_t)used > n) return tool_fail(err, "BMP: palette is truncated");
        for (i = 0; i < (int)used; i++) {
            const uint8_t *q = d + 14 + hdr + 4 * (size_t)i;
            im->pal[3 * i] = q[2]; im->pal[3 * i + 1] = q[1]; im->pal[3 * i + 2] = q[0];
        }
    }
    if (comp == 1) return bmp_rle8(d + off, n - off, im, flip, err);
    stride = (((size_t)w * (size_t)bpp + 31) / 32) * 4;
    if (stride * (size_t)h > n - off) return tool_fail(err, "BMP: pixel data is truncated");
    for (y = 0; y < h; y++) {
        const uint8_t *row = d + off + stride * (size_t)(flip ? h - 1 - y : y);
        for (x = 0; x < w; x++) {
            if (bpp == 24 || bpp == 32) {
                const uint8_t *q = row + (size_t)x * (size_t)(bpp / 8);
                px_rgba(im, x, y, q[2], q[1], q[0], 255);   /* BMP alpha is undefined */
            } else {
                int bit = x * bpp;
                im->idx[(size_t)y * (size_t)w + (size_t)x] =
                    (uint8_t)(row[bit >> 3] >> (8 - bpp - (bit & 7)) & ((1 << bpp) - 1));
            }
        }
    }
    return 0;
}

/* --- PCX ------------------------------------------------------------------ */

static int pcx_decode(const uint8_t *d, size_t n, image_t *im, tool_err err)
{
    int      w, h, planes, bpl, y;
    size_t   p = 128, line;
    uint8_t *row;

    if (n < 128) return tool_fail(err, "PCX: header is truncated");
    w = rd16(d + 8) - rd16(d + 4) + 1;
    h = rd16(d + 10) - rd16(d + 6) + 1;
    planes = d[65];
    bpl = rd16(d + 66);
    if (d[3] != 8 || (planes != 1 && planes != 3) || d[2] > 1)
        return tool_fail(err, "PCX: only 8-bit, 1 or 3 planes (this is %d-bit, %d planes)", d[3], planes);
    if (im_alloc(im, w, h, planes == 1, err) != 0) return -1;
    if (bpl < w) return tool_fail(err, "PCX: %d bytes per line for %d pixels", bpl, w);
    if (planes == 1) {
        if (n < 128 + 769 || d[n - 769] != 12) return tool_fail(err, "PCX: no 256-colour palette");
        memcpy(im->pal, d + n - 768, 768);
        n -= 769;
    }
    line = (size_t)bpl * (size_t)planes;
    row = (uint8_t *)malloc(line);
    if (row == NULL) return tool_fail(err, "out of memory");
    for (y = 0; y < h; y++) {
        size_t at = 0;
        int    x;
        while (at < line) {
            int v, c = 1;
            if (p >= n) { free(row); return tool_fail(err, "PCX: pixel data is truncated"); }
            v = d[p++];
            if (d[2] == 1 && (v & 0xc0) == 0xc0) {
                c = v & 0x3f;
                if (p >= n) { free(row); return tool_fail(err, "PCX: pixel data is truncated"); }
                v = d[p++];
            }
            while (c-- > 0 && at < line) row[at++] = (uint8_t)v;
        }
        for (x = 0; x < w; x++) {
            if (planes == 1) im->idx[(size_t)y * (size_t)w + (size_t)x] = row[x];
            else px_rgba(im, x, y, row[x], row[bpl + x], row[2 * bpl + x], 255);
        }
    }
    free(row);
    return 0;
}

/* --- TGA ------------------------------------------------------------------ */

static void tga_colour(const uint8_t *q, int bytes, int alpha, int c[4])
{
    if (bytes == 2) {
        int v = rd16(q);
        c[0] = (v >> 10 & 31) * 255 / 31;
        c[1] = (v >> 5 & 31) * 255 / 31;
        c[2] = (v & 31) * 255 / 31;
        c[3] = 255;
    } else {
        c[0] = q[2]; c[1] = q[1]; c[2] = q[0];
        c[3] = bytes == 4 && alpha ? q[3] : 255;
    }
}

static int tga_decode(const uint8_t *d, size_t n, image_t *im, tool_err err)
{
    int    type, base, first, cmlen, cmb, w, h, bytes, alpha, indexed, i, run = 0, rle = 0;
    size_t p, px, k;
    const uint8_t *cur = NULL;

    if (n < 18) return tool_fail(err, "not a BMP, PCX or TGA file");
    type = d[2];
    base = type & 7;
    first = rd16(d + 3);
    cmlen = rd16(d + 5);
    cmb = d[7];
    w = rd16(d + 12);
    h = rd16(d + 14);
    bytes = d[16] / 8;
    alpha = (d[17] & 15) != 0;
    if ((type & ~8) != base || base < 1 || base > 3 || d[1] > 1 || (d[16] & 7) != 0 ||
        (base == 1 && (d[1] != 1 || bytes != 1 || (cmb != 24 && cmb != 32))) ||
        (base == 2 && (bytes < 2 || bytes > 4)) || (base == 3 && bytes != 1))
        return tool_fail(err, "not a BMP, PCX or supported TGA file");
    p = 18 + (size_t)d[0];
    indexed = base == 1;
    if (im_alloc(im, w, h, indexed, err) != 0) return -1;
    if (d[1] == 1) {
        size_t sz = (size_t)cmlen * (size_t)((cmb + 7) / 8);
        if (p > n || sz > n - p) return tool_fail(err, "TGA: colour map is truncated");
        for (i = 0; indexed && i < cmlen && first + i < 256; i++) {
            const uint8_t *q = d + p + (size_t)i * (size_t)(cmb / 8);
            uint8_t *o = im->pal + 3 * (first + i);
            o[0] = q[2]; o[1] = q[1]; o[2] = q[0];
        }
        p += sz;
    }
    px = (size_t)w * (size_t)h;
    for (k = 0; k < px; k++) {
        int x = (int)(k % (size_t)w), y = (int)(k / (size_t)w);
        if (type & 8) {
            if (run == 0) {
                if (p >= n) return tool_fail(err, "TGA: pixel data is truncated");
                rle = d[p] >> 7;
                run = (d[p++] & 127) + 1;
                cur = NULL;
            }
            run--;
        }
        if (cur == NULL || !(type & 8) || !rle) {
            if (p > n || (size_t)bytes > n - p) return tool_fail(err, "TGA: pixel data is truncated");
            cur = d + p;
            p += (size_t)bytes;
        }
        if (!(d[17] & 0x20)) y = h - 1 - y;
        if (d[17] & 0x10) x = w - 1 - x;
        if (indexed) {
            im->idx[(size_t)y * (size_t)w + (size_t)x] = cur[0];
        } else if (base == 3) {
            px_rgba(im, x, y, cur[0], cur[0], cur[0], 255);
        } else {
            int c[4];
            tga_colour(cur, bytes, alpha, c);
            px_rgba(im, x, y, c[0], c[1], c[2], c[3]);
        }
    }
    return 0;
}

int image_decode(const uint8_t *d, size_t n, image_t *im, tool_err err)
{
    int r;
    memset(im, 0, sizeof *im);
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') r = bmp_decode(d, n, im, err);
    else if (n >= 4 && d[0] == 10 && d[1] <= 5 && d[2] <= 1 && d[3] == 8) r = pcx_decode(d, n, im, err);
    else r = tga_decode(d, n, im, err);
    if (r != 0) image_free(im);
    return r;
}

int image_load(const char *path, image_t *im, tool_err err)
{
    uint8_t *d;
    size_t   n;
    int      r;
    memset(im, 0, sizeof *im);
    if (file_read(path, &d, &n, err) != 0) return -1;
    r = image_decode(d, n, im, err);
    free(d);
    return r;
}

/* --- palette -------------------------------------------------------------- */

int pal_nearest(const uint8_t pal[PAL_BYTES], int r, int g, int b)
{
    int i, best = 0;
    long bd = 1L << 30;
    for (i = 0; i < 256; i++) {
        long dr = r - pal[3 * i], dg = g - pal[3 * i + 1], db = b - pal[3 * i + 2];
        long dd = dr * dr + dg * dg + db * db;
        if (dd < bd) { bd = dd; best = i; if (dd == 0) break; }
    }
    return best;
}

/* As pal_nearest, but index 0 is not available. */
static int pal_nearest_opaque(const uint8_t pal[PAL_BYTES], int r, int g, int b)
{
    int i, best = 1;
    long bd = 1L << 30;
    for (i = 1; i < 256; i++) {
        long dr = r - pal[3 * i], dg = g - pal[3 * i + 1], db = b - pal[3 * i + 2];
        long dd = dr * dr + dg * dg + db * db;
        if (dd < bd) { bd = dd; best = i; }
    }
    return best;
}

int image_to_palette(image_t *im, const uint8_t pal[PAL_BYTES], int keep,
                     long key, tool_err err)
{
    size_t   i, px = (size_t)im->w * (size_t)im->h;
    uint32_t lastc = 0;
    int      last = -1;

    if (im->idx) {
        uint8_t map[256];
        int     c;
        int     same = keep || memcmp(im->pal, pal, PAL_BYTES) == 0;
        for (c = 0; c < 256; c++) {
            const uint8_t *q = im->pal + 3 * c;
            long rgb = (long)q[0] << 16 | (long)q[1] << 8 | q[2];
            map[c] = (uint8_t)(rgb == key ? 0 : same ? c : pal_nearest_opaque(pal, q[0], q[1], q[2]));
        }
        for (i = 0; i < px; i++) im->idx[i] = map[im->idx[i]];
        memcpy(im->pal, pal, PAL_BYTES);
        return 0;
    }
    if (keep) return tool_fail(err, "a true-colour image has no indices to keep");
    im->idx = (uint8_t *)malloc(px);
    if (im->idx == NULL) return tool_fail(err, "out of memory");
    for (i = 0; i < px; i++) {
        const uint8_t *q = im->rgba + 4 * i;
        uint32_t rgb = (uint32_t)q[0] << 16 | (uint32_t)q[1] << 8 | q[2];
        if (q[3] < 128 || (long)rgb == key) { im->idx[i] = 0; continue; }
        if (last < 0 || rgb != lastc) {
            last = pal_nearest_opaque(pal, q[0], q[1], q[2]);
            lastc = rgb;
        }
        im->idx[i] = (uint8_t)last;
    }
    free(im->rgba);
    im->rgba = NULL;
    memcpy(im->pal, pal, PAL_BYTES);
    return 0;
}

int pal_load(const char *path, uint8_t pal[PAL_BYTES], tool_err err)
{
    uint8_t *d;
    size_t   n;
    if (file_read(path, &d, &n, err) != 0) return -1;
    if (n != PAL_BYTES) {
        free(d);
        return tool_fail(err, "%.160s: a palette is %d bytes, this is %zu", path, PAL_BYTES, n);
    }
    memcpy(pal, d, PAL_BYTES);
    free(d);
    return 0;
}

/* --- writers -------------------------------------------------------------- */

int image_encode_bmp(const uint8_t *idx, int w, int h, const uint8_t pal[PAL_BYTES],
                     outbuf_t *o, tool_err err)
{
    size_t stride = ((size_t)w + 3) & ~(size_t)3, size;
    int    i, y;

    if (w <= 0 || h <= 0 || w > DIM_MAX || h > DIM_MAX)
        return tool_fail(err, "bad image size %dx%d", w, h);
    size = stride * (size_t)h;
    ob_put(o, "BM", 2);
    ob_u32(o, (uint32_t)(14 + 40 + 1024 + size));
    ob_u32(o, 0);
    ob_u32(o, 14 + 40 + 1024);
    ob_u32(o, 40);
    ob_u32(o, (uint32_t)w);
    ob_u32(o, (uint32_t)h);
    ob_u16(o, 1);
    ob_u16(o, 8);
    ob_u32(o, 0);
    ob_u32(o, (uint32_t)size);
    ob_u32(o, 2835);
    ob_u32(o, 2835);
    ob_u32(o, 256);
    ob_u32(o, 0);
    for (i = 0; i < 256; i++) {
        ob_u8(o, pal[3 * i + 2]); ob_u8(o, pal[3 * i + 1]); ob_u8(o, pal[3 * i]); ob_u8(o, 0);
    }
    for (y = h - 1; y >= 0; y--) {
        ob_put(o, idx + (size_t)y * (size_t)w, (size_t)w);
        ob_put(o, "\0\0\0", stride - (size_t)w);
    }
    return o->oom ? tool_fail(err, "out of memory") : 0;
}

int image_encode_pcx(const uint8_t *idx, int w, int h, const uint8_t pal[PAL_BYTES],
                     outbuf_t *o, tool_err err)
{
    static const uint8_t zero[58];
    int bpl = w + (w & 1), x, y;

    if (w <= 0 || h <= 0 || w > DIM_MAX || h > DIM_MAX)
        return tool_fail(err, "bad image size %dx%d", w, h);
    ob_u8(o, 10); ob_u8(o, 5); ob_u8(o, 1); ob_u8(o, 8);
    ob_u16(o, 0); ob_u16(o, 0);
    ob_u16(o, (uint32_t)(w - 1)); ob_u16(o, (uint32_t)(h - 1));
    ob_u16(o, (uint32_t)w); ob_u16(o, (uint32_t)h);
    ob_put(o, zero, 48);
    ob_u8(o, 0); ob_u8(o, 1);
    ob_u16(o, (uint32_t)bpl);
    ob_u16(o, 1);
    ob_put(o, zero, 58);
    for (y = 0; y < h; y++) {
        const uint8_t *row = idx + (size_t)y * (size_t)w;
        for (x = 0; x < bpl; ) {
            int v = x < w ? row[x] : 0, c = 1;
            while (c < 63 && x + c < bpl && (x + c < w ? row[x + c] : 0) == v) c++;
            if (c > 1 || v >= 0xc0) ob_u8(o, 0xc0u | (uint32_t)c);
            ob_u8(o, (uint32_t)v);
            x += c;
        }
    }
    ob_u8(o, 12);
    ob_put(o, pal, PAL_BYTES);
    return o->oom ? tool_fail(err, "out of memory") : 0;
}
