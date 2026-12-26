/*
 * avi_selftest.c — the movie reader and player on made-up files: what the format allows,
 * damaged files, and time. Built with -fsanitize=address,undefined by run_tests.sh.
 * Arguments: real movies, which are then damaged too (none are shipped).
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/avi.h"
#include "../common/avi_play.h"
#include "../pal.h"

static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

/* ---- a file in memory ------------------------------------------------------ */

typedef struct File { uint8_t *d; uint32_t n, cap; } File;

static void put(File *f, const void *p, uint32_t n)
{
    if (f->n + n > f->cap)
        f->d = realloc(f->d, f->cap = 2 * (f->n + n));
    memcpy(f->d + f->n, p, n);
    f->n += n;
}
static void put32(File *f, uint32_t v)
{
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    put(f, b, 4);
}
static void put16(File *f, unsigned v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; put(f, b, 2); }
static uint32_t begin(File *f, const char *id, const char *type)
{
    uint32_t at;
    put(f, id, 4);
    at = f->n;
    put32(f, 0);
    if (type != NULL) put(f, type, 4);
    return at;
}
static void end(File *f, uint32_t at)
{
    uint32_t n = f->n - at - 4, i;
    for (i = 0; i < 4; i++) f->d[at + i] = (uint8_t)(n >> (8 * i));
    if (n & 1) put(f, "", 1);
}

enum { CRAM = 1, INDEX = 2, INDEX_ABS = 4, REC = 8, TOPDOWN = 16, SOUND_LAST = 32, PALETTE = 64, EMPTY = 128 };
static int W = 22;  /* rows are padded to 24; CRAM pictures have 24 */
#define H 12
#define N 30
#define SOUND 1470

static uint8_t pixel(int i, int x, int y) { return (uint8_t)(7 * i + 3 * x + 31 * y); }
/* For CRAM: a block has one colour, or two in columns; block (i mod blocks) alone changes. */
static uint8_t cram_pixel(int i, int x, int y)
{
    int b = (y / 4) * (W / 4) + x / 4, k = i - (i - b % 5) % 5;
    if (i < b % 5) return 0;
    return (uint8_t)(b % 2 ? 10 * k + b : (x & 1) ? 200 - b : 10 * k + b);
}

