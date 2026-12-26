/*
 * moflex_enc.c - writes .moflex, the 3DS's own kind of movie: MobiClip pictures and IMA-ADPCM sound in its container.
 *
 *   moflex_enc WIDTH HEIGHT FPS QUANTIZER PICTURES.yuv SOUND.pcm RATE OUT.moflex
 *
 * PICTURES: raw 4:2:0, one after the other, sizes in multiples of 16. SOUND: raw signed 16 bit, one channel, or "-". QUANTIZER 12 (large,
 * exact) to 51, as in H.264, whose transforms these are. make.py cuts all this out of the game's own movies with ffmpeg.
 *
 * What a picture may consist of is known from the player (src/third_party/mobiclip, after FFmpeg's), which is part of this program: what is
 * written is played at once, and the next picture builds on the very pixels the console will have. Not everything the format can do is
 * used: a macroblock moves as a whole and from the picture before only, and prediction never looks at pixels that are not there yet.
 *
 * Provenance: original; the player's half is the third-party file it includes (LGPL 2.1 or later). The container after what FFmpeg's
 * libavformat/moflex.c reads.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/third_party/mobiclip/mobiclip.c"

static void die(const char *why) { fprintf(stderr, "moflex_enc: %s\n", why); exit(1); }

/* ---- bits ---- */

typedef struct Tokens { int n; struct { uint32_t v; int k; } t[1200]; int bits; } Tokens;   /* written later: what comes first depends on them */

static void tok(Tokens *t, uint32_t v, int k)
{
    if (t->n == 1200) die("too much in one block");
    t->t[t->n].v = v;
    t->t[t->n++].k = k;
    t->bits += k;
}
static int  ue_bits(int v) { int k = 0; while ((v + 1) >> (k + 1)) k++; return 2 * k + 1; }
static void tok_ue(Tokens *t, int v) { tok(t, (uint32_t)v + 1u, ue_bits(v)); }
static int  se_code(int v) { return v > 0 ? 2 * v - 1 : -2 * v; }
static void tok_se(Tokens *t, int v) { tok_ue(t, se_code(v)); }

static uint8_t  g_out[1 << 20];
static size_t   g_bits;

static void put(uint32_t v, int k)
{
    while (k-- > 0) {
        const size_t word = g_bits >> 4, bit = 15u - (g_bits & 15u);

        if ((word + 1u) * 2u > sizeof g_out) die("picture too large");
        if (bit == 15u) g_out[2 * word] = g_out[2 * word + 1] = 0;
        g_out[2 * word + (bit >> 3)] |= (uint8_t)((v >> k & 1u) << (bit & 7u));
        g_bits++;
    }
}
static void put_tokens(const Tokens *t) { int i; for (i = 0; i < t->n; i++) put(t->t[i].v, t->t[i].k); }

/* ---- the codes, backwards ---- */

static struct { uint16_t v; uint8_t k; } c_rl[2][2][64][32];
static struct { uint8_t v, k; } c_mv[10];
static int c_intra8[64], c_inter8[64], c_split[16], c_change[16];
static double b_inv[2][8][8];
static double lambda, lambda_sad;

