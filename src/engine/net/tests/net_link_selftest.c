/*
 * net_link_selftest.c — the link of a network game on this machine only (127.0.0.1): eight
 * others and a ninth, another version, somebody who falls silent, order and loss, lengths,
 * rubbish, and finding a game.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <enet/enet.h>
#include <enet/time.h>

#include "net/net_link.h"
#include "pal.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static const uint8_t k_here[4] = { 127, 0, 0, 1 };
static int           g_port;

static void nap(void) { struct timespec t = { 0, 2000000 }; nanosleep(&t, NULL); }

/* What has happened to one link. */
typedef struct { int met, gone, data, last, from; uint32_t reason; char text[NET_LINK_MESSAGE + 1]; } Seen;

static void look(NetLink *l, Seen *s)
{
    int              who;
    NetLinkHappening h;

    while ((h = NetLink_Next(l, &who)) != NET_LINK_NOTHING) {
        s->from = who;
        if (h == NET_LINK_MET) { s->met++; s->last = who; }
        if (h == NET_LINK_GONE) { s->gone++; s->last = who; s->reason = l->reason; }
        if (h == NET_LINK_DATA) { s->data++; memcpy(s->text, l->data, (size_t)l->size); s->text[l->size] = '\0'; }
    }
    NetLink_Flush(l);
}

/* Both for `ms`, or until *wanted is n. */
static void run(NetLink *a, Seen *sa, NetLink *b, Seen *sb, int ms, const int *wanted, int n)
{
    const enet_uint32 end = enet_time_get() + (enet_uint32)ms;

    while (ENET_TIME_LESS(enet_time_get(), end) && (wanted == NULL || *wanted != n)) {
        if (a != NULL) look(a, sa);
        if (b != NULL) look(b, sb);
        nap();
    }
}

/* ENet by itself, for what our side never sends. */
static ENetPeer *stranger(ENetHost **h, enet_uint32 version)
{
    ENetAddress to = { .port = (enet_uint16)g_port };

    memcpy(&to.host, k_here, 4);
    *h = enet_host_create(NULL, 1, 2, 0, 0);
    return *h != NULL ? enet_host_connect(*h, &to, 2, version) : NULL;
}

