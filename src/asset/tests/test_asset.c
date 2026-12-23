/*
 * test_asset.c — asset-less unit tests for libasset (src/asset).
 *
 * Everything here is synthetic: archives are assembled in memory with the same
 * layout the writer produces, so the suite runs with no game content
 * (PROJECT-SPEC §0.3). The real-archive oracle lives in
 * src/engine/resource/tests/ — it drives the engine's RES subsystem against a
 * user-supplied .VPK and compares against tools/assets/build/vpktool.
 *
 * The test harness itself may use stdio and malloc; the library under test may
 * not (see `make check-core`).
 *
 * Provenance: original.
 */
#include "vpk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
static int failures;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        checks++;                                                              \
        if (!(cond)) {                                                         \
            failures++;                                                        \
            printf("  FAIL %s:%d ", __FILE__, __LINE__);                       \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)

static void section(const char *name) { printf("== %s\n", name); }

/* --- deterministic PRNG (own LCG, not libc rand) --------------------------- */

static uint32_t rng_state = 1u;

static uint32_t rnd(void)
{
    rng_state = rng_state * 1103515245u + 12345u;
    return (rng_state >> 8) & 0x7fffffffu;
}

/* --- growable byte buffer -------------------------------------------------- */

typedef struct {
    uint8_t *b;
    size_t   n, cap;
} img_t;

static void img_init(img_t *x) { x->b = NULL; x->n = x->cap = 0; }
static void img_free(img_t *x) { free(x->b); img_init(x); }

static void img_put(img_t *x, const void *p, size_t n)
{
    if (x->n + n > x->cap) {
        size_t ncap = x->cap ? x->cap * 2 : 4096;
        while (ncap < x->n + n) ncap *= 2;
        x->b = (uint8_t *)realloc(x->b, ncap);
        x->cap = ncap;
    }
    memcpy(x->b + x->n, p, n);
    x->n += n;
}

static void img_bytes(img_t *x, uint8_t v, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) img_put(x, &v, 1);
}

static void img_u32(img_t *x, uint32_t v)
{
    uint8_t t[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16),
                     (uint8_t)(v >> 24) };
    img_put(x, t, 4);
}

/* Exactly VPK_HEADER_SIZE bytes, laid out as packheader_t. */
static void img_header(img_t *x, uint32_t dirpos, uint32_t dirlen, int compression)
{
    img_bytes(x, 0, VPK_TITLE_SIZE);
    img_bytes(x, 0x1A, 1);
    img_put(x, "VPK", 3);
    img_bytes(x, 1, 1);                          /* versionMajor */
    img_bytes(x, (uint8_t)(compression ? 1 : 0), 1);
    img_u32(x, dirpos);
    img_u32(x, dirlen);
}

/* `s` NUL-padded out to the 55-byte index name field. */
static void img_name(img_t *x, const char *s)
{
    size_t l = strlen(s);
    img_put(x, s, l);
    img_bytes(x, 0, VPK_MAXNAME - l);
}

static void img_record(img_t *x, const char *name, uint8_t ctype,
                       uint32_t pos, uint32_t len)
{
    vpk_entry_t e;
    uint8_t rec[VPK_INDEX_SIZE];
    memset(&e, 0, sizeof(e));
    strcpy(e.name, name);
    e.compresstype = ctype;
    e.filepos = (int32_t)pos;
    e.filelen = (int32_t)len;
    vpk_index_record_write(rec, &e);
    img_put(x, rec, VPK_INDEX_SIZE);
}

/* --- RLE codec ------------------------------------------------------------- */

