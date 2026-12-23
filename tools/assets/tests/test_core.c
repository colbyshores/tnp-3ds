/* test_core.c — asset-less unit tests for the VPK codec, container and the
 * format validators. Everything here is synthetic: no game content is read, so
 * `make test` works on a fresh checkout with no assets present.
 *
 * The asset-driven oracles (real .VPK counts) live in tests/run_asset_tests.sh.
 *
 * Provenance: original.
 */
#include "../src/formats.h"
#include "../src/vpk.h"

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
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                      \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)

#define SECTION(name) printf("== %s\n", name)

/* --- byte builder ---------------------------------------------------------- */

typedef struct {
    uint8_t *b;
    size_t n, cap;
} buf_t;

static void b_grow(buf_t *x, size_t need)
{
    if (x->n + need <= x->cap) return;
    while (x->n + need > x->cap) x->cap = x->cap ? x->cap * 2 : 256;
    x->b = (uint8_t *)realloc(x->b, x->cap);
}

static void b_put(buf_t *x, const void *p, size_t n)
{
    b_grow(x, n);
    memcpy(x->b + x->n, p, n);
    x->n += n;
}

static void b_bytes(buf_t *x, uint8_t v, size_t n)
{
    size_t i;
    b_grow(x, n);
    for (i = 0; i < n; i++) x->b[x->n++] = v;
}

static void b_u16(buf_t *x, uint16_t v)
{
    uint8_t t[2] = { (uint8_t)(v & 0xff), (uint8_t)(v >> 8) };
    b_put(x, t, 2);
}

static void b_i16(buf_t *x, int16_t v) { b_u16(x, (uint16_t)v); }

static void b_u32(buf_t *x, uint32_t v)
{
    uint8_t t[4] = { (uint8_t)(v & 0xff), (uint8_t)((v >> 8) & 0xff),
                     (uint8_t)((v >> 16) & 0xff), (uint8_t)((v >> 24) & 0xff) };
    b_put(x, t, 4);
}

static void b_i32(buf_t *x, int32_t v) { b_u32(x, (uint32_t)v); }

static void b_cstr(buf_t *x, const char *s) { b_put(x, s, strlen(s) + 1); }

/* Write `s` NUL-padded out to `total` bytes, as a VPK index name field does. */
static void b_name(buf_t *x, const char *s, int total)
{
    size_t l = strlen(s);
    b_put(x, s, l);
    b_bytes(x, 0, (size_t)(total - (int)l));
}

/* Exactly 48 bytes, laid out as packheader_t. */
static void b_vpk_header(buf_t *x, int32_t dirpos, int32_t dirlen, int compression)
{
    b_bytes(x, 0, VPK_TITLE_SIZE);
    x->b[x->n++] = 0x1A;
    b_put(x, "VPK", 3);
    x->b[x->n++] = 1; /* versionMajor */
    x->b[x->n++] = (uint8_t)(compression ? 1 : 0);
    b_i32(x, dirpos);
    b_i32(x, dirlen);
}

/* Overwrite an already-written int32 in place. */
static void b_poke32(buf_t *x, size_t off, int32_t v)
{
    uint32_t u = (uint32_t)v;
    x->b[off + 0] = (uint8_t)u;
    x->b[off + 1] = (uint8_t)(u >> 8);
    x->b[off + 2] = (uint8_t)(u >> 16);
    x->b[off + 3] = (uint8_t)(u >> 24);
}

/* Drop any previous fixture and start a fresh one. */
static void b_reset(buf_t *x)
{
    free(x->b);
    x->b = NULL;
    x->n = x->cap = 0;
}

static void b_free(buf_t *x)
{
    free(x->b);
    x->b = NULL;
    x->n = x->cap = 0;
}

/* --- deterministic PRNG ---------------------------------------------------- */

static uint32_t rng_state = 1u;

static uint32_t rnd(void)
{
    rng_state = rng_state * 1103515245u + 12345u;
    return (rng_state >> 8) & 0x7fffffffu;
}

/* --- RLE codec ------------------------------------------------------------- */

static void t_rle_roundtrip(void)
{
    static const struct {
        const char *what;
        int mode;
        size_t len;
    } cases[] = {
        { "random", 0, 1 },
        { "random", 0, 7 },
        { "random", 0, 64 },
        { "random", 0, 4096 },
        { "random", 0, 65537 },
        { "zeros", 1, 1 },
        { "zeros", 1, 31 },
        { "zeros", 1, 32 },
        { "zeros", 1, 33 },
        { "zeros", 1, 5000 },
        { "high-bucket-only", 2, 4096 },
        { "low-bucket-only", 3, 4096 },
        { "runs-of-31", 4, 4096 },
        { "alternating", 5, 4096 },
    };
    size_t c;

    SECTION("rle round-trip");
    for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        size_t len = cases[c].len;
        uint8_t *in = (uint8_t *)malloc(len);
        uint8_t *comp = (uint8_t *)malloc(2 * len + 16);
        uint8_t *out = (uint8_t *)malloc(len);
        size_t csz;
        long dsz;
        size_t i;

        for (i = 0; i < len; i++) {
            switch (cases[c].mode) {
            case 0: in[i] = (uint8_t)rnd(); break;
            case 1: in[i] = 0; break;
            case 2: in[i] = (uint8_t)(0xE0 | (rnd() & 0x1f)); break;
            case 3: in[i] = (uint8_t)(rnd() & 0x1f); break;
            case 4: in[i] = (uint8_t)((i / 31) & 1 ? 0x00 : 0xFF); break;
            default: in[i] = (uint8_t)(i & 1); break;
            }
        }
        csz = vpk_rle_compress(in, len, comp, 2 * len + 16);
        CHECK(csz > 0, "%s len=%zu: compress returned 0", cases[c].what, len);
        CHECK(vpk_rle_decompressed_size(comp, csz) == (long)len,
              "%s len=%zu: size query mismatch", cases[c].what, len);
        dsz = vpk_rle_decompress(comp, csz, out, len);
        CHECK(dsz == (long)len, "%s len=%zu: decompress gave %ld",
              cases[c].what, len, dsz);
        CHECK(dsz == (long)len && memcmp(in, out, len) == 0,
              "%s len=%zu: round-trip bytes differ", cases[c].what, len);
        free(in);
        free(comp);
        free(out);
    }
}

