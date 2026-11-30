/* vpk.c — VPK container reader/writer + sentinel-RLE codec. See vpk.h. */
#include "vpk.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* strcasecmp/strncasecmp live in <strings.h>; provide a local ASCII compare so
 * the file builds under strict -std=c11 on any host. */
static int ascii_caseeq(const char *a, const char *b)
{
    for (;;) {
        int ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'a' && ca <= 'z') ca -= 'a' - 'A';
        if (cb >= 'a' && cb <= 'z') cb -= 'a' - 'A';
        if (ca != cb) return 0;
        if (ca == 0) return 1;
        a++;
        b++;
    }
}

static size_t bounded_strlen(const char *s, size_t cap)
{
    size_t n = 0;
    while (n < cap && s[n] != '\0') n++;
    return n;
}

#define SETERR(err, ...)                                                    \
    do {                                                                    \
        if ((err) != NULL) {                                                \
            snprintf((err), sizeof(vpk_err), __VA_ARGS__);                  \
        }                                                                   \
    } while (0)

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t rd32s(const uint8_t *p) { return (int32_t)rd32(p); }

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
    p[2] = (uint8_t)((v >> 16) & 0xff);
    p[3] = (uint8_t)((v >> 24) & 0xff);
}

static long file_size(FILE *f)
{
    long here, end;
    if (fseek(f, 0, SEEK_END) != 0) return -1;
    end = ftell(f);
    here = ftell(f);
    if (here == -1L || fseek(f, 0, SEEK_SET) != 0) return -1;
    (void)here;
    return end;
}

/* --- sentinel RLE codec (GPL-derived, see vpk.h) -------------------------- */

int vpk_rle_choose_sentinel(const uint8_t *in, size_t inlen)
{
    uint32_t counts[8];
    size_t i;
    int best = 0;
    uint32_t min = 0xFFFFFFFFu;

    for (i = 0; i < 8; i++) counts[i] = 0;
    for (i = 0; i < inlen; i++) counts[in[i] >> 5]++;
    /* Strict '<' keeps the lowest index on a tie, matching VPACK.CPP:757-763. */
    for (i = 0; i < 8; i++) {
        if (counts[i] < min) {
            min = counts[i];
            best = (int)i;
        }
    }
    return best;
}

long vpk_rle_decompressed_size(const uint8_t *in, size_t inlen)
{
    if (in == NULL || inlen < 6) return -1;
    if (in[0] > 7) return -1;
    if (in[1] != 1) return -1;
    return (long)rd32(in + 2);
}

long vpk_rle_decompress(const uint8_t *in, size_t inlen,
                        uint8_t *out, size_t outcap)
{
    long oSize;
    size_t n, o = 0;
    uint8_t sentinel;

    oSize = vpk_rle_decompressed_size(in, inlen);
    if (oSize < 0) return -1;
    if ((size_t)oSize > outcap) return -1;
    sentinel = in[0];

    n = 6; /* sentinel + marker + dword size */
    while (o < (size_t)oSize) {
        if (n >= inlen) return -1;
        if ((in[n] >> 5) == sentinel) {
            unsigned cnt;
            uint8_t v;
            if (n + 1 >= inlen) return -1;
            v = in[n + 1];
            cnt = (unsigned)(in[n] & 31);
            /* The original wrote the whole run first and only caught overshoot
             * on the final *output*-pointer test (`ptr != sptr + oSize`);
             * rejecting here is equivalent and safe. */
            if (o + (size_t)cnt > (size_t)oSize) return -1;
            for (; cnt > 0; cnt--) out[o++] = v;
            n += 2;
        } else {
            out[o++] = in[n++];
        }
    }
    if (n >= inlen) return -1;
    if (in[n] != VPK_RLE_TERMINATOR) return -1;
    /* Output-driven, exactly like the original. CCompressor::Decompress
     * (VPACK.CPP:865-910) loops while the *output* pointer is short of
     * sptr + oSize and then tests `(input[n] != 0x97) || (ptr != sptr + oSize)`.
     * Both operands are about the output stream: it never compares the input
     * cursor against iSize, so bytes stored after the terminator are ignored,
     * not rejected. Requiring the terminator to be the final stored byte would
     * refuse a blob the original accepted, so that rule is deliberately not
     * imposed here. */
    return (long)o;
}

