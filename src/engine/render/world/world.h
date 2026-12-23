/*
 * world.h — Take No Prisoners (Vampire engine) renderer BSP world-face
 * collection, Phase 3. Port of the traversal `R_RenderWorld` 0x483230 →
 * `R_RecursiveWorldNode` 0x483000 and the per-face filter of `R_EmitFace`
 * 0x48d740 + the reject head of `R_DrawFace` 0x48d890.
 *
 * THIS MODULE COLLECTS, IT DOES NOT DRAW. It produces the ordered list of world
 * faces the world pass will draw (opaque in traversal order, translucent in
 * traversal order and flagged), plus the distance each will be sorted on. No
 * projection, no spans, no framebuffer, no globals shared with the other render
 * lanes.
 *
 * EVIDENCE (every claim below cites one of these; `decomp` is
 * ~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c, read-only):
 *   research/notes/analysis/renderer.md §5   — traversal shape, node layout,
 *                                              stop flag, face cap.
 *   research/notes/analysis/renderer.md §6   — R_EmitFace dispatch/filter,
 *                                              R_DrawFace rejects.
 *   decomp R_RecursiveWorldNode 0x483000, R_SetFaceTexScale 0x482990,
 *        R_EmitFace 0x48d740, R_DrawFace 0x48d890, R_FrustumRejectFace 0x48f460,
 *        R_DrawTranslucentFaces 0x493970, ParseVBMFile BSP-node loop.
 *   research/sources/rtsource/bspbin/bspbin.c:1131-1138 + vr_defs.h:246-260
 *        — the writer's own node record, which pins the on-disk field order.
 *   src/engine/map/map.h — Map / MapFace / MapBspNode / MapPlane records.
 *
 * NODE LAYOUT — the runtime record, and the correction to §5.
 *   The on-disk node is 12 shorts + 10 short-as-floats (44 B) in the writer's
 *   order posChild, negChild, plane, numFacesSubtree, front.first, front.num,
 *   back.first, back.num, agree.first, agree.num, disagree.first, disagree.num
 *   (bspbin.c:1131-1138). The loader reads the first four shorts into runtime
 *   +0x00..+0x06, DISCARDS the next four (front/back — they are zero in all 23
 *   shipped maps), and stores the following four at runtime +0x08..+0x0e
 *   (ParseVBMFile BSP loop: four `fread`s into a throwaway temp, then four into
 *   node+0x08/+0x0a/+0x0c/+0x0e). So the runtime lists the renderer walks are
 *   the **agree** and **disagree** lists — coplanar faces whose winding agrees
 *   or disagrees with the splitting plane (FF_DISAGREE 0x20) — NOT the
 *   "front/back first/num" §5 describes. `MapBspNode.countA..countD` occupy
 *   exactly those runtime offsets, so this module reads them as
 *   agree.first/agree.num/disagree.first/disagree.num. See world/README.md PD-W1
 *   for the shipped-data evidence and the map.c defect it exposes.
 *
 * SIDE TEST — §5's `plane->type & 8` is not file data. The byte at plane+0x14
 *   is renderer scratch that `R_SetFaceTexScale` 0x482990 recomputes once per
 *   plane per frame (stamp dword at plane+0x10 vs the frame counter):
 *     bit 0x08  dot(normal, eye) - dist >  +0.25   camera on the front side
 *     bit 0x10  dot(normal, eye) - dist <  -0.25   camera on the back side
 *     bit 0x02 / 0x04  child-skip culls (see README PD-W4, not ported)
 *   This port computes the signed distance from the caller's `camPos` directly
 *   instead of reading scratch memory, which is the same predicate.
 *
 * ORDER — front side: front child, agree list, back child. Back side: back
 *   child, disagree list, front child. Neither (|d| <= 0.25): back child then
 *   front child and NO list, exactly as the original (both bits clear ⇒ neither
 *   emit branch runs). The traversal is therefore near-to-far, and
 *   `R_DrawTranslucentFaces` 0x493970 walks the deferred list in reverse to get
 *   far-to-near.
 *
 * LEAF SENTINEL — `child < 0` means leaf and is never recursed (the original
 *   tests `child > -1` before every recursion, and treats a node as real only
 *   when planeNum, front child or back child is >= 0). Shipped data uses -1 as
 *   the only negative child value in all 23 maps (map.h Map_Validate), so the
 *   port's encoding is: negative ⇒ leaf, out-of-range non-negative ⇒ leaf with
 *   a stat (the original has no bound check), in-range ⇒ node.
 *
 * FILTER — R_EmitFace 0x48d740 then the head of R_DrawFace 0x48d890:
 *     flags & 0x11000            FF_NODRAW | FF_MONSTERBLOCK → never emitted
 *     textureId == -1 (int16)    → never emitted
 *     vertexCount > 61 (int16)   → never emitted
 *     flags & 0x80006 and not FF_FLATSHADE → deferred translucent
 *   README PD-W5 records the two order divergences this port deliberately takes.
 *
 * Platform surface: none. world.c includes <stddef.h> only — no libc calls, no
 * libm (the engine-object boundary check in src/engine/Makefile whitelists no
 * math symbols, so `World_FaceDistance` carries its own float square root), and
 * it reads the Map through the MAP subsystem without mutating it. Portable C11,
 * PAL-only by omission.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_RENDER_WORLD_H
#define TNP_RENDER_WORLD_H

#include <stddef.h>

#include "map.h"
#include "r3d.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned constants                                                    */
/* ------------------------------------------------------------------ */

