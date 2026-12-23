/*
 * net_peer.h — two-endpoint in-process peer harness over the loopback transport.
 *
 * This is a TEST SEAM, not a game subsystem: it wires two NetLive endpoints (each
 * with its own NetReliable sender/resend) to each other through the existing
 * NetLoopback driver so a sender/receiver exchange real class-1 frames, class-2
 * acks, resends, and duplicate suppression end to end. No OS sockets, no
 * DirectPlay — the peer is in-process and every wire decision is disclosed.
 *
 * WIRING (all port decisions, none pinned by netcode.md §5):
 *  - Two NetLoopback queues, one per direction: A writes to `ab` and reads from
 *    `ba`; B writes to `ba` and reads from `ab`. Each endpoint sees a composite
 *    NetTransport ("view") whose send() targets its outbound queue and whose
 *    receive() pops its inbound queue. The loopback's own framing/queue is used
 *    verbatim; only the from/to reporting and can_send() are overridden.
 *  - The loopback hard-codes receive() from/to to 0, which would defeat the
 *    per-(from,to) receive state. The view instead reports the fixed topology:
 *    every frame A receives is attributed to B (from=B, to=A) and vice versa.
 *  - The view's can_send() returns 0 so NetReliable takes the APPLICATION-reliable
 *    path (class-1 framing + resend queue) instead of the driver-reliable
 *    shortcut, which is what exercises the app-reliable layer end to end.
 *  - Acks are the class-2 {2, ack_seq} port frame (net_recv.h). NetPeer_Deliver
 *    pumps each endpoint, flushes its pending acks, and feeds a received ack to
 *    Net_Ack so the sender retires its resend entries.
 *
 * No allocation: every buffer (loopbacks, NetLive, NetReliable queue) is fixed
 * storage inside the caller-owned NetPeerHarness. The caller supplies the
 * EntityPool / baselines that NetLive needs, exactly as NetLive_Init does.
 *
 * Provenance: original (test harness).
 */
#ifndef TNP_NET_PEER_H
#define TNP_NET_PEER_H

#include "net/entity_delta.h"
#include "net/net_live.h"
#include "net/reliable.h"
#include "net/transport.h"
#include "entity/entity.h"

#define NET_PEER_QUEUE 16

typedef struct NetPeer {
    int          id;            /* this endpoint's player id            */
    int          peer_id;       /* the other endpoint's player id       */
    NetLive      live;          /* receive / dispatch / ack state       */
    NetReliable  rel;           /* send + resend                        */
    NetPending   queue[NET_PEER_QUEUE];
    NetTransport view;          /* composite transport bound to this    */
    NetLoopback *tx;            /* queue this endpoint writes to        */
    NetLoopback *rx;            /* queue this endpoint reads from       */
    int          acks_seen;     /* live.acks already applied to rel     */
} NetPeer;

typedef struct NetPeerHarness {
    NetLoopback ab;             /* A -> B                               */
    NetLoopback ba;             /* B -> A                               */
    NetPeer     a;              /* id 1                                 */
    NetPeer     b;              /* id 0                                 */
} NetPeerHarness;

/* Wire both endpoints. pool/baselines are caller-owned and passed to NetLive.
 * Returns 1, or 0 on bad args. */
int  NetPeer_Init(NetPeerHarness *h, EntityPool *pool, NetEntityBaseline *bases);

/* Reset both endpoints' live/reliable state and drain both queues. */
void NetPeer_Reset(NetPeerHarness *h);

/* Send a reliable message BODY (type byte first, no class byte) from endpoint
 * `which` (0=A, 1=B) via its NetReliable. Returns Net_SendMsg's result. */
int  NetPeer_Send(NetPeerHarness *h, int which, SizeBuf *body, uint64_t now_ms);

/* Resend tick for both endpoints at now_ms. Returns total retransmissions. */
int  NetPeer_Tick(NetPeerHarness *h, uint64_t now_ms);

/* One bidirectional delivery round: pump each endpoint, flush its pending acks,
 * and apply any received ack to the sender's resend queue. */
void NetPeer_Deliver(NetPeerHarness *h);

/* Inject a raw class-1 frame {1, seq, short len, body} directly into the queue
 * that endpoint `which` reads, bypassing NetReliable. For adversarial sequence
 * tests (duplicate / gap / stale / window). Returns the framed byte count. */
int  NetPeer_Inject(NetPeerHarness *h, int which, uint32_t seq,
                    const uint8_t *body, int len);

#endif /* TNP_NET_PEER_H */