static int g_sounds = N;                /* sound chunks: one for each picture, or more */
static File make(int how)
{
    File     f = { 0 }, idx = { 0 };
    uint32_t riff = begin(&f, "RIFF", "AVI "), hdrl = begin(&f, "LIST", "hdrl"), strl, c, movi, rec = 0;
    int      i, x, y, s;

    W = how & CRAM ? 24 : 22;
    c = begin(&f, "avih", NULL); for (i = 0; i < 14; i++) put32(&f, 0); end(&f, c);
    strl = begin(&f, "LIST", "strl");
    c = begin(&f, "strh", "vids"); put(&f, how & CRAM ? "MSVC" : "DIB ", 4); put32(&f, 0); put32(&f, 0);
    put32(&f, 0); put32(&f, 1); put32(&f, 15); put32(&f, 0); put32(&f, N); put32(&f, 0); put32(&f, 0);
    put32(&f, 0); put32(&f, 0); put32(&f, 0); end(&f, c);
    c = begin(&f, "strf", NULL); put32(&f, 40); put32(&f, W); put32(&f, (uint32_t)(how & TOPDOWN ? -H : H));
    put16(&f, 1); put16(&f, 8); if (how & CRAM) put(&f, "CRAM", 4); else put32(&f, 0);
    for (i = 0; i < 5; i++) put32(&f, 0);
    for (i = 0; i < 256; i++) put32(&f, (uint32_t)(i << 16 | (255 - i) << 8 | (i ^ 0x55)));
    end(&f, c); end(&f, strl);
    strl = begin(&f, "LIST", "strl");
    c = begin(&f, "strh", "auds"); for (i = 0; i < 13; i++) put32(&f, 1); end(&f, c);
    c = begin(&f, "strf", NULL); put16(&f, 1); put16(&f, 1); put32(&f, 22050); put32(&f, 22050); put16(&f, 1); put16(&f, 8);
    end(&f, c); end(&f, strl); end(&f, hdrl);
    c = begin(&f, "JUNK", NULL); put(&f, "abc", 3); end(&f, c);
    movi = begin(&f, "LIST", "movi");
#define NOTE(id, at) (put(&idx, id, 4), put32(&idx, 16), put32(&idx, how & INDEX_ABS ? (at) - 4 : (at) - 8 - movi), put32(&idx, f.n - (at) - 4))
    for (i = 0; i < N; i++) {
        if (how & REC) rec = begin(&f, "LIST", "rec ");
        if (how & PALETTE && i == 5) {
            c = begin(&f, "00pc", NULL); put(&f, "\x0a\x02\0\0" "\x01\x02\x03\0" "\x04\x05\x06\0", 12); end(&f, c);
        }
        c = begin(&f, how & CRAM ? "00dc" : "00db", NULL);
        if (how & EMPTY && i % 3 == 2) {
            /* nothing */
        } else if (how & CRAM) {
            int skip = 0, b, bx, by;
            for (by = H / 4 - 1; by >= 0; by--)
                for (bx = 0; bx < W / 4; bx++) {
                    b = by * (W / 4) + bx;
                    if ((i - b % 5) % 5 != 0 || i < b % 5) { skip++; continue; }
                    if (skip) { put16(&f, 0x8400u | (unsigned)skip); skip = 0; }
                    if (b % 2) put16(&f, 0x8000u | cram_pixel(i, bx * 4, by * 4));
                    else {              /* a set bit takes the first colour of a pair */
                        uint8_t p[2] = { cram_pixel(i, bx * 4, by * 4), cram_pixel(i, bx * 4 + 1, by * 4) };
                        uint8_t q[2] = { p[1], p[0] };
                        if (b % 4) { put16(&f, 0x5555); put(&f, p, 2); }
                        else { put16(&f, 0xaaaa); for (x = 0; x < 4; x++) put(&f, q, 2); }
                    }
                }
            if (skip) put16(&f, 0x8400u | (unsigned)skip);
        } else {
            for (y = 0; y < H; y++)
                for (x = 0; x < 24; x++) { uint8_t p = pixel(i, x, how & TOPDOWN ? y : H - 1 - y); put(&f, &p, 1); }
        }
        end(&f, c); NOTE("00db", c);
        for (s = how & SOUND_LAST ? (i == N - 1 ? 0 : g_sounds) : i; s < (how & SOUND_LAST ? g_sounds : i + 1); s++) {
            c = begin(&f, "01wb", NULL);
            for (x = 0; x < SOUND; x++) { uint8_t p = (uint8_t)((s * SOUND + x) * 13 >> 3); put(&f, &p, 1); }
            end(&f, c); NOTE("01wb", c);
        }
        if (how & REC) end(&f, rec);
    }
    end(&f, movi);
    if (how & (INDEX | INDEX_ABS)) { c = begin(&f, "idx1", NULL); put(&f, idx.d, idx.n); end(&f, c); }
    end(&f, riff);
    free(idx.d);
    return f;
}

static long g_reads, g_bytes;
static uint32_t g_farthest;
static size_t rd(void *user, uint32_t off, void *dst, size_t n)
{
    const File *f = user;
    g_reads++;
    if (off >= f->n) return 0;
    if (n > f->n - off) n = f->n - off;
    memcpy(dst, f->d + off, n);
    g_bytes += (long)n;
    if (off > g_farthest) g_farthest = off;
    return n;
}

/* ---- what the format allows ------------------------------------------------ */

static void whole(int how)
{
    File     f = make(how);
    AviMovie m;
    uint8_t  pcm[1000];
    void    *mem;
    int      i = 0, x, y, bad = 0, j;
    size_t   n, at = 0;

    CHECK(Avi_Open(&m, rd, &f, f.n));
    CHECK(m.width == (how & CRAM ? 24 : 22) && m.height == H && m.frames == N && m.fps == 15.0 && m.soundRate == 22050);
    CHECK(m.palette[3 * 9] == 9 && m.palette[3 * 9 + 1] == 246 && m.palette[3 * 9 + 2] == (9 ^ 0x55));
    mem = malloc(Avi_BufferSize(&m));
    Avi_SetBuffer(&m, mem);
    while (Avi_NextFrame(&m, 1)) {
        j = how & EMPTY && i % 3 == 2 ? i - 1 : i;
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++)
                bad += m.pixels[y * m.stride + x] != (how & CRAM ? cram_pixel(j, x, y) : pixel(j, x, y));
        CHECK(m.palette[30] == (how & PALETTE && i >= 5 ? 1 : 10));
        CHECK(m.palette[35] == (how & PALETTE && i >= 5 ? 6 : (11 ^ 0x55)) && m.palette[36] == 12);
        i++;
    }
    CHECK(bad == 0);
    CHECK(i == N);
    bad = 0;
    while ((n = Avi_ReadSound(&m, pcm, 1 + at % sizeof pcm, 1 << 20)) > 0)
        for (x = 0; x < (int)n; x++, at++)
            bad += pcm[x] != (uint8_t)(at * 13 >> 3);
    CHECK(bad == 0 && at == N * SOUND && m.soundEnd);
    free(mem);
    free(f.d);
}