size_t vpk_rle_compress(const uint8_t *in, size_t inlen,
                        uint8_t *out, size_t outcap)
{
    int sentinel;
    size_t o = 0, i;
    unsigned repCount = 0, repVal = 0;

    /* The original codec emits a zero-length run for empty input, which its own
     * decoder then rejects (the 0x97 test lands on the run token). Refuse
     * rather than produce a stream that cannot round-trip. */
    if (in == NULL || out == NULL || inlen == 0) return 0;

#define VPK_PUT(byte)                                     \
    do {                                                  \
        if (o >= outcap) return 0;                        \
        out[o++] = (uint8_t)(byte);                       \
    } while (0)

    sentinel = vpk_rle_choose_sentinel(in, inlen);
    VPK_PUT(sentinel);
    VPK_PUT(1);
    if (o + 4 > outcap) return 0;
    wr32(out + o, (uint32_t)inlen);
    o += 4;

    for (i = 0; i < inlen; i++) {
        if (in[i] == repVal) {
            if (repCount == 31) {
                VPK_PUT((sentinel << 5) + 31);
                VPK_PUT(repVal);
                repCount = 0;
            }
            repCount++;
        } else {
            if (repCount > 1 || ((repVal >> 5) == (unsigned)sentinel)) {
                VPK_PUT((sentinel << 5) + repCount);
                VPK_PUT(repVal);
            } else if (repCount > 0) {
                VPK_PUT(repVal);
            }
            repCount = 1;
            repVal = in[i];
        }
    }
    if (repCount > 1 || ((repVal >> 5) == (unsigned)sentinel)) {
        VPK_PUT((sentinel << 5) + repCount);
        VPK_PUT(repVal);
    } else if (repCount > 0) {
        VPK_PUT(repVal);
    }
    VPK_PUT(VPK_RLE_TERMINATOR);
#undef VPK_PUT
    return o;
}

int vpk_ext_is_compressible(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (dot == NULL) return 0;
    return ascii_caseeq(dot + 1, "SFD") || ascii_caseeq(dot + 1, "TEX");
}

/* --- name normalisation --------------------------------------------------- */

void vpk_normalize_name(const char *in, char *out, size_t outsz)
{
    size_t i;
    if (outsz == 0) return;
    for (i = 0; in[i] != '\0' && i + 1 < outsz; i++) {
        char c = in[i];
        if (c == '/') c = '\\';
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[i] = c;
    }
    out[i] = '\0';
}

/* --- reader --------------------------------------------------------------- */

