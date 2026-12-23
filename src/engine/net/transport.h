/*
 * transport.h — the netdriver seam (netcode.md §4).
 *
 * Retail holds DAT_0052b34c, an 18-slot C++ vtable, and swaps DirectPlay / VCR /
 * loopback drivers behind it. The port models the same 18 slots as C function
 * pointers. A port driver only needs the slots the game calls; the rest are
 * optional but present in the struct so the seam shape matches the retail
 * abstraction.
 *
 * NetLoopback_Init is an in-memory driver for single-process play/tests: Send
 * appends a framed message to one bounded queue and Receive pops it. The framing
 * (u16 length + bytes), the single queue, and the C return convention of
 * `receive` (payload length > 0, 0 empty, -1 malformed/too-small buffer; retail
 * slot 3 returns 0/1/2 instead) are PORT DECISIONS. The retail loopback driver
 * has two 0x1fa0-byte queues and its internal framing is not pinned. Zero-length
 * sends are rejected because they would be indistinguishable from an empty
 * queue.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_TRANSPORT_H
#define TNP_TRANSPORT_H

#include <stdint.h>

typedef struct NetTransport {
    void *ctx;

    int  (*init)(void *ctx);
    void (*close)(void *ctx);
    int  (*send)(void *ctx, int from, int to, const void *data, int len,
                 int reliable);
    int  (*receive)(void *ctx, int *from, int *to, void *data, int cap);
    int  (*can_send)(void *ctx);
    int  (*is_connected)(void *ctx);
    int  (*max_message)(void *ctx);
    int  (*timeout_ms)(void *ctx);
    int  (*protocol_count)(void *ctx);
    int  (*open_protocol)(void *ctx, int index);
    void (*close_protocol)(void *ctx);
    const char *(*session_name)(void *ctx);
    int  (*create_session)(void *ctx);
    int  (*join_session)(void *ctx, const char *name);
    void (*leave_session)(void *ctx);
    int  (*add_player)(void *ctx, int event, int is_server);
    void (*flush_outgoing)(void *ctx);
    void (*reset_players)(void *ctx);
} NetTransport;

/* A single bounded in-memory loopback driver (port seam). Caller-owned storage:
 * NetLoopback_Init fills host/transport and returns NULL on bad args; the
 * transport pointer remains valid for the storage lifetime. */
#define NET_LOOP_QUEUE_BYTES 8096      /* 0x1fa0, the retail loopback queue size */
#define NET_LOOP_MAX_MESSAGE 1024      /* clamp(protocolMax,256,1024) */

typedef struct NetLoopback {
    uint8_t      ring[NET_LOOP_QUEUE_BYTES];
    int          head;
    int          len;
    int          connected;
    NetTransport transport;
} NetLoopback;

NetTransport *NetLoopback_Init(NetLoopback *lb);
void          NetLoopback_Destroy(NetLoopback *lb);   /* resets; no free */

#endif /* TNP_TRANSPORT_H */
