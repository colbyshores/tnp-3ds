/*
 * entity_delta.c — mask-driven entity delta writer/reader (netcode.md §6).
 *
 * Provenance: spec-derived (GPL v2 posture), see entity_delta.h.
 */
#include "net/entity_delta.h"

#include <math.h>
#include <string.h>

#define OFF_MODEL    0x08
#define OFF_YAW      0xa4
#define OFF_PITCH    0xa8
#define OFF_ROLL     0xac
#define OFF_FLAGS    0x11c
#define OFF_RADIUS   0xdc
#define OFF_HEIGHT   0xe0
#define OFF_SCALE_Z  0xe4
#define OFF_SCALE_X  0x124
#define OFF_SCALE_Y  0x128
#define OFF_FRAME    0x130
#define OFF_COUNTER  0x14c    /* an INT in the actor: the writer converts it with fild */
#define OFF_V150     0x150
#define OFF_F178     0x178
#define OFF_SUB      0x170
#define OFF_V18C     0x18c    /* a FLOAT in the actor, rounded to a short on the wire */
#define OFF_V1B8     0x1b8

#define M_REMOVE     0x00000001u
#define M_ORIGIN     0x0000000eu
#define M_VELOCITY   0x00000010u
#define M_ROLL       0x00000020u
#define M_PITCH      0x00000040u
#define M_YAW        0x00000080u
#define M_MODEL      0x00000100u
#define M_OWN        0x00000200u
#define M_RADIUS     0x00000400u
#define M_SCALEZ     0x00000800u
#define M_SCALEXY    0x00001000u
#define M_FRAME      0x00002000u
#define M_COUNTER    0x00004000u
#define M_F5         0x00010000u
#define M_V150       0x00200000u
#define M_IGNORED    0x00008000u   /* read as a long and dropped, 0x41b8d0 */
#define M_V1B8       0x20000000u
#define M_V18C       0x40000000u
#define M_FLOAT_RAD  0x00400000u
#define M_FLOAT_SZ   0x00800000u
#define M_ANGLE16    0x80000000u
#define M_FLAG_BYTE  0x01000000u
#define M_FLAG27     0x08000000u

static float    getf(const Entity *e, int off) { return Entity_GetFloat(e, (unsigned)(off / 4)); }
static int32_t  geti(const Entity *e, int off) { return Entity_GetInt(e, (unsigned)(off / 4)); }
static void     setf(Entity *e, int off, float v) { Entity_SetFloat(e, (unsigned)(off / 4), v); }
static void     seti(Entity *e, int off, int32_t v) { Entity_SetInt(e, (unsigned)(off / 4), v); }
static int      get16(const Entity *e, int off)
{
    return (int)((uint32_t)geti(e, off) & 0xFFFFu);
}
static void     set16(Entity *e, int off, int v)
{
    uint32_t old = (uint32_t)geti(e, off);
    seti(e, off, (int32_t)((old & 0xFFFF0000u) | ((uint32_t)v & 0xFFFFu)));
}
static int      getsb(const Entity *e, int off) { return (int)((uint32_t)geti(e, off) & 0xFFu); }

/* 0x47b304: 0x43e510 without a floor in front, so the nearest even integer. */
static int16_t v18c_wire(const Entity *e)
{
    float v = getf(e, OFF_V18C);
    return v > -2147483648.0f && v < 2147483648.0f ? (int16_t)lrintf(v) : 0;
}

