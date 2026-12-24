/*
 * prims.c — PC_PRIM registry + a few self-contained host primitives.
 * Phase 3, C11. Lane: prims.h + this file + tests/prims_selftest.c. See prims.h
 * for the framework contract (calling convention PD-P1, string args PD-P2,
 * case-sensitive name binding, identity binding).
 *
 * PRIMS IMPLEMENTED HERE
 *   Every name and arity below is PINNED from research/notes/names/scripting.csv
 *   (the `PC_Prim_<name>` rows, graded V on an explicit PC_RegisterPrim binding).
 *   The semantics are pinned only where noted; the rest are PORT DECISIONS and are
 *   labelled inline. Only self-contained prims (no entity/netcode/object access)
 *   are implemented; everything else stays unregistered so the interpreter faults.
 *   The set is ordered by how often shipped scripts actually call each prim
 *   (tools/pcode/prims_called.py frequency table over SCRIPTS.RPC + DEFAULT.RPC).
 *
 *     name                 arity  pinned?          what this port does
 *     setAnim-like prims   -      -                (see NOT implemented below)
 *     dprint3              4      name+arity+body  debug print, 4 args (PD-P4)
 *     dprint               2      name+arity+body  debug print, 2 args (PD-P4)
 *     pcprint3             3      name+arity+body  console print, 3 args (PD-P4)
 *     sysprint             1      name+arity       emit the string arg via the sink
 *     fabs                 1      PINNED           ABS(float) -> float (0x45a720)
 *     pcprint              1      name+arity+body  console print, 1 arg (PD-P4)
 *     sqrt                 1      PINNED           sqrt (as retail's table) -> float
 *     dprint2              3      name+arity+body  debug print, 3 args (PD-P4)
 *     pcprint2             2      name+arity+body  console print, 2 args (PD-P4)
 *     normalizeAngle       1      PINNED           wrap radians to [-pi,pi) -> float
 *     sin                  1      name+arity       float sin (radians) -> float
 *     cos                  1      name+arity       float cos (radians) -> float
 *     floor                1      name+arity       floorf -> float
 *     atan2                2      PINNED           atan2(y=arg0, x=arg1) -> float
 *     asin                 1      PINNED           asin (radians) -> float
 *     addNormalizedAngles  2      PINNED           one-step normalised angle sum
 *     frand                1      PINNED           (float)(int)rng * 2^-15 * scale
 *                                                  -> float, rng via host seam
 *
 *   PINNED-semantics prims cite their retail body by address in the function
 *   comment above each implementation. The print prims' names/arities are pinned
 *   and their bodies are printers, but the exact rendered format is a port
 *   decision (PD-P4) because there is no console verbosity cvar here.
 *
 *   ENTITY-BOUND (Phase 3, C11): the index-taking KV prims whose bodies are
 *   pinnable AND reachable through a host seam are now implemented:
 *     - `keyValue` reads the SELF entity's world-actor KV index (selfEntity+0x134)
 *       and a host KV provider (PcodePrims_SetKvFloatProvider), returning one float.
 *     - `keyValueFor(entityIndex, key, default)` (0x453330) is keyValue for a named
 *       entity: it reads that entity's KV index from the VM entity pool
 *       (entityPoolBase + index*444 + 0x134) and resolves the key through the SAME
 *       kvIndex-keyed provider, returning one float.
 *     - `remove(entityIndex)` (0x44ed10) destroys the named entity through a host
 *       destroy seam (PcodePrims_SetDestroyProvider -> Entity_Destroy); void return.
 *     - `keyString(key, default)` (0x453a40) / `keyStringFor(entityIndex, key,
 *       default)` (0x453b10) resolve a keyed value to a STRING ID (KV_StringIdForKey,
 *       0x4972b0) tagged as a string. The id is the index of the KV value text in the
 *       loaded OBJECT's string table (FUN_00459d70 over the "PC_Strings" array
 *       PC_LoadObject builds), i.e. the same namespace as PCV_STRING_INDEX — NOT a
 *       separate map string-id space. Interning needs the object string table, so the
 *       lookup runs through a host seam (PcodePrims_SetKvStringIdProvider); with no
 *       provider every lookup misses and the default is returned.
 *     - `linkActor(entityIndex)` (0x45ab20) / `unlinkActor(entityIndex)` (0x45ab60)
 *       insert an entity into / remove it from the runtime actor grid
 *       (Actor_GridLink/Actor_GridUnlink, 0x402980/0x402a60); void return. The grid
 *       is the entity lane's Entity_GridLink/Entity_GridUnlink (entity.h), reached
 *       through a host seam (PcodePrims_SetActorGridProvider); with no provider both
 *       are void no-ops.
 *     - `linkSubactor(actorIndex, subactorIndex)` (0x45a050) attaches a subactor to
 *       an actor and `offsetSubactor(actorIndex, dx, dy, dz)` (0x45a170) offsets a
 *       subactor's position (FUN_00402f10 / FUN_00402fe0); void return. The subactor
 *       lists live in the entity pool, so both run through a host seam
 *       (PcodePrims_SetSubactorProvider); with no provider both are void no-ops.
 *     - `frand(scale)` (0x451e30) is a thin wrapper over the engine RNG FUN_004aed40:
 *       it pushes `(float)(int)rng * 2^-15 * scale` as a float. The RNG seed/state is
 *       engine-owned and unpinned, so — like the level clock on spawn — the draw is
 *       read through a host seam (PcodePrims_SetRandProvider) rather than a fabricated
 *       LCG; with no provider the draw is 0 and the prim pushes 0.0f.
 *   The former top COMPANY-spawn gaps are now implemented:
 *     - runService (0x44eaf0) dispatches through the host service seam
 *       (PcodePrims_SetServiceProvider -> World_ScriptRunService's nested VM).
 *     - setIntensityColor (0x45c200) is a pure entity-field write (packed color at
 *       +0x150, flags +0x11c), so it is self-contained.
 *     - getPlayerHandicap / setAssassinTarget / getAssassinTarget use the player
 *       mapping + handicap host seams; actorAlreadyMoving, findActorsInRange /
 *       NoGrid, angleSubactor and manyKeyStringsFor are self-contained (the last
 *       with a KV-string-find seam); particle is a void host seam.
 *   A 3-frame COMPANY run now reaches the entity ticks with no unregistered
 *   prims; the next content gaps will surface from the player-class scripts.
 *     - keyNormalFor (0x453400) pushes THREE floats (the entity's `normal` KV, or
 *       0,0,1 when absent) and manyKeyValuesFor (0x4535b0) pushes N floats plus a
 *       count int (every KV matching the key). Both are MULTI-VALUE and are now
 *       implemented through the multi-value prim path added for them: vm.h exposes
 *       PcodeVm_Push and prims.h a PcodePrimMultiFn that pushes its own results,
 *       dispatched by vm.c's vm_call_prim without a single *ret. Each reads the
 *       entity's KV index from the pool (+0x134) and reaches the map's keyed-value
 *       table through a host seam (PcodePrims_SetKvNormalProvider / SetKvFindProvider).
 *     - spawn (0x44e320) = Actor_Create at the spawner's origin+yaw + level clock and
 *       setAnim (0x452410) = SEQ_SetNextState: each body IS its subsystem (spawn /
 *       animation), none reachable from this lane, so each now runs through a host
 *       seam — PcodePrims_SetSpawnProvider (Entity_Spawn + the +0x24/+0x64 stamps,
 *       with the level clock read from PcodePrims_SetLevelClockProvider) and
 *       PcodePrims_SetSetAnimProvider (SEQ_SetNextState) — rather than being stubbed
 *       to a fabricated success or left unregistered. With no provider installed
 *       spawn pushes -1 and setAnim is a void no-op, so both are safe to register
 *       before the entity / SEQ lanes are wired.
 *     - playSound (0x451ea0) / forceSound (0x451ef0) / stopSound (0x451fc0) are the
 *       three SOUND prims the shipped scripts actually call (prims_called.py: 129 /
 *       22 / 20 calls). Each resolves the emitter entity index + sound index and
 *       hands off to a net-message router (playSound/forceSound share net msg 0x28
 *       FUN_00478fd0, forceSound negating the sound index; stopSound uses net msg
 *       0x29 FUN_004791d0) that broadcasts to the clients that can hear it — none
 *       reaches the mixer directly (audio-subsystem.md §8). The mixer + entity pool
 *       are out of this lane's reach, so the effect runs through the host sound seam
 *       (PcodePrims_SetSoundProvider -> Audio_Play / Audio_Stop, entity-routed at the
 *       emitter's origin); with no provider all three are void no-ops. The other three
 *       sound prims the ledger lists — playSoundPlayer (0x451f50, a player-filtered
 *       variant), playSoundsOnSeq (0x45dca0 -> SEQ_PlaySounds) and soundIdForName
 *       (0x45dc70 -> SEQ_SoundIndexFromName) — are declared but NEVER called by the
 *       shipped scripts (prims_called.py), and the latter two route to the animation-
 *       owned SEQ sound table rather than the audio mixer, so they stay unregistered.
 *   Each is cited in the probe's frequency table (tests/prims_probe.c).
 *
 *   CAMERA-PATH PRIMS (this lane): the ten prims the shipping `CameraUpdatePosition`
 *   service calls but the port had left unregistered (camera-pcode-service.md F2) are
 *   now registered with their PINNED retail bodies — copyFloatToInt (0x45a330, raw-slot
 *   bit cast / int->float bits), copyIntToFloat (0x45a370, bit cast to float / float-round),
 *   cameraAngleAdjust (0x46ce90, wrap [-90,270) deg), cameraAngleAdjust2 (0x46cf20,
 *   wrap [-180,180) deg), angleToActor (0x46cc60, 2D yaw [0,2pi), zero-length -> 0),
 *   dotProduct (0x45c080, single float), crossProduct (0x45c110, MULTI, pushes z,y,x),
 *   findActor (0x44efc0, MULTI, pool scan by type mask + count, cap 126). The two that
 *   reach subsystems this lane cannot touch run through host seams: spawnXYZ (0x44e410,
 *   spawn-with-coordinates seam) and findNonThinkingVisible (0x46b4d0, actor-grid
 *   visibility seam; its grid trace + view cone are NOT pinned, only its argument
 *   resolution and int-count return are). Registering them closes the prim-fault gap
 *   that made the camera service abort before its angle state machine; the service is
 *   still NOT executed in this lane (see camera-pcode-service.md).
 *
 *   Deliberately NOT implemented: `rand`. The ledger lists it among the eight
 *   prims the shipped objects DECLARE but the engine never REGISTERS
 *   (scripting.md §7), so a port that registered `rand` would diverge from the
 *   original (which faults "Primary (rand) unregistered!"). `frand` is registered
 *   and its formula is PINNED (0x451e30), but the random draw itself is engine RNG
 *   state (FUN_004aed40, an LCG whose seed/state is not pinned here), so the value
 *   is read through the host random seam rather than a fabricated seed — the prim
 *   is registered, the RNG is not invented. The entity-bound prims whose
 *   bodies reach a subsystem this lane cannot touch directly are split two ways:
 *   those with a clean host seam are registered and run through it — keyValue /
 *   keyValueFor / keyString / keyStringFor / keyNormalFor / manyKeyValuesFor (KV
 *   table), remove (destroy), linkActor / unlinkActor (actor grid), linkSubactor /
 *   offsetSubactor (subactor lists), frand (RNG), setAnim / spawn (SEQ /
 *   Entity_Spawn), playSound / forceSound / stopSound (audio mixer), runService
 *   (service host), setIntensityColor / actorAlreadyMoving / findActorsInRange /
 *   angleSubactor / manyKeyStringsFor / the player-record prims (self-contained),
 *   particle (host seam), findActorNamed/findAllActorsNamed and moveActor
 *   (self-contained) — while the rest (postMsg, thrust, and the angleToActor /
 *   distToActor family named in the brief) stay pinned by name+arity but
 *   UNREGISTERED, so the interpreter faults on them rather than fabricating a
 *   subsystem effect.
 *
 * PORT DECISIONS
 *   PD-P1 calling convention (see prims.h): (vm, args[], argc, ret), 0 = ok.
 *   PD-P2 string args: PCV_STRING used directly; PCV_STRING_INDEX / PCV_INT
 *        rendered `<str #N>`; never deref an integer as a pointer.
 *   PD-P3 sysprint sink/format: the retail sysprint forwards its argument to the
 *        system log (Sys_Log -> PAL_Log). The exact prefix is not pinned, so this
 *        port emits the string verbatim (no prefix, no added newline — PAL_Log
 *        already terminates the line).
 *   PD-P4 dprint arg roles: retail arity is 2 but the meaning of the two
 *        arguments is not pinned. Rather than guess an order, this port renders
 *        every argument (string text, `<str #N>`, decimal int, decimal float)
 *        joined by spaces under a "dprint" tag. It is a debug print; the format
 *        is explicitly not load-bearing.
 *   PD-P5 math prims: input is taken as radians and the result is a float
 *        (float in/out, int promoted to float). Radians and the float return are
 *        the near-universal convention but are NOT pinned by the notes, so they
 *        are port decisions. A non-numeric argument is a type fault.
 *   PD-P6 registry is a fixed static table (retail: a bump arena linked list);
 *        name match is case-sensitive (matches retail lazy binding).
 *   PD-P7 identity is bound per loaded object via PcodePrims_BindIdentity because
 *        `0xffff - i` is object-specific (SCRIPTS.RPC and DEFAULT.RPC index the
 *        same prim differently).
 *   PD-P8 the log sink defaults to PAL_Log and is overridable (PcodePrims_SetLogSink).
 *
 * No libc string/memory calls and no sprintf: the integer and float formatters
 * below are hand-rolled (sprintf is not on the engine's PAL-boundary allowlist,
 * src/engine/Makefile:63). libm: sinf, cosf, floorf, plus isnan/isinf macros.
 *
 * Provenance: spec-derived (GPL v2 posture), see prims.h.
 */

#include "prims.h"
#include "prims_internal.h"

#include <math.h>
#include <string.h>

#include "pal.h"   /* PAL_Log — the default log sink */

/*
 * Angle constants, taken as the same float32 values the retail engine uses
 * (AngleNormalizeRadians / angleToLowestPositive compare against 3.1415927 and
 * step by 6.2831855). Using the identical literals keeps the port's angle wrap
 * bit-for-bit aligned with the original for in-range inputs.
 */
#define PRIM_PI      3.1415927f
#define PRIM_TWO_PI  6.2831855f
/* AngleNormalizeRadians reduces |x| above 30*pi through atan2(sin,cos) first. */
#define PRIM_30PI    94.24778f

/* ------------------------------------------------------------------ */
/* Bounded string builder (no libc, no sprintf)                        */
/* ------------------------------------------------------------------ */

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
} prim_sb;

static void sb_init(prim_sb *s, char *buf, size_t cap)
{
    s->buf = buf;
    s->cap = cap;
    s->len = 0;
    if (cap > 0) {
        buf[0] = '\0';
    }
}

static void sb_putc(prim_sb *s, char c)
{
    if (s->len + 1u < s->cap) {
        s->buf[s->len++] = c;
        s->buf[s->len]   = '\0';
    }
    /* else: silently truncate — a debug line is never worth an overflow. */
}

