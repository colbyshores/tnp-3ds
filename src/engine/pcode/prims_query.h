/*
 * prims_query.h — QUERY family of host prims (distance / angle / line of sight /
 * actor search) and the provider seam they use to reach the map.
 *
 * Entity-memory work (distances, angles, masks, cones) is done here on the VM's
 * bound pool. Everything that needs the level — the 256-unit actor grid and the
 * segment tracer — goes through PcodeQueryProvider, implemented for the live
 * engine by world/world_query.c.
 *
 * WITHOUT A PROVIDER there is no level: nothing obstructs a trace, every position
 * is free, and the whole pool counts as one grid cell. (Retail behaves the same
 * way for a trace that starts outside the grid: 0x464420 returns "no hit".)
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_PCODE_PRIMS_QUERY_H
#define TNP_PCODE_PRIMS_QUERY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sweep-mask bits (retail block+0x4c; same values as PHYS_MASK_*). */
#define PCQ_MASK_FACES    0x1u
#define PCQ_MASK_ACTORS   0x2u
#define PCQ_MASK_POLYOBJS 0x4u

/* PcodeQueryTrace.kind — the values the *Verbose prims push. */
#define PCQ_HIT_NONE   0
#define PCQ_HIT_ENTITY 1   /* an actor cylinder, or a polyobj's owning entity */
#define PCQ_HIT_WORLD  2   /* a static world face                             */

typedef struct PcodeQueryTrace {
    int      kind;        /* PCQ_HIT_*                                        */
    int      entity;      /* pool index for PCQ_HIT_ENTITY, else -1           */
    uint32_t faceFlags;   /* MapFace.flags for PCQ_HIT_WORLD, else 0          */
    float    pos[3];      /* where the segment stopped                        */
} PcodeQueryTrace;

typedef struct PcodeQueryProvider {
    void *user;

    /*
     * Actors linked into the grid cells the square centre +/- radius covers, in
     * retail walk order (rows, then columns, then the cell list), keeping those
     * with (+0x54 & maskA) && (+0x58 & maskB). `self` is left out. Writes at most
     * `cap` slots and returns how many. No distance test: the callers own it.
     */
    int (*gather)(void *user, int self, const float center[3], float radius,
                  uint32_t maskA, uint32_t maskB, int *outSlots, int cap);

    /*
     * Point trace from -> to over PCQ_MASK_* (retail move mode 0, 0x464310).
     * Returns nonzero on a hit; `out` is always filled. `self` is a pool index
     * whose own cylinder is ignored, or -1.
     */
    int (*trace)(void *user, const float from[3], const float to[3],
                 uint32_t mask, int self, PcodeQueryTrace *out);

    /* Nonzero when entity `index`'s own hull would overlap something at `pos`
     * (retail 0x45fb00 as checkPosition calls it). */
    int (*blocked)(void *user, int index, const float pos[3]);

    /* Nonzero when `mover`'s hull can slide in a straight line to where `target`
     * stands; reaching the target itself counts (retail 0x46e9d0). */
    int (*clearMotion)(void *user, int mover, int target);

    /* 1 when turning polyobj entity `door` by +10 degrees carries its tip away from
     * `pos`, -1 otherwise (retail 0x46c290). */
    int (*swing)(void *user, int door, const float pos[3]);
} PcodeQueryProvider;

/* Borrowed; must stay valid until replaced. NULL removes it. */
void PcodePrimsQuery_SetProvider(const PcodeQueryProvider *provider);
const PcodeQueryProvider *PcodePrimsQuery_Provider(void);

/*
 * The retail body of findNonThinkingVisible (0x46b4d0) over a pool of `count`
 * 444-byte entities: fills `out` (at most `cap`) with the matching slots in push
 * order and returns the number found. maxCount stops the search when the count
 * EQUALS it, so 0 and negatives mean unlimited.
 */
int PcodePrimsQuery_FindNonThinking(const void *poolBase, int count, int self,
                               uint32_t maskA, uint32_t maskB, float minDist,
                               float maxDist, int maxCount, float hCone,
                               float vCone, float pitchRef, int *out, int cap);

/* Registers the family (also declared in prims_internal.h). */
void PcodePrimsQuery_Init(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_PCODE_PRIMS_QUERY_H */
