/*
 * MobiClip Video decoder
 * Copyright (c) 2015-2016 Florian Nouwt
 * Copyright (c) 2017 Adib Surani
 * Copyright (c) 2020 Paul B Mahol
 *
 * Taken from FFmpeg 6.1, libavcodec/mobiclip.c, and changed on 2026-12-25 for Take No Prisoners: rewritten to stand alone,
 * without FFmpeg around it, and to be quick on the 3DS (whole blocks at a time, nothing that is known to be zero). The pictures are the same.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */
#include "mobiclip.h"

#include <string.h>

#include "mobiclip_tables.h"

#define RL_BITS 12
#define MV_BITS 6
#define COUNT(a) ((int)(sizeof(a) / sizeof(a)[0]))

/* ---- bits: 16-bit words, the low byte first, the highest bit first ---- */

typedef struct Bits {
    const uint8_t *p, *end;
    uint32_t       w;                   /* the next `n` bits, at the top */
    int            n, over;             /* words read behind the end */
} Bits;

static inline void fill(Bits *b)
{
    while (b->n <= 16) {
        uint32_t v = 0;

        if (b->end - b->p >= 2) {
            v = (uint32_t)(b->p[0] | b->p[1] << 8);
            b->p += 2;
        } else {
            b->over++;
        }
        b->w |= v << (16 - b->n);
        b->n += 16;
    }
}

/* 1 to 16 bits */
static inline unsigned get(Bits *b, int k)
{
    unsigned v;

    fill(b);
    v = b->w >> (32 - k);
    b->w <<= k;
    b->n -= k;
    return v;
}

static inline unsigned peek(Bits *b, int k) { fill(b); return b->w >> (32 - k); }
static inline void     skip(Bits *b, int k) { b->w <<= k; b->n -= k; }

/* Exp-Golomb; -1 = no such number */
static int get_ue(Bits *b)
{
    int z = 0;

    fill(b);
    while (z < 13 && (b->w << z & 0x80000000u) == 0u)
        z++;
    if (z >= 13)
        return -1;
    skip(b, z);
    return (int)get(b, z + 1) - 1;
}

static int get_se(Bits *b)
{
    const int v = get_ue(b);

    return v < 0 ? 0 : v & 1 ? (v + 1) >> 1 : -(v >> 1);
}

/* ---- codes ---- */

static uint16_t g_rl[2][1 << RL_BITS];          /* length << 12 | last, run, level */
static uint8_t  g_mv[2][16][1 << MV_BITS][2];   /* length, symbol */
static uint8_t  g_ready;

static void tables(void)
{
    uint32_t code;
    int      t, i, j, k;

    if (g_ready)
        return;
    for (t = 0; t < 2; t++) {
        const uint16_t *sym = t == 0 ? syms0 : syms1;

        for (code = 0u, i = 0; i < 104; i++)
            for (k = 0; k < 1 << (RL_BITS - bits0[i]) && code < 1u << RL_BITS; k++)
                g_rl[t][code++] = (uint16_t)(sym[i] | bits0[i] << 12);
        for (j = 0; j < 16; j++)
            for (code = 0u, i = 0; i < mv_len[j]; i++)
                for (k = 0; k < 1 << (MV_BITS - mv_bits[t][j][i]) && code < 1u << MV_BITS; k++, code++) {
                    g_mv[t][j][code][0] = mv_bits[t][j][i];
                    g_mv[t][j][code][1] = mv_syms[t][j][i];
                }
    }
    g_ready = 1;
}

/* ---- residual ---- */

static inline uint8_t clip(int v) { return (unsigned)v <= 255u ? (uint8_t)v : v < 0 ? 0 : 255; }

static inline void inverse4(int *r)
{
    const int a = r[0] + r[2], b = r[0] - r[2], c = r[1] + (r[3] >> 1), d = (r[1] >> 1) - r[3];

    r[0] = a + c;
    r[1] = b + d;
    r[2] = b - d;
    r[3] = a - c;
}

