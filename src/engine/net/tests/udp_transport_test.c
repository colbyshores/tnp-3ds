/*
 * udp_transport_test.c — two-endpoint localhost test for the UDP transport
 * driver and the PAL UDP seam it sits on.
 *
 * Part 1 drives the raw PAL seam (pal.h §8b) with two ephemeral sockets:
 * raw datagrams, ordering, short, oversized, empty, close, and the address
 * helpers. Part 2 drives two NetUdp endpoints exchanging NetLive class frames
 * (class 0 and class 1) and checks the port->player from/to mapping, ordering,
 * empty, oversized, and close.
 *
 * No blocking: every socket is non-blocking, so an empty receive returns 0
 * immediately. The whole test SKIPS cleanly (exit 0) if a UDP socket cannot be
 * created, so it is inert in a sandbox with no socket permission.
 *
 * Ordering note: UDP does not guarantee order in general; on loopback with a
 * single sender the kernel delivers in order, which is what the ordering checks
 * rely on. The loopback is exercised, not a claim about WAN behaviour.
 *
 * Provenance: original.
 */
#include "net/udp_transport.h"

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

/* Bounded poll for a receive that is expected to carry data. Loopback delivery
 * is synchronous in practice, so this normally succeeds on the first try; the
 * retry is only a scheduling safety net and cannot mask a wrong payload. */
static int recv_data_pal(pal_udp_socket *s, void *buf, int cap, pal_udp_addr *from)
{
    int n, i;
    for (i = 0; i < 1000; i++) {
        n = PAL_UDP_Recv(s, buf, cap, from);
        if (n != 0)
            return n;
    }
    return n;
}

static int recv_data_t(NetTransport *t, int *from, int *to, void *buf, int cap)
{
    int n, i;
    for (i = 0; i < 1000; i++) {
        n = t->receive(t->ctx, from, to, buf, cap);
        if (n != 0)
            return n;
    }
    return n;
}

/* Build a NetLive class-0 frame {0, type, payload...} into out; return length. */
static int frame_class0(uint8_t *out, uint8_t type, const uint8_t *body, int len)
{
    out[0] = 0;
    out[1] = type;
    memcpy(out + 2, body, (size_t)len);
    return 2 + len;
}

/* Build a NetLive class-1 frame {1, u32 seq LE, u16 len LE, body...}. */
static int frame_class1(uint8_t *out, uint32_t seq, const uint8_t *body, int len)
{
    out[0] = 1;
    out[1] = (uint8_t)seq;
    out[2] = (uint8_t)(seq >> 8);
    out[3] = (uint8_t)(seq >> 16);
    out[4] = (uint8_t)(seq >> 24);
    out[5] = (uint8_t)len;
    out[6] = (uint8_t)(len >> 8);
    memcpy(out + 7, body, (size_t)len);
    return 7 + len;
}