static void codes(void)
{
    uint32_t code;
    int      t, i, n, size;

    for (t = 0; t < 2; t++)
        for (code = 0, i = 0; i < 104; i++) {
            const int s = t ? syms1[i] : syms0[i], k = bits0[i];

            c_rl[t][s >> 11 & 1][s >> 5 & 63][s & 31].v = (uint16_t)(code >> (12 - k));
            c_rl[t][s >> 11 & 1][s >> 5 & 63][s & 31].k = (uint8_t)k;
            code += 1u << (12 - k);
        }
    for (code = 0, i = 0; i < mv_len[0]; i++) {
        const int k = mv_bits[1][0][i];

        c_mv[mv_syms[1][0][i]].v = (uint8_t)(code >> (6 - k));
        c_mv[mv_syms[1][0][i]].k = (uint8_t)k;
        code += 1u << (6 - k);
    }
    memset(c_intra8, -1, sizeof c_intra8); memset(c_inter8, -1, sizeof c_inter8); memset(c_split, -1, sizeof c_split); memset(c_change, -1, sizeof c_change);
    for (i = COUNT(block8x8_coefficients_tab) - 1; i >= 0; i--) c_intra8[block8x8_coefficients_tab[i]] = i;
    for (i = COUNT(pframe_block8x8_coefficients_tab) - 1; i >= 0; i--) c_inter8[pframe_block8x8_coefficients_tab[i]] = i;
    for (i = COUNT(block4x4_coefficients_tab) - 1; i >= 0; i--) c_split[block4x4_coefficients_tab[i]] = i + 1;
    for (i = COUNT(pframe_block4x4_coefficients_tab) - 1; i > 0; i--) c_change[pframe_block4x4_coefficients_tab[i]] = i;
    for (i = 0; i < 64; i++) if (c_intra8[i] < 0 || c_inter8[i] < 0) die("a pattern without a code");
    /* the inverse of the player's transform, as real numbers */
    for (n = 0; n < 2; n++) {
        double a[8][16] = { { 0 } };
        int    x, y, r;

        size = n ? 8 : 4;
        for (x = 0; x < size; x++) {
            int v[8] = { 0 };

            v[x] = 4096;
            if (n) inverse8(v); else inverse4(v);
            for (y = 0; y < size; y++) a[y][x] = v[y] / 4096.0;
            a[x][size + x] = 1.0;
        }
        for (x = 0; x < size; x++) {
            int    best = x;
            double p;

            for (y = x; y < size; y++) if (fabs(a[y][x]) > fabs(a[best][x])) best = y;
            for (r = 0; r < 2 * size; r++) { p = a[x][r]; a[x][r] = a[best][r]; a[best][r] = p; }
            p = a[x][x];
            for (r = 0; r < 2 * size; r++) a[x][r] /= p;
            for (y = 0; y < size; y++) if (y != x) { p = a[y][x]; for (r = 0; r < 2 * size; r++) a[y][r] -= p * a[x][r]; }
        }
        for (y = 0; y < size; y++) for (x = 0; x < size; x++) b_inv[n][y][x] = a[y][size + x];
    }
}

/* ---- residual ---- */

static Decoder g_d;
static int     g_intra;                 /* rounding */

/* What is missing between dst and src, in whole steps; 0 = nothing. */
static int steps(const uint8_t *src, int ss, const uint8_t *dst, int ds, int size, int level[64])
{
    const uint8_t *z = size == 8 ? zigzag8x8_tab : zigzag4x4_tab;
    const int     *q = size == 8 ? g_d.q8 : g_d.q4;
    const double (*b)[8] = b_inv[size == 8];
    double         t[8][8], c;
    int            x, y, k, pos, sum = 0, first = 0;

    for (y = 0; y < size; y++)
        for (k = 0; k < size; k++) {
            for (c = 0.0, x = 0; x < size; x++) c += b[k][x] * (src[y * ss + x] - dst[y * ds + x]);
            t[y][k] = c * 64.0;
        }
    for (pos = 0; pos < size * size; pos++) {
        const int h = z[pos] / size, v = z[pos] % size;

        for (c = 0.0, y = 0; y < size; y++) c += b[v][y] * t[y][h];
        k = (int)(fabs(c) / q[pos] + (g_intra ? 0.33 : 0.2));
        if (k > 2000) k = 2000;
        level[pos] = c < 0 ? -k : k;
        if (k && !sum) first = pos;
        sum += k;
    }
    if (sum == 1 && !g_intra && first > 2) { level[first] = 0; sum = 0; }
    return sum;
}

static void tok_steps(Tokens *t, const int *level, int n)
{
    int pos, run = 0, end = n - 1;

    while (end > 0 && level[end] == 0) end--;
    for (pos = 0; pos <= end; pos++) {
        const int l = abs(level[pos]), last = pos == end, neg = level[pos] < 0;
        int       more, far;

        if (l == 0) { run++; continue; }
        if (l < 32 && c_rl[0][last][run][l].k) {
            tok(t, c_rl[0][last][run][l].v, c_rl[0][last][run][l].k);
            tok(t, (uint32_t)neg, 1);
        } else {
            more = l - run_residue[0][(last ? 64 : 0) + run];
            far = l < 32 ? run - run_residue[0][128 + (last ? 64 : 0) + l] : -1;
            tok(t, c_rl[0][0][0][0].v, c_rl[0][0][0][0].k);
            if (more > 0 && more < 32 && c_rl[0][last][run][more].k) {
                tok(t, 0, 1);
                tok(t, c_rl[0][last][run][more].v, c_rl[0][last][run][more].k);
                tok(t, (uint32_t)neg, 1);
            } else if (far >= 0 && c_rl[0][last][far][l].k) {
                tok(t, 2, 2);
                tok(t, c_rl[0][last][far][l].v, c_rl[0][last][far][l].k);
                tok(t, (uint32_t)neg, 1);
            } else {
                tok(t, 3, 2);
                tok(t, (uint32_t)last, 1);
                tok(t, (uint32_t)run, 6);
                tok(t, (uint32_t)level[pos] & 0xfffu, 12);
            }
        }
        run = 0;
    }
}