static inline void inverse8(int *a)
{
    int t[4], e, f, g, h, x0, x1, x2, x3;

    t[0] = a[0]; t[1] = a[2]; t[2] = a[4]; t[3] = a[6];
    inverse4(t);
    e = a[7] + a[1] - a[3] - (a[3] >> 1);
    f = a[7] - a[1] + a[5] + (a[5] >> 1);
    g = a[5] - a[3] - a[7] - (a[7] >> 1);
    h = a[5] + a[3] + a[1] + (a[1] >> 1);
    x3 = g + (h >> 2);
    x2 = e + (f >> 2);
    x1 = (e >> 2) - f;
    x0 = h - (g >> 2);
    a[0] = t[0] + x0; a[7] = t[0] - x0;
    a[1] = t[1] + x1; a[6] = t[1] - x1;
    a[2] = t[2] + x2; a[5] = t[2] - x2;
    a[3] = t[3] + x3; a[4] = t[3] - x3;
}

typedef struct Decoder {
    Mobiclip *m;
    Bits      b;
    int       table, q4[16], q8[64];
    uint8_t   pre[32];
} Decoder;

static int residual(Decoder *d, uint8_t *dst, int stride, int size)
{
    const uint8_t *z = size == 8 ? zigzag8x8_tab : zigzag4x4_tab;
    const int     *q = size == 8 ? d->q8 : d->q4;
    int            mat[64], pos, x, y, last = 0, far = 0;
    unsigned       rows = 0;

    memset(mat, 0, sizeof mat[0] * (size_t)(size * size));
    for (pos = 0; !last; pos++) {
        unsigned n = g_rl[d->table][peek(&d->b, RL_BITS)];
        int      run, level;

        if (n >> 12 == 0u)
            return 0;
        skip(&d->b, (int)(n >> 12));
        last = n >> 11 & 1u;
        run = n >> 5 & 0x3fu;
        level = n & 0x1fu;
        if (level == 0) {
            const int kind = get(&d->b, 1) == 0u ? 1 : get(&d->b, 1) == 0u ? 2 : 3;

            if (kind == 3) {
                last = (int)get(&d->b, 1);
                run = (int)get(&d->b, 6);
                level = (int)(get(&d->b, 12) ^ 0x800u) - 0x800;
            } else {
                n = g_rl[d->table][peek(&d->b, RL_BITS)];
                if (n >> 12 == 0u)
                    return 0;
                skip(&d->b, (int)(n >> 12));
                last = n >> 11 & 1u;
                run = n >> 5 & 0x3fu;
                level = n & 0x1fu;
                if (kind == 1)
                    level += run_residue[d->table][(last ? 64 : 0) + run];
                else
                    run += run_residue[d->table][128 + (last ? 64 : 0) + level];
                if (get(&d->b, 1))
                    level = -level;
            }
        } else if (get(&d->b, 1)) {
            level = -level;
        }
        pos += run;
        if (pos >= size * size || d->b.over > 2)
            return 0;
        if (d->m->quantizer < 64) {
            level *= q[pos];            /* a true one is far below this; nothing overflows on the way */
            mat[z[pos]] = level > 1 << 23 ? 1 << 23 : level < -(1 << 23) ? -(1 << 23) : level;
        }
        rows |= 1u << z[pos] / size;
        far |= z[pos];
    }
    mat[0] += 32;
    if (far == 0) {                     /* the same for the whole block */
        const int dc = mat[0] >> 6;

        for (y = 0; y < size; y++, dst += stride)
            for (x = 0; x < size; x++)
                dst[x] = clip(dst[x] + dc);
        return 1;
    }
    rows |= 1u;
    for (y = 0; y < size; y++)
        if (rows >> y & 1u) {
            if (size == 8) inverse8(mat + 8 * y); else inverse4(mat + 4 * y);
        }
    for (y = 0; y < size; y++, dst += stride) {
        int r[8];

        for (x = 0; x < size; x++)
            r[x] = mat[x * size + y];
        if (size == 8) inverse8(r); else inverse4(r);
        for (x = 0; x < size; x++)
            dst[x] = clip(dst[x] + (r[x] >> 6));
    }
    return 1;
}

/* ---- prediction from the picture itself ---- */

typedef struct Edge {
    const uint8_t *plane;
    int            stride, w, h, ax, ay, size;
} Edge;

