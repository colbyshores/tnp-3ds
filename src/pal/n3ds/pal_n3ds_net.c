/*
 * pal_n3ds_net.c — the network of a network game on the 3DS: the console's socket service,
 * lent a megabyte while a network page or game is open, and ENet's socket calls on it
 * (enet.h lists them; the desktop has ENet's own unix.c).
 *
 * Measured on an Old 3DS, 2026-12-25. The service lives on the second core, in what we leave
 * of it: with 80 % lent to us it took 51 seconds to start and up to 3 seconds for a call, with
 * 45 % a call takes 1.3 ms, 5 at most. So a network game gives part of that core back
 * (N3ds_NetShare), and a thread of its own does the calls, all but those that open a socket:
 * the game only puts datagrams into a queue and takes them out of another.
 * The service knows no broadcast option and simply sends such datagrams, has no "any free
 * port" (bind to port 0 fails), and does not take a size for the sending buffer.
 *
 * Provenance: original, after the owner's N2O port (n2o_3ds/src/net_3ds.c).
 */
#include <3ds.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <enet/enet.h>

#include "pal.h"
#include "pal_n3ds_net.h"

#define SOC_ALIGN 0x1000u
#define SOC_SIZE  0x100000u             /* ENet asks for 256 KB each way, and there are two sockets at most */

/* ---- the queues and their thread --------------------------------------------------- */

enum { SOCKETS = 3, LONGEST = 1300, MANY = 32, LOOK_NS = 3000000, LEAVE_MS = 300 };

typedef struct { struct sockaddr_in at; int s, size; uint8_t data[LONGEST + 1]; } Gram;

/* One side writes, the other reads: each moves its own number only. */
typedef struct { unsigned in, out; Gram gram[MANY]; } Queue;

static struct {
    u32       *soc;
    Thread     thread;
    LightEvent wake;
    int        quit;
    unsigned   rounds;
    u32        everybody;               /* the network's broadcast address, 0 = not asked yet */
    Queue     *sent;                    /* of all sockets */
    struct { int open, s; Queue *got; } at[SOCKETS];
} N;

static Gram *room(Queue *q)             /* for who writes; NULL = full */
{ return q->in - __atomic_load_n(&q->out, __ATOMIC_ACQUIRE) < MANY ? &q->gram[q->in % MANY] : NULL; }
static void  put(Queue *q) { __atomic_store_n(&q->in, q->in + 1u, __ATOMIC_RELEASE); }
static Gram *first(Queue *q)            /* for who reads; NULL = empty */
{ return __atomic_load_n(&q->in, __ATOMIC_ACQUIRE) != q->out ? &q->gram[q->out % MANY] : NULL; }
static void  took(Queue *q) { __atomic_store_n(&q->out, q->out + 1u, __ATOMIC_RELEASE); }

static void net_main(void *arg)
{
    (void)arg;
    while (!__atomic_load_n(&N.quit, __ATOMIC_ACQUIRE)) {
        Gram *g;
        int   i;

        while ((g = first(N.sent)) != NULL) {   /* what does not go is lost, as on the way */
            (void)sendto(g->s, g->data, (size_t)g->size, 0, (const struct sockaddr *)&g->at, sizeof g->at);
            took(N.sent);
        }
        for (i = 0; i < SOCKETS; i++)
            while (__atomic_load_n(&N.at[i].open, __ATOMIC_ACQUIRE) && (g = room(N.at[i].got)) != NULL) {
                socklen_t length = sizeof g->at;

                memset(&g->at, 0, sizeof g->at);
                g->size = (int)recvfrom(N.at[i].s, g->data, sizeof g->data, 0, (struct sockaddr *)&g->at, &length);
                if (g->size < 0)
                    break;              /* nothing there */
                put(N.at[i].got);
                if (first(N.sent) != NULL)
                    break;
            }
        __atomic_add_fetch(&N.rounds, 1u, __ATOMIC_RELEASE);
        if (first(N.sent) == NULL)
            LightEvent_WaitTimeout(&N.wake, LOOK_NS);
    }
}