/* As the player adds them (residual() above, without the reading). */
static void add(uint8_t *dst, int stride, int size, const int *level)
{
    const uint8_t *z = size == 8 ? zigzag8x8_tab : zigzag4x4_tab;
    const int     *q = size == 8 ? g_d.q8 : g_d.q4;
    int            mat[64] = { 0 }, r[8], x, y;

    for (x = 0; x < size * size; x++) mat[z[x]] = q[x] * level[x];
    mat[0] += 32;
    for (y = 0; y < size; y++) { if (size == 8) inverse8(mat + 8 * y); else inverse4(mat + 4 * y); }
    for (y = 0; y < size; y++) {
        for (x = 0; x < size; x++) r[x] = mat[x * size + y];
        if (size == 8) inverse8(r); else inverse4(r);
        for (x = 0; x < size; x++) dst[y * stride + x] = clip(dst[y * stride + x] + (r[x] >> 6));
    }
}

static double off(const uint8_t *a, int as, const uint8_t *b, int bs, int w, int h)
{
    int x, y, d;
    long s = 0;

    for (y = 0; y < h; y++) for (x = 0; x < w; x++) { d = a[y * as + x] - b[y * bs + x]; s += d * d; }
    return (double)s;
}
static int sad(const uint8_t *a, int as, const uint8_t *b, int bs, int w, int h, int most)
{
    int x, y, s = 0;

    for (y = 0; y < h && s < most; y++) for (x = 0; x < w; x++) s += abs(a[y * as + x] - b[y * bs + x]);
    return s;
}
static void grab(uint8_t *to, int ts, const uint8_t *from, int fs, int n) { int y; for (y = 0; y < n; y++) memcpy(to + y * ts, from + y * fs, (size_t)n); }

/* ---- blocks ---- */

typedef struct Source { const uint8_t *p[3]; } Source;
static Mobiclip g_m;

/* The change of a block that is predicted already. Returns whether there is one; *cost is what is wrong and what is written. */
static int change(const Source *s, int plane, int x, int y, Tokens *t, double *cost)
{
    const int      st = g_m.stride[plane];
    uint8_t       *dst = g_m.pic[g_m.now][plane] + y * st + x, was[64], one[64];
    const uint8_t *src = s->p[plane] + y * st + x;
    Tokens         a = { 0 }, b = { 0 };
    double         none = off(src, st, dst, st, 8, 8), ja = 1e30, jb = 1e30;
    int            l[64], i, flags = 0;

    grab(was, 8, dst, st, 8);
    if (steps(src, st, dst, st, 8, l)) {
        tok_ue(&a, 0);
        tok_steps(&a, l, 64);
        add(dst, st, 8, l);
        ja = off(src, st, dst, st, 8, 8) + lambda * a.bits;
        grab(one, 8, dst, st, 8);
        grab(dst, st, was, 8, 8);
        for (i = 0; i < 4; i++) {
            const int at = (i >> 1) * 4 * st + (i & 1) * 4;

            if (steps(src + at, st, dst + at, st, 4, l)) { flags |= 1 << i; tok_steps(&b, l, 16); add(dst + at, st, 4, l); }
        }
        if (flags && c_change[flags] > 0) {
            jb = off(src, st, dst, st, 8, 8) + lambda * (b.bits + ue_bits(c_change[flags]));
        }
        if (jb < ja && jb < none) {
            tok_ue(t, c_change[flags]);
            for (i = 0; i < b.n; i++) tok(t, b.t[i].v, b.t[i].k);
            *cost += jb;
            return 1;
        }
        if (ja < none) {
            *t = a;
            grab(dst, st, one, 8, 8);
            *cost += ja;
            return 1;
        }
        grab(dst, st, was, 8, 8);
    }
    *cost += none;
    return 0;
}