/* R_DrawFace 0x48d890: `if (0x3d < *(short *)(face + 0x24)) return;` — the
 * rasteriser's edge table holds 61 vertices, and the compare is SIGNED. */
#define WORLD_MAX_FACE_VERTICES 61

/* R_EmitFace 0x48d740: `if (0xff < DAT_006b61d8)` warns
 * "Warning:  MAX_TRANSLUCENT_FACES exceeded.\n" and drops the face. The engine
 * array is fixed at 256 entries; the port keeps the same ceiling so a face that
 * the original would have dropped is dropped here too (README PD-W6). */
#define WORLD_MAX_TRANSLUCENT_FACES 256

/* R_SetFaceTexScale 0x482990: `if (0.25 < fVar1)` / `if (fVar1 < -0.25)`.
 * Inside the band the plane is treated as "camera on the plane" and neither
 * coplanar list is emitted. */
#define WORLD_SIDE_EPS 0.25f

/* Face flags, names from vr_defs.h:34-65 (see also MAP_FF_* in map.h). */
#define WORLD_FF_TRANSLUCENT   0x00000002u /* FF_TRANSLUCENT   30 percent      */
#define WORLD_FF_TRANSLUCENT2  0x00000004u /* FF_TRANSLUCENT2  more trans      */
#define WORLD_FF_FLATSHADE     0x00000010u /* FF_FLATSHADE: takes the
                                            * full-screen-light rasteriser and
                                            * is NOT deferred as translucent   */
#define WORLD_FF_DISAGREE      0x00000020u /* FF_DISAGREE    winding opposite  */
#define WORLD_FF_NODRAW        0x00001000u /* FF_NODRAW      "don't draw"      */
#define WORLD_FF_MONSTERBLOCK  0x00010000u /* FF_MONSTERBLOCK (physics bit; the
                                            * renderer also skips it)          */
#define WORLD_FF_COLORZERO     0x00080000u /* FF_COLORZERO   "render as trans" */

/* R_EmitFace skip mask `(flags & 0x11000)`. */
#define WORLD_EMIT_SKIP_MASK   (WORLD_FF_NODRAW | WORLD_FF_MONSTERBLOCK)

