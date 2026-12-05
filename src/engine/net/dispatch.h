/*
 * dispatch.h — server->client message dispatcher (netcode.md §7.1).
 *
 * The transport layer strips the class byte (0 ordinary / 1 app-reliable
 * framing) before the game dispatcher runs (§5); this dispatcher therefore
 * expects the message type byte first.
 *
 * IMPLEMENTED (pinned): 0x27 STATINFO -> NetStat_Read; 0x2d ENTITY -> the
 * per-entity delta reader. Recognized types whose handlers are not ported are
 * reported as NET_DISPATCH_UNIMPLEMENTED and the caller must not assume they
 * were consumed. Unknown types are malformed. A handled message must consume
 * the whole buffer (the retail leftover-bytes error arm).
 */
#ifndef TNP_DISPATCH_H
#define TNP_DISPATCH_H

#include "entity/entity.h"
#include "net/entity_delta.h"
#include "net/sizebuf.h"
#include "net/stat.h"

#define NET_DISPATCH_SHORTREAD      0
#define NET_DISPATCH_OK             1
#define NET_DISPATCH_UNIMPLEMENTED  2
#define NET_DISPATCH_MALFORMED     (-1)

typedef struct NetDispatch {
    EntityPool        *pool;
    NetEntityBaseline *baselines;   /* 512 entries, caller-owned */
    NetStatState       stat;
    int                lastEntityCount;
} NetDispatch;

void NetDispatch_Init(NetDispatch *d, EntityPool *pool,
                      NetEntityBaseline *baselines);

int NetDispatch_ServerToClient(NetDispatch *d, SizeBuf *sb);

#endif /* TNP_DISPATCH_H */