/* A pixel beside the block at ax, ay: the column left of it, the row above it, and beyond their ends. */
static int at(const Edge *e, int x, int y)
{
    int rx = 0, ry = 0;

    if (x == -1 && y >= e->size)      { rx = -1; ry = e->size - 1; }
    else if (x >= -1 && y >= -1)      { rx = x;  ry = y; }
    else if (x == -1 && y == -2)      { rx = 0;  ry = -1; }
    else if (x == -2 && y == -1)      { rx = -1; ry = 0; }
    else                              { rx = x;  ry = y; }
    rx += e->ax;
    ry += e->ay;
    rx = rx < 0 ? 0 : rx >= e->w ? e->w - 1 : rx;
    ry = ry < 0 ? 0 : ry >= e->h ? e->h - 1 : ry;
    return e->plane[ry * e->stride + rx];
}

static int half(int a, int b)         { return (a + b + 1) >> 1; }
static int half3(int a, int b, int c) { return (((a + b + b + c) >> 1) + 1) >> 1; }
static int across(const Edge *e, int x, int y) { return half3(at(e, x - 1, y), at(e, x, y), at(e, x + 1, y)); }
static int down(const Edge *e, int x, int y)   { return half3(at(e, x, y - 1), at(e, x, y), at(e, x, y + 1)); }

static int slant(const Edge *e, int mode, int x, int y)
{
    const int most = e->size - 1;

    switch (mode) {
    case 4:
        return x % 2 == 0 ? half(at(e, -1, y + x / 2), at(e, -1, y + x / 2 + 1)) : down(e, -1, y + x / 2 + 1);
    case 5:
        return x == 0 ? half(at(e, -1, y - 1), at(e, -1, y)) : y == 0 ? across(e, x - 2, -1) :
               x == 1 ? down(e, -1, y - 1) : at(e, x - 2, y - 1);
    case 6:
        return y == 0 ? half(at(e, x - 1, -1), at(e, x, -1)) : x == 0 ? down(e, -1, y - 2) :
               y == 1 ? across(e, x - 1, -1) : at(e, x - 1, y - 2);
    case 7:
        if (x != 0 && y != 0)
            return at(e, x - 1, y - 1);
        return half3(x == 0 ? at(e, -1, y) : at(e, x - 2, -1), at(e, x - 1, y - 1), y == 0 ? at(e, x, -1) : at(e, -1, y - 2));
    default:
        return y == 0 ? half(at(e, x, -1), at(e, x + 1, -1)) : y == 1 ? across(e, x + 1, -1) : x < most ? at(e, x + 1, y - 2) :
               y % 2 == 0 ? half(at(e, y / 2 + most, -1), at(e, y / 2 + most + 1, -1)) : across(e, y / 2 + most + 1, -1);
    }
}

static int adjust(int x, int size) { return size == 16 ? (x + 1) >> 1 : x; }

/* A plane through the edges and the middle of the far corner. */
static void slope(Decoder *d, uint8_t *p, int stride, int ax, int ay, int size)
{
    const uint8_t *top = p + (ay > 0 ? ay - 1 : 0) * stride + ax, *left = p + ay * stride + (ax > 0 ? ax - 1 : 0);
    const int      low = left[(size - 1) * stride], right = top[size - 1];
    const int      mean = (low + right + 1) / 2 + 2 * get_se(&d->b);
    const int      r6 = adjust(mean - low, size), r9 = adjust(mean - right, size), shift = size >= 8 ? 3 : 2;
    int            a[16], b[16], x, y;
    uint8_t       *dst = p + ay * stride + ax;

    for (x = 0; x < size; x++)
        a[x] = adjust((low - top[x]) * (1 << shift) + r6 * (x + 1), size);
    for (y = 0; y < size; y++)
        b[y] = adjust((right - left[y * stride]) * (1 << shift) + r9 * (y + 1), size);
    for (y = 0; y < size; y++, dst += stride, left += stride)
        for (x = 0; x < size; x++)
            dst[x] = (uint8_t)((top[x] + left[0] + ((a[x] * (y + 1) + b[y] * (x + 1)) >> 2 * shift) + 1) / 2);
}