static void t_rle_reject(void)
{
    uint8_t good[64];
    size_t goodn;
    uint8_t bad[80];
    uint8_t src[16];
    uint8_t out[128];
    size_t i;

    SECTION("rle rejection");
    for (i = 0; i < sizeof(src); i++) src[i] = (uint8_t)(i / 4);
    goodn = vpk_rle_compress(src, sizeof(src), good, sizeof(good));
    CHECK(goodn > 0, "baseline compress failed");
    CHECK(vpk_rle_decompress(good, goodn, out, sizeof(out)) == 16,
          "baseline decompress failed");
    /* sentinel > 7 */
    memcpy(bad, good, goodn);
    bad[0] = 8;
    CHECK(vpk_rle_decompress(bad, goodn, out, sizeof(out)) == -1,
          "sentinel 8 was accepted");
    /* marker != 1 */
    memcpy(bad, good, goodn);
    bad[1] = 2;
    CHECK(vpk_rle_decompress(bad, goodn, out, sizeof(out)) == -1,
          "marker 2 was accepted");
    /* terminator replaced */
    memcpy(bad, good, goodn);
    bad[goodn - 1] = 0x96;
    CHECK(vpk_rle_decompress(bad, goodn, out, sizeof(out)) == -1,
          "bad terminator was accepted");
    /* truncated stream */
    for (i = 6; i < goodn; i++) {
        memcpy(bad, good, goodn);
        CHECK(vpk_rle_decompress(bad, i, out, sizeof(out)) == -1,
              "truncated stream of %zu bytes was accepted", i);
    }
    /* declared size larger than the buffer */
    memcpy(bad, good, goodn);
    bad[2] = 64;
    bad[3] = bad[4] = bad[5] = 0;
    CHECK(vpk_rle_decompress(bad, goodn, out, sizeof(out)) == -1,
          "oversized declared size was accepted");
    /* Trailing bytes after the terminator are ignored, as in the original: its
     * Decompress loops on the output pointer and its final test is
     * `(input[n] != 0x97) || (ptr != sptr + oSize)` — output completion, never
     * input EOF. Rejecting here would refuse a blob the original accepted. */
    memcpy(bad, good, goodn);
    bad[goodn] = 0x5A;
    CHECK(vpk_rle_decompress(bad, goodn + 1, out, sizeof(out)) == 16,
          "trailing byte after the terminator was rejected (original accepts it)");
    CHECK(memcmp(out, src, sizeof(src)) == 0,
          "payload changed when trailing bytes followed the terminator");
    bad[goodn] = 0x00;
    bad[goodn + 1] = 0x00;
    CHECK(vpk_rle_decompress(bad, goodn + 2, out, sizeof(out)) == 16,
          "two trailing bytes were rejected (original accepts them)");
    /* too short to even hold a container */
    CHECK(vpk_rle_decompressed_size(good, 5) == -1, "5-byte container accepted");
    /* empty input is refused rather than emitted as a broken stream */
    CHECK(vpk_rle_compress(good, 0, out, sizeof(out)) == 0,
          "empty input was compressed (original codec cannot round-trip it)");
}

static void t_rle_sentinel(void)
{
    uint8_t buf[8 * 100];
    int i;

    SECTION("rle sentinel selection");
    /* All buckets equal -> tie -> lowest index wins (VPACK.CPP:757-763). */
    for (i = 0; i < 256; i++) buf[i] = (uint8_t)i;
    CHECK(vpk_rle_choose_sentinel(buf, 256) == 0, "tie did not pick bucket 0");
    /* Bucket 3 empty, others populated -> picks 3. */
    for (i = 0; i < (int)sizeof(buf); i++) {
        int bucket = i % 8;
        if (bucket == 3) bucket = 4;
        buf[i] = (uint8_t)(bucket << 5);
    }
    CHECK(vpk_rle_choose_sentinel(buf, sizeof(buf)) == 3,
          "did not pick the empty bucket 3");
    /* Empty input -> 0, matching the original's first-minimum rule. */
    CHECK(vpk_rle_choose_sentinel(buf, 0) == 0, "empty input sentinel != 0");
}

/* --- container ------------------------------------------------------------- */

static const char *tmppath(char *out, size_t outsz, const char *leaf)
{
    snprintf(out, outsz, "/tmp/kilo/vpktool-test-%s", leaf);
    return out;
}