int main(void)
{
    pal_udp_socket a, b;
    pal_udp_addr aaddr, baddr, src;
    int portA = 0, portB = 0, n;
    uint8_t out[2048], in[2048];

    /* Skip cleanly if the platform will not give us a socket. */
    if (PAL_UDP_Open(&a) != PAL_OK) {
        printf("udp_transport: SKIP (UDP sockets unavailable)\n");
        return 0;
    }
    PAL_UDP_Close(&a);

    /* ---------------- Part 1: raw PAL seam, two ephemeral sockets ---------- */
    check(PAL_UDP_Open(&a) == PAL_OK, "open socket A");
    check(PAL_UDP_Open(&b) == PAL_OK, "open socket B");
    check(PAL_UDP_Bind(&a, 0, &portA) == PAL_OK && portA > 0, "bind A ephemeral reports port");
    check(PAL_UDP_Bind(&b, 0, &portB) == PAL_OK && portB > 0, "bind B ephemeral reports port");
    check(portA != portB, "the two ephemeral ports differ");
    check(PAL_UDP_SetAddr(&aaddr, "127.0.0.1", portA) == PAL_OK, "set addr A");
    check(PAL_UDP_SetAddr(&baddr, "127.0.0.1", portB) == PAL_OK, "set addr B");
    check(PAL_UDP_AddrPort(&baddr) == portB, "AddrPort round-trips the port");
    check(PAL_UDP_AddrEqual(&aaddr, &aaddr) && !PAL_UDP_AddrEqual(&aaddr, &baddr),
          "AddrEqual distinguishes host:port");
    check(PAL_UDP_SetAddr(&src, "not-an-ip", 1) != PAL_OK, "SetAddr rejects a bad host");

    /* raw round-trip */
    memcpy(out, "hello", 6);
    check(PAL_UDP_Send(&a, out, 5, &baddr) == 5, "raw send A->B");
    n = recv_data_pal(&b, in, (int)sizeof in, &src);
    check(n == 5 && memcmp(in, "hello", 5) == 0, "raw recv B gets the bytes");
    check(PAL_UDP_AddrEqual(&src, &aaddr), "recv records the source address");

    /* ordering */
    memcpy(out, "first", 6);
    memcpy(out + 8, "second", 7);
    check(PAL_UDP_Send(&a, out, 5, &baddr) == 5 &&
          PAL_UDP_Send(&a, out + 8, 6, &baddr) == 6, "raw send two datagrams");
    n = recv_data_pal(&b, in, (int)sizeof in, NULL);
    check(n == 5 && memcmp(in, "first", 5) == 0, "raw ordering (1)");
    n = recv_data_pal(&b, in, (int)sizeof in, NULL);
    check(n == 6 && memcmp(in, "second", 6) == 0, "raw ordering (2)");

    /* short datagram: 3 bytes into a big buffer */
    memcpy(out, "abc", 3);
    check(PAL_UDP_Send(&a, out, 3, &baddr) == 3, "raw short send");
    n = recv_data_pal(&b, in, (int)sizeof in, NULL);
    check(n == 3 && memcmp(in, "abc", 3) == 0, "raw short recv reports exact length");

    /* oversized: > PAL_UDP_MAX_DATAGRAM is rejected, nothing queued */
    memset(out, 0xEE, 1025);
    check(PAL_UDP_Send(&a, out, PAL_UDP_MAX_DATAGRAM + 1, &baddr) < 0,
          "raw oversized send rejected");
    check(PAL_UDP_Send(&a, out, 0, &baddr) < 0, "raw zero-length send rejected");
    check(PAL_UDP_Recv(&b, in, (int)sizeof in, NULL) == 0, "oversized/zero sent nothing (empty)");

    /* max datagram boundary: exactly 1024 goes through */
    memset(out, 0x77, PAL_UDP_MAX_DATAGRAM);
    check(PAL_UDP_Send(&a, out, PAL_UDP_MAX_DATAGRAM, &baddr) == PAL_UDP_MAX_DATAGRAM,
          "raw max-size (1024) send");
    n = recv_data_pal(&b, in, PAL_UDP_MAX_DATAGRAM, NULL);
    check(n == PAL_UDP_MAX_DATAGRAM && in[0] == 0x77 && in[1023] == 0x77,
          "raw max-size (1024) recv");

    /* empty receive is non-blocking (returns 0 immediately) */
    check(PAL_UDP_Recv(&b, in, (int)sizeof in, NULL) == 0, "raw empty recv returns 0 (no block)");

    /* an oversized datagram is dropped, never delivered truncated */
    memset(out, 0x11, 100);
    check(PAL_UDP_Send(&a, out, 100, &baddr) == 100, "oversized raw send is accepted by UDP");
    check(PAL_UDP_Recv(&b, in, 16, NULL) == -1, "receive cap < datagram is rejected");
    check(PAL_UDP_Recv(&b, in, (int)sizeof in, NULL) == 0, "the oversized datagram was dropped");

    /* close: a closed socket cannot send or receive */
    PAL_UDP_Close(&b);
    (void)PAL_UDP_Send(&a, out, 4, &baddr);   /* UDP may accept; must not hang */
    check(PAL_UDP_Recv(&b, in, (int)sizeof in, NULL) < 0, "recv on closed socket errors");
    PAL_UDP_Close(&a);

    /* ---------------- Part 2: two NetUdp endpoints, class frames ----------- */
    {
        NetUdp ua, ub;
        NetTransport *ta = NetUdp_Init(&ua, 0);
        NetTransport *tb = NetUdp_Init(&ub, 0);
        int from = -1, to = -1;

        check(ta != NULL && tb != NULL, "two NetUdp endpoints init");
        if (ta == NULL || tb == NULL) {
            printf("\nudp_transport: %d checks, %d failures (part 2 skipped)\n", checks, failures);
            return failures != 0;
        }
        check(ta->max_message(ta->ctx) == 1024, "driver max_message is 1024");
        check(ta->can_send(ta->ctx) == 0, "driver can_send is 0 (no driver reliability)");
        check(ta->is_connected(ta->ctx) == 1, "driver is_connected after init");
        check(strcmp(ta->session_name(ta->ctx), "udp") == 0, "default session name is udp");

        /* Distinct local ids so from/to are unambiguous: A is player 1, B is 0. */
        NetUdp_SetLocalPlayer(&ua, 1);
        NetUdp_SetLocalPlayer(&ub, 0);
        check(NetUdp_LocalPlayer(&ua) == 1 && NetUdp_LocalPlayer(&ub) == 0, "local player ids set");

        /* Cross-register so the receive-side mapping is deterministic. */
        check(NetUdp_AddPeer(&ua, 0, "127.0.0.1", NetUdp_LocalPort(&ub)) == 0,
              "A registers B as player 0");
        check(NetUdp_AddPeer(&ub, 1, "127.0.0.1", NetUdp_LocalPort(&ua)) == 1,
              "B registers A as player 1");

        /* class-0 frame A->B */
        {
            uint8_t body[3] = { 0x2d, 0xAA, 0xBB };   /* type ENTITY + payload */
            int flen = frame_class0(out, body[0], body + 1, 2);
            check(ta->send(ta->ctx, 1, 0, out, flen, 0) == 1, "class-0 frame A->B sent");
            n = recv_data_t(tb, &from, &to, in, (int)sizeof in);
            check(n == flen && memcmp(in, out, (size_t)flen) == 0, "class-0 frame round-trips");
            check(from == 1 && to == 0, "class-0 from/to map to the registered players");
        }

        /* class-1 app-reliable frame A->B (opaque to the driver) */
        {
            uint8_t body[4] = { 0x46, 'h', 'i', 0 };  /* MESSAGE chat */
            int flen = frame_class1(out, 7, body, 4);
            check(ta->send(ta->ctx, 1, 0, out, flen, 1) == 1, "class-1 frame A->B sent");
            n = recv_data_t(tb, &from, &to, in, (int)sizeof in);
            check(n == flen && memcmp(in, out, (size_t)flen) == 0, "class-1 frame round-trips verbatim");
            check(in[0] == 1 && in[5] == 4 && in[6] == 0, "class-1 header preserved");
            check(from == 1 && to == 0, "class-1 from/to mapping");
        }

        /* reverse direction B->A */
        {
            uint8_t body[1] = { 0x44 };               /* LEAVEREQ */
            int flen = frame_class0(out, body[0], NULL, 0);
            check(tb->send(tb->ctx, 0, 1, out, flen, 0) == 1, "class-0 frame B->A sent");
            n = recv_data_t(ta, &from, &to, in, (int)sizeof in);
            check(n == flen && in[0] == 0 && in[1] == 0x44, "reverse frame round-trips");
            check(from == 0 && to == 1, "reverse from/to mapping");
        }

        /* ordering: two class-0 frames A->B arrive in order */
        {
            uint8_t b1[1] = { 0x01 }, b2[1] = { 0x02 };
            int f1 = frame_class0(out, b1[0], NULL, 0);
            int f2 = frame_class0(out + 8, b2[0], NULL, 0);
            check(ta->send(ta->ctx, 1, 0, out, f1, 0) == 1 &&
                  ta->send(ta->ctx, 1, 0, out + 8, f2, 0) == 1, "send two class-0 frames");
            n = recv_data_t(tb, &from, &to, in, (int)sizeof in);
            check(n == f1 && in[1] == 0x01, "class-0 ordering (1)");
            n = recv_data_t(tb, &from, &to, in, (int)sizeof in);
            check(n == f2 && in[1] == 0x02, "class-0 ordering (2)");
        }

        /* oversized and empty */
        memset(out, 0x11, 1025);
        check(ta->send(ta->ctx, 1, 0, out, 1025, 0) == 0, "driver oversized send rejected");
        check(ta->send(ta->ctx, 1, 0, out, 0, 0) == 0, "driver zero-length send rejected");
        check(ta->send(ta->ctx, 1, 5, out, 4, 0) == 0, "send to unregistered player rejected");
        check(tb->receive(tb->ctx, &from, &to, in, (int)sizeof in) == 0, "driver empty receive is 0");

        /* session slots */
        check(ta->create_session(ta->ctx) == 1, "create_session (host)");
        check(strcmp(ta->session_name(ta->ctx), "udp host") == 0, "session name after create");
        check(tb->join_session(tb->ctx, "127.0.0.1") == 1, "join_session");
        ta->flush_outgoing(ta->ctx);
        ta->reset_players(ta->ctx);
        ta->leave_session(ta->ctx);
        check(ta->is_connected(ta->ctx) == 0, "leave_session disconnects");

        /* close: after close the socket is gone and sends fail */
        ta->close(ta->ctx);
        check(ta->is_connected(ta->ctx) == 0, "close marks disconnected");
        check(ta->send(ta->ctx, 1, 0, out, 4, 0) == 0, "send after close fails");

        NetUdp_Destroy(&ua);
        NetUdp_Destroy(&ub);
    }

    printf("\nudp_transport: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
