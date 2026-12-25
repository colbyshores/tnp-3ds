/*
 * jobs.c - a row of work shared by two processors (pal.h, PAL_Jobs_*).
 *
 * The items are numbers. `ready` is how many there are, `taken` how many somebody has begun, `done`
 * how many are finished. Each side takes the next one when it has time, so it does not matter how
 * much of the second processor the system lets us have: at worst the game does everything itself.
 *
 * `ready` and `taken` carry the number of the row in their upper half. The system may stop the helper
 * for any time between its look at them and its claim; by then the row may be over and its place
 * taken by the next one, and the claim has to fail.
 *
 * There are two rows, because one that nobody waits for (jobs_row) may still go on while the game
 * fills the next. The helper looks at the older one first.
 *
 * Provenance: original.
 */
#include <stdatomic.h>
#include <stddef.h>

#include "../pal.h"
#include "jobs.h"

#ifdef __3DS__
#include <3ds.h>
static LightEvent g_wake, g_idle;
#define EVENTS_INIT()  (LightEvent_Init(&g_wake, RESET_ONESHOT), LightEvent_Init(&g_idle, RESET_ONESHOT))
#define SIGNAL(e)      LightEvent_Signal(e)
#define AWAIT(e)       LightEvent_Wait(e)
#elif defined(PAL_JOBS_PTHREAD)         /* for the tests */
#include <pthread.h>
typedef struct { pthread_mutex_t m; pthread_cond_t c; int on; } Event;
static Event g_wake = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Event g_idle = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static void SIGNAL(Event *e)
{
    pthread_mutex_lock(&e->m);
    e->on = 1;
    pthread_cond_signal(&e->c);
    pthread_mutex_unlock(&e->m);
}
static void AWAIT(Event *e)
{
    pthread_mutex_lock(&e->m);
    while (!e->on)
        pthread_cond_wait(&e->c, &e->m);
    e->on = 0;
    pthread_mutex_unlock(&e->m);
}
#define EVENTS_INIT()  ((void)0)
#else
#define NO_HELPER
#endif

typedef struct {
    pal_job_fn  fn;
    void       *ctx;
    int         added;                  /* the game's own count: `ready` without a load */
    void      (*last)(void *ctx);       /* what to do after item `added` - 1, see jobs_row */
    unsigned    no;                     /* the row's number << 16 */
    atomic_uint ready, taken;           /* no | how many */
    atomic_int  done;
    atomic_int  left;                   /* 1 = `last` has not been done yet */
} Row;

#ifndef NO_HELPER
static Row  g_row[2];
static Row *g_now = &g_row[0];          /* the game's; the other one is older, or empty */
static struct {
    int           up;
    atomic_int    old;                  /* which row the helper looks at first */
    atomic_int    quit;
    atomic_int    asleep;               /* the helper waits, or is about to */
    atomic_int    waiting;              /* the game waits for the last item */
    void        (*fn)(void *);
    void         *ctx;
    atomic_int    later;                /* 1 = fn is to be done */
} H;

#ifdef JOBS_PAUSE                       /* the test stops the helper there */
void JOBS_PAUSE(void);
#else
#define JOBS_PAUSE() ((void)0)
#endif

/* Is there an item to take? Both numbers of the same row, or no. */
static int more(unsigned taken, unsigned ready)
{
    return taken >> 16 == ready >> 16 && taken < ready;
}

/* Do one item. 0 = there is none. */
static int take(Row *r)
{
    unsigned at = atomic_load_explicit(&r->taken, memory_order_acquire);
    int      added;
    void   (*last)(void *);

    do {
        if (!more(at, atomic_load_explicit(&r->ready, memory_order_acquire)))
            return 0;
        JOBS_PAUSE();
    } while (!atomic_compare_exchange_weak_explicit(&r->taken, &at, at + 1u, memory_order_acquire,
                                                    memory_order_acquire));
    r->fn(r->ctx, (int)(at & 0xffffu));
    last = r->last;                     /* the row may be gone once this item counts as done */
    added = last != NULL ? r->added : 0;
    /* These two in the strictest order: the helper looks at H.waiting next, and the game says there
     * that it waits before it looks at these. One of them has to see what the other did. */
    if (atomic_fetch_add(&r->done, 1) + 1 == added) {
        last(r->ctx);
        atomic_store(&r->left, 0);
    }
    return 1;
}

static int any(const Row *r)
{
    return more(atomic_load(&r->taken), atomic_load(&r->ready));
}

void jobs_start(void)
{
    EVENTS_INIT();
    g_row[0].added = g_row[1].added = 0;    /* rows from before are done */
    atomic_store(&H.quit, 0);
    H.up = 1;
}

void jobs_run(void)
{
    while (!atomic_load(&H.quit)) {
        Row *old = &g_row[atomic_load(&H.old)];
        int  did = 1;

        if (atomic_load(&H.later)) {
            H.fn(H.ctx);
            atomic_store(&H.later, 0);
        } else {
            did = take(old) || take(&g_row[old == &g_row[0]]);
        }
        if (did) {
            if (atomic_load(&H.waiting))
                SIGNAL(&g_idle);
            continue;
        }
        /* Said first, looked again after: work that came between the two looks is not missed. */
        atomic_store(&H.asleep, 1);
        if (!atomic_load(&H.later) && !atomic_load(&H.quit) && !any(&g_row[0]) && !any(&g_row[1]))
            AWAIT(&g_wake);
        atomic_store(&H.asleep, 0);
    }
}