static void t_pack_roundtrip(void)
{
    char path[128];
    vpk_writer_t w;
    vpk_t v;
    vpk_err err;
    uint8_t *zeros, *noise;
    size_t i;
    int rc;
    uint32_t idx;
    uint8_t *back = NULL;
    size_t backlen = 0;

    SECTION("container round-trip");
    tmppath(path, sizeof(path), "rw.vpk");
    zeros = (uint8_t *)malloc(8192);
    noise = (uint8_t *)malloc(8192);
    for (i = 0; i < 8192; i++) {
        zeros[i] = 0;
        noise[i] = (uint8_t)rnd();
    }

    rc = vpk_writer_begin(&w, path, "unit test pack", 1, err);
    CHECK(rc == 0, "writer_begin: %s", err);
    rc = vpk_writer_add(&w, "sprites\\zero.sfd", zeros, 8192, 1, err);
    CHECK(rc == 0, "add zero.sfd: %s", err);
    rc = vpk_writer_add(&w, "textures\\noise.tex", noise, 8192, 1, err);
    CHECK(rc == 0, "add noise.tex: %s", err);
    rc = vpk_writer_add(&w, "sounds\\plain.wav", noise, 1024, 1, err);
    CHECK(rc == 0, "add plain.wav: %s", err);
    rc = vpk_writer_add(&w, "maps\\big.vbm", zeros, 4096, 1, err);
    CHECK(rc == 0, "add big.vbm: %s", err);
    rc = vpk_writer_finish(&w, err);
    CHECK(rc == 0, "writer_finish: %s", err);

    rc = vpk_open(&v, path, err);
    CHECK(rc == 0, "vpk_open: %s", err);
    if (rc != 0) goto done;
    CHECK(v.count == 4, "expected 4 entries, got %u", v.count);
    CHECK(v.hdr.packDirPos == VPK_HEADER_SIZE + v.sum_filelen,
          "packDirPos %u != 48 + sum(filelen) %u", v.hdr.packDirPos, v.sum_filelen);
    CHECK(v.hdr.packDirPos + v.hdr.packDirLen == (uint32_t)v.filesize,
          "index does not end at EOF");
    CHECK(v.hdr.oneahex == 0x1A, "oneahex != 0x1A");
    CHECK(v.hdr.versionMajor == VPK_VERSION, "versionMajor != 1");
    CHECK(v.hdr.compression == 1, "compression flag not propagated");
    CHECK(v.warn_padding == 0, "writer introduced padding");
    CHECK(memcmp(v.hdr.marker, "VPK", 3) == 0, "marker wrong");
    CHECK(strcmp(v.entries[0].name, "SPRITES\\ZERO.SFD") == 0,
          "name was not uppercased: '%s'", v.entries[0].name);

    /* The compressible allowlist is .SFD/.TEX only, and .VBM must be stored
     * even though its payload is 8192 identical bytes. */
    CHECK(v.entries[0].compresstype == 1, "zeros .SFD was not compressed");
    CHECK(v.entries[2].compresstype == 0, ".WAV was compressed");
    CHECK(v.entries[3].compresstype == 0, ".VBM was compressed");
    /* Random .TEX cannot beat the 25 % gate. */
    CHECK(v.entries[1].compresstype == 0, "random .TEX beat the 25%% gate");
    CHECK(v.entries[0].filelen < 8192 / 4, "RLE of 8192 zeros is not small: %d",
          v.entries[0].filelen);

    CHECK(vpk_find(&v, "sprites\\zero.sfd", &idx) == 0 && idx == 0,
          "case-insensitive lookup failed");
    CHECK(vpk_find(&v, "SPRITES/ZERO.SFD", &idx) == 0 && idx == 0,
          "slash-normalised lookup failed");
    CHECK(vpk_find(&v, "nope.sfd", &idx) != 0, "lookup found a missing name");

    CHECK(vpk_read_blob(&v, 0, 1, &back, &backlen, err) == 0, "read blob: %s", err);
    CHECK(backlen == 8192 && memcmp(back, zeros, 8192) == 0,
          "decompressed payload mismatch");
    free(back);
    back = NULL;
    CHECK(vpk_read_blob(&v, 0, 0, &back, &backlen, err) == 0, "raw read: %s", err);
    CHECK(backlen == (size_t)v.entries[0].filelen, "raw length mismatch");
    free(back);
    vpk_close(&v);

    /* Determinism: repacking the same content must be byte-identical. */
    {
        char p2[128];
        FILE *a, *b;
        uint8_t *ba, *bb;
        long sa, sb;
        tmppath(p2, sizeof(p2), "rw2.vpk");
        rc = vpk_writer_begin(&w, p2, "unit test pack", 1, err);
        CHECK(rc == 0, "writer_begin 2: %s", err);
        vpk_writer_add(&w, "sprites\\zero.sfd", zeros, 8192, 1, err);
        vpk_writer_add(&w, "textures\\noise.tex", noise, 8192, 1, err);
        vpk_writer_add(&w, "sounds\\plain.wav", noise, 1024, 1, err);
        vpk_writer_add(&w, "maps\\big.vbm", zeros, 4096, 1, err);
        vpk_writer_finish(&w, err);
        a = fopen(path, "rb");
        b = fopen(p2, "rb");
        CHECK(a && b, "cannot reopen packs");
        if (a && b) {
            fseek(a, 0, SEEK_END); sa = ftell(a); rewind(a);
            fseek(b, 0, SEEK_END); sb = ftell(b); rewind(b);
            ba = (uint8_t *)malloc((size_t)sa);
            bb = (uint8_t *)malloc((size_t)sb);
            CHECK(sa == sb, "pack sizes differ: %ld vs %ld", sa, sb);
            if (sa == sb && fread(ba, 1, (size_t)sa, a) == (size_t)sa &&
                fread(bb, 1, (size_t)sb, b) == (size_t)sb)
                CHECK(memcmp(ba, bb, (size_t)sa) == 0, "packs are not byte-identical");
            free(ba);
            free(bb);
        }
        if (a) fclose(a);
        if (b) fclose(b);
        remove(p2);
    }

done:
    free(zeros);
    free(noise);
    remove(path);
}

