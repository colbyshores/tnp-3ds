/*
 * prims_query.c — the QUERY family of host prims: distances, angles, line of
 * sight, position checks, and actor counts / searches.
 *
 * Every prim cites its retail address and the line of its decompiled body in
 * tnp_decompiled.c ("decomp N"). Where the decompiler dropped x87 operands (the
 * acos arguments, int-vs-float argument loads) the values come from the
 * disassembly of research/bin/tnp_z_extract/tnp.exe.
 *
 * Conventions shared by the whole family (PINNED):
 *   - An integer/entity argument tagged float is rounded (FUN_0043e510).
 *   - A float argument with any other tag is CONVERTED from int (`fild`).
 *   - Finders push each entity (tag 5) as they find it and then the count
 *     (tag 1), and stop when the count EQUALS the cap: 0 or negative = no limit.
 *   - Cone arguments are full angles; the tests compare against half of them.
 *
 * PORT DECISIONS
 *   PD-Q1  An entity index outside the pool: retail reads whatever memory lies
 *          there. The port substitutes an all-zero entity, so the prim still
 *          returns its normal result shape and never touches foreign memory.
 *   PD-Q2  acos arguments are clamped to [-1,1] everywhere. Retail clamps only in
 *          the pitch prims; elsewhere rounding could hand the CRT 1.0000001.
 *   PD-Q3  The angle-wrap loops are bounded; retail spins forever on an angle so
 *          large that subtracting 2*pi does not change it.
 *   PD-Q4  Actor-list order inside one grid cell is descending slot. Retail walks
 *          the cell list most-recently-linked first; the port keeps no such list.
 *   PD-Q5  Line-of-sight prims pass the looking entity as the trace's `self`.
 *          Retail sets that field only in clearLineOfSightVerbose and leaves it
 *          uninitialised elsewhere. The start point is inside the looker's own
 *          cylinder, which the retail cylinder test never reports, so the answer
 *          only differs for a zero-size looker.
 *
 * Provenance: spec-derived (GPL v2 posture), see prims_query.h.
 */
#include "prims_internal.h"
#include "prims_query.h"

#define PQ_O_NAME       0x1cu
#define PQ_O_OWNER      0x24u
#define PQ_O_MASK_A     0x54u
#define PQ_O_MASK_B     0x58u
#define PQ_O_THINK      0x64u
#define PQ_O_ORIGIN     0x68u
#define PQ_O_YAW        0xa4u
#define PQ_O_HEIGHT     0xe0u
#define PQ_O_HEALTH     0xecu
#define PQ_F_POLYOBJ    0x8000u      /* +0x11c bit 15: origin is not a "feet" point */

#define PQ_MAX_SLOTS    512
#define PQ_TWO_PI       6.2831855f
#define PQ_HALF_PI      1.5707964f   /* 0x3fc90fdb */
#define PQ_WRAP_LIMIT   3.1416927410125735  /* 0x4e4a68: not pi, 1e-4 above it */

static const PcodeQueryProvider *g_query;

void PcodePrimsQuery_SetProvider(const PcodeQueryProvider *provider) { g_query = provider; }
const PcodeQueryProvider *PcodePrimsQuery_Provider(void) { return g_query; }

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static const uint8_t *pq_ent(PcodeVm *vm, int index)
{
    static const uint8_t none[PRIMI_ENT_SIZE];
    const uint8_t *e = primi_ent(vm, index);

    return (e != NULL) ? e : none;                              /* PD-Q1 */
}

static void pq_origin(const uint8_t *e, float out[3])
{
    memcpy(out, e + PQ_O_ORIGIN, 3u * sizeof (float));
}

/* Origin raised by `frac` of the entity's height. */
static void pq_raised(const uint8_t *e, float frac, float out[3])
{
    pq_origin(e, out);
    out[2] += primi_getf(e, PQ_O_HEIGHT) * frac;
}

/* The eye rule of 0x46e6f0 / 0x469960: mid-height, except that a polyobj's origin
 * is used as is. */
static void pq_eye(const uint8_t *e, float out[3])
{
    uint32_t flags = (uint32_t)primi_geti(e, PRIMI_O_FLAGS);

    pq_raised(e, (flags & PQ_F_POLYOBJ) != 0u ? 0.0f : 0.5f, out);
}

static void pq_delta(const uint8_t *from, const uint8_t *to, float d[3])
{
    float a[3], b[3];

    pq_origin(from, a);
    pq_origin(to, b);
    d[0] = b[0] - a[0];
    d[1] = b[1] - a[1];
    d[2] = b[2] - a[2];
}

static float pq_len(float x, float y, float z)
{
    return sqrtf(x * x + y * y + z * z);
}

/* FUN_0043e720: normalise, leaving a vector shorter than 1e-10 untouched. */
static void pq_normalize(float v[3])
{
    float l = pq_len(v[0], v[1], v[2]);

    if (l > 1e-10f) {
        v[0] /= l;
        v[1] /= l;
        v[2] /= l;
    }
}

static float pq_acos(float c)
{
    if (c > 1.0f)
        c = 1.0f;
    if (c < -1.0f)
        c = -1.0f;
    return acosf(c);
}

