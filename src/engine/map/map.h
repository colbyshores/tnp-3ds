/*
 * map.h — Take No Prisoners (Vampire engine) MAP subsystem: the `.VBM` static
 * world model and the collision cell grids, subsystem 3.
 *
 * Phase 3 port of `ParseVBMFile` 0x493f00 + `Grid_InsertFace` 0x496ad0 +
 * `BuildFaceCellGrid` 0x496cd0 + `Grid_CellRangeForSphere` 0x46dc00 +
 * `Grid_BisectByZ` 0x463a40.
 *
 * EVIDENCE (all Phase 2, read-only; every field below cites one of these):
 *   research/notes/analysis/map-geometry.md      — source of truth: load order,
 *                                                  section globals/strides, face
 *                                                  record fields, the cell grids,
 *                                                  teardown, "no collision BSP".
 *   research/notes/analysis/loader-validation.md — §1 header field map, §1.2 face
 *                                                  record formula, §1.3 BSP nodes,
 *                                                  §1.4 lightmap access, §1.5
 *                                                  runtime strides.
 *   research/notes/types/vbm.md                  — per-field runtime tables
 *                                                  (VbmFace / VbmPlane / ...).
 *   research/notes/formats/vbm.md                — on-disk container + record
 *                                                  layouts from the recovered
 *                                                  BSPBIN writer (bspbin.c).
 *   research/notes/types/engine-types.h          — vbm_header_t / rface_t.
 *   docs/PHASE2-FINDINGS.md §4                   — port hazards: no collision BSP,
 *                                                  per-face lightmaps, dead header
 *                                                  fields lightMapOffset /
 *                                                  collDataOffset.
 *
 * WHAT COLLISION IS, AND IS NOT. The BSP node array is referenced only by the
 * loader and the renderer cluster (map-geometry.md §10); server and client
 * collision walk three parallel 256-unit 2-D cell grids instead — faces,
 * actors, polyobjs (map-geometry.md §5, §12 item 3; PHASE2-FINDINGS §4
 * "Collision"). This module builds all three. Nothing here traces rays through
 * a BSP, and `collDataOffset` is not consumed (see the dead-field note below).
 *
 * LAYERING. Input is one `.VBM` blob obtained through `Resource_LoadFile`
 * (src/engine/resource) — no path handling, no bundled assets, the caller
 * supplies the mounted pack. Storage is the current zone with the original's
 * tag-5 level allocations and the loader's own `MM_TagMalloc` tag strings, which
 * are the strongest evidence for each section's identity (map-geometry.md §2).
 * This module does not include, link or call the renderer or the entity
 * subsystem; the fields those subsystems own are present in the records because
 * the records are shared, and are documented as such.
 *
 * DEAD HEADER FIELDS (map-geometry.md §0.3, §10; loader-validation.md §1.1):
 * `lightMapOffset` (+48) and `collDataOffset` (+104) are written by BSPBIN and
 * never read by the engine. They are parsed into `MapHeader` for the check of
 * `Map_SetHeaderCheck` only and are never used to locate data. Lightmaps are reached only
 * through the per-face back-patched `lightmapFileOffset`, dim lightmaps only
 * through the per-dimMap `lightMapOffset` (loader-validation.md §1.4).
 *
 * Platform surface: PAL only (PAL_Log for warnings) plus the zone allocator and
 * the resource layer. map.c includes no libc header beyond <stddef.h>,
 * <stdint.h> and <stdarg.h> (freestanding, no link-time symbols), so
 * `make -C src/engine boundary` still sees only PAL_, Resource_ and Zone_ in this
 * object. Portable C11; little-endian byte order on disk is decoded
 * byte-by-byte, so the host's byte order does not matter.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_MAP_H
#define TNP_MAP_H

#include <stddef.h>
#include <stdint.h>

#include "zone.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned constants                                                    */
/* ------------------------------------------------------------------ */

/*
 * Container identity. Magic is compared byte-by-byte and majorVersion must be
 * 10 (loader-validation.md §1.1: `local_710=='V' && … && local_70c != 10` ->
 * "Invalid VBM version: %d (expecting %d)"). minorVersion is NOT validated by
 * the loader; 5 is what BSPBIN writes (formats/vbm.md, bspbin.c:17-18) and
 * what all 23 shipped maps carry.
 */
#define MAP_MAGIC0           'V'
#define MAP_MAGIC1           'B'
#define MAP_MAGIC2           'M'
#define MAP_MAGIC3           ' '
#define MAP_VERSION_MAJOR    10
#define MAP_VERSION_MINOR_WRITTEN 5

/*
 * The writer emits 108 header bytes; the loader consumes 104 with one
 * `SafeRead(&local_710, 0x68, 1, f)` (loader-validation.md §1.1, formats/vbm.md
 * 2026-11-29 correction). The port reads the whole 108-byte header from the
 * in-memory blob but only *uses* the first 104, so `collDataOffset` stays as
 * dead as it is in the engine.
 */
#define MAP_HEADER_DISK_SIZE 108u
#define MAP_HEADER_USED_SIZE 104u

/*
 * Cell size is exactly 256 world units: the insert and query paths multiply
 * `(coord - origin) * 0.00390625` (map-geometry.md §5.2, §5.3; audit C3).
 */
#define MAP_CELL_SIZE  256.0f
#define MAP_CELL_SCALE 0.00390625f

/*
 * Sentinel stored in the two cell-record floor accumulators while no floor has
 * been seen in that direction. The note names the fields and their gate
 * (`planeZ > 0.001`) but not their initial value — see README PD-7.
 */
#define MAP_Z_NONE (-1e30f)

/* Gate used by BuildFaceCellGrid for the floor accumulators and the ceiling
 * flag (map-geometry.md §5.1: `planeZ < -0.001` sets hasCeiling, `planeZ >
 * 0.001` updates the accumulators). */