static void t_rle_roundtrip(void)
{
    static const struct {
        const char *what;
        int mode;   /* 0 zeros, 1 random, 2 long runs, 3 alternating, 4 text */
        size_t len;
    } cases[] = {
        { "zeros 4096",       0, 4096  },
        { "zeros 65536",      0, 65536 },
        { "random 4096",      1, 4096  },
        { "random 65535",     1, 65535 },
        { "runs 20000",       2, 20000 },
        { "alternating 9999", 3, 9999  },
        { "text-ish 5000",    4, 5000  },
        { "single byte",      1, 1     },
        { "two bytes",        1, 2     }
    };
    size_t c;

    section("RLE round-trip");
    for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        size_t len = cases[c].len;
        uint8_t *in = (uint8_t *)malloc(len);
        uint8_t *comp = (uint8_t *)malloc(2 * len + 16);
        uint8_t *back = (uint8_t *)malloc(len);
        size_t csz;
        long dsz;
        size_t i;

        for (i = 0; i < len; i++) {
            switch (cases[c].mode) {
            case 0: in[i] = 0; break;
            case 1: in[i] = (uint8_t)rnd(); break;
            case 2: in[i] = (uint8_t)((i / 37) & 0xff); break;
            case 3: in[i] = (uint8_t)((i & 1) ? 0x5a : 0xa5); break;
            default: in[i] = (uint8_t)('a' + (rnd() % 26)); break;
            }
        }
        csz = vpk_rle_compress(in, len, comp, 2 * len + 16);
        CHECK(csz > 0, "%s: compress returned 0", cases[c].what);
        CHECK(vpk_rle_decompressed_size(comp, csz) == (long)len,
              "%s: size query != %zu", cases[c].what, len);
        dsz = vpk_rle_decompress(comp, csz, back, len);
        CHECK(dsz == (long)len, "%s: decompress %ld != %zu", cases[c].what, dsz, len);
        CHECK(dsz == (long)len && memcmp(in, back, len) == 0,
              "%s: round-trip mismatch", cases[c].what);
        free(in); free(comp); free(back);
    }

    /* The writer's gate is ">25 % savings" (vpack-writer.md §4); incompressible
     * input must still round-trip even though the writer would store it. */
    {
        uint8_t in[256], comp[1024], back[256];
        size_t i, csz;
        for (i = 0; i < sizeof(in); i++) in[i] = (uint8_t)rnd();
        csz = vpk_rle_compress(in, sizeof(in), comp, sizeof(comp));
        CHECK(csz > 0, "incompressible input did not encode");
        CHECK(vpk_rle_decompress(comp, csz, back, sizeof(back)) == (long)sizeof(in),
              "incompressible round-trip failed");
        CHECK(memcmp(in, back, sizeof(in)) == 0, "incompressible payload differs");
    }
}

static void t_rle_rejections(void)
{
    uint8_t good[64];
    uint8_t out[128];
    size_t badlen;
    size_t i;

    section("RLE rejection rules");
    /* A well-formed stream: sentinel 0, 10 literals of 'x', terminator. */
    memset(good, 0, sizeof(good));
    good[0] = 0; good[1] = 1;
    good[2] = 10;
    for (i = 0; i < 10; i++) good[6 + i] = 'x';
    good[16] = VPK_RLE_TERMINATOR;
    badlen = 17;

    CHECK(vpk_rle_decompress(good, badlen, out, sizeof(out)) == 10,
          "well-formed stream was rejected");

    /* sentinel must be 0..7 (resource-layer.md §6.1: `if (sentinel >= 8) return 0`). */
    good[0] = 8;
    CHECK(vpk_rle_decompress(good, badlen, out, sizeof(out)) < 0,
          "sentinel 8 was accepted");
    good[0] = 0;

    /* marker byte must be 1. */
    good[1] = 2;
    CHECK(vpk_rle_decompress(good, badlen, out, sizeof(out)) < 0,
          "marker 2 was accepted");
    good[1] = 1;

    /* output capacity smaller than the declared size. */
    CHECK(vpk_rle_decompress(good, badlen, out, 9) < 0,
          "undersized output was accepted");

    /* missing terminator. */
    good[16] = 'z';
    CHECK(vpk_rle_decompress(good, badlen, out, sizeof(out)) < 0,
          "missing terminator was accepted");
    good[16] = VPK_RLE_TERMINATOR;

    /* truncated token stream: cut off mid-literal. */
    CHECK(vpk_rle_decompress(good, 10, out, sizeof(out)) < 0,
          "truncated stream was accepted");

    /* Sentinel 4 occurs in 76 shipped entries and must decode
     * (vpack-writer.md §5.5) — the reader must not "fix" it away. */
    {
        uint8_t s4[6 + 8 + 1];
        memset(s4, 0, sizeof(s4));
        s4[0] = 4; s4[1] = 1;
        s4[2] = 8;
        for (i = 0; i < 8; i++) s4[6 + i] = (uint8_t)(0x40 + i); /* bucket 2 */
        s4[6 + 8] = VPK_RLE_TERMINATOR;
        CHECK(vpk_rle_decompress(s4, sizeof(s4), out, sizeof(out)) == 8,
              "sentinel 4 stream was rejected");
    }

    /* Output-driven terminator test: bytes stored after 0x97 are ignored
     * (parity-harness finding #1). */
    {
        uint8_t trail[64];
        memcpy(trail, good, badlen);
        trail[badlen] = 0xAA;
        trail[badlen + 1] = 0xBB;
        CHECK(vpk_rle_decompress(trail, badlen + 2, out, sizeof(out)) == 10,
              "trailing bytes after the terminator were rejected");
    }

    /* compress() refuses empty input, which its own decoder cannot round-trip. */
    {
        uint8_t one = 0x11;
        CHECK(vpk_rle_compress(&one, 0, out, sizeof(out)) == 0,
              "empty input was compressed");
    }
}