/* The eight-colour code, bit by bit as documented: quarters bottom left, bottom right, top
 * left, top right; a set bit takes the first of the two colours. */
static void quarters(void)
{
    static const uint8_t code[] = { 0x31, 0x9c, 1, 2, 3, 4, 5, 6, 7, 8 };   /* 0x9c31 */
    uint8_t  c[16] = { 0 }, picture[16];
    unsigned bits = 0x9c31;
    int      x, y;

    for (y = 3; y >= 0; y--)
        for (x = 0; x < 4; x++, bits >>= 1)
            picture[4 * y + x] = (uint8_t)(1 + 4 * (y < 2) + 2 * (x > 1) + !(bits & 1));
    Avi_Cram8(c, 4, 4, code, sizeof code);
    CHECK(memcmp(c, picture, 16) == 0);
    memset(c, 9, 16);
    Avi_Cram8(c, 4, 4, code, 9);            /* cut off: untouched */
    CHECK(c[0] == 9 && c[15] == 9);
    Avi_Cram8(c, 4, 4, (const uint8_t *)"\x05\x8f", 2);
    CHECK(c[0] == 5 && c[15] == 5);
}

/* ---- damaged files --------------------------------------------------------- */

static uint32_t rnd(void) { static uint32_t s = 1; s = s * 1664525u + 1013904223u; return s >> 8; }

/* Any bytes of any length, in memory of exactly that size, onto any canvas. */
static void any_cram(void)
{
    int i, k;

    for (i = 0; i < 20000; i++) {
        const int w = 1 + (int)(rnd() % 40), h = 1 + (int)(rnd() % 20), n = (int)(rnd() % 80);
        uint8_t  *c = calloc(1, (size_t)(w * h)), *d = malloc((size_t)n + 0u);
        for (k = 0; k < n; k++)
            d[k] = (uint8_t)(k % 2 && rnd() % 2 ? 0x80 + rnd() % 32 : rnd());
        Avi_Cram8(c, w, h, d, (size_t)n);
        free(c);
        free(d);
    }
    CHECK(i == 20000);
}

/* Sizes and counts that reach beyond their place. */
static void too_much(void)
{
    File     f = make(PALETTE | INDEX | SOUND_LAST);
    AviMovie m;
    uint8_t  pcm[4096], *mem, *p;
    uint32_t i, at = 0, last = 0;
    size_t   n = 0, got;

    for (i = 0; i + 4 < f.n; i++) {
        if (memcmp(f.d + i, "00pc", 4) == 0) at = i;
        if (memcmp(f.d + i, "01wb", 4) == 0 && i + 8 + SOUND <= f.n && f.d[i + 4] == (SOUND & 255) && f.d[i + 5] == SOUND >> 8) last = i;
    }
    CHECK(at != 0 && last != 0);
    p = f.d + at + 8;                       /* 255 and everything after it, taken from the picture behind */
    p[0] = 255; p[1] = 0; p[4] = 41; p[5] = 42; p[6] = 43;
    memset(f.d + at + 4, 0, 4); f.d[at + 4] = 12; f.d[at + 5] = 1;      /* 268 bytes: 66 entries */
    memset(f.d + last + 4, 0xff, 4);
    CHECK(Avi_Open(&m, rd, &f, f.n));
    mem = malloc(Avi_BufferSize(&m));
    Avi_SetBuffer(&m, mem);
    for (i = 0; i < 5; i++)
        CHECK(Avi_NextFrame(&m, 1));
    (void)Avi_NextFrame(&m, 1);
    CHECK(m.palette[765] == 41 && m.palette[767] == 43 && m.videoStream == 0 && m.audioStream == 1 && m.cram == 0 && m.topDown == 0);
    while ((got = Avi_ReadSound(&m, pcm, sizeof pcm, 1 << 20)) > 0)
        n += got;
    CHECK(n >= SOUND && n < N * SOUND + 2);     /* not the index behind the movie */
    free(mem);
    free(f.d);
}