static int intra(Decoder *d, int plane, int ax, int ay, int mode, int coded, int size)
{
    const int stride = d->m->stride[plane];
    uint8_t  *p = d->m->pic[d->m->now][plane], *dst = p + ay * stride + ax;
    int       x, y, sum, n;

    switch (mode) {
    case 0:                             /* the first row has none above and stays */
        for (y = 0; ay > 0 && y < size; y++)
            memcpy(dst + y * stride, dst - stride, (size_t)size);
        for (y = 1; ay == 0 && y < size; y++)
            memcpy(dst + y * stride, dst, (size_t)size);
        break;
    case 1:
        for (y = 0; y < size; y++)
            memset(dst + y * stride, dst[y * stride - (ax > 0)], (size_t)size);
        break;
    case 2:
        slope(d, p, stride, ax, ay, size);
        break;
    case 3:
        for (sum = n = y = 0; ax > 0 && y < size; y++)
            sum += dst[y * stride - 1];
        n += ax > 0;
        for (x = 0; ay > 0 && x < size; x++)
            sum += dst[x - stride];
        n += ay > 0;
        sum = n == 0 ? 0x80 : (sum * 2 / (n * size) + 1) / 2;
        for (y = 0; y < size; y++)
            memset(dst + y * stride, sum, (size_t)size);
        break;
    case 4: case 5: case 6: case 7: case 8: {
        const Edge e = { p, stride, d->m->width >> (plane != 0), d->m->height >> (plane != 0), ax, ay, size };

        for (y = 0; y < size; y++)
            for (x = 0; x < size; x++)
                dst[y * stride + x] = (uint8_t)slant(&e, mode, x, y);
        break;
    }
    default:
        break;                          /* 9: it is there already */
    }
    return !coded || residual(d, dst, stride, size);
}

/* Which way, guessed from the blocks beside and above. */
static int which(Decoder *d, int x, int y, int size)
{
    const int i = (y & 0xc) | (x / 4 % 4);
    int       a = d->pre[i], b = i % 4 == 0 ? 9 : d->pre[i + 3], v = a < b ? a : b;

    if (v == 9)
        v = 3;
    if (!get(&d->b, 1)) {
        const int k = (int)get(&d->b, 3);

        v = k + (k >= v);
    }
    d->pre[i + 4] = (uint8_t)v;
    if (size == 8)
        d->pre[i + 5] = d->pre[i + 8] = d->pre[i + 9] = (uint8_t)v;
    return v;
}

static int intra8(Decoder *d, int plane, int x, int y, int mode, int coded)
{
    int split, flags, i;

    if (!coded)
        return intra(d, plane, x, y, mode < 0 ? which(d, x, y, 8) : mode, 0, 8);
    split = get_ue(&d->b);
    if (split < 0 || split > COUNT(block4x4_coefficients_tab))
        return 0;
    if (split == 0)
        return intra(d, plane, x, y, mode < 0 ? which(d, x, y, 8) : mode, 1, 8);
    flags = block4x4_coefficients_tab[split - 1];
    for (i = 0; i < 4; i++, flags >>= 1) {
        const int bx = x + (i & 1) * 4, by = y + (i >> 1) * 4;

        if (!intra(d, plane, bx, by, mode < 0 ? which(d, bx, by, 4) : mode, flags & 1, 4))
            return 0;
    }
    return 1;
}

static int macroblock(Decoder *d, int x, int y, int each)
{
    const int idx = get_ue(&d->b), u = 1 + !d->m->moflex, v = 3 - u;
    int       flags, mode = -1, i;

    if (idx < 0 || idx >= COUNT(block8x8_coefficients_tab))
        return 0;
    flags = block8x8_coefficients_tab[idx];
    if (!each && (mode = (int)get(&d->b, 3)) == 2) {
        (void)intra(d, 0, x, y, 2, 0, 16);
        mode = 9;
    }
    for (i = 0; i < 4; i++, flags >>= 1)
        if (!intra8(d, 0, x + (i & 1) * 8, y + (i >> 1) * 8, mode, flags & 1))
            return 0;
    x >>= 1;
    y >>= 1;
    if ((mode = (int)get(&d->b, 3)) == 2) {
        (void)intra(d, u, x, y, 2, 0, 8);
        (void)intra(d, v, x, y, 2, 0, 8);
        mode = 9;
    }
    return intra8(d, u, x, y, mode, flags & 1) && intra8(d, v, x, y, mode, flags >> 1 & 1);
}

