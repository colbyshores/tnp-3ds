/*
 * jobs_selftest.c - the rows of common/jobs.c, with a helper thread and without.
 *
 * Built twice: with -DPAL_JOBS_PTHREAD (a second processor) and plain (none).
 *
 * Provenance: original.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../common/jobs.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

void PAL_Video_Update(void) { }

#define MANY 512
typedef struct {
    atomic_int did[MANY], all, lasts, early, *hold;
    int        n;                           /* what `last` expects to find done */
} Work;

static void item(void *ctx, int i)
{
    Work *w = (Work *)ctx;

    while (w->hold != NULL && atomic_load(w->hold)) { }
    atomic_fetch_add(&w->did[i], 1);
    atomic_fetch_add(&w->all, 1);
}

static void last(void *ctx)
{
    Work *w = (Work *)ctx;

    if (atomic_load(&w->all) != w->n)
        atomic_fetch_add(&w->early, 1);
    atomic_fetch_add(&w->lasts, 1);
}

static int once(const Work *w, int n)
{
    int i;

    for (i = 0; i < MANY; i++)
        if (atomic_load(&w->did[i]) != (i < n))
            return 0;
    return 1;
}

static void later(void *ctx) { atomic_fetch_add((atomic_int *)ctx, 1); }

static void test_rows(void)
{
    static Work w, left[2];
    int         round, ok = 1, okLeft = 1, okLast = 1;
    unsigned    r = 1;

    for (round = 0; round < 3000; round++) {
        int n = 0, k, parts;

        /* A row in several parts, waited for now and then. */
        memset(&w, 0, sizeof w);
        r = r * 1103515245u + 12345u;
        parts = 1 + (int)(r >> 16) % 5;
        PAL_Jobs_Open(item, &w);
        for (k = 0; k < parts; k++) {
            const int more = (int)(r >> (8 + k)) % 40;

            PAL_Jobs_Add(more);
            n += more;
            if ((r >> k) & 1u) {
                PAL_Jobs_Wait();
                ok = ok && atomic_load(&w.all) == n;
            }
        }
        PAL_Jobs_Close();
        ok = ok && once(&w, n);
        /* One that is left behind: it goes on beside the next round's, and is over when the
         * next one but one begins. */
        k = round & 1;
        if (round >= 2) {
            okLeft = okLeft && once(&left[k], left[k].n);
            okLast = okLast && atomic_load(&left[k].lasts) == 1 && atomic_load(&left[k].early) == 0;
        }
        jobs_wait();
        memset(&left[k], 0, sizeof left[k]);
        left[k].n = (int)(r >> 20) % 17;    /* 0, too */
        jobs_row(item, left[k].n, last, &left[k]);
    }
    PAL_Jobs_Settle();
    CHECK(ok);
    CHECK(okLeft);
    CHECK(okLast);
    CHECK(atomic_load(&left[1].lasts) == 1);
}

/* The next row does not wait for one that was left, if there is somebody to go on with it. */
static void test_beside(void)
{
    static Work slow, quick;
    atomic_int  hold = PAL_Jobs_Helper(), flag = 0;

    memset(&slow, 0, sizeof slow);
    memset(&quick, 0, sizeof quick);
    slow.hold = &hold;
    slow.n = 1;
    jobs_row(item, 1, last, &slow);
    CHECK(atomic_load(&slow.lasts) == !PAL_Jobs_Helper());
    PAL_Jobs_Open(item, &quick);
    PAL_Jobs_Add(20);
    PAL_Jobs_Close();                       /* comes back while the other one is held up */
    CHECK(once(&quick, 20));
    CHECK(atomic_load(&slow.lasts) == !PAL_Jobs_Helper());
    atomic_store(&hold, 0);
    PAL_Jobs_Settle();
    CHECK(atomic_load(&slow.lasts) == 1 && atomic_load(&slow.early) == 0 && once(&slow, 1));
    jobs_later(later, &flag);
    jobs_later_wait();
    CHECK(atomic_load(&flag) == 1);
}

/* Rows so short that the waiting begins just as the last item, or what comes last, ends: nobody may
 * go to sleep over that. */
static void test_brink(void)
{
    static Work   w;
    int           round, ok = 1;
    volatile int  idle;

    for (round = 0; round < 200000; round++) {
        atomic_store(&w.all, 0);
        atomic_store(&w.did[0], 0);
        w.n = 1;
        if (round & 1) {
            jobs_row(item, 1, last, &w);
            for (idle = 0; idle < round / 2 % 97; idle++) { }
            PAL_Jobs_Settle();
        } else {
            PAL_Jobs_Open(item, &w);
            PAL_Jobs_Add(1);
            for (idle = 0; idle < round / 2 % 97; idle++) { }
            PAL_Jobs_Close();
        }
        ok = ok && atomic_load(&w.did[0]) == 1;
    }
    CHECK(ok && atomic_load(&w.lasts) == 100000 && atomic_load(&w.early) == 0);
}