/* The worked examples of research/notes/formats/rle-codec.md: the exact bytes of
 * the encoder, and the same bytes decoded. `pad` further copies of the last data
 * byte are appended to the data. */
static void t_rle_examples(void)
{
    static const struct {
        size_t  len, pad, clen;
        uint8_t data[12], stream[20];
    } ex[] = {
        { 4, 0, 13, {0x41,0x42,0x43,0x43}, {0,1,4,0,0,0, 0,0,0x41,0x42,2,0x43,0x97} },
        { 1, 0, 8, {0}, {1,1,1,0,0,0, 0,0x97} },
        { 8, 0, 16, {0,0x20,0x40,0x60,0x80,0xA0,0xC0,0xE0},
          {0,1,8,0,0,0, 1,0,0x20,0x40,0x60,0x80,0xA0,0xC0,0xE0,0x97} },
        { 9, 2, 18, {0,0x20,0x40,0x60,0x80,0xA0,0xC0,0xE0,0},
          {1,1,11,0,0,0, 0,0x21,0x20,0x40,0x60,0x80,0xA0,0xC0,0xE0,0x23,0,0x97} },
        { 1, 31, 12, {0x41}, {0,1,32,0,0,0, 0,0,0x1F,0x41,0x41,0x97} },
        { 1, 39, 13, {0x41}, {0,1,40,0,0,0, 0,0,0x1F,0x41,9,0x41,0x97} },
        { 1, 0, 10, {0x97}, {0,1,1,0,0,0, 0,0,0x97,0x97} },
        { 8, 22, 16, {0,0x20,0x40,0x60,0xA0,0xC0,0xE0,0x41},
          {4,1,30,0,0,0, 0,0x20,0x40,0x60,0xA0,0xC0,0xE0,0x97,0x41,0x97} },
    };
    /* A run of 0 copies in the middle; runs that end past the declared size. */
    static const uint8_t zero_run[] = {0,1,3,0,0,0, 0,0x41,2,0x42,0x43,0x97};
    static const uint8_t too_long[] = {0,1,3,0,0,0, 4,0x41,0x97,0x97};
    static const uint8_t no_value[] = {0,1,3,0,0,0, 3};
    static const uint8_t none[] = {0,1,0,0,0,0,0x97};
    uint8_t data[64], out[64];
    size_t i, n, cap;

    section("RLE worked examples");
    for (i = 0; i < sizeof(ex) / sizeof(ex[0]); i++) {
        n = ex[i].len + ex[i].pad;
        memcpy(data, ex[i].data, ex[i].len);
        memset(data + ex[i].len, ex[i].data[ex[i].len - 1], ex[i].pad);
        CHECK(vpk_rle_compress(data, n, out, sizeof(out)) == ex[i].clen &&
              memcmp(out, ex[i].stream, ex[i].clen) == 0, "example %zu: stream differs", i);
        for (cap = 0; cap < ex[i].clen; cap++) {
            CHECK(vpk_rle_compress(data, n, out, cap) == 0, "example %zu: fits in %zu", i, cap);
        }
        CHECK(vpk_rle_decompress(ex[i].stream, ex[i].clen, out, n) == (long)n &&
              memcmp(out, data, n) == 0, "example %zu: decoded data differs", i);
    }
    CHECK(vpk_rle_decompress(zero_run, sizeof(zero_run), out, 3) == 3 &&
          memcmp(out, "BBC", 3) == 0, "run of 0 copies");
    out[3] = 0x5A;
    CHECK(vpk_rle_decompress(too_long, sizeof(too_long), out, sizeof(out)) < 0 &&
          out[3] == 0x5A, "run past the declared size");
    CHECK(vpk_rle_decompress(no_value, sizeof(no_value), out, sizeof(out)) < 0, "run without value");
    CHECK(vpk_rle_decompress(none, sizeof(none), out, 0) == 0, "declared size 0");
}

