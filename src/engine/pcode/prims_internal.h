/*
 * prims_internal.h — argument/entity helpers shared by the prim FAMILY files
 * (prims_query.c, prims_player.c, prims_motion.c). Not a public interface.
 *
 * Provenance: spec-derived (retail argument convention, scripting.md §6; every
 * PC_Prim_* body opens with the same `tag == 2 ? ftol(arg) : raw dword` ladder).
 *
 * Entity access goes through the VM's borrowed pool by byte offset, exactly as
 * prims.c does, so the family files need no entity-layer dependency.
 */
#ifndef TNP_PCODE_PRIMS_INTERNAL_H
#define TNP_PCODE_PRIMS_INTERNAL_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "prims.h"
#include "vm.h"

#define PRIMI_ENT_SIZE 444u          /* PINNED sizeof(Entity), 0x1bc */
#define PRIMI_O_FLAGS  0x11cu        /* bit 31 = slot live */
#define PRIMI_LIVE     0x80000000u

/* The square root the script functions have in retail (0x46d100, prims.c). */
float Pcode_TableSqrt(float x);

/* Integer/entity/string-index argument: a float goes through retail's
 * FUN_0043e510 (bare `fistp qword` => ROUND TO NEAREST, not truncation; beyond the int
 * range its low dword, NaN 0), any other tag is the raw dword. Either way it can be any
 * int: check it before it reaches memory. */
static inline int primi_int(const PcodeValue *a)
{
    if (a->tag == (uint8_t)PCV_FLOAT)
        return Pcode_FloatToInt(a->v.f);
    return a->v.i;
}

/* Actor/class NAME argument as its string-table index (prims.c). Use this, not
 * primi_int, wherever a script may pass a literal: that arrives as text. */
int primi_name_id(const PcodeVm *vm, const PcodeValue *a);

/* String argument as text, NULL for a non-string (prims.c). */
const char *primi_text(const PcodeVm *vm, const PcodeValue *a);

/* Float argument: a non-float tag is CONVERTED (retail `fild`, checked in the machine
 * code of thrust 0x452460, jump 0x451cf0 and spawnXYZ 0x44e410; the decompiler prints
 * both branches alike). */
static inline float primi_float(const PcodeValue *a)
{
    return (a->tag == (uint8_t)PCV_FLOAT) ? a->v.f : (float)a->v.i;
}

/* Entity record by index, or NULL when out of the bound pool. Does NOT test the
 * live bit (retail's Actor_FromIndex does not either). */
static inline uint8_t *primi_ent(PcodeVm *vm, int index)
{
    if (vm == NULL || vm->entityPoolBase == NULL || index < 0 ||
        index >= vm->selfPoolCount)
        return NULL;
    return (uint8_t *)vm->entityPoolBase + (size_t)index * PRIMI_ENT_SIZE;
}

static inline int primi_live(const uint8_t *e)
{
    uint32_t f;
    memcpy(&f, e + PRIMI_O_FLAGS, sizeof f);
    return (f & PRIMI_LIVE) != 0u;
}

static inline float primi_getf(const uint8_t *e, unsigned off)
{ float f; memcpy(&f, e + off, sizeof f); return f; }
static inline int32_t primi_geti(const uint8_t *e, unsigned off)
{ int32_t v; memcpy(&v, e + off, sizeof v); return v; }
static inline void primi_setf(uint8_t *e, unsigned off, float f)
{ memcpy(e + off, &f, sizeof f); }
static inline void primi_seti(uint8_t *e, unsigned off, int32_t v)
{ memcpy(e + off, &v, sizeof v); }

static inline void primi_ret_void(PcodeValue *r)  { r->tag = (uint8_t)PCV_VOID; r->v.i = 0; }
static inline void primi_ret_int(PcodeValue *r, int v)   { r->tag = (uint8_t)PCV_INT;   r->v.i = v; }
static inline void primi_ret_float(PcodeValue *r, float v){ r->tag = (uint8_t)PCV_FLOAT; r->v.f = v; }
static inline void primi_ret_ent(PcodeValue *r, int v)   { r->tag = (uint8_t)PCV_ENTITY; r->v.i = v; }

static inline int primi_push(PcodeVm *vm, uint8_t tag, int v)
{
    PcodeValue x;
    x.tag = tag;
    x.v.i = v;
    return PcodeVm_Push(vm, x);
}

/* Family registration, called by PcodePrims_Init after the core table. */
void PcodePrimsQuery_Init(void);
void PcodePrimsPlayer_Init(void);
void PcodePrimsMotion_Init(void);

#endif /* TNP_PCODE_PRIMS_INTERNAL_H */
