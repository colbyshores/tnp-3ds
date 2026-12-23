/*
 * pal_udp.c — raw UDP datagram seam (pal.h §8b).
 *
 * The platform half of the DirectPlay-replacement transport: a caller-owned,
 * non-blocking BSD UDP socket with an opaque IPv4 address. This is the ONLY
 * place in the PAL that names <sys/socket.h>; the engine driver above it
 * (src/engine/net/udp_transport.c) sees only pal_udp_socket / pal_udp_addr and
 * the PAL_UDP_* entry points, so no platform header reaches the engine core
 * (PROJECT-SPEC §3.4).
 *
 * POSIX/Linux only. No global socket: every handle is the caller's, so several
 * endpoints coexist in one process (the two-endpoint localhost test).
 *
 * Provenance: original.
 */
#include "pal.h"

#include <stdalign.h>
#include <string.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

/* The caller-owned opaque address must be able to hold a sockaddr_in without a
 * platform header leaking through pal.h. Checked at compile time. */
_Static_assert(sizeof(struct sockaddr_in) <= sizeof(pal_udp_addr),
               "pal_udp_addr storage too small for sockaddr_in");
_Static_assert(alignof(pal_udp_addr) >= alignof(struct sockaddr_in),
               "pal_udp_addr under-aligned for sockaddr_in");

static struct sockaddr_in *udp_in(pal_udp_addr *a)
{
    return (struct sockaddr_in *)(void *)a->storage;
}

static const struct sockaddr_in *udp_in_c(const pal_udp_addr *a)
{
    return (const struct sockaddr_in *)(const void *)a->storage;
}

pal_result PAL_UDP_Open(pal_udp_socket *sock)
{
    int fd, flags;

    if (sock == NULL)
        return PAL_ERROR;
    sock->fd = -1;
    sock->bound = 0;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return PAL_ERROR;
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd);
        return PAL_ERROR;            /* non-blocking contract is mandatory */
    }
    sock->fd = fd;
    return PAL_OK;
}

pal_result PAL_UDP_Bind(pal_udp_socket *sock, int port, int *outPort)
{
    struct sockaddr_in s;
    socklen_t slen;

    if (sock == NULL || sock->fd < 0)
        return PAL_NOTREADY;
    memset(&s, 0, sizeof s);
    s.sin_family = AF_INET;
    s.sin_addr.s_addr = htonl(INADDR_ANY);
    s.sin_port = htons((uint16_t)port);
    if (bind(sock->fd, (struct sockaddr *)&s, sizeof s) != 0)
        return PAL_ERROR;
    /* Report the real bound port so an ephemeral (port 0) bind is discoverable. */
    memset(&s, 0, sizeof s);
    slen = sizeof s;
    if (getsockname(sock->fd, (struct sockaddr *)&s, &slen) != 0)
        return PAL_ERROR;             /* bind without a real port is unusable */
    sock->bound = 1;
    if (outPort != NULL)
        *outPort = (int)ntohs(s.sin_port);
    return PAL_OK;
}

void PAL_UDP_Close(pal_udp_socket *sock)
{
    if (sock == NULL)
        return;
    if (sock->fd >= 0) {
        close(sock->fd);
        sock->fd = -1;
    }
    sock->bound = 0;
}

int PAL_UDP_Send(pal_udp_socket *sock, const void *data, int len,
                 const pal_udp_addr *to)
{
    ssize_t n;

    if (sock == NULL || sock->fd < 0 || data == NULL || to == NULL)
        return PAL_ERROR;
    if (len <= 0 || len > PAL_UDP_MAX_DATAGRAM)
        return PAL_ERROR;
    n = sendto(sock->fd, data, (size_t)len, 0,
               (const struct sockaddr *)udp_in_c(to),
               (socklen_t)sizeof(struct sockaddr_in));
    if (n < 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)
            return 0;
        return PAL_ERROR;
    }
    return (int)n;
}

int PAL_UDP_Recv(pal_udp_socket *sock, void *data, int cap, pal_udp_addr *from)
{
    struct sockaddr_in a;
    socklen_t alen = sizeof a;
    ssize_t n;

    if (sock == NULL || sock->fd < 0 || data == NULL || cap <= 0)
        return PAL_ERROR;
    memset(&a, 0, sizeof a);
    n = recvfrom(sock->fd, data, (size_t)cap, MSG_TRUNC,
                 (struct sockaddr *)&a, &alen);
    if (n < 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)
            return 0;
        return PAL_ERROR;
    }
    if (n > cap)
        return -1;                    /* oversized: drop, do not deliver truncated */
    if (from != NULL)
        *udp_in(from) = a;
    return (int)n;
}

pal_result PAL_UDP_SetAddr(pal_udp_addr *addr, const char *host, int port)
{
    struct sockaddr_in *a;

    if (addr == NULL || host == NULL)
        return PAL_ERROR;
    a = udp_in(addr);
    memset(a, 0, sizeof *a);
    a->sin_family = AF_INET;
    a->sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &a->sin_addr) != 1)
        return PAL_ERROR;
    return PAL_OK;
}

int PAL_UDP_AddrPort(const pal_udp_addr *addr)
{
    if (addr == NULL)
        return -1;
    return (int)ntohs(udp_in_c(addr)->sin_port);
}

int PAL_UDP_AddrEqual(const pal_udp_addr *a, const pal_udp_addr *b)
{
    if (a == NULL || b == NULL)
        return 0;
    return udp_in_c(a)->sin_addr.s_addr == udp_in_c(b)->sin_addr.s_addr &&
           udp_in_c(a)->sin_port == udp_in_c(b)->sin_port;
}