/* ---- prediction from an earlier picture ---- */

static void move(uint8_t *dst, const uint8_t *src, int stride, int w, int h, int how)
{
    int x, y;

    for (y = 0; y < h; y++, dst += stride, src += stride) {
        const uint8_t *low = src + stride;

        switch (how) {
        case 0:
            memcpy(dst, src, (size_t)w);
            break;
        case 1:
            for (x = 0; x < w; x++)
                dst[x] = (uint8_t)((src[x] >> 1) + (src[x + 1] >> 1));
            break;
        case 2:
            for (x = 0; x < w; x++)
                dst[x] = (uint8_t)((src[x] >> 1) + (low[x] >> 1));
            break;
        default:
            for (x = 0; x < w; x++)
                dst[x] = (uint8_t)((((src[x] >> 1) + (src[x + 1] >> 1)) >> 1) + (((low[x] >> 1) + (low[x + 1] >> 1)) >> 1));
            break;
        }
    }
}

static int size_index(int n) { return n == 8 ? 1 : n == 4 ? 2 : n == 2 ? 3 : 0; }

static int inter(Decoder *d, int w, int h, int idx, MobiclipMove *keep, int x, int y)
{
    Mobiclip *m = d->m;

    if (idx <= 5) {
        const int    from = (m->now + 6 - (idx > 1 ? idx : 1)) % 6;
        MobiclipMove v = m->move[0];
        int          i;

        if (idx > 0) {
            v.x += get_se(&d->b);
            v.y += get_se(&d->b);
        }
        *keep = v;
        if (v.x < -0x4000 || v.x > 0x4000 || v.y < -0x4000 || v.y > 0x4000)
            return 0;
        for (i = 0; i < 3; i++) {
            const int stride = m->stride[i], fw = m->width >> (i > 0), fh = m->height >> (i > 0);

            if (i == 1) {
                x >>= 1; y >>= 1; w >>= 1; h >>= 1;
                v.x >>= 1; v.y >>= 1;
            }
            if (x + (v.x >> 1) < 0 || y + (v.y >> 1) < 0 || x + w + ((v.x + 1) >> 1) > fw || y + h + ((v.y + 1) >> 1) > fh)
                return 0;
            move(m->pic[m->now][i] + y * stride + x, m->pic[from][i] + (y + (v.y >> 1)) * stride + x + (v.x >> 1), stride, w, h,
                 (v.x & 1) | (v.y & 1) << 1);
        }
        return 1;
    } else {
        const int ax = idx == 8 ? 0 : w / 2, ay = idx == 8 ? h / 2 : 0;
        int       i, t;

        w -= ax;
        h -= ay;
        if (w < 2 || h < 2)
            return 0;
        t = size_index(h) * 4 + size_index(w);
        for (i = 0; i < 2; i++) {
            const uint8_t *c = g_mv[m->moflex][t][peek(&d->b, MV_BITS)];

            if (c[0] == 0u)
                return 0;
            skip(&d->b, c[0]);
            if (!inter(d, w, h, c[1], keep, x + i * ax, y + i * ay))
                return 0;
        }
        return 1;
    }
}

static int change8(Decoder *d, int plane, int x, int y)
{
    const int stride = d->m->stride[plane], idx = get_ue(&d->b);
    uint8_t  *dst = d->m->pic[d->m->now][plane] + y * stride + x;
    int       flags, i;

    if (idx == 0)
        return residual(d, dst, stride, 8);
    if (idx < 0 || idx >= COUNT(pframe_block4x4_coefficients_tab))
        return 0;
    for (flags = pframe_block4x4_coefficients_tab[idx], i = 0; i < 4; i++, flags >>= 1)
        if ((flags & 1) && !residual(d, dst + (i >> 1) * 4 * stride + (i & 1) * 4, stride, 4))
            return 0;
    return 1;
}

static int middle(int a, int b, int c) { return a > b ? (b > c ? b : a < c ? a : c) : (a > c ? a : b < c ? b : c); }