#ifdef PAL_JOBS_PTHREAD
/* The system stops the helper between its look at a row and its claim (JOBS_PAUSE in jobs.c), for so
 * long that the row is over and the next one has begun. */
static __thread int t_helper;
static atomic_int   g_stop, g_stopped;
void jobs_pause(void);
void jobs_pause(void)
{
    if (!t_helper || !atomic_load(&g_stop))
        return;
    atomic_store(&g_stopped, 1);
    while (atomic_load(&g_stop)) { }
}

static void test_late_claim(void)
{
    static Work w[2];
    int         left;                       /* 1: the new row is one with something to do last */

    for (left = 0; left < 2; left++) {
        memset(w, 0, sizeof w);
        atomic_store(&g_stopped, 0);
        atomic_store(&g_stop, 1);
        PAL_Jobs_Open(item, &w[0]);
        PAL_Jobs_Add(1);
        while (!atomic_load(&g_stopped)) { }
        PAL_Jobs_Close();                   /* the game does it by itself */
        CHECK(once(&w[0], 1));
        w[1].n = 3;
        PAL_Jobs_Open(item, &w[1]);         /* in the same place, and still without items */
        atomic_store(&g_stop, 0);
        usleep(20000);
        CHECK(once(&w[1], 0));
        if (left) {
            jobs_row(item, 3, last, &w[1]);
            PAL_Jobs_Settle();
            CHECK(atomic_load(&w[1].lasts) == 1 && atomic_load(&w[1].early) == 0);
        } else {
            PAL_Jobs_Add(3);
            PAL_Jobs_Close();
        }
        CHECK(once(&w[0], 1) && once(&w[1], 3));
    }
}
#endif

/* Items that need the first one: with PAL_Jobs_Reach before the caller's own, none begins before it is done. */
typedef struct { atomic_int first, second, early, did; } Needs;
static void needing(void *ctx, int i)
{
    Needs       *n = ctx;
    volatile int idle;

    if (i == 0) {
        for (idle = 0; idle < 60; idle++) { }
        atomic_store(&n->first, 1);
        return;
    }
    atomic_fetch_add(&n->early, !atomic_load(&n->first));
    atomic_fetch_add(&n->did, 1);
}

static void test_reach(void)
{
    static Needs n;
    int          round, ok = 1;
    volatile int idle;

    for (round = 0; round < 100000; round++) {
        atomic_store(&n.first, 0);
        atomic_store(&n.did, 0);
        PAL_Jobs_Open(needing, &n);
        PAL_Jobs_Add(3);
        for (idle = 0; idle < round % 151; idle++) { }
        PAL_Jobs_Reach(1);
        ok = ok && atomic_load(&n.first) == 1;
        PAL_Jobs_Wait();
        ok = ok && atomic_load(&n.did) == 2;
    }
    CHECK(ok && atomic_load(&n.early) == 0);
}

static void test_update(void)
{
    static Work w;
    int         round;

    for (round = 0; round < 2; round++) {
        memset(&w, 0, sizeof w);
        w.n = 9;
        PAL_Video_UpdateAfter(item, 9, last, &w);
        jobs_wait();
        CHECK(once(&w, 9) && atomic_load(&w.lasts) == 1 && atomic_load(&w.early) == 0);
    }
}

#ifdef PAL_JOBS_PTHREAD
#include <pthread.h>
static void *helper(void *unused)
{
    t_helper = 1;
    jobs_run();
    return unused;
}
#endif

int main(void)
{
    (void)alarm(60);                        /* two that wait for each other: a failure, too */
#ifdef PAL_JOBS_PTHREAD
    pthread_t thread;

    CHECK(PAL_Jobs_Helper() == 0);
    test_rows();                            /* the helper could not be had */
    jobs_start();
    if (pthread_create(&thread, NULL, helper, NULL) != 0)
        return 2;
    CHECK(PAL_Jobs_Helper() == 1);
#endif
    test_rows();
    test_beside();
    test_brink();
    test_reach();
    test_update();
#ifdef PAL_JOBS_PTHREAD
    test_late_claim();
#endif
#ifdef PAL_JOBS_PTHREAD
    jobs_quit();
    pthread_join(thread, NULL);
    CHECK(PAL_Jobs_Helper() == 0);
    test_rows();                            /* and after it is gone */
#endif
    printf("jobs_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