static long survive(File *f)
{
    AviMovie m;
    uint8_t  pcm[512];
    uint8_t *mem;
    long     shown = 0, sum = 0;
    int      k;

    if (!Avi_Open(&m, rd, f, f->n))
        return 0;
    CHECK(m.width >= 4 && m.width <= AVI_MAX_WIDTH && m.height >= 4 && m.height <= AVI_MAX_HEIGHT);
    mem = malloc(Avi_BufferSize(&m));
    Avi_SetBuffer(&m, mem);
    while (shown < 100000 && Avi_NextFrame(&m, (shown & 3) != 1)) {
        shown++;
        sum += m.pixels[0] + m.pixels[(m.height - 1) * m.stride + m.width - 1];
    }
    for (k = 0; k < 100000 && !m.soundEnd; k++)
        sum += (long)Avi_ReadSound(&m, pcm, sizeof pcm, 8);
    CHECK(m.soundEnd && shown < 100000);
    free(mem);
    return shown + (sum & 0);
}

static void damaged(void)
{
    static const int how[] = { INDEX | SOUND_LAST, CRAM | INDEX, CRAM | REC | PALETTE, INDEX_ABS | REC };
    size_t   k;
    uint32_t n;
    int      i, j;
    long     opened = 0;

    for (k = 0; k < sizeof how / sizeof how[0]; k++) {
        File f = make(how[k]), g = f;
        for (n = 0; n < f.n; n += n < 3000 ? 1 : 97) {   /* cut off */
            g.n = n;
            g.d = malloc(n + 1);                        /* so that reading past the end shows */
            memcpy(g.d, f.d, n);
            opened += survive(&g) > 0;
            free(g.d);
        }
        for (i = 0; i < 3000; i++) {                    /* some bytes or a size changed */
            g.n = f.n;
            g.d = malloc(f.n);
            memcpy(g.d, f.d, f.n);
            for (j = 0; j <= i % 7; j++)
                g.d[rnd() % (i % 2 ? 1800u : f.n)] = (uint8_t)rnd();
            if (i % 5 == 0) {
                n = rnd() % (f.n - 4);
                memset(g.d + n, i % 3 ? 0xff : 0, 4);
            }
            opened += survive(&g) > 0;
            free(g.d);
        }
        free(f.d);
    }
    CHECK(opened > 1000);
    printf("  %ld damaged files still showed something\n", opened);
}

/* A real movie: its header region and some of its body damaged, at a size a test can afford. */
static void damage_real(const char *path)
{
    FILE *fp = fopen(path, "rb");
    File  f = { 0 }, g;
    long  n;
    int   i, j;

    if (fp == NULL) { CHECK(!"cannot read the movie"); return; }
    fseek(fp, 0, SEEK_END); n = ftell(fp); rewind(fp);
    f.d = malloc((size_t)n);
    f.n = (uint32_t)fread(f.d, 1, (size_t)n, fp);
    fclose(fp);
    for (i = 0; i < 40; i++) {
        g.n = i % 2 ? 200000u + rnd() % 200000u : f.n / 4;
        g.d = malloc(g.n);
        memcpy(g.d, f.d, g.n);
        for (j = 0; j < 40; j++)
            g.d[rnd() % (j < 20 ? 6000u : g.n)] = (uint8_t)rnd();
        (void)survive(&g);
        free(g.d);
    }
    free(f.d);
}

/* ---- the player, with a clock and a sound output of our own ---------------- */

static double   T;                      /* now */
static File     g_file;
static double   g_cost;                 /* seconds it takes to read a picture */
static uint32_t g_put, g_played;
static double   g_playedAt;
static int      g_sound, g_haveSound = 1, g_dry, g_stuck, g_refuse, g_paused;
static double   g_late;                 /* the output starts this much too late */

double PAL_Time_Seconds(void) { return T; }
void  *PAL_Mem_Alloc(size_t n) { return calloc(1, n); }
void   PAL_Mem_Free(void *p) { free(p); }
void   PAL_Log(const char *m) { printf("  %s\n", m); }

