/*
 * net_link.c — see net_link.h. ENet 1.3.18, third_party/enet, unmodified; its sockets are the PAL's.
 *
 * Provenance: original.
 */
#include "net/net_link.h"

#include <string.h>

#include <enet/enet.h>

#include "pal.h"

enum {
    CHANNELS = 2, RELIABLE = 0, QUICK = 1,
    SPARE = 8,                          /* places to tell somebody that there is no place, and for those who are leaving */
    HELLO_MOST = 4000,                  /* ms: a stranger who does not go on, or does not take his refusal, keeps a place */
    NEVER = 1 << 30,                    /* ENet's own patience: we count the silence ourselves */
    AGAIN_LEAST = 100, AGAIN_MOST = 800,
    MOST_WAITING = 64 * 1024,           /* bytes, and messages: nobody makes us keep more behind one that is missing. */
    MOST_QUEUED = 1024                  /* ENet counts the bytes only. */
};

_Static_assert(NET_LINK_MESSAGE <= NET_LINK_DATAGRAM - (int)sizeof(ENetProtocolHeader) - (int)sizeof(ENetProtocolSendFragment),
               "ENet would cut a message into pieces, and send those reliably");

static ENetAddress address_of(const uint8_t ip[4], int port)
{
    ENetAddress a;

    memset(&a, 0, sizeof a);
    memcpy(&a.host, ip, 4);             /* network order in memory, as ENet keeps it */
    a.port = (enet_uint16)port;
    return a;
}

static const uint8_t k_this_machine[4] = { 127, 0, 0, 1 };

/* ENet sees a datagram after us: 1 = it does not. Neither side ever sends pieces, plain unreliable or empty messages, or
 * packed datagrams, but ENet would keep them without counting what they cost. */
static int not_ours(ENetHost *h, ENetEvent *event)
{
    const uint8_t *p = h->receivedData, *end = p + h->receivedDataLength;
    unsigned       flags;

    (void)event;
    if (end - p < 2)
        return 1;
    flags = (unsigned)p[0] << 8;
    if ((flags & ENET_PROTOCOL_HEADER_FLAG_COMPRESSED) != 0u)
        return 1;
    p += (flags & ENET_PROTOCOL_HEADER_FLAG_SENT_TIME) != 0u ? 4 : 2;
    while (p < end) {
        const unsigned command = p[0] & ENET_PROTOCOL_COMMAND_MASK;
        const size_t   size = command < ENET_PROTOCOL_COMMAND_COUNT ? enet_protocol_command_size(p[0]) : 0u;
        size_t         data = 0u;

        if (size == 0u || (size_t)(end - p) < size || command == ENET_PROTOCOL_COMMAND_SEND_FRAGMENT ||
            command == ENET_PROTOCOL_COMMAND_SEND_UNRELIABLE_FRAGMENT || command == ENET_PROTOCOL_COMMAND_SEND_UNRELIABLE)
            return 1;
        if (command == ENET_PROTOCOL_COMMAND_SEND_RELIABLE || command == ENET_PROTOCOL_COMMAND_SEND_UNSEQUENCED) {
            data = (size_t)p[size - 2u] << 8 | p[size - 1u];    /* its length is the last member of both */
            if (data == 0u)
                return 1;
        }
        if ((size_t)(end - p) - size < data)
            return 1;
        p += size + data;
    }
    return 0;
}

static int open_link(NetLink *l, const ENetAddress *at, int places, int peers)
{
    memset(l, 0, sizeof *l);
    l->host = enet_host_create(at, (size_t)places, CHANNELS, 0, 0);
    if (l->host == NULL)
        return 0;
    l->host->mtu = NET_LINK_DATAGRAM;
    l->host->maximumPacketSize = NET_LINK_MESSAGE;
    l->host->maximumWaitingData = MOST_WAITING;
    l->host->intercept = not_ours;
    l->peers = peers;
    l->silence = NET_LINK_SILENCE;
    return 1;
}

int NetLink_Host(NetLink *l, int port, int local)
{
    ENetAddress at = address_of(k_this_machine, port != 0 ? port : NET_LINK_PORT);

    if (!local)
        at.host = ENET_HOST_ANY;
    return open_link(l, &at, NET_LINK_PEERS + SPARE, NET_LINK_PEERS);
}

/* Both sides compare these numbers while they connect. ENet drops unreliable messages by itself when the round trip
 * varies; the states must keep their beat instead. It also gives up when one message was lost several times over,
 * which a bad radio does every few minutes. */
static void set_up(ENetPeer *p)
{
    enet_peer_throttle_configure(p, ENET_PEER_PACKET_THROTTLE_INTERVAL, ENET_PEER_PACKET_THROTTLE_SCALE, 0);
    enet_peer_timeout(p, NEVER, NEVER, NEVER);
}