static int allowed(int mode, int x, int y)
{
    return mode == 3 || (mode == 0 && y > 0) || ((mode == 1 || mode == 4) && x > 0) || ((mode == 5 || mode == 6 || mode == 7) && x > 0 && y > 0);
}

/* The bits that say which way (which() of the player), and what is remembered of it. */
static void tok_way(Tokens *t, uint8_t pre[32], int x, int y, int size, int mode)
{
    const int i = (y & 0xc) | (x / 4 % 4), a = pre[i], b = i % 4 == 0 ? 9 : pre[i + 3];
    int       v = a < b ? a : b;

    if (v == 9) v = 3;
    if (mode == v) tok(t, 1, 1);
    else { tok(t, 0, 1); tok(t, (uint32_t)(mode - (mode > v)), 3); }
    pre[i + 4] = (uint8_t)mode;
    if (size == 8) pre[i + 5] = pre[i + 8] = pre[i + 9] = (uint8_t)mode;
}

static int best_way(const Source *s, const uint8_t pre[32], int x, int y, int size)
{
    const int      st = g_m.stride[0];
    uint8_t       *dst = g_m.pic[g_m.now][0] + y * st + x;
    const uint8_t *src = s->p[0] + y * st + x;
    double         best = 1e30;
    int            m, r = 3;

    for (m = 0; m < 8; m++) {
        uint8_t copy[32];
        Tokens  t;
        double  j;

        if (!allowed(m, x, y)) continue;
        memcpy(copy, pre, 32);
        t.n = t.bits = 0;
        tok_way(&t, copy, x, y, size, m);
        (void)intra(&g_d, 0, x, y, m, 0, size);
        j = sad(src, st, dst, st, size, size, 1 << 30) + lambda_sad * t.bits;
        if (j < best) { best = j; r = m; }
    }
    return r;
}

/* An 8x8 block of brightness out of its neighbours. Returns whether it has a change. */
static int own8(const Source *s, uint8_t pre[32], int x, int y, Tokens *t, double *cost)
{
    const int      st = g_m.stride[0], way = best_way(s, pre, x, y, 8);
    uint8_t       *dst = g_m.pic[g_m.now][0] + y * st + x, whole[64], p1[32], p2[32];
    const uint8_t *src = s->p[0] + y * st + x;
    Tokens         a = { 0 }, b = { 0 };
    double         ja, jb = 1e30;
    int            l[64], i, coded, flags = 0;

    memcpy(p1, pre, 32); memcpy(p2, pre, 32);
    (void)intra(&g_d, 0, x, y, way, 0, 8);
    coded = steps(src, st, dst, st, 8, l) != 0;
    if (coded) tok_ue(&a, 0);
    tok_way(&a, p1, x, y, 8, way);
    if (coded) { tok_steps(&a, l, 64); add(dst, st, 8, l); }
    ja = off(src, st, dst, st, 8, 8) + lambda * a.bits;
    grab(whole, 8, dst, st, 8);
    for (i = 0; i < 4; i++) {
        const int bx = x + (i & 1) * 4, by = y + (i >> 1) * 4, w = best_way(s, p2, bx, by, 4);
        uint8_t  *d4 = g_m.pic[g_m.now][0] + by * st + bx;

        (void)intra(&g_d, 0, bx, by, w, 0, 4);
        tok_way(&b, p2, bx, by, 4, w);
        if (steps(s->p[0] + by * st + bx, st, d4, st, 4, l)) { flags |= 1 << i; tok_steps(&b, l, 16); add(d4, st, 4, l); }
    }
    if (c_split[flags] > 0) jb = off(src, st, dst, st, 8, 8) + lambda * (b.bits + ue_bits(c_split[flags]));
    if (jb < ja) {
        tok_ue(t, c_split[flags]);
        for (i = 0; i < b.n; i++) tok(t, b.t[i].v, b.t[i].k);
        memcpy(pre, p2, 32);
        *cost += jb;
        return 1;
    }
    *t = a;
    grab(dst, st, whole, 8, 8);
    memcpy(pre, p1, 32);
    *cost += ja;
    return coded;
}

typedef struct Macro { Tokens head, b[6]; int flags; double cost; } Macro;

