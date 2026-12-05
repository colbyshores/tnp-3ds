/*
 * dispatch.c — the server->client dispatch subset (netcode.md §7.1).
 */
#include "net/dispatch.h"

#include <string.h>

void NetDispatch_Init(NetDispatch *d, EntityPool *pool,
                      NetEntityBaseline *baselines)
{
    if (d == NULL)
        return;
    memset(d, 0, sizeof *d);
    d->pool = pool;
    d->baselines = baselines;
    d->lastEntityCount = 0;
    NetStat_Init(&d->stat);
}

static int known_unimplemented(int type)
{
    switch (type) {
    case 0x01: case 0x02: case 0x21: case 0x22: case 0x23: case 0x24:
    case 0x25: case 0x26: case 0x28: case 0x29: case 0x2a: case 0x2b:
    case 0x2c: case 0x2e: case 0x2f: case 0x30: case 0x31: case 0x32:
    case 0x33: case 0x34: case 0x35: case 0x36:
        return 1;
    default:
        return 0;
    }
}

static int handle_stat(NetDispatch *d, SizeBuf *sb)
{
    int rc = NetStat_Read(sb, &d->stat);
    return rc == 1 ? NET_DISPATCH_OK : (rc < 0 ? NET_DISPATCH_MALFORMED
                                               : NET_DISPATCH_SHORTREAD);
}

static int handle_entity(NetDispatch *d, SizeBuf *sb)
{
    int i, count;

    if (d->pool == NULL || d->baselines == NULL)
        return NET_DISPATCH_MALFORMED;
    (void)Msg_ReadByte(sb);              /* (seq << 2) | flags */
    count = Msg_ReadShort(sb);
    (void)Msg_ReadFrac8(sb);             /* interpolation fraction */
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (count < 0 || count > ENTITY_MAX_SLOTS)
        return NET_DISPATCH_MALFORMED;
    d->lastEntityCount = count;
    for (i = 0; i < count; i++) {
        const uint8_t *p = sb->base + sb->readPos;
        int idx, rc;

        if (sb->readPos + 6 > sb->len)
            return NET_DISPATCH_SHORTREAD;
        /* Peek the record index (mask u32, index s16) before applying so the
         * delta lands on the real entity, not a scratch copy. */
        idx = (int)(int16_t)((uint16_t)p[4] | ((uint16_t)p[5] << 8));
        if (idx < 0 || idx >= ENTITY_MAX_SLOTS)
            return NET_DISPATCH_MALFORMED;
        rc = NetEntityDelta_Read(sb, &idx, &d->pool->slots[idx],
                                 &d->baselines[idx]);
        if (rc != 1)
            return rc < 0 ? NET_DISPATCH_MALFORMED : NET_DISPATCH_SHORTREAD;
    }
    return NET_DISPATCH_OK;
}

int NetDispatch_ServerToClient(NetDispatch *d, SizeBuf *sb)
{
    int type, rc;

    if (d == NULL || sb == NULL)
        return NET_DISPATCH_MALFORMED;
    if (sb->len <= 0 || sb->readPos >= sb->len)
        return NET_DISPATCH_SHORTREAD;
    type = Msg_ReadByte(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;

    switch (type) {
    case 0x27: rc = handle_stat(d, sb); break;
    case 0x2d: rc = handle_entity(d, sb); break;
    case 0x43:                          /* empty arm (client never receives) */
        return sb->readPos == sb->len ? NET_DISPATCH_OK
                                      : NET_DISPATCH_MALFORMED;
    case 0x42:                          /* client-only JOINREQ */
        return NET_DISPATCH_UNIMPLEMENTED;
    default:
        return known_unimplemented(type) ? NET_DISPATCH_UNIMPLEMENTED
                                         : NET_DISPATCH_MALFORMED;
    }
    if (rc != NET_DISPATCH_OK)
        return rc;
    if (sb->readPos != sb->len)
        return NET_DISPATCH_MALFORMED;
    return NET_DISPATCH_OK;
}