/* An acos result reflected into the lower half turn when `side` is negative. */
static float pq_full_angle(float c, float side)
{
    float a = pq_acos(c);

    return (side < 0.0f) ? PQ_TWO_PI - a : a;
}

/* Heading of (dx,dy) in [0, 2*pi]; 0 when shorter than 0.001 (0x45a7c0,
 * 0x46cfb0). `len` is the divisor, which is not always the 2-D length. */
static float pq_heading(float dx, float dy, float len)
{
    float a = (len < 0.001f) ? 0.0f : pq_acos(dx / len);

    return (dy < 0.0f) ? PQ_TWO_PI - a : a;
}

/* The finders' cone test: |a - b| reduced below 2*pi lies within half of `cone`
 * of zero, from either side. */
static int pq_in_cone(float a, float b, float cone)
{
    float diff = fabsf(a - b);
    float half = cone * 0.5f;

    if (diff >= PQ_TWO_PI)
        diff = fmodf(diff, PQ_TWO_PI);                          /* PD-Q3 */
    return diff >= PQ_TWO_PI - half || diff <= half;
}

static int pq_push_float(PcodeVm *vm, float f)
{
    PcodeValue v;

    v.tag = (uint8_t)PCV_FLOAT;
    v.v.f = f;
    return PcodeVm_Push(vm, v);
}

/* Nonzero = hit. `out` is always valid. */
static int pq_trace(const float from[3], const float to[3], uint32_t mask, int self,
                    PcodeQueryTrace *out)
{
    memset(out, 0, sizeof *out);
    out->entity = -1;
    memcpy(out->pos, to, sizeof out->pos);
    if (g_query == NULL || g_query->trace == NULL)
        return 0;
    return g_query->trace(g_query->user, from, to, mask, self, out);
}

/* FUN_0046e6f0 (decomp 97209): eye to eye through faces, actors and polyobjs.
 * Clear when nothing is hit or when the thing hit IS the target. */
static int pq_los(const uint8_t *a, int ai, const uint8_t *b, int bi)
{
    PcodeQueryTrace tr;
    float           from[3], to[3];

    pq_eye(a, from);
    pq_eye(b, to);
    if (!pq_trace(from, to, PCQ_MASK_FACES | PCQ_MASK_ACTORS | PCQ_MASK_POLYOBJS,
                  ai, &tr))
        return 1;
    return tr.kind == PCQ_HIT_ENTITY && tr.entity == bi;
}

/* FUN_0046e4f0 (decomp 97097): point to point, static world and polyobjs only. */
static int pq_los_points(const float from[3], const float to[3])
{
    PcodeQueryTrace tr;

    return !pq_trace(from, to, PCQ_MASK_FACES | PCQ_MASK_POLYOBJS, -1, &tr);
}

/*
 * Candidate slots around `center` in push order. With no provider the pool is one
 * cell, walked in PD-Q4 order. Only live entities can be linked into the grid.
 */
static int pq_gather(const uint8_t *base, int count, int self, const float center[3],
                     float radius, uint32_t maskA, uint32_t maskB,
                     int out[PQ_MAX_SLOTS])
{
    int i, n = 0;

    if (g_query != NULL && g_query->gather != NULL) {
        int k = g_query->gather(g_query->user, self, center, radius, maskA, maskB,
                                out, PQ_MAX_SLOTS);
        for (i = 0; i < k; i++) {
            if (out[i] >= 0 && out[i] < count)
                out[n++] = out[i];
        }
        return n;
    }
    if (count > PQ_MAX_SLOTS)
        count = PQ_MAX_SLOTS;
    for (i = count - 1; i >= 0; i--) {
        const uint8_t *e = base + (size_t)i * PRIMI_ENT_SIZE;

        if (i != self && primi_live(e) &&
            ((uint32_t)primi_geti(e, PQ_O_MASK_A) & maskA) != 0u &&
            ((uint32_t)primi_geti(e, PQ_O_MASK_B) & maskB) != 0u)
            out[n++] = i;
    }
    return n;
}

static int pq_gather_vm(PcodeVm *vm, int self, const uint8_t *me, float radius,
                        const PcodeValue *masks, int out[PQ_MAX_SLOTS])
{
    float c[3];

    if (vm == NULL || vm->entityPoolBase == NULL)
        return 0;
    pq_origin(me, c);
    return pq_gather((const uint8_t *)vm->entityPoolBase, vm->selfPoolCount, self, c,
                     radius, (uint32_t)primi_int(&masks[0]),
                     (uint32_t)primi_int(&masks[1]), out);
}

/* ------------------------------------------------------------------ */
/* Distance and angles                                                 */
/* ------------------------------------------------------------------ */

/* distToActor(a, b) — 0x46c830, decomp 95608: 3-D distance between origins. */
static int prim_dist_to_actor(PcodeVm *vm, const PcodeValue *args, int argc,
                              PcodeValue *ret)
{
    float d[3];

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    pq_delta(pq_ent(vm, primi_int(&args[0])), pq_ent(vm, primi_int(&args[1])), d);
    primi_ret_float(ret, pq_len(d[0], d[1], d[2]));
    return PCODE_PRIM_OK;
}

