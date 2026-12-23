/*
 * prims_motion.c — MOTION/WORLD prim family: thrust, jump, polyobj linking and
 * texture swaps, subactor unlink, forced animation, dupspawn, keyValueActor,
 * particles.
 *
 * Provenance: spec-derived (GPL v2 posture). Each prim cites its retail address and
 * line in the decompiled listing; nothing is copied. Argument rule, checked against
 * the disassembly of 0x452460 / 0x451cf0 / 0x4542d0: an index is `fistp` when tagged
 * float and the raw dword otherwise (primi_int); a float is the stored float when
 * tagged float and `fild` of the dword otherwise (primi_float). The decompiler prints
 * both float branches identically, which hides that conversion.
 *
 * PORT DECISION (family-wide): an entity index outside the bound pool is ignored.
 * Retail turns any index into a pointer and writes through it.
 */
#include "prims_motion.h"

#include "object.h"
#include "pal.h"
#include "prims_internal.h"

#include <stdio.h>

#define O_VEL_X        0x74u
#define O_VEL_Y        0x78u
#define O_VEL_Z        0x7cu
#define O_YAW          0xa4u
#define O_PITCH        0xa8u
#define O_KV_INDEX     0x134u
#define O_SUB_NEXT     0x148u  /* subactor chain: next slot, -1 ends it */
#define O_POLY_TEXTURE 0x1b8u  /* int16 string id of the override texture, -1 none */

#define DAMAGE_ROLL    0.007782219909131527f  /* 0x3bff01fe @ 0x4e4a30 = 255/32767 */
#define DAMAGE_SOAK    0.3                    /* double @ 0x4e4a38 */

#define FLAG_POLYOBJ   0x00008000u
#define FLAG_SUBACTOR  0x20000000u

static PcodeMotionProvider g_host;
static void               *g_user;

void PcodePrimsMotion_SetProvider(const PcodeMotionProvider *provider, void *user)
{
    if (provider != NULL) {
        g_host = *provider;
        g_user = user;
    } else {
        memset(&g_host, 0, sizeof g_host);
        g_user = NULL;
    }
}

int PcodePrimsMotion_IsRetailUnregistered(const char *name)
{
    return name != NULL && strcmp(name, "setFaceFlags") == 0;
}

/* thrust(entity, speed) — 0x452460, decomp 73512. Horizontal velocity along the yaw;
 * |speed| < 0.01 stops the actor horizontally. Vertical velocity is untouched. */
static int prim_thrust(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    uint8_t *e;
    float    speed, yaw;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    e = primi_ent(vm, primi_int(&args[0]));
    if (e == NULL)
        return PCODE_PRIM_OK;
    speed = primi_float(&args[1]);
    if (fabsf(speed) < 0.01f) {
        primi_setf(e, O_VEL_X, 0.0f);
        primi_setf(e, O_VEL_Y, 0.0f);
        return PCODE_PRIM_OK;
    }
    yaw = primi_getf(e, O_YAW);
    primi_setf(e, O_VEL_X, speed * cosf(yaw));
    primi_setf(e, O_VEL_Y, speed * sinf(yaw));
    return PCODE_PRIM_OK;
}

/* thrustPitch(entity, speed) — 0x46cdd0, decomp 95920. Velocity along yaw and pitch;
 * |speed| < 0.01 clears all three components. */
static int prim_thrust_pitch(PcodeVm *vm, const PcodeValue *args, int argc,
                             PcodeValue *ret)
{
    uint8_t *e;
    float    speed, yaw, pitch;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    e = primi_ent(vm, primi_int(&args[0]));
    if (e == NULL)
        return PCODE_PRIM_OK;
    speed = primi_float(&args[1]);
    if (fabsf(speed) < 0.01f) {
        primi_setf(e, O_VEL_X, 0.0f);
        primi_setf(e, O_VEL_Y, 0.0f);
        primi_setf(e, O_VEL_Z, 0.0f);
        return PCODE_PRIM_OK;
    }
    yaw   = primi_getf(e, O_YAW);
    pitch = primi_getf(e, O_PITCH);
    primi_setf(e, O_VEL_X, speed * cosf(yaw) * cosf(pitch));
    primi_setf(e, O_VEL_Y, speed * sinf(yaw) * cosf(pitch));
    primi_setf(e, O_VEL_Z, speed * sinf(pitch));
    return PCODE_PRIM_OK;
}

