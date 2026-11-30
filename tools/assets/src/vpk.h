/* vpk.h — Vampire PacK (.VPK) container reader/writer + sentinel-RLE codec.
 *
 * Spec source: research/notes/formats/vpk.md, formats/vpack-writer.md,
 *              analysis/resource-layer.md §6.1.
 *
 * PROVENANCE (PROJECT-SPEC.md §3.1.1 — GPL/derivative posture):
 *   The sentinel-RLE codec in vpk.c (vpk_rle_choose_sentinel / vpk_rle_compress)
 *   is a C port of CCompressor::ChooseSentinel / CCompressor::Compress in
 *   research/sources/vpacksrc/VPACK.CPP:736-863 (recovered Raven Software
 *   source, "(c) 1997 Raven Software Corp."). Marked GPL-derived.
 *   The decoder mirrors CCompressor::Decompress (VPACK.CPP:865-912), which is
 *   byte-identical to the in-engine CCompressor_Decompress at tnp.exe 0x46fcb0.
 *   Bounds checks have been added where the original read out of bounds; the
 *   accept/reject verdict is unchanged. The original's terminator test is
 *   output-driven — it checks output completion (`ptr != sptr + oSize`), not
 *   input EOF — so bytes stored after the 0x97 terminator are ignored here as
 *   the original ignores them.
 *
 * Everything else here is derived from the Phase 1/2 written specs, not from
 * the recovered source.
 */
#ifndef TNP_VPK_H
#define TNP_VPK_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VPK_HEADER_SIZE 48
#define VPK_INDEX_SIZE  64
#define VPK_MAXNAME     55
#define VPK_VERSION     1
#define VPK_TITLE_SIZE  34
#define VPK_RLE_TERMINATOR 0x97

/* On-disk packheader_t, 48 bytes (VPACK.CPP:37-46). raw_title keeps the
 * original 34 title bytes verbatim: they are uninitialised stack residue in
 * the shipped archives and must be ignored by readers, but preserved verbatim
 * by a byte-exact repack. */
typedef struct {
    char     title[VPK_TITLE_SIZE];
    uint8_t  oneahex;
    char     marker[3];
    uint8_t  versionMajor;
    uint8_t  compression;
    uint32_t packDirPos;
    uint32_t packDirLen;
} vpk_header_t;

/* On-disk packindex_t, 64 bytes (VPACK.CPP:48-54). */
typedef struct {
    char    name[VPK_MAXNAME + 1]; /* NUL-terminated, uppercase, '\' separators */
    uint8_t compresstype;          /* 0 = stored, 1 = sentinel RLE */
    int32_t filepos;               /* absolute blob offset in the pack */
    int32_t filelen;               /* stored (possibly compressed) length */
} vpk_entry_t;

typedef struct {
    FILE         *f;
    long          filesize;
    vpk_header_t  hdr;
    uint8_t       raw_title[VPK_TITLE_SIZE];
    uint32_t      count;
    vpk_entry_t  *entries;
    char          path[1024];
    /* Non-fatal conformance flags (0 = ok, 1 = deviates from the spec). The
     * retail reader only checks the 3-byte marker, so these are warnings. */
    int           warn_oneahex;
    int           warn_version;
    /* packDirPos - sum_filelen must be exactly 48 (zero padding). */
    uint32_t      sum_filelen;
    int           warn_padding;
} vpk_t;

/* --- error reporting ------------------------------------------------------ */

typedef char vpk_err[256];

/* --- reader --------------------------------------------------------------- */

/* Open and fully index a .VPK. Validates marker, version, index arithmetic and
 * every entry's range. Returns 0 on success, -1 with *err filled. */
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

/* Uppercase + '/'->'\\' normalisation, matching the engine's M_StrUpper path. */
void vpk_normalize_name(const char *in, char *out, size_t outsz);

/* --- sentinel RLE codec --------------------------------------------------- */

/* Least-populated 5-bit bucket index, 0..7. */
int vpk_rle_choose_sentinel(const uint8_t *in, size_t inlen);

/* Size query: returns the stored uncompressed size, or -1 if the container
 * header is not valid. */
long vpk_rle_decompressed_size(const uint8_t *in, size_t inlen);

/* Decode into out (capacity outcap). Returns bytes produced, or -1. */
long vpk_rle_decompress(const uint8_t *in, size_t inlen,
                        uint8_t *out, size_t outcap);

/* Encode. Returns bytes written, or 0 on failure (capacity too small or
 * inlen == 0, which the original codec cannot round-trip). */
size_t vpk_rle_compress(const uint8_t *in, size_t inlen,
                        uint8_t *out, size_t outcap);

/* True when the original writer would consider this extension compressible. */
int vpk_ext_is_compressible(const char *name);

/* --- writer --------------------------------------------------------------- */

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