/* R_EmitFace translucent classes `(flags & 0x80006)`. */
#define WORLD_EMIT_TRANS_MASK  (WORLD_FF_TRANSLUCENT | WORLD_FF_TRANSLUCENT2 | \
                                WORLD_FF_COLORZERO)

/* `*(short *)(face + 0x38) == -1` in R_DrawFace. MapFace.textureId is declared
 * unsigned in map.h, so the sentinel is the 0xFFFF bit pattern read as int16
 * (README PD-W3). */
#define WORLD_NO_TEXTURE       0xFFFFu

/* Termination guards (port additions — the original trusts the BSP to be a
 * tree). A valid BSP visits every node at most once, so a visit count above
 * `bspCount` can only mean a cycle; the depth cap bounds the recursion so a
 * malformed tree cannot overflow the stack. The deepest shipped tree measured
 * (MAPS\COMPANY.VBM, 6591 nodes) is 135 levels deep, so 512 leaves 3x headroom
 * while keeping the worst-case frame count small. Both guards are reported in
 * World_Stats. */
#define WORLD_MAX_DEPTH 512

/* ------------------------------------------------------------------ */
/* Collected face                                                      */
/* ------------------------------------------------------------------ */

/*
 * One collected face. `face` always points at the caller's Map's own face
 * record (never a copy), so the projection lane can index it directly.
 *
 * `translucent` is 1 for the deferred classes (WORLD_EMIT_TRANS_MASK and not
 * FF_FLATSHADE), which the original parks in a parallel array and draws later,
 * far-to-near, in reverse traversal order.
 *
 * `dist` is the EUCLIDEAN DISTANCE from `camPos` to the centre of the face's
 * bounding box (face->mins/maxs), not to a vertex centroid — README PD-W2
 * explains the choice and why the original's translucent key is not a distance
 * at all.
 */
typedef struct WorldFace {
    const MapFace *face;
    float          dist;
    uint8_t        translucent;
    uint8_t        brush;       /* merged in from a polyobj, not from the BSP walk */
} WorldFace;

/* ------------------------------------------------------------------ */
/* Statistics                                                          */
/* ------------------------------------------------------------------ */

/*
 * Counters for the last World_CollectFaces call. The original keeps the same
 * numbers in globals (`DAT_006b61cc` faces visited, `DAT_006b61d4` faces drawn,
 * `DAT_006b61d8` translucent count); the port keeps them in one place so a test
 * can assert termination and truncation instead of trusting a face count.
 */
typedef struct World_Stats {
    int nodesCulled, facesCulled;   /* outside the screen-edge planes */
    int nodesVisited;        /* BSP nodes actually entered                     */
    int nodesWithoutPlane;   /* entered with an out-of-range planeNum (PD-W7)  */
    int leafChildren;        /* child slots that were the leaf sentinel        */
    int badChildren;         /* child slots out of [0, bspCount)               */
    int facesExamined;       /* faces handed to the filter                     */
    int facesEmitted;        /* entries written to `out`                       */
    int opaqueEmitted;
    int translucentEmitted;
    int skipMask;            /* dropped by flags & 0x11000                     */
    int noTexture;           /* dropped by textureId == -1                     */
    int tooManyVerts;        /* dropped by vertexCount > 61                    */
    int tooFewVerts;         /* dropped by vertexCount < 3 (port, PD-W5)       */
    int badFaceIndex;        /* list entry outside [0, faceCount)              */
    int droppedTransFull;    /* translucent list was full                      */
    int truncatedByCap;      /* faceCap stopped the traversal                  */
    int truncatedByOutput;   /* `max` stopped the traversal                    */
    int stoppedByNodeCap;    /* visited-node cap fired (cycle guard)           */
    int stoppedByDepth;      /* depth cap fired                                */
    int maxDepth;            /* deepest recursion reached                      */
} World_Stats;

/* ------------------------------------------------------------------ */
/* Collection                                                          */
/* ------------------------------------------------------------------ */

