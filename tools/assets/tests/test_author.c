/* test_author.c — unit tests for the authoring tools. Synthetic input only.
 * Each parser is also fed every truncation of a good file and a few thousand
 * corrupted copies; built with `make asan`, that is the memory-safety check. */
#include "../src/bsp.h"
#include "../src/facify.h"
#include "../src/image.h"
#include "../src/level.h"
#include "../src/mid2strm.h"
#include "../src/mipgen.h"
#include "../src/seqman.h"
#include "../src/sprclip.h"
#include "../src/formats.h"
#include "../src/tri.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        checks++;                                                              \
        if (!(cond)) {                                                         \
            failures++;                                                        \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                      \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)
#define SECTION(name) printf("== %s\n", name)

static uint32_t rng = 1;
static uint32_t rnd(void) { return rng = rng * 1664525u + 1013904223u, rng >> 8; }

/* --- fuzz driver ---------------------------------------------------------- */

typedef int (*parse_fn)(const uint8_t *d, size_t n);

/* The copy is exactly `n` bytes, so reading one past the end is caught. */
static void fuzz(const char *what, const uint8_t *good, size_t n, parse_fn fn, int copies)
{
    size_t i, step = n > 4000 ? n / 2000 : 1;
    int    k, rejected = 0, cut = 0;
    for (i = 0; i < n; i += step) {
        uint8_t *c = (uint8_t *)malloc(i ? i : 1);
        memcpy(c, good, i);
        rejected += fn(c, i) != 0;
        cut++;
        free(c);
    }
    for (k = 0; k < copies; k++) {
        uint8_t *c = (uint8_t *)malloc(n);
        int      hits = 1 + (int)(rnd() % 6);
        memcpy(c, good, n);
        while (hits-- > 0) {
            static const uint8_t odd[] = { 0, 1, 0x7f, 0x80, 0xff, 0x20, '"', '\n' };
            size_t span = (rnd() & 1) && n > 128 ? 128 : n;     /* headers matter most */
            c[rnd() % span] = (rnd() & 1) ? odd[rnd() % sizeof odd] : (uint8_t)rnd();
        }
        fn(c, n);
        free(c);
    }
    printf("   %s: %d/%d truncations rejected, %d corrupted copies survived\n", what, rejected, cut, copies);
    checks++;
}

/* --- images --------------------------------------------------------------- */

static uint8_t pal[PAL_BYTES];

static void make_pal(void)
{
    int i;
    for (i = 0; i < 256; i++) {               /* 1 repeats black, 255 is white */
        pal[3 * i] = (uint8_t)((i >> 5) * 255 / 7);
        pal[3 * i + 1] = (uint8_t)((i >> 2 & 7) * 255 / 7);
        pal[3 * i + 2] = (uint8_t)((i & 3) * 255 / 3);
    }
    memset(pal, 0, 6);
}

static int p_image(const uint8_t *d, size_t n)
{
    image_t im; tool_err e;
    int r = image_decode(d, n, &im, e);
    if (r == 0) { image_to_palette(&im, pal, 0, -1, e); image_free(&im); }
    return r;
}

