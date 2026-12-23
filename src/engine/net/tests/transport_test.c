/* transport_test.c — loopback netdriver seam: round-trip, bounds, ordering.
 * Provenance: original. */
#include "net/transport.h"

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

int main(void)
{
    NetLoopback  lb;
    NetTransport *t = NetLoopback_Init(&lb);
    void         *ctx = t != NULL ? t->ctx : NULL;
    uint8_t      out[2048];
    uint8_t      in[2048];
    int          from, to, n, i;

    check(t != NULL, "init returns a transport");
    check(t->is_connected(ctx) == 1, "loopback is connected");
    check(t->can_send(ctx) == 1, "loopback can send");
    check(t->max_message(ctx) == 1024, "max message is 1024");
    check(t->timeout_ms(ctx) == 1000, "timeout is 1000 ms");
    check(t->protocol_count(ctx) == 1 && t->open_protocol(ctx, 0) == 1,
          "one protocol, index 0 opens");
    check(strcmp(t->session_name(ctx), "loopback") == 0, "session name");

    memcpy(out, "hello", 6);
    check(t->send(ctx, 0, 1, out, 6, 1) == 1, "send");
    memset(in, 0, sizeof in);
    n = t->receive(ctx, &from, &to, in, sizeof in);
    check(n == 6 && memcmp(in, "hello", 6) == 0, "receive round-trips bytes");

    memcpy(out, "first", 6);
    memcpy(out + 8, "second", 7);
    check(t->send(ctx, 0, 1, out, 6, 0) == 1 && t->send(ctx, 0, 1, out + 8, 7, 0) == 1,
          "send two messages");
    n = t->receive(ctx, &from, &to, in, sizeof in);
    check(n == 6 && memcmp(in, "first", 6) == 0, "messages stay in order (1)");
    n = t->receive(ctx, &from, &to, in, sizeof in);
    check(n == 7 && memcmp(in, "second", 7) == 0, "messages stay in order (2)");
    check(t->receive(ctx, &from, &to, in, sizeof in) == 0, "empty queue reports 0");

    check(t->send(ctx, 0, 1, out, 1025, 0) == 0, "oversize message rejected");
    check(t->send(ctx, 0, 1, out, 0, 0) == 0, "zero-length message rejected");
    check(t->send(ctx, 0, 1, NULL, 4, 0) == 0, "null data rejected");

    check(t->send(ctx, 0, 1, out, 5, 0) == 1, "send before small-buffer test");
    check(t->receive(ctx, &from, &to, in, 2) == -1, "small caller buffer returns -1");
    n = t->receive(ctx, &from, &to, in, sizeof in);
    check(n == 5, "message survives a failed small-buffer receive");

    for (i = 0; i < 11; i++) {
        memset(out, i, 700);
        if (t->send(ctx, 0, 1, out, 700, 0) != 1)
            break;
    }
    check(i == 11, "queue holds 11 x (700+2)-byte messages");
    check(t->send(ctx, 0, 1, out, 700, 0) == 0, "queue-full send is rejected");
    for (i = 0; i < 11; i++) {
        n = t->receive(ctx, &from, &to, in, sizeof in);
        if (n != 700)
            break;
    }
    check(i == 11, "all queued messages drain");

    /* Ring-wrap: reset so head starts at 0, then advance it to Q-2 and Q-1 so
     * a frame header straddles the end of the ring.
     * 7x(1023+2) + (917+2) = 8094. */
    t = NetLoopback_Init(&lb);
    ctx = t->ctx;
    for (i = 0; i < 7; i++) {
        memset(out, 0x5A, 1023);
        check(t->send(ctx, 0, 1, out, 1023, 0) == 1, "wrap fill send");
        if (t->receive(ctx, &from, &to, in, sizeof in) != 1023) break;
    }
    memset(out, 0x33, 917);
    check(t->send(ctx, 0, 1, out, 917, 0) == 1 && t->receive(ctx, &from, &to, in, sizeof in) == 917,
          "head reaches Q-2");
    check(lb.head == 8094, "head is exactly Q-2");
    memset(out, 0x77, 6);
    check(t->send(ctx, 0, 1, out, 6, 0) == 1, "send across the ring end");
    memset(in, 0, sizeof in);
    check(t->receive(ctx, &from, &to, in, sizeof in) == 6 && in[0] == 0x77 && in[5] == 0x77,
          "header/payload wrap correctly");

    /* head to Q-1: 7x(1023+2) + (918+2) = 8095 */
    t = NetLoopback_Init(&lb);
    ctx = t->ctx;
    for (i = 0; i < 7; i++) {
        memset(out, 0x5A, 1023);
        t->send(ctx, 0, 1, out, 1023, 0);
        t->receive(ctx, &from, &to, in, sizeof in);
    }
    memset(out, 0x44, 918);
    check(t->send(ctx, 0, 1, out, 918, 0) == 1 && t->receive(ctx, &from, &to, in, sizeof in) == 918,
          "head reaches Q-1");
    check(lb.head == 8095, "head is exactly Q-1");
    memset(out, 0x66, 6);
    check(t->send(ctx, 0, 1, out, 6, 0) == 1, "send with head at Q-1");
    memset(in, 0, sizeof in);
    check(t->receive(ctx, &from, &to, in, sizeof in) == 6 && in[0] == 0x66 && in[5] == 0x66,
          "one-byte header wrap decodes");

    check(t->init(ctx) == 1, "init slot");
    check(t->create_session(ctx) == 1 && t->is_connected(ctx) == 1, "create_session slot");
    check(t->join_session(ctx, "x") == 1, "join_session slot");
    check(t->add_player(ctx, 1, 1) == 1, "add_player slot");
    t->open_protocol(ctx, 0);
    t->close_protocol(ctx);
    t->flush_outgoing(ctx);
    t->reset_players(ctx);
    t->leave_session(ctx);
    check(t->is_connected(ctx) == 0, "leave disconnects");
    t->close(ctx);

    printf("\ntransport: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
