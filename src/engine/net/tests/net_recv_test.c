/* net_recv_test.c — receive-side reliable dedupe + ack policy (net_recv.h).
 * Covers first-contact baseline, in-order delivery, duplicate, gap, stale,
 * out-of-window, forward-window dedupe, ack pending/take, and uint32 wrap.
 * Provenance: original. */
#include "net/net_recv.h"

#include <stdio.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* Feed one frame and assert its classification + dispatch decision. */
static int feed(NetRecv *r, int peer, uint32_t seq, int want_cls, int want_dispatch)
{
    int dispatch = -1;
    int cls = NetRecv_Seen(r, peer, seq, &dispatch);
    int ok = (cls == want_cls) && (dispatch == want_dispatch);
    char buf[96];
    snprintf(buf, sizeof buf, "peer%d seq=%u -> cls=%d dispatch=%d",
             peer, seq, cls, dispatch);
    check(ok, buf);
    (void)want_cls; (void)want_dispatch;
    return cls;
}

int main(void)
{
    NetRecv r;
    uint32_t ack;

    /* ---- first contact sets the baseline and delivers ---- */
    NetRecv_Init(&r);
    feed(&r, 0, 5, NET_RECV_DELIVER, 1);
    check(r.peer[0].next_seq == 6 && r.peer[0].ack_seq == 5, "first contact sets next/ack");
    check(NetRecv_TakeAck(&r, 0, &ack) && ack == 5, "first contact queues ack=5");
    check(!NetRecv_TakeAck(&r, 0, &ack), "ack taken once");

    /* ---- in-order delivery ---- */
    feed(&r, 0, 6, NET_RECV_DELIVER, 1);
    feed(&r, 0, 7, NET_RECV_DELIVER, 1);
    check(r.delivered == 3, "three delivered in order");
    check(NetRecv_TakeAck(&r, 0, &ack) && ack == 7, "ack tracks highest contiguous");

    /* ---- duplicate: a seq below next_seq was already delivered ---- */
    feed(&r, 0, 7, NET_RECV_DUPLICATE, 0);
    feed(&r, 0, 6, NET_RECV_DUPLICATE, 0);
    check(r.duplicates == 2, "two duplicates counted");
    check(NetRecv_TakeAck(&r, 0, &ack) && ack == 7, "duplicate re-acks the run");

    /* ---- gap ahead inside the window, then filled ---- */
    feed(&r, 0, 9, NET_RECV_GAP, 0);          /* next_seq=8, diff=1 */
    feed(&r, 0, 9, NET_RECV_DUPLICATE, 0);    /* repeated gap-ahead deduped */
    check(r.gaps == 1, "one gap recorded");
    feed(&r, 0, 8, NET_RECV_DELIVER, 1);      /* fill the gap */
    feed(&r, 0, 9, NET_RECV_DELIVER, 1);      /* now in order */
    check(r.peer[0].next_seq == 10, "gap fill advances next_seq");

    /* ---- out-of-window future ---- */
    feed(&r, 1, 1000, NET_RECV_DELIVER, 1);   /* peer1 baseline next=1001 */
    feed(&r, 1, 1001 + 31, NET_RECV_GAP, 0);  /* diff 31 < 32 -> gap */
    feed(&r, 1, 1001 + 32, NET_RECV_OUT_OF_WINDOW, 0); /* diff 32 -> reject */
    check(r.out_of_window == 1, "out-of-window future rejected");

    /* ---- stale (far below next_seq) vs duplicate (within window) ---- */
    /* peer1 next_seq is still 1001 (gaps not delivered). */
    feed(&r, 1, 1001 - 32, NET_RECV_DUPLICATE, 0);   /* behind 32 -> dup */
    feed(&r, 1, 1001 - 33, NET_RECV_STALE, 0);       /* behind 33 -> stale */
    check(r.stale == 1, "stale below window counted");

    /* ---- bad peer index ---- */
    feed(&r, -1, 3, NET_RECV_BAD_SEQ, 0);
    feed(&r, NET_RECV_MAX_PEERS, 3, NET_RECV_BAD_SEQ, 0);
    check(r.bad_seq == 2, "bad peer index rejected");

    /* ---- uint32 wrap ---- */
    NetRecv_Init(&r);
    feed(&r, 2, 0xFFFFFFFEu, NET_RECV_DELIVER, 1);
    feed(&r, 2, 0xFFFFFFFFu, NET_RECV_DELIVER, 1);
    feed(&r, 2, 0u,          NET_RECV_DELIVER, 1);   /* wraps through zero */
    feed(&r, 2, 1u,          NET_RECV_DELIVER, 1);
    check(r.peer[2].next_seq == 2, "sequence wraps through zero");
    /* wrap-safe duplicate: 0xFFFFFFFE is behind next_seq=2 by 4 (within window) */
    feed(&r, 2, 0xFFFFFFFEu, NET_RECV_DUPLICATE, 0);
    /* wrap-safe stale: far behind across the wrap */
    feed(&r, 2, 0xFFFFFF00u, NET_RECV_STALE, 0);
    check(r.stale == 1, "wrap-safe stale across zero");

    /* ---- Reset clears state and counters ---- */
    NetRecv_Reset(&r);
    check(r.delivered == 0 && r.duplicates == 0 && r.stale == 0 &&
          r.gaps == 0 && r.out_of_window == 0 && r.bad_seq == 0 &&
          r.peer[0].active == 0, "Reset zeroes state and counters");

    /* ---- NULL safety ---- */
    check(NetRecv_Seen(NULL, 0, 1, NULL) == NET_RECV_BAD_SEQ, "NULL recv is bad-seq");
    check(!NetRecv_TakeAck(NULL, 0, &ack), "NULL take-ack returns 0");

    printf("\nnet_recv: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