static void t_image(void)
{
    uint8_t  px[7 * 5];
    outbuf_t bmp = { 0 }, pcx = { 0 }, tga = { 0 };
    image_t  im;
    tool_err e;
    int      i, k;

    SECTION("images");
    for (i = 0; i < 35; i++) px[i] = (uint8_t)(i < 12 ? 200 : i * 7);
    CHECK(image_encode_bmp(px, 7, 5, pal, &bmp, e) == 0, "bmp: %s", e);
    CHECK(image_encode_pcx(px, 7, 5, pal, &pcx, e) == 0, "pcx: %s", e);
    for (k = 0; k < 2; k++) {
        outbuf_t *o = k ? &pcx : &bmp;
        CHECK(image_decode(o->p, o->n, &im, e) == 0, "decode %d: %s", k, e);
        CHECK(im.w == 7 && im.h == 5 && im.idx && memcmp(im.idx, px, 35) == 0 &&
              memcmp(im.pal, pal, PAL_BYTES) == 0, "image %d does not round-trip", k);
        image_free(&im);
    }
    /* 32-bit RLE TGA, 4x2: a run of 4 red, then 4 literals; last one clear. */
    {
        static const uint8_t head[18] = { 0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 2, 0, 32, 0x28 };
        static const uint8_t body[] = { 0x83, 0, 0, 255, 255,
                                        0x03, 255, 255, 255, 255, 0, 0, 0, 255, 0, 255, 0, 255, 9, 9, 9, 0 };
        ob_put(&tga, head, 18);
        ob_put(&tga, body, sizeof body);
        CHECK(image_decode(tga.p, tga.n, &im, e) == 0, "tga: %s", e);
        CHECK(im.rgba && im.rgba[0] == 255 && im.rgba[1] == 0 && im.rgba[4 * 7 + 3] == 0, "tga pixels");
        CHECK(image_to_palette(&im, pal, 0, 0x00ff00, e) == 0, "%s", e);
        CHECK(im.idx[0] == 0xe0 && im.idx[4] == 255 && im.idx[5] == 1 && im.idx[6] == 0 && im.idx[7] == 0,
              "remap gave %d %d %d %d %d", im.idx[0], im.idx[4], im.idx[5], im.idx[6], im.idx[7]);
        image_free(&im);
    }
    fuzz("BMP", bmp.p, bmp.n, p_image, 3000);
    fuzz("PCX", pcx.p, pcx.n, p_image, 3000);
    fuzz("TGA", tga.p, tga.n, p_image, 3000);
    /* RLE8 BMP */
    {
        static const uint8_t rle[] = { 3, 9, 0, 0, 0, 3, 1, 2, 3, 0, 0, 1 };
        uint8_t  hdr[14 + 40] = { 'B', 'M' };
        outbuf_t o = { 0 };
        hdr[10] = 54 + 8; hdr[14] = 40; hdr[18] = 3; hdr[22] = 2; hdr[26] = 1; hdr[28] = 8;
        hdr[30] = 1; hdr[46] = 2;
        ob_put(&o, hdr, sizeof hdr);
        ob_put(&o, "\1\2\3\0\4\5\6\0", 8);
        ob_put(&o, rle, sizeof rle);
        CHECK(image_decode(o.p, o.n, &im, e) == 0 && im.idx[3] == 9 && im.idx[0] == 1 && im.idx[2] == 3 &&
              im.pal[0] == 3, "RLE8 BMP: %s", e);
        image_free(&im);
        fuzz("BMP RLE8", o.p, o.n, p_image, 3000);
        ob_free(&o);
    }
    ob_free(&bmp); ob_free(&pcx); ob_free(&tga);
}

/* --- textures ------------------------------------------------------------- */

static void t_mipgen(void)
{
    uint8_t      px[16 * 8], half[8 * 4];
    outbuf_t     o = { 0 };
    fmt_result_t r;
    tool_err     e;
    int          i;

    SECTION("mipgen");
    memset(px, 0, sizeof px);
    px[0] = 255;                              /* block 0: white + 3 clear -> white */
    px[2] = 255; px[3] = 1;                   /* block 1: white and black -> grey  */
    px[4] = px[5] = px[20] = px[21] = 1;      /* block 2: black, must not become 0 */
    mip_halve(px, 16, 8, pal, half);
    CHECK(half[0] == 255, "white over clear gave %d", half[0]);
    CHECK(half[1] == pal_nearest(pal, 127, 127, 127), "grey gave %d", half[1]);
    CHECK(half[2] == 1, "black gave %d", half[2]);
    CHECK(half[3] == 0, "clear gave %d", half[3]);
    for (i = 0; i < 128; i++) px[i] = (uint8_t)rnd();
    CHECK(tex_build(px, 16, 8, pal, NULL, &o, e) == 0, "%s", e);
    CHECK(tex_validate(o.p, o.n, &r) == 0, "own .TEX rejected: %s", r.msg);
    CHECK(o.n == 20 + 128 + 32 + 8 + 2, "size %zu", o.n);
    ob_free(&o);
    CHECK(tex_build(px, 12, 8, pal, NULL, &o, e) != 0, "12 wide accepted");
    CHECK(tex_build(px, 16, 4, pal, NULL, &o, e) != 0, "4 high accepted");
    ob_free(&o);
}

/* --- sprites -------------------------------------------------------------- */

static int p_sfd(const uint8_t *d, size_t n)
{
    sfd_t s; tool_err e;
    int r = sfd_decode(d, n, &s, e);
    if (r == 0) sfd_free(&s);
    return r;
}

static int p_clip(const uint8_t *d, size_t n)
{
    sfd_t s; tool_err e;
    int r = sfd_from_script((const char *)d, n, "", pal, 0, -1, &s, e);
    if (r == 0) sfd_free(&s);
    return r;
}

