/*
 * entity_delta.h — entity delta record (netcode.md §6).
 *
 * One record is [u32 mask][s16 index][payload]. The payload order follows the
 * writer table in §6.3: flag bytes, origins, roll/pitch/yaw, model, radius/
 * height, +0xe4, scale x/y, frame, +0x14c, +0x150, five floats, +0x18c, +0x1b8.
 * Baselines are the per-client mirror; the port keeps them as a named struct
 * (the retail 176-byte float[31] layout is internal and not wire-visible).
 *
 * DEFERRED / DISCLOSED:
 *  - mask 0x8000: the reader consumes a long between +0x18c and +0x1b8 and drops it
 *    (0x41b8d0); the image has no writer for it.
 *  - The reader's yaw-discard branch (mask 0x80 under two cl_* cvars) is not
 *    applied; yaw is always written to +0xa4.
 *  - The ownership marker 0x200 uses the caller's isOwn flag; the retail
 *    +0x24 owner-index resolution is not modelled.
 *  - The remove/default record is NetEntityDelta_Defaults. The retail writer resets
 *    only the client's mirror; the server's actor is left alone.
 *  - Units: +0x14c is an int in steps of 16 on the wire, +0x18c a float truncated to a
 *    short, +0x08 a short read back into the whole word.
 *  - frame source: the caller selects actor +0x130 vs wall-clock (the
 *    DAT_006c18cc cvar check lives outside this codec).
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_ENTITY_DELTA_H
#define TNP_ENTITY_DELTA_H

#include <stdint.h>

#include "entity/entity.h"
#include "net/sizebuf.h"

typedef struct NetEntityBaseline {
    float    origin[3];        /* last-sent mirror */
    float    lastOrigin[3];    /* baseline[0x1c..0x1e]: epsilon reference */
    float    yaw, pitch, roll;
    float    velocity[3];
    int16_t  model;
    uint32_t flags;
    uint8_t  frame;
    uint8_t  sub;
    float    radius, height;
    float    scale[3];        /* x=+0x124, y=+0x128, z=+0xe4 */
    float    counter;         /* +0x14c */
    int32_t  v150;
    float    f178[5];         /* +0x178..+0x188 */
    int16_t  v18c;
    int16_t  v1b8;
} NetEntityBaseline;

/* An empty slot (0x416f60): zero, except radius and height 2, +0xe4 0.5, both scales 1
 * and +0x1b8 -1. A client starts every slot from it, so a stream that never mentions a
 * field means this value. */
void NetEntityDelta_Defaults(Entity *e);

/* Fill a baseline from an entity (the initial mirror). */
void NetBaseline_FromEntity(NetEntityBaseline *b, const Entity *e);

/* Write mask + index + payload. `origin_eps` is the position threshold,
 * `use_realtime_frame` selects (int)realtime over actor +0x130, and `is_own`
 * sets the 0x200 ownership marker. Returns the mask (0 if unchanged). */
uint32_t NetEntityDelta_Write(SizeBuf *sb, int index, Entity *e,
                              NetEntityBaseline *base, int is_own,
                              float origin_eps, int use_realtime_frame,
                              float realtime);

/* Read one record and apply it to `e`. Returns 1 on success, 0 on a short
 * read. */
int NetEntityDelta_Read(SizeBuf *sb, int *outIndex, Entity *e,
                        NetEntityBaseline *base);

#endif /* TNP_ENTITY_DELTA_H */