#define MAP_Z_EPS 0.001f

/* Face flags (`FF_*`, research/notes/formats/vbm.md "Constants" from
 * vr_defs.h:34-65, plus the runtime-only bits map-geometry.md §3 attributes to
 * load/consumer sites). Only the ones this module reads or sets are named. */
#define MAP_FF_ISFLOOR      0x00000001u /* vr_defs.h FF_ISFLOOR                */
#define MAP_FF_TRANSLUCENT  0x00000002u /* vr_defs.h FF_TRANSLUCENT            */
#define MAP_FF_LIQUID       0x00000008u /* vr_defs.h FF_LIQUID                 */
#define MAP_FF_DISAGREE     0x00000020u /* vr_defs.h FF_DISAGREE: plane normal
                                         * disagrees with the winding, so the
                                         * effective plane-z is negated
                                         * (map-geometry.md §3, §5.1)          */
#define MAP_FF_NOCLIP       0x00000800u /* PH_CollideFace skips it
                                         * (map-geometry.md §3)                */
#define MAP_FF_POLYOBJ      0x00002000u /* vr_defs.h FF_POLYOBJ. Never set in
                                         * shipped data: polyobj membership is
                                         * the [startFace, startFace+faceCount)
                                         * range, not this bit (README PD-12). */
#define MAP_FF_ISWALL       0x00004000u /* vr_defs.h FF_ISWALL                 */
#define MAP_FF_SKIP_UNLESS  0x00010000u /* skipped unless actor flag 0x1000000
                                         * (map-geometry.md §3)                */
#define MAP_FF_NOLIGHTMAP   0x00040000u /* vr_defs.h FF_NOLIGHTMAP. Runtime-set
                                         * by the loader when the face has no
                                         * lightmap (types/vbm.md flags table);
                                         * never present on disk.              */
#define MAP_FF_LIGHT_DIRTY  0xf0000000u /* "light dirty", OR-ed into face flags
                                         * by VP_DimmerSetIntensity
                                         * (map-geometry.md §3, §8.2)          */

/* Lightmaps are skipped when `samplesU*samplesV == 0` or `flags & 0x0e != 0`
 * (types/vbm.md, FF_NOLIGHTMAP row: "set by the loader when width*height == 0
 * or flags & 0x0e != 0"). */
#define MAP_FF_BLOCKS_LIGHTMAP 0x0000000eu

/* Field widths pinned by the notes. */
#define MAP_TEXTURENAME_LEN 32u  /* TEXTURENAME_LEN, bspbin.c:15              */
#define MAP_KV_LEN          32u  /* KV_LEN, vr_defs.h:14                      */
#define MAP_DIMMER_NAME_LEN 32u  /* dimmer name field, +0x08..+0x27
                                    (map-geometry.md §8.1)                    */
#define MAP_NAME_MAX        64u  /* port-internal: name the map was loaded as */

/* ------------------------------------------------------------------ */
/* Result / diagnostics                                                */
/* ------------------------------------------------------------------ */

typedef enum map_result {
    MAP_OK              =  0,
    MAP_ERR_RESOURCE    = -1,  /* Resource_LoadFile failed for this name       */
    MAP_ERR_FORMAT      = -2,  /* bad magic, bad version, out-of-range section */
    MAP_ERR_MEMORY      = -3,  /* zone allocation refused (non-fatal path)     */
    MAP_ERR_ARG         = -4,  /* NULL argument                                */
    MAP_ERR_NOZONE      = -5   /* no current zone — call Zone_Create first     */
} map_result;

/* ------------------------------------------------------------------ */
/* Section records                                                     */
/* ------------------------------------------------------------------ */

/*
 * Vertex — on-disk 12 B, runtime stride 0x0c (map-geometry.md §2 "Vertices",
 * loader-validation.md §1.5). No expansion, so on-disk == runtime.
 */
typedef struct MapVertex {
    float x;                       /* +0x00 */
    float y;                       /* +0x04 */
    float z;                       /* +0x08 */
} MapVertex;

/*
 * Plane — on-disk 16 B (normal.xyz + dist), runtime stride 0x18
 * (loader-validation.md §1.5). The runtime tail +0x10..+0x17 is NOT file data
 * and the original left it uninitialised, only force-clearing bit 0 of +0x14
 * (types/vbm.md VbmPlane, asm 0x494559). The port zeroes the tail and still
 * applies the mask, which is now a no-op — README PD-4.
 */
typedef struct MapPlane {
    float    normal[3];            /* +0x00 normal.x/.y/.z */
    float    dist;                 /* +0x0c */
    uint32_t runtime_10;           /* +0x10 uninitialised in the original     */
    uint8_t  flag14;               /* +0x14 loader clears bit 0               */
    uint8_t  pad_15[3];            /* +0x15 uninitialised in the original     */
} MapPlane;

/*
 * Texture system — on-disk 24 B (six floats: the two uv vectors, `m.xyz` and
 * `n.xyz` per formats/vbm.md), runtime stride 0x1c (loader-validation.md §1.5).
 * The meaning of the six floats is NOT pinned (types/vbm.md open question 3);
 * `+0x0c` is at least consumed by the renderer. The tail dword is zeroed by the
 * loader's init loop and never written.
 */
typedef struct MapTexSys {
    float    uv[6];                /* +0x00 texsys[0..2], texsys[3..5] */
    uint32_t zeroed_18;            /* +0x18 */
} MapTexSys;

/*
 * Key/value pair — stride 0x40 (map-geometry.md §2 "kvpairs", types/vbm.md
 * VbmKeyValuePair). World actors index into this pool.
 */
typedef struct MapKeyValuePair {
    char key[MAP_KV_LEN];          /* +0x00 */
    char value[MAP_KV_LEN];        /* +0x20 */
} MapKeyValuePair;