static void t_sprclip(void)
{
    uint8_t  px[16 * 12];
    image_t  im = { 0 };
    sfd_t    s = { 0 }, t;
    outbuf_t o = { 0 }, o2 = { 0 };
    tool_err e;
    int      i;

    SECTION("sprclip");
    memset(px, 0, sizeof px);
    im.w = 16; im.h = 12; im.idx = px;
    px[3 * 16 + 5] = 7; px[4 * 16 + 6] = 8;
    CHECK(sfd_add(&s, &im, 2, 1, 8, 8, 4, 7, 1, e) == 0, "%s", e);
    CHECK(s.f[0].w == 2 && s.f[0].h == 2 && s.f[0].ox == 1 && s.f[0].oy == 5 && s.f[0].px[0] == 7 &&
          s.f[0].px[3] == 8, "trim: %dx%d origin %d,%d", s.f[0].w, s.f[0].h, s.f[0].ox, s.f[0].oy);
    CHECK(sfd_add(&s, &im, 8, 6, 5, 4, 0, 0, 1, e) == 0, "%s", e);
    CHECK(s.f[1].w == 1 && s.f[1].h == 1 && s.f[1].ox == -4 && s.f[1].oy == -3,
          "empty frame: %dx%d origin %d,%d", s.f[1].w, s.f[1].h, s.f[1].ox, s.f[1].oy);
    CHECK(sfd_add(&s, &im, 0, 0, 16, 12, 0, 0, 0, e) == 0 && s.f[2].w == 16, "notrim");
    CHECK(sfd_add(&s, &im, 9, 0, 8, 1, 0, 0, 0, e) != 0, "rectangle outside the image accepted");
    /* marked frame: box (1,1)-(9,8), origin marks at x=4 below and y=6 right */
    for (i = 1; i <= 9; i++) px[16 + i] = px[8 * 16 + i] = 255;
    for (i = 1; i <= 8; i++) px[i * 16 + 1] = px[i * 16 + 9] = 255;
    CHECK(sfd_add_marked(&s, &im, e) != 0, "box without marks accepted");
    px[9 * 16 + 4] = 255; px[6 * 16 + 10] = 255;
    CHECK(sfd_add_marked(&s, &im, e) == 0, "%s", e);
    CHECK(s.n == 4 && s.f[3].w == 2 && s.f[3].h == 2 && s.f[3].ox == -1 && s.f[3].oy == 3,
          "marked: %dx%d origin %d,%d", s.f[3].w, s.f[3].h, s.f[3].ox, s.f[3].oy);
    CHECK(sfd_encode(&s, &o, e) == 0, "%s", e);
    CHECK(sfd_decode(o.p, o.n, &t, e) == 0, "%s", e);
    CHECK(sfd_encode(&t, &o2, e) == 0 && o2.n == o.n && memcmp(o.p, o2.p, o.n) == 0, "round trip");
    fuzz("SFD", o.p, o.n, p_sfd, 5000);
    {
        static const char clip[] = "# c\nimage \"none.bmp\"\nframe 0 0 4 4 1 1\nmarked\n";
        fuzz("clip text", (const uint8_t *)clip, sizeof clip - 1, p_clip, 500);
    }
    sfd_free(&s); sfd_free(&t); ob_free(&o); ob_free(&o2);
}

/* --- sequences ------------------------------------------------------------ */

static const char seqtxt[] =
    "seq 4\n"
    "sound \"swim2\" 5 5 2\nsound \"hum\" 1 2 1\nsound \"HUM\" 1 2 3\n"
    "sheet \"Expl_1\"   # comment\nsheet \"Fx\"\n"
    "anim \"-NIL-\" loop\n  frame default 0 1\n"
    "anim \"boom\" once\n"
    "  frame \"Expl_1\" 0 0.05 sound \"swim2\"\n"
    "  frame Expl_1 1 0.0590000004 flags 0x42 type 9\n"
    "anim \"spin\" loop\n  frame \"fx\" 3 0.1 sound @2\n  frame \"fx\" 4 0.1\n";

static int p_seqtxt(const uint8_t *d, size_t n)
{
    outbuf_t o = { 0 }; tool_err e;
    int r = seq_from_text((const char *)d, n, &o, e);
    ob_free(&o);
    return r;
}

static int p_seq(const uint8_t *d, size_t n)
{
    outbuf_t o = { 0 }; tool_err e;
    int r = seq_to_text(d, n, &o, e);
    ob_free(&o);
    return r;
}