static void t_ext_and_normalize(void)
{
    char out[64];

    section("extension gate and name normalisation");
    CHECK(vpk_ext_is_compressible("TEXTURES\\ACID01.TEX"), ".TEX not compressible");
    CHECK(vpk_ext_is_compressible("sprites\\a.sfd"), "lowercase .sfd not compressible");
    CHECK(!vpk_ext_is_compressible("MAPS\\COMPANY.VBM"), ".VBM is compressible");
    CHECK(!vpk_ext_is_compressible("SOUNDS\\A.WAV"), ".WAV is compressible");
    CHECK(!vpk_ext_is_compressible("NOEXT"), "extensionless name is compressible");

    vpk_normalize_name("textures/acid01.tex", out, sizeof(out));
    CHECK(strcmp(out, "TEXTURES\\ACID01.TEX") == 0, "normalise gave '%s'", out);
    vpk_normalize_name("Anims.Seq", out, sizeof(out));
    CHECK(strcmp(out, "ANIMS.SEQ") == 0, "normalise gave '%s'", out);
    out[0] = 'Z';
    vpk_normalize_name("", out, sizeof(out));
    CHECK(out[0] == '\0', "empty input did not produce an empty result");
}

/* --- synthetic archive -----------------------------------------------------
 * A four-entry pack: two compressed (the .SFD/.TEX allowlist) and two stored,
 * with zero padding between the payload area and the index, exactly as the
 * original writer lays it out (vpack-writer.md §1: packDirPos - sum(filelen)
 * == 48).
 *
 * Two buffers are produced, because that is what the API consumes:
 *   file  — the whole archive as it sits on disk: [header][payloads][index].
 *           This is the window vpk_entry_data() slices blobs out of.
 *   image — the [header][index] image vpk_parse_index() parses. The engine
 *           assembles exactly this (the two regions are not adjacent on disk),
 *           so the test exercises the same path the engine takes. */
#define PACK_ZEROS   8192
#define PACK_SEQLEN  100