/*
 * Texture record — runtime stride 0x20 (map-geometry.md §2 "textures",
 * types/vbm.md `VbmTextureName`). The on-disk section is `textureCount` x
 * `char[32]` names (formats/vbm.md "Texture names", bspbin.c:1009-1015); the
 * loader consumes the name to build "textures\<name>.TEX", resolves it through
 * the resource manager and stores the resulting id at +0x04 — the runtime
 * record therefore does NOT keep the name (types/vbm.md rows +0x00..+0x1c).
 * The names are kept beside the array in `Map.textureNames` so this lane can
 * still report and re-derive them (README PD-15).
 *
 * Everything here except `resourceId` belongs to the texture subsystem
 * (`VP_BuildTextureCache` 0x493b80, `MungeTexture` 0x4a05e0); Map_Load fills
 * `resourceId` with the index of the record and zeroes the rest.
 */
typedef struct MapTexture {
    uint32_t flags;                /* +0x00 zeroed at load, OR-ed from the
                                    * special-texture table (types/vbm.md)    */
    int32_t  resourceId;           /* +0x04 RES_FindResource("textures\...TEX") */
    float    invHeight;            /* +0x08 1/height, 0 when degenerate       */
    float    invWidth;             /* +0x0c 1/width,  0 when degenerate       */
    void    *mip[4];               /* +0x10 surface-cache mips; mip[3] always 0 */
} MapTexture;

/*
 * BSP node — runtime stride 0x5c (loader-validation.md §1.5), on-disk 44 B =
 * 12 shorts + 10 short-as-float (loader-validation.md §1.3).
 *
 * UNRESOLVED (README PD-13): the two Phase 2 notes disagree about which of the
 * 22 on-disk shorts survive. types/vbm.md (per-field decompiler evidence) says
 * the runtime keeps 8 shorts at +0x00..+0x0e, discards 4, widens the 6 bounding
 * box shorts to floats at +0x14..+0x28 and discards the last 4
 * (bsCenter.xyz/bsRadius); engine-types.h `bsp_node_t` instead keeps all 12
 * shorts and all 10 floats at different offsets. The BSP array is renderer-only
 * (map-geometry.md §10), so this port follows types/vbm.md — the note with
 * per-field evidence — and discards what the note says the engine discards.
 * The renderer lane must re-derive this before using the array.
 */
typedef struct MapBspNode {
    int16_t  childFront;           /* +0x00 */
    int16_t  childBack;            /* +0x02 */
    int16_t  planeNum;             /* +0x04 */
    int16_t  numFacesSubtree;      /* +0x06 (types/vbm.md "short_06")          */
    int16_t  countA;               /* +0x08 */
    int16_t  countB;               /* +0x0a */
    int16_t  countC;               /* +0x0c */
    int16_t  countD;               /* +0x0e */
    uint32_t zeroed_10;            /* +0x10 zeroed, never written              */
    float    mins[3];              /* +0x14 bbMin.xyz, short-as-float          */
    float    maxs[3];              /* +0x20 bbMax.xyz, short-as-float          */
    uint32_t tail[12];             /* +0x2c loader-computed tail, zeroed here  */
} MapBspNode;

/*
 * World actor — stride 0x1c (map-geometry.md §6.1: "+0x00 = polyobj index
 * (`< 0` => spawn point, not a brush), +0x04..0x0c = origin xyz, +0x10 = KV
 * count, +0x14 = KV index base (indices into the kvpairs pool, stride 0x40)").
 * On disk the record is variable length: `int polyIndex, float origin[3],
 * int kvCount, kvCount × int kvIndex` (formats/vbm.md "Actors"). The runtime
 * pointer-izes the KV index array (types/vbm.md VbmWorldActor +0x14).
 *
 * This is the MAP-side record. The runtime entity is a separate 444-byte struct
 * whose +0x08 holds the same polyobj index (map-geometry.md §4) and is owned by
 * the entity subsystem.
 */
typedef struct MapWorldActor {
    int32_t  polyIndex;            /* +0x00 < 0 => spawn point                 */
    float    origin[3];            /* +0x04 */
    int32_t  kvCount;              /* +0x10 */
    int32_t *kvIndices;            /* +0x14 indices into Map.kvpairs           */
    uint32_t zeroed_18;            /* +0x18 zeroed, never written              */
} MapWorldActor;

/*
 * Polyobject — runtime stride 0xec = 236 B (loader-validation.md §1.5,
 * types/vbm.md VbmPolyObj). The on-disk record is 4 bytes, `short startFace,
 * short faceCount` (formats/vbm.md "Polyentities", bspbin.c:1190-1194). The
 * only two fields the loader writes are +0xc4 startFace and +0xc8 faceCount,
 * bounds-checked `startFace + faceCount <= faceCount` else "Bad polyentity face
 * index" (types/vbm.md VbmPolyObj). The remaining bytes are filled later by
 * `InitializePolyobjData` 0x498200, which rebases and pre-rotates a private
 * copy of the brush set (map-geometry.md §7) — a spawn-time step owned by the
 * physics/actor lane, not by map load. Map_Load therefore leaves the reserved
 * words zero and exposes the pinned face range.
 *
 * The record's stride is pinned at 0xec and must stay there: `VP_GetPolyFromActor`
 * indexes it as `base + index * 0xec` (map-geometry.md §4). Anything this port
 * derives about a polyobj lives in a parallel array (see `Map.polyobjMins`),
 * never appended here (README PD-9).
 */
typedef struct MapPolyobj {
    uint32_t reserved_00[49];      /* +0x00 zeroed / written by InitializePolyobjData */
    int32_t  startFace;            /* +0xc4 */
    int32_t  faceCount;            /* +0xc8 */
    uint32_t reserved_cc[8];       /* +0xcc..+0xe8 (bounds live at +0x5c..+0x6c
                                    * per map-geometry.md §4, unconfirmed — left
                                    * zero and unused here)                     */
} MapPolyobj;

