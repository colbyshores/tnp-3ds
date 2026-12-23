/*
 * clactors.c — the CLACTORS render-object array (DAT_005253cc, stride 0xb0,
 * 512 slots). See clactors.h for the pinned offsets, the +0x20 disclosure, and
 * the unpinned index-mapping note.
 *
 * Pure computation over caller-owned memory: byte-wise little-endian access only,
 * no PAL, no zone, no resource, no libc beyond <string.h> (memset).
 *
 * Provenance: spec-derived (GPL v2 posture), see clactors.h.
 */
#include "clactors.h"

#include <string.h>

/* Little-endian dword read/write (the retail array lives in x86 memory). */
static uint32_t cl_rd32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void cl_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

/* Float <-> IEEE-754 bits via memcpy (no strict-aliasing / no host-endian
 * dependency: the bytes still go through the little-endian cl_rd32/cl_wr32). */
static uint32_t cl_float_bits(float f)
{
    uint32_t bits;
    memcpy(&bits, &f, sizeof bits);
    return bits;
}

static float cl_bits_float(uint32_t bits)
{
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

static int cl_slot_ok(const ClactorsArray *a, int slot)
{
    return a != NULL && slot >= 0 && slot < CLACTORS_MAX_SLOTS;
}

const char *Clactors_StatusText(clactors_result r)
{
    switch (r) {
    case CLACTORS_OK:      return "ok";
    case CLACTORS_ERR_ARG: return "bad argument (NULL array or slot out of range)";
    default:               return "unknown clactors_result";
    }
}

void Clactors_Init(ClactorsArray *a)
{
    if (a == NULL)
        return;
    memset(a, 0, sizeof *a);
}

void Clactors_Reset(ClactorsArray *a)
{
    Clactors_Init(a);
}

ClactorsRecord *Clactors_At(ClactorsArray *a, int slot)
{
    if (!cl_slot_ok(a, slot))
        return NULL;
    return &a->slots[slot];
}

const ClactorsRecord *Clactors_ConstAt(const ClactorsArray *a, int slot)
{
    if (!cl_slot_ok(a, slot))
        return NULL;
    return &a->slots[slot];
}

int Clactors_Link(ClactorsArray *a, int slot, int entityIndex)
{
    uint8_t *rec;
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    rec = a->slots[slot].bytes;
    cl_wr32(rec + CLACTORS_O_ENTITY_INDEX, (uint32_t)(int32_t)entityIndex);
    cl_wr32(rec + CLACTORS_O_RENDER_FLAGS,
            cl_rd32(rec + CLACTORS_O_RENDER_FLAGS) | CLACTORS_FLAG_PRESENT);
    return CLACTORS_OK;
}

int Clactors_Unlink(ClactorsArray *a, int slot)
{
    uint8_t *rec;
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    rec = a->slots[slot].bytes;
    cl_wr32(rec + CLACTORS_O_RENDER_FLAGS,
            cl_rd32(rec + CLACTORS_O_RENDER_FLAGS) & ~CLACTORS_FLAG_PRESENT);
    return CLACTORS_OK;
}

int Clactors_GetEntity(const ClactorsArray *a, int slot)
{
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    return (int)(int32_t)cl_rd32(a->slots[slot].bytes + CLACTORS_O_ENTITY_INDEX);
}

int Clactors_IsLinked(const ClactorsArray *a, int slot)
{
    if (!cl_slot_ok(a, slot))
        return 0;
    return (cl_rd32(a->slots[slot].bytes + CLACTORS_O_RENDER_FLAGS)
            & CLACTORS_FLAG_PRESENT) != 0;
}

int Clactors_SetModelHandle(ClactorsArray *a, int slot, int32_t handle)
{
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    cl_wr32(a->slots[slot].bytes + CLACTORS_O_MODEL_HANDLE, (uint32_t)handle);
    return CLACTORS_OK;
}

int32_t Clactors_GetModelHandle(const ClactorsArray *a, int slot)
{
    if (!cl_slot_ok(a, slot))
        return 0;
    return (int32_t)cl_rd32(a->slots[slot].bytes + CLACTORS_O_MODEL_HANDLE);
}

int Clactors_SetFlags(ClactorsArray *a, int slot, uint32_t flags)
{
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    cl_wr32(a->slots[slot].bytes + CLACTORS_O_RENDER_FLAGS, flags);
    return CLACTORS_OK;
}

uint32_t Clactors_GetFlags(const ClactorsArray *a, int slot)
{
    if (!cl_slot_ok(a, slot))
        return 0;
    return cl_rd32(a->slots[slot].bytes + CLACTORS_O_RENDER_FLAGS);
}

int Clactors_OrFlags(ClactorsArray *a, int slot, uint32_t mask)
{
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    cl_wr32(a->slots[slot].bytes + CLACTORS_O_RENDER_FLAGS,
            cl_rd32(a->slots[slot].bytes + CLACTORS_O_RENDER_FLAGS) | mask);
    return CLACTORS_OK;
}

int Clactors_AndFlags(ClactorsArray *a, int slot, uint32_t mask)
{
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    cl_wr32(a->slots[slot].bytes + CLACTORS_O_RENDER_FLAGS,
            cl_rd32(a->slots[slot].bytes + CLACTORS_O_RENDER_FLAGS) & mask);
    return CLACTORS_OK;
}

int Clactors_HasFlag(const ClactorsArray *a, int slot, uint32_t mask)
{
    if (!cl_slot_ok(a, slot))
        return 0;
    return (cl_rd32(a->slots[slot].bytes + CLACTORS_O_RENDER_FLAGS) & mask) == mask;
}

int Clactors_SetAnglePitch(ClactorsArray *a, int slot, float pitchRad)
{
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    cl_wr32(a->slots[slot].bytes + CLACTORS_O_PITCH, cl_float_bits(pitchRad));
    return CLACTORS_OK;
}

float Clactors_GetAnglePitch(const ClactorsArray *a, int slot)
{
    if (!cl_slot_ok(a, slot))
        return 0.0f;
    return cl_bits_float(cl_rd32(a->slots[slot].bytes + CLACTORS_O_PITCH));
}

int Clactors_SetAngleYaw(ClactorsArray *a, int slot, float yawRad)
{
    if (!cl_slot_ok(a, slot))
        return CLACTORS_ERR_ARG;
    cl_wr32(a->slots[slot].bytes + CLACTORS_O_YAW, cl_float_bits(yawRad));
    return CLACTORS_OK;
}

float Clactors_GetAngleYaw(const ClactorsArray *a, int slot)
{
    if (!cl_slot_ok(a, slot))
        return 0.0f;
    return cl_bits_float(cl_rd32(a->slots[slot].bytes + CLACTORS_O_YAW));
}

int Clactors_FindCameraSlot(const ClactorsArray *a)
{
    int i;
    const uint32_t want = CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_CAMERA;
    if (a == NULL)
        return -1;
    for (i = 0; i < CLACTORS_MAX_SLOTS; i++) {
        if ((cl_rd32(a->slots[i].bytes + CLACTORS_O_RENDER_FLAGS) & want) == want)
            return i;
    }
    return -1;
}