static void test_many(void)
{
    static NetLink  host, joined[NET_LINK_PEERS + 1];
    Seen            sh = { 0 }, s[NET_LINK_PEERS + 1];
    uint8_t         ip[4];
    uint32_t        t[4];
    char            text[8];
    int             i, k, ok = 0;

    memset(s, 0, sizeof s);
    CHECK(NetLink_Host(&host, g_port, 1) == 1);
    CHECK(NetLink_Host(&joined[0], g_port, 1) == 0);            /* the port is taken */
    for (i = 0; i < NET_LINK_PEERS; i++) {
        CHECK(NetLink_Join(&joined[i], k_here, g_port, 1) == 1 && !NetLink_IsThere(&joined[i], 0));
        CHECK(NetLink_Send(&joined[i], 0, "x", 1, 1) == 0);     /* not yet */
        run(&host, &sh, &joined[i], &s[i], 3000, &s[i].met, 1);
        run(&host, &sh, &joined[i], &s[i], 3000, &sh.met, i + 1);       /* the host hears it a moment later */
        CHECK(s[i].met == 1 && NetLink_IsThere(&joined[i], 0) && sh.met == i + 1 && sh.last == i);
    }
    CHECK(NetLink_Address(&host, 3, ip) && memcmp(ip, k_here, 4) == 0 && !NetLink_Address(&host, 8, ip));

    /* The ninth is told why, and the eight stay. */
    CHECK(NetLink_Join(&joined[8], k_here, g_port, 1) == 1);
    run(&host, &sh, &joined[8], &s[8], 3000, &s[8].gone, 1);
    CHECK(s[8].gone == 1 && s[8].reason == NET_LINK_FULL && sh.met == NET_LINK_PEERS && sh.gone == 0);
    NetLink_Close(&joined[8], 0);

    /* Each gets his own, and the host knows whose is whose. */
    for (i = 0; i < NET_LINK_PEERS; i++) {
        text[0] = (char)('a' + i);
        CHECK(NetLink_Send(&host, i, text, 1, i & 1) == 1);
    }
    for (k = 0; k < 500 && ok < NET_LINK_PEERS; k++, nap()) {
        look(&host, &sh);
        for (i = ok = 0; i < NET_LINK_PEERS; i++) { look(&joined[i], &s[i]); ok += s[i].data == 1; }
    }
    for (i = 0; i < NET_LINK_PEERS; i++) CHECK(s[i].data == 1 && s[i].text[0] == 'a' + i && s[i].text[1] == '\0');
    for (i = 0; i < NET_LINK_PEERS; i++) {
        text[0] = (char)('A' + i);
        CHECK(NetLink_Send(&joined[i], 0, text, 1, 1) == 1);
        run(&host, &sh, &joined[i], &s[i], 3000, &sh.data, i + 1);
        CHECK(sh.data == i + 1 && sh.from == i && sh.text[0] == 'A' + i);
    }

    /* One leaves, one is sent away with something still to tell him; the places are free again. */
    NetLink_Close(&joined[2], 17);
    run(&host, &sh, NULL, NULL, 3000, &sh.gone, 1);
    CHECK(sh.gone == 1 && sh.last == 2 && sh.reason == 17 && !NetLink_IsThere(&host, 2));
    CHECK(NetLink_Send(&host, 2, "x", 1, 1) == 0 && NetLink_Send(&host, 5, "bye", 3, 1) == 1);
    NetLink_Drop(&host, 5, 18);
    CHECK(!NetLink_IsThere(&host, 5));
    run(&host, &sh, &joined[5], &s[5], 3000, &s[5].gone, 1);
    CHECK(s[5].gone == 1 && s[5].reason == 18 && strcmp(s[5].text, "bye") == 0 && sh.gone == 1);
    memset(&s[8], 0, sizeof s[8]);
    CHECK(NetLink_Join(&joined[8], k_here, g_port, 1) == 1);
    run(&host, &sh, &joined[8], &s[8], 3000, &sh.met, NET_LINK_PEERS + 1);
    CHECK(sh.met == NET_LINK_PEERS + 1 && sh.last == 2 && NetLink_RoundTrip(&host, 2) < 1000);
    CHECK(NetLink_Totals(&host, t) == 1 && t[0] > 0 && t[1] > 0 && t[2] > 0 && t[3] > 0);

    /* The host goes: everybody hears it. */
    NetLink_Close(&host, 19);
    CHECK(NetLink_Totals(&host, t) == 0 && NetLink_Next(&host, &i) == NET_LINK_NOTHING && !NetLink_Send(&host, 0, "x", 1, 0));
    run(NULL, NULL, &joined[0], &s[0], 3000, &s[0].gone, 1);
    CHECK(s[0].gone == 1 && s[0].reason == 19);
    for (i = 0; i <= NET_LINK_PEERS; i++) NetLink_Close(&joined[i], 0);
    NetLink_Close(&host, 0);                                    /* twice is nothing */
}

static void test_version(void)
{
    static NetLink host;
    Seen           sh = { 0 };
    ENetHost      *h;
    ENetEvent      e;
    int            k, told = -1;

    CHECK(NetLink_Host(&host, g_port, 1) == 1);
    CHECK(stranger(&h, NET_LINK_PROTOCOL + 1) != NULL);
    for (k = 0; k < 1500 && told < 0; k++, nap()) {
        look(&host, &sh);
        while (enet_host_service(h, &e, 0) > 0)
            if (e.type == ENET_EVENT_TYPE_DISCONNECT) told = (int)e.data;
    }
    CHECK(told == NET_LINK_VERSION && sh.met == 0 && sh.gone == 0);
    enet_host_destroy(h);
    NetLink_Close(&host, 0);
}

/* A port that hands on what it gets, but loses some of it and lets some be overtaken. */
typedef struct { ENetSocket s; ENetAddress a, b; uint8_t late[2048]; int lateSize, lateToB, lost, passed; unsigned r; } Bad;

static void bad_open(Bad *w, int port)
{
    ENetAddress at = { .port = 0 };

    memset(w, 0, sizeof *w);
    memcpy(&at.host, k_here, 4);
    w->s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    CHECK(w->s != ENET_SOCKET_NULL && enet_socket_bind(w->s, &at) == 0 && enet_socket_set_option(w->s, ENET_SOCKOPT_NONBLOCK, 1) == 0);
    w->b = at;
    w->b.port = (enet_uint16)port;
    w->r = 1u;
    CHECK(enet_socket_get_address(w->s, &at) == 0);
    w->a.port = at.port;                /* until somebody comes: our own port, for the joiner */
}