static void build_pack(img_t *file, img_t *image)
{
    uint8_t zeros[PACK_ZEROS];
    uint8_t comp0[2 * PACK_ZEROS + 16];
    uint8_t comp3[2 * PACK_SEQLEN + 16];
    size_t c0, c3;
    uint32_t p0, p1, p2, p3, dirpos;

    memset(zeros, 0, sizeof(zeros));
    c0 = vpk_rle_compress(zeros, PACK_ZEROS, comp0, sizeof(comp0));
    c3 = vpk_rle_compress(zeros, PACK_SEQLEN, comp3, sizeof(comp3));

    img_init(file);
    img_header(file, 0, 4 * VPK_INDEX_SIZE, 1);

    p0 = (uint32_t)file->n; img_put(file, comp0, c0); /* SPRITES\ZERO.SFD RLE */
    p1 = (uint32_t)file->n; img_bytes(file, 0xA5, 64); /* SOUNDS\A.WAV     raw */
    p2 = (uint32_t)file->n; img_bytes(file, 0x5A, 32); /* MAPS\A.VBM       raw */
    p3 = (uint32_t)file->n; img_put(file, comp3, c3);  /* ANIMS.SEQ        RLE */

    dirpos = (uint32_t)file->n; /* == 48 + sum(filelen): zero padding */
    file->b[40] = (uint8_t)dirpos;
    file->b[41] = (uint8_t)(dirpos >> 8);
    file->b[42] = (uint8_t)(dirpos >> 16);
    file->b[43] = (uint8_t)(dirpos >> 24);

    img_record(file, "SPRITES\\ZERO.SFD", 1, p0, (uint32_t)c0);
    img_record(file, "SOUNDS\\A.WAV",     0, p1, 64);
    img_record(file, "MAPS\\A.VBM",      0, p2, 32);
    img_record(file, "ANIMS.SEQ",        1, p3, (uint32_t)c3);

    img_init(image);
    img_put(image, file->b, VPK_HEADER_SIZE);
    img_put(image, file->b + dirpos, 4 * VPK_INDEX_SIZE);
}

static void t_header(void)
{
    vpk_header_t h;
    img_t x;

    section("header parse");
    img_init(&x);
    img_header(&x, 48, 64, 1);
    CHECK(vpk_parse_header(x.b, x.n, &h) == VPK_OK, "valid header rejected");
    CHECK(memcmp(h.marker, "VPK", 3) == 0, "marker not 'VPK'");
    CHECK(h.oneahex == 0x1A, "oneahex != 0x1A");
    CHECK(h.versionMajor == 1, "versionMajor != 1");
    CHECK(h.packDirPos == 48 && h.packDirLen == 64, "dir pos/len wrong");

    CHECK(vpk_parse_header(x.b, VPK_HEADER_SIZE - 1, &h) == VPK_ERR_SHORT,
          "short header accepted");
    x.b[35] = 'X';
    CHECK(vpk_parse_header(x.b, x.n, &h) == VPK_ERR_MARKER, "bad marker accepted");
    img_free(&x);

    /* versionMajor is not checked by the game reader (resource-layer.md §7), so
     * a v2 header still parses; the warning is advisory. */
    img_init(&x);
    img_header(&x, 48, 64, 0);
    x.b[38] = 2;
    CHECK(vpk_parse_header(x.b, x.n, &h) == VPK_OK, "version 2 header rejected");
    img_free(&x);

    /* writer round-trip */
    {
        uint8_t raw[VPK_HEADER_SIZE];
        vpk_header_t h2;
        memset(&h, 0, sizeof(h));
        memcpy(h.title, "Pack File", 9);
        h.oneahex = 0x1A;
        memcpy(h.marker, "VPK", 3);
        h.versionMajor = VPK_VERSION;
        h.compression = 1;
        h.packDirPos = 1234;
        h.packDirLen = 512;
        vpk_header_write(raw, &h);
        CHECK(vpk_parse_header(raw, sizeof(raw), &h2) == VPK_OK,
              "written header did not re-parse");
        CHECK(h2.packDirPos == 1234 && h2.packDirLen == 512,
              "header round-trip lost dir pos/len");
        CHECK(memcmp(h2.title, "Pack File", 9) == 0, "header round-trip lost title");
    }
}