int vpk_open(vpk_t *v, const char *path, vpk_err err)
{
    uint8_t raw[VPK_HEADER_SIZE];
    long size;
    uint32_t i;
    size_t got;

    memset(v, 0, sizeof(*v));
    v->f = NULL;
    snprintf(v->path, sizeof(v->path), "%s", path);

    v->f = fopen(path, "rb");
    if (v->f == NULL) {
        SETERR(err, "cannot open '%s'", path);
        return -1;
    }
    size = file_size(v->f);
    if (size < VPK_HEADER_SIZE) {
        SETERR(err, "'%s' is smaller than a 48-byte header", path);
        vpk_close(v);
        return -1;
    }
    v->filesize = size;

    got = fread(raw, 1, VPK_HEADER_SIZE, v->f);
    if (got != VPK_HEADER_SIZE) {
        SETERR(err, "short header read (%zu of %d bytes)", got, VPK_HEADER_SIZE);
        vpk_close(v);
        return -1;
    }
    memcpy(v->raw_title, raw, VPK_TITLE_SIZE);
    memcpy(v->hdr.title, raw, VPK_TITLE_SIZE);
    v->hdr.oneahex = raw[34];
    memcpy(v->hdr.marker, raw + 35, 3);
    v->hdr.versionMajor = raw[38];
    v->hdr.compression = raw[39];
    v->hdr.packDirPos = rd32(raw + 40);
    v->hdr.packDirLen = rd32(raw + 44);

    if (memcmp(v->hdr.marker, "VPK", 3) != 0) {
        SETERR(err, "bad marker '%c%c%c' (expected 'VPK')",
               v->hdr.marker[0], v->hdr.marker[1], v->hdr.marker[2]);
        vpk_close(v);
        return -1;
    }
    v->warn_oneahex = (v->hdr.oneahex != 0x1A);
    v->warn_version = (v->hdr.versionMajor != VPK_VERSION);

    if (v->hdr.packDirLen == 0 || (v->hdr.packDirLen % VPK_INDEX_SIZE) != 0) {
        SETERR(err, "packDirLen %u is not a multiple of %d",
               v->hdr.packDirLen, VPK_INDEX_SIZE);
        vpk_close(v);
        return -1;
    }
    if ((long)v->hdr.packDirPos + (long)v->hdr.packDirLen != v->filesize) {
        SETERR(err, "packDirPos(%u) + packDirLen(%u) = %ld != filesize %ld",
               v->hdr.packDirPos, v->hdr.packDirLen,
               (long)v->hdr.packDirPos + (long)v->hdr.packDirLen, v->filesize);
        vpk_close(v);
        return -1;
    }

    v->count = v->hdr.packDirLen / VPK_INDEX_SIZE;
    v->entries = (vpk_entry_t *)calloc(v->count, sizeof(vpk_entry_t));
    if (v->entries == NULL) {
        SETERR(err, "out of memory indexing %u entries", v->count);
        vpk_close(v);
        return -1;
    }
    if (fseek(v->f, (long)v->hdr.packDirPos, SEEK_SET) != 0) {
        SETERR(err, "cannot seek to packDirPos %u", v->hdr.packDirPos);
        vpk_close(v);
        return -1;
    }
    for (i = 0; i < v->count; i++) {
        uint8_t rec[VPK_INDEX_SIZE];
        vpk_entry_t *e = &v->entries[i];
        size_t namelen;

        if (fread(rec, 1, VPK_INDEX_SIZE, v->f) != VPK_INDEX_SIZE) {
            SETERR(err, "short index read at entry %u", i);
            vpk_close(v);
            return -1;
        }
        memcpy(e->name, rec, VPK_MAXNAME);
        e->name[VPK_MAXNAME] = '\0';
        namelen = bounded_strlen(e->name, VPK_MAXNAME);
        if (namelen == VPK_MAXNAME) {
            SETERR(err, "entry %u ('%s') name is not NUL-terminated in 55 bytes",
                   i, e->name);
            vpk_close(v);
            return -1;
        }
        e->compresstype = rec[55];
        e->filepos = rd32s(rec + 56);
        e->filelen = rd32s(rec + 60);
        v->sum_filelen += (uint32_t)e->filelen;

        if (e->filepos < 0 || e->filelen < 0 ||
            (long)e->filepos + (long)e->filelen > v->filesize) {
            SETERR(err, "entry %u ('%s') blob [%d,%d) is outside the archive (%ld B)",
                   i, e->name, e->filepos, e->filelen, v->filesize);
            vpk_close(v);
            return -1;
        }
    }
    v->warn_padding = (v->hdr.packDirPos != VPK_HEADER_SIZE + v->sum_filelen);
    return 0;
}

void vpk_close(vpk_t *v)
{
    if (v == NULL) return;
    free(v->entries);
    v->entries = NULL;
    v->count = 0;
    if (v->f != NULL) {
        fclose(v->f);
        v->f = NULL;
    }
}

long vpk_blob_size(const vpk_t *v, uint32_t index)
{
    const vpk_entry_t *e;
    uint8_t head[6];
    size_t got;

    if (v == NULL || v->f == NULL || index >= v->count) return -1;
    e = &v->entries[index];
    if (e->compresstype == 0) return (long)e->filelen;
    if (e->filelen < 6) return -1;
    if (fseek(v->f, (long)e->filepos, SEEK_SET) != 0) return -1;
    got = fread(head, 1, 6, v->f);
    if (got != 6) return -1;
    return vpk_rle_decompressed_size(head, 6);
}