/*
 * Dimmer — runtime stride 0x30 (loader-validation.md §1.5), on-disk 36 B
 * (`short dimMapStart, short dimMapCount, char name[32]`, formats/vbm.md).
 * Field table from map-geometry.md §8.1: +0x00 first face index into
 * vbm_dimMapFaces, +0x04 face count, +0x08 name (0x20-byte field), +0x28
 * intensity. +0x2c is never written.
 */
typedef struct MapDimmer {
    int32_t  dimMapStart;          /* +0x00 first entry in Map.dimMapFaces     */
    int32_t  dimMapCount;          /* +0x04                                    */
    char     name[MAP_DIMMER_NAME_LEN]; /* +0x08 e.g. "DIM_GLOW"               */
    float    intensity;            /* +0x28 written by VP_DimmerSetIntensity   */
    uint32_t zeroed_2c;            /* +0x2c never written                      */
} MapDimmer;

/* One element of MapFace.dims, stride 0x08 (types/vbm.md VbmDimRef): the
 * dimmer that owns this dim lightmap and the halved texel block. */
typedef struct MapDimRef {
    MapDimmer *dimmer;             /* +0x00 0 while the slot is free           */
    uint8_t   *staticMap;          /* +0x04 samplesU*samplesV bytes, each >>1  */
} MapDimRef;

/*
 * Face — runtime stride 0x88 = 136 B (map-geometry.md §2/§3, types/vbm.md
 * VbmFace, loader-validation.md §1.2). The on-disk record is variable length,
 * `42 + 5*nV + 3*nV*nD` (confirmed at the loader, loader-validation.md §1.2),
 * and the loader pointer-izes plane / texsys / vertices.
 *
 * The offsets below are the ILP32 offsets the notes pin and are asserted at the
 * bottom of this header for a 32-bit target. On a 64-bit host the pointer fields
 * widen the record — same field order, same meaning (README PD-1), exactly as
 * src/engine/zone/zone.h handles its block header.
 *
 * Fields the renderer owns are present because the record is shared; they are
 * zeroed here and never read by this module.
 */
typedef struct MapFace {
    uint32_t    zeroed_00;         /* +0x00 zeroed, never written by the loader */
    uint32_t    flags;             /* +0x04 MAP_FF_* (map-geometry.md §3)      */
    float       mins[3];           /* +0x08 bbox mins .x/.y/.z
                                    * +0x08/+0x0c proven by Grid_InsertFace,
                                    * +0x10 by the verifymidZ assert partner   */
    float       maxs[3];           /* +0x14 bbox maxs .x/.y/.z
                                    * +0x14/+0x18 proven by Grid_InsertFace,
                                    * +0x1c by the verifymidZ assert partner   */
    MapPlane   *plane;             /* +0x20 planes + idx*6 dwords              */
    uint16_t    vertexCount;       /* +0x24                                    */
    uint16_t    pad_26;            /* +0x26 upper half of the +0x24 dword      */
    MapVertex **vertices;          /* +0x28 vertexCount dwords                 */
    uint8_t    *vertexColors;      /* +0x2c 3 bytes/vertex (see PD-11)         */
    uint8_t    *triangleIndices;   /* +0x30 3 bytes/(vertexCount-2), fan order */
    MapTexSys  *texSys;            /* +0x34 texsys + idx*7 dwords              */
    uint16_t    textureId;         /* +0x38 bounds-checked < textureCount      */
    uint16_t    lightWidth;        /* +0x3a samplesU (per-face, NOT tex/16)    */
    uint16_t    lightHeight;       /* +0x3c samplesV                           */
    uint16_t    pad_3e;            /* +0x3e                                    */
    float       uv[4];             /* +0x40 originU, originV, surfaceOrigin.xyz */
    float       f50;               /* +0x50 fifth trailing float               */
    uint8_t    *lightmap;          /* +0x54 LightmapBlob, or NULL (see below)  */
    void       *mipCache[4];       /* +0x58 renderer-owned surface-cache mips  */
    uint16_t    dimCount;          /* +0x68 abs() of the negative on-disk count */
    uint16_t    pad_6a;            /* +0x6a                                    */
    MapDimRef  *dims;              /* +0x6c dimCount entries, stride 8         */
    uint8_t    *dimColors;         /* +0x70 dimCount*vertexCount*3 when the
                                    * on-disk count was negative, else NULL    */
    uint16_t    mungePending;      /* +0x74 renderer-owned                     */
    uint16_t    pad_76;            /* +0x76                                    */
    uint32_t    lightStamp;        /* +0x78 renderer-owned light generation
                                    * stamp (types/backing-audit.md corrected
                                    * the earlier "void* owner" reading)        */
    uint8_t     pad_7c;            /* +0x7c                                    */
    uint8_t     expandedCount;     /* +0x7d corners kept + 2 (front and back
                                    * plane); 0 here = all of them, see PD-11  */
    uint8_t     pad_7e[2];         /* +0x7e                                    */
    uint8_t    *expandedIndices;   /* +0x80 the corners kept for collision, as
                                    * indices into vertices[]; NULL = all      */
    uint32_t    zeroed_84;         /* +0x84 written 0 by the loader            */
} MapFace;