/* ---- pictures ---- */

static int quantizer(Decoder *d, int q)
{
    int i;

    if (q < 12 || q > 161)
        return 0;
    d->m->quantizer = q;
    for (i = 0; i < 16; i++)
        d->q4[i] = (int)((unsigned)quant4x4_tab[q % 6][i] << q / 6);
    for (i = 0; i < 64; i++)
        d->q8[i] = (int)((unsigned)quant8x8_tab[q % 6][i] << (q / 6 - 2));
    memset(d->pre, 9, 20);
    return 1;
}

size_t Mobiclip_Size(int width, int height) { return (size_t)width * (size_t)height * 9u; }

int Mobiclip_Open(Mobiclip *m, int width, int height, void *mem)
{
    const size_t luma = (size_t)width * (size_t)height;
    uint8_t     *p = mem;
    int          i;

    memset(m, 0, sizeof *m);
    if (width <= 0 || height <= 0 || (width & 15) || (height & 15) || width > MOBICLIP_WIDEST || height > 1024 || mem == NULL)
        return 0;
    tables();
    m->width = width;
    m->height = height;
    m->stride[0] = width;
    m->stride[1] = m->stride[2] = width / 2;
    memset(p, 0, Mobiclip_Size(width, height));
    for (i = 0; i < 6; i++) {
        m->pic[i][0] = p;
        m->pic[i][1] = p + luma;
        m->pic[i][2] = p + luma + luma / 4;
        p += luma * 3 / 2;
    }
    return 1;
}

int Mobiclip_Picture(Mobiclip *m, const uint8_t *data, size_t size, const uint8_t *plane[3])
{
    Decoder d = { 0 };
    int     x, y, i;

    d.m = m;
    d.b.p = data;
    d.b.end = data + size;
    if (get(&d.b, 1)) {
        m->moflex = (int)get(&d.b, 1);
        d.table = (int)get(&d.b, 1);
        if (!quantizer(&d, (int)get(&d.b, 6)))
            return 0;
        m->begun = 1;
        for (y = 0; y < m->height; y += 16)
            for (x = 0; x < m->width; x += 16) {
                const int each = (int)get(&d.b, 1);

                if (!macroblock(&d, x, y, each) || d.b.over > 2)
                    return 0;
            }
    } else {
        if (!m->begun || !quantizer(&d, m->quantizer + get_se(&d.b)))
            return 0;
        memset(m->move, 0, sizeof m->move);
        for (y = 0; y < m->height; y += 16)
            for (x = 0; x < m->width; x += 16) {
                MobiclipMove  *v = m->move + x / 16 + 1;
                const uint8_t *c;
                int            flags;

                m->move[0].x = middle(v[0].x, v[1].x, v[2].x);
                m->move[0].y = middle(v[0].y, v[1].y, v[2].y);
                v[1].x = v[1].y = 0;
                c = g_mv[m->moflex][0][peek(&d.b, MV_BITS)];
                if (c[0] == 0u || d.b.over > 2)
                    return 0;
                skip(&d.b, c[0]);
                if (c[1] == 6 || c[1] == 7) {
                    if (!macroblock(&d, x, y, c[1] == 7))
                        return 0;
                    continue;
                }
                if (!inter(&d, 16, 16, c[1], v + 1, x, y))
                    return 0;
                flags = get_ue(&d.b);
                if (flags < 0 || flags >= COUNT(pframe_block8x8_coefficients_tab))
                    return 0;
                flags = pframe_block8x8_coefficients_tab[flags];
                for (i = 0; i < 4; i++)
                    if ((flags >> i & 1) && !change8(&d, 0, x + (i & 1) * 8, y + (i >> 1) * 8))
                        return 0;
                if ((flags >> 4 & 1) && !change8(&d, 1 + !m->moflex, x >> 1, y >> 1))
                    return 0;
                if ((flags >> 5 & 1) && !change8(&d, 2 - !m->moflex, x >> 1, y >> 1))
                    return 0;
            }
    }
    for (i = 0; i < 3; i++)
        plane[i] = m->pic[m->now][i];
    m->now = (m->now + 1) % 6;
    return 1;
}