int vpk_read_blob(const vpk_t *v, uint32_t index, int decompress,
                  uint8_t **out, size_t *out_len, vpk_err err)
{
    const vpk_entry_t *e;
    uint8_t *raw = NULL, *dst = NULL;
    long ulen;
    size_t got;

    if (out != NULL) *out = NULL;
    if (out_len != NULL) *out_len = 0;
    if (v == NULL || v->f == NULL || index >= v->count) {
        SETERR(err, "invalid entry index %u", index);
        return -1;
    }
    e = &v->entries[index];

    raw = (uint8_t *)malloc((size_t)e->filelen + 1);
    if (raw == NULL) {
        SETERR(err, "out of memory reading %u bytes", (unsigned)e->filelen);
        return -1;
    }
    if (fseek(v->f, (long)e->filepos, SEEK_SET) != 0) {
        SETERR(err, "seek to %d failed for '%s'", e->filepos, e->name);
        free(raw);
        return -1;
    }
    got = fread(raw, 1, (size_t)e->filelen, v->f);
    if (got != (size_t)e->filelen) {
        SETERR(err, "short read for '%s': %zu of %d bytes", e->name, got,
               (unsigned)e->filelen);
        free(raw);
        return -1;
    }

    if (!decompress || e->compresstype == 0) {
        if (out != NULL) *out = raw;
        if (out_len != NULL) *out_len = (size_t)e->filelen;
        if (out == NULL) free(raw);
        return 0;
    }

    ulen = vpk_rle_decompressed_size(raw, (size_t)e->filelen);
    if (ulen < 0) {
        SETERR(err, "'%s' compresstype=%u but the RLE header is invalid",
               e->name, e->compresstype);
        free(raw);
        return -1;
    }
    dst = (uint8_t *)malloc((size_t)ulen + 1);
    if (dst == NULL) {
        SETERR(err, "out of memory decompressing '%s' (%ld bytes)", e->name, ulen);
        free(raw);
        return -1;
    }
    if (vpk_rle_decompress(raw, (size_t)e->filelen, dst, (size_t)ulen) != ulen) {
        SETERR(err, "'%s' failed to decompress (%d stored -> %ld declared)",
               e->name, (unsigned)e->filelen, ulen);
        free(raw);
        free(dst);
        return -1;
    }
    free(raw);
    if (out != NULL) *out = dst;
    if (out_len != NULL) *out_len = (size_t)ulen;
    if (out == NULL) free(dst);
    return 0;
}

int vpk_find(const vpk_t *v, const char *name, uint32_t *out_index)
{
    char norm[VPK_MAXNAME + 1];
    uint32_t i;

    vpk_normalize_name(name, norm, sizeof(norm));
    for (i = 0; i < v->count; i++) {
        if (strcmp(v->entries[i].name, norm) == 0) {
            if (out_index != NULL) *out_index = i;
            return 0;
        }
    }
    return -1;
}

/* --- writer --------------------------------------------------------------- */

static int writer_flush_header(vpk_writer_t *w, vpk_err err)
{
    uint8_t raw[VPK_HEADER_SIZE];
    uint32_t dirpos = VPK_HEADER_SIZE + w->total_bytes;
    uint32_t dirlen = w->count * VPK_INDEX_SIZE;

    memset(raw, 0, sizeof(raw));
    /* raw_title holds either the caller's NUL-padded title (from begin) or the
     * source pack's verbatim 34 bytes (from set_raw_title). The original writer
     * leaves the bytes after the title NUL uninitialised; this writer always
     * zero-fills them unless a verbatim title was requested. */
    memcpy(raw, w->raw_title, VPK_TITLE_SIZE);
    raw[34] = 0x1A;
    raw[35] = 'V';
    raw[36] = 'P';
    raw[37] = 'K';
    raw[38] = VPK_VERSION;
    raw[39] = (uint8_t)w->compression;
    wr32(raw + 40, dirpos);
    wr32(raw + 44, dirlen);

    if (fseek(w->f, 0, SEEK_SET) != 0) {
        SETERR(err, "cannot rewind the pack");
        return -1;
    }
    if (fwrite(raw, 1, VPK_HEADER_SIZE, w->f) != VPK_HEADER_SIZE) {
        SETERR(err, "cannot write the pack header");
        return -1;
    }
    return 0;
}

int vpk_writer_begin(vpk_writer_t *w, const char *path, const char *title,
                     int compression, vpk_err err)
{
    uint8_t stub[VPK_HEADER_SIZE];

    memset(w, 0, sizeof(*w));
    snprintf(w->path, sizeof(w->path), "%s", path);
    w->compression = compression ? 1 : 0;
    memset(w->raw_title, 0, sizeof(w->raw_title));
    if (title != NULL) {
        size_t n = strlen(title);
        if (n > VPK_TITLE_SIZE - 1) n = VPK_TITLE_SIZE - 1;
        memcpy(w->raw_title, title, n);
    }
    w->title_is_raw = 0;

    w->f = fopen(path, "wb");
    if (w->f == NULL) {
        SETERR(err, "cannot create '%s'", path);
        return -1;
    }
    memset(stub, 0, sizeof(stub));
    if (fwrite(stub, 1, VPK_HEADER_SIZE, w->f) != VPK_HEADER_SIZE) {
        SETERR(err, "cannot write the stub header");
        vpk_writer_abort(w);
        return -1;
    }
    return 0;
}