int NetLink_Join(NetLink *l, const uint8_t ip[4], int port, int local)
{
    static const uint8_t any[4];
    /* Bound at once, to any free port: a 3DS does not do that by itself with the first datagram. */
    const ENetAddress own = address_of(local ? k_this_machine : any, 0), to = address_of(ip, port != 0 ? port : NET_LINK_PORT);

    memset(l, 0, sizeof *l);
    if ((local && ip[0] != 127) || !open_link(l, &own, 1, 1))
        return 0;
    l->peer[0] = enet_host_connect(l->host, &to, CHANNELS, NET_LINK_PROTOCOL);
    if (l->peer[0] == NULL) {
        NetLink_Close(l, NET_LINK_LEFT);
        return 0;
    }
    l->joining = 1;
    l->since[0] = enet_time_get();
    return 1;
}

static int there(const NetLink *l, int peer) { return l->host != NULL && peer >= 0 && peer < l->peers && l->peer[peer] != NULL; }

int NetLink_IsThere(const NetLink *l, int peer) { return there(l, peer) && !l->joining; }

void NetLink_Drop(NetLink *l, int peer, uint32_t reason)
{
    if (!there(l, peer))
        return;
    enet_peer_timeout(l->peer[peer], 0, 0, 0);      /* ENet's usual patience: the place is needed again */
    enet_peer_disconnect_later(l->peer[peer], reason);
    l->peer[peer] = NULL;
    l->joining = 0;
}

void NetLink_Close(NetLink *l, uint32_t reason)
{
    int i;

    if (l->host == NULL)
        return;
    enet_host_flush(l->host);
    for (i = 0; i < l->peers; i++)
        if (l->peer[i] != NULL)
            enet_peer_disconnect_now(l->peer[i], reason);
    enet_host_destroy(l->host);
    memset(l, 0, sizeof *l);
}

int NetLink_Send(NetLink *l, int peer, const void *data, int size, int reliable)
{
    ENetPacket *packet;

    if (!NetLink_IsThere(l, peer) || size <= 0 || size > NET_LINK_MESSAGE)
        return 0;
    packet = enet_packet_create(data, (size_t)size, reliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNSEQUENCED);
    if (packet == NULL)
        return 0;
    if (enet_peer_send(l->peer[peer], reliable ? RELIABLE : QUICK, packet) < 0) {
        enet_packet_destroy(packet);
        return 0;
    }
    return 1;
}

/* ENet waits twice as long after each lost copy of a message, and all later ones wait behind it: at 15 % loss that is ten
 * seconds and more now and then. Our few small messages may as well be repeated at an even pace. */
static void hurry(ENetPeer *p)
{
    const enet_uint32 trip = 2 * p->roundTripTime;
    const enet_uint32 most = trip < AGAIN_LEAST ? AGAIN_LEAST : trip > AGAIN_MOST ? AGAIN_MOST : trip;
    ENetListIterator  i;

    for (i = enet_list_begin(&p->sentReliableCommands); i != enet_list_end(&p->sentReliableCommands); i = enet_list_next(i)) {
        ENetOutgoingCommand *c = (ENetOutgoingCommand *)(void *)i;

        if (c->roundTripTimeout <= most)
            continue;
        c->roundTripTimeout = most;
        if (i == enet_list_begin(&p->sentReliableCommands))
            p->nextTimeout = c->sentTime + most;
    }
}

void NetLink_Flush(NetLink *l)
{
    int i;

    if (l->host == NULL)
        return;
    for (i = 0; i < l->peers; i++)
        if (NetLink_IsThere(l, i))
            hurry(l->peer[i]);
    enet_host_flush(l->host);
}

/* The number of the peer, or -1: refused, or dropped and still leaving. */
static int number_of(const NetLink *l, const ENetPeer *p)
{
    int i;

    for (i = 0; i < l->peers && l->peer[i] != p; i++) ;
    return i < l->peers ? i : -1;
}

static void refuse(ENetPeer *p, uint32_t reason)
{
    enet_peer_timeout(p, 1, HELLO_MOST, HELLO_MOST);
    enet_peer_disconnect(p, reason);
}

/* Strangers who only knock are gone after HELLO_MOST; who sends a lot behind a message that never comes goes at once. */
static void watch(NetLink *l)
{
    size_t i, k;

    for (i = 0; i < l->host->peerCount; i++) {
        ENetPeer *p = &l->host->peers[i];

        if (p->state == ENET_PEER_STATE_ACKNOWLEDGING_CONNECT && p->timeoutMaximum != HELLO_MOST)
            enet_peer_timeout(p, 1, HELLO_MOST, HELLO_MOST);
        for (k = 0; p->state == ENET_PEER_STATE_CONNECTED && k < p->channelCount; k++)
            if (p->totalWaitingData > MOST_QUEUED && enet_list_size(&p->channels[k].incomingReliableCommands) > MOST_QUEUED)
                enet_peer_timeout(p, 1, 1, 1), p->lastReceiveTime = enet_time_get() - (uint32_t)l->silence;
    }
}

