/* reliable_test.c — NET_SendMsg paths and the 25-retry network tick.
 * Provenance: original. */
#include "net/reliable.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static int no_driver_reliable(void *ctx) { (void)ctx; return 0; }

static void put(SizeBuf *sb, int class_byte, int type)
{
    Msg_Clear(sb);
    Msg_WriteByte(sb, class_byte);
    Msg_WriteByte(sb, type);
}

int main(void)
{
    NetLoopback  lb;
    NetTransport *t = NetLoopback_Init(&lb);
    NetReliable  r;
    NetPending   q[8];
    SizeBuf      sb;
    uint8_t      buf[1200], in[2048];
    int          n, i;

    Msg_Init(&sb, buf, sizeof buf);

    /* Driver-level reliable: bytes go out unchanged and nothing is queued. */
    check(NetReliable_Init(&r, t, q, 8) == 1, "init driver-reliable");
    put(&sb, 0, 7);
    check(Net_SendMsg(&r, 0, 1, &sb, 1, 0) == 1, "driver-reliable send");
    n = t->receive(t->ctx, NULL, NULL, in, sizeof in);
    check(n == 2 && in[0] == 0 && in[1] == 7, "driver-reliable sends raw bytes");
    check(r.queue[0].used == 0, "driver-reliable does not queue");

    /* Unreliable goes out raw. */
    put(&sb, 0, 9);
    check(Net_SendMsg(&r, 0, 1, &sb, 0, 0) == 1, "unreliable send");
    n = t->receive(t->ctx, NULL, NULL, in, sizeof in);
    check(n == 2 && in[1] == 9, "unreliable sends raw bytes");

    /* from == to is suppressed and reports success. */
    put(&sb, 0, 1);
    check(Net_SendMsg(&r, 2, 2, &sb, 1, 0) == 1, "from==to suppressed");
    check(t->receive(t->ctx, NULL, NULL, in, sizeof in) == 0, "nothing looped back");

    /* App-level reliable: class 1, long seq, short len, payload. */
    t->can_send = no_driver_reliable;
    check(NetReliable_Init(&r, t, q, 8) == 1, "init app-reliable");
    put(&sb, 0, 3);
    Msg_WriteByte(&sb, 0xAA);
    Msg_WriteByte(&sb, 0xBB);
    check(Net_SendMsg(&r, 0, 1, &sb, 1, 0) == 1, "app-reliable send");
    n = t->receive(t->ctx, NULL, NULL, in, sizeof in);
    check(n == 7 + 4 && in[0] == 1, "class byte is 1");
    check(in[1] == 1 && in[2] == 0 && in[3] == 0 && in[4] == 0, "seq is long 1");
    check(in[5] == 4 && in[6] == 0, "length short 4");
    check(memcmp(in + 7, buf, 4) == 0, "payload copied");
    check(r.queue[0].used == 1 && r.queue[0].seq == 1, "entry queued with seq");

    /* Tick: not due -> nothing; due -> identical frame and retry++. */
    check(Net_Tick(&r, 999) == 0, "tick before timeout does nothing");
    check(Net_Tick(&r, 1500) == 1, "late tick resends");
    n = t->receive(t->ctx, NULL, NULL, in, sizeof in);
    check(n == 7 + 4 && in[0] == 1 && in[1] == 1 && memcmp(in + 7, buf, 4) == 0,
          "resend repeats seq and payload");
    check(r.queue[0].retries == 1 && r.queue[0].due_ms == 2000,
          "late tick advances the due from the previous deadline");

    /* Second queued message gets the next per-direction sequence. */
    put(&sb, 0, 4);
    Msg_WriteByte(&sb, 0xCC);
    check(Net_SendMsg(&r, 0, 1, &sb, 1, 2000) == 1, "second send");
    n = t->receive(t->ctx, NULL, NULL, in, sizeof in);
    check(n == 7 + 3 && in[1] == 2 && in[5] == 3, "seq increments per (from,to)");

    /* An unrelated pair must survive the peer-1 purge. */
    put(&sb, 0, 10);
    check(Net_SendMsg(&r, 2, 3, &sb, 1, 2000) == 1, "unrelated pair queued");
    while (t->receive(t->ctx, NULL, NULL, in, sizeof in) > 0) { }

    /* 25-retry cap: after 25 retries the next due tick drops and purges. */
    for (i = 1; i <= 24; i++)
        Net_Tick(&r, 2000 + (uint64_t)i * 1000);
    check(r.queue[0].used == 1 && r.queue[0].retries == 25, "25 retries reached");
    r.seq[1][0] = 9; r.seq[0][1] = 9;      /* seed so the reset is observable */
    while (t->receive(t->ctx, NULL, NULL, in, sizeof in) > 0) { }
    (void)Net_Tick(&r, 2000 + 25 * 1000);   /* slot 0 drops; 2->3 may resend */
    check(Net_PlayerDropped(&r, 1) == 1, "peer dropped");
    check(r.queue[0].used == 0 && r.queue[1].used == 0, "peer queue purged");
    check(r.queue[2].used == 1 && r.queue[2].to == 3 && !Net_PlayerDropped(&r, 3),
          "unrelated pair survives the purge");
    check(r.seq[1][0] == 0 && r.seq[0][1] == 0,
          "dropped peer sequence row and column reset");

    /* max-10 bytes is accepted; one more is rejected (tested below). */
    check(NetReliable_Init(&r, t, q, 8) == 1, "init for boundary");
    put(&sb, 0, 6);
    while (sb.len < 1014 && !sb.overflow) Msg_WriteByte(&sb, 0);
    check(Net_SendMsg(&r, 0, 1, &sb, 1, 0) == 1, "len == max-10 accepted");
    while (t->receive(t->ctx, NULL, NULL, in, sizeof in) > 0) { }
    /* Per-direction sequences are independent. */
    put(&sb, 0, 8);
    check(Net_SendMsg(&r, 1, 0, &sb, 1, 0) == 1, "reverse-direction send");
    n = t->receive(t->ctx, NULL, NULL, in, sizeof in);
    check(n > 0 && in[1] == 1, "reverse direction starts at seq 1");

    /* Bounds. */
    check(Net_SendMsg(&r, -1, 0, &sb, 1, 0) == 0, "bad from rejected");
    check(Net_SendMsg(&r, 0, NET_MAX_PLAYERS, &sb, 1, 0) == 0, "bad to rejected");
    put(&sb, 0, 1);
    while (sb.len < 1015 && !sb.overflow) Msg_WriteByte(&sb, 0);
    check(Net_SendMsg(&r, 0, 1, &sb, 1, 0) == 0, "over max-10 rejected");

    /* Queue capacity is caller-owned: a full queue rejects. */
    check(NetReliable_Init(&r, t, q, 1) == 1, "init one-slot queue");
    put(&sb, 0, 5);
    check(Net_SendMsg(&r, 0, 1, &sb, 1, 0) == 1, "first app message queues");
    while (t->receive(t->ctx, NULL, NULL, in, sizeof in) > 0) { }
    check(Net_SendMsg(&r, 0, 1, &sb, 1, 0) == 0, "full queue rejects");

    printf("\nreliable: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
