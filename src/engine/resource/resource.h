/*
 * resource.h — the engine's RES subsystem: the mounted VPK set and the only path
 * the rest of the engine has to game data.
 *
 * Phase 3 slice 3, multi-pack mount added in slice 6. Subsystem #1 in
 * PROJECT-SPEC §2.2 ("Everything else depends on it", engine_subsystems.c) and
 * the reimplementation of the layer documented in
 * research/notes/analysis/resource-layer.md.
 *
 * Why more than one pack at all: the shipped assets are split. TNP.VPK holds the
 * data plus VAMPIRE.PAL / COLORMAP.LMP / TRANSTBL.LMP, MAPS.VPK holds the 23
 * .VBM maps, so a run that loads a map AND its colour tables has to mount both
 * (docs/PHASE3-TRACKER.md, slice 5 open item).
 *
 * What this slice is, and what it deliberately is not:
 *   IN  — mount up to RES_MAX_PACKS user-supplied .VPKs by path (asset-less: the
 *         paths are parameters, never compiled in, PROJECT-SPEC §0.3), look a
 *         name up in their indexes in mount order, and hand back the
 *         decompressed blob.
 *   OUT — the retail layer's later behaviour, which belongs to the slices that
 *         need it and is NOT silently approximated here: loose-directory mounts
 *         (§4.1 step 3), the DEFAULT.<ext> fallback (§4.4), the resource-id
 *         table with its lock/scope model (§3.4, §4.5), and the zone tags
 *         1/5/12 (§3.5). Those change *which* bytes a name resolves to and when
 *         they are freed; they are not this API's contract.
 *
 * PRECEDENCE — a deliberate deviation, recorded not hidden. The retail layer
 * overwrites an existing record on insert, so the LAST mount that contains a
 * name wins (§4.2/§4.3). This layer searches the mounts in mount order and the
 * FIRST match wins, which is the contract this slice was asked for. The two
 * rules cannot be told apart on the shipped archives: TNP.VPK (2169 records) and
 * MAPS.VPK (23 records) share no entry name, so no retail lookup changes
 * verdict. Restoring §4.3 later is a one-line change in Resource_LoadFile /
 * Resource_Exists (scan the mounts back to front) and nothing else.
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
 *   NOTMOUNTED — nothing is mounted (Resource_Init has not succeeded, or was
 *                shut down, or every mount attempt failed)
 *   NOTFOUND   — the name is in none of the mounted indexes
 *   IO         — the PAL read/seek failed, or the pack could not be opened
 *   FORMAT     — the archive or a blob is malformed (bad marker, bad index,
 *                a compressed stream the decoder rejects)
 *   MEMORY     — PAL_Mem_Alloc failed
 *   FULL       — Resource_Mount was asked for more than RES_MAX_PACKS packs
 */
typedef enum resource_result {
    RESOURCE_OK            =  0,
    RESOURCE_ERR_NOTMOUNTED = -1,
    RESOURCE_ERR_NOTFOUND   = -2,
    RESOURCE_ERR_IO         = -3,
    RESOURCE_ERR_FORMAT     = -4,
    RESOURCE_ERR_MEMORY     = -5,
    RESOURCE_ERR_FULL       = -6
} resource_result;

/*
 * Mounted-pack ceiling. The retail mount table held 10 descriptors
 * (DAT_005356d0, resource-layer.md §3.1) and §7.4 lists "raise it, but keep the
 * mount order" as the Phase 3 guidance; 8 covers the shipped set (TNP.VPK +
 * MAPS.VPK) with room for the -game overlays the retail order allowed, and keeps
 * the static table small. Exceeding it is an error, never a silent drop: a pack
 * that is not mounted makes every name only it holds resolve to nothing, which
 * is the failure mode that costs the most to debug.
 */
#define RES_MAX_PACKS 8

/*
 * Resource_Init — reset the mount table and mount one .VPK into slot 0.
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
 * Calling this again re-mounts from scratch: every previously mounted pack is
 * released first. To ADD a pack to what is already mounted, use Resource_Mount.
 */
resource_result Resource_Init(const char *vpk_path);

/*
 * Resource_Mount — append one more .VPK to the mounted set, after the packs
 * already mounted.
 *
 * Same validation and same cost as Resource_Init (header + index only, handle
 * kept open), and the same strictness about a truncated pack. Returns
 * RESOURCE_ERR_FULL when the table is already at RES_MAX_PACKS, leaving the
 * existing mounts untouched — a failed mount never disturbs what works.
 *
 * Search order is mount order, so a pack appended here is searched AFTER the
 * packs already mounted and therefore loses any name they also contain (see the
 * precedence note at the top of this file).
 */
resource_result Resource_Mount(const char *vpk_path);

/* Resource_Shutdown — close every mounted pack and free every index.
 * Idempotent. */
void Resource_Shutdown(void);

/*
 * Resource_LoadFile — resolve `name` across the mounted packs and return its
 * payload, decompressed when the entry's compresstype says it is RLE.
 *
 * The packs are searched in mount order and the FIRST pack that contains the
 * name answers; no later pack is consulted.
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

/* Resource_Exists — 1 if the name resolves in any mounted pack, else 0. */
int Resource_Exists(const char *name);

/* Resource_Free — release a buffer returned by Resource_LoadFile. NULL is a
 * no-op (PAL_Mem_Free semantics). */
void Resource_Free(void *buf);

/* --- read-only introspection (for the debug console commands the original
 * registered as res_fileinfo / res_locator, resource-layer.md §1.1) --------- */

/* Path of the FIRST mounted pack, "" when nothing is mounted. Kept as the
 * primary accessor because the original's `dir` command reported one pack;
 * Resource_MountPathAt enumerates the rest. */
const char *Resource_MountPath(void);

/* Path of mounted pack `index` (0-based, mount order), "" when out of range. */
const char *Resource_MountPathAt(int index);

/* How many packs are mounted, 0 .. RES_MAX_PACKS. */
int Resource_MountCount(void);

/* Total index records across every mounted pack (0 when none is mounted). */
uint32_t Resource_EntryCount(void);

/* Index records in one mounted pack; 0 when `index` is out of range. */
uint32_t Resource_PackEntryCount(int index);

/* Non-zero when ANY mounted pack's versionMajor is not 1. The game never
 * checked this field (resource-layer.md §7); it is reported, not enforced. */
int Resource_WarnVersion(void);

/* Stable text for a resource_result. Static storage, never NULL. */
const char *Resource_StatusText(resource_result r);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RESOURCE_H */