static void bad_send(Bad *w, uint8_t *p, int n, int toB)
{
    ENetBuffer b;

    b.data = p;
    b.dataLength = (size_t)n;
    (void)enet_socket_send(w->s, toB ? &w->b : &w->a, &b, 1);
    w->passed++;
}

static void bad_run(Bad *w)
{
    uint8_t     p[2048];
    ENetAddress from;
    ENetBuffer  b;
    int         n;

    b.data = p;
    b.dataLength = sizeof p;
    while ((n = enet_socket_receive(w->s, &from, &b, 1)) > 0) {
        const int toB = from.port != w->b.port;

        if (toB) w->a = from;
        w->r = w->r * 1103515245u + 12345u;
        if ((w->r >> 16) % 100u < 15u) { w->lost++; continue; }
        if ((w->r >> 16) % 100u < 25u && w->lateSize == 0) {
            memcpy(w->late, p, (size_t)n); w->lateSize = n; w->lateToB = toB;
            continue;
        }
        bad_send(w, p, n, toB);
        if (w->lateSize != 0) { bad_send(w, w->late, w->lateSize, w->lateToB); w->lateSize = 0; }
    }
}

/* 300 messages through that: the reliable ones all, once and in order; of the others some. */
static void test_loss(void)
{
    static NetLink   host, joiner;
    static uint8_t   quick[300];
    Seen             sh = { 0 }, sj = { 0 };
    Bad              w;
    int              who, i = 0, k, wrong = 0, next = 0, twice = 0, some = 0;
    NetLinkHappening h;

    memset(quick, 0, sizeof quick);
    CHECK(NetLink_Host(&host, g_port, 1) == 1);
    bad_open(&w, g_port);
    CHECK(NetLink_Join(&joiner, k_here, w.a.port, 1) == 1);
    for (k = 0; k < 4000 && !(NetLink_IsThere(&joiner, 0) && sh.met == 1); k++, nap()) { bad_run(&w); look(&host, &sh); look(&joiner, &sj); }
    CHECK(sh.met == 1 && sj.met == 1);
    for (k = 0; k < 12000 && next < 300; k++, nap()) {
        if (i < 300 && k % 2 == 0) {
            uint8_t m[3] = { 'r', (uint8_t)(i & 255), (uint8_t)(i >> 8) };

            CHECK(NetLink_Send(&host, 0, m, 3, 1) == 1);
            m[0] = 'q';
            CHECK(NetLink_Send(&host, 0, m, 3, 0) == 1);
            i++;
        }
        look(&host, &sh);
        bad_run(&w);
        while ((h = NetLink_Next(&joiner, &who)) != NET_LINK_NOTHING) {
            const int n = joiner.data[1] | joiner.data[2] << 8;

            if (h != NET_LINK_DATA || joiner.size != 3 || n >= 300) { wrong++; continue; }
            if (joiner.data[0] == 'r') wrong += n != next++;
            else { twice += quick[n]; quick[n] = 1; some++; }
        }
        NetLink_Flush(&joiner);
    }
    printf("  through a bad line: %d datagrams lost, %d passed; %d of 300 reliable, %d of 300 quick, after %d ms or so\n",
           w.lost, w.passed, next, some, k * 2);
    CHECK(next == 300 && wrong == 0 && twice == 0 && some > 150 && some < 300 && w.lost > 20);
    enet_socket_destroy(w.s);
    NetLink_Close(&joiner, 0);
    NetLink_Close(&host, 0);
}

