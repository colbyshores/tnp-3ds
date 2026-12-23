/*
 * udp_transport.h — a real peer transport driver over the PAL UDP seam
 * (netcode.md §4). This is an explicitly disclosed PORT DECISION: the original
 * reached the wire through DirectPlay service providers (netcode.md §4.2), and
 * DirectPlay is unavailable on the Linux target, so a plain BSD-socket UDP
 * driver replaces it behind the same 18-slot NetTransport vtable.
 *
 * WHAT THIS DRIVER IS
 *   A thin datagram transport: it owns one caller-owned UDP socket (opened and
 *   bound through the PAL seam, pal.h §8b) and a player-id -> peer-address
 *   table. A datagram payload is exactly the NetLive class frame the layer above
 *   built (net_live.h): class 0 {0, type, ...}, class 1 {1, seq, len, ...}, or
 *   the class-2 ack {2, ack_seq}. The driver copies bytes to/from the socket and
 *   maps the source address to a player id; it does NOT parse the class byte.
 *
 * WHAT THIS DRIVER IS NOT (disclosed)
 *   - No retransmit / no reliability. Slot 2's `reliable` flag is ignored and
 *     can_send() returns 0, so NetReliable (net/reliable.c) takes the
 *     APPLICATION-reliable path (class-1 framing + resend queue) instead of a
 *     driver-reliable shortcut. Retransmit is the app layer's job (netcode §5).
 *   - No DirectPlay session model. UDP is connectionless, so a "player" is keyed
 *     by its source (IPv4 host:port). PORT DECISION: the port->player mapping is
 *     the driver's answer to DirectPlay's player handles — a source address we
 *     have seen is that player's id; an unseen source is auto-assigned the first
 *     free slot on receipt. receive() reports `from` as that mapped id and `to`
 *     as this endpoint's local player id.
 *   - No fragmentation. max_message() is 1024 (the DirectPlay clamp, §4 slot 6 /
 *     §9.2); a larger send is rejected, matching the current no-fragmentation
 *     behaviour (§9 hazard 2).
 *
 * The driver is NOT wired into the engine frame loop. NetUdp_Init is the factory
 * the coordinator can call to obtain a live NetTransport.
 *
 * Provenance: original (port decision).
 */
#ifndef TNP_UDP_TRANSPORT_H
#define TNP_UDP_TRANSPORT_H

#include "net/transport.h"
#include "pal.h"

/* 33-slot player table (netcode.md §5: the 33x33 sequence matrix). */
#define NET_UDP_MAX_PLAYERS 33
/* DirectPlay max-message clamp (netcode.md §4 slot 6, §9.2). */
#define NET_UDP_MAX_MESSAGE 1024

typedef struct NetUdpPeer {
    int          used;
    pal_udp_addr addr;
} NetUdpPeer;

typedef struct NetUdp {
    pal_udp_socket sock;                 /* caller-owned, opened+bound by Init  */
    int            local_port;           /* bound port (ephemeral resolved)     */
    int            local_player;         /* the `to` reported on receive        */
    int            connected;
    int            host;                 /* 1 = created a session, 0 = joined   */
    const char    *session_name;
    NetUdpPeer     peers[NET_UDP_MAX_PLAYERS];
    NetTransport   transport;            /* the vtable handed to callers        */
} NetUdp;

/*
 * Factory. Fill caller-owned `u`, open a non-blocking UDP socket and bind it to
 * `port` (0 = ephemeral). Wire the NetTransport vtable and return &u->transport,
 * or NULL on bad args or if the socket could not be created/bound (the caller
 * then skips, e.g. a sandbox with no socket permission). The returned pointer
 * stays valid for the lifetime of `u`.
 */
NetTransport *NetUdp_Init(NetUdp *u, int port);

/* Close the socket and clear the player table. Does not free `u` (caller-owned). */
void NetUdp_Destroy(NetUdp *u);

/*
 * Register player id `player` at `host`:`port` so send(from, player, ...) can
 * reach it. Pre-registering both endpoints makes the receive-side from/to
 * mapping deterministic (an incoming source matches the pre-assigned id instead
 * of being auto-assigned). Returns `player`, or -1 on bad args.
 */
int NetUdp_AddPeer(NetUdp *u, int player, const char *host, int port);

/* The bound local port (after NetUdp_Init). */
int NetUdp_LocalPort(const NetUdp *u);

/* The local player id this endpoint reports as `to` on receive (default 1). */
int NetUdp_LocalPlayer(const NetUdp *u);

/* Override the local player id used as `to` on receive. */
void NetUdp_SetLocalPlayer(NetUdp *u, int player);

#endif /* TNP_UDP_TRANSPORT_H */