void vpk_writer_set_raw_title(vpk_writer_t *w, const uint8_t *raw34)
{
    memcpy(w->raw_title, raw34, VPK_TITLE_SIZE);
    w->title_is_raw = 1;
}

static int writer_push_rec(vpk_writer_t *w, const uint8_t *rec)
{
    uint8_t *copy;
    if (w->count == w->cap) {
        uint32_t ncap = w->cap ? w->cap * 2 : 256;
        uint8_t **n = (uint8_t **)realloc(w->recs, ncap * sizeof(*n));
        if (n == NULL) return -1;
        w->recs = n;
        w->cap = ncap;
    }
    copy = (uint8_t *)malloc(VPK_INDEX_SIZE);
    if (copy == NULL) return -1;
    memcpy(copy, rec, VPK_INDEX_SIZE);
    w->recs[w->count++] = copy;
    return 0;
}

int vpk_writer_add(vpk_writer_t *w, const char *name,
                   const uint8_t *data, size_t len, int allow_compress,
                   vpk_err err)
{
    char norm[VPK_MAXNAME + 1];
    uint8_t rec[VPK_INDEX_SIZE];
    uint8_t *comp = NULL;
    const uint8_t *payload = data;
    size_t stored = len;
    uint8_t ctype = 0;

    vpk_normalize_name(name, norm, sizeof(norm));
    if (norm[0] == '\0') {
        SETERR(err, "empty entry name");
        return -1;
    }
    if (strlen(norm) >= VPK_MAXNAME) {
        SETERR(err, "name '%s' does not fit in %d bytes", norm, VPK_MAXNAME);
        return -1;
    }

    if (allow_compress && len > 0 && vpk_ext_is_compressible(norm)) {
        size_t cap = 2 * len + 16;
        comp = (uint8_t *)malloc(cap);
        if (comp != NULL) {
            size_t csz = vpk_rle_compress(data, len, comp, cap);
            /* The original gate, VPACK.CPP:420-421: strictly greater than 25 %
             * savings, integer arithmetic. */
            if (csz > 0 &&
                (100 - (int)((int64_t)csz * 100 / (int64_t)len)) > 25) {
                payload = comp;
                stored = csz;
                ctype = 1;
            }
        }
    }

    memset(rec, 0, sizeof(rec));
    memcpy(rec, norm, strlen(norm));
    rec[55] = ctype;
    wr32(rec + 56, VPK_HEADER_SIZE + w->total_bytes);
    wr32(rec + 60, (uint32_t)stored);

    if (stored > 0 && fwrite(payload, 1, stored, w->f) != stored) {
        free(comp);
        SETERR(err, "cannot write payload for '%s'", norm);
        return -1;
    }
    free(comp);
    w->total_bytes += (uint32_t)stored;
    if (writer_push_rec(w, rec) != 0) {
        SETERR(err, "out of memory indexing '%s'", norm);
        return -1;
    }
    return 0;
}

/* Drop the in-memory index. Safe to call after finish(): count is reset. */
static void writer_release(vpk_writer_t *w)
{
    uint32_t i;
    for (i = 0; i < w->count; i++) free(w->recs[i]);
    free(w->recs);
    memset(w, 0, sizeof(*w));
}

int vpk_writer_finish(vpk_writer_t *w, vpk_err err)
{
    uint32_t i;
    int rc = 0;

    if (w->f == NULL) {
        SETERR(err, "writer is not open");
        return -1;
    }
    for (i = 0; i < w->count; i++) {
        if (fwrite(w->recs[i], 1, VPK_INDEX_SIZE, w->f) != VPK_INDEX_SIZE) {
            SETERR(err, "cannot write index record %u", i);
            rc = -1;
            break;
        }
    }
    if (rc == 0 && writer_flush_header(w, err) != 0) rc = -1;
    if (fclose(w->f) != 0) rc = -1;
    writer_release(w);
    return rc;
}

void vpk_writer_abort(vpk_writer_t *w)
{
    if (w == NULL) return;
    if (w->f != NULL) {
        fclose(w->f);
        w->f = NULL;
        remove(w->path);
    }
    writer_release(w);
}
