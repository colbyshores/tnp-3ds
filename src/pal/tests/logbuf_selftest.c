/*
 * logbuf_selftest.c - the 3DS log's buffers (n3ds/logbuf.h) against a card that misbehaves.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <string.h>

#include "../n3ds/logbuf.h"

static int failures, checks;
#define CHECK(cond, name) \
    do { checks++; if (!(cond)) { failures++; printf("FAIL: %s\n", name); } } while (0)

static LogBuf b;
static char   card[1 << 21];
static int    take_most;                    /* bytes the card accepts per write, -1 = all */

/* One round of the writer. */
static int flush(void)
{
    int pass;

    for (pass = 0; pass < 2; pass++) {
        const int half = logbuf_take(&b);
        uint32_t  n;

        if (half < 0)
            return 1;
        n = b.used[half];
        if (take_most >= 0 && n > (uint32_t)take_most)
            n = (uint32_t)take_most;
        memcpy(card + b.at, b.buf[half], n);
        if (n < b.used[half]) {
            logbuf_wrote(&b, half, n);
            return 0;
        }
        logbuf_wrote(&b, half, n);
    }
    return 1;
}

static int line(int k)
{
    char text[64];
    int  stuck = 0;
    const int n = snprintf(text, sizeof text, "line %d ..........................", k);

    for (;;) {                              /* as log_append does */
        const int added = logbuf_add(&b, text, (uint32_t)n);

        if (added || stuck) {
            b.lost += !added;
            return added;
        }
        stuck = !flush();
    }
}

/* Lines 0..n-1 in order on the card; the first missing one, or n. */
static int in_order(int n)
{
    const char *p = card;
    int         k, got, len;

    for (k = 0; k < n; k++, p += len + 1) {
        const char *end = strchr(p, '\n');

        if (end == NULL || sscanf(p, "line %d", &got) != 1 || got != k)
            return k;
        len = (int)(end - p);
    }
    return n;
}

static void fresh(int most)
{
    memset(&b, 0, sizeof b);
    memset(card, 0, sizeof card);
    take_most = most;
}

enum { MANY = 4 * LOG_BYTES / 32 };          /* lines: twice what both halves hold */

int main(void)
{
    static const char tail[] = "after\n";
    int k, kept;

    fresh(-1);
    for (k = 0; k < 3000; k++) (void)line(k);
    CHECK(flush() && in_order(3000) == 3000 && b.lost == 0, "a good card: every line, in order");

    fresh(0);                               /* every write fails for a while */
    for (k = 0; k < 300; k++) { (void)line(k); if (k % 10 == 0) (void)flush(); }
    CHECK(b.at == 0 && card[0] == 0, "nothing arrives");
    take_most = -1;
    CHECK(flush() && in_order(300) == 300, "a failed write is repeated, nothing is lost");

    fresh(100);                             /* writes are cut short */
    for (k = 0; k < 300; k++) (void)line(k);
    while (!flush())
        ;
    CHECK(in_order(300) == 300 && b.at == strlen(card), "short writes go on where they stopped");

    fresh(0);
    for (k = 0, kept = 0; k < MANY; k++) kept += line(k);
    CHECK(kept < MANY && b.lost == (uint32_t)(MANY - kept), "a dead card: lines are turned away and counted");
    take_most = -1;
    CHECK(flush(), "it comes back");
    CHECK(logbuf_add(&b, tail, 5) && flush() && in_order(kept) == kept, "the lines before are there");
    {
        char want[64];

        snprintf(want, sizeof want, "(log: lines lost: %d)\nafter\n", MANY - kept);
        CHECK(strstr(card, want) != NULL, "and the number of the others");
    }
    CHECK(logbuf_take(&b) < 0, "nothing left to write");
    printf("logbuf_selftest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
