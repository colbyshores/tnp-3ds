/* vpk.h — file-I/O facade over the shared VPK container + sentinel-RLE codec.
 *
 * The format itself lives in src/asset (libasset.a): the container layout, the
 * index records, the sentinel-RLE codec and name normalisation are declared and
 * implemented there, once, and are shared with the engine's RES subsystem
 * (src/engine/resource/). This header adds only what a *host tool* needs and the
 * engine must not have: stdio-backed open/read/write of a pack on disk.
 *
 * Everything declared here that is not in this file comes from
 * src/asset/vpk.h, which this file includes:
 *   constants      VPK_HEADER_SIZE / VPK_INDEX_SIZE / VPK_MAXNAME / VPK_VERSION /
 *                  VPK_TITLE_SIZE / VPK_RLE_TERMINATOR
 *   types          vpk_header_t, vpk_entry_t, vpk_archive_t, vpk_status
 *   codec          vpk_rle_choose_sentinel / _decompressed_size / _decompress /
 *                  _compress, vpk_ext_is_compressible, vpk_normalize_name
 *   container      vpk_parse_header / vpk_parse_index / vpk_archive_find /
 *                  vpk_index_record_parse / _write / vpk_header_write /
 *                  vpk_entry_data / vpk_decode_entry / vpk_status_text
 *
 * SPEC SOURCE: research/notes/formats/vpk.md, formats/vpack-writer.md,
 *              analysis/resource-layer.md §5/§6.1.
 *
 * PROVENANCE (PROJECT-SPEC.md §3.1.1 — GPL/derivative posture): the codec this
 * facade forwards to is a C port of CCompressor::ChooseSentinel / Compress /
 * Decompress in research/sources/vpacksrc/VPACK.CPP:736-912 (recovered Raven
 * Software source, "(c) 1997 Raven Software Corp."), which states no licence;
 * see src/asset/vpk.h for the full note. Everything else is derived from the
 * Phase 1/2 written specs, not from the recovered source.
 *
 * Provenance: original facade; the codec behind it is source-derived, see src/asset/vpk.h.
 */
#ifndef TNP_VPK_H
#define TNP_VPK_H

#include <stdio.h>

#include "asset/vpk.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- error reporting ------------------------------------------------------ */

typedef char vpk_err[256];

/* --- reader (stdio over a pack file) --------------------------------------
 * vpk_t keeps the whole converted index in memory; the payload area stays on
 * disk and is read per entry. `raw_title` keeps the source pack's 34 title bytes
 * verbatim so a repack can reproduce them — they hold uninitialised residue in
 * both shipped archives, which readers must ignore and a byte-exact repack must
 * preserve. The warn_* flags are conformance notes, not errors: the retail
 * reader validates only the 3-byte marker (resource-layer.md §7). */
typedef struct {
    FILE         *f;
    long          filesize;
    vpk_header_t  hdr;
    uint8_t       raw_title[VPK_TITLE_SIZE];
    uint32_t      count;
    vpk_entry_t  *entries;
    char          path[1024];
    int           warn_oneahex;
    int           warn_version;
    /* packDirPos - sum_filelen must be exactly 48 (zero padding). */
    uint32_t      sum_filelen;
    int           warn_padding;
} vpk_t;

/* Open and fully index a .VPK. Validates the marker, the index arithmetic and
 * every entry's range against the file size. Returns 0 on success, -1 with
 * *err filled. */
int vpk_open(vpk_t *v, const char *path, vpk_err err);
void vpk_close(vpk_t *v);

/* Uncompressed size of a blob (reads the RLE size dword when compressed).
 * Returns byte count or -1. */
long vpk_blob_size(const vpk_t *v, uint32_t index);

/* Read blob `index` into a malloc'd buffer. decompress != 0 runs the RLE
 * decoder for compresstype != 0. Returns 0 on success. */
int vpk_read_blob(const vpk_t *v, uint32_t index, int decompress,
                  uint8_t **out, size_t *out_len, vpk_err err);

/* Case-insensitive lookup of a backslash-separated name. Returns 0 / -1. */
int vpk_find(const vpk_t *v, const char *name, uint32_t *out_index);

/* --- writer (stdio) --------------------------------------------------------
 * The record and header serialisation is libasset's (vpk_index_record_write /
 * vpk_header_write); this half only sequences the writes into a file. */

typedef struct {
    FILE     *f;
    char      path[1024];
    uint8_t   raw_title[VPK_TITLE_SIZE];
    int       title_is_raw;
    uint8_t   compression;
    uint32_t  total_bytes;
    uint32_t  count;
    uint32_t  cap;
    uint8_t **recs;   /* owned 64-byte index records */
} vpk_writer_t;

int  vpk_writer_begin(vpk_writer_t *w, const char *path, const char *title,
                      int compression, vpk_err err);
/* Preserve a source pack's 34 title bytes verbatim instead of writing `title`. */
void vpk_writer_set_raw_title(vpk_writer_t *w, const uint8_t *raw34);
/* allow_compress != 0 applies the .SFD/.TEX allowlist + >25 % gate exactly as
 * VPACK.CPP does. data is the uncompressed payload. */
int  vpk_writer_add(vpk_writer_t *w, const char *name,
                    const uint8_t *data, size_t len, int allow_compress,
                    vpk_err err);
int  vpk_writer_finish(vpk_writer_t *w, vpk_err err);
void vpk_writer_abort(vpk_writer_t *w);

#ifdef __cplusplus
}
#endif

#endif /* TNP_VPK_H */