static void t_seqman(void)
{
    static const char *const bad[] = {
        "", "seq 3\n", "seq 4\n", "seq 4\nframe default 0 1\n", "seq 4\nanim \"a\" once\n",
        "seq 4\nanim \"a\" twice\nframe default 0 1\n",
        "seq 4\nanim \"a\" once\nframe \"none\" 0 1\n", "seq 4\nanim \"a\" once\nframe @0 0 1\n",
        "seq 4\nanim \"a\" once\nframe default 0 nan\n", "seq 4\nanim \"a\" once\nframe default -1 1\n",
        "seq 4\nanim \"a\" once\nframe default 0 1 flags 70000\n", "seq 4\nsound \"x\" 1 2\n",
        "seq 4\nsound \"x\" 1 2 256\n", "seq 4\nanim \"a once\nframe default 0 1\n",
        "seq 4\nanim \"a\" once\nframe default 0 1\nanim \"A\" once\nframe default 0 1\n",
    };
    outbuf_t     a = { 0 }, b = { 0 }, c = { 0 };
    fmt_result_t r;
    tool_err     e;
    size_t       i;

    SECTION("seqman");
    CHECK(seq_from_text(seqtxt, sizeof seqtxt - 1, &a, e) == 0, "%s", e);
    CHECK(seq_validate(a.p, a.n, &r) == 0, "own .SEQ rejected: %s", r.msg);
    CHECK(seq_to_text(a.p, a.n, &b, e) == 0, "%s", e);
    CHECK(seq_from_text((const char *)b.p, b.n, &c, e) == 0, "%s", e);
    CHECK(a.n == c.n && memcmp(a.p, c.p, a.n) == 0, "round trip differs");
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        outbuf_t o = { 0 };
        CHECK(seq_from_text(bad[i], strlen(bad[i]), &o, e) != 0, "bad text %zu accepted", i);
        ob_free(&o);
    }
    fuzz("SEQ", a.p, a.n, p_seq, 10000);
    fuzz("SEQ text", (const uint8_t *)seqtxt, sizeof seqtxt - 1, p_seqtxt, 10000);
    ob_free(&a); ob_free(&b); ob_free(&c);
}

/* --- music ---------------------------------------------------------------- */

static int p_mid(const uint8_t *d, size_t n)
{
    outbuf_t o = { 0 }; mds_stats_t st; tool_err e;
    int r = mds_from_midi(d, n, &o, &st, e);
    ob_free(&o);
    return r;
}

static int p_mds(const uint8_t *d, size_t n)
{
    outbuf_t o = { 0 }; tool_err e;
    int r = mds_to_midi(d, n, &o, e);
    ob_free(&o);
    return r;
}

static void t_midi(void)
{
    /* Format 1. Track 0: tempo, SysEx, end. Track 1: running status, a program
     * change after a note, a note-off 200 ticks on (two-byte delta). */
    static const uint8_t mid[] = {
        'M','T','h','d', 0,0,0,6, 0,1, 0,2, 0,96,
        'M','T','r','k', 0,0,0,18,
          0, 0xff,0x51,3, 0x07,0xa1,0x20,  0, 0xf0,2, 1,0xf7,  0, 0xff,0x2f,0, 0, 0,
        'M','T','r','k', 0,0,0,18,
          0, 0x90,60,100,  10, 64,101,  0, 0xc1,5,  0x81,0x48, 0x80,60,64,  0, 0xff,0x2f,
    };
    uint8_t     good[sizeof mid + 1];
    outbuf_t    o = { 0 }, m = { 0 }, o2 = { 0 };
    mds_stats_t st;
    tool_err    e;

    SECTION("mid2strm");
    memcpy(good, mid, sizeof mid);
    good[sizeof mid] = 0;                      /* length byte of the last meta event */
    good[14 + 8 + 18 + 7] = 19;
    CHECK(mds_from_midi(good, sizeof good, &o, &st, e) == 0, "%s", e);
    if (o.n >= 44 + 8 + 5 * 12) {
        const uint8_t *q = o.p + 40;
        CHECK(rd32(o.p + 4) == o.n - 8 && rd32(o.p + 20) == 96 && rd32(o.p + 24) == 4096 &&
              rd32(o.p + 36) == o.n - 40, "chunk headers");
        CHECK(st.events == 5 && st.blocks == 1 && st.ticks == 210 && st.dropped_sysex == 1,
              "stats %u %u %u %u", st.events, st.blocks, st.ticks, st.dropped_sysex);
        CHECK(rd32(q) == 1 && rd32(q + 4) == 0 && rd32(q + 8) == 60, "block header");
        q += 12;
        CHECK(rd32(q) == 0 && rd32(q + 4) == 0xffffffffu && rd32(q + 8) == 0x0107a120u, "tempo");
        CHECK(rd32(q + 20) == 0x00643c90u && rd32(q + 24) == 10 && rd32(q + 32) == 0x00654090u, "notes");
        CHECK(rd32(q + 44) == 0x006505c1u, "program change carries the byte before it: %08x", rd32(q + 44));
        CHECK(rd32(q + 48) == 200 && rd32(q + 56) == 0x00403c80u, "note off");
    } else {
        CHECK(0, "short output, %zu bytes", o.n);
    }
    CHECK(mds_to_midi(o.p, o.n, &m, e) == 0, "%s", e);
    CHECK(mds_from_midi(m.p, m.n, &o2, &st, e) == 0, "%s", e);
    CHECK(o.n == o2.n && memcmp(o.p, o2.p, o.n) == 0, "round trip differs");
    fuzz("MIDI", good, sizeof good, p_mid, 10000);
    fuzz("MDS", o.p, o.n, p_mds, 10000);
    ob_free(&o); ob_free(&m); ob_free(&o2);
}