static void own16(const Source *s, uint8_t pre[32], int x, int y, Macro *o)
{
    int i, m, way = 3, best = 1 << 30;

    g_intra = 1;
    o->flags = 0;
    o->cost = 0.0;
    for (i = 0; i < 6; i++) o->b[i].n = o->b[i].bits = 0;
    for (i = 0; i < 4; i++) o->flags |= own8(s, pre, x + (i & 1) * 8, y + (i >> 1) * 8, &o->b[i], &o->cost) << i;
    x >>= 1; y >>= 1;
    for (m = 0; m < 4; m++) {
        int e = 0;

        if (m == 2 || !allowed(m, x, y)) continue;
        for (i = 1; i < 3; i++) {
            (void)intra(&g_d, i, x, y, m, 0, 8);
            e += sad(s->p[i] + y * g_m.stride[i] + x, g_m.stride[i], g_m.pic[g_m.now][i] + y * g_m.stride[i] + x, g_m.stride[i], 8, 8, 1 << 30);
        }
        if (e < best) { best = e; way = m; }
    }
    for (i = 1; i < 3; i++) {
        const int      st = g_m.stride[i];
        uint8_t       *dst = g_m.pic[g_m.now][i] + y * st + x;
        const uint8_t *src = s->p[i] + y * st + x;
        int            l[64];

        (void)intra(&g_d, i, x, y, way, 0, 8);
        if (steps(src, st, dst, st, 8, l)) { o->flags |= 8 << i; tok_ue(&o->b[3 + i], 0); tok_steps(&o->b[3 + i], l, 64); add(dst, st, 8, l); }
        o->cost += off(src, st, dst, st, 8, 8) + lambda * o->b[3 + i].bits;
    }
    o->head.n = o->head.bits = 0;
    tok_ue(&o->head, c_intra8[o->flags]);
    o->cost += lambda * (o->head.bits + 3);
    tok(&o->b[4], 0, 0);                /* the chroma's way comes before its blocks: put_own */
    o->b[4].t[o->b[4].n - 1].v = (uint32_t)way;
}

static void put_own(const Macro *o)
{
    int i;

    put_tokens(&o->head);
    for (i = 0; i < 4; i++) put_tokens(&o->b[i]);
    put(o->b[4].t[o->b[4].n - 1].v, 3);
    for (i = 4; i < 6; i++) put_tokens(&o->b[i]);
}

/* ---- movement ---- */

static int inside(int x, int y, int mx, int my)
{
    int i, w = g_m.width, h = g_m.height, n = 16;

    for (i = 0; i < 2; i++) {
        if (x + (mx >> 1) < 0 || y + (my >> 1) < 0 || x + n + ((mx + 1) >> 1) > w || y + n + ((my + 1) >> 1) > h) return 0;
        x >>= 1; y >>= 1; w >>= 1; h >>= 1; n >>= 1; mx >>= 1; my >>= 1;
    }
    return 1;
}

static int try_move(const Source *s, int x, int y, int mx, int my, MobiclipMove p, int most)
{
    const int      st = g_m.stride[0];
    const uint8_t *from = g_m.pic[(g_m.now + 5) % 6][0] + (y + (my >> 1)) * st + x + (mx >> 1);
    uint8_t        t[256];
    int            bits;

    if (!inside(x, y, mx, my)) return 1 << 30;
    bits = (int)(lambda_sad * (mx == p.x && my == p.y ? c_mv[0].k : c_mv[1].k + ue_bits(se_code(mx - p.x)) + ue_bits(se_code(my - p.y))));
    if (!(mx & 1) && !(my & 1)) return bits + sad(s->p[0] + y * st + x, st, from, st, 16, 16, most);
    {
        int i, j;

        for (j = 0; j < 16; j++) for (i = 0; i < 16; i++) {
            const uint8_t *q = from + j * st + i;
            t[16 * j + i] = (uint8_t)((mx & 1) && (my & 1) ? (((q[0] >> 1) + (q[1] >> 1)) >> 1) + (((q[st] >> 1) + (q[st + 1] >> 1)) >> 1) :
                                      (q[0] >> 1) + (q[(my & 1) ? st : 1] >> 1));
        }
    }
    return bits + sad(s->p[0] + y * st + x, st, t, 16, 16, 16, most);
}