/* The thread has done what was asked before this call; not longer than `most` ms. */
static void rounds(unsigned n, int most)
{
    const unsigned from = __atomic_load_n(&N.rounds, __ATOMIC_ACQUIRE);
    int            ms;

    for (ms = 0; N.thread != NULL && ms < most && __atomic_load_n(&N.rounds, __ATOMIC_ACQUIRE) - from < n; ms++) {
        LightEvent_Signal(&N.wake);
        svcSleepThread(1000000);
    }
}

/* ---- the service ------------------------------------------------------------------ */

int PAL_NetStart(void)
{
    u32 wifi = 0;
    int ok;
    s32 prio = 0x30;

    if (N.soc != NULL)
        return 1;
    PAL_UpdateDrop();                   /* it has the service */
    N3ds_NetShare(1);                   /* before the first word to the service */
    ok = R_SUCCEEDED(acInit());         /* without an access point the answer is known at once, without waiting for one */
    if (ok) {                           /* acExit after a failed acInit counts one too few */
        ok = R_SUCCEEDED(ACU_GetWifiStatus(&wifi)) && wifi != 0u;
        acExit();
    }
    if (!ok) {
        PAL_Log("NET: the console is not connected to a wireless network");
        N3ds_NetShare(0);
        return 0;
    }
    memset(&N, 0, sizeof N);
    N.soc = (u32 *)memalign(SOC_ALIGN, SOC_SIZE);
    N.sent = (Queue *)calloc(1, sizeof *N.sent);
    ok = N.soc != NULL && N.sent != NULL && R_SUCCEEDED(socInit(N.soc, SOC_SIZE));
    if (ok) {
        LightEvent_Init(&N.wake, RESET_ONESHOT);
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        N.thread = threadCreate(net_main, NULL, 8192, prio - 1, -2, false);     /* it hands on and waits, as the log's does */
        if (N.thread == NULL)
            socExit();
    }
    if (!ok || N.thread == NULL) {
        PAL_Log("NET: the socket service did not start");
        free(N.soc);
        free(N.sent);
        memset(&N, 0, sizeof N);
        N3ds_NetShare(0);
        return 0;
    }
    PAL_Log("NET: socket service started");
    return 1;
}

void PAL_NetStop(void)
{
    int i;

    if (N.soc == NULL)
        return;
    for (i = 0; i < SOCKETS; i++)
        if (N.at[i].open)
            enet_socket_destroy(N.at[i].s);
    __atomic_store_n(&N.quit, 1, __ATOMIC_RELEASE);
    LightEvent_Signal(&N.wake);
    threadJoin(N.thread, U64_MAX);
    threadFree(N.thread);
    socExit();                          /* the memory is the service's until this returns */
    free(N.soc);
    free(N.sent);
    memset(&N, 0, sizeof N);
    N3ds_NetShare(0);
    PAL_Log("NET: socket service stopped");
}

int PAL_NetAddress(uint8_t ip[4])
{
    const u32 own = N.soc != NULL ? (u32)gethostid() : 0u;      /* in network order */

    memcpy(ip, &own, 4);
    return own != 0u && own != 0xffffffffu;
}

int PAL_NetEverybody(uint8_t ip[][4], int max)
{
    SOCU_IPInfo info;
    socklen_t   length = sizeof info;

    if (N.soc == NULL || max < 1)
        return 0;
    if (N.everybody == 0u) {            /* asked once: it is a call to the service */
        if (SOCU_GetNetworkOpt(SOL_CONFIG, NETOPT_IP_INFO, &info, &length) != 0)
            return 0;
        N.everybody = info.broadcast.s_addr;
    }
    memcpy(ip[0], &N.everybody, 4);
    return 1;
}

/* ---- ENet's clock ------------------------------------------------------------------ */

static enet_uint32 g_clock;

/* The console's own counter: its clock can be set while the game runs. */
static enet_uint32 clock_ms(void) { return (enet_uint32)(svcGetSystemTick() / (u64)(SYSCLOCK_ARM11 / 1000)); }