static void write_file(const char *path, const uint8_t *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(data, 1, n, f);
        fclose(f);
    }
}

static void t_pack_reject(void)
{
    char path[128];
    vpk_t v;
    vpk_err err;
    buf_t b;
    memset(&b, 0, sizeof(b));
    uint32_t i;

    SECTION("container rejection");
    /* Not a VPK at all. */
    tmppath(path, sizeof(path), "bad1.vpk");
    memset(&b, 0, sizeof(b));
    b_bytes(&b, 'X', 1024);
    write_file(path, b.b, b.n);
    CHECK(vpk_open(&v, path, err) != 0, "garbage file was opened");
    b_free(&b);
    remove(path);

    /* Valid header, index claims more entries than the file holds. */
    tmppath(path, sizeof(path), "bad2.vpk");
    memset(&b, 0, sizeof(b));
    b_vpk_header(&b, 48, 128, 1); /* packDirLen claims 2 entries */
    b_bytes(&b, 0, 32);     /* only one blob */
    write_file(path, b.b, b.n);
    CHECK(vpk_open(&v, path, err) != 0, "truncated index was accepted");
    b_free(&b);
    remove(path);

    /* Index present but an entry points outside the archive. */
    tmppath(path, sizeof(path), "bad3.vpk");
    memset(&b, 0, sizeof(b));
    b_vpk_header(&b, 48 + 16, 64, 1);
    b_bytes(&b, 0, 16);
    b_name(&b, "A.SFD", VPK_MAXNAME);
    b_bytes(&b, 0, 1);          /* compresstype */
    b_i32(&b, 100000);          /* filepos outside the archive */
    b_i32(&b, 4);
    write_file(path, b.b, b.n);
    CHECK(vpk_open(&v, path, err) != 0, "out-of-range entry was accepted");
    b_free(&b);
    remove(path);

    /* A well-formed minimal pack that padding-checks clean. */
    tmppath(path, sizeof(path), "ok.vpk");
    memset(&b, 0, sizeof(b));
    b_vpk_header(&b, 48 + 8, 64, 0);
    b_bytes(&b, 0xAB, 8);
    b_name(&b, "A.TXT", VPK_MAXNAME);
    b_bytes(&b, 0, 1);          /* compresstype */
    b_i32(&b, 48);
    b_i32(&b, 8);
    write_file(path, b.b, b.n);
    if (vpk_open(&v, path, err) == 0) {
        CHECK(v.count == 1, "minimal pack entry count %u", v.count);
        CHECK(v.warn_padding == 0, "minimal pack flagged padding");
        for (i = 0; i < 1; i++) (void)i;
        vpk_close(&v);
    } else {
        CHECK(0, "minimal pack rejected: %s", err);
    }
    b_free(&b);
    remove(path);
    b_free(&b);
}

static void t_normalize(void)
{
    char out[64];

    SECTION("name normalisation");
    vpk_normalize_name("Sprites\\Croc.sfd", out, sizeof(out));
    CHECK(strcmp(out, "SPRITES\\CROC.SFD") == 0, "got '%s'", out);
    vpk_normalize_name("sprites/croc.sfd", out, sizeof(out));
    CHECK(strcmp(out, "SPRITES\\CROC.SFD") == 0, "got '%s'", out);
    CHECK(vpk_ext_is_compressible("TEXTURES\\A.TEX") == 1, ".TEX not compressible");
    CHECK(vpk_ext_is_compressible("SPRITES\\A.SFD") == 1, ".SFD not compressible");
    CHECK(vpk_ext_is_compressible("a.tex") == 1, "lowercase .TEX not compressible");
    CHECK(vpk_ext_is_compressible("MAPS\\ZOO.VBM") == 0, ".VBM is compressible");
    CHECK(vpk_ext_is_compressible("TEXTURES\\X") == 0, "extensionless name matched");
}

/* --- synthetic format fixtures -------------------------------------------- */

static void build_tex(buf_t *x, int w, int h)
{
    int i;
    size_t sizes[4];
    size_t offs[4];
    sizes[0] = (size_t)w * (size_t)h;
    offs[0] = 20;
    for (i = 1; i < 4; i++) {
        sizes[i] = (size_t)(w >> i) * (size_t)(h >> i);
        offs[i] = offs[i - 1] + sizes[i - 1];
    }
    b_i16(x, (int16_t)w);
    b_i16(x, (int16_t)h);
    for (i = 0; i < 4; i++) b_i32(x, (int32_t)offs[i]);
    for (i = 0; i < 4; i++) b_bytes(x, 0x5A, sizes[i]);
}

