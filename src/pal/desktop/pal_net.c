/*
 * pal_net.c — desktop transport backend (BSD UDP sockets).
 *
 * Implements the 18-slot transport vtable (netcode.md §4) over UDP. This is the
 * port seam: the original had three interchangeable drivers (DirectPlay, VCR,
 * loopback) behind the same 18 slots, and "a 3DS driver implements the same 18
 * slots and nothing above it changes" (netcode §9). The Huffman coder, reliable
 * layer, entity delta and message taxonomy are engine-side (netcode §3/§5/§6/§7)
 * and are NOT here.
 *
 * The DirectPlay session model does not map 1:1 onto UDP, so this driver gives
 * each player id a sockaddr and does plain datagram send/receive. It is a real,
 * linkable transport skeleton, not a faithful DirectPlay emulation.
 *
 * Provenance: GPL-derived names and roles (hexen2, see src/pal/README.md); original code.
 */
#include "pal.h"

#include <string.h>
#include <stdlib.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define PAL_NET_MAXPLAYERS 33   /* 33-slot player table (netcode §5) */
#define PAL_NET_MTU        1024 /* DP max message clamp (netcode §4 slot 6, §9.2) */

typedef struct {
    int used;
    struct sockaddr_in addr;
} pal_peer;

static struct {
    int sock;
    int port;
    int connected;
    int host;
    pal_peer peers[PAL_NET_MAXPLAYERS];
    uint8_t rxbuf[PAL_NET_MTU];
    int rxlen;
    int rxfrom;
    const char *session_name;
    int inited;
} net;

static int peer_lookup_by_addr(const struct sockaddr_in *a)
{
    for (int i = 0; i < PAL_NET_MAXPLAYERS; i++)
        if (net.peers[i].used &&
            net.peers[i].addr.sin_addr.s_addr == a->sin_addr.s_addr &&
            net.peers[i].addr.sin_port == a->sin_port)
            return i;
    return -1;
}

static int peer_assign(const struct sockaddr_in *a)
{
    int i = peer_lookup_by_addr(a);
    if (i >= 0)
        return i;
    for (i = 0; i < PAL_NET_MAXPLAYERS; i++)
        if (!net.peers[i].used) {
            net.peers[i].used = 1;
            net.peers[i].addr = *a;
            return i;
        }
    return -1;
}

/* ---- vtable slots (netcode.md §4) ---- */

static int t_Init(void)
{
    net.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (net.sock < 0)
        return 0;
    int flags = fcntl(net.sock, F_GETFL, 0);
    fcntl(net.sock, F_SETFL, flags | O_NONBLOCK);
    struct sockaddr_in s;
    memset(&s, 0, sizeof(s));
    s.sin_family = AF_INET;
    s.sin_addr.s_addr = INADDR_ANY;
    s.sin_port = htons((uint16_t)net.port);
    if (bind(net.sock, (struct sockaddr *)&s, sizeof(s)) != 0)
        return 0;
    net.connected = 1;
    return 1;
}

static void t_Close(void)
{
    if (net.sock >= 0) {
        close(net.sock);
        net.sock = -1;
    }
    net.connected = 0;
    memset(net.peers, 0, sizeof(net.peers));
}

static int t_Send(int from, int to, const uint8_t *data, int len, int reliable)
{
    (void)from; (void)reliable; /* reliability is the engine's reliable layer (netcode §5) */
    if (net.sock < 0 || to < 0 || to >= PAL_NET_MAXPLAYERS || !net.peers[to].used)
        return 0;
    if (len > PAL_NET_MTU)
        len = PAL_NET_MTU;
    ssize_t n = sendto(net.sock, data, (size_t)len, 0,
                       (struct sockaddr *)&net.peers[to].addr, sizeof(net.peers[to].addr));
    return n > 0 ? 1 : 0;
}

static int t_Receive(int *from, const uint8_t **data, int *len)
{
    if (net.sock < 0)
        return 0;
    struct sockaddr_in a;
    socklen_t alen = sizeof(a);
    ssize_t n = recvfrom(net.sock, net.rxbuf, sizeof(net.rxbuf), 0,
                         (struct sockaddr *)&a, &alen);
    if (n <= 0)
        return 0; /* empty */
    int id = peer_assign(&a);
    if (id < 0)
        return 0;
    if (from) *from = id;
    if (data) *data = net.rxbuf;
    if (len)  *len = (int)n;
    return 1; /* message */
}

static int t_CanSend(void)      { return net.sock >= 0 ? 1 : 0; }
static int t_IsConnected(void)  { return net.connected; }
static int t_MaxMessage(void)   { return PAL_NET_MTU; }
static int t_TimeoutMs(void)    { return 1000; }
static int t_ProtoCount(void)   { return 1; }

static int t_OpenProtocol(int index) { (void)index; return net.sock >= 0 ? 1 : 0; }
static void t_CloseProtocol(void)    {}

static const char *t_SessionName(void) { return net.session_name ? net.session_name : "udp session"; }

static int t_CreateSession(void)
{
    net.host = 1;
    net.session_name = "udp host";
    return 1;
}

static int t_JoinSession(const char *name)
{
    /* name is "host[:port]" for the UDP driver. */
    if (!name)
        return 0;
    char host[256];
    strncpy(host, name, sizeof(host) - 1);
    host[sizeof(host) - 1] = 0;
    char *colon = strrchr(host, ':');
    int port = net.port;
    if (colon) {
        *colon = 0;
        port = atoi(colon + 1);
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &a.sin_addr) != 1)
        return 0;
    int id = peer_assign(&a);
    net.session_name = name;
    return id >= 0 ? 1 : 0;
}

static void t_LeaveSession(void) { net.host = 0; }
static void t_AddPlayer(void *event, int isServer) { (void)event; (void)isServer; }
static void t_FlushOutgoing(void) {}
static void t_ResetPlayers(void) { memset(net.peers, 0, sizeof(net.peers)); }

static const pal_transport_t udp_transport = {
    "UDP",
    t_Init, t_Close, t_Send, t_Receive, t_CanSend, t_IsConnected,
    t_MaxMessage, t_TimeoutMs, t_ProtoCount, t_OpenProtocol, t_CloseProtocol,
    t_SessionName, t_CreateSession, t_JoinSession, t_LeaveSession,
    t_AddPlayer, t_FlushOutgoing, t_ResetPlayers
};

pal_result PAL_Net_Init(int port)
{
    memset(&net, 0, sizeof(net));
    net.sock = -1;
    net.port = port > 0 ? port : 26000;
    return PAL_OK;
}

void PAL_Net_Shutdown(void)
{
    if (net.sock >= 0) {
        close(net.sock);
        net.sock = -1;
    }
    net.inited = 0;
}

const pal_transport_t *PAL_Net_Transport(void)
{
    return &udp_transport;
}
