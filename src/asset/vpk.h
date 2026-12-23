/*
 * vpk.h — libasset: the Vampire PacK (.VPK) container and its sentinel-RLE
 * codec, as a shared, I/O-agnostic library.
 *
 * Phase 3 slice 3 (docs/PHASE3-TRACKER.md). This is the single codec/container
 * implementation shared by the engine's RES subsystem (src/engine/resource/)
 * and the host tool (tools/assets/). It was promoted from tools/assets/src/vpk.c
 * (slice 1) so that exactly one copy of the format logic exists; the tool now
 * consumes this library instead of carrying its own copy.
 *
 * SPEC SOURCE (not the binary):
 *   research/notes/formats/vpk.md            — container layout, compression
 *   research/notes/formats/vpack-writer.md   — writer rules, §4 gate, §5 codec
 *   research/notes/analysis/resource-layer.md §5/§6.1 — reader-side confirmation
 *
 * PROVENANCE (PROJECT-SPEC.md §3.1.1 — GPL v2 derivative posture):
 *   The sentinel-RLE codec below (vpk_rle_choose_sentinel / vpk_rle_compress /
 *   vpk_rle_decompress) is a C port of CCompressor::ChooseSentinel /
 *   CCompressor::Compress / CCompressor::Decompress in
 *   research/sources/vpacksrc/VPACK.CPP:736-912 (recovered Raven Software
 *   source, "(c) 1997 Raven Software Corp."). Bounds checks were added where
 *   the original read out of bounds; the accept/reject verdict is unchanged.
 *   The decoder's terminator test is output-driven — it checks output
 *   completion, not input EOF — exactly like VPACK.CPP:865-912, which is
 *   byte-identical to the in-engine CCompressor_Decompress at tnp.exe 0x46fcb0
 *   (resource-layer.md §6.1). Everything else here derives from the Phase 1/2
 *   written specs, not from the recovered source and not from the binary.
 *
 * LAYERING — what makes this a library and not a tool module:
 *   - No file I/O. Every entry point works on caller-owned memory buffers, so
 *     the caller decides where bytes come from (PAL_FS_* in the engine, stdio
 *     in the tool, a literal array in a test).
 *   - No allocation. Nothing here calls malloc; parse functions produce *views*
 *     into the caller's buffer and decode functions write into a caller-supplied
 *     output buffer. The engine therefore satisfies its "buffers come from
 *     PAL_Mem_*" rule without this library knowing about the PAL.
 *   - No dependency on src/pal and no platform API of any kind: libasset.a is
 *     portable C11 whose only external references are <string.h> helpers.
 *   - Errors are codes, not messages (vpk_status). Formatting a message for a
 *     human is the caller's job, which keeps stdio out of the core.
 *
 * Portable C11, -Wall -Wextra -Wpedantic clean.
 *
 * Provenance: source-derived for the RLE codec (VPACK.CPP states no licence, so it is not
 * GPL-derived whatever the posture; open question); the rest is spec-derived (vpk.md).
 */
#ifndef TNP_ASSET_VPK_H
#define TNP_ASSET_VPK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- format constants ------------------------------------------------------
 * On-disk sizes, confirmed by the reader's own arithmetic in RES_MountPack
 * 0x470ef0 (packDirLen >> 6 records, seek to packDirPos) and by the writer in
 * VPACK.CPP:546-571. See resource-layer.md §5. */
#define VPK_HEADER_SIZE    48 /* packheader_t, no padding                      */
#define VPK_INDEX_SIZE     64 /* packindex_t, no padding                       */
#define VPK_MAXNAME        55 /* name field width; NUL must fit inside it      */
#define VPK_VERSION         1 /* versionMajor the writer emits                 */
#define VPK_TITLE_SIZE     34 /* title field width (uninitialised past the NUL)*/
#define VPK_RLE_TERMINATOR 0x97
#define VPK_MARKER         "VPK"
#define VPK_ONEAHEX        0x1A /* byte at +34, after the title                */