void NetBaseline_FromEntity(NetEntityBaseline *b, const Entity *e)
{
    if (b == NULL || e == NULL) return;
    memset(b, 0, sizeof *b);
    b->origin[0] = getf(e, 0x68);
    b->origin[1] = getf(e, 0x6c);
    b->origin[2] = getf(e, 0x70);
    b->lastOrigin[0] = b->origin[0];
    b->lastOrigin[1] = b->origin[1];
    b->lastOrigin[2] = b->origin[2];
    b->yaw = getf(e, OFF_YAW);
    b->pitch = getf(e, OFF_PITCH);
    b->roll = getf(e, OFF_ROLL);
    Entity_GetVelocity(e, b->velocity);
    b->model = (int16_t)get16(e, OFF_MODEL);
    b->flags = (uint32_t)geti(e, OFF_FLAGS);
    b->frame = (uint8_t)(geti(e, OFF_FRAME) & 7);
    b->sub = (uint8_t)(getsb(e, OFF_SUB) & 0x1F);
    b->radius = getf(e, OFF_RADIUS);
    b->height = getf(e, OFF_HEIGHT);
    b->scale[0] = getf(e, OFF_SCALE_X);
    b->scale[1] = getf(e, OFF_SCALE_Y);
    b->scale[2] = getf(e, OFF_SCALE_Z);
    b->counter = (float)(uint32_t)geti(e, OFF_COUNTER);
    b->v150 = geti(e, OFF_V150);
    for (int i = 0; i < 5; i++)
        b->f178[i] = getf(e, OFF_F178 + i * 4);
    b->v18c = v18c_wire(e);
    b->v1b8 = (int16_t)get16(e, OFF_V1B8);
}

/* Update only the fields carried by the record: the baseline tracks the last
 * values sent, not the live actor (netcode.md §6.2/§6.3), so unsent fields keep
 * their old values. */
static void baseline_apply(NetEntityBaseline *b, const Entity *e, uint32_t mask)
{
    int i;

    for (i = 0; i < 3; i++)
        if (mask & (0x2u << i)) {
            b->origin[i] = getf(e, 0x68 + 4 * i);
            b->lastOrigin[i] = b->origin[i];
        }
    if (mask & M_ROLL)  b->roll  = getf(e, OFF_ROLL);
    if (mask & M_PITCH) b->pitch = getf(e, OFF_PITCH);
    if (mask & M_YAW)   b->yaw   = getf(e, OFF_YAW);
    if (mask & M_MODEL) b->model = (int16_t)get16(e, OFF_MODEL);
    for (i = 0; i < 4; i++)
        if (mask & (M_FLAG_BYTE << i))
            b->flags = (b->flags & ~(0xFFu << (8 * i))) |
                       (((uint32_t)geti(e, OFF_FLAGS) >> (8 * i) & 0xFFu) << (8 * i));
    if (mask & M_RADIUS) { b->radius = getf(e, OFF_RADIUS); b->height = getf(e, OFF_HEIGHT); }
    if (mask & M_SCALEZ)  b->scale[2] = getf(e, OFF_SCALE_Z);
    if (mask & M_SCALEXY) { b->scale[0] = getf(e, OFF_SCALE_X); b->scale[1] = getf(e, OFF_SCALE_Y); }
    if (mask & M_FRAME) {
        b->frame = (uint8_t)(geti(e, OFF_FRAME) & 7);
        b->sub   = (uint8_t)(getsb(e, OFF_SUB) & 0x1F);
    }
    if (mask & M_COUNTER) b->counter = (float)(uint32_t)geti(e, OFF_COUNTER);
    if (mask & M_V150)    b->v150 = geti(e, OFF_V150);
    for (i = 0; i < 5; i++)
        if (mask & (M_F5 << i))
            b->f178[i] = getf(e, OFF_F178 + 4 * i);
    if (mask & M_V18C) b->v18c = v18c_wire(e);
    if (mask & M_V1B8) b->v1b8 = (int16_t)get16(e, OFF_V1B8);
}

/* The record of an empty slot, 0x416f60: every field a delta does not carry has one of
 * these values, on both sides, from the moment the level is loaded (0x416fa0). */
void NetEntityDelta_Defaults(Entity *e)
{
    memset(e->bytes, 0, sizeof e->bytes);
    setf(e, OFF_RADIUS, 2.0f);
    setf(e, OFF_HEIGHT, 2.0f);
    setf(e, OFF_SCALE_Z, 0.5f);
    setf(e, OFF_SCALE_X, 1.0f);
    setf(e, OFF_SCALE_Y, 1.0f);
    set16(e, OFF_V1B8, -1);
}

