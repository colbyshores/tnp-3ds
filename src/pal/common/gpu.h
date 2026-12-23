/*
 * gpu.h - what the backends' PAL_Gpu_* have in common.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_GPU_H
#define TNP_PAL_GPU_H

#include "../pal.h"

#ifndef PAL_GPU_TEXTURES                  /* the 3DS has less room, see its Makefile */
#define PAL_GPU_TEXTURES 4096             /* handles; 0 is none */
#define PAL_GPU_VERTICES 32768            /* of one picture's own */
#define PAL_GPU_INDICES  (3 * 65536)
#endif

/* What pal.h allows: sides of 8 to 1024, powers of two, and no mip with a side under 8. */
static inline int gpu_size_ok(int w, int h, int mips)
{
    return w >= 8 && h >= 8 && w <= 1024 && h <= 1024 && (w & (w - 1)) == 0 && (h & (h - 1)) == 0 && mips >= 1 &&
           mips <= 8 && w >> (mips - 1) >= 8 && h >> (mips - 1) >= 8;
}

#endif /* TNP_PAL_GPU_H */