static MobiclipMove search(const Source *s, int x, int y, MobiclipMove p, const MobiclipMove *near, int n)
{
    static const int k[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } };
    MobiclipMove     best = { 0, 0 };
    int              c = try_move(s, x, y, 0, 0, p, 1 << 30), i, step, e, again;

    for (i = -1; i < n; i++) {
        const MobiclipMove v = i < 0 ? p : near[i];
        e = try_move(s, x, y, v.x, v.y, p, c);
        if (e < c) { c = e; best = v; }
    }
    for (step = 32; step >= 1; step >>= 1)
        do {
            MobiclipMove at = best;
            for (again = 0, i = 0; i < 8; i++) {
                e = try_move(s, x, y, at.x + k[i][0] * step, at.y + k[i][1] * step, p, c);
                if (e < c) { c = e; best.x = at.x + k[i][0] * step; best.y = at.y + k[i][1] * step; again = 1; }
            }
        } while (again);
    return best;
}

static void moved16(const Source *s, int x, int y, MobiclipMove v, MobiclipMove p, Macro *o)
{
    int i, bx = x, by = y, n = 16, mx = v.x, my = v.y;

    g_intra = 0;
    for (i = 0; i < 3; i++) {
        const int st = g_m.stride[i];

        if (i == 1) { bx >>= 1; by >>= 1; n = 8; mx >>= 1; my >>= 1; }
        move(g_m.pic[g_m.now][i] + by * st + bx, g_m.pic[(g_m.now + 5) % 6][i] + (by + (my >> 1)) * st + bx + (mx >> 1), st, n, n, (mx & 1) | (my & 1) << 1);
    }
    o->flags = 0;
    o->cost = 0.0;
    for (i = 0; i < 6; i++) {
        o->b[i].n = o->b[i].bits = 0;
        o->flags |= change(s, i < 4 ? 0 : i - 3, i < 4 ? x + (i & 1) * 8 : x >> 1, i < 4 ? y + (i >> 1) * 8 : y >> 1, &o->b[i], &o->cost) << i;
    }
    o->head.n = o->head.bits = 0;
    if (v.x == p.x && v.y == p.y) {
        tok(&o->head, c_mv[0].v, c_mv[0].k);
    } else {
        tok(&o->head, c_mv[1].v, c_mv[1].k);
        tok_se(&o->head, v.x - p.x);
        tok_se(&o->head, v.y - p.y);
    }
    tok_ue(&o->head, c_inter8[o->flags]);
    o->cost += lambda * o->head.bits;
}

/* ---- pictures ---- */

static MobiclipMove g_before[4096];     /* the movements of the picture before */

static void get16(uint8_t *to, int x, int y)
{
    grab(to, 16, g_m.pic[g_m.now][0] + y * g_m.stride[0] + x, g_m.stride[0], 16);
    grab(to + 256, 8, g_m.pic[g_m.now][1] + y / 2 * g_m.stride[1] + x / 2, g_m.stride[1], 8);
    grab(to + 320, 8, g_m.pic[g_m.now][2] + y / 2 * g_m.stride[2] + x / 2, g_m.stride[2], 8);
}
static void set16(const uint8_t *from, int x, int y)
{
    grab(g_m.pic[g_m.now][0] + y * g_m.stride[0] + x, g_m.stride[0], from, 16, 16);
    grab(g_m.pic[g_m.now][1] + y / 2 * g_m.stride[1] + x / 2, g_m.stride[1], from + 256, 8, 8);
    grab(g_m.pic[g_m.now][2] + y / 2 * g_m.stride[2] + x / 2, g_m.stride[2], from + 320, 8, 8);
}