/*
 * Lightmap blob, pointed to by MapFace.lightmap and built in the loader's
 * "vbm_staticMap" arena (types/vbm.md "LightmapBlob", confirmed encoder/decoder
 * agreement):
 *
 *   +0x00  int16 rowOffset[lightHeight + 1]   byte offset of each row inside
 *                                              the payload; rowOffset[h] is
 *                                              the payload length
 *   then   RLE payload, per row:
 *            literal run of 1 -> one byte  value        (value = pixel >> 1)
 *            run of n (2..255) -> two bytes (value|0x80), n
 *
 * The raw texels come from the per-face back-patched `lightmapFileOffset`, NOT
 * from the header's dead `lightMapOffset` (loader-validation.md §1.4).
 */
#define MAP_LIGHTMAP_ROW_OFFSETS(blob) ((const int16_t *) (const void *) (blob))
/* Payload starts immediately after the (lightHeight + 1) row offsets. */
#define MAP_LIGHTMAP_PAYLOAD(blob, height) \
    ((const uint8_t *) (const void *) (blob) + 2u * ((size_t) (height) + 1u))

/* ------------------------------------------------------------------ */
/* Cell grids                                                          */
/* ------------------------------------------------------------------ */

/*
 * Face-grid cell record — 20 bytes (0x14), Z-sorted ascending by face mid-Z.
 * Corrected field table from map-geometry.md §5.1 (the audit refuted the first
 * draft, which read the two envelope accumulators as the face's own bounds and
 * invented a per-record ceiling field):
 *
 *   +0x00 face ptr
 *   +0x04 running max(face->maxs.z)   over records at or above this one
 *   +0x08 running min(face->mins.z)   over records at or below this one
 *   +0x0c descending floor accumulator — the binary-search key
 *   +0x10 ascending floor accumulator
 *
 * There is no per-record ceiling Z: ceiling is the per-cell one-byte flag
 * `vp_FaceGridHasCeiling`, set when planeZ < -0.001.
 *
 * The two accumulators are gated on `planeZ > 0.001` (an upward-facing plane).
 * Their exact recurrence is not pinned by the note beyond the direction of the
 * walk and the gate; this port uses running maxima of the floor face's own
 * bounds — see README PD-7.
 */
typedef struct MapFaceCellRecord {
    MapFace *face;                 /* +0x00 */
    float    runMaxZ;              /* +0x04 running max of face->maxs.z, walking down */
    float    runMinZ;              /* +0x08 running min of face->mins.z, walking up    */
    float    bisectZ;              /* +0x0c descending floor accumulator (search key)  */
    float    floorAscZ;            /* +0x10 ascending floor accumulator                */
} MapFaceCellRecord;

/*
 * The face grid: three parallel per-cell arrays over `rows * cols` cells of
 * MAP_CELL_SIZE world units, origin at the world mins corner
 * (map-geometry.md §5.1: `vp_FaceCellGrid`, `vp_FaceCellCounts`,
 * `vp_FaceGridHasCeiling`).
 */
typedef struct MapFaceGrid {
    uint32_t             cols;        /* X extent, DAT_006b5d54                  */
    uint32_t             rows;        /* Y extent, DAT_006b5d98                  */
    float                originX;     /* DAT_006b5dc0                            */
    float                originY;     /* DAT_006b5dc4                            */
    MapFaceCellRecord  **cells;       /* rows*cols pointers, NULL for an empty cell */
    uint32_t            *counts;      /* rows*cols records per cell              */
    uint8_t             *hasCeiling;  /* rows*cols, 1 when a downward plane is in the cell */
    uint32_t             totalRecords;/* port addition: sum of counts, for tests */
} MapFaceGrid;

/*
 * Actor and polyobj grids — the other two of the three parallel grids
 * (map-geometry.md §12 item 3: `a_actorgrid` DAT_005245d4 and `a_polygrid`
 * DAT_005245d8, "same rows*cols dimensions", built by FUN_00401000).
 *
 * In the engine those cells hold runtime *entities* through intrusive list
 * links inside the 444-byte entity record. This module has no entities — it
 * owns the map-side records — so the port keeps the same tiling and the same
 * per-cell membership but stores dense index arrays into Map.worldActors and
 * Map.polyobjs instead of intrusive lists (README PD-8). The actor grid keys on
 * the actor origin point, exactly like `Actor_GridLink`
 * (actor-entity.md §2: `(origin - origin) * 0.00390625`); the polyobj grid keys
 * on the polyobj's face-derived AABB, exactly like `Grid_InsertFace`.
 */
typedef struct MapIndexGrid {
    uint32_t   cols;
    uint32_t   rows;
    float      originX;
    float      originY;
    uint32_t **cells;        /* rows*cols index arrays, NULL for an empty cell */
    uint32_t  *counts;       /* rows*cols entries per cell                     */
    uint32_t   totalEntries; /* port addition: sum of counts, for tests        */
} MapIndexGrid;

/* Inclusive, clamped cell-index rectangle (Grid_CellRangeForSphere's output). */
typedef struct MapCellRange {
    uint32_t col0;
    uint32_t col1;
    uint32_t row0;
    uint32_t row1;
} MapCellRange;

/* ------------------------------------------------------------------ */
/* Header mirror                                                       */
/* ------------------------------------------------------------------ */

/*
 * The 108-byte on-disk header, parsed. Field order and meaning are `confirmed`
 * against the loader (loader-validation.md §1.1 table, which maps every named
 * decompiler local to the offsets in this table). `fileSize` (+8) is not
 * referenced by the loader; `minorVersion` (+6) is not validated;
 * `lightMapOffset` (+48) and `collDataOffset` (+104) are dead — see the file
 * header.
 */
