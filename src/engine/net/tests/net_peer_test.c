/* net_peer_test.c — two-endpoint peer harness over the loopback transport.
 * End-to-end: in-order class-1 + ack clears resend, duplicate suppression,
 * gap fill, stale, ack-loss/resend, uint32 window wrap, malformed/oversized,
 * empty queue, and the class-0 no-dedupe regression.
 * Provenance: original. */
#include "net/net_peer.h"

#include <stdio.h>
#include <string.h>

static EntityPool        pool;
static NetEntityBaseline bases[ENTITY_MAX_SLOTS];
static NetPeerHarness    h;
static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* Build a minimal STATINFO body (type 0x27, mask 0x1 health, short health). */
static int statinfo(SizeBuf *sb, uint8_t *buf, int cap, int health)
{
    Msg_Init(sb, buf, cap);
    Msg_WriteByte(sb, 0x27);
    Msg_WriteLong(sb, 0x1);
    Msg_WriteShort(sb, health);
    return sb->len;
}

/* Send a raw class-1 frame with a lying len header into the queue `which` reads. */
static void raw_class1(int which, uint32_t seq, int declared_len,
                       const uint8_t *body, int actual_len)
{
    uint8_t frame[64];
    NetLoopback *q = (which == 0) ? &h.ba : &h.ab;
    frame[0] = 1;
    frame[1] = (uint8_t)seq; frame[2] = (uint8_t)(seq >> 8);
    frame[3] = (uint8_t)(seq >> 16); frame[4] = (uint8_t)(seq >> 24);
    frame[5] = (uint8_t)declared_len; frame[6] = (uint8_t)(declared_len >> 8);
    memcpy(frame + 7, body, (size_t)actual_len);
    q->transport.send(q->transport.ctx, 0, 0, frame, 7 + actual_len, 0);
}

int main(void)
{
    SizeBuf  sb;
    uint8_t  body[1024];
    int      len, n;

    EntityPool_Init(&pool);
    if (!NetPeer_Init(&h, &pool, bases)) { printf("peer init failed\n"); return 1; }

    /* ---- empty: nothing queued pumps zero ---- */
    NetPeer_Reset(&h);
    check(NetLive_Pump(&h.b.live, 0) == 0 && h.b.live.dispatched == 0,
          "empty queue pumps zero");

    /* ---- in-order class-1 + ack retires the resend entry ---- */
    NetPeer_Reset(&h);
    len = statinfo(&sb, body, sizeof body, 321);
    check(NetPeer_Send(&h, 0, &sb, 0) == 1, "A sends reliable STATINFO");
    check(h.a.rel.queue[0].used == 1 && h.a.rel.queue[0].seq == 1,
          "sender queued a resend entry");
    NetPeer_Deliver(&h);
    check(h.b.live.dispatched == 1 && h.b.live.dispatch.stat.health == 321,
          "B dispatched the class-1 payload");
    check(h.a.live.acks == 1 && h.a.live.lastAckSeq == 1,
          "A received a class-2 ack for seq 1");
    check(h.a.rel.queue[0].used == 0, "ack retired the resend entry");

    /* ---- duplicate: re-injecting the delivered seq is suppressed ---- */
    NetPeer_Inject(&h, 1, 1, body, len);       /* same seq 1 again */
    NetLive_Pump(&h.b.live, 0);
    check(h.b.live.dispatched == 1 && h.b.live.suppressed == 1,
          "duplicate class-1 suppressed (not re-dispatched)");

    /* ---- gap: 1 delivered, 3 held, 2 fills, 3 then delivers ---- */
    NetPeer_Reset(&h);
    NetPeer_Inject(&h, 1, 1, body, len);
    NetLive_Pump(&h.b.live, 0);
    NetPeer_Inject(&h, 1, 3, body, len);       /* gap: 2 missing */
    NetLive_Pump(&h.b.live, 0);
    check(h.b.live.dispatched == 1 && h.b.live.suppressed == 1,
          "gap-ahead held (not dispatched)");
    NetPeer_Inject(&h, 1, 2, body, len);       /* fill the gap */
    NetLive_Pump(&h.b.live, 0);
    check(h.b.live.dispatched == 2, "gap fill delivers seq 2");
    NetPeer_Inject(&h, 1, 3, body, len);       /* resend the held seq in order */
    NetLive_Pump(&h.b.live, 0);
    check(h.b.live.dispatched == 3, "resend of held seq delivers in order");

    /* ---- stale: a far-below seq is rejected ---- */
    NetPeer_Reset(&h);
    NetPeer_Inject(&h, 1, 100, body, len);     /* baseline next=101 */
    NetLive_Pump(&h.b.live, 0);
    NetPeer_Inject(&h, 1, 100 - 33, body, len);/* behind 34 > window -> stale */
    NetLive_Pump(&h.b.live, 0);
    check(h.b.live.dispatched == 1 && h.b.live.recv_state.stale == 1,
          "stale sequence rejected");

    /* ---- ack-loss / resend ---- */
    NetPeer_Reset(&h);
    len = statinfo(&sb, body, sizeof body, 555);
    NetPeer_Send(&h, 0, &sb, 0);               /* A -> B seq1, due at 1000 */
    NetLive_Pump(&h.b.live, 0);                /* B dispatches */
    NetLive_FlushAcks(&h.b.live);              /* ack sits in B->A queue (lost) */
    check(h.b.live.dispatched == 1, "B dispatched before ack loss");
    n = NetPeer_Tick(&h, 1500);                /* A resends (ack never arrived) */
    check(n == 1, "sender resends after ack loss");
    NetLive_Pump(&h.b.live, 0);                /* B sees the resend -> duplicate */
    check(h.b.live.dispatched == 1 && h.b.live.suppressed == 1,
          "resend deduped at the receiver");
    NetLive_FlushAcks(&h.b.live);              /* second ack */
    NetLive_Pump(&h.a.live, 0);                /* A finally receives acks */
    Net_Ack(&h.a.rel, h.a.id, h.a.peer_id, (uint32_t)h.a.live.lastAckSeq);
    check(h.a.rel.queue[0].used == 0, "late ack retires the resend entry");

    /* ---- uint32 window wrap through zero ---- */
    NetPeer_Reset(&h);
    NetPeer_Inject(&h, 1, 0xFFFFFFFEu, body, len);
    NetPeer_Inject(&h, 1, 0xFFFFFFFFu, body, len);
    NetPeer_Inject(&h, 1, 0u,          body, len);
    NetPeer_Inject(&h, 1, 1u,          body, len);
    NetLive_Pump(&h.b.live, 0);
    check(h.b.live.dispatched == 4, "class-1 sequences wrap through zero and deliver");

    /* ---- malformed / oversized class-1 (declared len exceeds received) ---- */
    NetPeer_Reset(&h);
    raw_class1(1, 7, 100, body, 1);            /* declares 100, ships 1 */
    NetLive_Pump(&h.b.live, 0);
    check(h.b.live.shortFrames == 1 && h.b.live.dispatched == 0,
          "oversized class-1 counted as short frame, not dispatched");

    /* ---- class-0 no-dedupe regression: identical class-0 dispatches twice ---- */
    NetPeer_Reset(&h);
    len = statinfo(&sb, body, sizeof body, 111);
    NetLive_SendBytes(&h.a.live, body, len, 0);
    NetLive_SendBytes(&h.a.live, body, len, 0);
    NetLive_Pump(&h.b.live, 0);
    check(h.b.live.dispatched == 2 && h.b.live.recv_state.delivered == 0,
          "class-0 path is not deduped and records no reliable state");

    printf("\nnet_peer: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