static void t_index(void)
{
    img_t x, im;
    vpk_archive_t a;
    vpk_entry_t e;
    int st;

    section("index parse and lookup");
    build_pack(&x, &im);

    /* the writer's zero-padding rule (vpack-writer.md §1) */
    {
        uint32_t sum = 0, dirpos;
        uint32_t i;
        vpk_archive_t pre;
        CHECK(vpk_parse_index(im.b, im.n, &pre) == VPK_OK, "pack rejected");
        dirpos = pre.hdr.packDirPos;
        for (i = 0; i < pre.count; i++) {
            vpk_index_record_parse(vpk_archive_record(&pre, i), &e);
            sum += (uint32_t)e.filelen;
        }
        CHECK(dirpos - sum == VPK_HEADER_SIZE,
              "packDirPos(%u) - sum(filelen)(%u) != 48", dirpos, sum);
    }

    st = vpk_parse_index(im.b, im.n, &a);
    CHECK(st == VPK_OK, "valid index rejected: %s", vpk_status_text(st));
    CHECK(a.count == 4, "entry count %u != 4", a.count);
    CHECK(a.warn_oneahex == 0 && a.warn_version == 0, "clean pack flagged warnings");
    CHECK(a.index == im.b + VPK_HEADER_SIZE, "index is not a view into the image");

    CHECK(vpk_archive_find(&a, "ANIMS.SEQ", &e) == VPK_OK, "ANIMS.SEQ not found");
    CHECK(e.compresstype == 1, "ANIMS.SEQ compresstype %u", e.compresstype);
    CHECK(vpk_archive_find(&a, "anims/seq", &e) != VPK_OK,
          "'anims/seq' (wrong name) matched");
    CHECK(vpk_archive_find(&a, "sprites/zero.sfd", &e) == VPK_OK,
          "lowercase + '/' lookup failed");
    CHECK(strcmp(e.name, "SPRITES\\ZERO.SFD") == 0, "parsed name '%s'", e.name);
    CHECK(vpk_archive_find(&a, "NOPE.TEX", NULL) == VPK_ERR_NOTFOUND,
          "missing name did not report NOTFOUND");
    CHECK(vpk_archive_find(&a, "", NULL) == VPK_ERR_ARG, "empty name did not report ARG");

    /* record parse / write round-trip */
    {
        uint8_t rec[VPK_INDEX_SIZE];
        vpk_entry_t e2;
        vpk_index_record_parse(vpk_archive_record(&a, 1), &e2);
        CHECK(strcmp(e2.name, "SOUNDS\\A.WAV") == 0, "record 1 name '%s'", e2.name);
        CHECK(e2.filelen == 64 && e2.compresstype == 0, "record 1 fields wrong");
        vpk_index_record_write(rec, &e2);
        vpk_index_record_parse(rec, &e);
        CHECK(strcmp(e.name, e2.name) == 0 && e.filepos == e2.filepos &&
              e.filelen == e2.filelen && e.compresstype == e2.compresstype,
              "record write/parse round-trip lost data");
        /* the raw record is exactly 64 bytes with the name NUL-padded */
        CHECK(rec[55] == 0 && rec[56] == (uint8_t)e2.filepos, "raw record layout wrong");
    }
    CHECK(vpk_archive_record(&a, 4) == NULL, "out-of-range record returned");
    img_free(&x);
    img_free(&im);

    /* packDirLen not a multiple of 64. */
    img_init(&x);
    img_header(&x, 48, 100, 1);
    img_bytes(&x, 0, 100);
    CHECK(vpk_parse_index(x.b, x.n, &a) == VPK_ERR_DIRLEN, "odd packDirLen accepted");
    img_free(&x);

    /* index claims more records than the image holds. */
    img_init(&x);
    img_header(&x, 48, 128, 1);
    img_bytes(&x, 0, 64);
    CHECK(vpk_parse_index(x.b, x.n, &a) == VPK_ERR_SHORT, "truncated index accepted");
    img_free(&x);

    /* name not NUL-terminated inside 55 bytes (header + index image). */
    img_init(&x);
    img_header(&x, 48, 64, 0);
    img_bytes(&x, 'B', VPK_MAXNAME);
    img_bytes(&x, 0, 1); img_u32(&x, 48); img_u32(&x, 8);
    CHECK(vpk_parse_index(x.b, x.n, &a) == VPK_ERR_NAME, "unterminated name accepted");
    img_free(&x);

    /* negative filepos. */
    img_init(&x);
    img_header(&x, 48, 64, 0);
    img_name(&x, "A.TXT");
    img_bytes(&x, 0, 1); img_u32(&x, 0xFFFFFFFFu); img_u32(&x, 4);
    CHECK(vpk_parse_index(x.b, x.n, &a) == VPK_ERR_RANGE, "negative filepos accepted");
    img_free(&x);

    /* negative filelen. */
    img_init(&x);
    img_header(&x, 48, 64, 0);
    img_name(&x, "A.TXT");
    img_bytes(&x, 0, 1); img_u32(&x, 48); img_u32(&x, 0xFFFFFFFFu);
    CHECK(vpk_parse_index(x.b, x.n, &a) == VPK_ERR_RANGE, "negative filelen accepted");
    img_free(&x);

    /* the same image with a sane record parses — the two rejections above must
     * be about the field they name, not about the fixture. */
    img_init(&x);
    img_header(&x, 48, 64, 0);
    img_name(&x, "A.TXT");
    img_bytes(&x, 0, 1); img_u32(&x, 48); img_u32(&x, 8);
    CHECK(vpk_parse_index(x.b, x.n, &a) == VPK_OK, "sane single-record image rejected");
    img_free(&x);

    /* zero-length index. */
    img_init(&x);
    img_header(&x, 48, 0, 0);
    CHECK(vpk_parse_index(x.b, x.n, &a) == VPK_ERR_DIRLEN, "empty index accepted");
    img_free(&x);
}

