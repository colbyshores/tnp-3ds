/*
 * net_udp_swap_test.c — the transport-swap contract Engine_NetUseUdp relies on,
 * exercised at the NetLive + NetUdp + NetLoopback layer (Engine_NetUseUdp itself
 * is bound to engine static state and is covered end-to-end by the engine smoke
 * `--netudp 0 127.0.0.1:9 --frames 1`).
 *
 * It proves the three things the swap must guarantee (engine_subsystems.c
 * Engine_NetUseUdp):
 *   1. FAILURE KEEPS LOOPBACK — a failed NetUdp_Init leaves the NetLive transport
 *      pointer untouched and the loopback still round-trips.
 *   2. SWAP PRESERVES STATE — re-pointing NetLive at a UDP transport and calling
 *      NetLive_Reset leaves the NetDispatch (and its buffers) intact: a stat
 *      dispatched before the swap is still there after it.
 *   3. SWAPPED TRANSPORT WORKS — a NetLive framed class-1 message crosses a real
 *      UDP socket and dispatches on the peer's NetLive.
 *   4. NO-PEER IS HARMLESS — a UDP NetLive with no registered peer sends nothing
 *      and pumps empty, without blocking.
 *
 * Skips cleanly (exit 0) if a UDP socket cannot be created, so it is inert in a
 * sandbox with no socket permission.
 *
 * Provenance: original.
 */
#include "net/net_live.h"
#include "net/udp_transport.h"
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

static EntityPool        pool_a, pool_b;
static NetEntityBaseline bases_a[ENTITY_MAX_SLOTS];
static NetEntityBaseline bases_b[ENTITY_MAX_SLOTS];

/* Write a minimal STATINFO body (type 0x27, mask 0x1 health, short health). */
static void write_statinfo(SizeBuf *sb, int health)
{
    Msg_WriteByte(sb, 0x27);
    Msg_WriteLong(sb, 0x1);
    Msg_WriteShort(sb, health);
}

/* Pump until at least one message is processed or the retries are spent. UDP
 * loopback delivery is near-instant; the retry is a scheduling safety net and
 * cannot mask a missing frame (it returns whatever the last Pump yielded). */
static int pump_until(NetLive *nl, int want)
{
    int total = 0, i;
    for (i = 0; i < 2000; i++) {
        total += NetLive_Pump(nl, 0);
        if (total >= want)
            return total;
    }
    return total;
}