/* 400 notes need two blocks, the first full at 341 events. */
static void t_blocks(void)
{
    outbuf_t    m = { 0 }, o = { 0 };
    mds_stats_t st;
    tool_err    e;
    int         i;
    ob_put(&m, "MThd\0\0\0\6\0\0\0\1\1\x80MTrk\0\0\6\x44", 22);
    for (i = 0; i < 400; i++) { ob_u8(&m, 1); ob_u8(&m, 0x90); ob_u8(&m, 60); ob_u8(&m, (uint32_t)(i & 127)); }
    ob_put(&m, "\0\xff\x2f\0", 4);
    CHECK(mds_from_midi(m.p, m.n, &o, &st, e) == 0, "%s", e);
    CHECK(st.blocks == 2 && rd32(o.p + 48) == 4092 && rd32(o.p + 52 + 4092) == 341 &&
          rd32(o.p + 56 + 4092) == 59 * 12, "blocks %u, sizes %u", st.blocks, rd32(o.p + 48));
    ob_free(&m); ob_free(&o);
}

/* --- levels --------------------------------------------------------------- */

/* A box of twelve triangles as the 3ds Max exporter writes one: 64 units to a
 * repeat, normals outwards, vertex numbers running on through the file. */
static void ra1_box(outbuf_t *o, int *next, const char *cls, const char *keys, const char *tex,
                    int x0, int y0, int z0, int x1, int y1, int z1)
{
    /* Corner bits are x, y, z; each side counter-clockwise from outside. */
    static const uint8_t side[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    static const int8_t  norm[6][3] = { { 0, 0, -1 }, { 0, 0, 1 }, { 0, -1, 0 }, { 0, 1, 0 }, { -1, 0, 0 }, { 1, 0, 0 } };
    int at[8][3], i, t, k;
    ob_printf(o, "{\r\n    \"classname\" \"%s\"\r\n    \"origin\" \"%d %d %d\"\r\n%s{\r\n"
              "table vertices 8 4 index x y z \r\n", cls, (x0 + x1) / 2, (y0 + y1) / 2, z0, keys);
    for (i = 0; i < 8; i++) {
        at[i][0] = i & 1 ? x1 : x0; at[i][1] = i & 2 ? y1 : y0; at[i][2] = i & 4 ? z1 : z0;
        ob_printf(o, " %d %d %d %d\r\n", *next + i, at[i][0], at[i][1], at[i][2]);
    }
    ob_printf(o, "}\r\n{\r\ntable faces 12 19 index vert0 vert1 vert2 nx ny nz texture smoothing_group ambient_r "
              "ambient_g ambient_b emmisive u0 v0 u1 v1 u2 v2 \r\n");
    for (i = 0; i < 12; i++) {
        const uint8_t *q = side[i / 2];
        int c[3] = { q[0], q[1 + i % 2], q[2 + i % 2] };
        ob_printf(o, " %d %d %d %d %d %d %d %s %d 0.05 0.05 0.05 0", i, *next + c[0], *next + c[1], *next + c[2],
                  norm[i / 2][0], norm[i / 2][1], norm[i / 2][2], tex, 1 << (i / 2));
        for (t = 0; t < 3; t++) {
            const int *a = at[c[t]];
            k = i / 4;                              /* 0 = z, 1 = y, 2 = x sides */
            ob_printf(o, " %g %g", (k == 2 ? a[1] : a[0]) / 64.0, (k == 0 ? a[1] : a[2]) / 64.0);
        }
        ob_printf(o, "\r\n");
    }
    ob_printf(o, "}\r\n}\r\n");
    *next += 8;
}

/* A walled yard with a pillar, a door that is a polyentity, a lamp and a second
 * lamp on a dimmer. `small` keeps only what the parsers need. */
static void ra1_yard(outbuf_t *o, int pillar_shadow, int small)
{
    int n = 0;
    ob_printf(o, "{\r\n    \"classname\" \"maxexport\"\r\n    \"version\" \"3\"\r\n    \"numpoly\" \"7\"\r\n}\r\n");
    ra1_box(o, &n, "world", "", "BRICK", small ? -40 : -512, small ? -40 : -512, -32, small ? 40 : 512, small ? 40 : 512, 0);
    ra1_box(o, &n, "polyentity", "    \"name\" \"door1\"\r\n    \"actortype\" \"slidingdoor\"\r\n    \"speed\" \"200\"\r\n",
            "SKY", -20, 24, 0, 20, 32, 64);
    if (!small) {
        ra1_box(o, &n, "world", "", "BRICK", -512, -544, -32, 512, -512, 160);
        ra1_box(o, &n, "world", "", "BRICK", -512, 512, -32, 512, 544, 160);
        ra1_box(o, &n, "world", "", "BRICK", -544, -544, -32, -512, 544, 160);
        ra1_box(o, &n, "world", "", "BRICK", 512, -544, -32, 544, 544, 160);
        ra1_box(o, &n, "world", pillar_shadow ? "" : "    \"cast_shadows\" \"0\"\r\n", "SKY", 100, -200, 0, 164, -136, 128);
        ra1_box(o, &n, "world", "    \"transparency\" \"8\"\r\n", "SKY", -300, -300, 0, -236, -236, 40);
    }
    ob_printf(o, "{\r\n    \"name\" \"OMNI01\"\r\n    \"classname\" \"thing\"\r\n    \"thingtype\" \"OMNILIGHT\"\r\n"
              "    \"color\" \"0.9 0.8 0.7\"\r\n    \"intensity\" \"0.4\"\r\n    \"attenuation\" \"%s\"\r\n"
              "    \"origin\" \"0 -170 100\"\r\n}\r\n", small ? "100 200" : "300 700");
    ob_printf(o, "{\r\n    \"name\" \"DIM_LAMP\"\r\n    \"classname\" \"thing\"\r\n    \"thingtype\" \"SPOTLIGHT\"\r\n"
              "    \"direction\" \"0 0 -1\"\r\n    \"hotspot\" \"45\"\r\n    \"falloff\" \"100\"\r\n"
              "    \"color\" \"1 0.2 0.2\"\r\n    \"intensity\" \"0.4\"\r\n    \"attenuation\" \"280 400\"\r\n"
              "    \"origin\" \"%s\"\r\n}\r\n", small ? "0 0 90" : "-268 -268 200");
    ob_printf(o, "{\r\n    \"classname\" \"actor\"\r\n    \"actortype\" \"startspot\"\r\n    \"origin\" \"-100 0 0\"\r\n}\r\n");
}

static outbuf_t level_bin;                         /* .rb3 beside the fuzzed .ra3 */

static int p_ra1(const uint8_t *d, size_t n)
{
    static const bsp_opts_t opt;
    outbuf_t o = { 0 }; bsp_stats_t st; tool_err e;
    int r = bsp_build((const char *)d, n, &opt, &o, &st, e);
    ob_free(&o);
    return r;
}

static const facify_opts_t light_opts = { 1000, 0, 512.0f, 1 };

static int p_ra2(const uint8_t *d, size_t n)
{
    level_t lv; facify_stats_t st; tool_err e;
    int r = facify((const char *)d, n, &light_opts, &lv, &st, e);
    if (r == 0) level_free(&lv);
    return r;
}

static int p_ra3(const uint8_t *d, size_t n)
{
    level_t lv; tool_err e;
    int r = ra3_decode((const char *)d, n, level_bin.p, level_bin.n, &lv, e);
    if (r == 0) level_free(&lv);
    return r;
}

static int p_vbm(const uint8_t *d, size_t n)
{
    level_t lv; tool_err e;
    int r = vbm_decode(d, n, &lv, e);
    if (r == 0) level_free(&lv);
    return r;
}

/* .ra1 text to every later stage; 0 when all went well. */
static int compile(const outbuf_t *ra1, outbuf_t *ra2, outbuf_t *ra3, outbuf_t *rb3, outbuf_t *vbm, level_t *lv,
                   bsp_stats_t *bs, facify_stats_t *fs, tool_err e)
{
    static const bsp_opts_t opt;
    level_t again;
    int     r;
    if (bsp_build((const char *)ra1->p, ra1->n, &opt, ra2, bs, e) != 0 ||
        facify((const char *)ra2->p, ra2->n, &light_opts, lv, fs, e) != 0) return -1;
    r = ra3_encode(lv, "x.rb3", ra3, rb3, e);
    if (r == 0) r = ra3_decode((const char *)ra3->p, ra3->n, rb3->p, rb3->n, &again, e);
    if (r == 0) { r = vbm_encode(&again, vbm, e); level_free(&again); }
    return r;
}

static long floor_light(const level_t *lv)
{
    long sum = 0;
    int  i, k;
    for (i = 0; i < lv->nface; i++)
        for (k = 0; lv->face[i].flags & LV_FF_FLOOR && k < lv->face[i].su * lv->face[i].sv; k++) sum += lv->face[i].light[k];
    return sum;
}

static void t_level(void)
{
    static const char *const bad[] = {
        "", "{\n", "{\n}\n", "{\n\"classname\" \"maxexport\"\n\"version\" \"2\"\n}\n",
        "{\n\"classname\" \"maxexport\"\n\"version\" \"3\"\n}\n",
        "{\n\"classname\" \"maxexport\"\n\"version\" \"3\"\n}\n{\n\"classname\" \"world\"\n{\ntable vertices 2 1 x\n 1\n}\n}\n",
    };
    outbuf_t       a = { 0 }, b = { 0 }, c = { 0 }, d = { 0 }, v = { 0 }, x = { 0 }, y = { 0 };
    level_t        lv, shade, back;
    bsp_stats_t    bs;
    facify_stats_t fs;
    fmt_result_t   r;
    tool_err       e = "";
    int            i, j, lit = 0, noclip = 0;
    long           with, without;

    SECTION("levels");
    ra1_yard(&a, 1, 0);
    CHECK(compile(&a, &b, &c, &d, &v, &lv, &bs, &fs, e) == 0, "%s", e);
    if (failures) return;
    CHECK(bs.read == 96 && bs.polyentities == 1 && bs.down == 14 && bs.bad == 0, "bsp: %d read, %d down, %d bad", bs.read, bs.down, bs.bad);
    CHECK(vbm_validate(v.p, v.n, &r) == 0, "own .VBM rejected: %s", r.msg);
    CHECK(lv.nactor == 2 && lv.actor[0].poly == 0 && lv.actor[1].poly == -1 && lv.poly[0].count == 6,
          "%d actors, door has %d faces", lv.nactor, lv.poly[0].count);
    CHECK(lv.nkv == 4 && strcmp(lv.kv[0].key, "name") == 0 && strcmp(lv.kv[3].value, "startspot") == 0, "%d pairs", lv.nkv);
    CHECK(lv.ndimmer == 1 && strcmp(lv.dimmer[0].name, "DIM_LAMP") == 0 && lv.ndimmap > 0, "%d dimmer maps", lv.ndimmap);
    CHECK(lv.node[0].faces_below == lv.poly[0].first, "%d faces in the tree, objects start at %d", lv.node[0].faces_below, lv.poly[0].first);
    for (i = 0; i < lv.nface; i++) {
        const lv_face_t *f = &lv.face[i];
        const float *p = lv.plane[f->plane].n;
        lit += f->su > 0;
        noclip += (f->flags & 0x800u) != 0;
        for (j = 0; j < f->nv; j++) {
            const float *q = lv.vert[f->v[j]];
            double off = (double)p[0] * q[0] + (double)p[1] * q[1] + (double)p[2] * q[2] - lv.plane[f->plane].d;
            if (off > 1.0 || off < -1.0) break;
        }
        CHECK(j == f->nv, "face %d leaves its plane", i);
        CHECK(f->su * f->sv <= 1000, "face %d has a %dx%d light map", i, f->su, f->sv);
    }
    CHECK(lit == lv.nface, "%d of %d faces lit", lit, lv.nface);
    CHECK(noclip == 5, "%d faces carry the entity's transparency", noclip);
    with = floor_light(&lv);
    ra1_yard(&x, 0, 0);
    {
        outbuf_t b2 = { 0 }, c2 = { 0 }, d2 = { 0 }, v2 = { 0 };
        CHECK(compile(&x, &b2, &c2, &d2, &v2, &shade, &bs, &fs, e) == 0, "%s", e);
        without = floor_light(&shade);
        CHECK(with < without, "the pillar throws no shadow: %ld, %ld", with, without);
        level_free(&shade);
        ob_free(&b2); ob_free(&c2); ob_free(&d2); ob_free(&v2);
    }
    CHECK(vbm_decode(v.p, v.n, &back, e) == 0, "%s", e);
    CHECK(vbm_encode(&back, &y, e) == 0 && y.n == v.n && memcmp(y.p, v.p, v.n) == 0, ".VBM round trip differs");
    level_free(&back);
    level_free(&lv);
    for (i = 0; i < (int)(sizeof bad / sizeof bad[0]); i++)
        CHECK(p_ra1((const uint8_t *)bad[i], strlen(bad[i])) != 0, "bad .ra1 %d accepted", i);

    a.n = b.n = c.n = d.n = v.n = 0;
    ra1_yard(&a, 1, 1);
    CHECK(compile(&a, &b, &c, &d, &v, &lv, &bs, &fs, e) == 0, "%s", e);
    level_free(&lv);
    level_bin = d;
    fuzz(".ra1", a.p, a.n, p_ra1, 2000);
    fuzz(".ra2", b.p, b.n, p_ra2, 2000);
    fuzz(".ra3", c.p, c.n, p_ra3, 4000);
    fuzz("VBM", v.p, v.n, p_vbm, 10000);
    level_bin.n /= 2;                              /* a .rb3 cut short */
    CHECK(p_ra3(c.p, c.n) != 0, "a short .rb3 is accepted");
    ob_free(&a); ob_free(&b); ob_free(&c); ob_free(&d); ob_free(&v); ob_free(&x); ob_free(&y);
}

/* --- fixtures: made-up inputs for tests/run_author_tests.sh ---------------- */

static int put_file(const char *dir, const char *name, const outbuf_t *o)
{
    char     path[1024];
    tool_err e;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (file_write(path, o->p, o->n, e) == 0) return 0;
    fprintf(stderr, "%s\n", e);
    return -1;
}

static int fixtures(const char *dir)
{
    static uint8_t px[128 * 64];
    outbuf_t o = { 0 };
    tool_err e;
    int      i, x, y, bad = 0;

    for (i = 0; i < 128 * 64; i++) {
        x = i & 127; y = i >> 7;
        px[i] = (uint8_t)(((x >> 4) ^ (y >> 4)) & 1 ? 0x49 + (x & 7) : 0x92 + (y & 3));
    }
    bad |= image_encode_bmp(px, 128, 64, pal, &o, e) || put_file(dir, "brick.bmp", &o);
    o.n = 0;
    ob_put(&o, "\0\0\2\0\0\0\0\0\0\0\0\0\x40\0\x20\0\x18\x20", 18);  /* 64x32 true colour */
    for (i = 0; i < 64 * 32; i++) { ob_u8(&o, (uint32_t)(i & 63) * 4); ob_u8(&o, (uint32_t)(i >> 6) * 8); ob_u8(&o, 90); }
    bad |= put_file(dir, "sky.tga", &o);
    o.n = 0;
    memset(px, 0, sizeof px);                  /* two discs on a clear ground */
    for (i = 0; i < 64 * 32; i++) {
        x = i & 31; y = i >> 6;
        if ((x - 15) * (x - 15) + (y - 15) * (y - 15) < ((i & 32) ? 150 : 100)) px[i] = (uint8_t)(0xe0 + (y >> 3));
    }
    bad |= image_encode_pcx(px, 64, 32, pal, &o, e) || put_file(dir, "ball.pcx", &o);
    o.n = 0;
    ob_printf(&o, "image \"ball.pcx\"\nframe 0 0 32 32 15 31\nframe 32 0 32 32 15 31\n");
    bad |= put_file(dir, "ball.txt", &o);
    o.n = 0;
    ob_printf(&o, "seq 4\nsound \"boing\" 5 2 0\nsheet \"ball\"\nanim \"-NIL-\" loop\n"
              "  frame default 0 1\nanim \"bounce\" loop\n  frame \"ball\" 0 0.1 sound \"boing\"\n"
              "  frame \"ball\" 1 0.1\n");
    bad |= put_file(dir, "anims.txt", &o);
    o.n = 0;
    ob_put(&o, "MThd\0\0\0\6\0\0\0\1\0\x60MTrk\0\0\0\x44", 22);
    for (i = 0; i < 8; i++) {
        ob_u8(&o, 0); ob_u8(&o, 0x90); ob_u8(&o, 60 + 2 * (uint32_t)i); ob_u8(&o, 100);
        ob_u8(&o, 48); ob_u8(&o, 0x80); ob_u8(&o, 60 + 2 * (uint32_t)i); ob_u8(&o, 64);
    }
    ob_put(&o, "\0\xff\x2f\0", 4);
    bad |= put_file(dir, "tune.mid", &o);
    o.n = 0;
    ob_put(&o, pal, PAL_BYTES);
    bad |= put_file(dir, "game.pal", &o);
    o.n = 0;
    ra1_yard(&o, 1, 0);
    bad |= put_file(dir, "yard.ra1", &o);
    ob_free(&o);
    return bad != 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--fixtures") == 0) { make_pal(); return fixtures(argv[2]); }
    printf("authoring tool tests (synthetic, no game assets)\n");
    make_pal();
    t_image();
    t_mipgen();
    t_sprclip();
    t_seqman();
    t_midi();
    t_blocks();
    t_level();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