/* jump(entity, speed) — 0x451cf0, decomp 72218. Sets vertical velocity only. */
static int prim_jump(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    uint8_t *e;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    e = primi_ent(vm, primi_int(&args[0]));
    if (e != NULL)
        primi_setf(e, O_VEL_Z, primi_float(&args[1]));
    return PCODE_PRIM_OK;
}

/* findTexture(name) — 0x453ea0, decomp 74873. Despite the name it looks nothing up:
 * it returns the STRING-TABLE INDEX of its argument retagged as an int, or -1 for a
 * non-string. The VM hands a prim the resolved text, so the index is recovered from
 * the bound object; PORT DECISION: when two table entries differ only in case this
 * yields the first, which names the same texture. */
static int prim_find_texture(PcodeVm *vm, const PcodeValue *args, int argc,
                             PcodeValue *ret)
{
    int id = -1;

    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    if (args[0].tag == (uint8_t)PCV_STRING_INDEX) {
        id = args[0].v.i;
    } else if (args[0].tag == (uint8_t)PCV_STRING && args[0].v.s != NULL &&
               vm != NULL && vm->object != NULL) {
        id = (int)Object_StringIdentity(vm->object, args[0].v.s);
        if (id < 0)                          /* host text: look it up */
            id = (int)Object_StringIndex(vm->object, args[0].v.s);
        if (id == 0) {                       /* 0 is also the interner's miss */
            const char *first = Object_String(vm->object, 0);
            if (first == NULL || strcmp(first, args[0].v.s) != 0)
                id = -1;
        }
    }
    primi_ret_int(ret, id);
    return PCODE_PRIM_OK;
}

/* polyChangeAllTextures(entity, texture) — 0x45a760, decomp 81146. Stores the low 16
 * bits of a findTexture() id at +0x1b8. Retail replicates the field and the client
 * retextures every face of the polyobj (0x4850e0 -> 0x486480); the provider does that. */
static int prim_poly_change_all_textures(PcodeVm *vm, const PcodeValue *args, int argc,
                                         PcodeValue *ret)
{
    int      index;
    int16_t  id;
    uint8_t *e;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    index = primi_int(&args[0]);
    e = primi_ent(vm, index);
    if (e == NULL)
        return PCODE_PRIM_OK;
    id = (int16_t)(uint16_t)((uint32_t)primi_int(&args[1]) & 0xffffu);
    memcpy(e + O_POLY_TEXTURE, &id, sizeof id);
    if (g_host.polyTexture != NULL)
        g_host.polyTexture(g_user, index, id);
    return PCODE_PRIM_OK;
}

/* linkPoly(entity) — 0x45a0b0, decomp 80661. Only for slots 0..511 carrying the
 * polyobj flag: transform the brush to the actor and relink it in the polyobj grid. */
static int prim_link_poly(PcodeVm *vm, const PcodeValue *args, int argc,
                          PcodeValue *ret)
{
    int      index;
    uint8_t *e;

    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    index = primi_int(&args[0]);
    e = primi_ent(vm, index);
    if (e != NULL && ((uint32_t)primi_geti(e, PRIMI_O_FLAGS) & FLAG_POLYOBJ) != 0u &&
        g_host.linkPoly != NULL)
        g_host.linkPoly(g_user, index);
    return PCODE_PRIM_OK;
}

/* unlinkSubactor(parent, child) — 0x45a110 -> 0x402f70, decomp 80690 / 1498. Splices
 * the child out of the parent's +0x148 chain. The child's own link and subactor flag
 * are cleared even when it was not in that chain. The walk is bounded by the pool
 * size (PORT DECISION: retail would spin on a cyclic chain). */
