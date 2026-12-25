/*
 * logbuf.h - the log's two buffers, without a line of 3DS code so that a desktop test covers it.
 *
 * Provenance: original.
 *
 * One half takes new lines while the other is on its way to the card. The caller holds a lock
 * around every call; the write itself happens outside of it, on a half that nobody else touches.
 * What a write does not get rid of stays in its half and goes first next time. When both halves
 * are full, lines are turned away and counted, and the count is logged as soon as there is room.
 */
#ifndef TNP_LOGBUF_H
#define TNP_LOGBUF_H

#include <stdint.h>
#include <string.h>

#define LOG_BYTES 65536u
typedef struct {
    uint32_t used[2];
    int      now;                       /* the half that is being filled */
    uint32_t lost;                      /* lines turned away, not reported yet */
    uint64_t at;                        /* where the next write goes in the file */
    char     buf[2][LOG_BYTES];
} LogBuf;

static inline void logbuf_put(LogBuf *b, const char *line, uint32_t n)
{
    char *to = b->buf[b->now] + b->used[b->now];

    memcpy(to, line, n);
    to[n] = '\n';
    b->used[b->now] += n + 1u;
}

/* Add a line. 0 = no room in this half; write something, then try again. */
static inline int logbuf_add(LogBuf *b, const char *line, uint32_t n)
{
    char     note[40] = "(log: lines lost: ";
    uint32_t k = 18u, v, digit;

    if (n > LOG_BYTES / 4u)
        n = LOG_BYTES / 4u;
    if (b->used[b->now] + n + 1u + sizeof note > LOG_BYTES)
        return 0;
    if (b->lost != 0u) {
        for (digit = 1000000000u; digit > 1u && b->lost < digit; digit /= 10u)
            ;
        for (v = b->lost; digit != 0u; v %= digit, digit /= 10u)
            note[k++] = (char)('0' + v / digit);
        note[k++] = ')';
        logbuf_put(b, note, k);
        b->lost = 0u;
    }
    logbuf_put(b, line, n);
    return 1;
}

/* The half to write next, -1 when there is nothing: what an earlier write left over, or else
 * the half being filled, which changes places with the empty one. */
static inline int logbuf_take(LogBuf *b)
{
    const int other = b->now ^ 1;

    if (b->used[other] != 0u)
        return other;
    if (b->used[b->now] == 0u)
        return -1;
    b->now = other;
    return other ^ 1;
}

/* The card took the first `n` bytes of a half that is not being filled. */
static inline void logbuf_wrote(LogBuf *b, int half, uint32_t n)
{
    if (n > b->used[half])
        n = b->used[half];
    b->at += n;
    b->used[half] -= n;
    if (n != 0u && b->used[half] != 0u)
        memmove(b->buf[half], b->buf[half] + n, b->used[half]);
}

#endif /* TNP_LOGBUF_H */
