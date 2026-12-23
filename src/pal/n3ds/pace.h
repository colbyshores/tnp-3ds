/*
 * pace.h - which of the top screen's three buffers is where, and when the next picture is shown.
 * Apart from pal_n3ds.c so that tests/pace_selftest.c can run it on the desktop.
 *
 * A buffer is free, being written, `ready` (finished, waits for its turn), `sent` (handed to the
 * system, which shows it from its next refresh on) or `seen`. pace_refresh runs once in each refresh
 * and sends the ready picture when `period` refreshes have gone by since it sent the last one, or as
 * soon after that as there is one: with a period of 2 a picture stays for two refreshes, 30 a second,
 * and for three when the next one is late. With 0 or 1 it sends at every refresh.
 *
 * Nobody has to wait for a buffer: pace_take always has one. When a picture is still ready then, its
 * buffer is taken back, and it is never seen. Whoever does not want that waits while pace_full.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_PACE_H
#define TNP_PAL_PACE_H

typedef struct {
    unsigned period, now, last;           /* refreshes; `last` = when a picture was sent */
    int      ready, sent, seen;           /* buffers 0..2, -1 = none */
    int      any;                         /* a picture has been sent */
    unsigned stuck;                       /* refreshes in a row at which the system had not taken it */
    unsigned stayed[4];                   /* pictures that stayed 1, 2, 3, more refreshes */
    unsigned lost;                        /* taken back */
} Pace;

enum { PACE_STUCK = 30 };                 /* half a second */

/* `front` is the buffer that is on the screen already, or -1. */
static void pace_init(Pace *p, unsigned period, int front)
{
    static const Pace none = { 0, 0, 0, -1, -1, -1, 0, 0, { 0, 0, 0, 0 }, 0 };

    *p = none;
    p->period = period;
    p->seen = front;
}

/* The system had the screens and has given them back; what was sent before may be forgotten. Returns
 * the buffer to send once more, or -1. */
static int pace_back(Pace *p)
{
    if (p->sent >= 0)
        p->seen = p->sent;
    p->sent = -1;
    p->stuck = 0;
    return p->seen;
}

/* A buffer to write the next picture into. */
static int pace_take(Pace *p)
{
    int i = p->ready;

    if (i >= 0) {
        p->ready = -1;
        p->lost++;
        return i;
    }
    for (i = 0; i == p->sent || i == p->seen; i++) { }
    return i;
}

/* It is finished. */
static void pace_ready(Pace *p, int buffer) { p->ready = buffer; }

/* The game is a whole picture ahead. */
static int pace_full(const Pace *p) { return p->ready >= 0; }

/* A refresh has begun; `pending`: the system has not taken the sent picture yet. Returns the buffer to
 * send now, or -1. A system that never takes it does not hold up the pictures for good. */
static int pace_refresh(Pace *p, int pending)
{
    const unsigned stay = ++p->now - p->last;

    p->stuck = pending ? p->stuck + 1u : 0u;
    if (pending && p->stuck < PACE_STUCK)
        return -1;
    p->stuck = 0;
    if (p->sent >= 0) {
        p->seen = p->sent;
        p->sent = -1;
    }
    if (p->ready < 0 || (p->any && stay < p->period))
        return -1;
    if (p->any)
        p->stayed[stay < 4u ? (stay != 0u ? stay - 1u : 0u) : 3u]++;
    p->any = 1;
    p->last = p->now;
    p->sent = p->ready;
    p->ready = -1;
    return p->sent;
}

#endif /* TNP_PAL_PACE_H */
