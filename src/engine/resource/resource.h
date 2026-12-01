/*
 * resource.h — the engine's RES subsystem: the mounted VPK and the only path
 * the rest of the engine has to game data.
 *
 * Phase 3 slice 3. Subsystem #1 in PROJECT-SPEC §2.2 ("Everything else depends
 * on it", engine_subsystems.c) and the reimplementation of the layer documented
 * in research/notes/analysis/resource-layer.md.
 *
 * What this slice is, and what it deliberately is not:
 *   IN  — mount one user-supplied .VPK by path (asset-less: the path is a
 *         parameter, never compiled in, PROJECT-SPEC §0.3), look a name up in
 *         its index, and hand back the decompressed blob.
 *   OUT — the retail layer's later behaviour, which belongs to the slices that
 *         need it and is NOT silently approximated here: multiple mounts with
 *         last-mount-wins precedence (§4.3), loose-directory mounts (§4.1
 *         step 3), the DEFAULT.<ext> fallback (§4.4), the resource-id table
 *         with its lock/scope model (§3.4, §4.5), and the zone tags 1/5/12
 *         (§3.5). Those change *which* bytes a name resolves to and when they
 *         are freed; they are not this API's contract.
 *
 * Container parsing and the sentinel-RLE codec are NOT here: they live in
 * src/asset (libasset.a), the single codec shared with tools/assets. This file
 * only wires that format logic to the PAL.
 *
 * Platform surface: PAL_FS_* for every byte of I/O and PAL_Mem_* for every
 * buffer (PROJECT-SPEC §3.4 — "no platform API outside the PAL"). No stdio, no
 * malloc, and no libc calls at all, so `make boundary` in src/engine sees only
 * PAL_* and the shared vpk_* codec entry points in this object.
 *
 * Licensing: GPL v2 derivative posture (PROJECT-SPEC §3.1.1). The decompiled
 * tnp.exe bodies cited by address are specification only, not source.
 */
#ifndef TNP_RESOURCE_H
#define TNP_RESOURCE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Engine-side result. Distinct from pal_result (the PAL's vocabulary is the
 * platform's) and from the container's vpk_status (which is about the archive
 * bytes). Callers branch on these, so the mapping is fixed:
 *   NOTMOUNTED — Resource_Init has not succeeded (or was shut down)
 *   NOTFOUND   — the name is not in the mounted index
 *   IO         — the PAL read/seek failed, or the pack could not be opened
 *   FORMAT     — the archive or a blob is malformed (bad marker, bad index,
 *                a compressed stream the decoder rejects)
 *   MEMORY     — PAL_Mem_Alloc failed
 */
typedef enum resource_result {
    RESOURCE_OK            =  0,
    RESOURCE_ERR_NOTMOUNTED = -1,
    RESOURCE_ERR_NOTFOUND   = -2,
    RESOURCE_ERR_IO         = -3,
    RESOURCE_ERR_FORMAT     = -4,
    RESOURCE_ERR_MEMORY     = -5
} resource_result;

/*
 * Resource_Init — mount one .VPK.
 *
 * `vpk_path` is supplied by the caller (command line / config), never compiled
 * in. The 48-byte header and the packDirLen-byte index are read and validated;
 * the payload area stays on disk and is read per entry, so mounting a 48 MB
 * pack costs only the index (MAPS.VPK: 23 records; TNP.VPK: 2169 records =
 * 139 KB). The file handle stays open for the lifetime of the mount, as the
 * original's pack descriptor does (resource-layer.md §3.1).
 *
 * Unlike the retail reader, a pack whose index arithmetic does not match the
 * file size is rejected rather than silently contributing no entries — the
 * silent bad-magic / truncated-pack path is listed as a latent defect to fix
 * in Phase 3 (resource-layer.md §7 item (a) and (c)).
 *
 * Calling this again re-mounts: the previous pack is released first.
 */
resource_result Resource_Init(const char *vpk_path);

/* Resource_Shutdown — close the pack and free the index. Idempotent. */
void Resource_Shutdown(void);

/*
 * Resource_LoadFile — resolve `name` in the mounted pack and return its
 * payload, decompressed when the entry's compresstype says it is RLE.
 *
 * `name` is normalised the way the engine normalises every resource name
 * (uppercase A-Z, '/' folded to '\', resource-layer.md §8.4), so both
 * "textures/acid01.tex" and "TEXTURES\\ACID01.TEX" resolve.
 *
 * OWNERSHIP: the buffer is CALLER-FREE. Release it with Resource_Free (which is
 * the PAL_Mem_Free seam). `*len` is the uncompressed byte count; one extra NUL
 * is written past the end (not counted in *len) so text payloads (.RPC, .TXT,
 * .CFG) can be used as C strings directly — the same convenience PAL_FS_LoadFile
 * provides.
 *
 * A compressed entry is sized before it is filled (the two-pass contract,
 * resource-layer.md §4.5 / §8.6), so the caller always receives one contiguous
 * buffer of the exact uncompressed size.
 */
resource_result Resource_LoadFile(const char *name, void **out, size_t *len);

/* Resource_Exists — 1 if the name resolves in the mounted pack, else 0. */
int Resource_Exists(const char *name);

/* Resource_Free — release a buffer returned by Resource_LoadFile. NULL is a
 * no-op (PAL_Mem_Free semantics). */
void Resource_Free(void *buf);

/* --- read-only introspection (for the debug console commands the original
 * registered as res_fileinfo / res_locator, resource-layer.md §1.1) --------- */

/* Path of the mounted pack, "" when nothing is mounted. */
const char *Resource_MountPath(void);

/* Number of index records in the mounted pack. */
uint32_t Resource_EntryCount(void);

/* Non-zero when the mounted pack's versionMajor is not 1. The game never
 * checked this field (resource-layer.md §7); it is reported, not enforced. */
int Resource_WarnVersion(void);

/* Stable text for a resource_result. Static storage, never NULL. */
const char *Resource_StatusText(resource_result r);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RESOURCE_H */