int main(void)
{
    NetLoopback lb;
    NetLive     nl;
    pal_udp_socket probe;
    SizeBuf       sb;
    uint8_t       body[512];

    /* Skip cleanly if the platform will not give us a socket. */
    if (PAL_UDP_Open(&probe) != PAL_OK) {
        printf("net_udp_swap: SKIP (UDP sockets unavailable)\n");
        return 0;
    }
    PAL_UDP_Close(&probe);

    if (NetLoopback_Init(&lb) == NULL) { printf("loopback init failed\n"); return 1; }
    EntityPool_Init(&pool_a);
    EntityPool_Init(&pool_b);
    if (!NetLive_Init(&nl, &lb.transport, &pool_a, bases_a)) {
        printf("NetLive_Init failed\n");
        return 1;
    }

    /* ---- 1. FAILURE KEEPS LOOPBACK -------------------------------------- */
    {
        NetTransport *before = nl.transport;

        check(NetUdp_Init(NULL, 0) == NULL, "NetUdp_Init(NULL) fails (bad args)");
        /* The swap only re-points on success; a failed init leaves the pointer. */
        check(nl.transport == before, "failed UDP init leaves loopback pointer");

        Msg_Init(&sb, body, sizeof body);
        write_statinfo(&sb, 111);
        check(NetLive_Send(&nl, &sb, 0) > 0, "loopback send after failed swap");
        NetLive_Pump(&nl, 0);
        check(nl.dispatched == 1 && nl.dispatch.stat.health == 111,
              "loopback still round-trips after failed swap");
    }

    /* ---- 2 + 3. SWAP PRESERVES STATE AND THE UDP TRANSPORT WORKS -------- */
    {
        NetUdp ua, ub;
        NetTransport *ta = NetUdp_Init(&ua, 0);
        NetTransport *tb = NetUdp_Init(&ub, 0);
        NetLive nlB;

        check(ta != NULL && tb != NULL, "two UDP endpoints init for swap");
        if (ta == NULL || tb == NULL) {
            printf("\nnet_udp_swap: %d checks, %d failures (swap skipped)\n", checks, failures);
            return failures != 0;
        }

        /* A stat already dispatched on the loopback NetLive (state to preserve). */
        NetLive_Reset(&nl);
        Msg_Init(&sb, body, sizeof body);
        write_statinfo(&sb, 111);
        NetLive_Send(&nl, &sb, 0);
        NetLive_Pump(&nl, 0);
        check(nl.dispatch.stat.health == 111, "pre-swap stat present on NetLive");

        /* Mirror Engine_NetUseUdp: A is local player 1, peer B at slot 0. */
        NetUdp_SetLocalPlayer(&ua, 1);
        NetUdp_SetLocalPlayer(&ub, 0);
        check(NetUdp_AddPeer(&ua, 0, "127.0.0.1", NetUdp_LocalPort(&ub)) == 0,
              "A registers B at peer slot 0");
        check(NetUdp_AddPeer(&ub, 1, "127.0.0.1", NetUdp_LocalPort(&ua)) == 1,
              "B registers A at peer slot 1");

        /* The swap: re-point + endpoints + NetLive_Reset (dispatch/buffers kept). */
        nl.transport = ta;
        nl.from = NetUdp_LocalPlayer(&ua);
        nl.to   = 0;
        NetLive_Reset(&nl);

        check(nl.transport == ta, "NetLive now points at the UDP transport");
        check(nl.dispatch.stat.health == 111,
              "swap + NetLive_Reset preserved the NetDispatch stat");

        /* A real NetLive class-1 frame crosses UDP A->B and dispatches on B. */
        EntityPool_Init(&pool_b);
        check(NetLive_Init(&nlB, tb, &pool_b, bases_b) == 1, "peer NetLive on B");
        nlB.from = NetUdp_LocalPlayer(&ub);
        nlB.to   = 1;

        Msg_Init(&sb, body, sizeof body);
        write_statinfo(&sb, 222);
        check(NetLive_Send(&nl, &sb, 1) > 0, "class-1 STATINFO sent over UDP");
        (void)pump_until(&nlB, 1);
        check(nlB.dispatched == 1 && nlB.lastClass == 1 &&
              nlB.dispatch.stat.health == 222,
              "class-1 frame crossed UDP and dispatched on B");

        /* ---- 4. NO-PEER IS HARMLESS ------------------------------------- */
        {
            NetUdp solo;
            NetTransport *ts = NetUdp_Init(&solo, 0);
            NetLive nlS;
            EntityPool psolo;
            NetEntityBaseline bsolo[ENTITY_MAX_SLOTS];

            check(ts != NULL, "solo UDP endpoint (no peer) init");
            if (ts != NULL) {
                EntityPool_Init(&psolo);
                NetLive_Init(&nlS, ts, &psolo, bsolo);
                nlS.from = NetUdp_LocalPlayer(&solo);
                nlS.to   = 0;                       /* slot 0 has no peer */
                Msg_Init(&sb, body, sizeof body);
                write_statinfo(&sb, 333);
                check(NetLive_Send(&nlS, &sb, 1) == 0,
                      "send to unregistered peer slot is rejected (no peer)");
                check(NetLive_Pump(&nlS, 0) == 0,
                      "no-peer pump is empty (no block)");
                NetUdp_Destroy(&solo);
            }
        }

        NetUdp_Destroy(&ua);
        NetUdp_Destroy(&ub);
    }

    printf("\nnet_udp_swap: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