typedef struct MapHeader {
    char     nameId[4];            /* +0x00 "VBM "                             */
    int16_t  majorVersion;         /* +0x04 must be 10                         */
    int16_t  minorVersion;         /* +0x06 not validated by the engine         */
    int32_t  fileSize;             /* +0x08 not referenced by the engine        */
    int32_t  textureCount;         /* +0x0c alloc *32                           */
    int32_t  textureNameOffset;    /* +0x10                                     */
    int32_t  kvCount;              /* +0x14 alloc *64                           */
    int32_t  kvOffset;             /* +0x18                                     */
    int32_t  vertexCount;          /* +0x1c alloc *12                           */
    int32_t  vertexOffset;         /* +0x20                                     */
    int32_t  planeCount;           /* +0x24 alloc *24                           */
    int32_t  planeOffset;          /* +0x28                                     */
    int32_t  faceCount;            /* +0x2c alloc *0x88                         */
    int32_t  lightMapOffset;       /* +0x30 DEAD — never used to locate data    */
    int32_t  faceOffset;           /* +0x34                                     */
    int32_t  textureSystemCount;   /* +0x38 alloc *28                           */
    int32_t  textureSystemOffset;  /* +0x3c                                     */
    int32_t  bspCount;             /* +0x40 alloc *0x5c                         */
    int32_t  bspOffset;            /* +0x44 seek target for the node array      */
    int32_t  actorCount;           /* +0x48                                     */
    int32_t  actorOffset;          /* +0x4c                                     */
    int32_t  polyCount;            /* +0x50 alloc *0xec                         */
    int32_t  polyOffset;           /* +0x54                                     */
    int32_t  dimmerCount;          /* +0x58 alloc *0x30                         */
    int32_t  dimmerOffset;         /* +0x5c                                     */
    int32_t  dimMapCount;          /* +0x60 alloc *4                            */
    int32_t  dimMapOffset;         /* +0x64                                     */
    int32_t  collDataOffset;       /* +104 DEAD — outside the 104 bytes the
                                    * engine reads; -1 in every shipped map    */
} MapHeader;

/* ------------------------------------------------------------------ */
/* Map                                                                 */
/* ------------------------------------------------------------------ */

/*
 * Growable pointer list used for the two allocation ledgers in `Map`. The array
 * itself is never on the list it holds: it is allocated and released by hand so
 * releasing a level cannot miss its own bookkeeping.
 */
typedef struct MapBlockList {
    void     **items;
    uint32_t   count;
    uint32_t   cap;
} MapBlockList;

/*
 * One loaded level. Every pointer below is a zone block owned by this Map and
 * released by Map_Free; the tag strings are the loader's own MM_TagMalloc
 * labels (map-geometry.md §2), which is the strongest identity evidence the
 * notes have for each section.
 *
 * Blocks that only exist while the level is being built — the transient
 * per-cell list heads and nodes, the grid write cursors, the lightmap staging
 * buffer, the actor/polyobj key arrays — are NOT in `blocks`. They are taken
 * and released through the scratch list (README PD-16) at the same point the
 * original released them (map-geometry.md §9 caveat).
 */
typedef struct Map Map;

struct Map {
    char        name[MAP_NAME_MAX];    /* the name it was loaded under          */
    Zone       *zone;                  /* zone the blocks live in               */
    MapHeader   header;

    /* --- sections (count + array, one zone block each unless noted) --------- */
    uint32_t          textureCount;
    MapTexture       *textures;        /* "textures", stride 0x20               */
    char             *textureNames;    /* textureCount * 32, port addition PD-15 */
    uint32_t          kvCount;
    MapKeyValuePair  *kvpairs;         /* "kvpairs", stride 0x40                */
    uint32_t          vertexCount;
    MapVertex        *vertices;        /* "Vertices", stride 0x0c               */
    uint32_t          planeCount;
    MapPlane         *planes;          /* "Planes", stride 0x18                 */
    uint32_t          texSystemCount;
    MapTexSys        *texSystems;      /* "TextureSystems", stride 0x1c         */
    uint32_t          faceCount;
    MapFace          *faces;           /* "Faces", stride 0x88                  */
    uint32_t          bspCount;
    MapBspNode       *bspNodes;        /* "BSPnodes", stride 0x5c (renderer)    */
    uint32_t          worldActorCount;
    MapWorldActor    *worldActors;     /* "vbm_wactors" arena, stride 0x1c      */
    uint32_t          polyobjCount;
    MapPolyobj       *polyobjs;        /* "vbm_polyobjs", stride 0xec           */
    uint32_t          dimmerCount;
    MapDimmer        *dimmers;         /* "vbm_dimmers", stride 0x30            */
    uint32_t          dimMapCount;
    MapFace         **dimMapFaces;     /* "vbm_dimMapFaces", face pointers      */

    /* --- derived ------------------------------------------------------------- */
    float             worldMins[3];    /* AABB of every face's vertices         */
    float             worldMaxs[3];
    float            *polyobjMins;     /* polyobjCount * 3, derived (PD-9)      */
    float            *polyobjMaxs;     /* polyobjCount * 3, derived (PD-9)      */
    uint32_t          maxLightmapArea; /* "buildsurface" element count: max
                                        * samplesU*samplesV over faces that have
                                        * a lightmap (map-geometry.md §12 item 1) */
    uint8_t          *buildSurface;    /* "buildsurface", maxLightmapArea * 8   */
    MapFaceGrid       faceGrid;
    MapIndexGrid      actorGrid;
    MapIndexGrid      polyobjGrid;

    /* --- allocation bookkeeping (port-internal, see README PD-2/PD-16) ------- */
    MapBlockList  live;            /* every block this Map still owns           */
    MapBlockList  scratch;         /* transients, released before Map_Load returns */
    size_t        bytesAllocated;
    map_result    status;
    int32_t       lowestLightmap;  /* file offset of the first lightmap, -1 none   */
    unsigned      headerMismatch;  /* MAP_HEADER_*, see Map_SetHeaderCheck         */
};

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