uint32_t NetEntityDelta_Write(SizeBuf *sb, int index, Entity *e,
                              NetEntityBaseline *base, int is_own,
                              float origin_eps, int use_realtime_frame,
                              float realtime)
{
    uint32_t mask = 0, flags;
    float    yaw, pitch, roll;
    int      poly, i, flagsDiffer;

    if (sb == NULL || e == NULL || base == NULL)
        return 0;

    flags = (uint32_t)geti(e, OFF_FLAGS);
    if (!(flags & ENTITY_FLAG_IN_USE)) {
        Msg_WriteLong(sb, (int32_t)M_REMOVE);
        Msg_WriteShort(sb, index);
        {   /* Only the client's mirror is reset, never the actor (0x47abb0). */
            Entity blank;
            NetEntityDelta_Defaults(&blank);
            NetBaseline_FromEntity(base, &blank);
        }
        return M_REMOVE;
    }

    flagsDiffer = flags != base->flags;
    for (i = 0; i < 4; i++)
        if ((uint8_t)(flags >> (8 * i)) != (uint8_t)(base->flags >> (8 * i)))
            mask |= M_FLAG_BYTE << i;

    for (i = 0; i < 3; i++) {
        float o = getf(e, 0x68 + 4 * i);
        if (fabsf(o - base->origin[i]) > origin_eps ||
            fabsf(o - base->lastOrigin[i]) > origin_eps)
            mask |= 0x2u << i;
    }

    yaw = getf(e, OFF_YAW); pitch = getf(e, OFF_PITCH); roll = getf(e, OFF_ROLL);
    poly = (flags & ENTITY_FLAG_POLYOBJ) != 0;
    if (roll != base->roll)   mask |= M_ROLL;
    if (pitch != base->pitch) mask |= M_PITCH;
    if (yaw != base->yaw)     mask |= M_YAW;
    if ((mask & (M_ROLL | M_PITCH | M_YAW)) && poly)
        mask |= M_ANGLE16;

    if ((int16_t)get16(e, OFF_MODEL) != base->model) mask |= M_MODEL;

    if (getf(e, OFF_RADIUS) != base->radius || getf(e, OFF_HEIGHT) != base->height) {
        mask |= M_RADIUS;
        if (getf(e, OFF_RADIUS) > 255.0f || getf(e, OFF_HEIGHT) > 255.0f)
            mask |= M_FLOAT_RAD;
    }
    if (getf(e, OFF_SCALE_Z) != base->scale[2]) {
        mask |= M_SCALEZ;
        if (!(getf(e, OFF_SCALE_Z) >= 0.0f && getf(e, OFF_SCALE_Z) <= 1.0f))
            mask |= M_FLOAT_SZ;
    }
    if (getf(e, OFF_SCALE_X) != base->scale[0] ||
        getf(e, OFF_SCALE_Y) != base->scale[1])
        mask |= M_SCALEXY;

    {
        int frame = use_realtime_frame ? (int)lrintf(realtime) : geti(e, OFF_FRAME);
        int sub = getsb(e, OFF_SUB);
        if ((uint8_t)(frame & 7) != base->frame ||
            (uint8_t)(sub & 0x1F) != base->sub)
            mask |= M_FRAME;
    }
    if ((float)(uint32_t)geti(e, OFF_COUNTER) != base->counter) mask |= M_COUNTER;
    if (geti(e, OFF_V150) != base->v150)       mask |= M_V150;
    for (i = 0; i < 5; i++)
        if (getf(e, OFF_F178 + 4 * i) != base->f178[i])
            mask |= M_F5 << i;
    if (getf(e, OFF_V18C) != (float)base->v18c) mask |= M_V18C;
    if ((int16_t)get16(e, OFF_V1B8) != base->v1b8) mask |= M_V1B8;

    if (mask != 0 && is_own)
        mask |= M_OWN;

    Msg_WriteLong(sb, (int32_t)mask);
    Msg_WriteShort(sb, index);

    for (i = 0; i < 4; i++)
        if (mask & (M_FLAG_BYTE << i))
            Msg_WriteByte(sb, (int)(flags >> (8 * i)) & 0xFF);

    for (i = 0; i < 3; i++)
        if (mask & (0x2u << i))
            Msg_WriteFloat(sb, getf(e, 0x68 + 4 * i));

    if (mask & M_ROLL)  { if (mask & M_ANGLE16) Msg_WriteAngle16(sb, roll);  else Msg_WriteAngle(sb, roll); }
    if (mask & M_PITCH) { if (mask & M_ANGLE16) Msg_WriteAngle16(sb, pitch); else Msg_WriteAngle(sb, pitch); }
    if (mask & M_YAW)   { if (mask & M_ANGLE16) Msg_WriteAngle16(sb, yaw);   else Msg_WriteAngle(sb, yaw); }

    if (mask & M_MODEL) Msg_WriteShort(sb, get16(e, OFF_MODEL));

    if (mask & M_RADIUS) {
        float r = getf(e, OFF_RADIUS), h = getf(e, OFF_HEIGHT);
        if (mask & M_FLOAT_RAD) { Msg_WriteFloat(sb, r); Msg_WriteFloat(sb, h); }
        else { Msg_WriteI8(sb, r); Msg_WriteI8(sb, h); }
    }
    if (mask & M_SCALEZ) {
        float z = getf(e, OFF_SCALE_Z);
        if (mask & M_FLOAT_SZ) Msg_WriteFloat(sb, z);
        else Msg_WriteFrac8(sb, z);
    }
    if (mask & M_SCALEXY) {
        Msg_WriteF16(sb, getf(e, OFF_SCALE_X));
        Msg_WriteF16(sb, getf(e, OFF_SCALE_Y));
    }
    if (mask & M_FRAME) {
        int frame = use_realtime_frame ? (int)lrintf(realtime) : geti(e, OFF_FRAME);
        int sub = getsb(e, OFF_SUB);
        Msg_WriteByte(sb, ((sub & 0x1F) << 3) | (frame & 7));
    }
    if (mask & M_COUNTER) Msg_WriteRatio8(sb, (float)(uint32_t)geti(e, OFF_COUNTER), 16.0f);
    if (mask & M_V150)    Msg_WriteLong(sb, geti(e, OFF_V150));
    for (i = 0; i < 5; i++)
        if (mask & (M_F5 << i))
            Msg_WriteFloat(sb, getf(e, OFF_F178 + 4 * i));
    if (mask & M_V18C) Msg_WriteShort(sb, v18c_wire(e));
    if (mask & M_V1B8) Msg_WriteShort(sb, get16(e, OFF_V1B8));

    baseline_apply(base, e, mask);
    /* 0x47acd4: whenever the flag word went out in part or whole, not only its last byte. */
    if (flagsDiffer && (flags & M_FLAG27)) {
        seti(e, OFF_FLAGS, (int32_t)((uint32_t)geti(e, OFF_FLAGS) & ~M_FLAG27));
        base->flags &= ~M_FLAG27;
    }
    return mask;
}

