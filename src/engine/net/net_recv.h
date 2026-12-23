/*
 * net_recv.h — receive-side application-reliable state (dedupe + ack policy).
 *
 * netcode.md §5 pins ONLY the send side of reliability: NET_SendMsg frames a
 * class-1 message as {class=1, u32 LE seq, u16 LE len, payload} and queues a
 * resend entry keyed by the per-(from,to) sequence counter, and FUN_004493d0 is
 * the resend tick. The seq-matrix walk that the retail network tick performs on
 * the RECEIVE side (dedupe by seq, clear the resend entry on acknowledgement) is
 * explicitly NOT pinned in §5. This module is the port's answer to that gap and
 * is therefore a DISCLOSED PORT DECISION, not a recovered behaviour.
 *
 * PINNED (from §5, unchanged by this module):
 *   - class-1 wire frame {1, u32 seq, u16 len, payload}; seq starts at 1 and
 *     increments per (from,to); len >= 1 for a real payload (NetLive rejects an
 *     empty body).
 *   - the resend tick and its 25-retry cap (net/reliable.c).
 *
 * PORT DECISIONS (this file — none of these are pinned by §5):
 *   1. DISPATCH-IN-ORDER POLICY. Per (from,to) the receiver keeps `next_seq`,
 *      the next sequence it will deliver. A frame is delivered ONLY when its seq
 *      equals next_seq (or on first contact, which sets the baseline). A frame
 *      ahead of next_seq is a GAP: it is NOT delivered and NOT buffered — the
 *      sender's resend tick is expected to refill the gap, and the frame is then
 *      delivered in order. This mirrors the Quake-lineage model this engine
 *      derives from (reliable_sequence / reliable_sequence_in_messages), where
 *      gaps are closed by resend rather than by receiver-side reordering.
 *   2. DEDUPE. Because delivery advances next_seq one at a time, the set of
 *      delivered sequences is a contiguous run [baseline, next_seq). Any seq
 *      below next_seq has therefore already been delivered and is a DUPLICATE.
 *      A bounded forward window (NET_RECV_WINDOW bits) additionally records
 *      not-yet-deliverable future sequences so that repeated resends of the same
 *      gap-ahead seq are counted once instead of as fresh gaps.
 *   3. STALE / OUT-OF-WINDOW. A seq more than NET_RECV_WINDOW below next_seq is
 *      STALE (too old to be a reorder). A seq NET_RECV_WINDOW or more above
 *      next_seq is OUT-OF-WINDOW and rejected. Sequence comparisons are
 *      wrap-safe (int32 difference), so the counters survive a uint32 wrap.
 *   4. ACK WIRE FORM (unpinned — smallest explicit port frame). An acknowledgement
 *      is a dedicated class byte 2: {class=2, u32 LE ack_seq}, 5 bytes, meaning
 *      "I have received every class-1 frame with seq <= ack_seq from you". A
 *      separate class byte is used rather than overloading class 1 because the
 *      class-1 layout is the one thing §5 pins; keeping it pristine avoids any
 *      ambiguity with a real (len>=1) payload frame. The ack is emitted by the
 *      receiver (NetLive_FlushAcks) and consumed by the sender, which clears the
 *      matching resend entries (Net_Ack in net/reliable.c).
 *
 * No allocation: all state is fixed-size and caller-owned. The sequence space is
 * the full uint32 range and comparisons are wrap-safe, so a sender counter that
 * eventually reaches 0 is handled as an ordinary sequence (no reserved value).
 *
 * Provenance: original policy (port decision) on the spec-derived frame layout of netcode.md.
 */
#ifndef TNP_NET_RECV_H
#define TNP_NET_RECV_H

#include <stdint.h>

/* The retail player table is sized for 33 slots (§5, the 33x33 seq matrix). */
#define NET_RECV_MAX_PEERS 33
/* Forward/backward sequence window in bits. Must be <= 32 (one uint32 bitmap). */
#define NET_RECV_WINDOW    32

/* Classification of a received class-1 data frame. */
#define NET_RECV_DELIVER        0   /* in order (or first contact): dispatch it */
#define NET_RECV_DUPLICATE      1   /* already delivered, or repeated gap-ahead  */
#define NET_RECV_STALE          2   /* far below next_seq: too old              */
#define NET_RECV_GAP            3   /* ahead of next_seq, inside window: wait   */
#define NET_RECV_OUT_OF_WINDOW  4   /* far above next_seq: reject               */
#define NET_RECV_BAD_SEQ        5   /* seq 0 or bad peer index                  */

typedef struct NetRecvPeer {
    int      active;        /* 0 until the first frame from this peer          */
    uint32_t next_seq;      /* next sequence that will be delivered            */
    uint32_t ack_seq;       /* highest contiguous received (next_seq - 1)      */
    int      ack_pending;   /* an ack is waiting to be flushed                 */
    uint32_t win_base;      /* base sequence for win_bits (tracks next_seq)    */
    uint32_t win_bits;      /* forward-window arrivals (dedupe gap-ahead)      */
} NetRecvPeer;

typedef struct NetRecv {
    NetRecvPeer peer[NET_RECV_MAX_PEERS];

    /* Observability counters (cumulative since Init/Reset). */
    int delivered;
    int duplicates;
    int stale;
    int gaps;
    int out_of_window;
    int bad_seq;
} NetRecv;

void NetRecv_Init(NetRecv *r);
void NetRecv_Reset(NetRecv *r);

/*
 * Record a class-1 data frame with sequence `seq` received from `peer`.
 * *dispatch is set to 1 when the caller should hand the payload to the game
 * dispatcher, 0 when the frame is suppressed (duplicate/stale/gap/out-of-window/
 * bad seq). Returns the NET_RECV_* classification. Marks the peer's ack pending
 * so NetLive_FlushAcks will emit an acknowledgement.
 */
int NetRecv_Seen(NetRecv *r, int peer, uint32_t seq, int *dispatch);

/*
 * Pop the pending acknowledgement for `peer`. Returns 1 and sets *ack_seq when an
 * ack is waiting (and clears the pending flag); returns 0 otherwise.
 */
int NetRecv_TakeAck(NetRecv *r, int peer, uint32_t *ack_seq);

#endif /* TNP_NET_RECV_H */
