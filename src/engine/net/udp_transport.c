/*
 * udp_transport.c — the UDP NetTransport driver over the PAL seam. See
 * udp_transport.h for the disclosed port decisions (DirectPlay replacement,
 * port->player mapping, no retransmit, no fragmentation).
 *
 * The engine object references only PAL_UDP_* (a PAL_ symbol) and libc
 * memcpy/memset — never a socket call — so `make boundary` stays clean.
 *
 * Provenance: original (port decision).
 */
#include "net/udp_transport.h"

#include <string.h>

typedef NetUdp udp_ctx;

/* Map a received source address to a player id: reuse an existing slot, else
 * take the first free one (the port->player decision). */
static int peer_lookup_by_addr(udp_ctx *c, const pal_udp_addr *a)
{
    int i;
    for (i = 0; i < NET_UDP_MAX_PLAYERS; i++)
        if (c->peers[i].used && PAL_UDP_AddrEqual(&c->peers[i].addr, a))
            return i;
    return -1;
}

static int peer_assign(udp_ctx *c, const pal_udp_addr *a)
{
    int i = peer_lookup_by_addr(c, a);
    if (i >= 0)
        return i;
    for (i = 0; i < NET_UDP_MAX_PLAYERS; i++) {
        if (!c->peers[i].used) {
            c->peers[i].used = 1;
            c->peers[i].addr = *a;
            return i;
        }
    }
    return -1;                       /* table full: caller drops the datagram */
}

/* ---- vtable slots (netcode.md §4) ---- */

static int u_init(void *ctx)
{
    udp_ctx *c = (udp_ctx *)ctx;
    if (c == NULL)
        return 0;
    c->connected = (c->sock.fd >= 0);
    return c->connected;
}

static void u_close(void *ctx)
{
    udp_ctx *c = (udp_ctx *)ctx;
    if (c == NULL)
        return;
    PAL_UDP_Close(&c->sock);
    c->connected = 0;
    memset(c->peers, 0, sizeof c->peers);
}

static int u_send(void *ctx, int from, int to, const void *data, int len,
                  int reliable)
{
    udp_ctx *c = (udp_ctx *)ctx;
    (void)from;
    (void)reliable;                  /* reliability is the app layer (netcode §5) */
    if (c == NULL || data == NULL || len <= 0 || len > NET_UDP_MAX_MESSAGE)
        return 0;
    if (c->sock.fd < 0)
        return 0;
    if (to < 0 || to >= NET_UDP_MAX_PLAYERS || !c->peers[to].used)
        return 0;
    return PAL_UDP_Send(&c->sock, data, len, &c->peers[to].addr) > 0 ? 1 : 0;
}

static int u_receive(void *ctx, int *from, int *to, void *data, int cap)
{
    udp_ctx *c = (udp_ctx *)ctx;
    pal_udp_addr src;
    int n, id;

    if (c == NULL)
        return 0;
    if (from != NULL) *from = -1;
    if (to   != NULL) *to   = -1;
    if (c->sock.fd < 0 || data == NULL || cap <= 0)
        return 0;
    if (cap > PAL_UDP_MAX_DATAGRAM)
        cap = PAL_UDP_MAX_DATAGRAM;
    n = PAL_UDP_Recv(&c->sock, data, cap, &src);
    if (n == 0)
        return 0;                    /* empty (EWOULDBLOCK) */
    if (n < 0)
        return -1;                   /* real socket error */
    id = peer_assign(c, &src);       /* port->player mapping */
    if (id < 0)
        return 0;                    /* table full: drop */
    if (from != NULL) *from = id;
    if (to   != NULL) *to   = c->local_player;
    return n;
}

static int u_can_send(void *ctx)
{
    /* 0: this driver offers no driver-level reliability, so NetReliable takes
     * the application-reliable path (class-1 framing + resend). netcode §5. */
    (void)ctx;
    return 0;
}
static int u_connected(void *ctx) { return ctx != NULL && ((udp_ctx *)ctx)->connected; }
static int u_max(void *ctx)       { (void)ctx; return NET_UDP_MAX_MESSAGE; }
static int u_timeout(void *ctx)   { (void)ctx; return 1000; }
static int u_protocols(void *ctx) { (void)ctx; return 1; }
static int u_open(void *ctx, int index) { (void)ctx; return index == 0; }
static void u_closep(void *ctx)   { (void)ctx; }

