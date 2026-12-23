/*
 * net_live.h — live transport plumbing over the NetTransport seam (netcode.md
 * §4/§5/§7).
 *
 * NetLive is the caller-owned object that connects a NetTransport to a
 * NetDispatch: it drains the transport, strips and validates the message class
 * byte, unwraps the application-reliable frame, and hands the message body to
 * NetDispatch_ServerToClient (which expects the type byte first — the transport
 * owns the class byte, §5).
 *
 * Message framing on the wire (the class byte is owned by this layer, §5):
 *   class 0 (ordinary):     {0, type, payload...}
 *   class 1 (app-reliable): {1, long seq, short len, payload...}
 *   class 2 (ack, PORT):    {2, long ack_seq}
 * The class-1 header is 7 bytes (class + u32 seq + u16 len) and matches the
 * frame built by net/reliable.c build_frame(). The payload of a class-1 frame
 * is the message body (type byte first), exactly like a class-0 message after
 * its class byte is stripped. Class 2 is a port-defined acknowledgement frame
 * (see net_recv.h); it is not a §5 layout.
 *
 * NetLive_Send takes the message BODY (type byte first, no class byte) and
 * adds the framing itself: reliable=0 emits class 0, reliable=1 emits the
 * class-1 app-reliable frame with a per-NetLive outgoing sequence counter.
 *
 * RECEIVE-SIDE RELIABILITY (net/net_recv.h). Pump runs every class-1 DATA frame
 * through a bounded per-(from,to) dedupe/in-order state machine (NetRecv): a
 * frame is dispatched only when its seq is the next expected one (or on first
 * contact), so duplicates, stale, gap, and out-of-window sequences are
 * suppressed and never re-dispatched. Each processed class-1 frame marks an
 * acknowledgement pending; the caller emits them with NetLive_FlushAcks, which
 * writes class-2 {2, ack_seq} frames back to the sender. The class-1 input
 * stream may therefore carry a payload (class 1) or an acknowledgement (class
 * 2); a class-2 frame is counted (acks/lastAckSeq/ackFrom/ackTo) and NOT
 * dispatched. The class-0 path is unchanged: dispatched directly, no dedupe, no
 * ack.
 *
 * DISCLOSED / NOT PINNED (residuals):
 *  - §5 pins the SEND side of reliability only. The receive-side dedupe and
 *    acknowledgement (the seq matrix walk in the network tick FUN_004493d0) are
 *    not pinned in §5; the policy implemented here (in-order delivery with
 *    resend-filled gaps, contiguous-run dedupe, class-2 ack) is a DISCLOSED PORT
 *    DECISION documented in net_recv.h. Ack emission is EXPLICIT (FlushAcks),
 *    not a side effect of Pump, so a caller that never calls it sees the pre-ack
 *    behaviour and no extra frames on the wire.
 *  - The §5 driver-reliable shortcut (send with driver reliable=1 when
 *    can_send() is true, bypassing app framing) is NOT modelled: reliable=1
 *    always produces a class-1 frame, so the class-1 path is exercised even on
 *    the loopback driver (whose can_send() returns 1).
 *  - The §5 from==to loopback suppression is NOT applied, so a NetLive can be
 *    looped back to itself in a single process for tests.
 *  - Huffman (§3) sits below the transport and is not this layer's concern; the
 *    transport is assumed to deliver already-decoded bytes.
 *
 * No allocation, no blocking: every buffer is caller-owned storage inside the
 * struct, and Pump only drains what the transport already has queued.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_NET_LIVE_H
#define TNP_NET_LIVE_H

#include <stdint.h>

#include "entity/entity.h"
#include "net/dispatch.h"
#include "net/net_recv.h"
#include "net/sizebuf.h"
#include "net/transport.h"

/* Static buffer ceiling. The DirectPlay driver clamps max message to 1024
 * (§0/§4); the VCR driver reports 2048, which is clamped down to this value. */