static int prim_unlink_subactor(PcodeVm *vm, const PcodeValue *args, int argc,
                                PcodeValue *ret)
{
    int      cur, child, guard;
    uint8_t *c;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    cur   = primi_int(&args[0]);
    child = primi_int(&args[1]);
    c = primi_ent(vm, child);
    if (c == NULL)
        return PCODE_PRIM_OK;
    for (guard = 0; guard < vm->selfPoolCount; guard++) {
        uint8_t *p = primi_ent(vm, cur);
        if (p == NULL)
            break;
        cur = primi_geti(p, O_SUB_NEXT);
        if (cur == child) {
            primi_seti(p, O_SUB_NEXT, primi_geti(c, O_SUB_NEXT));
            break;
        }
    }
    primi_seti(c, O_SUB_NEXT, -1);
    primi_seti(c, PRIMI_O_FLAGS,
               (int32_t)((uint32_t)primi_geti(c, PRIMI_O_FLAGS) & ~FLAG_SUBACTOR));
    return PCODE_PRIM_OK;
}

static int seq_prim(const PcodeValue *args, int argc, PcodeValue *ret, int mode)
{
    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    if (g_host.seqState != NULL)
        g_host.seqState(g_user, primi_int(&args[0]), primi_int(&args[1]), mode);
    return PCODE_PRIM_OK;
}

/* forceAnim(entity, state) — 0x4523c0, decomp 73456 -> SEQ_SetState (103514): like
 * setAnim but restarts the sequence even when the state is unchanged. */
static int prim_force_anim(PcodeVm *vm, const PcodeValue *args, int argc,
                           PcodeValue *ret)
{
    (void)vm;
    return seq_prim(args, argc, ret, PCODE_SEQ_FORCE);
}

/* setAnimMatch(entity, state) — 0x45b940, decomp 81917 -> SEQ_SetStateAtEquivFrame
 * (103574): switch state but keep the frame offset and the current deadline. */
static int prim_set_anim_match(PcodeVm *vm, const PcodeValue *args, int argc,
                               PcodeValue *ret)
{
    (void)vm;
    return seq_prim(args, argc, ret, PCODE_SEQ_MATCH);
}

static void copy_members(uint8_t *dst, const uint8_t *src, unsigned first, unsigned last)
{
    memcpy(dst + first * 4u, src + first * 4u, (size_t)(last - first + 1u) * 4u);
}

/* dupspawn(entity) — 0x44e530, decomp 69618. Creates an actor at the source's origin
 * and angles, copies a fixed list of members and pushes the slot (int tag) or -1.
 * NOT copied, and therefore left at their spawn values: members 5, 6 (measured
 * speed/heading), 0x4b, 0x4e..0x52 (inventory and subactor chains), 0x62 and
 * everything from 0x64 up (grid links, coroutine, message queue, +0x1b8). */
static int prim_dupspawn(PcodeVm *vm, const PcodeValue *args, int argc,
                         PcodeValue *ret)
{
    int            source, slot = -1;
    const uint8_t *src;
    uint8_t       *dst;

    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    source = primi_int(&args[0]);
    src = primi_ent(vm, source);
    if (src != NULL && g_host.createLike != NULL)
        slot = g_host.createLike(g_user, source);
    dst = primi_ent(vm, slot);
    if (dst == NULL) {
        primi_ret_int(ret, -1);
        return PCODE_PRIM_OK;
    }
    copy_members(dst, src, 0x00u, 0x04u);
    copy_members(dst, src, 0x07u, 0x19u);
    copy_members(dst, src, 0x1du, 0x28u);
    copy_members(dst, src, 0x2cu, 0x46u);
    if (g_host.gridLink != NULL)
        g_host.gridLink(g_user, slot, 0);
    copy_members(dst, src, 0x47u, 0x48u);
    if (g_host.gridLink != NULL)
        g_host.gridLink(g_user, slot, 1);
    copy_members(dst, src, 0x49u, 0x4au);
    copy_members(dst, src, 0x4cu, 0x4du);
    copy_members(dst, src, 0x53u, 0x61u);
    copy_members(dst, src, 0x63u, 0x63u);
    primi_ret_int(ret, slot);
    return PCODE_PRIM_OK;
}

/* keyValueActor(entity, key) — 0x4538b0, decomp 74594. Reads `key` from the entity's
 * map key/values and pushes (entity tag) the first live actor whose `name` key has
 * that value, else -1. A missing key is silent; a non-string key or a name nobody
 * carries prints a console warning first. */
