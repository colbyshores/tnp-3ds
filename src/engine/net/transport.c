/*
 * transport.c — loopback netdriver (netcode.md §4). See transport.h for the
 * disclosed port choices.
 *
 * Provenance: spec-derived (GPL v2 posture), see transport.h.
 */
#include "transport.h"

#include <string.h>

#define LOOP_QUEUE_BYTES NET_LOOP_QUEUE_BYTES
#define LOOP_MAX_MESSAGE NET_LOOP_MAX_MESSAGE

typedef struct {
    uint8_t *ring;
    int     *head;
    int     *len;
} loop_queue;

typedef NetLoopback loop_ctx;

static int loop_append(loop_queue *q, const void *data, int len)
{
    int tail, first;
    if (len < 0 || len + 2 > LOOP_QUEUE_BYTES - *q->len)
        return 0;
    tail = (*q->head + *q->len) % LOOP_QUEUE_BYTES;
    /* u16 little-endian length + payload, wrapping the ring */
    {
        uint8_t hdr[2];
        hdr[0] = (uint8_t)len;
        hdr[1] = (uint8_t)(len >> 8);
        first = (tail + 2 <= LOOP_QUEUE_BYTES) ? 2 : LOOP_QUEUE_BYTES - tail;
        memcpy(q->ring + tail, hdr, (size_t)first);
        if (first < 2)
            memcpy(q->ring, hdr + first, (size_t)(2 - first));
    }
    tail = (tail + 2) % LOOP_QUEUE_BYTES;
    first = (tail + len <= LOOP_QUEUE_BYTES) ? len : LOOP_QUEUE_BYTES - tail;
    memcpy(q->ring + tail, data, (size_t)first);
    if (first < len)
        memcpy(q->ring, (const uint8_t *)data + first, (size_t)(len - first));
    *q->len += len + 2;
    return 1;
}

static int loop_pop(loop_queue *q, void *out, int cap)
{
    uint8_t hdr[2];
    int len, start, first, i;

    if (*q->len < 2)
        return 0;
    for (i = 0; i < 2; i++)
        hdr[i] = q->ring[(*q->head + i) % LOOP_QUEUE_BYTES];
    len = (int)hdr[0] | ((int)hdr[1] << 8);
    if (len <= 0 || len + 2 > *q->len || len > cap)
        return -1;                      /* malformed or caller buffer too small */
    start = (*q->head + 2) % LOOP_QUEUE_BYTES;
    first = (start + len <= LOOP_QUEUE_BYTES) ? len : LOOP_QUEUE_BYTES - start;
    memcpy(out, q->ring + start, (size_t)first);
    if (first < len)
        memcpy((uint8_t *)out + first, q->ring, (size_t)(len - first));
    *q->head = (*q->head + 2 + len) % LOOP_QUEUE_BYTES;
    *q->len -= len + 2;
    return len;
}

static int lb_init(void *ctx)
{
    loop_ctx *c = (loop_ctx *)ctx;
    if (c == NULL) return 0;
    c->head = 0; c->len = 0; c->connected = 1;
    return 1;
}
static void lb_close(void *ctx) { (void)ctx; }
static int lb_send(void *ctx, int from, int to, const void *data, int len,
                   int reliable)
{
    loop_ctx *c = (loop_ctx *)ctx;
    (void)from; (void)to; (void)reliable;
    loop_queue q;
    if (c == NULL || data == NULL || len <= 0 || len > LOOP_MAX_MESSAGE)
        return 0;                      /* zero-length frames are not messages */
    q.ring = c->ring; q.head = &c->head; q.len = &c->len;
    return loop_append(&q, data, len);
}
static int lb_receive(void *ctx, int *from, int *to, void *data, int cap)
{
    loop_ctx *c = (loop_ctx *)ctx;
    loop_queue q;
    if (c == NULL) return 0;
    if (from != NULL) *from = 0;
    if (to != NULL) *to = 0;
    q.ring = c->ring; q.head = &c->head; q.len = &c->len;
    return loop_pop(&q, data, cap);
}
static int lb_can_send(void *ctx) { (void)ctx; return 1; }
static int lb_connected(void *ctx) { return ctx != NULL && ((loop_ctx *)ctx)->connected; }
static int lb_max(void *ctx) { (void)ctx; return LOOP_MAX_MESSAGE; }
static int lb_timeout(void *ctx) { (void)ctx; return 1000; }
static int lb_protocols(void *ctx) { (void)ctx; return 1; }
static int lb_open(void *ctx, int index) { (void)ctx; return index == 0; }
static void lb_closep(void *ctx) { (void)ctx; }
static const char *lb_name(void *ctx) { (void)ctx; return "loopback"; }
static int lb_create(void *ctx) { if (ctx == NULL) return 0; ((loop_ctx *)ctx)->connected = 1; return 1; }
static int lb_join(void *ctx, const char *name) { (void)name; return lb_create(ctx); }
static void lb_leave(void *ctx) { if (ctx != NULL) ((loop_ctx *)ctx)->connected = 0; }
static int lb_addplayer(void *ctx, int event, int is_server)
{
    (void)ctx; (void)event; (void)is_server; return 1;
}
static void lb_flush(void *ctx) { (void)ctx; }
static void lb_reset(void *ctx) { (void)ctx; }

NetTransport *NetLoopback_Init(NetLoopback *lb)
{
    NetTransport *t;

    if (lb == NULL)
        return NULL;
    t = &lb->transport;
    memset(lb, 0, sizeof *lb);
    lb->connected = 1;
    t->ctx          = lb;
    t->init         = lb_init;
    t->close        = lb_close;
    t->send         = lb_send;
    t->receive      = lb_receive;
    t->can_send     = lb_can_send;
    t->is_connected = lb_connected;
    t->max_message  = lb_max;
    t->timeout_ms   = lb_timeout;
    t->protocol_count = lb_protocols;
    t->open_protocol  = lb_open;
    t->close_protocol = lb_closep;
    t->session_name   = lb_name;
    t->create_session = lb_create;
    t->join_session   = lb_join;
    t->leave_session  = lb_leave;
    t->add_player     = lb_addplayer;
    t->flush_outgoing = lb_flush;
    t->reset_players  = lb_reset;
    return t;
}

void NetLoopback_Destroy(NetLoopback *lb)
{
    if (lb != NULL)
        memset(lb, 0, sizeof *lb);
}
