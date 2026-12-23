/*
 * reliable.h — application-level reliable send and retransmit (netcode.md §5).
 *
 * Retail NET_SendMsg @ 0x449190 sends unreliable traffic directly, uses the
 * driver's reliable send when it advertises the capability, and otherwise
 * frames the payload as {class=1, long seq, short len, bytes} with an
 * application-level resend entry keyed by a 33x33 per-(from,to) sequence
 * matrix. FUN_004493d0 is the network tick: it resends due entries, caps them
 * at 25 retries, and on exhaustion drops the peer and purges its queue.
 *
 * PORT DECISIONS / NOT PINNED:
 *  - The resend queue is caller-owned (no allocation) with a fixed capacity; a
 *    full queue rejects the send instead of growing.
 *  - The expiry tree order is not reproduced; due entries are retransmitted in
 *    slot order (retail's tree order is not pinned and does not change which
 *    entries are due).
 *  - The receive/ack side (dedupe by seq, clear the entry) is not in §5 and is
 *    not implemented in NET_SendMsg/Net_Tick themselves; entries age to the
 *    25-retry cap unless a receive layer calls Net_Ack. The receive-side dedupe
 *    and the class-2 ack live in net/net_recv.h + net/net_live.c, and the sender
 *    retires entries via Net_Ack below. That ack/clear walk is a disclosed port
 *    decision, not a recovered §5 behaviour.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_RELIABLE_H
#define TNP_RELIABLE_H

#include <stdint.h>

#include "net/sizebuf.h"
#include "net/transport.h"

#define NET_MAX_PLAYERS   33
#define NET_MAX_RETRIES   25
#define NET_RELIABLE_MAX  1024   /* transport payload bound */

typedef struct NetPending {
    int      used;
    int      from;
    int      to;
    uint32_t seq;
    int      len;
    uint8_t  data[NET_RELIABLE_MAX];
    uint64_t due_ms;
    int      retries;
} NetPending;

typedef struct NetReliable {
    NetTransport *transport;
    uint32_t      seq[NET_MAX_PLAYERS][NET_MAX_PLAYERS];
    uint64_t      timeout_ms;
    NetPending   *queue;
    int           queue_cap;
    uint8_t       dropped[NET_MAX_PLAYERS];
} NetReliable;

/* Caller supplies the pending-slot array. Returns 1, or 0 on bad args. */
int  NetReliable_Init(NetReliable *r, NetTransport *transport,
                      NetPending *queue, int queue_cap);

/* Returns 1 when the message was sent/queued/suppressed, 0 when rejected
 * (too long, full queue, bad player, transport failure). */
int  Net_SendMsg(NetReliable *r, int from, int to, SizeBuf *sb, int reliable,
                 uint64_t now_ms);

/* Network tick: retransmit due entries, drop a peer after 25 retries and purge
 * its queue. Returns the number of retransmissions performed. */
int  Net_Tick(NetReliable *r, uint64_t now_ms);

/*
 * Acknowledge receipt: free every pending entry sent from `from` to `to` whose
 * sequence is <= `ack_seq` (wrap-safe). This is the sender-side half of the
 * receive acknowledgement (see net_recv.h / NetLive_FlushAcks): the receiver
 * emits a class-2 {2, ack_seq} frame and the sender calls this to retire the
 * matching resend entries instead of letting them age to the 25-retry cap.
 * Returns the number of entries freed. PORT DECISION: the retail ack/clear walk
 * is not pinned in §5; this is the smallest clear that matches the class-2 form.
 */
int  Net_Ack(NetReliable *r, int from, int to, uint32_t ack_seq);

int  Net_PlayerDropped(const NetReliable *r, int player);

#endif /* TNP_RELIABLE_H */
