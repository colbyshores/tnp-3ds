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

#endif /* TNP_PAL_GPU_H */
