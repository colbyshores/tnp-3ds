/*
 * net_link.h — the link of a network game: ENet over UDP between one host and up to
 * NET_LINK_PEERS others, and the datagrams that find a game in the local network.
 * It knows nothing of the game (docs/MULTIPLAYER.md, step 1).
 *
 * Nothing here waits. PAL_NetStart comes before anything else, PAL_NetStop after everything.
 * Call NetLink_Next until it says NOTHING in every frame, and NetLink_Flush after sending.
 * What is received is only a number of bytes from somebody: whoever reads it checks it.
 *
 * Provenance: original (port decisions ND-2, ND-4, ND-8).
 */
#ifndef TNP_NET_LINK_H
#define TNP_NET_LINK_H

#include <stdint.h>

#define NET_LINK_PEERS     8            /* machines a host takes besides itself */
#define NET_LINK_PROTOCOL  2            /* goes up with any change of what is sent or what it means */
#define NET_LINK_PORT      27150        /* UDP, the game */
#define NET_FIND_PORT      27151        /* UDP, hosts announcing themselves */
#define NET_LINK_DATAGRAM  1200         /* bytes of a datagram at most, ENet's own part included */
#define NET_LINK_MESSAGE   1150         /* bytes of a message at most: it always fits into one datagram */
#define NET_LINK_SILENCE   20000        /* ms: a 3DS says nothing while it loads a level, up to 9 s */
#define NET_LINK_PATIENCE  8000         /* ms: how long a host may take to answer who joins */
#define NET_FIND_MESSAGE   256          /* bytes of an announcement at most */

/* Why somebody went; the number goes over the wire. The game's own reasons start at NET_LINK_REASONS. */
enum { NET_LINK_LEFT, NET_LINK_FULL, NET_LINK_VERSION, NET_LINK_SILENT, NET_LINK_REASONS = 16 };

typedef enum { NET_LINK_NOTHING, NET_LINK_MET, NET_LINK_GONE, NET_LINK_DATA } NetLinkHappening;

typedef struct NetLink {
    struct _ENetHost *host;             /* NULL = closed */
    struct _ENetPeer *peer[NET_LINK_PEERS];     /* NULL = nobody. Who joins has the host as peer 0. */
    uint32_t          since[NET_LINK_PEERS];    /* when we met; who joins: when that began */
    int               joining;          /* the host has not answered yet */
    int               peers;            /* places: NET_LINK_PEERS, or 1 for who joins */
    int               silence;          /* ms without a word after which somebody is gone; may be changed */
    int               size;             /* of `data`, after NET_LINK_DATA */
    uint32_t          reason;           /* after NET_LINK_GONE */
    uint8_t           data[NET_LINK_MESSAGE];
} NetLink;

/* 1 = open. `local`: this machine only, 127.0.0.1 (tests). Port 0: the usual one.
 * Host: 0 when the port is taken or there is no network. Join: it only begins; NET_LINK_MET follows, or
 * NET_LINK_GONE with NET_LINK_SILENT. A host that is full or of another version answers with MET and then GONE
 * with the reason. */
int  NetLink_Host(NetLink *l, int port, int local);
int  NetLink_Join(NetLink *l, const uint8_t ip[4], int port, int local);
/* At once; `reason` goes to everybody, if that datagram arrives. A link that is all zero is a closed one. */
void NetLink_Close(NetLink *l, uint32_t reason);
/* This peer goes and his place is free. What was sent reliably still reaches him while the link is used; no GONE follows. */
void NetLink_Drop(NetLink *l, int peer, uint32_t reason);

/* 1 = taken; it leaves with the next Flush or Next. 0 = nobody there, or longer than NET_LINK_MESSAGE.
 * reliable: arrives, and in order. Otherwise it may be lost or overtaken. */
int  NetLink_Send(NetLink *l, int peer, const void *data, int size, int reliable);
void NetLink_Flush(NetLink *l);

/* The next thing that happened, and by whom. DATA: l->data and l->size, until the next call. GONE: l->reason. */
NetLinkHappening NetLink_Next(NetLink *l, int *peer);

int  NetLink_IsThere(const NetLink *l, int peer);
int  NetLink_RoundTrip(const NetLink *l, int peer);             /* ms */
int  NetLink_Address(const NetLink *l, int peer, uint8_t ip[4]);        /* 0 = nobody there */
/* Bytes sent, received, datagrams sent, received, since the link was opened. 0 = it is closed. */
int  NetLink_Totals(const NetLink *l, uint32_t out[4]);

/* Finding a game: a host announces, others listen. Port 0: the usual one. Returns a handle, -1 = not possible. */
int  NetFind_Open(int listen, int port, int local);
void NetFind_Close(int find);
void NetFind_Announce(int find, int port, int local, const void *data, int size);
/* Bytes of one announcement and who sent it; 0 = none. Longer ones than `cap` are passed over. */
int  NetFind_Next(int find, void *data, int cap, uint8_t ip[4]);

#endif /* TNP_NET_LINK_H */