static void t_tex(void)
{
    buf_t b;
    memset(&b, 0, sizeof(b));
    fmt_result_t r;

    SECTION("TEX validator");
    b_reset(&b);
    build_tex(&b, 64, 64);
    CHECK(tex_validate(b.b, b.n, &r) == 0, "valid 64x64 TEX rejected: %s", r.msg);
    CHECK(tex_validate(b.b, b.n - 1, &r) != 0, "short TEX accepted");
    b.b[4] = 21;
    CHECK(tex_validate(b.b, b.n, &r) != 0, "texOfs[0] != 20 accepted");
    b_reset(&b);
    build_tex(&b, 64, 64);
    b.b[0] = 63;
    CHECK(tex_validate(b.b, b.n, &r) != 0, "non-power-of-two width accepted");
    b_reset(&b);
    build_tex(&b, 8, 8);
    CHECK(tex_validate(b.b, b.n, &r) == 0, "valid 8x8 TEX (1x1 mip3) rejected: %s",
          r.msg);
    b_reset(&b);
    build_tex(&b, 4, 4);
    CHECK(tex_validate(b.b, b.n, &r) != 0, "4x4 TEX (zero mip3) accepted");
    b_free(&b);
}

static void build_sfd(buf_t *x)
{
    size_t table_end;
    size_t f0, f1;

    b_i32(x, 2);
    table_end = 4 + 8;
    f0 = table_end;
    f1 = f0 + 8 + 4;
    b_i32(x, (int32_t)f0);
    b_i32(x, (int32_t)f1);
    b_i16(x, 2); b_i16(x, 2); b_i16(x, 1); b_i16(x, 0);
    b_bytes(x, 0x11, 4);
    b_i16(x, 1); b_i16(x, 3); b_i16(x, -4); b_i16(x, -3);
    b_bytes(x, 0x22, 3);
}

static void t_sfd(void)
{
    buf_t b;
    memset(&b, 0, sizeof(b));
    fmt_result_t r;

    SECTION("SFD validator");
    b_reset(&b);
    build_sfd(&b);
    CHECK(sfd_validate(b.b, b.n, &r) == 0, "valid SFD rejected: %s", r.msg);
    CHECK(b.n == 35, "fixture is %zu bytes, expected 35", b.n);
    b.b[b.n - 1] = 0;
    b.n -= 1;
    CHECK(sfd_validate(b.b, b.n, &r) != 0, "truncated SFD accepted");
    b_reset(&b);
    build_sfd(&b);
    b.b[4] = 13; /* frameOffset[0] no longer 12 */
    CHECK(sfd_validate(b.b, b.n, &r) != 0, "misplaced frameOffset[0] accepted");
    b_reset(&b);
    build_sfd(&b);
    b.b[8] = 13; /* frameOffset[1] no longer contiguous */
    CHECK(sfd_validate(b.b, b.n, &r) != 0, "non-contiguous frames accepted");
    b_reset(&b);
    b_i32(&b, 0);
    CHECK(sfd_validate(b.b, b.n, &r) != 0, "frameCount 0 accepted");
    b_free(&b);
}

static void build_seq(buf_t *x, size_t *pcOffOut)
{
    size_t sndOff = 52, sndCount = 1, sfdOff, sfdCount = 1, pcOff, pcCount = 2;
    size_t animOff, animCount = 1;
    size_t sndSize, sfdSize, animSize;

    b_put(x, ".seq", 4);
    b_i32(x, 4);
    b_i32(x, (int32_t)sndOff);
    b_i32(x, (int32_t)sndCount);
    b_i32(x, 6);            /* sndSize: name pool bytes */
    b_i32(x, 0);            /* sfdOff (patched below) */
    b_i32(x, (int32_t)sfdCount);
    b_i32(x, 8);            /* sfdSize */
    b_i32(x, 0);            /* animOff (patched below) */
    b_i32(x, (int32_t)animCount);
    b_i32(x, 13);           /* animSize: strlen("pdd_flak")+1+4 */
    b_i32(x, 0);            /* precacheOff (patched below) */
    b_i32(x, (int32_t)pcCount);

    sndSize = 0;
    b_cstr(x, "swim2");
    sndSize += 6;
    b_bytes(x, 5, 3);
    sfdOff = x->n;
    sfdSize = 0;
    b_cstr(x, "Flakjak");
    sfdSize += 8;
    pcOff = x->n;
    /* precache record 0 -> record 1 */
    b_i32(x, 0); b_i32(x, 0); b_i32(x, 0); b_i32(x, 1); b_u32(x, 0x3dcccccd); b_i32(x, 0);
    b_i32(x, -1); b_i32(x, 0); b_i32(x, -1); b_i32(x, -1); b_u32(x, 0x3dcccccd); b_i32(x, 0);
    animOff = x->n;
    b_cstr(x, "pdd_flak");
    b_i32(x, 0);
    animSize = x->n - animOff;
    if (pcOffOut) *pcOffOut = pcOff;

    /* patch the offsets now that they are known */
    {
        uint8_t *p = x->b;
        uint32_t v;
        v = (uint32_t)sfdOff;
        p[0x14] = (uint8_t)v; p[0x15] = (uint8_t)(v >> 8);
        p[0x16] = (uint8_t)(v >> 16); p[0x17] = (uint8_t)(v >> 24);
        v = (uint32_t)animOff;
        p[0x20] = (uint8_t)v; p[0x21] = (uint8_t)(v >> 8);
        p[0x22] = (uint8_t)(v >> 16); p[0x23] = (uint8_t)(v >> 24);
        v = (uint32_t)pcOff;
        p[0x2c] = (uint8_t)v; p[0x2d] = (uint8_t)(v >> 8);
        p[0x2e] = (uint8_t)(v >> 16); p[0x2f] = (uint8_t)(v >> 24);
        (void)sndSize; (void)sfdSize; (void)animSize;
    }
}

/* SEQ with an explicit frame table: nexts[i] is precache record i's `next` link
 * and starts[j] is animation j's start frame. Used by the partition tests. */
