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
 *  - mask 0x8000 (reader consumes a long and discards it) has no writer in the
 *    image and its position in the reader branch chain is not pinned; a record
 *    carrying it is rejected rather than misparsed.
 *  - The reader's yaw-discard branch (mask 0x80 under two cl_* cvars) is not
 *    applied; yaw is always written to +0xa4.
 *  - The ownership marker 0x200 uses the caller's isOwn flag; the retail
 *    +0x24 owner-index resolution is not modelled.
 *  - The remove/default path zeroes the record and applies +0xe4=0.5,
 *    +0x124=+0x128=1, +0x1b8=-1; the ambiguous "scale 2,2" default is not
 *    applied.
 *  - frame source: the caller selects actor +0x130 vs wall-clock (the
 *    DAT_006c18cc cvar check lives outside this codec).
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
 * read, -1 on an unsupported mask (0x8000). */
int NetEntityDelta_Read(SizeBuf *sb, int *outIndex, Entity *e,
                        NetEntityBaseline *base);

#endif /* TNP_ENTITY_DELTA_H */