static void t_entry_data(void)
{
    img_t x, im;
    vpk_archive_t a;
    vpk_entry_t e;
    uint8_t out[PACK_ZEROS + 64];
    long n;

    section("entry payload decode");
    build_pack(&x, &im);
    CHECK(vpk_parse_index(im.b, im.n, &a) == VPK_OK, "pack rejected");

    /* stored entry: straight copy */
    CHECK(vpk_archive_find(&a, "SOUNDS\\A.WAV", &e) == VPK_OK, "A.WAV missing");
    CHECK(vpk_entry_uncompressed_size(x.b, x.n, &e) == 64, "stored size wrong");
    n = vpk_entry_data(x.b, x.n, &e, out, sizeof(out));
    CHECK(n == 64, "stored decode gave %ld", n);
    {
        long i;
        for (i = 0; i < n; i++) if (out[i] != 0xA5) break;
        CHECK(i == n, "stored payload bytes wrong");
    }

    /* compressed entry: two-pass contract — size first, then fill
     * (resource-layer.md §4.5 / §8.6). */
    CHECK(vpk_archive_find(&a, "SPRITES\\ZERO.SFD", &e) == VPK_OK, "ZERO.SFD missing");
    n = vpk_entry_uncompressed_size(x.b, x.n, &e);
    CHECK(n == PACK_ZEROS, "compressed size query gave %ld", n);
    n = vpk_entry_data(x.b, x.n, &e, out, (size_t)n);
    CHECK(n == PACK_ZEROS, "compressed decode gave %ld", n);
    CHECK(vpk_entry_data(x.b, x.n, &e, out, 100) < 0, "undersized output accepted");

    /* a window that does not cover the blob is rejected, not read out of bounds */
    CHECK(vpk_entry_data(x.b, 100, &e, out, sizeof(out)) == VPK_ERR_RANGE,
          "out-of-window entry accepted");

    /* decode over a detached blob — the engine's path, where the whole pack is
     * never resident. */
    CHECK(vpk_archive_find(&a, "ANIMS.SEQ", &e) == VPK_OK, "ANIMS.SEQ missing");
    {
        long ulen = vpk_entry_uncompressed_size(x.b, x.n, &e);
        n = vpk_decode_entry(x.b + e.filepos, (size_t)e.filelen, &e, out, sizeof(out));
        CHECK(n == ulen && ulen == PACK_SEQLEN, "detached decode gave %ld (want %ld)",
              n, ulen);
    }
    img_free(&x);
    img_free(&im);
}

int main(void)
{
    printf("libasset unit tests (asset-less)\n");
    t_rle_roundtrip();
    t_rle_rejections();
    t_rle_examples();
    t_ext_and_normalize();
    t_header();
    t_index();
    t_entry_data();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
