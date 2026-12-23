/*
 * vpk.c — libasset implementation: VPK container parse/serialise + sentinel-RLE
 * codec. See vpk.h for the spec and provenance citations.
 *
 * No file I/O, no allocation, no PAL: <string.h> is the only external surface.
 *
 * Provenance: source-derived for the RLE codec (VPACK.CPP, no licence stated); the rest
 * is spec-derived. See vpk.h.
 */
#include "vpk.h"

#include <string.h>

/* --- little-endian field access --------------------------------------------
 * The archives are x86 little-endian and the original read the fields as native
 * dwords (RES_MountPack: dword[rec+56], dword[rec+60]). Explicit byte assembly
 * keeps that behaviour on big-endian targets. */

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

/* ASCII case-insensitive compare of a NUL-terminated string, so the file builds
 * under strict -std=c11 without <strings.h>. */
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

/* --- name normalisation ---------------------------------------------------- */

void vpk_normalize_name(const char *in, char *out, size_t outsz)
{
    size_t i;
    if (out == NULL || outsz == 0) return;
    if (in == NULL) { out[0] = '\0'; return; }
    for (i = 0; in[i] != '\0' && i + 1 < outsz; i++) {
        char c = in[i];
        if (c == '/') c = '\\';
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[i] = c;
    }
    out[i] = '\0';
}

/* --- sentinel RLE codec (ported from VPACK.CPP:736-912, see vpk.h) ---------- */

int vpk_rle_choose_sentinel(const uint8_t *in, size_t inlen)
{
    uint32_t counts[8];
    size_t i;
    int best = 0;
    uint32_t min = 0xFFFFFFFFu;

    if (in == NULL) return 0;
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
    /* The codec's failure value is -1, not a vpk_status: the original returned
     * 0 for "rejected" (CCompressor::Decompress, VPACK.CPP:865-912), the slice-1
     * tool settled on -1, and the distinction between *why* a stream is rejected
     * is not actionable for any caller — every caller treats it as "this blob is
     * not a valid compressed entry". Container-level failures keep their
     * vpk_status codes. */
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
    const char *dot;
    if (name == NULL) return 0;
    dot = strrchr(name, '.');
    if (dot == NULL) return 0;
    return ascii_caseeq(dot + 1, "SFD") || ascii_caseeq(dot + 1, "TEX");
}

/* --- container: header ----------------------------------------------------- */

int vpk_parse_header(const uint8_t *buf, size_t len, vpk_header_t *out)
{
    if (buf == NULL || out == NULL) return VPK_ERR_ARG;
    if (len < VPK_HEADER_SIZE) return VPK_ERR_SHORT;

    memset(out, 0, sizeof(*out));
    memcpy(out->title, buf, VPK_TITLE_SIZE);
    out->oneahex      = buf[34];
    memcpy(out->marker, buf + 35, 3);
    out->versionMajor = buf[38];
    out->compression  = buf[39];
    out->packDirPos   = rd32(buf + 40);
    out->packDirLen   = rd32(buf + 44);

    /* The game checks nothing else (resource-layer.md §7): a bad marker means
     * the index is simply not read, and versionMajor is never compared. */
    if (memcmp(out->marker, VPK_MARKER, 3) != 0) return VPK_ERR_MARKER;
    return VPK_OK;
}

void vpk_header_write(uint8_t *raw, const vpk_header_t *hdr)
{
    if (raw == NULL || hdr == NULL) return;
    memset(raw, 0, VPK_HEADER_SIZE);
    memcpy(raw, hdr->title, VPK_TITLE_SIZE);
    raw[34] = hdr->oneahex;
    memcpy(raw + 35, hdr->marker, 3);
    raw[38] = hdr->versionMajor;
    raw[39] = hdr->compression;
    wr32(raw + 40, hdr->packDirPos);
    wr32(raw + 44, hdr->packDirLen);
}

/* --- container: index ------------------------------------------------------ */

/* The name field of a raw record is a NUL-terminated string inside 55 bytes. */
static int record_name_is_terminated(const uint8_t *rec)
{
    return bounded_strlen((const char *)rec, VPK_MAXNAME) < VPK_MAXNAME;
}

static int record_name_eq(const uint8_t *rec, const char *norm)
{
    uint32_t i;
    for (i = 0; i < VPK_MAXNAME; i++) {
        if (rec[i] != (uint8_t)norm[i]) return 0;
        if (rec[i] == 0) return 1;
    }
    return norm[VPK_MAXNAME] == '\0';
}

const uint8_t *vpk_archive_record(const vpk_archive_t *a, uint32_t index)
{
    if (a == NULL || a->index == NULL || index >= a->count) return NULL;
    return a->index + (size_t)index * VPK_INDEX_SIZE;
}

void vpk_index_record_parse(const uint8_t *rec, vpk_entry_t *out)
{
    if (rec == NULL || out == NULL) return;
    memcpy(out->name, rec, VPK_MAXNAME);
    out->name[VPK_MAXNAME] = '\0';
    out->compresstype = rec[55];
    out->filepos      = rd32s(rec + 56);
    out->filelen      = rd32s(rec + 60);
}