int NetEntityDelta_Read(SizeBuf *sb, int *outIndex, Entity *e,
                        NetEntityBaseline *base)
{
    uint32_t mask;
    int      index, i;
    Entity   tmp;
    NetEntityBaseline btmp;
    Entity  *oe = e;
    NetEntityBaseline *ob = base;

    if (sb == NULL || e == NULL || base == NULL)
        return 0;
    mask  = (uint32_t)Msg_ReadLong(sb);
    index = Msg_ReadShort(sb);
    if (sb->underread)
        return 0;
    if (outIndex != NULL) *outIndex = index;
    tmp  = *e;
    btmp = *base;
    e    = &tmp;                         /* roll back on a truncated record */
    base = &btmp;
    if (mask & M_REMOVE) {
        NetEntityDelta_Defaults(&tmp);
        NetBaseline_FromEntity(&btmp, &tmp);
        *oe = tmp;
        *ob = btmp;
        return 1;
    }

    for (i = 0; i < 4; i++)
        if (mask & (M_FLAG_BYTE << i)) {
            int b = Msg_ReadByte(sb);
            uint32_t f = (uint32_t)geti(e, OFF_FLAGS);
            f = (f & ~(0xFFu << (8 * i))) | ((uint32_t)b << (8 * i));
            seti(e, OFF_FLAGS, (int32_t)f);
        }
    for (i = 0; i < 3; i++)
        if (mask & (0x2u << i))
            setf(e, 0x68 + 4 * i, Msg_ReadFloat(sb));

    if (mask & M_VELOCITY) {              /* reader-only legacy field */
        for (i = 0; i < 3; i++)
            base->velocity[i] = (float)Msg_ReadShort(sb);
    }

    if (mask & M_ROLL)  setf(e, OFF_ROLL,  (mask & M_ANGLE16) ? Msg_ReadAngle16(sb) : Msg_ReadAngle(sb));
    if (mask & M_PITCH) setf(e, OFF_PITCH, (mask & M_ANGLE16) ? Msg_ReadAngle16(sb) : Msg_ReadAngle(sb));
    if (mask & M_YAW)   setf(e, OFF_YAW,   (mask & M_ANGLE16) ? Msg_ReadAngle16(sb) : Msg_ReadAngle(sb));

    if (mask & M_MODEL) seti(e, OFF_MODEL, Msg_ReadShort(sb));   /* the whole word */
    if (mask & M_RADIUS) {
        if (mask & M_FLOAT_RAD) {
            setf(e, OFF_RADIUS, Msg_ReadFloat(sb));
            setf(e, OFF_HEIGHT, Msg_ReadFloat(sb));
        } else {
            setf(e, OFF_RADIUS, Msg_ReadI8(sb));
            setf(e, OFF_HEIGHT, Msg_ReadI8(sb));
        }
    }
    if (mask & M_SCALEZ)
        setf(e, OFF_SCALE_Z, (mask & M_FLOAT_SZ) ? Msg_ReadFloat(sb) : Msg_ReadFrac8(sb));
    if (mask & M_SCALEXY) {
        setf(e, OFF_SCALE_X, Msg_ReadF16(sb));
        setf(e, OFF_SCALE_Y, Msg_ReadF16(sb));
    }
    if (mask & M_FRAME) {
        int v = Msg_ReadByte(sb);
        seti(e, OFF_FRAME, v & 7);
        seti(e, OFF_SUB, (geti(e, OFF_SUB) & ~0xFF) | ((v >> 3) & 0x1F));
    }
    if (mask & M_COUNTER) seti(e, OFF_COUNTER, (int32_t)Msg_ReadRatio8(sb, 16.0f));
    if (mask & M_V150)    seti(e, OFF_V150, Msg_ReadLong(sb));
    for (i = 0; i < 5; i++)
        if (mask & (M_F5 << i))
            setf(e, OFF_F178 + 4 * i, Msg_ReadFloat(sb));
    if (mask & M_V18C) setf(e, OFF_V18C, (float)Msg_ReadShort(sb));
    if (mask & M_IGNORED) (void)Msg_ReadLong(sb);
    if (mask & M_V1B8) set16(e, OFF_V1B8, Msg_ReadShort(sb));
    if (sb->underread)
        return 0;
    baseline_apply(base, e, mask);
    if ((mask & M_FLAG27) && (base->flags & M_FLAG27))
        base->flags &= ~M_FLAG27;
    *ob = btmp;
    *oe = tmp;
    return 1;
}