static void play_sound(void)            /* bring the pretended output up to T */
{
    double gone = (T - g_playedAt) * 22050.0;
    if (g_paused || gone < 1.0) return;
    g_playedAt = T;
    if (gone > g_put - g_played) { g_dry += g_put > 0 && g_put < (uint32_t)(g_sounds * SOUND); gone = g_put - g_played; }
    g_played += (uint32_t)gone;
}
static int      b_open(const char *p, uint32_t *n) { *n = g_file.n; return strcmp(p, "movie") == 0; }
static size_t   b_read(void *u, uint32_t o, void *d, size_t n) { (void)u; n = rd(&g_file, o, d, n); if (n >= 24 * H && n < 24 * H + 16) T += g_cost; return n; }
static void     b_close(void) {}
static int      s_open(int rate, int wide) { CHECK(rate == 22050 && !wide); g_put = g_played = 0; g_dry = 0; g_paused = 1; g_sound = g_haveSound; return g_haveSound; }
static void     s_play(void) { g_paused = 0; g_playedAt = T + g_late; }
static size_t   s_room(void) { play_sound(); return g_put - g_played < 16537 ? 16537 - (g_put - g_played) : 0; }
static int      s_put(const void *p, size_t n) { (void)p; CHECK(n <= AVI_SOUND_SLICE); if (g_refuse && g_put > 20000) return 0; play_sound(); g_put += (uint32_t)n; return 1; }
static uint32_t s_heard(void) { play_sound(); return g_stuck ? 0 : g_played == g_put ? g_put : g_played / 512 * 512; }
static void     s_stop(void) { g_sound = 0; }
const AviBackend g_aviBackend = { b_open, b_read, b_close, s_open, s_play, s_room, s_put, s_heard, s_stop, NULL, NULL };

static struct { int shown, last, late; double took, worst; } R;
static void run(double poll, double sleepAt)
{
    pal_avi_frame f;
    double        t, start;
    int           r;

    memset(&R, 0, sizeof R);
    R.last = -1;
    CHECK(PAL_AVI_Open("movie") == PAL_OK);
    CHECK(PAL_AVI_Start(0) == PAL_OK);
    start = T;
    for (;;) {
        t = PAL_AVI_Time();
        r = PAL_AVI_Frame(t, &f);
        if (r == 0) break;
        if (r == PAL_AVI_NEW) {
            double heard = (double)g_played / 22050.0;
            CHECK(f.index > R.last);
            CHECK(f.pixels[3] == pixel(f.index, 3, 0));
            R.shown++;
            R.last = f.index;
            if (g_sound && g_played < g_put && heard - f.index / 15.0 > R.worst) R.worst = heard - f.index / 15.0;
            if (g_sound && g_played < g_put && f.index / 15.0 - heard > R.worst) R.worst = f.index / 15.0 - heard;
        }
        T += poll;
        if (sleepAt > 0 && T - start > sleepAt) { T += 100; g_playedAt = T; sleepAt = 0; start += 100; }
        if (T - start > 60) { CHECK(!"does not end"); break; }
    }
    R.took = T - start;
    PAL_AVI_Close();
}