static void test_silence(void)
{
    static NetLink host, a, b;
    Seen           sh = { 0 }, sa = { 0 }, sb = { 0 };
    enet_uint32    from;

    CHECK(NetLink_Host(&host, g_port, 1) == 1 && host.silence == NET_LINK_SILENCE);
    CHECK(NetLink_Join(&a, k_here, g_port, 1) == 1);
    run(&host, &sh, &a, &sa, 3000, &sa.met, 1);
    CHECK(NetLink_Join(&b, k_here, g_port, 1) == 1);
    run(&host, &sh, &b, &sb, 3000, &sb.met, 1);
    run(&host, &sh, &b, &sb, 3000, &sh.met, 2);
    CHECK(sa.met == 1 && sb.met == 1 && sh.met == 2);
    host.silence = a.silence = 1500;
    from = enet_time_get();
    run(&host, &sh, &a, &sa, 6000, &sh.gone, 1);                /* b does nothing any more */
    CHECK(sh.gone == 1 && sh.last == 1 && sh.reason == NET_LINK_SILENT && enet_time_get() - from >= 900u);
    run(&host, &sh, &a, &sa, 2500, NULL, 0);                    /* and a, who has nothing to say but is there, stays */
    CHECK(sh.gone == 1 && NetLink_IsThere(&host, 0) && NetLink_IsThere(&a, 0));
    run(&b, &sb, NULL, NULL, 1000, &sb.gone, 1);
    CHECK(sb.gone == 1 && sb.reason == NET_LINK_SILENT);        /* back again, he hears that he is out */
    NetLink_Close(&b, 0);

    /* Nobody there. */
    memset(&sb, 0, sizeof sb);
    CHECK(NetLink_Join(&b, k_here, g_port + 1, 1) == 1);
    b.silence = 600;
    run(&b, &sb, NULL, NULL, 3000, &sb.gone, 1);
    CHECK(sb.gone == 1 && sb.met == 0 && sb.reason == NET_LINK_SILENT);
    NetLink_Close(&b, 0);
    CHECK(NetLink_Join(&b, (const uint8_t[4]){ 192, 0, 2, 1 }, g_port, 1) == 0);        /* a test stays on this machine */
    NetLink_Close(&a, 0);
    NetLink_Close(&host, 0);
}

static void test_lengths(void)
{
    static NetLink host, a;
    static uint8_t big[20000];
    Seen           sh = { 0 }, sa = { 0 };
    ENetHost      *h;
    ENetPeer      *p;
    ENetEvent      e;
    int            k, in = 0;

    memset(big, 'z', sizeof big);
    CHECK(NetLink_Host(&host, g_port, 1) == 1 && NetLink_Join(&a, k_here, g_port, 1) == 1);
    run(&host, &sh, &a, &sa, 3000, &sa.met, 1);
    CHECK(!NetLink_Send(&a, 0, big, NET_LINK_MESSAGE + 1, 1) && !NetLink_Send(&a, 0, big, NET_LINK_MESSAGE + 1, 0));
    CHECK(!NetLink_Send(&a, 0, big, 0, 1) && !NetLink_Send(&a, 0, big, -1, 1) && !NetLink_Send(&a, 1, big, 1, 1) && !NetLink_Send(&a, -1, big, 1, 1));
    CHECK(NetLink_Send(&a, 0, big, NET_LINK_MESSAGE, 0) && NetLink_Send(&a, 0, big, NET_LINK_MESSAGE, 1));
    run(&host, &sh, &a, &sa, 3000, &sh.data, 2);
    CHECK(sh.data == 2 && strlen(sh.text) == NET_LINK_MESSAGE);

    /* Somebody whose program does not keep to that. */
    p = stranger(&h, NET_LINK_PROTOCOL);
    for (k = 0; k < 800; k++, nap()) {
        look(&host, &sh); look(&a, &sa);
        while (enet_host_service(h, &e, 0) > 0) in += e.type == ENET_EVENT_TYPE_CONNECT;
        if (k == 200) {
            CHECK(in == 1 && sh.met == 2);
            enet_peer_send(p, 0, enet_packet_create(big, sizeof big, ENET_PACKET_FLAG_RELIABLE));
            enet_peer_send(p, 1, enet_packet_create(big, sizeof big, ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT));
            enet_peer_send(p, 1, enet_packet_create(big, NET_LINK_MESSAGE + 1, 0));
        }
    }
    CHECK(sh.data == 2);
    CHECK(NetLink_Send(&a, 0, "still", 5, 1) == 1);
    run(&host, &sh, &a, &sa, 3000, &sh.data, 3);
    CHECK(sh.data == 3 && strcmp(sh.text, "still") == 0);
    enet_host_destroy(h);
    NetLink_Close(&a, 0);
    NetLink_Close(&host, 0);
}