#define NET_LIVE_MAX_MESSAGE   1024
/* class(1) + long seq(4) + short len(2) */
#define NET_LIVE_FRAME_OVERHEAD 7
/* Hard bound on how many messages one Pump() call will drain. */
#define NET_LIVE_PUMP_MAX      4096

typedef struct NetLive {
    NetTransport *transport;

    SizeBuf       recv;                       /* reads over recvBuf */
    uint8_t       recvBuf[NET_LIVE_MAX_MESSAGE];
    SizeBuf       send;                       /* framing built over sendBuf */
    uint8_t       sendBuf[NET_LIVE_MAX_MESSAGE];

    NetDispatch   dispatch;                   /* the game dispatcher */

    int           from;                       /* local player id (Send) */
    int           to;                         /* peer player id (Send) */
    uint32_t      seqOut;                     /* outgoing app-reliable seq */

    /* Per-Pump / last-message observability (no hidden state a caller cannot
     * read back). */
    int           lastClass;                  /* class byte of last message */
    int           lastSeq;                    /* seq of last class-1 frame */
    int           lastRc;                     /* NetDispatch rc of last dispatch */
    int           recvFrom;                   /* from reported by transport */
    int           recvTo;                     /* to reported by transport */

    int           dispatched;                 /* NET_DISPATCH_OK count */
    int           shortReads;                 /* NET_DISPATCH_SHORTREAD count */
    int           malformed;                  /* NET_DISPATCH_MALFORMED count */
    int           unimplemented;              /* NET_DISPATCH_UNIMPLEMENTED count */
    int           badClass;                   /* class byte not 0/1/2 */
    int           shortFrames;                /* class-1 frame truncated */
    int           overlongFrames;             /* class-1 frame had trailing bytes */
    int           transportErrors;            /* transport receive() < 0 */

    /* Receive-side reliable state (dedupe + pending acks). See net_recv.h. */
    NetRecv       recv_state;
    int           suppressed;                 /* class-1 frames suppressed by dedupe */

    /* Ack frames received (class 2). lastAckSeq is the ack_seq of the most recent
     * one; ackFrom/ackTo are the transport endpoints it arrived on. A sender wires
     * these to Net_Ack to clear its resend entries (see net_peer.c). */
    int           acks;
    int           lastAckSeq;
    int           ackFrom;
    int           ackTo;
} NetLive;

/* Wire the transport to a dispatcher. pool/baselines are caller-owned and passed
 * straight to NetDispatch_Init. Returns 1, or 0 on bad args. */
int NetLive_Init(NetLive *nl, NetTransport *transport,
                 EntityPool *pool, NetEntityBaseline *baselines);

/* Zero the counters and the outgoing sequence; leaves buffers intact. */
void NetLive_Reset(NetLive *nl);

/* Send a message body (type byte first, no class byte). reliable selects class
 * 0 (0) or the class-1 app-reliable frame (1). Returns the number of framed
 * bytes handed to the transport, or 0 if rejected (null args, empty body, or a
 * frame larger than the transport's max message). */
int NetLive_SendBytes(NetLive *nl, const void *body, int len, int reliable);
int NetLive_Send(NetLive *nl, SizeBuf *sb, int reliable);

/* Drain up to maxMessages from the transport (all if maxMessages <= 0), strip
 * the class byte, unwrap class-1 frames within bounds, run each class-1 DATA
 * frame through the receive-side dedupe (net_recv.h), and dispatch only the
 * frames that survive it (in order, not a duplicate/stale/gap/out-of-window).
 * A class-2 frame is counted as an ack and not dispatched. Returns the number of
 * messages processed. */
int NetLive_Pump(NetLive *nl, int maxMessages);

/* Emit any pending class-2 acknowledgements (one per peer with a pending ack)
 * back over the transport, from nl->from to the acked peer. Returns the number
 * of ack frames sent. Explicit side effect: Pump only records pending acks, it
 * never sends them, so a caller that does not want ack traffic simply omits this. */
int NetLive_FlushAcks(NetLive *nl);

#endif /* TNP_NET_LIVE_H */