static void sb_puts(prim_sb *s, const char *t)
{
    if (t == NULL) {
        return;
    }
    while (*t != '\0') {
        sb_putc(s, *t++);
    }
}

/* Decimal int32 without UB at INT_MIN (negate in the unsigned domain). */
static void sb_putint(prim_sb *s, int32_t v)
{
    char    tmp[12];
    int     i = 0;
    int     neg = (v < 0);
    uint32_t u = neg ? (uint32_t)(-(v + 1)) + 1u : (uint32_t)v;

    do {
        tmp[i++] = (char)('0' + (int)(u % 10u));
        u /= 10u;
    } while (u != 0u);
    if (neg) {
        sb_putc(s, '-');
    }
    while (i > 0) {
        sb_putc(s, tmp[--i]);
    }
}

/*
 * Fixed-point float (sign, integer part, '.', 4 fractional digits, truncated).
 * NaN/Inf and out-of-range magnitudes get a short tag rather than a wrong number.
 * Only used by dprint (PD-P4), whose format is explicitly not load-bearing.
 */
static void sb_putfloat(prim_sb *s, float f)
{
    uint32_t ip;
    float    frac;
    int      k;

    if (isnan(f)) { sb_puts(s, "nan"); return; }
    if (isinf(f)) { sb_puts(s, f < 0.0f ? "-inf" : "inf"); return; }
    if (f < 0.0f) { sb_putc(s, '-'); f = -f; }
    if (f >= 1e9f) { sb_puts(s, "big"); return; }

    ip   = (uint32_t)f;
    frac = f - (float)ip;
    sb_putint(s, (int32_t)ip);
    sb_putc(s, '.');
    for (k = 0; k < 4; k++) {
        int d;
        frac *= 10.0f;
        d = (int)frac;
        if (d < 0) d = 0;
        if (d > 9) d = 9;
        sb_putc(s, (char)('0' + d));
        frac -= (float)d;
    }
}

/* ------------------------------------------------------------------ */
/* Registry storage                                                    */
/* ------------------------------------------------------------------ */

static PcodePrim g_prims[PCODE_PRIMS_MAX];
static int       g_prim_count;

/* Default sink is PAL_Log (PD-P8). PcodePrims_SetLogSink may override it. */
static void (*g_log_sink)(const char *msg) = PAL_Log;

void PcodePrims_SetLogSink(void (*sink)(const char *msg))
{
    g_log_sink = sink ? sink : PAL_Log;
}

/* Keyed-value provider seam (see prims.h). NULL until the engine installs one. */
static PcodePrimKvFloatFn g_kv_float_fn;
static void              *g_kv_float_user;

void PcodePrims_SetKvFloatProvider(PcodePrimKvFloatFn fn, void *user)
{
    g_kv_float_fn   = fn;
    g_kv_float_user = user;
}

/* Entity-destroy seam (see prims.h). NULL until the engine installs one. */
static PcodePrimDestroyFn g_destroy_fn;
static void              *g_destroy_user;

void PcodePrims_SetDestroyProvider(PcodePrimDestroyFn fn, void *user)
{
    g_destroy_fn   = fn;
    g_destroy_user = user;
}

/* Map-string-id seam for keyString/keyStringFor (see prims.h). NULL until set. */
static PcodePrimKvStringIdFn g_kv_string_id_fn;
static void                 *g_kv_string_id_user;

void PcodePrims_SetKvStringIdProvider(PcodePrimKvStringIdFn fn, void *user)
{
    g_kv_string_id_fn   = fn;
    g_kv_string_id_user = user;
}

/* Actor-grid seam for linkActor/unlinkActor (see prims.h). NULL until set. */
static PcodePrimActorGridFn g_actor_grid_fn;
static void                *g_actor_grid_user;

void PcodePrims_SetActorGridProvider(PcodePrimActorGridFn fn, void *user)
{
    g_actor_grid_fn   = fn;
    g_actor_grid_user = user;
}

/* Animation-state seam for setAnim (see prims.h). NULL until the engine sets one. */
static PcodePrimSetAnimFn g_setanim_fn;
static void              *g_setanim_user;

void PcodePrims_SetSetAnimProvider(PcodePrimSetAnimFn fn, void *user)
{
    g_setanim_fn   = fn;
    g_setanim_user = user;
}

/* Level-clock seam for spawn +0x64 (see prims.h). NULL until the engine sets one. */
static PcodePrimClockFn g_clock_fn;
static void            *g_clock_user;

void PcodePrims_SetLevelClockProvider(PcodePrimClockFn fn, void *user)
{
    g_clock_fn   = fn;
    g_clock_user = user;
}

/* Spawn seam for spawn (see prims.h). NULL until the engine sets one. */
static PcodePrimSpawnFn g_spawn_fn;
static void            *g_spawn_user;

void PcodePrims_SetSpawnProvider(PcodePrimSpawnFn fn, void *user)
{
    g_spawn_fn   = fn;
    g_spawn_user = user;
}

/* Spawn-with-coordinates seam for spawnXYZ (see prims.h). NULL until set. */
static PcodePrimSpawnXYZFn g_spawnxyz_fn;
static void               *g_spawnxyz_user;

void PcodePrims_SetSpawnXYZProvider(PcodePrimSpawnXYZFn fn, void *user)
{
    g_spawnxyz_fn   = fn;
    g_spawnxyz_user = user;
}

/* Actor-grid visibility seam for findNonThinkingVisible (see prims.h). NULL until set. */
static PcodePrimVisibleFn g_visible_fn;
static void              *g_visible_user;

void PcodePrims_SetVisibleProvider(PcodePrimVisibleFn fn, void *user)
{
    g_visible_fn   = fn;
    g_visible_user = user;
}

/* Find-all-matching-key seam for manyKeyValuesFor (see prims.h). NULL until set. */
static PcodePrimKvFindFn g_kv_find_fn;
static void             *g_kv_find_user;

void PcodePrims_SetKvFindProvider(PcodePrimKvFindFn fn, void *user)
{
    g_kv_find_fn   = fn;
    g_kv_find_user = user;
}

/* 3-float normal seam for keyNormalFor (see prims.h). NULL until set. */
static PcodePrimKvNormalFn g_kv_normal_fn;
static void               *g_kv_normal_user;

void PcodePrims_SetKvNormalProvider(PcodePrimKvNormalFn fn, void *user)
{
    g_kv_normal_fn   = fn;
    g_kv_normal_user = user;
}

#define FRAND_SCALE 3.0518509475997192e-05f   /* 0x38000100 @ 0x4e49f4 = 1/32767 */

/* Random-value seam for frand (see prims.h). NULL until the engine sets one. */
static PcodePrimRandFn g_rand_fn;
static void           *g_rand_user;

void PcodePrims_SetRandProvider(PcodePrimRandFn fn, void *user)
{
    g_rand_fn   = fn;
    g_rand_user = user;
}

uint32_t PcodePrims_Rand(void)
{
    return (g_rand_fn != NULL) ? g_rand_fn(g_rand_user) : 0u;
}

int PcodePrims_HasRand(void)
{
    return g_rand_fn != NULL;
}

/* Subactor seam for linkSubactor / offsetSubactor (see prims.h). NULL until set. */
static PcodePrimSubactorFn g_subactor_fn;
static void               *g_subactor_user;

void PcodePrims_SetSubactorProvider(PcodePrimSubactorFn fn, void *user)
{
    g_subactor_fn   = fn;
    g_subactor_user = user;
}

/* Sound seam for playSound / forceSound / stopSound (see prims.h). NULL until set. */
static PcodePrimSoundFn g_sound_fn;
static void            *g_sound_user;

void PcodePrims_SetSoundProvider(PcodePrimSoundFn fn, void *user)
{
    g_sound_fn   = fn;
    g_sound_user = user;
}

/* Unregistered-prim observer (measurement instrumentation, see prims.h). */
static void (*g_unreg_obs)(const char *name);

void PcodePrims_SetUnregisteredObserver(void (*obs)(const char *name))
{
    g_unreg_obs = obs;
}

void PcodePrims_ReportUnregistered(const char *name)
{
    if (g_unreg_obs != NULL && name != NULL)
        g_unreg_obs(name);
}