/*
 * World_CollectFaces — traverse the BSP from the root and collect the faces the
 * world pass would draw, in traversal order.
 *
 *   v        the built view. Reserved: the original's per-face frustum reject
 *            (R_FrustumRejectFace 0x48f460) belongs to the projection lane, and
 *            the node-level PVS / Z-range culls are not pinned (PD-W4), so this
 *            module deliberately does not read `v` yet. It is part of the
 *            signature so the caller can pass what it already has.
 *   camPos   eye position in world space; drives the plane-side test and `dist`.
 *   map      a loaded map. Read-only.
 *   out      destination array, `max` entries.
 *   max      capacity of `out`.
 *   faceCap  the per-frame face cap (the original's `_DAT_006b842c`). Negative
 *            means unlimited. The traversal aborts as soon as the collected
 *            count reaches it, exactly like the original's stop flag, which
 *            unwinds every recursion level without emitting more faces.
 *   stopOut  receives 1 when the traversal stopped early for ANY reason (cap,
 *            `max`, node cap, depth cap) and 0 otherwise. May be NULL.
 *
 * Returns the number of entries written to `out`, or -1 for a NULL map / out /
 * camPos, a non-positive `max`, or a map with no BSP.
 */
int World_CollectFaces(const Ren_View *v, const Ren_Vec3 *camPos, const Map *map,
                       WorldFace *out, int max, int faceCap, int *stopOut);

/*
 * The subtrees behind the last World_CollectFaces list: the faces [first, first + count) all
 * lie in `box` (mins then maxs), give or take WORLD_BOX_SLACK, so a renderer that finds the
 * box hidden can pass over them in one go. Sorted by `first`, a parent before what it
 * contains; only stretches of WORLD_MIN_SUBTREE faces and more, and at most
 * WORLD_MAX_SUBTREES of them. Returns the count; valid until the next collection.
 */
#define WORLD_MIN_SUBTREE  4
#define WORLD_MAX_SUBTREES 2048
#define WORLD_BOX_SLACK    2.25f    /* measured worst overhang on the 23 maps: 1.99 */
typedef struct World_Subtree {
    const float *box;
    int          first, count;
} World_Subtree;
int World_Subtrees(const World_Subtree **out);

/* Counters for the most recent World_CollectFaces on this translation unit.
 * Never NULL; zeroed at entry of every call. Single-threaded, like the engine. */
const World_Stats *World_LastStats(void);

/*
 * World_SetFarLimit — leave out what lies wholly beyond this view depth in the collections
 * that follow; 0 (the start value) = no limit. Retail has no such plane: the caller has to
 * make sure that nothing beyond could have been seen (see scene.c).
 */
void World_SetFarLimit(float depth);

/*
 * World_BoxVisible — 0 when the box lies wholly beyond a screen edge of the view the last
 * World_CollectFaces was given, else 1. Also 1 when that view had another eye, or none:
 * the answer is only ever used to skip work. For the polyobj brushes, which are in no BSP
 * leaf.
 */
int World_BoxVisible(const Ren_Vec3 *eye, const float mins[3], const float maxs[3]);

/*
 * World_FaceDistance — the `dist` this module records: Euclidean distance from
 * `camPos` to the centre of `face`'s bbox. Exposed so the translucent sort lane
 * can recompute the same key. Returns 0 for a NULL argument.
 */
float World_FaceDistance(const Ren_Vec3 *camPos, const MapFace *face);

/*
 * Partition a collected list. Both copy pointers only, in the original order,
 * so the opaque pass keeps traversal order and the translucent pass can walk
 * the result backwards for far-to-near exactly like R_DrawTranslucentFaces.
 * Each returns the number written, or -1 on a bad argument.
 */
int World_OpaqueFaces(const WorldFace *collected, int count,
                      const MapFace **out, int max);
int World_TranslucentFaces(const WorldFace *collected, int count,
                           const MapFace **out, int max);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_WORLD_H */
