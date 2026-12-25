/*
 * net_find.c — datagrams to everybody in the local network, over ENet's sockets, which
 * exist for the desktop (third_party/enet/unix.c) and the 3DS (n3ds/pal_n3ds_net.c).
 *
 * Provenance: original.
 */
#include "pal.h"

#include <string.h>

#include <enet/enet.h>

static enet_uint32 this_machine(void)
{
    static const uint8_t ip[4] = { 127, 0, 0, 1 };
    enet_uint32          host;

    memcpy(&host, ip, 4);
    return host;
}

int PAL_NetFindOpen(int port, int local)
{
    ENetAddress      at;
    const ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    int              ok;

    if (s == ENET_SOCKET_NULL)
        return -1;
    memset(&at, 0, sizeof at);
    at.host = local ? this_machine() : ENET_HOST_ANY;
    at.port = (enet_uint16)port;
    ok = enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1) == 0;
    if (port != 0)                      /* two games on one PC may both listen */
        (void)enet_socket_set_option(s, ENET_SOCKOPT_REUSEADDR, 1);
    if (!local)
        ok = ok && enet_socket_set_option(s, ENET_SOCKOPT_BROADCAST, 1) == 0;
    if (!ok || enet_socket_bind(s, &at) < 0) {
        enet_socket_destroy(s);
        return -1;
    }
    return (int)s;
}

void PAL_NetFindClose(int find)
{
    if (find >= 0)
        enet_socket_destroy((ENetSocket)find);
}

void PAL_NetFindSend(int find, int port, int local, const void *data, int size)
{
    uint8_t     copy[512];              /* ENet's buffer is not const */
    ENetAddress to;
    ENetBuffer  b;
    uint8_t     all[8][4];
    int         i, n;

    if (find < 0 || size <= 0 || (size_t)size > sizeof copy)
        return;
    memcpy(copy, data, (size_t)size);
    memset(&to, 0, sizeof to);
    to.port = (enet_uint16)port;
    b.data = copy;
    b.dataLength = (size_t)size;
    n = local ? 1 : PAL_NetEverybody(all, 8);
    for (i = 0; i < n; i++) {
        to.host = this_machine();
        if (!local)
            memcpy(&to.host, all[i], 4);
        (void)enet_socket_send((ENetSocket)find, &to, &b, 1);
    }
}

int PAL_NetFindReceive(int find, void *data, int cap, uint8_t ip[4])
{
    int k;

    if (find < 0 || cap <= 0)
        return 0;
    for (k = 0; k < 32; k++) {          /* past what is too long, but not for ever */
        ENetAddress from;
        ENetBuffer  b;
        int         n;

        memset(&from, 0, sizeof from);
        b.data = data;
        b.dataLength = (size_t)cap;
        n = enet_socket_receive((ENetSocket)find, &from, &b, 1);
        if (n > 0) {
            memcpy(ip, &from.host, 4);
            return n;
        }
        if (n != -2)
            return 0;
    }
    return 0;
}