int         enet_initialize(void) { return 0; }
void        enet_deinitialize(void) { }
enet_uint32 enet_host_random_seed(void) { return (enet_uint32)svcGetSystemTick(); }
enet_uint32 enet_time_get(void) { return clock_ms() - g_clock; }
void        enet_time_set(enet_uint32 now) { g_clock = clock_ms() - now; }

/* ---- ENet's sockets: UDP only, addresses as numbers, never names ------------------- */

static struct sockaddr_in to_socket(const ENetAddress *a)
{
    struct sockaddr_in s;

    memset(&s, 0, sizeof s);
    s.sin_family = AF_INET;
    s.sin_port = htons(a->port);
    s.sin_addr.s_addr = a->host;
    return s;
}

static void from_socket(ENetAddress *a, const struct sockaddr_in *s)
{
    a->host = s->sin_addr.s_addr;
    a->port = ntohs(s->sin_port);
}

int enet_address_set_host_ip(ENetAddress *a, const char *name)
{
    struct in_addr in;

    if (inet_aton(name, &in) == 0)
        return -1;
    a->host = in.s_addr;
    return 0;
}

int enet_address_set_host(ENetAddress *a, const char *name) { return enet_address_set_host_ip(a, name); }

int enet_address_get_host_ip(const ENetAddress *a, char *name, size_t length)
{
    struct in_addr in;
    const char    *text;

    in.s_addr = a->host;
    text = inet_ntoa(in);
    if (text == NULL || strlen(text) >= length)
        return -1;
    strcpy(name, text);
    return 0;
}

int enet_address_get_host(const ENetAddress *a, char *name, size_t length) { return enet_address_get_host_ip(a, name, length); }

static int place_of(ENetSocket s)
{
    int i;

    for (i = 0; i < SOCKETS && !(N.at[i].open && N.at[i].s == s); i++) ;
    return i < SOCKETS ? i : -1;
}

ENetSocket enet_socket_create(ENetSocketType type)
{
    int i, s, flags;

    for (i = 0; i < SOCKETS && N.at[i].open; i++) ;
    if (N.soc == NULL || type != ENET_SOCKET_TYPE_DATAGRAM || i == SOCKETS)
        return ENET_SOCKET_NULL;
    s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0)
        return ENET_SOCKET_NULL;
    flags = fcntl(s, F_GETFL, 0);
    N.at[i].got = (Queue *)calloc(1, sizeof(Queue));
    if (N.at[i].got == NULL || flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK) < 0) {
        free(N.at[i].got);
        close(s);
        return ENET_SOCKET_NULL;
    }
    N.at[i].s = s;
    __atomic_store_n(&N.at[i].open, 1, __ATOMIC_RELEASE);
    return s;
}

int enet_socket_bind(ENetSocket s, const ENetAddress *a)
{
    const unsigned     start = (unsigned)svcGetSystemTick();
    struct sockaddr_in at;
    int                k;

    memset(&at, 0, sizeof at);
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = a != NULL ? a->host : ENET_HOST_ANY;
    if (a != NULL && a->port != 0) {
        at.sin_port = htons(a->port);
        return bind(s, (const struct sockaddr *)&at, sizeof at);
    }
    for (k = 0; k < 16; k++) {          /* any free port: ours to find */
        at.sin_port = htons((uint16_t)(49152u + (start + (unsigned)k * 997u) % 16000u));
        if (bind(s, (const struct sockaddr *)&at, sizeof at) == 0)
            return 0;
    }
    return -1;
}

int enet_socket_get_address(ENetSocket s, ENetAddress *a)
{
    struct sockaddr_in at;
    socklen_t          length = sizeof at;

    if (getsockname(s, (struct sockaddr *)&at, &length) != 0)
        return -1;
    from_socket(a, &at);
    return 0;
}