static int prim_key_value_actor(PcodeVm *vm, const PcodeValue *args, int argc,
                                PcodeValue *ret)
{
    const uint8_t *e;
    int            found = -2;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    e = primi_ent(vm, primi_int(&args[0]));
    if (primi_text(vm, &args[1]) != NULL) {
        int kv = (e != NULL) ? (int)primi_geti(e, O_KV_INDEX) : -1;
        found = (kv >= 0 && g_host.actorByKey != NULL)
                    ? g_host.actorByKey(g_user, kv, primi_text(vm, &args[1])) : -1;
    }
    if (found == -2) {
        char msg[96];
        (void)snprintf(msg, sizeof msg, "Invalid actor [%.60s]",
                       primi_text(vm, &args[1]) != NULL ? primi_text(vm, &args[1]) : "?");
        PAL_Log(msg);
    }
    primi_ret_ent(ret, found >= 0 ? found : -1);
    return PCODE_PRIM_OK;
}

/* particle(entity, type, sub, f) — 0x4542d0, decomp 75516 (listed under 0x4542c0).
 * Effect at the actor's origin; the trailing vector is {yaw, 0, 0}. */
static int prim_particle(PcodeVm *vm, const PcodeValue *args, int argc,
                         PcodeValue *ret)
{
    PcodeParticleRequest r;
    const uint8_t       *e;

    primi_ret_void(ret);
    if (argc != 4)
        return PCODE_PRIM_ERR_ARG;
    e = primi_ent(vm, primi_int(&args[0]));
    if (e == NULL || g_host.particle == NULL)
        return PCODE_PRIM_OK;
    memset(&r, 0, sizeof r);
    r.type   = primi_int(&args[1]);
    r.sub    = primi_int(&args[2]);
    r.f      = primi_float(&args[3]);
    memcpy(r.pos, e + 0x68u, sizeof r.pos);
    r.vec[0] = primi_getf(e, O_YAW);
    g_host.particle(g_user, &r);
    return PCODE_PRIM_OK;
}

/* particleXYZ(x, y, z, type, sub, f) — 0x454460, decomp 75668: zero vector.
 * particleXYZVector(x, y, z, type, sub, f, vx, vy, vz) — 0x454380, decomp 75572. */
static int prim_particle_xyz(PcodeVm *vm, const PcodeValue *args, int argc,
                                    PcodeValue *ret)
{
    PcodeParticleRequest r;
    int                  i;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 9 && argc != 6)
        return PCODE_PRIM_ERR_ARG;
    if (g_host.particle == NULL)
        return PCODE_PRIM_OK;
    for (i = 0; i < 3; i++) {
        r.pos[i] = primi_float(&args[i]);
        r.vec[i] = (argc == 9) ? primi_float(&args[6 + i]) : 0.0f;
    }
    r.type = primi_int(&args[3]);
    r.sub  = primi_int(&args[4]);
    r.f    = primi_float(&args[5]);
    g_host.particle(g_user, &r);
    return PCODE_PRIM_OK;
}

/* performDamage(attacker, victim) — 0x459e90, decomp 80496 (constants from the image).
 * Four damage classes: attacker base at +0xf4 and die size at +0x104, victim armour at
 * +0xf4; -1 armour = the class cannot hurt. Damage = base + die * (0..7), the factor
 * being the top 3 bits of a random byte. Armour soaks at most 0.3 of itself and loses
 * what it soaked; the rest, summed over the classes, comes off health (+0xec). */