/* 1 = written; 0 = most of it was new, and it should stand for itself */
static int picture(const Source *s, int q, int alone)
{
    static Macro a, b;
    uint8_t      pre[32], pre2[32], pa[384];
    int          x, y, news = 0, all = g_m.width / 16 * (g_m.height / 16);

    g_bits = 0;
    if (!quantizer(&g_d, q)) die("quantizer out of range");
    memcpy(pre, g_d.pre, 32);
    memset(g_m.move, 0, sizeof g_m.move);
    if (alone) { put(1, 1); put(1, 1); put(0, 1); put((uint32_t)q, 6); }
    else { put(0, 1); put(1, 1); }      /* the quantizer stays */
    for (y = 0; y < g_m.height; y += 16)
        for (x = 0; x < g_m.width; x += 16) {
            MobiclipMove *v = g_m.move + x / 16 + 1, p, near[4], best;
            MobiclipMove *old = g_before + y / 16 * (g_m.width / 16) + x / 16;

            if (alone) {
                own16(s, pre, x, y, &a);
                put(1, 1);
                put_own(&a);
                old->x = old->y = 0;
                continue;
            }
            p.x = middle(v[0].x, v[1].x, v[2].x);
            p.y = middle(v[0].y, v[1].y, v[2].y);
            near[0] = v[0]; near[1] = v[1]; near[2] = v[2]; near[3] = *old;
            best = search(s, x, y, p, near, 4);
            moved16(s, x, y, best, p, &a);
            get16(pa, x, y);
            memcpy(pre2, pre, 32);
            if (a.cost > lambda * 40.0) {
                own16(s, pre2, x, y, &b);
                b.cost += lambda * c_mv[7].k;
            } else {
                b.cost = 1e30;
            }
            if (b.cost < a.cost) {
                put(c_mv[7].v, c_mv[7].k);
                put_own(&b);
                memcpy(pre, pre2, 32);
                v[1].x = v[1].y = old->x = old->y = 0;
                news++;
            } else {
                int i;

                set16(pa, x, y);
                put_tokens(&a.head);
                for (i = 0; i < 6; i++) put_tokens(&a.b[i]);
                v[1] = *old = best;
            }
        }
    if (!alone && news * 10 > all * 7) return 0;
    while (g_bits & 15u || g_bits < (size_t)all * 2u + 32u) put(0, 1);      /* ffmpeg wants two bits per macroblock at least */
    return 1;
}

/* ---- the container ---- */

#define BLOCK 4096
static struct { FILE *f; uint8_t b[BLOCK]; int n; uint64_t at; int w, h, fps, rate; } M;

static void byte(int v) { M.b[M.n++] = (uint8_t)v; }
static void be(uint64_t v, int n) { while (n-- > 0) byte((int)(v >> 8 * n & 255u)); }
static void block_end(void)
{
    if (M.n == 0) return;
    memset(M.b + M.n, 0, (size_t)(BLOCK - M.n));
    if (fwrite(M.b, 1, BLOCK, M.f) != BLOCK) die("cannot write");
    M.n = 0;
}
static void block_begin(uint64_t us)
{
    M.at = us;
    be(0x4c32aaabu, 4); be(us, 8); be(BLOCK - 1, 2);
    byte(1); byte(12); byte(0); byte(0); be((uint64_t)M.fps, 2); be(1, 2); be((uint64_t)M.w, 2); be((uint64_t)M.h, 2); byte(1); byte(1);
    if (M.rate) { byte(2); byte(6); byte(1); byte(1); be((uint64_t)M.rate - 1u, 3); byte(0); }
    byte(0); byte(0);
    byte(0);                            /* the block has its full size */
}

static void packet(int stream, const uint8_t *p, size_t n, uint64_t us)
{
    while (n > 0) {
        size_t room, k;
        int    end;
        uint64_t v;

        if (M.n == 0) block_begin(us);
        room = (size_t)(BLOCK - M.n);
        if (room < 7 + 16) { block_end(); continue; }
        k = n < room - 6 ? n : room - 6;
        end = k == n;
        v = us > M.at ? us - M.at : 0;
        if (v >> 28) { block_end(); continue; }
        if (end) be(((((UINT64_C(4) | (unsigned)stream << 1 | 1u) << 2 | 2u) << 2 | 1u) << 28 | v) << 13 | (k - 1), 6);
        else be((UINT64_C(4) | (unsigned)stream << 1) << 13 | (k - 1), 2);
        memcpy(M.b + M.n, p, k);
        M.n += (int)k;
        p += k;
        n -= k;
        if (M.n == BLOCK) block_end();
    }
}

/* ---- sound ---- */

#define PIECE 1024                      /* samples */

static const int16_t k_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209,
    230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
    3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767 };