int enet_socket_set_option(ENetSocket s, ENetSocketOption option, int value)
{
    switch (option) {
    case ENET_SOCKOPT_NONBLOCK:  return value ? 0 : -1;         /* they all are */
    case ENET_SOCKOPT_BROADCAST: return 0;
    case ENET_SOCKOPT_RCVBUF:    return setsockopt(s, SOL_SOCKET, SO_RCVBUF, &value, sizeof value) != 0 ? -1 : 0;
    case ENET_SOCKOPT_SNDBUF:    return setsockopt(s, SOL_SOCKET, SO_SNDBUF, &value, sizeof value) != 0 ? -1 : 0;
    case ENET_SOCKOPT_REUSEADDR: return setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &value, sizeof value) != 0 ? -1 : 0;
    default:                     return -1;
    }
}

int enet_socket_get_option(ENetSocket s, ENetSocketOption option, int *value)
{
    socklen_t length = sizeof *value;

    return option == ENET_SOCKOPT_ERROR && getsockopt(s, SOL_SOCKET, SO_ERROR, value, &length) == 0 ? 0 : -1;
}

/* ENet never uses these for UDP. */
int        enet_socket_listen(ENetSocket s, int backlog) { (void)s; (void)backlog; return -1; }
int        enet_socket_connect(ENetSocket s, const ENetAddress *a) { (void)s; (void)a; return -1; }
ENetSocket enet_socket_accept(ENetSocket s, ENetAddress *a) { (void)s; (void)a; return ENET_SOCKET_NULL; }
int        enet_socket_shutdown(ENetSocket s, ENetSocketShutdown how) { (void)s; (void)how; return -1; }

/* What was sent before goes out first: the last word is often why. */
void enet_socket_destroy(ENetSocket s)
{
    const int i = s != ENET_SOCKET_NULL ? place_of(s) : -1;

    if (i < 0)
        return;
    rounds(2, LEAVE_MS);
    __atomic_store_n(&N.at[i].open, 0, __ATOMIC_RELEASE);
    rounds(2, 10000);                   /* the thread must not have the queue any more */
    close(s);
    free(N.at[i].got);
    N.at[i].got = NULL;
}

int enet_socket_send(ENetSocket s, const ENetAddress *a, const ENetBuffer *buffers, size_t count)
{
    Gram  *g = N.sent != NULL ? room(N.sent) : NULL;
    size_t size = 0, i;

    if (a == NULL || place_of(s) < 0)
        return -1;
    for (i = 0; i < count; i++) {
        if (buffers[i].dataLength > LONGEST - size)
            return -1;
        if (g != NULL)
            memcpy(g->data + size, buffers[i].data, buffers[i].dataLength);
        size += buffers[i].dataLength;
    }
    if (g == NULL)
        return 0;                       /* no room: as if it were lost on the way */
    g->s = s;
    g->size = (int)size;
    g->at = to_socket(a);
    put(N.sent);
    LightEvent_Signal(&N.wake);
    return (int)size;
}

/* 0: nothing there; -2: too long, which ENet passes over. */
int enet_socket_receive(ENetSocket s, ENetAddress *a, ENetBuffer *buffers, size_t count)
{
    const int k = place_of(s);
    Gram     *g = k >= 0 ? first(N.at[k].got) : NULL;
    size_t    at = 0, i, size;
    int       result;

    if (k < 0)
        return -1;
    if (g == NULL)
        return 0;
    size = (size_t)g->size;
    for (i = 0; i < count && at < size && size <= LONGEST; i++) {
        const size_t left = size - at, n = left < buffers[i].dataLength ? left : buffers[i].dataLength;

        memcpy(buffers[i].data, g->data + at, n);
        at += n;
    }
    result = at < size ? -2 : (int)size;
    if (a != NULL)
        from_socket(a, &g->at);
    took(N.at[k].got);
    return result;
}

/* Only asked with no time to wait. */
int enet_socket_wait(ENetSocket s, enet_uint32 *condition, enet_uint32 timeout)
{
    (void)s;
    (void)timeout;
    *condition = ENET_SOCKET_WAIT_NONE;
    return 0;
}

int enet_socketset_select(ENetSocket most, ENetSocketSet *readable, ENetSocketSet *writable, enet_uint32 timeout)
{
    (void)most; (void)readable; (void)writable; (void)timeout;
    return -1;
}