static size_t kept(const NetLink *l)             /* messages waiting in ENet for one that is missing */
{
    size_t n = 0, i, k;

    for (i = 0; i < l->host->peerCount; i++)
        for (k = 0; l->host->peers[i].state == ENET_PEER_STATE_CONNECTED && k < l->host->peers[i].channelCount; k++)
            n += enet_list_size(&l->host->peers[i].channels[k].incomingReliableCommands) +
                 enet_list_size(&l->host->peers[i].channels[k].incomingUnreliableCommands);
    return n;
}

/* What ENet would keep without counting it (the review of 2026-12-25, 1 and 2). */
static void test_costly(void)
{
    static NetLink host;
    Seen           sh = { 0 };
    ENetHost      *h;
    ENetPeer      *p = NULL;
    ENetEvent      e;
    ENetBuffer     b;
    uint8_t        g[32];
    size_t         most = 0;
    int            k, i, in = 0;

    CHECK(NetLink_Host(&host, g_port, 1) == 1);
    p = stranger(&h, NET_LINK_PROTOCOL);
    for (k = 0; k < 1500 && (in == 0 || sh.met == 0); k++, nap()) {
        look(&host, &sh);
        while (enet_host_service(h, &e, 0) > 0) in += e.type == ENET_EVENT_TYPE_CONNECT;
    }
    CHECK(in == 1 && sh.met == 1);
    host.silence = 3000;
    for (i = 0; i < 6000; i++) {
        const unsigned head = p->outgoingPeerID | (unsigned)p->outgoingSessionID << 12;

        memset(g, 0, sizeof g);
        g[0] = (uint8_t)(head >> 8); g[1] = (uint8_t)head;
        if (i % 3 == 0) {                               /* a piece of 1,048,576, of one byte together */
            g[2] = ENET_PROTOCOL_COMMAND_SEND_UNRELIABLE_FRAGMENT; g[5] = 1;
            g[6] = (uint8_t)(i >> 8); g[7] = (uint8_t)i; g[9] = 1; g[11] = 0x10; g[21] = 1;
            b.dataLength = 27;
        } else {                                        /* nothing, or one byte, behind one that never comes */
            g[2] = ENET_PROTOCOL_COMMAND_SEND_RELIABLE | 0x80; g[4] = (uint8_t)((i + 5) >> 8); g[5] = (uint8_t)(i + 5);
            g[7] = i % 3 == 1; b.dataLength = 8u + g[7];
        }
        b.data = g;
        (void)enet_socket_send(h->socket, &p->address, &b, 1);
        if (i % 20 == 0) { look(&host, &sh); if (kept(&host) > most) most = kept(&host); }
    }
    printf("  a stranger who sends pieces and gaps: at most %d messages kept, then %s\n", (int)most, sh.gone ? "out" : "still there");
    CHECK(most > 0 && most < 2100 && sh.gone == 1);          /* 1024, and what comes until he is out */
    enet_host_destroy(h);
    NetLink_Close(&host, 0);
}

/* Twelve who knock and say nothing more, and twelve who do not take their refusal: the places are free again soon. */
static void test_knocking(void)
{
    static NetLink host, a;
    ENetHost      *h[2 * NET_LINK_PEERS];
    Seen           sh = { 0 }, sa = { 0 };
    ENetEvent      e;
    int            i, k;

    CHECK(NetLink_Host(&host, g_port, 1) == 1);
    for (i = 0; i < 2 * NET_LINK_PEERS; i++) {
        (void)stranger(&h[i], i % 2 == 0 ? NET_LINK_PROTOCOL : NET_LINK_PROTOCOL + 1);
        enet_host_flush(h[i]);
    }
    for (k = 0; k < 40; k++, nap()) { look(&host, &sh); for (i = 1; i < 2 * NET_LINK_PEERS; i += 2) (void)enet_host_service(h[i], &e, 0); }
    run(&host, &sh, NULL, NULL, 5500, NULL, 0);
    CHECK(sh.met == 0);
    CHECK(NetLink_Join(&a, k_here, g_port, 1) == 1);
    run(&host, &sh, &a, &sa, 3000, &sa.met, 1);
    CHECK(sa.met == 1);
    for (i = 0; i < 2 * NET_LINK_PEERS; i++) enet_host_destroy(h[i]);
    NetLink_Close(&a, 0);
    NetLink_Close(&host, 0);
}