static void player(void)
{
    const uint8_t *rgb;
    pal_avi_info   info;
    int            w, h, n;

    g_file = make(INDEX | SOUND_LAST);
    CHECK(PAL_AVI_Open("other") == PAL_NOTFOUND && PAL_AVI_Info(&info) == PAL_NOTREADY);
    CHECK(PAL_AVI_Frame(0, NULL) == PAL_NOTAVAILABLE && PAL_AVI_Start(0) == PAL_NOTREADY);
    CHECK(PAL_AVI_Open("movie") == PAL_OK && PAL_AVI_Info(&info) == PAL_OK && info.frames == N && info.sound);
    for (n = 0; PAL_AVI_DecodeFrame(&rgb, &w, &h) == 1; n++)
        CHECK(w == W && h == H && rgb[0] == pixel(n, 0, 0) && rgb[2] == (pixel(n, 0, 0) ^ 0x55));
    CHECK(n == N);
    PAL_AVI_Close();

    run(1 / 60.0, 0);                               /* a fast machine: everything, on time */
    CHECK(R.shown == N && R.last == N - 1 && R.took > 1.95 && R.took < 2.1 && R.worst < 0.1);
    CHECK(g_played == g_put && g_put == N * SOUND);
    run(1 / 5.0, 0);                                /* five looks a second: pictures are lost, not time, */
    CHECK(R.last == N - 1);                         /* and not the last one */
    CHECK(R.shown >= 9 && R.shown <= 11 && R.took < 2.3 && R.worst < 0.1);
    g_cost = 0.12;                                  /* the card takes 0.12 s for a picture */
    run(1 / 60.0, 0);
    printf("  slow card: %d of %d pictures, %.2f s, sound off by %.3f s at most\n", R.shown, N, R.took, R.worst);
    CHECK(R.shown >= 12 && R.shown < N && R.took < 2.3 && R.worst < 0.15 && g_dry <= 1);
    g_cost = 0;
    g_haveSound = 0;
    run(1 / 5.0, 0);                                /* also when the end is found while catching up */
    CHECK(R.last == N - 1);
    g_haveSound = 0;                                /* no output: the clock alone */
    run(1 / 60.0, 0);
    CHECK(R.shown == N && R.took > 1.95 && R.took < 2.1);
    run(1 / 60.0, 1.0);                             /* asleep for 100 s: it goes on where it was */
    CHECK(R.shown == N && R.took > 1.95 && R.took < 2.2);
    g_haveSound = 1;
    run(1 / 60.0, 1.0);
    CHECK(R.shown == N && R.took > 1.95 && R.took < 2.2);
    g_late = 0.3;                                   /* pictures wait for the sound */
    run(1 / 60.0, 0);
    CHECK(R.last == N - 1 && R.took > 2.2 && R.took < 2.5 && R.worst < 0.15);
    g_late = 0;
    g_refuse = 1;                                   /* one that takes no more */
    run(1 / 60.0, 0);
    CHECK(R.shown == N && R.took > 1.95 && R.took < 2.1 && !g_sound);
    g_refuse = 0;
    g_stuck = 1;                                    /* an output that stopped working */
    run(1 / 60.0, 0);
    CHECK(R.last == N - 1 && R.took < 3.0);
    g_stuck = 0;
    free(g_file.d);
    g_sounds = N + 2;                               /* 0.13 s more sound than pictures: it is heard */
    g_file = make(INDEX | SOUND_LAST);
    run(1 / 60.0, 0);
    CHECK(R.shown == N && g_played == g_put && g_put == (N + 2) * SOUND && R.took > 2.1 && R.took < 2.25);
    free(g_file.d);
    g_sounds = N + 30;                              /* two seconds more: the end does not wait for that */
    g_file = make(INDEX | SOUND_LAST);
    run(1 / 60.0, 0);
    CHECK(R.shown == N && R.took < 2.4);
    free(g_file.d);
    g_sounds = N;
}

int main(int argc, char **argv)
{
    static const int how[] = {
        0, INDEX, INDEX_ABS, SOUND_LAST, INDEX | SOUND_LAST, INDEX_ABS | SOUND_LAST, REC, REC | INDEX,
        TOPDOWN, PALETTE, EMPTY, CRAM, CRAM | INDEX | SOUND_LAST, CRAM | REC, CRAM | PALETTE, CRAM | TOPDOWN
    };
    size_t i;

    for (i = 0; i < sizeof how / sizeof how[0]; i++)
        whole(how[i]);
    quarters();
    {   /* the index spares the walk over the pictures */
        File     f = make(INDEX | SOUND_LAST);
        AviMovie m;
        uint8_t  b[16];
        CHECK(Avi_Open(&m, rd, &f, f.n));
        g_reads = 0;
        CHECK(Avi_ReadSound(&m, b, 16, 1) == 16 && g_reads <= 2 && b[15] == 15 * 13 >> 3);
        free(f.d);
    }
    {   /* a CRAM picture whose width is no multiple of four */
        File     f = make(CRAM);
        AviMovie m;
        CHECK(Avi_Open(&m, rd, &f, f.n));
        for (i = 0; memcmp(f.d + i, "CRAM", 4) != 0; i++) ;
        f.d[i - 12] = 22;
        CHECK(!Avi_Open(&m, rd, &f, f.n));
        f.d[i - 12] = 24; f.d[i - 8] = 10;
        CHECK(!Avi_Open(&m, rd, &f, f.n));
        free(f.d);
    }
    any_cram();
    too_much();
    damaged();
    for (i = 1; i < (size_t)argc; i++)
        damage_real(argv[i]);
    player();
    printf("%d checks, %d failures\n", g_checks, g_failed);
    return g_failed != 0;
}