/* Whoever connected gets a number, or is told why not. */
static int welcome(NetLink *l, const ENetEvent *e)
{
    int i = number_of(l, e->peer);

    if (i < 0) {
        for (i = 0; i < l->peers && l->peer[i] != NULL; i++) ;
        if (e->data != NET_LINK_PROTOCOL || i == l->peers) {
            refuse(e->peer, e->data != NET_LINK_PROTOCOL ? NET_LINK_VERSION : NET_LINK_FULL);
            return -1;
        }
        l->peer[i] = e->peer;
    }
    l->joining = 0;
    l->since[i] = enet_time_get();
    set_up(e->peer);
    return i;
}

/* Nobody else counts the time since the last word; ENet asks for one twice a second. */
static int silent(NetLink *l)
{
    const uint32_t now = enet_time_get();
    int            i;

    for (i = 0; i < l->peers; i++) {
        const int      most = l->joining && l->silence > NET_LINK_PATIENCE ? NET_LINK_PATIENCE : l->silence;
        const uint32_t met = now - l->since[i], word = l->peer[i] != NULL ? now - l->peer[i]->lastReceiveTime : 0u;

        /* Who joins has no word that counts before the welcome. */
        if (l->peer[i] == NULL || met < (uint32_t)most ||
            (!l->joining && l->peer[i]->lastReceiveTime != 0u && word < (uint32_t)most))
            continue;
        enet_peer_disconnect_now(l->peer[i], NET_LINK_SILENT);
        l->peer[i] = NULL;
        l->joining = 0;
        return i;
    }
    return -1;
}

NetLinkHappening NetLink_Next(NetLink *l, int *peer)
{
    ENetEvent e;

    *peer = -1;
    while (l->host != NULL && enet_host_service(l->host, &e, 0) > 0) {
        if (e.type == ENET_EVENT_TYPE_CONNECT) {
            if ((*peer = welcome(l, &e)) >= 0)
                return NET_LINK_MET;
        } else if (e.type == ENET_EVENT_TYPE_DISCONNECT) {
            if ((*peer = number_of(l, e.peer)) < 0)
                continue;
            l->peer[*peer] = NULL;
            l->joining = 0;
            l->reason = e.data;
            return NET_LINK_GONE;
        } else if (e.type == ENET_EVENT_TYPE_RECEIVE) {
            const size_t size = e.packet->dataLength;
            const int    from = number_of(l, e.peer);

            if (from >= 0 && size > 0u && size <= sizeof l->data)
                memcpy(l->data, e.packet->data, size);
            enet_packet_destroy(e.packet);
            if (from < 0 || size == 0u || size > sizeof l->data)
                continue;
            l->size = (int)size;
            *peer = from;
            return NET_LINK_DATA;
        }
    }
    if (l->host != NULL)
        watch(l);
    if (l->host != NULL && (*peer = silent(l)) >= 0) {
        l->reason = NET_LINK_SILENT;
        return NET_LINK_GONE;
    }
    return NET_LINK_NOTHING;
}

int NetLink_RoundTrip(const NetLink *l, int peer) { return NetLink_IsThere(l, peer) ? (int)l->peer[peer]->roundTripTime : 0; }

int NetLink_Address(const NetLink *l, int peer, uint8_t ip[4])
{
    if (!NetLink_IsThere(l, peer))
        return 0;
    memcpy(ip, &l->peer[peer]->address.host, 4);
    return 1;
}

int NetLink_Totals(const NetLink *l, uint32_t out[4])
{
    memset(out, 0, 4u * sizeof *out);
    if (l->host == NULL)
        return 0;
    out[0] = l->host->totalSentData;
    out[1] = l->host->totalReceivedData;
    out[2] = l->host->totalSentPackets;
    out[3] = l->host->totalReceivedPackets;
    return 1;
}

/* ---- finding a game ------------------------------------------------------------- */

int  NetFind_Open(int listen, int port, int local) { return PAL_NetFindOpen(listen ? (port != 0 ? port : NET_FIND_PORT) : 0, local); }
void NetFind_Close(int find) { PAL_NetFindClose(find); }

void NetFind_Announce(int find, int port, int local, const void *data, int size)
{
    if (size > 0 && size <= NET_FIND_MESSAGE)
        PAL_NetFindSend(find, port != 0 ? port : NET_FIND_PORT, local, data, size);
}

int NetFind_Next(int find, void *data, int cap, uint8_t ip[4]) { return PAL_NetFindReceive(find, data, cap, ip); }