static void build_seq_frames(buf_t *x, const int32_t *nexts, size_t pcCount,
                             const int32_t *starts, size_t animCount,
                             size_t *pcOffOut)
{
    size_t sndOff = 52, sndCount = 1, sfdOff, sfdCount = 1, pcOff, animOff;
    size_t i, j;

    b_put(x, ".seq", 4);
    b_i32(x, 4);
    b_i32(x, (int32_t)sndOff);
    b_i32(x, (int32_t)sndCount);
    b_i32(x, 6);
    b_i32(x, 0);            /* sfdOff (patched below) */
    b_i32(x, (int32_t)sfdCount);
    b_i32(x, 8);
    b_i32(x, 0);            /* animOff (patched below) */
    b_i32(x, (int32_t)animCount);
    b_i32(x, 0);            /* animSize (patched below) */
    b_i32(x, 0);            /* precacheOff (patched below) */
    b_i32(x, (int32_t)pcCount);

    b_cstr(x, "swim2");
    b_bytes(x, 5, 3);
    sfdOff = x->n;
    b_cstr(x, "Flakjak");
    pcOff = x->n;
    for (i = 0; i < pcCount; i++) {
        b_i32(x, 0); b_i32(x, (int32_t)i); b_i32(x, -1);
        b_i32(x, nexts[i]); b_u32(x, 0x3dcccccd); b_i32(x, 0);
    }
    animOff = x->n;
    for (j = 0; j < animCount; j++) {
        char name[32];
        snprintf(name, sizeof(name), "anim%u", (unsigned)j);
        b_cstr(x, name);
        b_i32(x, starts[j]);
    }
    if (pcOffOut) *pcOffOut = pcOff;

    b_poke32(x, 0x14, (int32_t)sfdOff);
    b_poke32(x, 0x20, (int32_t)animOff);
    b_poke32(x, 0x28, (int32_t)(x->n - animOff));
    b_poke32(x, 0x2c, (int32_t)pcOff);
}

static void t_seq(void)
{
    buf_t b;
    memset(&b, 0, sizeof(b));
    fmt_result_t r;
    size_t pcOff = 0;

    SECTION("SEQ validator");
    b_reset(&b);
    build_seq(&b, NULL);
    CHECK(seq_validate(b.b, b.n, &r) == 0, "valid SEQ rejected: %s", r.msg);
    b_reset(&b);
    build_seq(&b, NULL);
    b.b[0] = 'x';
    CHECK(seq_validate(b.b, b.n, &r) != 0, "bad magic accepted");
    b_reset(&b);
    build_seq(&b, NULL);
    b.b[4] = 5;
    CHECK(seq_validate(b.b, b.n, &r) != 0, "version 5 accepted");
    b_reset(&b);
    build_seq(&b, NULL);
    b.b[0x2c] = 0x10; /* precacheOff -> animOff no longer holds */
    CHECK(seq_validate(b.b, b.n, &r) != 0, "broken table layout accepted");
    b_reset(&b);
    build_seq(&b, NULL);
    b.b[b.n - 1] = 0xFF; /* anim start index out of range */
    CHECK(seq_validate(b.b, b.n, &r) != 0, "out-of-range anim start accepted");
    b_reset(&b);
    build_seq(&b, &pcOff);
    /* A frame list may loop back to its own start; that is how a looping
     * animation is stored (206 of 999 in the shipped ANIMS.SEQ). The precache
     * record layout is sfd, frame, sound, next, duration, flags, so pc[1].next
     * lives at pcOff + 24 + 12. This start is frame 0, so the self-link is
     * `next == 0` and the engine's `next < 1` test makes it a one-shot. */
    b_poke32(&b, pcOff + 24 + 12, 0); /* 0 -> 1 -> 0 */
    CHECK(seq_validate(b.b, b.n, &r) == 0, "ring back to start rejected: %s", r.msg);
    b_reset(&b);
    build_seq(&b, &pcOff);
    b_poke32(&b, pcOff + 24 + 12, 1); /* 0 -> 1 -> 1 -> ... never returns to 0 */
    CHECK(seq_validate(b.b, b.n, &r) != 0, "frame list merging into a foreign ring accepted");

    /* Partition proof: the chains must reach every frame record exactly once. */
    {
        static const int32_t nexts[4] = { 1, 2, 3, -1 };
        static const int32_t starts[1] = { 0 };
        b_reset(&b);
        build_seq_frames(&b, nexts, 4, starts, 1, &pcOff);
        CHECK(seq_validate(b.b, b.n, &r) == 0, "complete partition rejected: %s", r.msg);
        CHECK(strstr(r.msg, "partition 4/4 frames visited exactly once") != NULL,
              "partition proof missing: %s", r.msg);
        b_poke32(&b, pcOff + 12, -1); /* 0 -> -1 leaves frames 1..3 unreached */
        CHECK(seq_validate(b.b, b.n, &r) != 0, "orphan frame was accepted");
    }
    {
        static const int32_t nexts[4] = { 1, 2, 3, -1 };
        static const int32_t starts[2] = { 0, 0 };
        b_reset(&b);
        build_seq_frames(&b, nexts, 4, starts, 2, NULL);
        CHECK(seq_validate(b.b, b.n, &r) != 0, "frame shared by two chains was accepted");
    }
    /* Runtime classification, not structural shape: `next < 1` terminates, so a
     * self-link at frame 0 is a one-shot and one at frame >= 1 is a loop. */
    {
        static const int32_t nexts[1] = { 0 };
        static const int32_t starts[1] = { 0 };
        b_reset(&b);
        build_seq_frames(&b, nexts, 1, starts, 1, NULL);
        CHECK(seq_validate(b.b, b.n, &r) == 0, "frame-0 self-link rejected: %s", r.msg);
        CHECK(strstr(r.msg, "1 one-shot, 0 looping") != NULL,
              "frame-0 self-link was not a one-shot: %s", r.msg);
    }
    {
        static const int32_t nexts[2] = { -1, 1 };
        static const int32_t starts[2] = { 0, 1 };
        b_reset(&b);
        build_seq_frames(&b, nexts, 2, starts, 2, NULL);
        CHECK(seq_validate(b.b, b.n, &r) == 0, "mixed census rejected: %s", r.msg);
        CHECK(strstr(r.msg, "1 one-shot, 1 looping") != NULL,
              "self-link at frame 1 was not a loop: %s", r.msg);
    }
    b_free(&b);
}