static size_t ima(const int16_t *s, int *guess, int *index, uint8_t *out)
{
    static const int8_t next[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
    int i, half_done = 0;

    out[0] = (uint8_t)*index; out[1] = 0; out[2] = (uint8_t)(*guess & 255); out[3] = (uint8_t)(*guess >> 8 & 255);
    for (i = 0; i < PIECE; i++) {
        const int step = k_step[*index];
        int       d = s[i] - *guess, n = d < 0 ? 8 : 0, m, diff;

        d = abs(d);
        m = d * 4 / step;
        if (m > 7) m = 7;
        diff = ((2 * m + 1) * step) >> 3;
        n |= m;
        *guess += n & 8 ? -diff : diff;
        *guess = *guess > 32767 ? 32767 : *guess < -32768 ? -32768 : *guess;
        *index += next[m];
        *index = *index < 0 ? 0 : *index > 88 ? 88 : *index;
        if (i & 1) out[4 + i / 2] = (uint8_t)(half_done | n << 4); else half_done = n;
    }
    return 4 + PIECE / 2;
}

int main(int argc, char **argv)
{
    static uint8_t adpcm[4 + PIECE / 2];
    static int16_t pcm[PIECE];
    FILE          *yuv, *snd = NULL;
    uint8_t       *in;
    size_t         size, got, video = 0;
    double         err = 0.0;
    int            w, h, q, n, guess = 0, index = 0, since = 0, alone = 0, i;
    long           samples = 0;

    if (argc != 9) die("WIDTH HEIGHT FPS QUANTIZER PICTURES.yuv SOUND.pcm RATE OUT.moflex");
    w = atoi(argv[1]); h = atoi(argv[2]); M.fps = atoi(argv[3]); q = atoi(argv[4]);
    M.w = w; M.h = h;
    if (q < 12 || q > 51 || M.fps < 1) die("bad numbers");
    lambda = 0.85 * pow(2.0, (q - 12) / 3.0);
    lambda_sad = sqrt(lambda);
    if (!Mobiclip_Open(&g_m, w, h, malloc(Mobiclip_Size(w, h)))) die("no such size");
    if (w * h / 256 > 4096) die("too large");
    codes();
    g_d.m = &g_m;
    g_m.moflex = 1;
    size = (size_t)w * (size_t)h * 3u / 2u;
    in = malloc(size);
    yuv = fopen(argv[5], "rb");
    if (strcmp(argv[6], "-") != 0) { snd = fopen(argv[6], "rb"); M.rate = atoi(argv[7]); if (snd == NULL || M.rate < 4000) die("no sound there"); }
    M.f = fopen(argv[8], "wb");
    if (yuv == NULL || M.f == NULL || in == NULL) die("cannot open the files");
    for (n = 0; fread(in, 1, size, yuv) == size; n++) {
        const Source s = { { in, in + (size_t)w * h, in + (size_t)w * h * 5 / 4 } };
        const uint64_t us = (uint64_t)n * 1000000u / (unsigned)M.fps;

        /* the sound is half a second ahead */
        while (snd != NULL && (double)samples / M.rate < (double)n / M.fps + 0.5) {
            got = fread(pcm, 2, PIECE, snd);
            if (got == 0) { fclose(snd); snd = NULL; break; }
            memset(pcm + got, 0, (PIECE - got) * 2);
            packet(1, adpcm, ima(pcm, &guess, &index, adpcm), (uint64_t)samples * 1000000u / (unsigned)M.rate);
            samples += PIECE;
        }
        if (n == 0 || since >= 10 * M.fps) { (void)picture(&s, q, 1); since = 0; alone++; }
        else if (!picture(&s, q, 0)) { (void)picture(&s, q, 1); since = 0; alone++; }
        since++;
        for (i = 0; i < 3; i++) err += off(s.p[i], g_m.stride[i], g_m.pic[g_m.now][i], g_m.stride[i], w >> (i > 0), h >> (i > 0));
        packet(0, g_out, (g_bits + 7) / 8, us);
        video += (g_bits + 7) / 8;
        g_m.now = (g_m.now + 1) % 6;
    }
    while (snd != NULL && (got = fread(pcm, 2, PIECE, snd)) > 0) {
        memset(pcm + got, 0, (PIECE - got) * 2);
        packet(1, adpcm, ima(pcm, &guess, &index, adpcm), (uint64_t)samples * 1000000u / (unsigned)M.rate);
        samples += PIECE;
    }
    block_end();
    if (n == 0 || fclose(M.f) != 0) die("nothing written");
    printf("%d pictures, %d alone, %.0f KB of pictures, PSNR %.1f dB\n", n, alone, video / 1024.0, 10.0 * log10(255.0 * 255.0 * size * n / (err + 1e-9)));
    return 0;
}