/*
 * Map_Load — resolve `name` through the resource layer, validate the header and
 * build the level in the current zone.
 *
 * The name is normalised by the resource layer, so "maps\\company.vbm" and
 * "MAPS\\COMPANY.VBM" both resolve. The blob is read whole through
 * `Resource_LoadFile` (the original seeked inside the pack at `sectionOffset +
 * base`, where `base` is the entry's offset; in memory the offsets are relative
 * to the blob start — README PD-3).
 *
 * Returns NULL and sets `Map_LastError` when the name does not resolve, the
 * magic/version is wrong, a section runs past the end of the blob, a face
 * references an out-of-range plane/vertex/texture-system/texture, or a polyobj
 * range is bad. The original fatals on several of these; the port reports
 * instead so a validation harness can enumerate a whole pack (README PD-5).
 */
Map *Map_Load(const char *name);

/* What the texture a face wears says about its flags, asked for every face before its lightmap
 * is read: given the flags of the file it returns the ones to keep. Retail looks the texture up
 * in LIQUID.TXT there (decomp 124411); the engine installs Tex_LiquidFaceFlags. NULL = none. */
typedef uint32_t (*Map_FaceFlagsHook)(const char *texture, uint32_t flags);
void Map_SetFaceFlagsHook(Map_FaceFlagsHook hook);

/*
 * Map_SetHeaderCheck — a check of the two header fields retail never looks at
 * (PROJECT-SPEC §3.2.5): `lightMapOffset`, which it reads with the header and
 * ignores, and `collDataOffset`, which lies behind the 104 bytes it reads
 * (ParseVBMFile 0x493f00).
 *
 * 1 (default): Map_Load compares both with the file, logs a line for each that is
 * wrong and records it for Map_HeaderMismatch. `lightMapOffset` must be the offset of
 * the first lightmap, `collDataOffset` -1; this holds for all 23 shipped maps.
 * 0 (command line `--no-map-check`; a console variable would come after the first
 * map is loaded): as in retail, nobody looks. A player cannot tell the two apart: the
 * loaded map is the same, only the report differs. It is meant for people who make
 * maps.
 */
void     Map_SetHeaderCheck(int on);
int      Map_HeaderCheck(void);

#define MAP_HEADER_LIGHTMAP 0x1u   /* lightMapOffset is not the first lightmap */
#define MAP_HEADER_COLLDATA 0x2u   /* collDataOffset is not -1                 */
unsigned Map_HeaderMismatch(const Map *map);

/*
 * Map_Free — release every block this Map allocated and release the handle.
 *
 * The original released the level with one `MM_FreeTags(5, 5)`
 * (`VP_FreeLevel` 0x4702c0, map-geometry.md §9) because every section used tag
 * 5. The port frees this Map's own block list instead: a bulk tag-5 free in a
 * shared zone would also destroy other subsystems' level-scoped blocks, and
 * `Map` is the only owner this lane can prove. `Zone_TagFree(zone, 5, 5)` stays
 * available to the coordinator for reproducing the original's bulk teardown
 * (README PD-2). The note's caveat that tag 5 does not reclaim the parse
 * transients is honoured the same way here: the transient cell-list heads and
 * nodes are released at the end of the grid build, not at teardown.
 */
void Map_Free(Map *map);

/* Stable text for a map_result. Static storage, never NULL. */
const char *Map_StatusText(map_result r);

/* Last load failure ("" when the last load succeeded). Static storage,
 * overwritten by the next Map_Load. */
const char *Map_LastError(void);

/* The parsed header of a loaded map, or NULL. */
const MapHeader *Map_Header(const Map *map);

/* Zone bytes this Map holds (sum of the tracked blocks). Port addition, for the
 * validation harness and the level-change report. */
size_t Map_BytesAllocated(const Map *map);

/* ------------------------------------------------------------------ */
/* Section accessors                                                   */
/* ------------------------------------------------------------------ */

uint32_t          Map_FaceCount(const Map *map);
uint32_t          Map_VertexCount(const Map *map);
const MapFace    *Map_FaceAt(const Map *map, uint32_t index);

/*
 * The convex outline collision clips a face against (loader, 0x494aec-0x494c74): while
 * more than three corners are left, the first whose turn, measured as the triple product
 * of its two edges with the visible normal, is below -0.01 is dropped and the scan starts
 * over. Writes the kept corners to out[] as indices into face->vertices, in retail's
 * order (the reverse of the file's, line 124178), and returns how many.
 * Returns 0, "use every corner", for a face with more than 255 corners or more than `cap`:
 * retail stores the indices in bytes and would wrap.
 */
uint32_t Map_ConvexOutline(const MapFace *face, uint8_t *out, uint32_t cap);
const MapVertex  *Map_VertexAt(const Map *map, uint32_t index);
const MapPlane   *Map_PlaneAt(const Map *map, uint32_t index);

/* Number of texture records, and the i-th name ("" when out of range). */
uint32_t    Map_TextureCount(const Map *map);
const char *Map_TextureName(const Map *map, uint32_t index);

/*
 * Build the resource name the texture subsystem must resolve for the i-th
 * texture record: "textures\<name>.TEX" — the loader's own construction
 * (types/vbm.md VbmTextureName). Returns MAP_OK, or MAP_ERR_ARG for a bad index
 * or a buffer too small.
 */
map_result Map_TexturePath(const Map *map, uint32_t index, char *out, size_t cap);

/*
 * Key/value lookup for a world actor (the `KV_IndexForWorldActorKey` /
 * `KV_FindKey` walk, map-geometry.md §6.1: bounds-check the actor index, then
 * case-insensitive compare over the actor's kvIndices into the kvpairs pool).
 * Returns NULL when the actor or the key is absent.
 */
const MapKeyValuePair *Map_FindKey(const Map *map, uint32_t actorIndex,
                                   const char *key);

/* Decode one face lightmap into `out` (capacity lightWidth*lightHeight).
 * Returns the number of texels written, or -1 when the face has no lightmap or
 * the buffer is too small. Values are the stored (already halved) texels. */
