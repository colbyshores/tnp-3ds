/*
 * net_recv.c — receive-side application-reliable dedupe + ack policy.
 * See net_recv.h for the pinned-vs-port-decision breakdown (netcode.md §5).
 *
 * Provenance: original policy (port decision), see net_recv.h.
 */
#include "net/net_recv.h"

#include <string.h>

void NetRecv_Init(NetRecv *r)
{
    if (r == NULL)
        return;
    memset(r, 0, sizeof *r);
}

void NetRecv_Reset(NetRecv *r)
{
    if (r == NULL)
        return;
    memset(r, 0, sizeof *r);
}

/* Wrap-safe "a is before b" over the uint32 sequence space. */
static int seq_before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

int NetRecv_Seen(NetRecv *r, int peer, uint32_t seq, int *dispatch)
{
    NetRecvPeer *p;
    int32_t diff;

    if (dispatch != NULL)
        *dispatch = 0;
    if (r == NULL || peer < 0 || peer >= NET_RECV_MAX_PEERS) {
        if (r != NULL) r->bad_seq++;
        return NET_RECV_BAD_SEQ;
    }

    p = &r->peer[peer];

    /* First contact: this frame's seq becomes the in-order baseline. */
    if (!p->active) {
        p->active    = 1;
        p->next_seq  = seq + 1;
        p->ack_seq   = seq;
        p->ack_pending = 1;
        p->win_base  = p->next_seq;
        p->win_bits  = 0;
        r->delivered++;
        if (dispatch != NULL)
            *dispatch = 1;
        return NET_RECV_DELIVER;
    }

    diff = (int32_t)(seq - p->next_seq);

    if (diff == 0) {
        /* In order: deliver and advance the contiguous run. */
        p->next_seq    = seq + 1;
        p->ack_seq     = seq;
        p->ack_pending = 1;
        p->win_base    = p->next_seq;    /* gap closed: reset forward window */
        p->win_bits    = 0;
        r->delivered++;
        if (dispatch != NULL)
            *dispatch = 1;
        return NET_RECV_DELIVER;
    }

    if (diff > 0) {
        uint32_t idx;
        if (diff >= NET_RECV_WINDOW) {   /* too far ahead to be a reorder */
            p->ack_pending = 1;          /* re-ack what we have; sender resends */
            r->out_of_window++;
            return NET_RECV_OUT_OF_WINDOW;
        }
        /* Gap ahead, inside the window. Dedupe repeated resends of the same seq. */
        idx = seq - p->win_base;         /* win_base == next_seq, so idx == diff */
        if (idx < 32 && (p->win_bits & (1u << idx))) {
            p->ack_pending = 1;
            r->duplicates++;
            return NET_RECV_DUPLICATE;
        }
        if (idx < 32)
            p->win_bits |= (1u << idx);
        p->ack_pending = 1;              /* ack the contiguous run we hold */
        r->gaps++;
        return NET_RECV_GAP;
    }

    /* Behind next_seq: already delivered (contiguous run) or too old. */
    p->ack_pending = 1;
    if (seq_before(seq, p->next_seq - NET_RECV_WINDOW)) {
        r->stale++;
        return NET_RECV_STALE;
    }
    r->duplicates++;
    return NET_RECV_DUPLICATE;
}

int NetRecv_TakeAck(NetRecv *r, int peer, uint32_t *ack_seq)
{
    NetRecvPeer *p;

    if (r == NULL || peer < 0 || peer >= NET_RECV_MAX_PEERS || ack_seq == NULL)
        return 0;
    p = &r->peer[peer];
    if (!p->active || !p->ack_pending)
        return 0;
    p->ack_pending = 0;
    *ack_seq = p->ack_seq;
    return 1;
}