/* Case-sensitive name equality (retail lazy binding is byte-wise). */
static int prim_name_eq(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

/*
 * Shared registration path for single- and multi-value prims. Exactly one of `fn` /
 * `multifn` is non-NULL (the caller guarantees it); the other is stored NULL so the
 * interpreter can tell the two shapes apart. All validation lives here so both entry
 * points behave identically.
 */
static int prim_register(const char *name, int nativeId, int arity,
                         PcodePrimFn fn, PcodePrimMultiFn multifn)
{
    int i;

    if (name == NULL || arity < 0 || (fn == NULL && multifn == NULL)) {
        return PCODE_PRIM_ERR_STATE;
    }
    if (g_prim_count >= PCODE_PRIMS_MAX) {
        return PCODE_PRIM_ERR_STATE;
    }
    for (i = 0; i < g_prim_count; i++) {
        if (prim_name_eq(g_prims[i].name, name)) {
            return PCODE_PRIM_ERR_STATE;          /* duplicate name (PD-P6) */
        }
        if (nativeId >= 0 && g_prims[i].nativeId == nativeId) {
            return PCODE_PRIM_ERR_STATE;          /* identity already taken */
        }
    }
    g_prims[g_prim_count].name     = name;
    g_prims[g_prim_count].fn       = fn;
    g_prims[g_prim_count].multifn  = multifn;
    g_prims[g_prim_count].arity    = arity;
    g_prims[g_prim_count].nativeId = nativeId;
    g_prim_count++;
    return PCODE_PRIM_OK;
}

int PcodePrims_Register(const char *name, int nativeId, int arity, PcodePrimFn fn)
{
    return prim_register(name, nativeId, arity, fn, NULL);
}

int PcodePrims_RegisterMulti(const char *name, int nativeId, int arity,
                             PcodePrimMultiFn fn)
{
    return prim_register(name, nativeId, arity, NULL, fn);
}

int PcodePrims_BindIdentity(const char *name, int nativeId)
{
    PcodePrim *target = PcodePrims_FindByName(name);
    int        i;

    if (target == NULL) {
        return PCODE_PRIM_ERR_STATE;
    }
    if (nativeId >= 0) {
        for (i = 0; i < g_prim_count; i++) {
            if (&g_prims[i] != target && g_prims[i].nativeId == nativeId) {
                return PCODE_PRIM_ERR_STATE;
            }
        }
    }
    target->nativeId = nativeId;
    return PCODE_PRIM_OK;
}

PcodePrim *PcodePrims_Find(int nativeIdentity)
{
    int i;

    if (nativeIdentity < 0) {
        return NULL;
    }
    for (i = 0; i < g_prim_count; i++) {
        if (g_prims[i].nativeId == nativeIdentity) {
            return &g_prims[i];
        }
    }
    return NULL;
}

PcodePrim *PcodePrims_FindByName(const char *name)
{
    /* The interpreter asks for every call, with names from the object's table: where the last
     * search for a name at that address ended is looked at first. Names are unique (PD-P6). */
    static uint16_t last[256];
    uint16_t       *at = &last[((uintptr_t)name >> 2) % 256u];
    int             i = *at;

    if (name == NULL) {
        return NULL;
    }
    if (i < g_prim_count && prim_name_eq(g_prims[i].name, name)) {
        return &g_prims[i];
    }
    for (i = 0; i < g_prim_count; i++) {
        if (prim_name_eq(g_prims[i].name, name)) {
            *at = (uint16_t)i;
            return &g_prims[i];
        }
    }
    /* Measurement seam: report the unresolved name once (vm.c faults the miss on
     * the caller's side; this only observes it). NULL observer = shipped build. */
    if (g_unreg_obs != NULL) {
        g_unreg_obs(name);
    }
    return NULL;
}

int PcodePrims_Count(void)
{
    return g_prim_count;
}

void PcodePrims_Reset(void)
{
    g_prim_count = 0;
}

int PcodePrim_Call(const PcodePrim *prim, PcodeVm *vm, const PcodeValue *args,
                   int argc, PcodeValue *ret)
{
    if (prim == NULL || prim->fn == NULL) {
        return PCODE_PRIM_ERR_STATE;
    }
    return prim->fn(vm, args, argc, ret);
}

int PcodePrim_MultiCall(const PcodePrim *prim, PcodeVm *vm,
                        const PcodeValue *args, int argc)
{
    if (prim == NULL || prim->multifn == NULL) {
        return PCODE_PRIM_ERR_STATE;
    }
    return prim->multifn(vm, args, argc);
}

/* ------------------------------------------------------------------ */
/* Argument helpers                                                    */
/* ------------------------------------------------------------------ */

/* Clear a result slot to a void zero (so a fault cannot publish a half value). */
static void ret_void(PcodeValue *ret)
{
    if (ret != NULL) {
        ret->tag = PCV_VOID;
        ret->v.i = 0;
    }
}

/* Numeric -> float (PD-P5). Returns 0 on success, nonzero for a non-numeric tag. */
static int arg_as_float(const PcodeValue *a, float *out)
{
    if (a->tag == PCV_FLOAT) { *out = a->v.f;        return 0; }
    if (a->tag == PCV_INT)   { *out = (float)a->v.i; return 0; }
    return -1;
}

/*
 * Resolve an entity-index argument the way the retail index-taking prims do
 * (PC_Prim_keyValueFor / _remove / _spawn / _linkActor all begin with
 * `if (tag == 2) CRT_FloatToInteger() else read raw int`): a float is rounded to the
 * nearest int, an int is used as-is. Any other tag is not a valid index. Returns 0 when
 * the tag was numeric (and writes *out), nonzero otherwise (and sets *out = -1).
 * Beyond the int range a float gives what retail stores, the low dword of the 64-bit
 * result (Pcode_FloatToInt; NaN: 0), so an index is no safer than an int argument:
 * whoever uses it to reach memory checks it against the pool, as for every tag.
 */
static int arg_as_index(const PcodeValue *a, int *out)
{
    if (a->tag == PCV_INT) {
        *out = a->v.i;
        return 0;
    }
    /* Retail's ladder is `tag == 2 ? ftol(arg) : raw dword`: EVERY non-float tag is
     * the raw integer. `self` and every find* result arrive as PCV_ENTITY, so
     * rejecting that tag silently dropped setAnim(self), remove(self), ... Only the
     * two tags with no int payload in the port stay invalid (PCV_VOID; PCV_STRING,
     * whose union member is a host pointer). */
    if (a->tag == PCV_ENTITY || a->tag == PCV_STRING_INDEX || a->tag == PCV_CODE) {
        *out = a->v.i;
        return 0;
    }
    if (a->tag == PCV_FLOAT) {
        *out = Pcode_FloatToInt(a->v.f);
        return 0;
    }
    *out = -1;
    return -1;
}

/*
 * Append a string argument to `s`, honouring PD-P2: a resolved PCV_STRING is
 * copied verbatim; an unresolved index (PCV_STRING_INDEX, or a bare PCV_INT the
 * caller passed as an index) becomes `<str #N>`; anything else is `<not-str>`.
 */
static void sb_putstr_arg(prim_sb *s, const PcodeValue *a)
{
    if (a->tag == PCV_STRING) {
        sb_puts(s, a->v.s ? a->v.s : "");
    } else if (a->tag == PCV_STRING_INDEX || a->tag == PCV_INT) {
        sb_puts(s, "<str #");
        sb_putint(s, a->v.i);
        sb_putc(s, '>');
    } else {
        sb_puts(s, "<not-str>");
    }
}

/* Append any argument for dprint (PD-P4). */
static void sb_putany_arg(prim_sb *s, const PcodeValue *a)
{
    switch (a->tag) {
    case PCV_STRING:       sb_puts(s, a->v.s ? a->v.s : ""); break;
    case PCV_STRING_INDEX:
    case PCV_INT:          sb_putstr_arg(s, a);              break;
    case PCV_FLOAT:        sb_putfloat(s, a->v.f);           break;
    case PCV_VOID:         sb_puts(s, "<void>");             break;
    default:               sb_puts(s, "<tag>");              break;
    }
}

/* ------------------------------------------------------------------ */
/* Built-in prims                                                      */
/* ------------------------------------------------------------------ */

/* sysprint(string) — PINNED name+arity; sink/format PD-P3. */
static int prim_sysprint(PcodeVm *vm, const PcodeValue *args, int argc,
                         PcodeValue *ret)
{
    char buf[40];

    (void)vm;
    ret_void(ret);
    if (argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (args[0].tag == PCV_STRING) {
        /* Resolved: emit the text directly, no length cap. */
        g_log_sink(args[0].v.s ? args[0].v.s : "");
    } else {
        prim_sb s;
        sb_init(&s, buf, sizeof buf);
        sb_putstr_arg(&s, &args[0]);
        g_log_sink(buf);
    }
    return PCODE_PRIM_OK;
}

/*
 * Shared renderer for the debug/console print prims (PD-P4). It emits
 * "<tag> arg0 arg1 ..." through the log sink, rendering every argument (string
 * text, `<str #N>`, decimal int, decimal float). Retail's dprint/pcprint are
 * variadic printers whose first argument is a verbosity level and whose exact
 * format is a debug detail; the port renders every argument and does not gate on
 * a level (there is no d_print_level cvar here), so the format is explicitly not
 * load-bearing. `want_argc` is the declared arity the VM passes; a mismatch is an
 * argument fault and emits nothing.
 */
static int prim_emit_all(const char *tag, const PcodeValue *args, int argc,
                         int want_argc, PcodeValue *ret)
{
    char    buf[256];
    prim_sb s;
    int     i;

    ret_void(ret);
    if (argc != want_argc) {
        return PCODE_PRIM_ERR_ARG;
    }
    sb_init(&s, buf, sizeof buf);
    sb_puts(&s, tag);
    for (i = 0; i < argc; i++) {
        sb_putc(&s, ' ');
        sb_putany_arg(&s, &args[i]);
    }
    g_log_sink(buf);
    return PCODE_PRIM_OK;
}

/*
 * dprint / dprint2 / dprint3 — PINNED names+arities (2/3/4). All three bind to
 * the SAME retail function PC_Prim_dprint (0x452280), which is variadic over its
 * declared arity; the shipped objects declare the three arities and the engine
 * registers one implementation under all three names. The port mirrors that with
 * one renderer and three arities.
 */
static int prim_dprint(PcodeVm *vm, const PcodeValue *args, int argc,
                       PcodeValue *ret)
{
    (void)vm;
    return prim_emit_all("dprint", args, argc, 2, ret);
}

static int prim_dprint2(PcodeVm *vm, const PcodeValue *args, int argc,
                        PcodeValue *ret)
{
    (void)vm;
    return prim_emit_all("dprint", args, argc, 3, ret);
}

static int prim_dprint3(PcodeVm *vm, const PcodeValue *args, int argc,
                        PcodeValue *ret)
{
    (void)vm;
    return prim_emit_all("dprint", args, argc, 4, ret);
}

/*
 * pcprint / pcprint2 / pcprint3 — PINNED names+arities (1/2/3). All bind to
 * PC_Prim_pcprint (0x452040), the console printer (CON_PrintRaw), variadic over
 * its declared arity. Same renderer as dprint, tagged "pcprint".
 */
static int prim_pcprint(PcodeVm *vm, const PcodeValue *args, int argc,
                        PcodeValue *ret)
{
    (void)vm;
    return prim_emit_all("pcprint", args, argc, 1, ret);
}

static int prim_pcprint2(PcodeVm *vm, const PcodeValue *args, int argc,
                         PcodeValue *ret)
{
    (void)vm;
    return prim_emit_all("pcprint", args, argc, 2, ret);
}

static int prim_pcprint3(PcodeVm *vm, const PcodeValue *args, int argc,
                         PcodeValue *ret)
{
    (void)vm;
    return prim_emit_all("pcprint", args, argc, 3, ret);
}

/* sin(x) — PINNED name+arity; radians + float return PD-P5. */
static int prim_sin(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = sinf(x);
    return PCODE_PRIM_OK;
}

/* cos(x) — PINNED name+arity; radians + float return PD-P5. */
static int prim_cos(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = cosf(x);
    return PCODE_PRIM_OK;
}

/* floor(x) — PINNED name+arity; float return PD-P5. */
static int prim_floor(PcodeVm *vm, const PcodeValue *args, int argc,
                      PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = floorf(x);
    return PCODE_PRIM_OK;
}

/*
 * fabs(x) — PINNED name+arity+semantics (PC_Prim_fabs @ 0x45a720): read the arg
 * as float (int promoted), push ABS(x) as a float (FUN_00455900 = push-float).
 */
static int prim_fabs(PcodeVm *vm, const PcodeValue *args, int argc,
                     PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = fabsf(x);
    return PCODE_PRIM_OK;
}

/*
 * 0x46d100 with the table of 0x46d090: the root of the number whose mantissa is cut to its
 * first 7 bits. Up to 0.4 % too small, never too great, and it shows: MISSION's catapult
 * reckons its force with it and throws at 1817.67 instead of 1821.23. The same bit for bit for
 * every normal number above 0; the table itself knows no 0, no sign and no infinity.
 */
float Pcode_TableSqrt(float x)
{
    uint32_t bits;

    if (!(x > 0.0f))
        return x == 0.0f ? 0.0f : sqrtf(x);
    memcpy(&bits, &x, sizeof bits);
    bits &= 0xffff0000u;
    memcpy(&x, &bits, sizeof x);
    return sqrtf(x);
}

/*
 * sqrt(x) — PINNED name+arity+semantics (PC_Prim_sqrt @ 0x45a640): read arg as
 * float; if x == 0 push 0.0, else push sqrt(x) as a float, by Pcode_TableSqrt. A
 * negative argument is undefined in retail (the table reads the float's bits); the
 * port returns NaN.
 */
static int prim_sqrt(PcodeVm *vm, const PcodeValue *args, int argc,
                     PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = Pcode_TableSqrt(x);
    return PCODE_PRIM_OK;
}

/*
 * asin(x) — PINNED name+arity+semantics (PC_Prim_asin @ 0x45bfc0 -> FUN_004aed70,
 * the CRT asin): read arg as float, push asin(x) (radians) as a float. Domain is
 * [-1,1]; outside it the CRT (and asinf) yield NaN, matching retail.
 */
static int prim_asin(PcodeVm *vm, const PcodeValue *args, int argc,
                     PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = asinf(x);
    return PCODE_PRIM_OK;
}

/* acos(x) — PINNED (PC_Prim_acos @ 0x45bf80): the C library arc cosine of the float. */
static int prim_acos(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = acosf(x);
    return PCODE_PRIM_OK;
}

/*
 * atan2(y, x) — PINNED name+arity+semantics (PC_Prim_atan2 @ 0x45c040): the body
 * is fpatan(arg0, arg1) = atan(arg0/arg1) with quadrant handling, i.e. atan2 with
 * arg0 = y (first/leftmost arg) and arg1 = x (second arg). Pushes a float.
 */
static int prim_atan2(PcodeVm *vm, const PcodeValue *args, int argc,
                      PcodeValue *ret)
{
    float y, x;

    (void)vm;
    ret_void(ret);
    if (argc != 2 || arg_as_float(&args[0], &y) != 0 ||
        arg_as_float(&args[1], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = atan2f(y, x);
    return PCODE_PRIM_OK;
}

/*
 * normalizeAngle(x) — PINNED name+arity+semantics (PC_Prim_normalizeAngle @
 * 0x46c060 -> AngleNormalizeRadians). Guard: |x| > 1e15 pushes 0. Otherwise the
 * angle (radians) is wrapped into [-pi, pi): if |x| > 30*pi it is first reduced
 * through atan2(sin x, cos x), then stepped by 2*pi until it lies in range.
 * Pushes a float.
 */
static int prim_normalize_angle(PcodeVm *vm, const PcodeValue *args, int argc,
                                PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (fabsf(x) > 1e15f) {
        ret->tag = PCV_FLOAT;
        ret->v.f = 0.0f;
        return PCODE_PRIM_OK;
    }
    if (fabsf(x) > PRIM_30PI) {
        x = atan2f(sinf(x), cosf(x));
    }
    while (x < -PRIM_PI) {
        x += PRIM_TWO_PI;
    }
    while (x >= PRIM_PI) {
        x -= PRIM_TWO_PI;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = x;
    return PCODE_PRIM_OK;
}

/*
 * addNormalizedAngles(a, b) — PINNED name+arity+semantics (PC_Prim_addNormalizedAngles
 * @ 0x46c0d0 -> FUN_0043fc70). Adds two radian angles with a SINGLE wrap
 * adjustment (not a loop): r = a + b; if a < 0 and b < 0 and r < -pi, add 2*pi;
 * if a >= 0 and b >= 0 and r >= pi, subtract 2*pi. arg0 = a, arg1 = b. Pushes a
 * float. This is a one-step normalisation and assumes both inputs are already
 * near-normalised, exactly as retail does.
 */
static int prim_add_normalized_angles(PcodeVm *vm, const PcodeValue *args,
                                      int argc, PcodeValue *ret)
{
    float a, b, r;

    (void)vm;
    ret_void(ret);
    if (argc != 2 || arg_as_float(&args[0], &a) != 0 ||
        arg_as_float(&args[1], &b) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    r = a + b;
    if (a < 0.0f) {
        if (b < 0.0f && r < -PRIM_PI) {
            r += PRIM_TWO_PI;
        }
    } else {
        if (b >= 0.0f && r >= PRIM_PI) {
            r -= PRIM_TWO_PI;
        }
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = r;
    return PCODE_PRIM_OK;
}

/*
 * frand(scale) — PINNED name+arity+semantics (PC_Prim_frand @ 0x451e30, decomp
 * tnp_decompiled.c:74537). Reads the scale argument as a float (arg0 tag 2 = float
 * used directly, else the int widened to float — decomp 74542-74547), draws one
 * raw unsigned value from the engine RNG FUN_004aed40, and pushes
 * `(float)(int)rng * (1.0f/32767.0f) * scale` as a float. PINNED from the image:
 * the fmul operand at 0x4e49f4 is 0x38000100, i.e. 1/32767 (NOT 2^-15 = 0x38000000).
 * With the RNG yielding [0, 32768) this is a pseudo-random float in [0, scale).
 * The RNG's seed/state is engine-owned and unpinned, so the draw is read through
 * the host random seam (PcodePrims_SetRandProvider) rather than a fabricated LCG —
 * the same pattern as the level clock on spawn. PORT DECISION PD-P19: with no
 * provider the draw is 0, so the prim pushes 0.0f (the deterministic "no RNG
 * wired" stand-in, retail's always-returns shape); a non-numeric scale is read as
 * 0.0 rather than reproducing retail's raw-bit reinterpretation of a non-number
 * (the PD-P10/PD-P12 convention). The pushed value is always a float (retail tag 2).
 */
static int prim_frand(PcodeVm *vm, const PcodeValue *args, int argc,
                      PcodeValue *ret)
{
    float    scale = 0.0f;
    uint32_t rng   = 0u;

    (void)vm;
    ret_void(ret);
    if (argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    (void)arg_as_float(&args[0], &scale);   /* PD-P19: non-numeric -> 0.0 */
    if (g_rand_fn != NULL) {
        rng = g_rand_fn(g_rand_user);
    }
    ret->tag = (uint8_t)PCV_FLOAT;          /* PINNED: float result (tag 2) */
    ret->v.f = (float)(int32_t)rng * FRAND_SCALE * scale;
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Entity-bound prims (read/write vm->selfEntity members)              */
/* ------------------------------------------------------------------ */

/*
 * Read the little-endian dword at byte offset `off` of the self entity. Mirrors
 * vm.c's member reader (rd32, vm.c:505) so the port reads entity members the same
 * way the interpreter's M/S ops do. Byte assembly (not a cast) avoids any aliasing
 * or alignment assumption on the borrowed 444-byte buffer.
 */
static int32_t self_member_dword(const PcodeVm *vm, unsigned off)
{
    const unsigned char *p = (const unsigned char *)vm->selfEntity + off;
    return (int32_t)((uint32_t)p[0]
                   | ((uint32_t)p[1] << 8)
                   | ((uint32_t)p[2] << 16)
                   | ((uint32_t)p[3] << 24));
}

/*
 * Read the little-endian dword at byte offset `off` of the entity at `index` in the
 * VM's entity pool — `vm->entityPoolBase + index*PC_ENTITY_SIZE_BYTES + off`, the
 * same addressing the M-scope member ops use (vm.h). Returns 0 and writes *out only
 * when a pool is bound and `index` is in range; otherwise leaves *out untouched and
 * returns nonzero so the caller can treat the entity as unresolvable. Byte assembly
 * (not a cast) avoids any aliasing or alignment assumption on the borrowed pool.
 */
static int pool_member_dword(const PcodeVm *vm, int index, unsigned off, int32_t *out)
{
    const unsigned char *p;

    if (vm == NULL || vm->entityPoolBase == NULL ||
        index < 0 || index >= (vm->selfPoolCount > 0 ? vm->selfPoolCount : PC_ENTITY_MAX_SLOTS)) {
        return -1;
    }
    p = (const unsigned char *)vm->entityPoolBase
        + (size_t)index * (size_t)PC_ENTITY_SIZE_BYTES + off;
    *out = (int32_t)((uint32_t)p[0]
                   | ((uint32_t)p[1] << 8)
                   | ((uint32_t)p[2] << 16)
                   | ((uint32_t)p[3] << 24));
    return 0;
}

/*
 * keyValue(key, default) — PINNED name+arity+semantics (PC_Prim_keyValue @
 * 0x4537f0, decomp tnp_decompiled.c:76860). Reads the SELF entity (retail
 * EntityFromIndex(DAT_006d4a64)), takes its world-actor keyed-value index from
 * selfEntity + 0x134 (member 77, entity.h ENTITY_O_KV_INDEX), and resolves the
 * key in that actor's keyed-value store:
 *   - arg0 must be a string (retail tests tag == 3); a non-string arg0 pushes
 *     -2.0f (0xbf800000) — PINNED.
 *   - key present -> push KV_FloatForKey(kvIndex, key) as a float — PINNED.
 *   - key absent  -> push the default (arg1) as a float — PINNED.
 * The keyed-value table lives in the loaded map, so the value is fetched through
 * the host KV provider (PcodePrims_SetKvFloatProvider); with no provider installed
 * the lookup always misses and the default is returned — exactly retail's not-found
 * branch, so the prim is safe to register before the map KV is wired.
 * PORT DECISION PD-P10: arg1 (the default) is read as a number and widened to a
 * float when it is numeric; retail reads it as a float unconditionally and never
 * faults on it, so a non-numeric arg1 is treated as a 0.0 default rather than a
 * type fault (the port does not reproduce retail's garbage-bits read of a non-number).
 */
static int prim_key_value(PcodeVm *vm, const PcodeValue *args, int argc,
                          PcodeValue *ret)
{
    float def = 0.0f;
    int   kvIndex = -1;

    ret_void(ret);
    if (argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    /* PD-P10: numeric default -> float; non-numeric default -> 0.0 (retail never
     * faults here). */
    (void)arg_as_float(&args[1], &def);
    ret->tag = (uint8_t)PCV_FLOAT;

    /* arg0 must be a resolved string key (retail: tag == 3). */
    if (primi_text(vm, &args[0]) == NULL) {
        ret->v.f = -2.0f;                 /* PINNED: non-string key -> -2.0f */
        return PCODE_PRIM_OK;
    }
    if (vm != NULL && vm->selfEntity != NULL) {
        kvIndex = self_member_dword(vm, 0x134u);   /* member 77 */
    }
    if (kvIndex >= 0 && g_kv_float_fn != NULL) {
        float v = 0.0f;
        if (g_kv_float_fn(g_kv_float_user, kvIndex, primi_text(vm, &args[0]), &v) != 0) {
            ret->v.f = v;                 /* PINNED: KV_FloatForKey */
            return PCODE_PRIM_OK;
        }
    }
    ret->v.f = def;                       /* PINNED: key absent -> default */
    return PCODE_PRIM_OK;
}

/*
 * keyValueFor(entityIndex, key, default) — PINNED name+arity+semantics
 * (PC_Prim_keyValueFor @ 0x453330, decomp tnp_decompiled.c:76650). Identical to
 * keyValue except the entity is the one named by arg0 rather than SELF:
 *   - arg0 = entity index (float rounded to int, else int) — PINNED.
 *   - arg1 = key (must be a resolved string; retail tests tag == 3).
 *   - arg2 = default (read as float) — PINNED.
 * It resolves the target entity's world-actor keyed-value index from
 * poolBase + entityIndex*444 + 0x134 (the same member keyValue reads on SELF,
 * entity.h ENTITY_O_KV_INDEX) and resolves the key through the host KV provider:
 *   - arg1 not a resolved string -> push -2.0f (0xbf800000) — PINNED.
 *   - key present -> KV_FloatForKey value as a float — PINNED.
 *   - key absent (or entity unresolvable / no provider) -> the default — PINNED.
 * PORT DECISION PD-P11: an unresolvable entity index (non-numeric arg0, no pool
 * bound, or index outside 0..PC_ENTITY_MAX_SLOTS-1) is treated as a KV miss and
 * returns the default, rather than reproducing retail's unchecked EntityFromIndex
 * read of an arbitrary slot. The default follows PD-P10 (numeric widened to float,
 * non-numeric -> 0.0). An unresolved string index (PCV_STRING_INDEX) in arg1 is the
 * non-string case (retail resolves the index against the object string table, which
 * a prim cannot reach), returning -2.0f.
 */
static int prim_key_value_for(PcodeVm *vm, const PcodeValue *args, int argc,
                              PcodeValue *ret)
{
    float def = 0.0f;
    int   entityIndex = -1;
    int32_t   kvIndex = -1;

    ret_void(ret);
    if (argc != 3) {
        return PCODE_PRIM_ERR_ARG;
    }
    (void)arg_as_float(&args[2], &def);         /* PD-P10: default widened to float */
    ret->tag = (uint8_t)PCV_FLOAT;

    /* arg1 must be a resolved string key (retail: tag == 3). */
    if (primi_text(vm, &args[1]) == NULL) {
        ret->v.f = -2.0f;                       /* PINNED: non-string key -> -2.0f */
        return PCODE_PRIM_OK;
    }
    (void)arg_as_index(&args[0], &entityIndex); /* PD-P11 */
    if (entityIndex >= 0) {
        (void)pool_member_dword(vm, entityIndex, 0x134u, &kvIndex);
    }
    if (kvIndex >= 0 && g_kv_float_fn != NULL) {
        float v = 0.0f;
        if (g_kv_float_fn(g_kv_float_user, kvIndex, primi_text(vm, &args[1]), &v) != 0) {
            ret->v.f = v;                       /* PINNED: KV_FloatForKey */
            return PCODE_PRIM_OK;
        }
    }
    ret->v.f = def;                             /* PINNED: key absent -> default */
    return PCODE_PRIM_OK;
}

/*
 * remove(entityIndex) — PINNED name+arity+semantics (PC_Prim_remove @ 0x44ed10,
 * decomp tnp_decompiled.c:72106): resolve the entity index from arg0 (float
 * rounded to int, else int) and destroy that entity (retail Actor_Destroy).
 * Returns void — retail pushes nothing. The destroy is the entity lane's job, so it
 * runs through the host destroy provider (PcodePrims_SetDestroyProvider); with no
 * provider installed the prim is a no-op that still returns void success, matching
 * retail's always-returns, never-faults shape.
 * PORT DECISION PD-P12: a non-numeric arg0 (not int/float) is treated as an invalid
 * index and the destroy is skipped, rather than reproducing retail's unchecked
 * Actor_Destroy of a garbage index. A numeric-but-out-of-range index is passed to
 * the provider unchanged (retail passes it straight to Actor_Destroy); the provider
 * owns the bounds check.
 */
static int prim_remove(PcodeVm *vm, const PcodeValue *args, int argc,
                       PcodeValue *ret)
{
    int entityIndex = -1;

    (void)vm;
    ret_void(ret);
    if (argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (arg_as_index(&args[0], &entityIndex) == 0 && entityIndex >= 0 && g_destroy_fn != NULL) {
        (void)g_destroy_fn(g_destroy_user, entityIndex);
    }
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Map-string-id prims (keyString / keyStringFor)                      */
/* ------------------------------------------------------------------ */

/*
 * Publish the default of a keyString/keyStringFor as a string. Retail pushes the
 * default's raw stack value with tag 3 (string) when the default itself was a
 * string, and 0 with tag 3 otherwise (decomp 74634-74638 / 74686-74688). The port
 * mirrors that on the resolved tags it sees:
 *   - PCV_STRING_INDEX -> the index verbatim (retail's tag-3 payload is an index);
 *   - PCV_STRING       -> the resolved text (the port's resolved-string form; the
 *                         interpreter resolved the literal the interpreter pushed);
 *   - anything else    -> PCV_STRING_INDEX 0 (retail's "push 0 tagged string").
 * PORT DECISION PD-P15: retail forces tag 3 on the default; the port keeps the
 * default's own string tag (index vs resolved) rather than collapsing both to one,
 * because the port distinguishes the two and the interpreter consumes either.
 */
static void ret_default_string(const PcodeValue *def, PcodeValue *ret)
{
    if (def->tag == (uint8_t)PCV_STRING) {
        ret->tag = (uint8_t)PCV_STRING;
        ret->v.s = def->v.s;
    } else if (def->tag == (uint8_t)PCV_STRING_INDEX) {
        ret->tag = (uint8_t)PCV_STRING_INDEX;
        ret->v.i = def->v.i;
    } else {
        ret->tag = (uint8_t)PCV_STRING_INDEX;
        ret->v.i = 0;
    }
}

/*
 * keyString(key, default) — PINNED name+arity+semantics (PC_Prim_keyString @
 * 0x453a40, decomp tnp_decompiled.c:74625). Reads the SELF entity's world-actor
 * keyed-value index from selfEntity + 0x134 (member 77, entity.h
 * ENTITY_O_KV_INDEX) and resolves the key to a STRING ID:
 *   - arg0 must be a resolved string (retail tests tag == 3). A non-string arg0
 *     pushes 0 with tag 2 (float) — PINNED (decomp 74652-74654).
 *   - key present -> push KV_StringIdForKey(kvIndex, key) as a string-table index
 *     tagged string (tag 3) — PINNED (decomp 74646-74650). The id is the index of
 *     the KV value text in the loaded object's string table (FUN_00459d70 over
 *     DAT_0052e5e4), so the port returns PCV_STRING_INDEX (see prims.h).
 *   - key absent  -> push the default tagged string — PINNED (decomp 74643-74644).
 * The interning runs through the host string-id provider
 * (PcodePrims_SetKvStringIdProvider); with no provider installed every lookup is
 * a miss and the default is returned — exactly retail's not-found branch, so the
 * prim is safe to register before the map KV / object string table are wired. An
 * unresolved string index (PCV_STRING_INDEX) in arg0 is the non-string case
 * (retail resolves the index against the object string table, which a prim cannot
 * reach), so it takes the float-0 branch — the same convention as keyValue.
 */
static int prim_key_string(PcodeVm *vm, const PcodeValue *args, int argc,
                           PcodeValue *ret)
{
    int kvIndex = -1;
    int sid     = 0;

    ret_void(ret);
    if (argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    /* arg0 must be a resolved string key (retail: tag == 3). */
    if (primi_text(vm, &args[0]) == NULL) {
        ret->tag = (uint8_t)PCV_FLOAT;            /* PINNED: non-string -> 0 float */
        ret->v.f = 0.0f;
        return PCODE_PRIM_OK;
    }
    if (vm != NULL && vm->selfEntity != NULL) {
        kvIndex = self_member_dword(vm, 0x134u);  /* member 77 */
    }
    if (kvIndex >= 0 && g_kv_string_id_fn != NULL &&
        g_kv_string_id_fn(g_kv_string_id_user, kvIndex, primi_text(vm, &args[0]), &sid) != 0) {
        ret->tag = (uint8_t)PCV_STRING_INDEX;     /* PINNED: string id, tag 3 */
        ret->v.i = sid;
        return PCODE_PRIM_OK;
    }
    ret_default_string(&args[1], ret);            /* PINNED: key absent -> default */
    return PCODE_PRIM_OK;
}

/*
 * keyStringFor(entityIndex, key, default) — PINNED name+arity+semantics
 * (PC_Prim_keyStringFor @ 0x453b10, decomp tnp_decompiled.c:74666). Identical to
 * keyString except the entity is the one named by arg0 rather than SELF:
 *   - arg0 = entity index (float rounded to int, else int) — PINNED (decomp
 *     74675-74682).
 *   - arg1 = key (must be a resolved string; retail tests tag == 3).
 *   - arg2 = default.
 * It reads the target entity's world-actor keyed-value index from
 * poolBase + entityIndex*444 + 0x134 (the same member keyString reads on SELF) and
 * resolves the key through the host string-id provider:
 *   - arg1 not a resolved string -> push 0 with tag 2 (float) — PINNED.
 *   - key present -> the interned string-table index tagged string — PINNED.
 *   - key absent (or entity unresolvable / no provider) -> the default — PINNED.
 * The unresolvable-entity convention follows PD-P11 (treated as a key miss ->
 * default) rather than reproducing retail's unchecked EntityFromIndex of a garbage
 * slot.
 */
static int prim_key_string_for(PcodeVm *vm, const PcodeValue *args, int argc,
                               PcodeValue *ret)
{
    int entityIndex = -1;
    int32_t kvIndex     = -1;
    int sid         = 0;

    ret_void(ret);
    if (argc != 3) {
        return PCODE_PRIM_ERR_ARG;
    }
    /* arg1 must be a resolved string key (retail: tag == 3). */
    if (primi_text(vm, &args[1]) == NULL) {
        ret->tag = (uint8_t)PCV_FLOAT;            /* PINNED: non-string -> 0 float */
        ret->v.f = 0.0f;
        return PCODE_PRIM_OK;
    }
    (void)arg_as_index(&args[0], &entityIndex);   /* PINNED: float->int or int */
    if (entityIndex >= 0) {
        (void)pool_member_dword(vm, entityIndex, 0x134u, &kvIndex);  /* member 77 */
    }
    if (kvIndex >= 0 && g_kv_string_id_fn != NULL &&
        g_kv_string_id_fn(g_kv_string_id_user, kvIndex, primi_text(vm, &args[1]), &sid) != 0) {
        ret->tag = (uint8_t)PCV_STRING_INDEX;     /* PINNED: string id, tag 3 */
        ret->v.i = sid;
        return PCODE_PRIM_OK;
    }
    ret_default_string(&args[2], ret);            /* PINNED: key absent -> default */
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Actor-grid prims (linkActor / unlinkActor)                          */
/* ------------------------------------------------------------------ */

/*
 * Shared body for linkActor / unlinkActor. Both are PINNED name+arity+semantics
 * (PC_Prim_linkActor @ 0x45ab20, PC_Prim_unlinkActor @ 0x45ab60, decomp
 * tnp_decompiled.c:81314 / 81337): resolve the entity index from arg0 (float
 * rounded to int, else int), take the entity (EntityFromIndex), and call
 * Actor_GridLink (0x402980) or Actor_GridUnlink (0x402a60). Both return void —
 * retail pushes nothing. The grid effect is the entity lane's job, so it runs
 * through the host actor-grid provider (PcodePrims_SetActorGridProvider); with no
 * provider installed the prim is a no-op that still returns void success, matching
 * retail's always-returns shape.
 * PORT DECISION PD-P16: a non-numeric arg0 (not int/float) is treated as an
 * invalid index and the grid call is skipped, rather than reproducing retail's
 * unchecked EntityFromIndex of a garbage slot (the PD-P12 convention). A
 * numeric-but-out-of-range index is passed to the provider unchanged; the provider
 * owns the bounds check.
 */
static int prim_actor_grid(PcodeVm *vm, const PcodeValue *args, int argc,
                           PcodeValue *ret, int link)
{
    int entityIndex = -1;

    (void)vm;
    ret_void(ret);
    if (argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (arg_as_index(&args[0], &entityIndex) == 0 && entityIndex >= 0 && g_actor_grid_fn != NULL) {
        (void)g_actor_grid_fn(g_actor_grid_user, entityIndex, link);
    }
    return PCODE_PRIM_OK;
}

static int prim_link_actor(PcodeVm *vm, const PcodeValue *args, int argc,
                           PcodeValue *ret)
{
    return prim_actor_grid(vm, args, argc, ret, 1);
}

static int prim_unlink_actor(PcodeVm *vm, const PcodeValue *args, int argc,
                             PcodeValue *ret)
{
    return prim_actor_grid(vm, args, argc, ret, 0);
}

/* ------------------------------------------------------------------ */
/* Subactor prims (linkSubactor / offsetSubactor)                      */
/* ------------------------------------------------------------------ */

/*
 * linkSubactor(actorIndex, subactorIndex) — PINNED name+arity+semantics
 * (PC_Prim_linkSubactor @ 0x45a050, decomp tnp_decompiled.c:83101): resolve the
 * actor index (arg0) and the subactor index (arg1) — each a float rounded to
 * int, else an int (retail `if (tag==2) CRT_FloatToInteger else read int` on BOTH
 * args, decomp 83108-83121) — resolve both entities (EntityFromIndex), and call
 * the entity lane's subactor-link routine FUN_00402f10(actor, subactor). Returns
 * void — retail pushes nothing. The subactor lists live in the entity pool, out of
 * this lane's reach, so the effect runs through the host subactor seam
 * (PcodePrims_SetSubactorProvider); with no provider installed the prim is a void
 * no-op (the PD-P17 convention), matching retail's always-returns shape.
 * PORT DECISION PD-P20: a non-numeric argument (not int/float) is treated as an
 * invalid index and the provider is skipped (the PD-P12 convention), rather than
 * reproducing retail's raw read of a non-number's bits.
 */
static int prim_link_subactor(PcodeVm *vm, const PcodeValue *args, int argc,
                              PcodeValue *ret)
{
    int actor = -1;
    int sub   = -1;

    (void)vm;
    ret_void(ret);
    if (argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (arg_as_index(&args[0], &actor) != 0 ||
        arg_as_index(&args[1], &sub) != 0) {
        return PCODE_PRIM_OK;            /* PD-P20: non-numeric arg -> void no-op */
    }
    if (g_subactor_fn != NULL && actor >= 0) {
        (void)g_subactor_fn(g_subactor_user, actor, sub, 0.0f, 0.0f, 0.0f);
    }
    return PCODE_PRIM_OK;
}

/*
 * offsetSubactor(actorIndex, dx, dy, dz) — PINNED name+arity+semantics
 * (PC_Prim_offsetSubactor @ 0x45a170, decomp tnp_decompiled.c:83207): resolve the
 * actor index (arg0, float rounded to int, else int — decomp 83216-83222) and
 * three offset floats (arg1..arg3, each read as a float in both tag branches —
 * decomp 83223-83240), resolve the entity (EntityFromIndex), and call the entity
 * lane's subactor-offset routine FUN_00402fe0(actor, dx, dy, dz). Returns void —
 * retail pushes nothing. The effect runs through the host subactor seam
 * (PcodePrims_SetSubactorProvider); with no provider installed the prim is a void
 * no-op (PD-P17). PORT DECISION PD-P20: a non-numeric actor index skips the
 * provider (PD-P12); a non-numeric offset is read as 0.0 rather than reproducing
 * retail's raw-bit reinterpretation of a non-number (PD-P10).
 */
static int prim_offset_subactor(PcodeVm *vm, const PcodeValue *args, int argc,
                                PcodeValue *ret)
{
    int   actor = -1;
    float dx = 0.0f, dy = 0.0f, dz = 0.0f;

    (void)vm;
    ret_void(ret);
    if (argc != 4) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (arg_as_index(&args[0], &actor) != 0) {
        return PCODE_PRIM_OK;            /* PD-P20: non-numeric actor -> void no-op */
    }
    (void)arg_as_float(&args[1], &dx);   /* PD-P20: non-numeric offset -> 0.0 */
    (void)arg_as_float(&args[2], &dy);
    (void)arg_as_float(&args[3], &dz);
    if (g_subactor_fn != NULL && actor >= 0) {
        (void)g_subactor_fn(g_subactor_user, actor, 0, dx, dy, dz);
    }
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Sound prims (playSound / forceSound / stopSound)                    */
/* ------------------------------------------------------------------ */

/*
 * Shared body for the three SOUND prims the shipped scripts call. All three are
 * PINNED name+arity (scripting.csv, graded V on an explicit PC_RegisterPrim binding)
 * and PINNED arg resolution: arg0 = the emitter entity index and arg1 = the sound
 * index, each read as `if (tag == 2) CRT_FloatToInteger() else read raw int` — the
 * same float-rounded-to-int / int convention every index-taking retail prim uses
 * (decomp FUN_00451ea0:72324-72337 for playSound, FUN_00451ef0:72357-72370 for
 * forceSound, FUN_00451fc0:72430-72442 for stopSound). All three return void —
 * retail pushes nothing.
 *
 * The retail bodies differ only in which net-message router they hand the resolved
 * (entity, sound) pair to and with what sign (see prims.h): playSound and forceSound
 * both call FUN_00478fd0 (net msg 0x28) with the emitter's origin (entity + 0x68),
 * forceSound negating the sound index; stopSound calls FUN_004791d0 (net msg 0x29).
 * None reaches the mixer directly, and the mixer + entity pool are out of this lane's
 * reach, so the effect runs through the host sound seam (PcodePrims_SetSoundProvider);
 * with no provider installed all three are void no-ops (the PD-P17 convention),
 * matching retail's always-returns shape.
 * PORT DECISION PD-P21: a non-numeric argument (not int/float) is treated as an
 * invalid index and the provider is skipped (the PD-P12 convention), rather than
 * reproducing retail's raw read of a non-number's bits. A negative ENTITY index is
 * likewise skipped (audit F6, as for remove / linkActor); a negative SOUND index is
 * forwarded unchanged — retail's forceSound negates it and SND_Play uses a negative
 * index as a stop, so the sound index is not a pool slot and may legitimately be
 * negative. The provider owns the entity bounds check.
 */
static int prim_sound(PcodeVm *vm, const PcodeValue *args, int argc,
                      PcodeValue *ret, int mode)
{
    int entityIndex = -1;
    int soundIndex  = -1;

    (void)vm;
    ret_void(ret);
    if (argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (arg_as_index(&args[0], &entityIndex) != 0 ||
        arg_as_index(&args[1], &soundIndex) != 0) {
        return PCODE_PRIM_OK;            /* PD-P21: non-numeric arg -> void no-op */
    }
    if (entityIndex >= 0 && g_sound_fn != NULL) {
        (void)g_sound_fn(g_sound_user, entityIndex, soundIndex, mode);
    }
    return PCODE_PRIM_OK;
}

/* playSound(entityIndex, soundIndex) — PINNED name+arity (0x451ea0). */
static int prim_play_sound(PcodeVm *vm, const PcodeValue *args, int argc,
                           PcodeValue *ret)
{
    return prim_sound(vm, args, argc, ret, PCODE_PRIM_SOUND_PLAY);
}

/* forceSound(entityIndex, soundIndex) — PINNED name+arity (0x451ef0). */
static int prim_force_sound(PcodeVm *vm, const PcodeValue *args, int argc,
                            PcodeValue *ret)
{
    return prim_sound(vm, args, argc, ret, PCODE_PRIM_SOUND_FORCE);
}

/* stopSound(entityIndex, soundIndex) — PINNED name+arity (0x451fc0). */
static int prim_stop_sound(PcodeVm *vm, const PcodeValue *args, int argc,
                           PcodeValue *ret)
{
    return prim_sound(vm, args, argc, ret, PCODE_PRIM_SOUND_STOP);
}

/* ------------------------------------------------------------------ */
/* Animation-state prim (setAnim)                                      */
/* ------------------------------------------------------------------ */

/*
 * setAnim(entityIndex, state) — PINNED name+arity+semantics (PC_Prim_setAnim @
 * 0x452410, decomp tnp_decompiled.c:75721): resolve the entity index (arg0) and
 * the animation state (arg1) — each a float rounded to int, else an int (retail
 * `if (tag==2) CRT_FloatToInteger else read int` on BOTH args) — and call
 * SEQ_SetNextState(entityIndex, state) (0x4759a0). SEQ_SetNextState sets the
 * entity's animation-state fields at +0x00 (previous state), +0x04 (current
 * state), +0x08 (start frame = animHdr[state].startFrame) and +0x0c (deadline),
 * but only when the new state differs from the current one (animation.md §6.2).
 * Returns void — retail pushes nothing. The SEQ registry and entity pool are out
 * of this lane's reach, so the effect runs through the host setAnim provider
 * (PcodePrims_SetSetAnimProvider); with no provider installed the prim is a void
 * no-op (PD-P17), matching retail's always-returns shape.
 * PORT DECISION PD-P17: a non-numeric argument (not int/float) is treated as an
 * invalid index/state and the provider is skipped (the PD-P12 convention), rather
 * than reproducing retail's raw read of a non-number's bits. The state!=current
 * guard, the start-frame lookup and the jittered deadline all live in the provider
 * (SEQ_SetNextState), not the prim.
 */
static int prim_set_anim(PcodeVm *vm, const PcodeValue *args, int argc,
                         PcodeValue *ret)
{
    int entityIndex = -1;
    int state       = -1;

    (void)vm;
    ret_void(ret);
    if (argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (arg_as_index(&args[0], &entityIndex) != 0 ||
        arg_as_index(&args[1], &state) != 0) {
        return PCODE_PRIM_OK;            /* PD-P17: non-numeric arg -> void no-op */
    }
    if (g_setanim_fn != NULL && entityIndex >= 0) {
        (void)g_setanim_fn(g_setanim_user, entityIndex, state);
    }
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Spawn prim (spawn)                                                  */
/* ------------------------------------------------------------------ */

/*
 * spawn(entityIndex) — PINNED name+arity+semantics (PC_Prim_spawn @ 0x44e320,
 * decomp tnp_decompiled.c:71624): resolve the spawner index from arg0 (float
 * rounded to int, else int), create a new entity at the spawner's origin + yaw
 * (Actor_Create(spawner+0x68, +0x6c, +0x70, +0xa4, 0, 0) — origin x/y/z then yaw,
 * pitch/roll 0), stamp the new entity's +0x24 = spawner index and +0x64 = the
 * level clock DAT_006bc64c, and push the new index (tag int) — or -1 when creation
 * fails (actor-defs.md §4). The entity pool and the level clock are out of this
 * lane's reach, so creation runs through the host spawn provider
 * (PcodePrims_SetSpawnProvider) and the clock through the level-clock seam
 * (PcodePrims_SetLevelClockProvider). The provider returns the new pool index
 * (>= 0) or a negative code; the prim pushes it, or -1 when it is negative
 * (retail's Actor_Create-fails value).
 * PORT DECISION PD-P18: with no spawn provider installed the prim pushes -1 (the
 * "could not create" result) rather than inventing an entity; a non-numeric arg0
 * (PD-P12) also yields -1; with no clock provider the clock passed to the provider
 * is 0.0f. The pushed value is always an int (retail forces tag 1).
 */
static int prim_spawn(PcodeVm *vm, const PcodeValue *args, int argc,
                      PcodeValue *ret)
{
    int   spawnerIndex = -1;
    int   newIndex     = -1;
    float clock        = 0.0f;

    (void)vm;
    ret_void(ret);
    if (argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (arg_as_index(&args[0], &spawnerIndex) == 0 && spawnerIndex >= 0 && g_spawn_fn != NULL) {
        if (g_clock_fn != NULL) {
            clock = g_clock_fn(g_clock_user);
        }
        newIndex = g_spawn_fn(g_spawn_user, spawnerIndex, clock);
    }
    ret->tag = (uint8_t)PCV_INT;        /* PINNED: retail pushes the index with tag 1 */
    ret->v.i = (newIndex >= 0) ? newIndex : -1;
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Multi-value prims (push their own results via PcodeVm_Push)         */
/* ------------------------------------------------------------------ */

/*
 * keyNormalFor(entityIndex) — PINNED name+arity+semantics (PC_Prim_keyNormalFor @
 * 0x453400, decomp tnp_decompiled.c:76702). MULTI-VALUE: pushes THREE floats.
 *   - arg0 = entity index (float rounded to int, else int) — PINNED (decomp
 *     76710-76716: `if (tag==2) CRT_FloatToInteger else read int`).
 *   - the entity's world-actor keyed-value index is read from the pool at +0x134
 *     (member 77, entity.h ENTITY_O_KV_INDEX) — PINNED (decomp 76717-76718).
 *   - KV_IndexForWorldActorKey(kvIndex, "normal") (0x497130) finds the first
 *     case-insensitive "normal" pair. Absent (== -1) -> push 0.0, 0.0, 1.0 — PINNED
 *     (decomp 76720-76727, three float-tagged pushes of 0,0,0x3f800000).
 *   - present -> sscanf(value, "%f %f %f", &a, &b, &c) then push c, b, a — PINNED
 *     (decomp 76730-76738: FUN_004af930 is sscanf (strlen + MSVC _input core
 *     FUN_004b7ca0); it writes the 1st/2nd/3rd %f to &local_4/&param_3/&param_2 and
 *     the pushes read param_2, param_3, local_4 — i.e. the three floats land on the
 *     stack in REVERSE of their order in the string, top of stack = first parsed).
 * PORT DECISION PD-P13: the value lookup + float parse run through the host normal
 * provider (PcodePrims_SetKvNormalProvider), which returns the three floats in STRING
 * order; the prim applies the pinned reverse push order. An unresolvable entity index
 * (non-numeric arg0, no pool, or index outside 0..PC_ENTITY_MAX_SLOTS-1) or no
 * provider is treated as the absent path (0,0,1) rather than reproducing retail's
 * unchecked EntityFromIndex of a garbage slot — the same convention as keyValueFor's
 * PD-P11. Each push is bounds-checked; a stack overflow faults (PcodeVm_Push).
 */
static int prim_key_normal_for(PcodeVm *vm, const PcodeValue *args, int argc)
{
    int          entityIndex = -1;
    int32_t          kvIndex     = -1;
    int          present     = 0;
    float        n[3];
    PcodeValue   v;

    if (vm == NULL || argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    (void)arg_as_index(&args[0], &entityIndex);      /* PINNED: float->int or int */
    if (entityIndex >= 0) {
        (void)pool_member_dword(vm, entityIndex, 0x134u, &kvIndex);  /* member 77 */
    }
    if (kvIndex >= 0 && g_kv_normal_fn != NULL) {
        present = g_kv_normal_fn(g_kv_normal_user, kvIndex, "normal", n);
    }
    v.tag = (uint8_t)PCV_FLOAT;
    if (present) {
        /* PINNED reverse push order (decomp 76732-76738). */
        v.v.f = n[2];
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
        v.v.f = n[1];
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
        v.v.f = n[0];
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    } else {
        /* PINNED absent default 0,0,1 (decomp 76721-76727). */
        v.v.f = 0.0f;
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
        v.v.f = 0.0f;
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
        v.v.f = 1.0f;
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    }
    return PCODE_PRIM_OK;
}

/*
 * manyKeyValuesFor(entityIndex, key) — PINNED name+arity+semantics
 * (PC_Prim_manyKeyValuesFor @ 0x4535b0, decomp tnp_decompiled.c:7755). MULTI-VALUE:
 * pushes one float per matching key, then the count as an int.
 *   - arg0 = entity index (float rounded to int, else int) — PINNED (decomp
 *     76766-76772).
 *   - arg1 = key. If its tag is NOT 3 (string) -> push a single 0.0 float and return
 *     — PINNED (decomp 76774, 76790-76793: the else branch pushes one float 0).
 *   - string key -> enumerate every pair whose key matches via the KV_FindKey loop
 *     (decomp 76777-76786: cursor starts 0, KV_FindKey(kvIndex, key, cursor) returns
 *     the next matching key index >= cursor or -1; KV_FloatForKey parses that pair's
 *     value as a float; cursor = match+1), pushing each value as a float (tag 2),
 *     then push the count as an int (tag 1) — PINNED (decomp 76787-76788).
 * PORT DECISION PD-P14: the enumeration runs through the host find provider
 * (PcodePrims_SetKvFindProvider), which returns the matching float values in map
 * order (the KV_FindKey + KV_FloatForKey equivalent). An unresolvable entity index or
 * no provider yields zero matches (count 0, no floats) rather than retail's unchecked
 * EntityFromIndex of a garbage slot (PD-P11 convention). The count is pushed as an
 * int (tag 1), distinct from the float values (tag 2). Each push is bounds-checked; a
 * stack overflow faults (PcodeVm_Push).
 */
static int prim_many_key_values_for(PcodeVm *vm, const PcodeValue *args, int argc)
{
    int          entityIndex = -1;
    int32_t          kvIndex     = -1;
    int          count       = 0;
    int          i;
    float        vals[PC_STACK_MAX];
    PcodeValue   v;

    if (vm == NULL || argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    /* arg1 must be a resolved string key (retail: tag == 3). Non-string -> 0.0f. */
    if (primi_text(vm, &args[1]) == NULL) {
        v.tag = (uint8_t)PCV_FLOAT;
        v.v.f = 0.0f;
        return (PcodeVm_Push(vm, v) == 0) ? PCODE_PRIM_OK : PCODE_PRIM_ERR_STATE;
    }
    (void)arg_as_index(&args[0], &entityIndex);      /* PINNED: float->int or int */
    if (entityIndex >= 0) {
        (void)pool_member_dword(vm, entityIndex, 0x134u, &kvIndex);  /* member 77 */
    }
    if (kvIndex >= 0 && g_kv_find_fn != NULL) {
        int room = PC_STACK_MAX - vm->sp - 1;   /* reserve one for the count (audit F9) */
        (void)g_kv_find_fn(g_kv_find_user, kvIndex, primi_text(vm, &args[1]),
                           vals, PC_STACK_MAX, &count);
        if (room < 0)             { room = 0; }
        if (count < 0)            { count = 0; }
        if (count > room)         { count = room; }
    }
    /* PINNED: push each matching value as a float (tag 2). */
    for (i = 0; i < count; i++) {
        v.tag = (uint8_t)PCV_FLOAT;
        v.v.f = vals[i];
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    }
    /* PINNED: push the count as an int (tag 1). */
    v.tag = (uint8_t)PCV_INT;
    v.v.i = count;
    if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Service dispatch / intensity color                                  */
/* ------------------------------------------------------------------ */

/* runService(selfIndex, serviceName) — PC_Prim_runService 0x44eaf0.
 *
 * Retail saves the VM's value/exec stacks, sets the self index to arg0, resolves
 * arg1 in the Services table and re-enters PC_Interpret at codeAddr+1, then
 * restores the stacks (globals/naturals are shared). Dispatching into the bound
 * object is the world/VM subsystem, so this prim is a thin seam: the host
 * provider performs the nested-VM run. With no provider it is a void no-op,
 * exactly like the port's other host seams (PD-P18 family). */
static PcodePrimServiceFn g_service_fn;
static void              *g_service_user;

void PcodePrims_SetServiceProvider(PcodePrimServiceFn fn, void *user)
{
    g_service_fn = fn;
    g_service_user = user;
}

static int prim_run_service(PcodeVm *vm, const PcodeValue *args, int argc,
                            PcodeValue *ret)
{
    int selfIndex = -1;

    ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    (void)arg_as_index(&args[0], &selfIndex);   /* float->int or int; bad -> -1 */
    if (vm != NULL && g_service_fn != NULL &&
        primi_text(vm, &args[1]) != NULL)
        (void)g_service_fn(g_service_user, vm, selfIndex, primi_text(vm, &args[1]));
    return PCODE_PRIM_OK;
}

/* setIntensityColor(entityIndex, b1, b2, b3, b4) — PC_Prim_setIntensityColor
 * 0x45c200. Packs the four byte arguments into entity+0x150 as
 * b1 | b4<<8 | b3<<16 | b2<<24 and sets +0x11c bits 0x120000. The body is a pure
 * entity-field write (the renderer reads the field later); no renderer seam is
 * needed. Out-of-range entities are ignored (the port's PD-P11 convention). */
static int prim_set_intensity_color(PcodeVm *vm, const PcodeValue *args, int argc,
                                    PcodeValue *ret)
{
    int      idx, v[4], i;
    uint8_t *base;
    uint32_t flags;
    uint32_t packed;

    ret_void(ret);
    if (argc != 5)
        return PCODE_PRIM_ERR_ARG;
    if (vm == NULL || vm->entityPoolBase == NULL)
        return PCODE_PRIM_OK;
    if (arg_as_index(&args[0], &idx) != 0 || idx < 0 || idx >= vm->selfPoolCount)
        return PCODE_PRIM_OK;
    for (i = 0; i < 4; i++) {
        if (arg_as_index(&args[i + 1], &v[i]) != 0)
            v[i] = 0;
        v[i] &= 0xff;
    }
    packed = (uint32_t)v[0] | ((uint32_t)v[3] << 8) |
             ((uint32_t)v[2] << 16) | ((uint32_t)v[1] << 24);
    base = (uint8_t *)vm->entityPoolBase + (size_t)idx * PC_ENTITY_SIZE_BYTES;
    memcpy(base + 0x150u, &packed, sizeof packed);
    memcpy(&flags, base + 0x11cu, sizeof flags);
    flags |= 0x00120000u;
    memcpy(base + 0x11cu, &flags, sizeof flags);
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Player record prims (handicap / assassin target)                    */
/* ------------------------------------------------------------------ */

static PcodePrimPlayerIndexFn g_player_fn;
static void                  *g_player_user;
static PcodePrimHandicapFn    g_handicap_fn;
static void                  *g_handicap_user;
static PcodePrimKvStringFindFn g_kv_string_find_fn;
static void                   *g_kv_string_find_user;
static int32_t                g_handicap[4];
static int32_t                g_assassin_target[4] = { -1, -1, -1, -1 };

void PcodePrims_SetPlayerProvider(PcodePrimPlayerIndexFn fn, void *user)
{
    g_player_fn = fn;
    g_player_user = user;
}

void PcodePrims_SetHandicapProvider(PcodePrimHandicapFn fn, void *user)
{
    g_handicap_fn = fn;
    g_handicap_user = user;
}

void PcodePrims_SetKvStringFindProvider(PcodePrimKvStringFindFn fn, void *user)
{
    g_kv_string_find_fn = fn;
    g_kv_string_find_user = user;
}

static int prim_player_index(PcodeVm *vm, const PcodeValue *a)
{
    int idx = -1;
    (void)vm;
    if (arg_as_index(a, &idx) != 0 || idx < 0 || g_player_fn == NULL)
        return -1;
    idx = g_player_fn(g_player_user, idx);
    return (idx >= 0 && idx < 4) ? idx : -1;
}

/* getPlayerHandicap(entity) — pushes the player's handicap as an int (retail
 * FUN_00455940 tags the pushed dword 1). Non-players push 0. */
static int prim_get_player_handicap(PcodeVm *vm, const PcodeValue *args, int argc,
                                    PcodeValue *ret)
{
    int p;
    ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    p = prim_player_index(vm, &args[0]);
    ret->tag = (uint8_t)PCV_INT;
    ret->v.i = (p >= 0)
                   ? (g_handicap_fn != NULL ? g_handicap_fn(g_handicap_user, p)
                                            : g_handicap[p])
                   : 0;
    return PCODE_PRIM_OK;
}

/* setAssassinTarget(entity, target) — sets the player record's target. */
static int prim_set_assassin_target(PcodeVm *vm, const PcodeValue *args, int argc,
                                    PcodeValue *ret)
{
    int p, target = -1;
    ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    p = prim_player_index(vm, &args[0]);
    (void)arg_as_index(&args[1], &target);
    if (p >= 0)
        g_assassin_target[p] = target;
    return PCODE_PRIM_OK;
}

/* getAssassinTarget(entity) — pushes the stored target, or -1. */
static int prim_get_assassin_target(PcodeVm *vm, const PcodeValue *args, int argc,
                                    PcodeValue *ret)
{
    int p;
    ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    p = prim_player_index(vm, &args[0]);
    ret->tag = (uint8_t)PCV_INT;
    ret->v.i = (p >= 0) ? g_assassin_target[p] : -1;
    return PCODE_PRIM_OK;
}

/* actorAlreadyMoving(entity) — PINNED body 0x4691f0: pushes int 1 when any of
 * velocity (0x74/0x78/0x7c) or angular velocity (0xc4/0xc8/0xcc) exceeds 0.001,
 * else int 0. Out-of-range entities push 0 (port convention). */
static int prim_actor_already_moving(PcodeVm *vm, const PcodeValue *args, int argc,
                                     PcodeValue *ret)
{
    static const size_t offs[6] = { 0x74u, 0x78u, 0x7cu, 0xc4u, 0xc8u, 0xccu };
    int      idx = -1;
    uint8_t *base;
    int      moving = 0, i;

    ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    if (vm != NULL && vm->entityPoolBase != NULL &&
        arg_as_index(&args[0], &idx) == 0 && idx >= 0 && idx < vm->selfPoolCount) {
        base = (uint8_t *)vm->entityPoolBase + (size_t)idx * PC_ENTITY_SIZE_BYTES;
        for (i = 0; i < 6; i++) {
            float f;
            memcpy(&f, base + offs[i], sizeof f);
            if (f > 0.001f || f < -0.001f) { moving = 1; break; }
        }
    }
    ret->tag = (uint8_t)PCV_INT;
    ret->v.i = moving;
    return PCODE_PRIM_OK;
}

/* findActorsInRange(self, typeMaskA, typeMaskB, minDist, maxDist, maxResults) —
 * PC_Prim_findActorsInRange 0x44f7b0. Pushes each matching entity as PCV_ENTITY,
 * then the count as int. Matching: other live entity, both masked type words
 * (+0x54/+0x58) non-zero, squared distance in [min^2, max^2]. The port scans the
 * pool linearly, which matches findActorsInRangeNoGrid; findActorsInRange in
 * retail walks the actor grid, so the SET is the same but the emission ORDER is
 * pool order here (documented port approximation). maxResults == 0 means
 * unlimited (retail's iVar8==0 compare never matches). */
static int prim_find_actors_in_range(PcodeVm *vm, const PcodeValue *args, int argc)
{
    int      self = -1, maskA = 0, maskB = 0, maxResults = 0, count = 0, i;
    float    minD = 0.0f, maxD = 0.0f;
    uint8_t *base;
    float    so[3], min2, max2;

    if (argc != 6 || vm == NULL || vm->entityPoolBase == NULL)
        return PCODE_PRIM_ERR_ARG;
    if (arg_as_index(&args[0], &self) != 0 || self < 0 || self >= vm->selfPoolCount)
        goto push_count;
    (void)arg_as_index(&args[1], &maskA);
    (void)arg_as_index(&args[2], &maskB);
    (void)arg_as_float(&args[3], &minD);
    (void)arg_as_float(&args[4], &maxD);
    (void)arg_as_index(&args[5], &maxResults);
    base = (uint8_t *)vm->entityPoolBase;
    memcpy(so, base + (size_t)self * PC_ENTITY_SIZE_BYTES + 0x68u, sizeof so);
    min2 = minD * minD;
    max2 = maxD * maxD;

    for (i = 0; i < vm->selfPoolCount; i++) {
        uint8_t  *e;
        uint32_t  flags, cls, typ;
        float     o[3], dx, dy, dz, d2;
        PcodeValue v;

        if (i == self)
            continue;
        e = base + (size_t)i * PC_ENTITY_SIZE_BYTES;
        memcpy(&flags, e + 0x11cu, sizeof flags);
        if ((flags & 0x80000000u) == 0u)
            continue;
        memcpy(&cls, e + 0x54u, sizeof cls);
        memcpy(&typ, e + 0x58u, sizeof typ);
        if ((maskA & (int)cls) == 0 || (maskB & (int)typ) == 0)
            continue;
        memcpy(o, e + 0x68u, sizeof o);
        dx = o[0] - so[0]; dy = o[1] - so[1]; dz = o[2] - so[2];
        d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < min2 || d2 > max2)
            continue;
        v.tag = (uint8_t)PCV_ENTITY;
        v.v.i = i;
        if (PcodeVm_Push(vm, v) != 0)
            return PCODE_PRIM_ERR_STATE;
        count++;
        if (maxResults != 0 && count == maxResults)
            break;
    }
push_count:
    {
        PcodeValue v;
        v.tag = (uint8_t)PCV_INT;
        v.v.i = count;
        if (PcodeVm_Push(vm, v) != 0)
            return PCODE_PRIM_ERR_STATE;
    }
    return PCODE_PRIM_OK;
}


/* angleSubactor(entity, angle) — PC_Prim_angleSubactor 0x45a1f0 writes the
 * float angle to entity+0x19c. Out-of-range entities are ignored (PD-P11). */
static int prim_angle_subactor(PcodeVm *vm, const PcodeValue *args, int argc,
                               PcodeValue *ret)
{
    int      idx = -1;
    float    angle = 0.0f;
    uint8_t *base;

    ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    if (vm == NULL || vm->entityPoolBase == NULL ||
        arg_as_index(&args[0], &idx) != 0 || idx < 0 || idx >= vm->selfPoolCount)
        return PCODE_PRIM_OK;
    (void)arg_as_float(&args[1], &angle);
    base = (uint8_t *)vm->entityPoolBase + (size_t)idx * PC_ENTITY_SIZE_BYTES;
    memcpy(base + 0x19cu, &angle, sizeof angle);
    return PCODE_PRIM_OK;
}

/* manyKeyStringsFor(entity, key) — PC_Prim_manyKeyStringsFor 0x4536d0. Pushes
 * each matching pair's interned string id as a FLOAT (retail tags them 2), then
 * the count as int. A non-string key (retail's tag != 3 branch) pushes one float
 * 0. The string-id list comes from a host provider (the map/object bridge); with
 * no provider the list is empty. */
static int prim_many_key_strings_for(PcodeVm *vm, const PcodeValue *args, int argc)
{
    int      idx = -1, kv = -1, count = 0, i;
    int      ids[PC_STACK_MAX];
    uint8_t *base;

    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    if (primi_text(vm, &args[1]) == NULL) {
        PcodeValue v;
        v.tag = (uint8_t)PCV_FLOAT;
        v.v.f = 0.0f;
        return PcodeVm_Push(vm, v) == 0 ? PCODE_PRIM_OK : PCODE_PRIM_ERR_STATE;
    }
    if (vm != NULL && vm->entityPoolBase != NULL &&
        arg_as_index(&args[0], &idx) == 0 && idx >= 0 && idx < vm->selfPoolCount) {
        base = (uint8_t *)vm->entityPoolBase + (size_t)idx * PC_ENTITY_SIZE_BYTES;
        memcpy(&kv, base + 0x134u, sizeof kv);
        if (kv >= 0 && g_kv_string_find_fn != NULL)
            count = g_kv_string_find_fn(g_kv_string_find_user, kv, primi_text(vm, &args[1]),
                                        ids, PC_STACK_MAX - 1);
        if (count < 0) count = 0;
        if (count > PC_STACK_MAX - 1) count = PC_STACK_MAX - 1;
    }
    for (i = 0; i < count; i++) {
        PcodeValue v;
        v.tag = (uint8_t)PCV_FLOAT;
        v.v.f = (float)ids[i];
        if (PcodeVm_Push(vm, v) != 0)
            return PCODE_PRIM_ERR_STATE;
    }
    {
        PcodeValue v;
        v.tag = (uint8_t)PCV_INT;
        v.v.i = count;
        if (PcodeVm_Push(vm, v) != 0)
            return PCODE_PRIM_ERR_STATE;
    }
    return PCODE_PRIM_OK;
}

/* findActorNamed(nameId) — 0x44f0c0: scan the pool for a live entity other than
 * self whose +0x1c name id equals arg0; push its index as PCV_ENTITY, or -1. */
/* String argument as text, or NULL for a non-string. Retail's tag 3 covers both forms the
 * port has: text already resolved, and an index (what a string local or member yields). */
const char *primi_text(const PcodeVm *vm, const PcodeValue *a)
{
    if (a->tag == (uint8_t)PCV_STRING)
        return a->v.s;
    if (a->tag == (uint8_t)PCV_STRING_INDEX && vm != NULL && vm->object != NULL)
        return Object_String(vm->object, a->v.i);
    return NULL;
}

/* A name argument as the string-table index actors carry at +0x1c. Retail compares the
 * raw dword, which for a string IS that index; here a literal arrives as resolved text. */
int primi_name_id(const PcodeVm *vm, const PcodeValue *a)
{
    int out = -1;
    if (a->tag == (uint8_t)PCV_STRING)
        return (vm != NULL) ? (int)Object_StringIdentity(vm->object, a->v.s) : -1;
    if (a->tag == (uint8_t)PCV_FLOAT) {
        (void)arg_as_index(a, &out);     /* fistp @ 0x43e510: round to nearest */
        return out;
    }
    return a->v.i;
}

static int prim_find_actor_named(PcodeVm *vm, const PcodeValue *args, int argc,
                                 PcodeValue *ret)
{
    int      name, i, found = -1;
    uint8_t *base;

    ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    name = primi_name_id(vm, &args[0]);
    if (vm != NULL && vm->entityPoolBase != NULL) {
        base = (uint8_t *)vm->entityPoolBase;
        for (i = 0; i < vm->selfPoolCount; i++) {
            uint8_t *e = base + (size_t)i * PC_ENTITY_SIZE_BYTES;
            uint32_t flags;
            int      ename;
            memcpy(&flags, e + 0x11cu, sizeof flags);
            if ((flags & 0x80000000u) == 0u || i == vm->selfIndex)
                continue;
            memcpy(&ename, e + 0x1cu, sizeof ename);
            if (ename == name) { found = i; break; }
        }
    }
    ret->tag = (uint8_t)PCV_ENTITY;
    ret->v.i = found;
    return PCODE_PRIM_OK;
}

/* findAllActorsNamed(nameId) — 0x44f160: push every matching entity index (tag 5)
 * then the count, which retail also tags 5 (quirk; reproduced). */
static int prim_find_all_actors_named(PcodeVm *vm, const PcodeValue *args, int argc)
{
    int      name, i, count = 0;
    uint8_t *base;

    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    name = primi_name_id(vm, &args[0]);
    if (vm != NULL && vm->entityPoolBase != NULL) {
        base = (uint8_t *)vm->entityPoolBase;
        for (i = 0; i < vm->selfPoolCount; i++) {
            uint8_t *e = base + (size_t)i * PC_ENTITY_SIZE_BYTES;
            uint32_t flags;
            int      ename;
            PcodeValue v;
            memcpy(&flags, e + 0x11cu, sizeof flags);
            if ((flags & 0x80000000u) == 0u || i == vm->selfIndex)
                continue;
            memcpy(&ename, e + 0x1cu, sizeof ename);
            if (ename != name)
                continue;
            v.tag = (uint8_t)PCV_ENTITY;
            v.v.i = i;
            if (PcodeVm_Push(vm, v) != 0)
                return PCODE_PRIM_ERR_STATE;
            count++;
        }
    }
    {
        PcodeValue v;
        v.tag = (uint8_t)PCV_ENTITY;      /* retail tags the count 5 too */
        v.v.i = count;
        if (PcodeVm_Push(vm, v) != 0)
            return PCODE_PRIM_ERR_STATE;
    }
    return PCODE_PRIM_OK;
}

/* moveActor(entity, x, y, z) — 0x46a890/FUN_00401560: write the origin
 * (+0x68/6c/70), set +0x11c bit 0x08000000, clear +0x120 bit 0x20000, all between
 * taking the actor out of the grid and linking it again. Retail also moves the player's
 * separate camera entity; that is a port gap (the follow camera reads the player origin,
 * so the visual camera still tracks). */
static int prim_move_actor(PcodeVm *vm, const PcodeValue *args, int argc,
                           PcodeValue *ret)
{
    int      idx = -1;
    float    o[3] = { 0.0f, 0.0f, 0.0f };
    uint8_t *base;
    uint32_t flags;
    uint32_t pcsav;
    int      i;

    ret_void(ret);
    if (argc != 4)
        return PCODE_PRIM_ERR_ARG;
    if (vm == NULL || vm->entityPoolBase == NULL ||
        arg_as_index(&args[0], &idx) != 0 || idx < 0 || idx >= vm->selfPoolCount)
        return PCODE_PRIM_OK;
    for (i = 0; i < 3; i++)
        (void)arg_as_float(&args[i + 1], &o[i]);
    base = (uint8_t *)vm->entityPoolBase + (size_t)idx * PC_ENTITY_SIZE_BYTES;
    if (g_actor_grid_fn != NULL)
        (void)g_actor_grid_fn(g_actor_grid_user, idx, 0);
    memcpy(base + 0x68u, o, sizeof o);
    memcpy(&flags, base + 0x11cu, sizeof flags);
    flags |= 0x08000000u;
    memcpy(base + 0x11cu, &flags, sizeof flags);
    memcpy(&pcsav, base + 0x120u, sizeof pcsav);
    pcsav &= 0xfffdffffu;
    memcpy(base + 0x120u, &pcsav, sizeof pcsav);
    if (g_actor_grid_fn != NULL)
        (void)g_actor_grid_fn(g_actor_grid_user, idx, 1);
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Camera-path prims (copy / angle-wrap / vector / actor-scan)         */
/* ------------------------------------------------------------------ */

/*
 * copyFloatToInt(x) — PINNED name+arity+semantics (PC_Prim_copyFloatToInt @
 * 0x45a330). Reinterprets the argument's raw 4-byte slot as an INT and pushes it
 * (FUN_00455940 = push-int, tag 1). Retail: `if (tag==2) push_int(raw_float_bits)
 * else push_int((int)(float)raw_int)`. Because the port's PcodeValue stores the
 * value in a union, both branches reduce to "copy the raw slot bits into an int":
 *   - float input -> the float's bit pattern tagged int (a bit cast, NOT a numeric
 *     conversion — this is the path the camera uses to read its int state word out
 *     of a float natural, e.g. copyFloatToInt(nat[1]) at 0x11617);
 *   - int input   -> the same int (retail's int->float->int round trip is identity
 *     for representable ints);
 *   - any other tag -> the raw slot bits (retail reads the slot unconditionally).
 * It never faults and always pushes exactly one int.
 */
static int prim_copy_float_to_int(PcodeVm *vm, const PcodeValue *args, int argc,
                                  PcodeValue *ret)
{
    (void)vm;
    ret_void(ret);
    if (argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = (uint8_t)PCV_INT;
    if (args[0].tag == (uint8_t)PCV_INT) {
        union { float f; int32_t i; } u;
        u.f = (float)args[0].v.i;   /* retail fildl/fstps: int -> float bits */
        ret->v.i = u.i;
    } else {
        ret->v.i = args[0].v.i;     /* raw slot bits reinterpreted as int */
    }
    return PCODE_PRIM_OK;
}

/*
 * copyIntToFloat(x) — PINNED name+arity+semantics (PC_Prim_copyIntToFloat @
 * 0x45a370). The inverse tag change: pushes the value as a FLOAT (FUN_00455900 =
 * push-float, tag 2). Retail: `if (tag==2) push_float((int)CRT_FloatToInteger())
 * else push_float(raw_bits)`. So:
 *   - int input   -> the int's bit pattern tagged float (a bit cast — the camera's
 *     round trip: copyIntToFloat(state_int) at 0x11645/0x11cd1 stores the int state
 *     word into a float natural losslessly);
 *   - float input -> the float ROUNDED to int (retail fistpll), then those int
 *     bits reinterpreted as a float (NOT a bit cast — the fractional value is lost);
 *   - any other tag -> the raw slot bits tagged float.
 * The float->int step is 0x43e510, a 64-bit store of which the low dword is used: a value
 * beyond the int range wraps, NaN gives 0 (Pcode_FloatToInt). Never faults.
 */
static int prim_copy_int_to_float(PcodeVm *vm, const PcodeValue *args, int argc,
                                  PcodeValue *ret)
{
    (void)vm;
    ret_void(ret);
    if (argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = (uint8_t)PCV_FLOAT;
    if (args[0].tag == (uint8_t)PCV_FLOAT) {
        ret->v.i = Pcode_FloatToInt(args[0].v.f);   /* its bits reinterpreted as float */
    } else {
        ret->v.i = args[0].v.i;        /* raw slot bits reinterpreted as float */
    }
    return PCODE_PRIM_OK;
}

/*
 * cameraAngleAdjust(x) — PINNED name+arity+semantics (PC_Prim_cameraAngleAdjust @
 * 0x46ce90). Reads the argument as a float (float used, int widened), then wraps it
 * into [-90 deg, 270 deg) = [-pi/2, 3pi/2) radians by the retail loop form:
 *   while (x < -pi/2) x += 2pi;   while (x >= 3pi/2) x -= 2pi;
 * and pushes the result as a float. The retail literals (-1.5707964f, 4.712389f,
 * 6.2831855f) are used verbatim so the wrap is bit-for-bit aligned with the original.
 * The camera uses it to wrap the target yaw (0x11b1d).
 */
static int prim_camera_angle_adjust(PcodeVm *vm, const PcodeValue *args, int argc,
                                    PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    while (x < -1.5707964f) { x += 6.2831855f; }
    while (x >=  4.712389f) { x -= 6.2831855f; }
    ret->tag = (uint8_t)PCV_FLOAT;
    ret->v.f = x;
    return PCODE_PRIM_OK;
}

/*
 * cameraAngleAdjust2(x) — PINNED name+arity+semantics (PC_Prim_cameraAngleAdjust2 @
 * 0x46cf20). Identical structure to cameraAngleAdjust but wraps into [-180 deg,
 * 180 deg) = [-pi, pi):
 *   while (x < -pi) x += 2pi;   while (x >= pi) x -= 2pi;
 * (the same range as normalizeAngle, but WITHOUT its 1e15 guard or 30*pi atan2
 * pre-reduction — a pure loop, exactly as retail). The camera uses it on the level
 * branch (0x11b6a).
 */
static int prim_camera_angle_adjust2(PcodeVm *vm, const PcodeValue *args, int argc,
                                     PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    while (x < -3.1415927f) { x += 6.2831855f; }
    while (x >=  3.1415927f) { x -= 6.2831855f; }
    ret->tag = (uint8_t)PCV_FLOAT;
    ret->v.f = x;
    return PCODE_PRIM_OK;
}

/*
 * angleToActor(a, b) — PINNED name+arity+semantics (PC_Prim_angleToActor @
 * 0x46cc60). Resolves two entity indices (each float rounded to int, else int),
 * reads each entity's origin (+0x68 x, +0x6c y), and pushes the 2D yaw from A to B
 * in [0, 2pi) as a float. Retail: dx = B.x-A.x, dy = B.y-A.y (dz = 0); len =
 * VectorLength(dx,dy,0); if len >= 0.001 then angle = acos(dx/len) (in [0,pi]) else
 * angle = 0; if dy < 0 then angle = 2pi - angle. That is atan2(dy,dx) folded into
 * [0,2pi), with a zero-length (len < 0.001) result of 0. The camera uses it on the
 * throwaway spawnXYZ actor (0x11c71) to get the yaw to the desired follow point.
 * PORT DECISION PD-P22: an unresolvable entity index (non-numeric arg, no pool, or
 * index outside 0..selfPoolCount-1) yields 0.0f — the same "no direction" value as
 * the zero-length case — rather than reproducing retail's unchecked EntityFromIndex
 * read of a garbage slot (the PD-P11 convention). The port uses acosf where retail
 * uses the CRT double acos; the value is the same function to float precision.
 */
static int prim_angle_to_actor(PcodeVm *vm, const PcodeValue *args, int argc,
                               PcodeValue *ret)
{
    int   ia = -1, ib = -1;
    float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
    float dx, dy, len, ang;
    uint8_t *base;

    ret_void(ret);
    ret->tag = (uint8_t)PCV_FLOAT;
    ret->v.f = 0.0f;
    if (argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (vm == NULL || vm->entityPoolBase == NULL ||
        arg_as_index(&args[0], &ia) != 0 || ia < 0 || ia >= vm->selfPoolCount ||
        arg_as_index(&args[1], &ib) != 0 || ib < 0 || ib >= vm->selfPoolCount) {
        return PCODE_PRIM_OK;                 /* PD-P22: unresolvable -> 0.0f */
    }
    base = (uint8_t *)vm->entityPoolBase;
    memcpy(&ax, base + (size_t)ia * PC_ENTITY_SIZE_BYTES + 0x68u, sizeof ax);
    memcpy(&ay, base + (size_t)ia * PC_ENTITY_SIZE_BYTES + 0x6cu, sizeof ay);
    memcpy(&bx, base + (size_t)ib * PC_ENTITY_SIZE_BYTES + 0x68u, sizeof bx);
    memcpy(&by, base + (size_t)ib * PC_ENTITY_SIZE_BYTES + 0x6cu, sizeof by);
    dx  = bx - ax;
    dy  = by - ay;
    len = sqrtf(dx * dx + dy * dy);
    if (len >= 0.001f) {
        float c = dx / len;
        if (c >  1.0f) { c =  1.0f; }
        if (c < -1.0f) { c = -1.0f; }
        ang = acosf(c);                        /* [0, pi] */
    } else {
        ang = 0.0f;                            /* PINNED: zero-length -> 0 */
    }
    if (dy < 0.0f) {
        ang = 6.2831855f - ang;               /* fold into [0, 2pi) */
    }
    ret->v.f = ang;
    return PCODE_PRIM_OK;
}

/*
 * dotProduct(ax,ay,az,bx,by,bz) — PINNED name+arity+semantics (PC_Prim_dotProduct @
 * 0x45c080). Six arguments, each read as a float (float used, int widened). Pushes
 * ONE float: the dot product of the two 3-vectors. Retail computes
 * `arg3*arg0 + arg5*arg2 + arg4*arg1` = ax*bx + ay*by + az*bz. Never faults.
 */
static int prim_dot_product(PcodeVm *vm, const PcodeValue *args, int argc,
                            PcodeValue *ret)
{
    float a[6];
    int   i;

    (void)vm;
    ret_void(ret);
    if (argc != 6) {
        return PCODE_PRIM_ERR_ARG;
    }
    for (i = 0; i < 6; i++) {
        if (arg_as_float(&args[i], &a[i]) != 0) {
            return PCODE_PRIM_ERR_ARG;
        }
    }
    ret->tag = (uint8_t)PCV_FLOAT;
    ret->v.f = a[0] * a[3] + a[1] * a[4] + a[2] * a[5];
    return PCODE_PRIM_OK;
}

/*
 * normalize(x,y,z) — PINNED (PC_Prim_normalize @ 0x45bee0). MULTI-VALUE: divides by the
 * length and pushes z, then y, then x. Retail has no zero guard, so a zero vector gives
 * NaN there and here.
 */
static int prim_normalize(PcodeVm *vm, const PcodeValue *args, int argc)
{
    float      a[3], len;
    int        i;
    PcodeValue v;

    if (vm == NULL || argc != 3) {
        return PCODE_PRIM_ERR_ARG;
    }
    for (i = 0; i < 3; i++) {
        if (arg_as_float(&args[i], &a[i]) != 0) {
            return PCODE_PRIM_ERR_ARG;
        }
    }
    len = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    v.tag = (uint8_t)PCV_FLOAT;
    for (i = 2; i >= 0; i--) {
        v.v.f = a[i] / len;
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    }
    return PCODE_PRIM_OK;
}

/*
 * crossProduct(ax,ay,az,bx,by,bz) — PINNED name+arity+semantics
 * (PC_Prim_crossProduct @ 0x45c110). MULTI-VALUE: six float arguments (as for
 * dotProduct), pushes THREE floats — the cross product of the two 3-vectors. The
 * retail push order is (z, y, x) of u x v (u = arg0..2, v = arg3..5):
 *   push1 = az*by - ay*bx   (z)
 *   push2 = ay*bz - az*by?  -> see below
 * Reproduced verbatim from the retail body (FUN_00455900 called three times):
 *   push1 = f4*a0 - f3*a1 = ax*by - ay*bx
 *   push2 = f3*a2 - f5*a0 = az*bx - bz*ax
 *   push3 = f5*a1 - f4*a2 = bz*ay - by*az
 * so the stack (top-first) reads x, y, z in pop order — the standard u x v. Each push
 * is bounds-checked; a stack overflow faults (PcodeVm_Push).
 */
static int prim_cross_product(PcodeVm *vm, const PcodeValue *args, int argc)
{
    float a[6];
    int   i;
    PcodeValue v;

    if (vm == NULL || argc != 6) {
        return PCODE_PRIM_ERR_ARG;
    }
    for (i = 0; i < 6; i++) {
        if (arg_as_float(&args[i], &a[i]) != 0) {
            return PCODE_PRIM_ERR_ARG;
        }
    }
    v.tag = (uint8_t)PCV_FLOAT;
    v.v.f = a[4] * a[0] - a[3] * a[1];   /* push1 = ax*by - ay*bx (z) */
    if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    v.v.f = a[3] * a[2] - a[5] * a[0];   /* push2 = az*bx - bz*ax (x) */
    if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    v.v.f = a[5] * a[1] - a[4] * a[2];   /* push3 = bz*ay - by*az (y) */
    if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    return PCODE_PRIM_OK;
}

/*
 * findActor(maskA, maskB) — PINNED name+arity+semantics (PC_Prim_findActor @
 * 0x44efc0). MULTI-VALUE: two type-mask arguments (each float rounded to int, else
 * int). Scans the entity pool and pushes every live entity whose two type words
 * match — `(entity+0x11c & 0x80000000) && (entity+0x54 & maskA) && (entity+0x58 &
 * maskB)` — each as PCV_ENTITY (tag 5), then the count as an int (tag 1). Retail
 * caps the result at 126 (0x7e) matches and pushes 126 as the count when it hits the
 * cap. Unlike findActorNamed it does NOT exclude self. PORT DECISION PD-P23: the
 * port scans the VM's borrowed pool (0..selfPoolCount-1) rather than retail's fixed
 * 512-slot DAT_005245d0 array — the same pool-length approximation findActorsInRange
 * makes — so the SET matches for the entities the port actually has bound.
 */
static int prim_find_actor(PcodeVm *vm, const PcodeValue *args, int argc)
{
    int       maskA = 0, maskB = 0, count = 0, i;
    uint8_t  *base;

    if (argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    (void)arg_as_index(&args[0], &maskA);
    (void)arg_as_index(&args[1], &maskB);
    if (vm != NULL && vm->entityPoolBase != NULL) {
        base = (uint8_t *)vm->entityPoolBase;
        for (i = 0; i < vm->selfPoolCount; i++) {
            uint8_t    *e = base + (size_t)i * PC_ENTITY_SIZE_BYTES;
            uint32_t    flags, cls, typ;
            PcodeValue  v;
            memcpy(&flags, e + 0x11cu, sizeof flags);
            if ((flags & 0x80000000u) == 0u) { continue; }
            memcpy(&cls, e + 0x54u, sizeof cls);
            memcpy(&typ, e + 0x58u, sizeof typ);
            if ((maskA & (int)cls) == 0 || (maskB & (int)typ) == 0) { continue; }
            v.tag = (uint8_t)PCV_ENTITY;
            v.v.i = i;
            if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
            count++;
            if (count == 0x7e) { break; }   /* PINNED: retail caps at 126 */
        }
    }
    {
        PcodeValue v;
        v.tag = (uint8_t)PCV_INT;
        v.v.i = count;
        if (PcodeVm_Push(vm, v) != 0) { return PCODE_PRIM_ERR_STATE; }
    }
    return PCODE_PRIM_OK;
}

/*
 * spawnXYZ(spawnerIndex, x, y, z) — PINNED name+arity+semantics (PC_Prim_spawnXYZ @
 * 0x44e410). Resolves the spawner index (arg0, float rounded to int, else int) and
 * three coordinate floats (arg1..arg3), creates an entity at (x,y,z) with the
 * SPANNER's yaw (+0xa4) and pitch/roll 0, stamps +0x24 = spawner index and +0x64 =
 * the level clock, and pushes the new index (tag int) or -1 on failure. This is
 * `spawn` with an explicit destination; the camera uses it (0x11c67) to place a
 * throwaway actor at the desired follow point. Creation runs through the host
 * spawnXYZ seam (PcodePrims_SetSpawnXYZProvider) and the clock through the level-clock
 * seam. PORT DECISION PD-P24: with no spawnXYZ provider the prim pushes -1 (the
 * "could not create" result) rather than inventing an entity; a non-numeric arg0
 * (PD-P12) also yields -1; a non-numeric coordinate is read as 0.0 (PD-P10); with no
 * clock provider the clock passed to the provider is 0.0f. The pushed value is always
 * an int (retail forces tag 1).
 */
static int prim_spawn_xyz(PcodeVm *vm, const PcodeValue *args, int argc,
                          PcodeValue *ret)
{
    int   spawnerIndex = -1;
    int   newIndex     = -1;
    float x = 0.0f, y = 0.0f, z = 0.0f, clock = 0.0f;

    (void)vm;
    ret_void(ret);
    if (argc != 4) {
        return PCODE_PRIM_ERR_ARG;
    }
    (void)arg_as_float(&args[1], &x);   /* PD-P10: non-numeric coordinate -> 0.0 */
    (void)arg_as_float(&args[2], &y);
    (void)arg_as_float(&args[3], &z);
    if (arg_as_index(&args[0], &spawnerIndex) == 0 && spawnerIndex >= 0 &&
        g_spawnxyz_fn != NULL) {
        if (g_clock_fn != NULL) {
            clock = g_clock_fn(g_clock_user);
        }
        newIndex = g_spawnxyz_fn(g_spawnxyz_user, spawnerIndex, x, y, z, clock);
    }
    ret->tag = (uint8_t)PCV_INT;        /* PINNED: retail pushes the index with tag 1 */
    ret->v.i = (newIndex >= 0) ? newIndex : -1;
    return PCODE_PRIM_OK;
}

/*
 * findNonThinkingVisible(self, maskA, maskB, minDist, maxDist, maxCount, hCone,
 * vCone, pitchRef) — PINNED name+arity+argument-resolution (PC_Prim_findNonThinkingVisible
 * @ 0x46b4d0). The camera service's obstruction trace (0x11582). Argument resolution
 * is PINNED from the retail prologue: arg0 = self entity index (float rounded to
 * int, else int); arg1/arg2 = the two type masks (same int convention); arg3/arg4 =
 * min/max distance (float); arg5 = max count (int); arg6/arg7/arg8 = horizontal cone,
 * vertical cone, pitch reference (float). It pushes ONE int: the number of visible
 * actors found (FUN_00455940 = push-int). The actor-grid walk and the view-cone
 * visibility test are NOT pinned in this lane (camera-pcode.md §6.4), so the trace
 * runs through the host visibility seam (PcodePrims_SetVisibleProvider). PORT
 * DECISION PD-P25: with no provider the prim reports 0 visible actors (retail's
 * "nothing found" count) rather than faulting; a non-numeric index/mask/count is read
 * as -1/0 (the PD-P12 convention) and a non-numeric float as 0.0 (PD-P10). The pushed
 * value is always an int (retail tag 1).
 */
static int prim_find_non_thinking_visible(PcodeVm *vm, const PcodeValue *args,
                                          int argc, PcodeValue *ret)
{
    int   self = -1, maskA = 0, maskB = 0, maxCount = 0, count = 0;
    float minDist = 0.0f, maxDist = 0.0f, hCone = 0.0f, vCone = 0.0f, pitchRef = 0.0f;

    (void)vm;
    ret_void(ret);
    if (argc != 9) {
        return PCODE_PRIM_ERR_ARG;
    }
    (void)arg_as_index(&args[0], &self);
    (void)arg_as_index(&args[1], &maskA);
    (void)arg_as_index(&args[2], &maskB);
    (void)arg_as_float(&args[3], &minDist);
    (void)arg_as_float(&args[4], &maxDist);
    (void)arg_as_index(&args[5], &maxCount);
    (void)arg_as_float(&args[6], &hCone);
    (void)arg_as_float(&args[7], &vCone);
    (void)arg_as_float(&args[8], &pitchRef);
    if (g_visible_fn != NULL && self >= 0) {
        count = g_visible_fn(g_visible_user, self, maskA, maskB, minDist, maxDist,
                             maxCount, hCone, vCone, pitchRef);
        if (count < 0) { count = 0; }
    }
    ret->tag = (uint8_t)PCV_INT;        /* PINNED: retail pushes the count with tag 1 */
    ret->v.i = count;
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Built-in table                                                      */
/* ------------------------------------------------------------------ */

static const struct {
    const char  *name;
    int          arity;
    PcodePrimFn  fn;
} k_builtins[] = {
    { "sysprint",            1, prim_sysprint             },
    { "dprint",              2, prim_dprint               },
    { "dprint2",             3, prim_dprint2              },
    { "dprint3",             4, prim_dprint3              },
    { "pcprint",             1, prim_pcprint              },
    { "pcprint2",            2, prim_pcprint2             },
    { "pcprint3",            3, prim_pcprint3             },
    { "sin",                 1, prim_sin                  },
    { "cos",                 1, prim_cos                  },
    { "floor",               1, prim_floor                },
    { "fabs",                1, prim_fabs                 },
    { "sqrt",                1, prim_sqrt                 },
    { "asin",                1, prim_asin                 },
    { "acos",                1, prim_acos                 },
    { "atan2",               2, prim_atan2                },
    { "normalizeAngle",      1, prim_normalize_angle      },
    { "addNormalizedAngles", 2, prim_add_normalized_angles},
    { "frand",               1, prim_frand                },
    { "keyValue",            2, prim_key_value            },
    { "keyValueFor",         3, prim_key_value_for        },
    { "keyString",           2, prim_key_string           },
    { "keyStringFor",        3, prim_key_string_for       },
    { "remove",              1, prim_remove               },
    { "linkActor",           1, prim_link_actor           },
    { "unlinkActor",         1, prim_unlink_actor         },
    { "linkSubactor",        2, prim_link_subactor        },
    { "offsetSubactor",      4, prim_offset_subactor      },
    { "playSound",           2, prim_play_sound           },
    { "forceSound",          2, prim_force_sound          },
    { "stopSound",           2, prim_stop_sound           },
    { "setAnim",             2, prim_set_anim             },
    { "spawn",               1, prim_spawn                },
    { "runService",          2, prim_run_service            },
    { "setIntensityColor",   5, prim_set_intensity_color    },
    { "getPlayerHandicap",   1, prim_get_player_handicap     },
    { "setAssassinTarget",   2, prim_set_assassin_target     },
    { "getAssassinTarget",   1, prim_get_assassin_target     },
    { "actorAlreadyMoving",  1, prim_actor_already_moving    },
    { "angleSubactor",       2, prim_angle_subactor           },
    { "findActorNamed",      1, prim_find_actor_named         },
    { "moveActor",           4, prim_move_actor               },
    { "copyFloatToInt",      1, prim_copy_float_to_int        },
    { "copyIntToFloat",      1, prim_copy_int_to_float        },
    { "cameraAngleAdjust",   1, prim_camera_angle_adjust      },
    { "cameraAngleAdjust2",  1, prim_camera_angle_adjust2     },
    { "angleToActor",        2, prim_angle_to_actor           },
    { "dotProduct",          6, prim_dot_product              },
    { "spawnXYZ",            4, prim_spawn_xyz                },
    { "findNonThinkingVisible", 9, prim_find_non_thinking_visible },
};

/*
 * MULTI-VALUE built-ins (PcodePrimMultiFn): they push their own results through
 * PcodeVm_Push instead of writing a single *ret. Registered alongside the single
 * prims so the interpreter dispatches them through the same Prims-table name lookup.
 */
static const struct {
    const char      *name;
    int              arity;
    PcodePrimMultiFn fn;
} k_multi_builtins[] = {
    { "keyNormalFor",     1, prim_key_normal_for     },
    { "manyKeyValuesFor", 2, prim_many_key_values_for},
    { "findActorsInRange", 6, prim_find_actors_in_range},
    { "findActorsInRangeNoGrid", 6, prim_find_actors_in_range},
    { "manyKeyStringsFor", 2, prim_many_key_strings_for},
    { "findAllActorsNamed", 1, prim_find_all_actors_named},
    { "crossProduct",      6, prim_cross_product       },
    { "normalize",         3, prim_normalize           },
    { "findActor",         2, prim_find_actor          },
};

int PcodePrims_IsRetailUnregistered(const char *name)
{
    return name != NULL && strcmp(name, "setFaceFlags") == 0;
}

/* The prim FAMILIES live in their own files (prims_query/player/motion.c). They are
 * weak here so the small harnesses that link only prims.c still link; the engine
 * links all three and its boot log reports any prim the object needs and lacks. */
#pragma weak PcodePrimsQuery_Init
#pragma weak PcodePrimsPlayer_Init
#pragma weak PcodePrimsMotion_Init

void PcodePrims_Init(void)
{
    size_t i;

    if (PcodePrimsQuery_Init)  PcodePrimsQuery_Init();
    if (PcodePrimsPlayer_Init) PcodePrimsPlayer_Init();
    if (PcodePrimsMotion_Init) PcodePrimsMotion_Init();

    for (i = 0; i < sizeof k_builtins / sizeof k_builtins[0]; i++) {
        /* Idempotent: never clobber an existing registration. */
        if (PcodePrims_FindByName(k_builtins[i].name) == NULL) {
            PcodePrims_Register(k_builtins[i].name, -1, k_builtins[i].arity,
                                k_builtins[i].fn);
        }
    }
    for (i = 0; i < sizeof k_multi_builtins / sizeof k_multi_builtins[0]; i++) {
        if (PcodePrims_FindByName(k_multi_builtins[i].name) == NULL) {
            PcodePrims_RegisterMulti(k_multi_builtins[i].name, -1,
                                     k_multi_builtins[i].arity,
                                     k_multi_builtins[i].fn);
        }
    }
}