int Map_LightmapDecode(const MapFace *face, uint8_t *out, size_t cap);

/* ------------------------------------------------------------------ */
/* Cell grids                                                          */
/* ------------------------------------------------------------------ */

const MapFaceGrid  *Map_FaceGrid(const Map *map);
const MapIndexGrid *Map_ActorGrid(const Map *map);
const MapIndexGrid *Map_PolyobjGrid(const Map *map);

/* Cell index for a world point, or -1 when the point is outside the grid.
 * `cols`/`rows`/`origin` come from the grid being queried. */
int Map_CellIndex(float x, float y, uint32_t cols, uint32_t rows,
                  float originX, float originY);

/*
 * Grid_CellRangeForSphere 0x46dc00 — inclusive clamped cell rectangle covering
 * the circle (x, y, radius). Returns 1 and fills `out`, or 0 when the circle
 * misses the grid entirely (the one place an out-of-bounds mover is tolerated,
 * physics-collision.md §5.1).
 */
int Map_CellRangeForSphere(const Map *map, float x, float y, float radius,
                           MapCellRange *out);

/* Records in one face-grid cell; `*outCount` receives 0 for an empty cell. */
const MapFaceCellRecord *Map_CellFaces(const MapFaceGrid *grid, uint32_t cell,
                                       uint32_t *outCount);
/* Indices into Map.worldActors / Map.polyobjs for one cell. */
const uint32_t *Map_CellActors(const MapIndexGrid *grid, uint32_t cell,
                               uint32_t *outCount);
const uint32_t *Map_CellPolyobjs(const MapIndexGrid *grid, uint32_t cell,
                                 uint32_t *outCount);

/*
 * Grid_BisectByZ 0x463a40 — binary search a cell's Z-sorted records on the
 * +0x0c key. Early outs exactly as pinned: count 0 -> -1; rec[0].key < z -> -1;
 * z < rec[count-1].key -> count-1. It converges on the descending-crossing
 * bracket, i.e. the largest index whose key is still >= z; the caller then walks
 * *down* until `record->runMinZ` exceeds `z + reach`.
 */
int Map_BisectByZ(const MapFaceGrid *grid, uint32_t cell, float z);

/* Effective plane z-component of a face: `plane->normal.z` negated when
 * MAP_FF_DISAGREE is set (map-geometry.md §3, §5.1). */
float Map_FacePlaneZ(const MapFace *face);

/* ------------------------------------------------------------------ */
/* Semantic validation (test oracle)                                   */
/* ------------------------------------------------------------------ */

/*
 * Map_Validate — re-derive the geometry from the loaded records and assert the
 * invariants a wrong parser would break. This is the falsifiable oracle the
 * Phase 3 MAP audit (§4) found missing: the existing selftest checks were
 * tautological (world AABB compared to the same face boxes it was computed
 * from), near-circular (counts echoed back), and had no index-range, no
 * cell-membership oracle and no BSP validation. Map_Validate does not trust the
 * loader's derived fields; it recomputes them from the raw records and compares.
 *
 * Checks (each is a separate, independently-falsifiable class):
 *
 *   Index ranges
 *     - every face's plane / texsys pointers resolve inside the plane / texsys
 *       arrays (the runtime form of "planeNum < planeCount"); every vertex
 *       pointer resolves inside the vertex array; `textureId < textureCount`
 *       (the texture field is unsigned — the loader rejects a negative on-disk
 *       id at parse, so there is no -1/none sentinel to allow here).
 *     - every BSP node's `planeNum` is in [0, planeCount); each of
 *       `childFront`/`childBack` is either the leaf sentinel -1 or a node index
 *       in [0, bspCount); `numFacesSubtree` is in [0, faceCount].
 *       ENCODING NOTE: the Phase 2 notes do NOT pin a leaf encoding — the BSP
 *       array is renderer-only (map-geometry.md §10) and its node semantics are
 *       left unresolved (README PD-13). The shipped data uses `child == -1` as
 *       the sole leaf/terminal sentinel (it is the only negative child value in
 *       all 23 maps) and non-negative values as node indices, i.e. the
 *       Quake-derived negative-child convention collapsed to one sentinel. The
 *       validator accepts exactly {-1} U [0, bspCount) and rejects anything
 *       else. countA..countD now hold the runtime agree/disagree face lists
 *       (on-disk rec+16..+22; the front/back shorts at rec+8..+14 are always
 *       zero and are discarded, per bspbin.c and ParseVBMFile). The lists tile
 *       the world-face prefix [0,H) exactly once each; Map_Validate does not yet
 *       assert that tiling (the map selftest --dump-bsp probe does).
 *     - polyobj face ranges, dimmer dim-map ranges, world-actor kv indices and
 *       the dim-map face pointers are all in range.
 *
 *   Cell-grid membership oracle
 *     - for every face, recompute its 2-D AABB from its own vertices and assert
 *       it is present in EVERY cell that AABB overlaps (not merely "some cell");
 *       the same for the actor grid (origin point) and the polyobj grid
 *       (member-face AABB). This is the check the audit said was missing.
 *
 *   Structural world bounds
 *     - recompute the union of the face vertex AABBs and require it to equal
 *       `worldMins`/`worldMaxs`, and reject any face vertex lying outside that
 *       box — the real test, not the tautology the audit flagged.
 *
 * Returns MAP_OK when every check holds, MAP_ERR_FORMAT on the first violation
 * (with a message in `err`), or MAP_ERR_ARG for a NULL map / buffer. It only
 * reads the Map; it never mutates it, so a caller may validate a live map.
 */
map_result Map_Validate(const Map *map, char *err, size_t errcap);

#ifdef __cplusplus
}
#endif

#endif /* TNP_MAP_H */
