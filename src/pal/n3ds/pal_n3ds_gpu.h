/*
 * pal_n3ds_gpu.h - between pal_n3ds.c, which has the top screen's buffers, and pal_gpu_n3ds.c.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_N3DS_GPU_H
#define TNP_PAL_N3DS_GPU_H

#include <3ds.h>

/* pal_n3ds.c */
void n3ds_top_turn(void);                 /* before a picture: HOME, and waiting while one is ready already */
int  n3ds_top_take(void);                 /* a buffer for the next picture */
u16 *n3ds_top_buffer(int i);
u16 *n3ds_top_right(int i);               /* the same for the right eye; NULL = there was no memory for it */
enum { N3DS_FLAT, N3DS_DEEP, N3DS_WIDE }; /* a picture of 400 x 240, one for each eye, one of 800 x 240 */
void n3ds_top_ready(int i, int kind);     /* it holds one; from any thread */
u16 *n3ds_top_newest(int *wide);          /* the last that was ready, whoever made it; NULL = none yet */
void n3ds_board_wait(void);               /* the keyboard that is up beside the game is closed: the player does that */
void n3ds_top_refresh(void);              /* put its handler for the screen's refresh in place again */

/* Out of the processor's cache, for the chip or the screens. */
void n3ds_second(void);                   /* the changed rows of the lower screen, when a picture is on its way */
void n3ds_flush(const void *p, u32 size);

/* pal_gpu_n3ds.c: wait until no picture is under way. Nothing when the chip is not in use. */
void n3ds_gpu_idle(void);

/* pal_n3ds_heap.c: 1 = there is much memory for the chip (a New 3DS). */
int n3ds_large(void);

#endif /* TNP_PAL_N3DS_GPU_H */
