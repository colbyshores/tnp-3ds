/*
 * reliable.c — NET_SendMsg and the network tick (netcode.md §5).
 *
 * Provenance: spec-derived (GPL v2 posture), see reliable.h.
 */
#include "net/reliable.h"

#include <string.h>

static int valid_player(int p)
{
    return p >= 0 && p < NET_MAX_PLAYERS;
}

int NetReliable_Init(NetReliable *r, NetTransport *transport,
                     NetPending *queue, int queue_cap)
{
    if (r == NULL || transport == NULL || queue == NULL || queue_cap <= 0)
        return 0;
    memset(r, 0, sizeof *r);
    memset(queue, 0, (size_t)queue_cap * sizeof *queue);
    r->transport = transport;
    r->queue     = queue;
    r->queue_cap = queue_cap;
    r->timeout_ms = (uint64_t)transport->timeout_ms(transport->ctx);
    return 1;
}

/* Build the app-reliable frame: class 1, long seq, short len, payload. */
static int build_frame(uint8_t *out, int cap, uint32_t seq,
                       const uint8_t *data, int len)
{
    if (cap < 7 + len)
        return 0;
    out[0] = 1;
    out[1] = (uint8_t)seq;
    out[2] = (uint8_t)(seq >> 8);
    out[3] = (uint8_t)(seq >> 16);
    out[4] = (uint8_t)(seq >> 24);
    out[5] = (uint8_t)len;
    out[6] = (uint8_t)(len >> 8);
    memcpy(out + 7, data, (size_t)len);
    return 7 + len;
}

int Net_SendMsg(NetReliable *r, int from, int to, SizeBuf *sb, int reliable,
                uint64_t now_ms)
{
    uint8_t  frame[7 + NET_RELIABLE_MAX];
    int       max, slot, flen;
    NetPending *p;
    void    *ctx;

    if (r == NULL || sb == NULL || !valid_player(from) || !valid_player(to))
        return 0;
    if (sb->overflow)
        return 0;
    max = r->transport->max_message(r->transport->ctx);
    if (sb->len > max - 10 || sb->len > NET_RELIABLE_MAX)
        return 0;
    if (from == to)                        /* loopback suppressed */
        return 1;

    ctx = r->transport->ctx;
    if (!reliable)
        return r->transport->send(ctx, from, to, sb->base, sb->len, 0);

    if (r->transport->can_send(ctx))
        return r->transport->send(ctx, from, to, sb->base, sb->len, 1);

    /* application-level reliable */
    for (slot = 0; slot < r->queue_cap; slot++)
        if (!r->queue[slot].used)
            break;
    if (slot == r->queue_cap)
        return 0;

    r->seq[from][to]++;
    flen = build_frame(frame, (int)sizeof frame, r->seq[from][to],
                       sb->base, sb->len);
    if (flen <= 0)
        return 0;
    if (!r->transport->send(ctx, from, to, frame, flen, 0))
        return 0;

    p = &r->queue[slot];
    p->used    = 1;
    p->from    = from;
    p->to      = to;
    p->seq     = r->seq[from][to];
    p->len     = sb->len;
    memcpy(p->data, sb->base, (size_t)sb->len);
    p->due_ms  = (now_ms > UINT64_MAX - r->timeout_ms)
                 ? UINT64_MAX : now_ms + r->timeout_ms;
    p->retries = 0;
    return 1;
}

static void purge_player(NetReliable *r, int player)
{
    int i;
    for (i = 0; i < r->queue_cap; i++) {
        NetPending *p = &r->queue[i];
        if (p->used && (p->from == player || p->to == player))
            p->used = 0;
    }
}

int Net_Tick(NetReliable *r, uint64_t now_ms)
{
    int i, resends = 0;

    if (r == NULL)
        return 0;
    for (i = 0; i < r->queue_cap; i++) {
        NetPending *p = &r->queue[i];
        uint8_t     frame[7 + NET_RELIABLE_MAX];
        int         flen;

        if (!p->used || p->due_ms > now_ms)
            continue;
        if (p->retries >= NET_MAX_RETRIES) {
            int player = p->to;
            /* A dropped peer starts fresh: clear its row and column so a
             * reconnect does not inherit stale sequence numbers. */
            memset(r->seq[player], 0, sizeof r->seq[player]);
            {
                int k;
                for (k = 0; k < NET_MAX_PLAYERS; k++)
                    r->seq[k][player] = 0;
            }
            r->dropped[player] = 1;
            purge_player(r, player);
            continue;
        }
        flen = build_frame(frame, (int)sizeof frame, p->seq, p->data, p->len);
        if (flen > 0 &&
            r->transport->send(r->transport->ctx, p->from, p->to, frame, flen, 0))
            resends++;
        p->retries++;
        p->due_ms = (p->due_ms > UINT64_MAX - r->timeout_ms)
                    ? UINT64_MAX : p->due_ms + r->timeout_ms;
    }
    return resends;
}

int Net_Ack(NetReliable *r, int from, int to, uint32_t ack_seq)
{
    int i, freed = 0;

    if (r == NULL || !valid_player(from) || !valid_player(to))
        return 0;
    for (i = 0; i < r->queue_cap; i++) {
        NetPending *p = &r->queue[i];
        if (p->used && p->from == from && p->to == to &&
            (int32_t)(p->seq - ack_seq) <= 0) {   /* seq <= ack_seq, wrap-safe */
            p->used = 0;
            freed++;
        }
    }
    return freed;
}

int Net_PlayerDropped(const NetReliable *r, int player)
{
    return r != NULL && valid_player(player) && r->dropped[player];
}