/* --- result codes ----------------------------------------------------------
 * Negative codes; success is 0. Functions documented as returning a byte count
 * return a non-negative count on success and one of these codes on failure.
 *
 * VPK_ERR_REJECTED is pinned to -1 on purpose: the sentinel-RLE codec's failure
 * value is -1, matching the slice-1 tool's contract (the original returned 0
 * for "rejected", CCompressor::Decompress VPACK.CPP:865-912) and the value the
 * tool's validated 167-check suite asserts. The reason a stream is rejected is
 * not actionable for any caller — every caller treats it as "this blob is not a
 * valid compressed entry" — so the codec does not subdivide it. */
typedef enum vpk_status {
    VPK_OK           =  0,
    VPK_ERR_REJECTED = -1,  /* the sentinel-RLE codec rejected the stream      */
    VPK_ERR_SHORT    = -2,  /* buffer shorter than the container claims        */
    VPK_ERR_MARKER   = -3,  /* the 3-byte marker at +35 is not "VPK"           */
    VPK_ERR_DIRLEN   = -4,  /* packDirLen is 0 or not a multiple of 64         */
    VPK_ERR_NAME     = -5,  /* index name is not NUL-terminated in 55 bytes    */
    VPK_ERR_RANGE    = -6,  /* negative filepos/filelen, or output too small   */
    VPK_ERR_NOTFOUND = -7,  /* name is not in the index                        */
    VPK_ERR_ARG      = -8   /* NULL pointer / empty name / oversized name      */
} vpk_status;

/* On-disk packheader_t, 48 bytes (VPACK.CPP:37-46), as parsed fields.
 * `title` keeps the original 34 bytes verbatim: they are uninitialised stack
 * residue in both shipped archives, so readers must ignore everything past the
 * first NUL (resource-layer.md §5, vpack-writer.md §6/§8) while a byte-exact
 * repack must preserve them. */
typedef struct {
    char     title[VPK_TITLE_SIZE];
    uint8_t  oneahex;      /* +34, expected 0x1A (warning only)               */
    char     marker[3];    /* +35, "VPK" — the only field the game validates  */
    uint8_t  versionMajor; /* +38, never checked by the game (resource §7)    */
    uint8_t  compression;  /* +39, writer's global flag; readers branch on the
                            *       per-entry compresstype instead            */
    uint32_t packDirPos;   /* +40, absolute offset of the index               */
    uint32_t packDirLen;   /* +44, index size in bytes = 64 * entry count     */
} vpk_header_t;

/* A parsed index record. On disk a record is 64 bytes (name[55], compresstype
 * @55, filepos @56, filelen @60); in memory `name` is widened to 56 bytes so it
 * is always a NUL-terminated C string. `filelen` is the STORED length, which is
 * the compressed length whenever compresstype != 0. */
typedef struct {
    char    name[VPK_MAXNAME + 1]; /* normalised: uppercase, '\' separators    */
    uint8_t compresstype;          /* 0 = stored, != 0 = sentinel RLE         */
    int32_t filepos;               /* absolute blob offset inside the pack    */
    int32_t filelen;               /* stored length                           */
} vpk_entry_t;

/* A read-only view of a mounted archive's header + index. `index` points into
 * the caller's image buffer — the archive borrows that memory and never owns
 * it, so the caller (the engine: one PAL_Mem_Alloc; the tool: one malloc) frees
 * exactly what it allocated. Records are read through vpk_archive_record() /
 * vpk_index_record_parse() rather than copied out. */
typedef struct {
    vpk_header_t   hdr;
    const uint8_t *index;  /* count * VPK_INDEX_SIZE bytes                    */
    uint32_t       count;  /* hdr.packDirLen / VPK_INDEX_SIZE                 */
    int            warn_oneahex;  /* +34 was not 0x1A                          */
    int            warn_version;  /* versionMajor was not 1                    */
} vpk_archive_t;

/* --- name normalisation ----------------------------------------------------
 * Uppercase A-Z folding and '/' -> '\' — the engine normalises every name with
 * M_StrUpper 0x4dd130 before comparing (resource-layer.md §8.4: "a
 * case-sensitive reader will miss every entry"). Not locale-aware, matching the
 * ASCII path of M_StrUpper. */
void vpk_normalize_name(const char *in, char *out, size_t outsz);

/* --- sentinel-RLE codec (ported, see the provenance note above) ------------- */

/* Least-populated 5-bit bucket index, 0..7 (VPACK.CPP:736-763). */
int vpk_rle_choose_sentinel(const uint8_t *in, size_t inlen);