void vpk_index_record_write(uint8_t *rec, const vpk_entry_t *e)
{
    size_t n = 0;
    if (rec == NULL || e == NULL) return;
    memset(rec, 0, VPK_INDEX_SIZE);
    while (n < VPK_MAXNAME && e->name[n] != '\0') {
        rec[n] = (uint8_t)e->name[n];
        n++;
    }
    rec[55] = e->compresstype;
    wr32(rec + 56, (uint32_t)e->filepos);
    wr32(rec + 60, (uint32_t)e->filelen);
}

int vpk_parse_index(const uint8_t *buf, size_t len, vpk_archive_t *out)
{
    uint32_t i;
    int st;

    if (buf == NULL || out == NULL) return VPK_ERR_ARG;
    memset(out, 0, sizeof(*out));

    st = vpk_parse_header(buf, len, &out->hdr);
    if (st != VPK_OK) return st;

    /* RES_MountPack derives the entry count as packDirLen >> 6, so a length
     * that is not a whole number of records is not a readable archive. */
    if (out->hdr.packDirLen == 0 ||
        (out->hdr.packDirLen % VPK_INDEX_SIZE) != 0) return VPK_ERR_DIRLEN;
    if (len < (size_t)VPK_HEADER_SIZE + (size_t)out->hdr.packDirLen)
        return VPK_ERR_SHORT;

    out->count        = out->hdr.packDirLen / VPK_INDEX_SIZE;
    out->index        = buf + VPK_HEADER_SIZE;
    out->warn_oneahex = (out->hdr.oneahex != VPK_ONEAHEX);
    out->warn_version = (out->hdr.versionMajor != VPK_VERSION);

    for (i = 0; i < out->count; i++) {
        const uint8_t *rec = out->index + (size_t)i * VPK_INDEX_SIZE;
        int32_t pos = rd32s(rec + 56);
        int32_t flen = rd32s(rec + 60);
        if (!record_name_is_terminated(rec)) return VPK_ERR_NAME;
        if (pos < 0 || flen < 0) return VPK_ERR_RANGE;
    }
    return VPK_OK;
}

int vpk_archive_find(const vpk_archive_t *a, const char *name, vpk_entry_t *out)
{
    char norm[VPK_MAXNAME + 1];
    uint32_t i;

    if (a == NULL || a->index == NULL || name == NULL) return VPK_ERR_ARG;
    vpk_normalize_name(name, norm, sizeof(norm));
    if (norm[0] == '\0') return VPK_ERR_ARG;

    for (i = 0; i < a->count; i++) {
        const uint8_t *rec = a->index + (size_t)i * VPK_INDEX_SIZE;
        if (record_name_eq(rec, norm)) {
            if (out != NULL) vpk_index_record_parse(rec, out);
            return VPK_OK;
        }
    }
    return VPK_ERR_NOTFOUND;
}

/* --- entry payload --------------------------------------------------------- */

static int entry_in_bounds(const uint8_t *archive, size_t len,
                           const vpk_entry_t *e)
{
    if (archive == NULL || e == NULL) return 0;
    if (e->filepos < 0 || e->filelen < 0) return 0;
    return (size_t)e->filepos + (size_t)e->filelen <= len;
}

long vpk_entry_uncompressed_size(const uint8_t *archive, size_t len,
                                 const vpk_entry_t *e)
{
    if (!entry_in_bounds(archive, len, e)) return VPK_ERR_RANGE;
    if (e->compresstype == 0) return (long)e->filelen;
    return vpk_rle_decompressed_size(archive + e->filepos, (size_t)e->filelen);
}

long vpk_decode_entry(const uint8_t *stored, size_t storedlen,
                      const vpk_entry_t *e, uint8_t *out, size_t outcap)
{
    long n;

    if (stored == NULL || e == NULL || out == NULL) return VPK_ERR_ARG;
    if (e->compresstype == 0) {
        if (storedlen > outcap) return VPK_ERR_RANGE;
        memcpy(out, stored, storedlen);
        return (long)storedlen;
    }
    n = vpk_rle_decompress(stored, storedlen, out, outcap);
    return n;
}

long vpk_entry_data(const uint8_t *archive, size_t len,
                    const vpk_entry_t *e, uint8_t *out, size_t outcap)
{
    if (!entry_in_bounds(archive, len, e)) return VPK_ERR_RANGE;
    return vpk_decode_entry(archive + e->filepos, (size_t)e->filelen,
                            e, out, outcap);
}

/* --- status text ----------------------------------------------------------- */

const char *vpk_status_text(int status)
{
    switch (status) {
    case VPK_OK:             return "ok";
    case VPK_ERR_REJECTED:   return "the sentinel-RLE codec rejected the stream";
    case VPK_ERR_SHORT:      return "buffer shorter than the container claims";
    case VPK_ERR_MARKER:     return "bad marker (expected 'VPK')";
    case VPK_ERR_DIRLEN:     return "packDirLen is zero or not a multiple of 64";
    case VPK_ERR_NAME:       return "index name is not NUL-terminated in 55 bytes";
    case VPK_ERR_RANGE:      return "entry range is invalid or the output is too small";
    case VPK_ERR_NOTFOUND:   return "name not found in the index";
    case VPK_ERR_ARG:        return "invalid argument";
    default:                 return "unknown error";
    }
}