static void build_rpc(buf_t *x)
{
    size_t info;
    b_put(x, "RCC-OBJ", 8); /* includes the trailing NUL */
    b_i32(x, 2);
    b_i32(x, 17);
    b_i32(x, 20);
    info = x->n;
    (void)info;
    b_i32(x, 1);
    b_cstr(x, "svc"); b_i32(x, 626); b_i16(x, 1);
    b_i32(x, 1);
    b_cstr(x, "run"); b_i32(x, 100); b_i16(x, 0);
    b_i32(x, 1);
    b_cstr(x, "prim"); b_i16(x, 7); x->b[x->n++] = 2;
    b_i32(x, 1);
    b_cstr(x, "nat"); x->b[x->n++] = 1;
    b_i32(x, 444);
    b_i32(x, 0);
    b_i32(x, 1);
    b_i32(x, 16); /* string heap offset, inside the file */
}

static void t_rpc(void)
{
    buf_t b;
    memset(&b, 0, sizeof(b));
    fmt_result_t r;

    SECTION("RPC validator");
    b_reset(&b);
    build_rpc(&b);
    CHECK(rpc_validate(b.b, b.n, &r) == 0, "valid RPC rejected: %s", r.msg);
    b_reset(&b);
    build_rpc(&b);
    b.b[0] = 'X';
    CHECK(rpc_validate(b.b, b.n, &r) != 0, "bad magic accepted");
    b_reset(&b);
    build_rpc(&b);
    b.b[8] = 0; /* major 0 -> the doc's claim, rejected by the engine */
    CHECK(rpc_validate(b.b, b.n, &r) != 0, "major 0 accepted");
    b_reset(&b);
    build_rpc(&b);
    b.n -= 4; /* info table no longer lands on EOF */
    CHECK(rpc_validate(b.b, b.n, &r) != 0, "info table not ending at EOF accepted");
    b_reset(&b);
    build_rpc(&b);
    b.b[16] = 4; /* infoTableOffset pointing into the header */
    CHECK(rpc_validate(b.b, b.n, &r) != 0, "bogus infoTableOffset accepted");
    b_free(&b);
}