/* Pass 1 of the two-pass contract (resource-layer.md §4.5/§8.6): the stored
 * uncompressed size from the container header, or VPK_ERR_REJECTED (-1) when
 * the buffer is not a valid compressed container header. */
long vpk_rle_decompressed_size(const uint8_t *in, size_t inlen);

/* Pass 2: decode into out (capacity outcap). Returns the byte count produced,
 * or VPK_ERR_REJECTED (-1) if the stream is not acceptable — bad header,
 * truncated tokens, missing 0x97 terminator, or an output too small for the
 * declared size. */
long vpk_rle_decompress(const uint8_t *in, size_t inlen,
                        uint8_t *out, size_t outcap);

/* Encode. Returns bytes written, or 0 when the output capacity is too small or
 * inlen == 0 (which the original codec cannot round-trip). */
size_t vpk_rle_compress(const uint8_t *in, size_t inlen,
                        uint8_t *out, size_t outcap);

/* True when the original writer would consider this extension compressible:
 * only .SFD and .TEX (vpack-writer.md §4.1 — the shipped census is exactly
 * {TEX, SFD}). */
int vpk_ext_is_compressible(const char *name);

/* --- container: header --------------------------------------------------- */

/* Parse and validate the 48-byte header. Only the marker is fatal, matching the
 * game reader (resource-layer.md §7: bad magic is silent, versionMajor is never
 * checked); the other conformance issues are reported as warn_* on the archive.
 * Returns VPK_OK or VPK_ERR_SHORT / VPK_ERR_MARKER. */
int vpk_parse_header(const uint8_t *buf, size_t len, vpk_header_t *out);

/* Serialise a header into exactly VPK_HEADER_SIZE bytes (writer path). Fields
 * not present in vpk_header_t are zero, as the original writer's struct was. */
void vpk_header_write(uint8_t *raw, const vpk_header_t *hdr);

/* --- container: index ----------------------------------------------------
 * `buf` is a contiguous image of the archive's directory: the 48-byte header
 * followed immediately by hdr.packDirLen bytes of index records. Callers that
 * read a pack from disk assemble this (the two regions are not adjacent in the
 * file); nothing is copied or allocated here. */
int vpk_parse_index(const uint8_t *buf, size_t len, vpk_archive_t *out);

/* Accessors over a parsed archive. */
const uint8_t *vpk_archive_record(const vpk_archive_t *a, uint32_t index);
void vpk_index_record_parse(const uint8_t *rec, vpk_entry_t *out);
void vpk_index_record_write(uint8_t *rec, const vpk_entry_t *e);

/* First-match lookup of a (case-insensitive, '/'-tolerant) name. First match
 * wins, which is what VPK_LookupFile 0x470370 does; mount precedence
 * ("last mount wins", resource-layer.md §4.3) is a property of the mount order
 * of the archives searched, not of this function. Writes the record to `out`
 * when out != NULL. Returns VPK_OK or VPK_ERR_NOTFOUND. */
int vpk_archive_find(const vpk_archive_t *a, const char *name, vpk_entry_t *out);

/* --- entry payload -------------------------------------------------------
 * `archive`/`len` describe a buffer that contains the blob the entry points at
 * (a whole pack image, or any window that covers [filepos, filepos+filelen)). */

/* Uncompressed size of the entry's payload: filelen when stored, otherwise the
 * RLE size dword. Negative vpk_status on a bad container. */
long vpk_entry_uncompressed_size(const uint8_t *archive, size_t len,
                                const vpk_entry_t *e);

/* Decode an entry's payload from an archive image into out (capacity outcap).
 * Returns the byte count produced or a negative vpk_status. */
long vpk_entry_data(const uint8_t *archive, size_t len,
                    const vpk_entry_t *e, uint8_t *out, size_t outcap);

/* Same, from a stored blob already in memory (the engine reads the blob with
 * PAL_FS_Read and then decodes it, so it never holds the whole pack). */
long vpk_decode_entry(const uint8_t *stored, size_t storedlen,
                      const vpk_entry_t *e, uint8_t *out, size_t outcap);

/* Short, stable text for a status code (for caller messages). Static storage. */
const char *vpk_status_text(int status);

#ifdef __cplusplus
}
#endif

#endif /* TNP_ASSET_VPK_H */
