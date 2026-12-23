/* net_live_test.c — NetLive transport plumbing over the loopback driver:
 * class-0 round-trips (STATINFO, ENTITY delta), class-1 app-reliable unwrap,
 * truncated / oversized / overlong class-1 frames, empty queue, max-size bounds,
 * and a bad class byte.
 * Provenance: original. */
#include "net/net_live.h"

#include <stdio.h>
#include <string.h>

static EntityPool          pool;
static NetEntityBaseline   bases[ENTITY_MAX_SLOTS];
static NetLive             nl;
static NetLoopback         lb;
static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* Write a minimal STATINFO body (type 0x27, mask 0x1 health, short health). */
static void write_statinfo(SizeBuf *sb, int health)
{
    Msg_WriteByte(sb, 0x27);
    Msg_WriteLong(sb, 0x1);
    Msg_WriteShort(sb, health);
}

/* Push raw framed bytes straight onto the loopback (bypasses NetLive framing). */
static void raw_send(const uint8_t *frame, int len)
{
    nl.transport->send(nl.transport->ctx, nl.from, nl.to, frame, len, 0);
}

int main(void)
{
    SizeBuf sb;
    uint8_t body[1100];
    uint8_t frame[1200];
    Entity *e;
    int p, n;

    if (NetLoopback_Init(&lb) == NULL) { printf("loopback init failed\n"); return 1; }
    EntityPool_Init(&pool);
    check(NetLive_Init(&nl, &lb.transport, &pool, bases) == 1, "NetLive_Init");
    p = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
    NetBaseline_FromEntity(&bases[p], Entity_At(&pool, p));

    /* Empty queue: Pump drains nothing. */
    NetLive_Reset(&nl);
    check(NetLive_Pump(&nl, 0) == 0 && nl.dispatched == 0, "empty queue pumps zero");

    /* ---- class 0: STATINFO round-trip ---- */
    NetLive_Reset(&nl);
    Msg_Init(&sb, body, sizeof body);
    write_statinfo(&sb, 321);
    check(NetLive_Send(&nl, &sb, 0) > 0, "class-0 STATINFO sent");
    n = NetLive_Pump(&nl, 0);
    check(n == 1 && nl.dispatched == 1 && nl.lastClass == 0 &&
          nl.dispatch.stat.health == 321, "class-0 STATINFO dispatched");

    /* ---- class 0: ENTITY delta round-trip ---- */
    NetLive_Reset(&nl);
    e = Entity_At(&pool, p);
    Entity_SetOrigin(e, 10, 20, 30);
    NetBaseline_FromEntity(&bases[p], e);
    Entity_SetFloat(e, 0xa4 / 4, 0.5f);
    Msg_Init(&sb, body, sizeof body);
    Msg_WriteByte(&sb, 0x2d);
    Msg_WriteByte(&sb, 0);
    Msg_WriteShort(&sb, 1);
    Msg_WriteFrac8(&sb, 0.0f);
    NetEntityDelta_Write(&sb, p, e, &bases[p], 0, 1.0f, 0, 0.0f);
    check(NetLive_Send(&nl, &sb, 0) > 0, "class-0 ENTITY sent");
    NetLive_Pump(&nl, 0);
    check(nl.dispatched == 1 && nl.dispatch.lastEntityCount == 1 &&
          Entity_GetFloat(Entity_At(&pool, p), 0xa4 / 4) > 0.4f,
          "class-0 ENTITY delta applied yaw");

    /* ---- class 1: app-reliable unwrap with a valid frame ---- */
    NetLive_Reset(&nl);
    Msg_Init(&sb, body, sizeof body);
    write_statinfo(&sb, 555);
    check(NetLive_Send(&nl, &sb, 1) > 0, "class-1 STATINFO sent");
    NetLive_Pump(&nl, 0);
    check(nl.dispatched == 1 && nl.lastClass == 1 && nl.lastSeq == 1 &&
          nl.dispatch.stat.health == 555, "class-1 STATINFO unwrapped and dispatched");

    /* Sequence increments per reliable send. */
    NetLive_Reset(&nl);
    Msg_Init(&sb, body, sizeof body);
    write_statinfo(&sb, 1);
    NetLive_Send(&nl, &sb, 1);
    Msg_Init(&sb, body, sizeof body);
    write_statinfo(&sb, 2);
    NetLive_Send(&nl, &sb, 1);
    NetLive_Pump(&nl, 0);
    check(nl.dispatched == 2 && nl.lastSeq == 2, "class-1 sequence increments");

    /* ---- class 1 truncated: header cut short ---- */
    NetLive_Reset(&nl);
    frame[0] = 1; frame[1] = 0; frame[2] = 0;   /* only 3 bytes: seq+len incomplete */
    raw_send(frame, 3);
    NetLive_Pump(&nl, 0);
    check(nl.shortFrames == 1 && nl.dispatched == 0,
          "class-1 truncated header counted as short frame");

    /* ---- class 1 oversized: declared len exceeds received bytes ---- */
    NetLive_Reset(&nl);
    frame[0] = 1;
    frame[1] = 1; frame[2] = 0; frame[3] = 0; frame[4] = 0;   /* seq = 1 */
    frame[5] = (uint8_t)100; frame[6] = 0;                    /* len = 100 */
    frame[7] = 0x27;                                           /* only 1 payload byte */
    raw_send(frame, 8);
    NetLive_Pump(&nl, 0);
    check(nl.shortFrames == 1 && nl.dispatched == 0,
          "class-1 oversized len counted as short frame");

    /* ---- zero-length class-1 body is rejected before the gate ---- */
    NetLive_Reset(&nl);
    frame[0] = 1;
    frame[1] = 5; frame[2] = 0; frame[3] = 0; frame[4] = 0;   /* seq = 5 */
    frame[5] = 0; frame[6] = 0;                               /* len = 0 */
    raw_send(frame, 7);
    NetLive_Pump(&nl, 0);
    check(nl.malformed >= 1 && nl.dispatched == 0 &&
          nl.recv_state.peer[0].active == 0,
          "zero-length class-1 body is rejected without advancing the gate");

    /* ---- oversized class-2 ack is malformed, not an ack ---- */
    NetLive_Reset(&nl);
    frame[0] = 2; frame[1] = 7; frame[2] = 0; frame[3] = 0; frame[4] = 0;
    frame[5] = 0xAA;                                          /* trailing */
    raw_send(frame, 6);
    NetLive_Pump(&nl, 0);
    check(nl.acks == 0 && nl.malformed == 1 && nl.overlongFrames == 1,
          "oversized class-2 ack is rejected");

    /* ---- class 1 overlong: valid frame plus trailing bytes ---- */
    NetLive_Reset(&nl);
    {
        SizeBuf tmp;
        uint8_t payload[64];
        int plen;
        Msg_Init(&tmp, payload, sizeof payload);
        write_statinfo(&tmp, 777);
        plen = tmp.len;
        frame[0] = 1;
        frame[1] = 9; frame[2] = 0; frame[3] = 0; frame[4] = 0;   /* seq = 9 */
        frame[5] = (uint8_t)plen; frame[6] = (uint8_t)(plen >> 8);
        memcpy(frame + 7, payload, (size_t)plen);
        frame[7 + plen] = 0xAA;                                   /* trailing byte */
        raw_send(frame, 7 + plen + 1);
    }
    NetLive_Pump(&nl, 0);
    check(nl.dispatched == 1 && nl.overlongFrames == 1 &&
          nl.dispatch.stat.health == 777,
          "class-1 overlong frame dispatches once and flags trailing bytes");

    /* ---- bad class byte ---- */
    NetLive_Reset(&nl);
    frame[0] = 5; frame[1] = 0x27;
    raw_send(frame, 2);
    NetLive_Pump(&nl, 0);
    check(nl.badClass == 1 && nl.dispatched == 0, "unknown class byte counted");

    /* ---- max-size bounds (class 0) ---- */
    NetLive_Reset(&nl);
    {
        int max = nl.transport->max_message(nl.transport->ctx);
        uint8_t big[NET_LIVE_MAX_MESSAGE];
        memset(big, 0x35, sizeof big);          /* 0x35 CANCELTRANS has no payload */
        big[0] = 0x35;
        check(NetLive_SendBytes(&nl, big, max - 1, 0) == max,
              "class-0 body at max-1 is accepted");
        check(NetLive_SendBytes(&nl, big, max, 0) == 0,
              "class-0 body at max is rejected");
        check(NetLive_SendBytes(&nl, big, max - NET_LIVE_FRAME_OVERHEAD, 1) == max,
              "class-1 body at max-overhead is accepted");
        check(NetLive_SendBytes(&nl, big, max - NET_LIVE_FRAME_OVERHEAD + 1, 1) == 0,
              "class-1 body one over the frame budget is rejected");
    }

    /* ---- functional near-max round-trip: TEXT with a long string ---- */
    NetLive_Reset(&nl);
    {
        char longtext[1005];
        int i;
        for (i = 0; i < 1000; i++) longtext[i] = 'x';
        longtext[1000] = '\0';
        Msg_Init(&sb, body, sizeof body);
        Msg_WriteByte(&sb, 0x2e);
        Msg_WriteFloat(&sb, 2.0f);
        Msg_WriteByte(&sb, 1);
        Msg_WriteLong(&sb, 0);
        Msg_WriteString(&sb, longtext);
        check(NetLive_Send(&nl, &sb, 0) > 0, "near-max TEXT sent");
        NetLive_Pump(&nl, 0);
        check(nl.dispatched == 1 && nl.dispatch.textSeen == 1 &&
              strlen(nl.dispatch.text) == NET_DISPATCH_TEXT_MAX - 1,
              "near-max TEXT dispatched and truncated to the field bound");
    }

    /* ---- drain several messages in one Pump ---- */
    NetLive_Reset(&nl);
    {
        int i;
        for (i = 0; i < 3; i++) {
            Msg_Init(&sb, body, sizeof body);
            write_statinfo(&sb, 100 + i);
            NetLive_Send(&nl, &sb, 0);
        }
        n = NetLive_Pump(&nl, 0);
        check(n == 3 && nl.dispatched == 3 && nl.dispatch.stat.health == 102,
              "Pump drains three queued messages");
    }

    printf("\nnet_live: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