/* distToActorCompare(a, b, range) — 0x46c8c0, decomp 95649: int 1 when b is at least
 * `range` away, -1 when it is closer. */
static int prim_dist_compare(PcodeVm *vm, const PcodeValue *args, int argc,
                             PcodeValue *ret)
{
    float d[3], range;

    primi_ret_void(ret);
    if (argc != 3)
        return PCODE_PRIM_ERR_ARG;
    pq_delta(pq_ent(vm, primi_int(&args[0])), pq_ent(vm, primi_int(&args[1])), d);
    range = primi_float(&args[2]);
    primi_ret_int(ret, range * range <= d[0] * d[0] + d[1] * d[1] + d[2] * d[2] ? 1 : -1);
    return PCODE_PRIM_OK;
}

/* atan(x) — 0x45c000, decomp 82519: fpatan(x, 1). */
static int prim_atan(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    (void)vm;
    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    primi_ret_float(ret, atanf(primi_float(&args[0])));
    return PCODE_PRIM_OK;
}

/* Shift heading h by whole turns until it is within half a turn of yaw. */
static float pq_near_yaw(float h, float yaw)
{
    int guard;

    for (guard = 0; guard < 4096 && (double)fabsf(h - yaw) > PQ_WRAP_LIMIT; guard++)
        h += (h <= yaw) ? PQ_TWO_PI : -PQ_TWO_PI;               /* PD-Q3 */
    return h;
}

/* shortestAngleToActor(a, b) — 0x45a7c0, decomp 81178: the heading from a to b,
 * shifted by whole turns until it is within half a turn of a's yaw. It returns
 * that HEADING, not the difference from the yaw. */
static int prim_shortest_angle(PcodeVm *vm, const PcodeValue *args, int argc,
                               PcodeValue *ret)
{
    const uint8_t *a, *b;
    float          d[3], h;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    a = pq_ent(vm, primi_int(&args[0]));
    b = pq_ent(vm, primi_int(&args[1]));
    pq_delta(a, b, d);
    h = pq_heading(d[0], d[1], pq_len(d[0], d[1], 0.0f));
    primi_ret_float(ret, pq_near_yaw(h, primi_getf(a, PQ_O_YAW)));
    return PCODE_PRIM_OK;
}

/* shortestAngleToVector(a, x, y, z) — 0x45a920, decomp 81247: the same for a point.
 * z is never read. A point within 0.001 of a gives a plain 0, not a value near the
 * yaw as shortestAngleToActor would. */
static int prim_shortest_angle_vec(PcodeVm *vm, const PcodeValue *args, int argc,
                                   PcodeValue *ret)
{
    const uint8_t *a;
    float          o[3], dx, dy, len, h = 0.0f;

    primi_ret_void(ret);
    if (argc != 4)
        return PCODE_PRIM_ERR_ARG;
    a = pq_ent(vm, primi_int(&args[0]));
    pq_origin(a, o);
    dx = primi_float(&args[1]) - o[0];
    dy = primi_float(&args[2]) - o[1];
    len = pq_len(dx, dy, 0.0f);
    if (len > 0.001f)
        h = pq_near_yaw(pq_heading(dx, dy, len), primi_getf(a, PQ_O_YAW));
    primi_ret_float(ret, h);
    return PCODE_PRIM_OK;
}

/* angleToXY(a, x, y) — 0x46cfb0, decomp 96027: heading from a to a point, in
 * [0, 2*pi]; not adjusted to the yaw. */
static int prim_angle_to_xy(PcodeVm *vm, const PcodeValue *args, int argc,
                            PcodeValue *ret)
{
    float o[3], dx, dy;

    primi_ret_void(ret);
    if (argc != 3)
        return PCODE_PRIM_ERR_ARG;
    pq_origin(pq_ent(vm, primi_int(&args[0])), o);
    dx = primi_float(&args[1]) - o[0];
    dy = primi_float(&args[2]) - o[1];
    primi_ret_float(ret, pq_heading(dx, dy, pq_len(dx, dy, 0.0f)));
    return PCODE_PRIM_OK;
}

/*
 * Common part of the pitch prims: 0 when the points are level within 0.01,
 * -/+ pi/2 when they are stacked, else the unsigned elevation with *down telling
 * the caller which way it goes.
 */
static float pq_elevation(const float from[3], const float to[3], int *down)
{
    float v[3], h[3];

    *down = 0;
    if (fabsf(from[2] - to[2]) < 0.01f)
        return 0.0f;
    if (fabsf(from[0] - to[0]) < 0.01f && fabsf(from[1] - to[1]) < 0.01f)
        return (to[2] < from[2]) ? -PQ_HALF_PI : PQ_HALF_PI;
    v[0] = h[0] = to[0] - from[0];
    v[1] = h[1] = to[1] - from[1];
    v[2] = to[2] - from[2];
    h[2] = 0.0f;
    pq_normalize(v);
    pq_normalize(h);
    *down = v[2] < 0.0f;
    return pq_acos(v[0] * h[0] + v[1] * h[1] + v[2] * h[2]);
}