static int prim_perform_damage(PcodeVm *vm, const PcodeValue *args, int argc,
                               PcodeValue *ret)
{
    const uint8_t *a;
    uint8_t       *v;
    int32_t        through = 0;
    unsigned       i;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    a = primi_ent(vm, primi_int(&args[0]));
    v = primi_ent(vm, primi_int(&args[1]));
    if (a == NULL || v == NULL)
        return PCODE_PRIM_OK;
    for (i = 0; i < 4u; i++) {
        int32_t  armour = primi_geti(v, 0xf4u + 4u * i), damage, soak;
        uint32_t roll;

        if (armour == -1)
            continue;
        /* Unsigned arithmetic: script-written operands may wrap, as they do in retail. */
        roll   = ((uint32_t)Pcode_FloatToInt((float)(int32_t)PcodePrims_Rand() * DAMAGE_ROLL) & 0xffu) >> 5;
        damage = (int32_t)(roll * (uint32_t)primi_geti(a, 0x104u + 4u * i) +
                           (uint32_t)primi_geti(a, 0xf4u + 4u * i));
        soak   = Pcode_FloatToInt((float)((double)armour * DAMAGE_SOAK));
        if (damage > soak) {
            through = (int32_t)((uint32_t)through + (uint32_t)damage - (uint32_t)soak);
            armour  = (int32_t)((uint32_t)armour - (uint32_t)soak);
        } else {
            armour  = (int32_t)((uint32_t)armour - (uint32_t)damage);
        }
        primi_seti(v, 0xf4u + 4u * i, armour < 0 ? 0 : armour);
    }
    if (through > 0)
        primi_seti(v, 0xecu, (int32_t)((uint32_t)primi_geti(v, 0xecu) - (uint32_t)through));
    return PCODE_PRIM_OK;
}

/* getAnimDuration(entity) — 0x451d30 -> 0x475ed0, decomp 72249 / 103863. Seconds left
 * in the current frame plus the frames after it (float). */
static int prim_get_anim_duration(PcodeVm *vm, const PcodeValue *args, int argc,
                                  PcodeValue *ret)
{
    int index;

    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    index = primi_int(&args[0]);
    primi_ret_float(ret, (primi_ent(vm, index) != NULL && g_host.animRemaining != NULL)
                             ? g_host.animRemaining(g_user, index) : 0.0f);
    return PCODE_PRIM_OK;
}

/* keyValueTexture(key) — 0x453dc0, decomp 74839. SELF's key names a texture; pushes its
 * resource handle (int) or -1. PORT DECISION: the handle is the index in the map's
 * texture list. It is NOT a findTexture() id. The only shipped caller (GenericPolyobj)
 * stores it in members 0x41/0x42. */
static int prim_key_value_texture(PcodeVm *vm, const PcodeValue *args, int argc,
                                  PcodeValue *ret)
{
    const uint8_t *e;
    int            handle = -1;

    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    e = (vm != NULL) ? primi_ent(vm, vm->selfIndex) : NULL;
    if (e != NULL && primi_text(vm, &args[0]) != NULL &&
        g_host.textureByKey != NULL && primi_geti(e, O_KV_INDEX) >= 0)
        handle = g_host.textureByKey(g_user, (int)primi_geti(e, O_KV_INDEX), primi_text(vm, &args[0]));
    primi_ret_int(ret, handle);
    return PCODE_PRIM_OK;
}

/* pcBreak() — 0x4558d0, decomp 76759. The retail body is a bare return. */
static int prim_pc_break(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    (void)vm; (void)args; (void)argc;
    primi_ret_void(ret);
    return PCODE_PRIM_OK;
}

void PcodePrimsMotion_Init(void)
{
    static const struct { const char *name; int arity; PcodePrimFn fn; } table[] = {
        { "thrust",                2, prim_thrust                   },
        { "thrustPitch",           2, prim_thrust_pitch             },
        { "jump",                  2, prim_jump                     },
        { "findTexture",           1, prim_find_texture             },
        { "polyChangeAllTextures", 2, prim_poly_change_all_textures },
        { "linkPoly",              1, prim_link_poly                },
        { "unlinkSubactor",        2, prim_unlink_subactor          },
        { "forceAnim",             2, prim_force_anim               },
        { "setAnimMatch",          2, prim_set_anim_match           },
        { "dupspawn",              1, prim_dupspawn                 },
        { "keyValueActor",         2, prim_key_value_actor          },
        { "particle",              4, prim_particle                 },
        { "particleXYZ",           6, prim_particle_xyz             },
        { "particleXYZVector",     9, prim_particle_xyz             },
        { "performDamage",         2, prim_perform_damage           },
        { "getAnimDuration",       1, prim_get_anim_duration        },
        { "keyValueTexture",       1, prim_key_value_texture        },
        { "pcBreak",               0, prim_pc_break                 },
    };
    size_t i;

    for (i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (PcodePrims_FindByName(table[i].name) == NULL)
            (void)PcodePrims_Register(table[i].name, -1, table[i].arity, table[i].fn);
    }
}
