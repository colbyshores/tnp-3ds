/*
 * pal_netif.c — the network of a network game on the desktop: ENet's own unix.c has the
 * sockets, so only the clock is started here and the machine's address found.
 *
 * Provenance: original.
 */
#include "pal.h"

#include <string.h>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

#include <enet/enet.h>

int PAL_NetStart(void)
{
    static int started;                 /* once for the program: it sets the clock */

    if (!started)
        started = enet_initialize() == 0;
    return started;
}

void PAL_NetStop(void) { }

/* The desktop's game does not update itself. */
pal_update PAL_Update(void)      { return (pal_update){ PAL_UPDATE_NONE, 0 }; }
void PAL_UpdateCheck(void)       { }
void PAL_UpdateInstall(void)     { }
void PAL_UpdateCancel(void)      { }
void PAL_UpdateRestart(void)     { }
void PAL_UpdateDrop(void)        { }
unsigned PAL_UpdateButtons(void) { return 0u; }

/* The first interface that is up and not the loopback. Only looks; sends nothing. */
int PAL_NetAddress(uint8_t ip[4])
{
    struct ifaddrs       *all;
    const struct ifaddrs *i;
    int                   found = 0;

    memset(ip, 0, 4);
    if (getifaddrs(&all) != 0)
        return 0;
    for (i = all; i != NULL && !found; i = i->ifa_next) {
        if (i->ifa_addr == NULL || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_UP) == 0u ||
            (i->ifa_flags & IFF_LOOPBACK) != 0u)
            continue;
        memcpy(ip, &((const struct sockaddr_in *)(const void *)i->ifa_addr)->sin_addr.s_addr, 4);
        found = 1;
    }
    freeifaddrs(all);
    return found;
}

int PAL_NetEverybody(uint8_t ip[][4], int max)
{
    struct ifaddrs       *all;
    const struct ifaddrs *i;
    int                   n = 0;

    if (getifaddrs(&all) != 0)
        return 0;
    for (i = all; i != NULL && n < max; i = i->ifa_next)
        if (i->ifa_addr != NULL && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) != 0u &&
            (i->ifa_flags & IFF_LOOPBACK) == 0u && (i->ifa_flags & IFF_BROADCAST) != 0u && i->ifa_broadaddr != NULL)
            memcpy(ip[n++], &((const struct sockaddr_in *)(const void *)i->ifa_broadaddr)->sin_addr.s_addr, 4);
    freeifaddrs(all);
    return n;
}