/* pitchToActor(a, b) — 0x45ac20, decomp 81442: elevation from origin to origin. A
 * downward pitch comes back as 2*pi - angle, except straight down (-pi/2). */
static int prim_pitch_to_actor(PcodeVm *vm, const PcodeValue *args, int argc,
                               PcodeValue *ret)
{
    float a[3], b[3], p;
    int   down;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    pq_origin(pq_ent(vm, primi_int(&args[0])), a);
    pq_origin(pq_ent(vm, primi_int(&args[1])), b);
    p = pq_elevation(a, b, &down);
    primi_ret_float(ret, down ? PQ_TWO_PI - p : p);
    return PCODE_PRIM_OK;
}

/* pitchToActorFireOffset(a, b) — 0x45ae00, decomp 81510: the same between points at
 * 3/4 of each entity's height, but a downward pitch is simply NEGATIVE here. */
static int prim_pitch_fire_offset(PcodeVm *vm, const PcodeValue *args, int argc,
                                  PcodeValue *ret)
{
    float a[3], b[3], p;
    int   down;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    pq_raised(pq_ent(vm, primi_int(&args[0])), 0.75f, a);
    pq_raised(pq_ent(vm, primi_int(&args[1])), 0.75f, b);
    p = pq_elevation(a, b, &down);
    primi_ret_float(ret, down ? -p : p);
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Line of sight                                                       */
/* ------------------------------------------------------------------ */

/* clearLineOfSight(a, b) — 0x469900, decomp 93420. */
static int prim_clear_los(PcodeVm *vm, const PcodeValue *args, int argc,
                          PcodeValue *ret)
{
    int a, b;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    a = primi_int(&args[0]);
    b = primi_int(&args[1]);
    primi_ret_int(ret, pq_los(pq_ent(vm, a), a, pq_ent(vm, b), b));
    return PCODE_PRIM_OK;
}

/* clearLineOfSightNoActors(a, b) — 0x469960, decomp 93455 + 0x46e590: eye to eye
 * ignoring actors; a polyobj that is itself the target still counts as clear. */
static int prim_clear_los_no_actors(PcodeVm *vm, const PcodeValue *args, int argc,
                                    PcodeValue *ret)
{
    PcodeQueryTrace tr;
    float           from[3], to[3];
    int             b, clear;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    b = primi_int(&args[1]);
    pq_eye(pq_ent(vm, primi_int(&args[0])), from);
    pq_eye(pq_ent(vm, b), to);
    clear = !pq_trace(from, to, PCQ_MASK_FACES | PCQ_MASK_POLYOBJS, -1, &tr) ||
            (tr.kind == PCQ_HIT_ENTITY && tr.entity == b);
    primi_ret_int(ret, clear);
    return PCODE_PRIM_OK;
}

/* clearLineOfSightPosNoActors(a, x, y, z) — 0x469be0, decomp 93617: from a's ORIGIN
 * (no eye height) to a point, ignoring actors. */
static int prim_clear_los_pos_no_actors(PcodeVm *vm, const PcodeValue *args,
                                        int argc, PcodeValue *ret)
{
    float from[3], to[3];

    primi_ret_void(ret);
    if (argc != 4)
        return PCODE_PRIM_ERR_ARG;
    pq_origin(pq_ent(vm, primi_int(&args[0])), from);
    to[0] = primi_float(&args[1]);
    to[1] = primi_float(&args[2]);
    to[2] = primi_float(&args[3]);
    primi_ret_int(ret, pq_los_points(from, to));
    return PCODE_PRIM_OK;
}

/*
 * The five results of the verbose prims (0x469c80, decomp 93671): z, y, x of the
 * hit as floats, then the detail, then the kind on top of the stack.
 *   kind 0  nothing hit: everything zero
 *   kind 1  entity hit:  detail = its index (pushed with the INT tag)
 *   kind 2  world face:  detail = the face's flag word
 */
static int pq_push_verbose(PcodeVm *vm, const float from[3], const float to[3],
                           int self)
{
    PcodeQueryTrace tr;
    int             detail;

    if (!pq_trace(from, to, PCQ_MASK_FACES | PCQ_MASK_ACTORS | PCQ_MASK_POLYOBJS,
                  self, &tr)) {
        memset(&tr, 0, sizeof tr);
    }
    detail = (tr.kind == PCQ_HIT_WORLD) ? (int)tr.faceFlags : tr.entity;
    if (pq_push_float(vm, tr.pos[2]) != 0 || pq_push_float(vm, tr.pos[1]) != 0 ||
        pq_push_float(vm, tr.pos[0]) != 0 ||
        primi_push(vm, (uint8_t)PCV_INT, detail) != 0 ||
        primi_push(vm, (uint8_t)PCV_INT, tr.kind) != 0)
        return PCODE_PRIM_ERR_STATE;
    return PCODE_PRIM_OK;
}

/* clearLineOfSightVerbose(a, b) — 0x469dc0, decomp 93723: mid-height to mid-height
 * for BOTH ends, with no polyobj exception. The target is not treated specially:
 * reaching it reports kind 1 with its index. */
static int prim_clear_los_verbose(PcodeVm *vm, const PcodeValue *args, int argc)
{
    float from[3], to[3];
    int   a;

    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    a = primi_int(&args[0]);
    pq_raised(pq_ent(vm, a), 0.5f, from);
    pq_raised(pq_ent(vm, primi_int(&args[1])), 0.5f, to);
    return pq_push_verbose(vm, from, to, a);
}

/* clearLineOfSightPosVerbose(a, x, y, z) — 0x46a2f0, decomp 93962: a's mid-height
 * to a point. */
static int prim_clear_los_pos_verbose(PcodeVm *vm, const PcodeValue *args, int argc)
{
    float from[3], to[3];
    int   a;

    if (argc != 4)
        return PCODE_PRIM_ERR_ARG;
    a = primi_int(&args[0]);
    pq_raised(pq_ent(vm, a), 0.5f, from);
    to[0] = primi_float(&args[1]);
    to[1] = primi_float(&args[2]);
    to[2] = primi_float(&args[3]);
    return pq_push_verbose(vm, from, to, a);
}

/* clearLineOfSightPosPosVerbose(x0,y0,z0, x1,y1,z1) — 0x46a3b0, decomp 94019. */
static int prim_clear_los_pos_pos_verbose(PcodeVm *vm, const PcodeValue *args,
                                          int argc)
{
    float p[6];
    int   i;

    if (argc != 6)
        return PCODE_PRIM_ERR_ARG;
    for (i = 0; i < 6; i++)
        p[i] = primi_float(&args[i]);
    return pq_push_verbose(vm, &p[0], &p[3], -1);
}

/* checkPosition(a, x, y, z) — 0x469760, decomp 93312: int 1 when a's hull would
 * overlap nothing at that point, 0 when it would. The entity is not moved. */
static int prim_check_position(PcodeVm *vm, const PcodeValue *args, int argc,
                               PcodeValue *ret)
{
    float pos[3];
    int   a, blocked = 0;

    primi_ret_void(ret);
    if (argc != 4)
        return PCODE_PRIM_ERR_ARG;
    a = primi_int(&args[0]);
    pos[0] = primi_float(&args[1]);
    pos[1] = primi_float(&args[2]);
    pos[2] = primi_float(&args[3]);
    if (g_query != NULL && g_query->blocked != NULL && primi_ent(vm, a) != NULL)
        blocked = g_query->blocked(g_query->user, a, pos);
    primi_ret_int(ret, blocked == 0);
    return PCODE_PRIM_OK;
}

/* clearLineOfMotion(a, b) — 0x46a6e0, decomp 94180: could a slide its hull straight
 * to b's position? */
static int prim_clear_motion(PcodeVm *vm, const PcodeValue *args, int argc,
                             PcodeValue *ret)
{
    int a, b, clear = 1;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    a = primi_int(&args[0]);
    b = primi_int(&args[1]);
    if (g_query != NULL && g_query->clearMotion != NULL && primi_ent(vm, a) != NULL &&
        primi_ent(vm, b) != NULL)
        clear = g_query->clearMotion(g_query->user, a, b);
    primi_ret_int(ret, clear != 0);
    return PCODE_PRIM_OK;
}

/* swingDirection(door, actor) — 0x46c290, decomp 95467: float 1.0 when opening the
 * polyobj by a positive yaw swings its tip away from the actor, else -1.0. Retail
 * aborts on an entity that is not a polyobj; the port answers -1.0. */
static int prim_swing_direction(PcodeVm *vm, const PcodeValue *args, int argc,
                                PcodeValue *ret)
{
    float pos[3];
    int   door, dir = -1;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    door = primi_int(&args[0]);
    pq_origin(pq_ent(vm, primi_int(&args[1])), pos);
    if (g_query != NULL && g_query->swing != NULL && primi_ent(vm, door) != NULL)
        dir = g_query->swing(g_query->user, door, pos);
    primi_ret_float(ret, dir > 0 ? 1.0f : -1.0f);
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Counting                                                            */
/* ------------------------------------------------------------------ */

/* countActors(maskA, maskB) — 0x44ef10, decomp 70083: live entities other than the
 * running one that match both type masks. */
static int prim_count_actors(PcodeVm *vm, const PcodeValue *args, int argc,
                             PcodeValue *ret)
{
    uint32_t maskA, maskB;
    int      i, n = 0;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    maskA = (uint32_t)primi_int(&args[0]);
    maskB = (uint32_t)primi_int(&args[1]);
    for (i = 0; vm != NULL && i < vm->selfPoolCount; i++) {
        const uint8_t *e = primi_ent(vm, i);

        if (e != NULL && i != vm->selfIndex && primi_live(e) &&
            ((uint32_t)primi_geti(e, PQ_O_MASK_A) & maskA) != 0u &&
            ((uint32_t)primi_geti(e, PQ_O_MASK_B) & maskB) != 0u)
            n++;
    }
    primi_ret_int(ret, n);
    return PCODE_PRIM_OK;
}

/* countActorsNamed(nameIndex) — 0x44f230, decomp 70267: live entities other than
 * the running one whose +0x1c equals the string index. Retail tags this count as an
 * ENTITY (5), unlike countActors. */
static int prim_count_actors_named(PcodeVm *vm, const PcodeValue *args, int argc,
                                   PcodeValue *ret)
{
    int i, name, n = 0;

    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    name = primi_name_id(vm, &args[0]);
    for (i = 0; vm != NULL && i < vm->selfPoolCount; i++) {
        const uint8_t *e = primi_ent(vm, i);

        if (e != NULL && i != vm->selfIndex && primi_live(e) &&
            primi_geti(e, PQ_O_NAME) == name)
            n++;
    }
    primi_ret_ent(ret, n);
    return PCODE_PRIM_OK;
}

/* countActorsInRange(self, maskA, maskB, range) — 0x44f3f0, decomp 70368. */
static int prim_count_actors_in_range(PcodeVm *vm, const PcodeValue *args, int argc,
                                      PcodeValue *ret)
{
    const uint8_t *me;
    int            slots[PQ_MAX_SLOTS];
    float          range, d[3];
    int            self, i, k, n = 0;

    primi_ret_void(ret);
    if (argc != 4)
        return PCODE_PRIM_ERR_ARG;
    self = primi_int(&args[0]);
    range = primi_float(&args[3]);
    me = pq_ent(vm, self);
    k = pq_gather_vm(vm, self, me, range, &args[1], slots);
    for (i = 0; i < k; i++) {
        pq_delta(me, pq_ent(vm, slots[i]), d);
        if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= range * range)
            n++;
    }
    primi_ret_int(ret, n);
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Finders                                                             */
/* ------------------------------------------------------------------ */

/*
 * Shared body of findVisibleActorsInRange (0x44fea0, decomp 70922) and
 * findVisibleNoActorActorsInRange (0x4503f0, decomp 71222):
 *   (self, maskA, maskB, minDist, maxDist, cap, hCone, vCone)
 * Horizontal: the heading to the actor against self's yaw. Vertical: the elevation
 * magnitude against level — self's pitch plays no part.
 *
 * Two retail quirks, both confirmed in the disassembly and reproduced because they
 * decide which actors scripts get:
 *   - An actor whose dx, dy and dz are ALL below 0.001 is accepted outright, with no
 *     distance, cone or sight test. It reads like a "same position" shortcut
 *     missing its fabs: every gridded actor to the south-west and not above passes.
 *   - The heading divides dx by the 3-D distance, so it drifts from the true
 *     bearing as the height difference grows.
 *
 * They differ in the sight test (eye to eye through everything, versus self's
 * ORIGIN to 3/4 of the target's height through walls and polyobjs only) and in that
 * only the first skips the actor named by self's +0x24 owner link.
 */
static int pq_find_visible(PcodeVm *vm, const PcodeValue *args, int argc,
                           int throughActors)
{
    const uint8_t *me;
    int            slots[PQ_MAX_SLOTS];
    float          minD, maxD, hCone, vCone, yaw;
    int            self, cap, owner, i, k, n = 0;

    if (argc != 8)
        return PCODE_PRIM_ERR_ARG;
    self = primi_int(&args[0]);
    minD = primi_float(&args[3]);
    maxD = primi_float(&args[4]);
    cap = primi_int(&args[5]);
    hCone = primi_float(&args[6]);
    vCone = primi_float(&args[7]);
    me = pq_ent(vm, self);
    yaw = primi_getf(me, PQ_O_YAW);
    owner = primi_geti(me, PQ_O_OWNER);
    k = pq_gather_vm(vm, self, me, maxD, &args[1], slots);

    for (i = 0; i < k; i++) {
        const uint8_t *e = pq_ent(vm, slots[i]);
        float          d[3], flat2, dist2;

        if (!throughActors && owner >= 0 && owner == slots[i])
            continue;
        pq_delta(me, e, d);
        if (!(d[0] < 0.001f && d[1] < 0.001f && d[2] < 0.001f)) {
            float v[3];

            flat2 = d[0] * d[0] + d[1] * d[1];
            dist2 = d[2] * d[2] + flat2;
            if (!(dist2 >= minD * minD && dist2 <= maxD * maxD))
                continue;
            if (!pq_in_cone(yaw, pq_heading(d[0], d[1], sqrtf(dist2)), hCone))
                continue;
            v[0] = 0.0f;
            v[1] = sqrtf(flat2);
            v[2] = d[2];
            pq_normalize(v);
            if (!pq_in_cone(pq_acos(v[1]), 0.0f, vCone))
                continue;
            if (throughActors) {
                float from[3], to[3];

                pq_origin(me, from);
                pq_raised(e, 0.75f, to);
                if (!pq_los_points(from, to))
                    continue;
            } else if (!pq_los(me, self, e, slots[i])) {
                continue;
            }
        }
        if (primi_push(vm, (uint8_t)PCV_ENTITY, slots[i]) != 0)
            return PCODE_PRIM_ERR_STATE;
        if (++n == cap)
            break;
    }
    return primi_push(vm, (uint8_t)PCV_INT, n) != 0 ? PCODE_PRIM_ERR_STATE
                                                    : PCODE_PRIM_OK;
}

static int prim_find_visible(PcodeVm *vm, const PcodeValue *args, int argc)
{
    return pq_find_visible(vm, args, argc, 0);
}

static int prim_find_visible_no_actor(PcodeVm *vm, const PcodeValue *args, int argc)
{
    return pq_find_visible(vm, args, argc, 1);
}

/*
 * Shared body of findVisibleActorsAtPitch (0x46ac60, decomp 94556) and
 * findActorsInCone (0x46b0a0, decomp 94733), which is the same search without the
 * final sight test:
 *   (self, maskA, maskB, minDist, maxDist, cap, hCone, vCone, pitch)
 * Vertical: the angle of (distance ahead along self's yaw, dz) against `pitch`,
 * where a target below reads as 2*pi - angle. Horizontal: the 2-D heading against
 * the yaw. Neither quirk of pq_find_visible exists here.
 */
static int pq_find_cone(PcodeVm *vm, const PcodeValue *args, int argc, int needSight)
{
    const uint8_t *me;
    int            slots[PQ_MAX_SLOTS];
    float          minD, maxD, hCone, vCone, pitch, yaw, cy, sy;
    int            self, cap, i, k, n = 0;

    if (argc != 9)
        return PCODE_PRIM_ERR_ARG;
    self = primi_int(&args[0]);
    minD = primi_float(&args[3]);
    maxD = primi_float(&args[4]);
    cap = primi_int(&args[5]);
    hCone = primi_float(&args[6]);
    vCone = primi_float(&args[7]);
    pitch = primi_float(&args[8]);
    me = pq_ent(vm, self);
    yaw = primi_getf(me, PQ_O_YAW);
    cy = cosf(yaw);
    sy = sinf(yaw);
    k = pq_gather_vm(vm, self, me, maxD, &args[1], slots);

    for (i = 0; i < k; i++) {
        const uint8_t *e = pq_ent(vm, slots[i]);
        float          d[3], v[3], dist2;

        pq_delta(me, e, d);
        dist2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (!(dist2 >= minD * minD && dist2 <= maxD * maxD))
            continue;
        v[0] = 0.0f;
        v[1] = cy * d[0] + sy * d[1];
        v[2] = d[2];
        pq_normalize(v);
        if (!pq_in_cone(pq_full_angle(v[1], v[2]), pitch, vCone))
            continue;
        v[0] = d[0];
        v[1] = d[1];
        v[2] = 0.0f;
        pq_normalize(v);
        if (!pq_in_cone(pq_full_angle(v[0], v[1]), yaw, hCone))
            continue;
        if (needSight && !pq_los(me, self, e, slots[i]))
            continue;
        if (primi_push(vm, (uint8_t)PCV_ENTITY, slots[i]) != 0)
            return PCODE_PRIM_ERR_STATE;
        if (++n == cap)
            break;
    }
    return primi_push(vm, (uint8_t)PCV_INT, n) != 0 ? PCODE_PRIM_ERR_STATE
                                                    : PCODE_PRIM_OK;
}

static int prim_find_visible_at_pitch(PcodeVm *vm, const PcodeValue *args, int argc)
{
    return pq_find_cone(vm, args, argc, 1);
}

static int prim_find_in_cone(PcodeVm *vm, const PcodeValue *args, int argc)
{
    return pq_find_cone(vm, args, argc, 0);
}

/*
 * findNonThinkingVisible — 0x46b4d0, decomp 94909. Besides the masks an actor must
 * have next-think exactly -1.0 and health above 0. Despite the name there is NO
 * line-of-sight trace. The two cones live in self's yaw frame:
 *   ahead = dx*cos + dy*sin, side = dx*sin - dy*cos
 *   first  (hCone): the angle of -dz against the (ahead, dz) vector, reflected when
 *                   the actor is ahead; compared with zero
 *   second (vCone): the angle of (side, dz) against pitchRef
 */
int PcodePrimsQuery_FindNonThinking(const void *poolBase, int count, int self,
                               uint32_t maskA, uint32_t maskB, float minDist,
                               float maxDist, int maxCount, float hCone,
                               float vCone, float pitchRef, int *out, int cap)
{
    const uint8_t *base = (const uint8_t *)poolBase;
    const uint8_t *me;
    int            slots[PQ_MAX_SLOTS];
    float          c[3], cy, sy;
    int            i, k, n = 0;

    if (base == NULL || out == NULL || self < 0 || self >= count)
        return 0;
    me = base + (size_t)self * PRIMI_ENT_SIZE;
    pq_origin(me, c);
    cy = cosf(primi_getf(me, PQ_O_YAW));
    sy = sinf(primi_getf(me, PQ_O_YAW));
    k = pq_gather(base, count, self, c, maxDist, maskA, maskB, slots);

    for (i = 0; i < k && n < cap; i++) {
        const uint8_t *e = base + (size_t)slots[i] * PRIMI_ENT_SIZE;
        float          d[3], v[3], dist2, a;

        if (primi_getf(e, PQ_O_THINK) != -1.0f || primi_geti(e, PQ_O_HEALTH) <= 0)
            continue;
        pq_delta(me, e, d);
        dist2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (!(dist2 >= minDist * minDist && dist2 <= maxDist * maxDist))
            continue;
        v[0] = d[0] * cy + d[1] * sy;
        v[1] = 0.0f;
        v[2] = d[2];
        pq_normalize(v);
        a = pq_acos(-v[2]);
        if (v[0] > 0.0f)
            a = PQ_TWO_PI - a;
        if (!pq_in_cone(a, 0.0f, hCone))
            continue;
        v[0] = 0.0f;
        v[1] = d[0] * sy - d[1] * cy;
        v[2] = d[2];
        pq_normalize(v);
        if (!pq_in_cone(pq_full_angle(v[1], v[2]), pitchRef, vCone))
            continue;
        out[n++] = slots[i];
        if (n == maxCount)
            break;
    }
    return n;
}

static int prim_find_non_thinking(PcodeVm *vm, const PcodeValue *args, int argc)
{
    int slots[PQ_MAX_SLOTS];
    int i, n = 0;

    if (argc != 9 || vm == NULL)
        return PCODE_PRIM_ERR_ARG;
    n = PcodePrimsQuery_FindNonThinking(vm->entityPoolBase, vm->selfPoolCount,
                                   primi_int(&args[0]), (uint32_t)primi_int(&args[1]),
                                   (uint32_t)primi_int(&args[2]), primi_float(&args[3]),
                                   primi_float(&args[4]), primi_int(&args[5]),
                                   primi_float(&args[6]), primi_float(&args[7]),
                                   primi_float(&args[8]), slots, PQ_MAX_SLOTS);
    for (i = 0; i < n; i++) {
        if (primi_push(vm, (uint8_t)PCV_ENTITY, slots[i]) != 0)
            return PCODE_PRIM_ERR_STATE;
    }
    return primi_push(vm, (uint8_t)PCV_INT, n) != 0 ? PCODE_PRIM_ERR_STATE
                                                    : PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Registration                                                        */
/* ------------------------------------------------------------------ */

static const struct { const char *name; int arity; PcodePrimFn fn; } k_query[] = {
    { "distToActor",                 2, prim_dist_to_actor           },
    { "distToActorCompare",          3, prim_dist_compare            },
    { "atan",                        1, prim_atan                    },
    { "shortestAngleToActor",        2, prim_shortest_angle          },
    { "shortestAngleToVector",       4, prim_shortest_angle_vec      },
    { "angleToXY",                   3, prim_angle_to_xy             },
    { "pitchToActor",                2, prim_pitch_to_actor          },
    { "pitchToActorFireOffset",      2, prim_pitch_fire_offset       },
    { "clearLineOfSight",            2, prim_clear_los               },
    { "clearLineOfSightNoActors",    2, prim_clear_los_no_actors     },
    { "clearLineOfSightPosNoActors", 4, prim_clear_los_pos_no_actors },
    { "clearLineOfMotion",           2, prim_clear_motion            },
    { "swingDirection",              2, prim_swing_direction         },
    { "checkPosition",               4, prim_check_position          },
    { "countActors",                 2, prim_count_actors            },
    { "countActorsNamed",            1, prim_count_actors_named      },
    { "countActorsInRange",          4, prim_count_actors_in_range   },
};

static const struct { const char *name; int arity; PcodePrimMultiFn fn; } k_query_multi[] = {
    { "clearLineOfSightVerbose",         2, prim_clear_los_verbose         },
    { "clearLineOfSightPosVerbose",      4, prim_clear_los_pos_verbose     },
    { "clearLineOfSightPosPosVerbose",   6, prim_clear_los_pos_pos_verbose },
    { "findVisibleActorsInRange",        8, prim_find_visible              },
    { "findVisibleNoActorActorsInRange", 8, prim_find_visible_no_actor     },
    { "findVisibleActorsAtPitch",        9, prim_find_visible_at_pitch     },
    { "findActorsInCone",                9, prim_find_in_cone              },
    { "findNonThinkingVisible",          9, prim_find_non_thinking         },
};

void PcodePrimsQuery_Init(void)
{
    PcodePrim *p;
    size_t     i;

    for (i = 0; i < sizeof k_query / sizeof k_query[0]; i++) {
        if (PcodePrims_FindByName(k_query[i].name) == NULL)
            PcodePrims_Register(k_query[i].name, -1, k_query[i].arity, k_query[i].fn);
    }
    for (i = 0; i < sizeof k_query_multi / sizeof k_query_multi[0]; i++) {
        p = PcodePrims_FindByName(k_query_multi[i].name);
        if (p == NULL)
            PcodePrims_RegisterMulti(k_query_multi[i].name, -1, k_query_multi[i].arity,
                                     k_query_multi[i].fn);
    }
    /*
     * The core table has its own findNonThinkingVisible, which pushes only the count.
     * Retail pushes the entities below it and the camera script pops them (it calls
     * UnFreeze on each, SCRIPTS.RPC 0x115a1), so with a non-zero count that loop would
     * pop unrelated stack slots. If the core table registered first, its record gains
     * the full multi-value body here; the interpreter prefers multifn when set.
     */
    p = PcodePrims_FindByName("findNonThinkingVisible");
    if (p != NULL && p->multifn == NULL)
        p->multifn = prim_find_non_thinking;
}