static void wake(void)
{
    if (atomic_exchange(&H.asleep, 0))
        SIGNAL(&g_wake);
}

void jobs_quit(void)
{
    if (!H.up)
        return;
    jobs_wait();
    H.up = 0;
    atomic_store(&H.quit, 1);
    SIGNAL(&g_wake);
}

/* Is the row done, or for NULL the later thing? */
static int finished(const Row *r)
{
    return r == NULL ? !atomic_load(&H.later)
                     : atomic_load(&r->done) >= r->added && !atomic_load(&r->left);
}

static void wait_for(Row *r)
{
    while (r != NULL && take(r)) { }
    while (!finished(r)) {
        atomic_store(&H.waiting, 1);
        if (!finished(r))
            AWAIT(&g_idle);
        atomic_store(&H.waiting, 0);
    }
}

void jobs_later(void (*fn)(void *ctx), void *ctx)
{
    jobs_later_wait();
    if (!H.up) {
        fn(ctx);
        return;
    }
    H.fn = fn;
    H.ctx = ctx;
    atomic_store(&H.later, 1);
    wake();
}

void jobs_later_wait(void)
{
    if (H.up)
        wait_for(NULL);
}

int PAL_Jobs_Helper(void) { return H.up; }

void PAL_Jobs_Open(pal_job_fn fn, void *ctx)
{
    Row *r = g_now;

    if (H.up && r->last != NULL && !finished(r)) {      /* that one goes on behind our back */
        r = &g_row[r == &g_row[0]];
        atomic_store(&H.old, (int)(g_now - g_row));
    }
    if (H.up)
        wait_for(r);
    g_now = r;
    r->no += 1u << 16;
    atomic_store(&r->ready, r->no);
    atomic_store(&r->done, 0);
    r->fn = fn;
    r->ctx = ctx;
    r->last = NULL;
    r->added = 0;
    atomic_store(&r->taken, r->no);
}

void PAL_Jobs_Add(int n)
{
    if (!H.up) {
        for (; n > 0; n--, g_now->added++)
            g_now->fn(g_now->ctx, g_now->added);
        return;
    }
    g_now->added += n;
    atomic_store(&g_now->ready, g_now->no | (unsigned)g_now->added);
    wake();
}

void PAL_Jobs_Wait(void)
{
    if (H.up)
        wait_for(g_now);
}

/* The game takes none here: the helper begins them in order and does one at a time, so when `done` is n it is the
 * first n that are. */
void PAL_Jobs_Reach(int n)
{
    Row *r = g_now;

    if (!H.up)
        return;
    while (atomic_load(&r->done) < n) {
        atomic_store(&H.waiting, 1);
        if (atomic_load(&r->done) < n)
            AWAIT(&g_idle);
        atomic_store(&H.waiting, 0);
    }
}

void PAL_Jobs_Settle(void)
{
    Row *old = &g_row[g_now == &g_row[0]];

    if (H.up && old->last != NULL)
        wait_for(old);
    if (H.up && g_now->last != NULL)
        wait_for(g_now);
}

void jobs_wait(void)
{
    PAL_Jobs_Settle();
    PAL_Jobs_Wait();
    jobs_later_wait();
}

void jobs_row(pal_job_fn fn, int n, void (*last)(void *ctx), void *ctx)
{
    PAL_Jobs_Open(fn, ctx);
    if (!H.up || n <= 0) {
        PAL_Jobs_Add(n);
        PAL_Jobs_Wait();
        last(ctx);
        return;
    }
    g_now->last = last;
    atomic_store(&g_now->left, 1);
    PAL_Jobs_Add(n);
}

#else                                   /* one processor */

static Row J;

void jobs_start(void) { }
void jobs_run(void) { }
void jobs_quit(void) { }
void jobs_later(void (*fn)(void *ctx), void *ctx) { fn(ctx); }
void jobs_later_wait(void) { }
int  PAL_Jobs_Helper(void) { return 0; }

void PAL_Jobs_Open(pal_job_fn fn, void *ctx)
{
    J.fn = fn;
    J.ctx = ctx;
    J.added = 0;
}
void PAL_Jobs_Add(int n)
{
    for (; n > 0; n--, J.added++)
        J.fn(J.ctx, J.added);
}
void PAL_Jobs_Wait(void) { }
void PAL_Jobs_Reach(int n) { (void)n; }
void PAL_Jobs_Settle(void) { }
void jobs_wait(void) { }
void jobs_row(pal_job_fn fn, int n, void (*last)(void *ctx), void *ctx)
{
    PAL_Jobs_Open(fn, ctx);
    PAL_Jobs_Add(n);
    last(ctx);
}

#endif

#ifndef __3DS__                         /* pal_n3ds.c has its own */
void PAL_Video_UpdateAfter(pal_job_fn fn, int n, void (*last)(void *ctx), void *ctx)
{
    jobs_wait();
#ifdef PAL_JOBS_PTHREAD                 /* the tests want it to go on by itself, not a window */
    PAL_Video_Update();
    jobs_row(fn, n, last, ctx);
#else
    jobs_row(fn, n, last, ctx);
    PAL_Jobs_Wait();
    PAL_Video_Update();
#endif
}
#endif

void PAL_Jobs_Close(void)
{
    PAL_Jobs_Wait();
}