static const char *u_name(void *ctx)
{
    udp_ctx *c = (udp_ctx *)ctx;
    if (c != NULL && c->session_name != NULL)
        return c->session_name;
    return "udp";
}

static int u_create(void *ctx)
{
    udp_ctx *c = (udp_ctx *)ctx;
    if (c == NULL)
        return 0;
    c->host = 1;
    c->connected = (c->sock.fd >= 0);
    c->session_name = "udp host";
    return c->connected;
}

static int u_join(void *ctx, const char *name)
{
    udp_ctx *c = (udp_ctx *)ctx;
    if (c == NULL || name == NULL)
        return 0;
    c->host = 0;
    c->connected = (c->sock.fd >= 0);
    c->session_name = name;
    return c->connected;
}

static void u_leave(void *ctx)
{
    if (ctx != NULL) {
        ((udp_ctx *)ctx)->host = 0;
        ((udp_ctx *)ctx)->connected = 0;
    }
}

static int u_addplayer(void *ctx, int event, int is_server)
{
    (void)ctx; (void)event; (void)is_server;
    return 1;
}
static void u_flush(void *ctx) { (void)ctx; }
static void u_reset(void *ctx)
{
    if (ctx != NULL)
        memset(((udp_ctx *)ctx)->peers, 0, sizeof(((udp_ctx *)ctx)->peers));
}

NetTransport *NetUdp_Init(NetUdp *u, int port)
{
    NetTransport *t;
    int bound_port = 0;

    if (u == NULL)
        return NULL;
    memset(u, 0, sizeof *u);
    u->sock.fd = -1;
    u->local_player = 1;
    if (PAL_UDP_Open(&u->sock) != PAL_OK)
        return NULL;
    if (PAL_UDP_Bind(&u->sock, port, &bound_port) != PAL_OK) {
        PAL_UDP_Close(&u->sock);
        return NULL;
    }
    u->local_port = bound_port;
    u->connected  = 1;

    t = &u->transport;
    t->ctx            = u;
    t->init           = u_init;
    t->close          = u_close;
    t->send           = u_send;
    t->receive        = u_receive;
    t->can_send       = u_can_send;
    t->is_connected   = u_connected;
    t->max_message    = u_max;
    t->timeout_ms     = u_timeout;
    t->protocol_count = u_protocols;
    t->open_protocol  = u_open;
    t->close_protocol = u_closep;
    t->session_name   = u_name;
    t->create_session = u_create;
    t->join_session   = u_join;
    t->leave_session  = u_leave;
    t->add_player     = u_addplayer;
    t->flush_outgoing = u_flush;
    t->reset_players  = u_reset;
    return t;
}

void NetUdp_Destroy(NetUdp *u)
{
    if (u == NULL)
        return;
    PAL_UDP_Close(&u->sock);
    memset(u, 0, sizeof *u);
    u->sock.fd = -1;
}

int NetUdp_AddPeer(NetUdp *u, int player, const char *host, int port)
{
    if (u == NULL || host == NULL || player < 0 || player >= NET_UDP_MAX_PLAYERS)
        return -1;
    if (PAL_UDP_SetAddr(&u->peers[player].addr, host, port) != PAL_OK)
        return -1;
    u->peers[player].used = 1;
    return player;
}

int NetUdp_LocalPort(const NetUdp *u)
{
    return u != NULL ? u->local_port : -1;
}

int NetUdp_LocalPlayer(const NetUdp *u)
{
    return u != NULL ? u->local_player : -1;
}

void NetUdp_SetLocalPlayer(NetUdp *u, int player)
{
    if (u != NULL && player >= 0 && player < NET_UDP_MAX_PLAYERS)
        u->local_player = player;
}
