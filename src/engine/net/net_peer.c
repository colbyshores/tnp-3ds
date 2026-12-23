/*
 * net_peer.c — two-endpoint peer harness over the loopback transport.
 * See net_peer.h for the wiring and the disclosed port decisions.
 *
 * Provenance: original (test harness).
 */
#include "net/net_peer.h"

#include <string.h>

/* ---- composite view transport (ctx is a NetPeer) ---- */

static int view_send(void *ctx, int from, int to, const void *data, int len,
                     int reliable)
{
    NetPeer *p = (NetPeer *)ctx;
    return p->tx->transport.send(p->tx->transport.ctx, from, to, data, len, reliable);
}

static int view_receive(void *ctx, int *from, int *to, void *data, int cap)
{
    NetPeer *p = (NetPeer *)ctx;
    int r = p->rx->transport.receive(p->rx->transport.ctx, NULL, NULL, data, cap);
    if (r > 0) {                     /* fixed topology: everything is from the peer */
        if (from != NULL) *from = p->peer_id;
        if (to   != NULL) *to   = p->id;
    }
    return r;
}

static int view_can_send(void *ctx)  { (void)ctx; return 0; }  /* force app framing */
static int view_max(void *ctx)
{
    NetPeer *p = (NetPeer *)ctx;
    return p->tx->transport.max_message(p->tx->transport.ctx);
}
static int view_timeout(void *ctx)
{
    NetPeer *p = (NetPeer *)ctx;
    return p->tx->transport.timeout_ms(p->tx->transport.ctx);
}
static int view_connected(void *ctx) { (void)ctx; return 1; }
static int view_init(void *ctx)      { (void)ctx; return 1; }
static void view_close(void *ctx)    { (void)ctx; }
static int view_protocols(void *ctx) { (void)ctx; return 1; }
static int view_open(void *ctx, int i) { (void)ctx; return i == 0; }
static void view_closep(void *ctx)   { (void)ctx; }
static const char *view_name(void *ctx) { (void)ctx; return "peer"; }
static int view_create(void *ctx)    { (void)ctx; return 1; }
static int view_join(void *ctx, const char *n) { (void)ctx; (void)n; return 1; }
static void view_leave(void *ctx)    { (void)ctx; }
static int view_addplayer(void *ctx, int e, int s) { (void)ctx; (void)e; (void)s; return 1; }
static void view_flush(void *ctx)    { (void)ctx; }
static void view_reset(void *ctx)    { (void)ctx; }

static void wire_view(NetPeer *p)
{
    NetTransport *t = &p->view;
    t->ctx            = p;
    t->init           = view_init;
    t->close          = view_close;
    t->send           = view_send;
    t->receive        = view_receive;
    t->can_send       = view_can_send;
    t->is_connected   = view_connected;
    t->max_message    = view_max;
    t->timeout_ms     = view_timeout;
    t->protocol_count = view_protocols;
    t->open_protocol  = view_open;
    t->close_protocol = view_closep;
    t->session_name   = view_name;
    t->create_session = view_create;
    t->join_session   = view_join;
    t->leave_session  = view_leave;
    t->add_player     = view_addplayer;
    t->flush_outgoing = view_flush;
    t->reset_players  = view_reset;
}

static void init_peer(NetPeer *p, NetLoopback *tx, NetLoopback *rx,
                      int id, int peer_id,
                      EntityPool *pool, NetEntityBaseline *bases)
{
    p->id       = id;
    p->peer_id  = peer_id;
    p->tx       = tx;
    p->rx       = rx;
    p->acks_seen = 0;
    wire_view(p);
    NetLive_Init(&p->live, &p->view, pool, bases);
    p->live.from    = id;
    p->live.to      = peer_id;
    NetReliable_Init(&p->rel, &p->view, p->queue, NET_PEER_QUEUE);
}

int NetPeer_Init(NetPeerHarness *h, EntityPool *pool, NetEntityBaseline *bases)
{
    if (h == NULL || pool == NULL || bases == NULL)
        return 0;
    if (NetLoopback_Init(&h->ab) == NULL || NetLoopback_Init(&h->ba) == NULL)
        return 0;
    /* A writes ab / reads ba; B writes ba / reads ab. */
    init_peer(&h->a, &h->ab, &h->ba, 1, 0, pool, bases);
    init_peer(&h->b, &h->ba, &h->ab, 0, 1, pool, bases);
    return 1;
}

void NetPeer_Reset(NetPeerHarness *h)
{
    if (h == NULL)
        return;
    NetLoopback_Init(&h->ab);
    NetLoopback_Init(&h->ba);
    NetLive_Reset(&h->a.live);
    NetLive_Reset(&h->b.live);
    memset(h->a.queue, 0, sizeof h->a.queue);
    memset(h->b.queue, 0, sizeof h->b.queue);
    memset(h->a.rel.seq, 0, sizeof h->a.rel.seq);
    memset(h->b.rel.seq, 0, sizeof h->b.rel.seq);
    memset(h->a.rel.dropped, 0, sizeof h->a.rel.dropped);
    memset(h->b.rel.dropped, 0, sizeof h->b.rel.dropped);
    h->a.acks_seen = h->b.acks_seen = 0;
}

int NetPeer_Send(NetPeerHarness *h, int which, SizeBuf *body, uint64_t now_ms)
{
    NetPeer *p = (which == 0) ? &h->a : &h->b;
    return Net_SendMsg(&p->rel, p->id, p->peer_id, body, 1, now_ms);
}

int NetPeer_Tick(NetPeerHarness *h, uint64_t now_ms)
{
    if (h == NULL)
        return 0;
    return Net_Tick(&h->a.rel, now_ms) + Net_Tick(&h->b.rel, now_ms);
}

static void apply_ack(NetPeer *p)
{
    if (p->live.acks != p->acks_seen) {
        Net_Ack(&p->rel, p->id, p->peer_id, (uint32_t)p->live.lastAckSeq);
        p->acks_seen = p->live.acks;
    }
}

void NetPeer_Deliver(NetPeerHarness *h)
{
    if (h == NULL)
        return;
    /* A -> B data, B -> A acks. */
    NetLive_Pump(&h->b.live, 0);
    NetLive_FlushAcks(&h->b.live);
    NetLive_Pump(&h->a.live, 0);
    apply_ack(&h->a);
    /* B -> A data, A -> B acks. */
    NetLive_Pump(&h->a.live, 0);
    NetLive_FlushAcks(&h->a.live);
    NetLive_Pump(&h->b.live, 0);
    apply_ack(&h->b);
}

int NetPeer_Inject(NetPeerHarness *h, int which, uint32_t seq,
                   const uint8_t *body, int len)
{
    uint8_t frame[7 + NET_LIVE_MAX_MESSAGE];
    NetLoopback *q;
    int flen;

    if (h == NULL || body == NULL || len < 0 || len > NET_LIVE_MAX_MESSAGE - 7)
        return 0;
    q = (which == 0) ? &h->ba : &h->ab;   /* A reads ba, B reads ab */
    frame[0] = 1;
    frame[1] = (uint8_t)seq;
    frame[2] = (uint8_t)(seq >> 8);
    frame[3] = (uint8_t)(seq >> 16);
    frame[4] = (uint8_t)(seq >> 24);
    frame[5] = (uint8_t)len;
    frame[6] = (uint8_t)(len >> 8);
    memcpy(frame + 7, body, (size_t)len);
    flen = 7 + len;
    if (!q->transport.send(q->transport.ctx, 0, 0, frame, flen, 0))
        return 0;
    return flen;
}