static void build_vbm(buf_t *x, int with_face)
{
    size_t faceSize, faceBytes, lmBytes;
    size_t texOfs, kvOfs, vertOfs, planeOfs, texsysOfs, faceOfs, bspOfs;
    size_t actorOfs, polyOfs, dimmerOfs, dimmapOfs, lightOfs, fileSize;

    /* header */
    b_put(x, "VBM ", 4);
    b_i16(x, 10);
    b_i16(x, 5);
    b_i32(x, 0);        /* fileSize, patched */
    b_i32(x, 1); b_i32(x, 0);   /* textureCount, textureNameOffset */
    b_i32(x, 0); b_i32(x, 0);   /* kvCount, kvOffset */
    b_i32(x, 3); b_i32(x, 0);   /* vertexCount, vertexOffset */
    b_i32(x, 1); b_i32(x, 0);   /* planeCount, planeOffset */
    b_i32(x, with_face ? 1 : 0); b_i32(x, 0); /* faceCount, lightMapOffset */
    b_i32(x, 0);                /* faceOffset */
    b_i32(x, 1); b_i32(x, 0);   /* textureSystemCount, textureSystemOffset */
    b_i32(x, 1); b_i32(x, 0);   /* bspCount, bspOffset */
    b_i32(x, 1); b_i32(x, 0);   /* actorCount, actorOffset */
    b_i32(x, 1); b_i32(x, 0);   /* polyCount, polyOffset */
    b_i32(x, 0); b_i32(x, 0);   /* dimmerCount, dimmerOffset */
    b_i32(x, 0); b_i32(x, 0);   /* dimMapCount, dimMapOffset */
    b_i32(x, -1);               /* collDataOffset */

    texOfs = 108;
    b_bytes(x, 'T', 32);            /* one texture name */
    kvOfs = x->n;
    vertOfs = x->n;
    b_bytes(x, 0, 36);              /* 3 vertices */
    planeOfs = x->n;
    b_bytes(x, 0, 16);              /* 1 plane */
    texsysOfs = x->n;
    b_bytes(x, 0, 24);              /* 1 texture system */
    faceOfs = x->n;
    if (with_face) {
        b_i16(x, 0);                /* plane */
        b_i32(x, 0);                /* flags */
        b_i16(x, 0);                /* textureSystem */
        b_i16(x, 3);                /* nVertices */
        b_i16(x, 0); b_i16(x, 1); b_i16(x, 2);
        b_bytes(x, 0xCC, 9);        /* 3 vertex colours */
        b_i16(x, 0);                /* -nDimmers */
        b_i16(x, 0);                /* lightMap.texture */
        b_i16(x, 2);                /* samplesU */
        b_i16(x, 2);                /* samplesV */
        b_bytes(x, 0, 20);          /* 5 floats */
        b_i32(x, 0);                /* lightmapFileOffset (patched) */
    }
    faceBytes = x->n - faceOfs;
    faceSize = with_face ? (size_t)(42 + 5 * 3) : 0;
    bspOfs = x->n;
    b_bytes(x, 0, 44);              /* 1 bsp node */
    actorOfs = x->n;
    b_i32(x, 0); b_bytes(x, 0, 12); b_i32(x, 1); b_i32(x, 7);  /* 1 actor, 1 kv */
    polyOfs = x->n;
    b_i16(x, 0); b_i16(x, 1);       /* 1 polyentity */
    dimmerOfs = x->n;
    dimmapOfs = x->n;
    lightOfs = x->n;
    lmBytes = with_face ? 4 : 0;
    b_bytes(x, 0x40, lmBytes);
    fileSize = x->n;

    (void)faceSize;
    /* patch header offsets */
    {
        uint8_t *p = x->b;
        int idx[13] = { 16, 24, 32, 40, 48, 52, 60, 68, 76, 84, 92, 100 };
        size_t val[13] = { texOfs, kvOfs, vertOfs, planeOfs, lightOfs, faceOfs,
                           texsysOfs, bspOfs, actorOfs, polyOfs, dimmerOfs,
                           dimmapOfs };
        int k;
        for (k = 0; k < 12; k++) {
            uint32_t v = (uint32_t)val[k];
            p[idx[k] + 0] = (uint8_t)v;
            p[idx[k] + 1] = (uint8_t)(v >> 8);
            p[idx[k] + 2] = (uint8_t)(v >> 16);
            p[idx[k] + 3] = (uint8_t)(v >> 24);
        }
        {
            uint32_t v = (uint32_t)fileSize;
            p[8] = (uint8_t)v; p[9] = (uint8_t)(v >> 8);
            p[10] = (uint8_t)(v >> 16); p[11] = (uint8_t)(v >> 24);
        }
        if (with_face) {
            /* back-patch the face's lightmapFileOffset (last 4 bytes of the face) */
            uint32_t v = (uint32_t)lightOfs;
            uint8_t *f = p + faceOfs + faceBytes - 4;
            f[0] = (uint8_t)v; f[1] = (uint8_t)(v >> 8);
            f[2] = (uint8_t)(v >> 16); f[3] = (uint8_t)(v >> 24);
        }
    }
}

static void t_vbm(void)
{
    buf_t b;
    memset(&b, 0, sizeof(b));
    fmt_result_t r;

    SECTION("VBM validator");
    b_reset(&b);
    build_vbm(&b, 0);
    CHECK(vbm_validate(b.b, b.n, &r) == 0, "minimal VBM rejected: %s", r.msg);
    b_reset(&b);
    build_vbm(&b, 1);
    CHECK(vbm_validate(b.b, b.n, &r) == 0, "VBM with one face rejected: %s", r.msg);
    b_reset(&b);
    build_vbm(&b, 1);
    b.b[0] = 'X';
    CHECK(vbm_validate(b.b, b.n, &r) != 0, "bad magic accepted");
    b_reset(&b);
    build_vbm(&b, 1);
    b.b[4] = 11;
    CHECK(vbm_validate(b.b, b.n, &r) != 0, "majorVersion 11 accepted");
    b_reset(&b);
    build_vbm(&b, 1);
    b.n -= 1;
    CHECK(vbm_validate(b.b, b.n, &r) != 0, "fileSize mismatch accepted");
    b_reset(&b);
    build_vbm(&b, 1);
    b.b[108 + 32 + 36 + 16 + 24 + 8] = 4; /* face nVertices 3 -> 4 */
    CHECK(vbm_validate(b.b, b.n, &r) != 0, "wrong face vertex count accepted");
    b_reset(&b);
    build_vbm(&b, 1);
    b.b[108 + 32 + 36 + 16 + 24 + 25] = 5; /* stored -nDimmers = +5 */
    CHECK(vbm_validate(b.b, b.n, &r) != 0, "negative nDimmers accepted");
    b_free(&b);
}

static void t_dispatch(void)
{
    fmt_result_t r;
    buf_t b;
    memset(&b, 0, sizeof(b));

    SECTION("extension dispatch");
    memset(&b, 0, sizeof(b));
    build_tex(&b, 32, 32);
    CHECK(format_has_validator("TEX") == 1, "TEX has no validator");
    CHECK(format_has_validator("tex") == 1, "lowercase tex has no validator");
    CHECK(format_has_validator("WAV") == 0, "WAV unexpectedly has a validator");
    CHECK(format_validate_ext(".TEX", b.b, b.n, &r) == 0, "leading-dot ext failed");
    CHECK(format_validate_ext("WAV", b.b, b.n, &r) == -2, "unknown ext is not -2");
    b_free(&b);
}

int main(void)
{
    printf("vpktool unit tests (synthetic, no game assets)\n");
    t_rle_roundtrip();
    t_rle_reject();
    t_rle_sentinel();
    t_normalize();
    t_pack_roundtrip();
    t_pack_reject();
    t_tex();
    t_sfd();
    t_seq();
    t_rpc();
    t_vbm();
    t_dispatch();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
