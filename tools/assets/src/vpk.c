/* vpk.c — stdio facade over libasset's VPK container + codec. See vpk.h.
 *
 * The container parse, the index record layout and the sentinel-RLE codec are
 * libasset's (src/asset/vpk.c); this file only moves bytes between a FILE * and
 * memory, and adds the checks that need file context (entry ranges against the
 * file size, the zero-padding rule).
 *
 * Provenance: original; format and codec come from src/asset/vpk.c.
 */
#include "vpk.h"

#include <stdlib.h>
#include <string.h>

#define SETERR(err, ...)                                                    \
    do {                                                                    \
        if ((err) != NULL) {                                                \
            snprintf((err), sizeof(vpk_err), __VA_ARGS__);                  \
        }                                                                   \
    } while (0)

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

/* --- reader --------------------------------------------------------------- */

int vpk_open(vpk_t *v, const char *path, vpk_err err)
{
    uint8_t raw[VPK_HEADER_SIZE];
    uint8_t *img = NULL;
    vpk_archive_t ar;
    long size;
    uint32_t i;
    size_t got;
    size_t imglen;
    int st;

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

    st = vpk_parse_header(raw, sizeof(raw), &v->hdr);
    if (st != VPK_OK) {
        SETERR(err, "'%s': %s", path, vpk_status_text(st));
        vpk_close(v);
        return -1;
    }
    memcpy(v->raw_title, v->hdr.title, VPK_TITLE_SIZE);
    v->warn_oneahex = (v->hdr.oneahex != VPK_ONEAHEX);
    v->warn_version = (v->hdr.versionMajor != VPK_VERSION);

    if ((long)v->hdr.packDirPos + (long)v->hdr.packDirLen != v->filesize) {
        SETERR(err, "packDirPos(%u) + packDirLen(%u) = %ld != filesize %ld",
               v->hdr.packDirPos, v->hdr.packDirLen,
               (long)v->hdr.packDirPos + (long)v->hdr.packDirLen, v->filesize);
        vpk_close(v);
        return -1;
    }

    /* Assemble the [header][index] image libasset parses: the two regions are
     * not adjacent in the file. */
    imglen = (size_t)VPK_HEADER_SIZE + (size_t)v->hdr.packDirLen;
    img = (uint8_t *)malloc(imglen);
    if (img == NULL) {
        SETERR(err, "out of memory for the index of '%s'", path);
        vpk_close(v);
        return -1;
    }
    memcpy(img, raw, VPK_HEADER_SIZE);
    if (fseek(v->f, (long)v->hdr.packDirPos, SEEK_SET) != 0) {
        SETERR(err, "cannot seek to packDirPos %u", v->hdr.packDirPos);
        free(img);
        vpk_close(v);
        return -1;
    }
    if (fread(img + VPK_HEADER_SIZE, 1, (size_t)v->hdr.packDirLen, v->f)
        != (size_t)v->hdr.packDirLen) {
        SETERR(err, "short index read in '%s'", path);
        free(img);
        vpk_close(v);
        return -1;
    }

    st = vpk_parse_index(img, imglen, &ar);
    if (st != VPK_OK) {
        SETERR(err, "'%s': %s", path, vpk_status_text(st));
        free(img);
        vpk_close(v);
        return -1;
    }

    v->count = ar.count;
    v->entries = (vpk_entry_t *)calloc(v->count, sizeof(vpk_entry_t));
    if (v->entries == NULL) {
        SETERR(err, "out of memory indexing %u entries", v->count);
        free(img);
        vpk_close(v);
        return -1;
    }
    for (i = 0; i < v->count; i++) {
        vpk_entry_t *e = &v->entries[i];
        vpk_index_record_parse(ar.index + (size_t)i * VPK_INDEX_SIZE, e);
        v->sum_filelen += (uint32_t)e->filelen;
        /* Only the tool knows the file size, so the range check against it
         * lives here and not in libasset. */
        if (e->filepos < 0 || e->filelen < 0 ||
            (long)e->filepos + (long)e->filelen > v->filesize) {
            SETERR(err, "entry %u ('%s') blob [%d,%d) is outside the archive (%ld B)",
                   i, e->name, e->filepos, e->filelen, v->filesize);
            free(img);
            vpk_close(v);
            return -1;
        }
    }
    free(img);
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
    vpk_header_t hdr;

    memset(&hdr, 0, sizeof(hdr));
    /* raw_title holds either the caller's NUL-padded title (from begin) or the
     * source pack's verbatim 34 bytes (from set_raw_title). The original writer
     * leaves the bytes after the title NUL uninitialised; this writer always
     * zero-fills them unless a verbatim title was requested. */
    memcpy(hdr.title, w->raw_title, VPK_TITLE_SIZE);
    hdr.oneahex = 0x1A;
    memcpy(hdr.marker, VPK_MARKER, 3);
    hdr.versionMajor = VPK_VERSION;
    hdr.compression = w->compression;
    hdr.packDirPos = VPK_HEADER_SIZE + w->total_bytes;
    hdr.packDirLen = w->count * VPK_INDEX_SIZE;
    vpk_header_write(raw, &hdr);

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

    /* Offsets and lengths are signed 32-bit, and the index has to fit too. The
     * payload is judged before compression, which can only make it smaller. */
    if ((uint64_t)len + VPK_HEADER_SIZE + w->total_bytes +
        ((uint64_t)w->count + 1) * VPK_INDEX_SIZE > (uint64_t)INT32_MAX) {
        SETERR(err, "'%s' would take the pack past 2 GB", norm);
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

    {
        vpk_entry_t e;
        memset(&e, 0, sizeof(e));
        memcpy(e.name, norm, strlen(norm));
        e.compresstype = ctype;
        e.filepos = (int32_t)(VPK_HEADER_SIZE + w->total_bytes);
        e.filelen = (int32_t)stored;
        vpk_index_record_write(rec, &e);
    }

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
