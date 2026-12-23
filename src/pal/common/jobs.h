/*
 * jobs.h - what jobs.c has beyond pal.h, for the backends.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_JOBS_H
#define TNP_PAL_JOBS_H

#include "../pal.h"

/* The helper thread's life: jobs_run is its body and returns after jobs_quit. jobs_start tells the
 * rest that it is there. */
void jobs_start(void);
void jobs_run(void);
void jobs_quit(void);

/* One thing for the helper to do while no row is open; jobs_later_wait comes back when it is done.
 * Without a helper it is done at once. */
void jobs_later(void (*fn)(void *ctx), void *ctx);
void jobs_later_wait(void);

/* A whole row that nobody waits for: fn for the items 0..n-1, then last(ctx), on the processor that
 * did the last of them. Opening the next row waits, and so does jobs_wait, for this and for the
 * later thing. */
void jobs_row(pal_job_fn fn, int n, void (*last)(void *ctx), void *ctx);
void jobs_wait(void);

#endif /* TNP_PAL_JOBS_H */