static void test_rubbish(void)
{
    static NetLink host, a;
    Seen           sh = { 0 }, sa = { 0 };
    uint8_t        p[1500];
    ENetSocket     s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    ENetAddress    to = { .port = (enet_uint16)g_port };
    ENetBuffer     b;
    unsigned       r = 7u;
    int            i, k;

    memcpy(&to.host, k_here, 4);
    CHECK(NetLink_Host(&host, g_port, 1) == 1 && NetLink_Join(&a, k_here, g_port, 1) == 1 && s != ENET_SOCKET_NULL);
    run(&host, &sh, &a, &sa, 3000, &sa.met, 1);
    for (i = 0; i < 20000; i++) {
        const int n = 1 + (int)((r >> 8) % (i % 5 == 0 ? 1400u : 60u));

        for (k = 0; k < n; k++) p[k] = (uint8_t)((r = r * 1103515245u + 12345u) >> 16);
        if (i % 2 == 0) { p[0] = (uint8_t)(i % 3 == 0 ? 0x8f : 0x80); p[1] = (uint8_t)(i % 3 == 0 ? 0xff : i % 12); }     /* a header that looks right */
        if (i % 4 == 0 && n > 5) p[4] = (uint8_t)(p[4] % 13u | (p[4] & 0x80u));                                       /* and a command */
        b.data = p;
        b.dataLength = (size_t)n;
        (void)enet_socket_send(s, &to, &b, 1);
        if (i % 40 == 0) { look(&host, &sh); look(&a, &sa); }
    }
    run(&host, &sh, &a, &sa, 300, NULL, 0);
    CHECK(sh.met == 1 && sh.gone == 0 && sh.data == 0 && NetLink_IsThere(&host, 0));
    CHECK(NetLink_Send(&a, 0, "here", 4, 1) == 1);
    run(&host, &sh, &a, &sa, 3000, &sh.data, 1);
    CHECK(sh.data == 1 && strcmp(sh.text, "here") == 0);
    enet_socket_destroy(s);
    NetLink_Close(&a, 0);
    NetLink_Close(&host, 0);
}

static void test_finding(void)
{
    const int port = g_port + 2, in = NetFind_Open(1, port, 1), out = NetFind_Open(0, 0, 1);
    uint8_t   text[NET_FIND_MESSAGE], ip[4] = { 0 }, small[8];
    int       k, n = 0;

    memset(text, 'a', sizeof text);
    CHECK(in >= 0 && out >= 0 && NetFind_Next(in, text, sizeof text, ip) == 0);
    NetFind_Announce(out, port, 1, "a game", 6);
    for (k = 0; k < 500 && n == 0; k++, nap()) n = NetFind_Next(in, text, sizeof text, ip);
    CHECK(n == 6 && memcmp(text, "a game", 6) == 0 && memcmp(ip, k_here, 4) == 0);
    NetFind_Announce(out, port, 1, text, sizeof text);          /* too long for who listens: passed over */
    NetFind_Announce(out, port, 1, "short", 5);
    NetFind_Announce(out, port, 1, text, sizeof text + 1);      /* never sent */
    NetFind_Announce(out, port, 1, text, 0);
    for (k = n = 0; k < 500 && n == 0; k++, nap()) n = NetFind_Next(in, small, sizeof small, ip);
    CHECK(n == 5 && memcmp(small, "short", 5) == 0 && NetFind_Next(in, small, sizeof small, ip) == 0);
    NetFind_Announce(-1, port, 1, "x", 1);
    CHECK(NetFind_Next(-1, small, sizeof small, ip) == 0);
    NetFind_Close(in);
    NetFind_Close(out);
    NetFind_Close(-1);
}

int main(void)
{
    uint8_t ip[4];

    setvbuf(stdout, NULL, _IONBF, 0);
    g_port = 20000 + (int)(getpid() % 10000) * 3;       /* two of these tests may run at a time */
    CHECK(PAL_NetStart() == 1 && PAL_NetStart() == 1);
    (void)PAL_NetAddress(ip);
    test_many();
    test_version();
    test_loss();
    test_silence();
    test_lengths();
    test_costly();
    test_knocking();
    test_rubbish();
    test_finding();
    PAL_NetStop();
    printf("net_link_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
