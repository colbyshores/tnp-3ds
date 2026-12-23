/* mipgen.h — .TEX writer: one indexed texture and its three smaller mips
 * (research/notes/formats/tex.md; behaviour specified by MIPGEN.POC).
 * Provenance: spec-derived (tex.md; behaviour of MIPGEN.POC). */
#ifndef TNP_TOOL_MIPGEN_H
#define TNP_TOOL_MIPGEN_H

#include "image.h"

#define TEX_DIM_MIN 8             /* mip 3 must be at least 1x1             */
#define TEX_DIM_MAX 512           /* the largest side MIPGEN accepts        */

/* Halve w x h indices into (w/2) x (h/2): the average of the texels that are
 * not index 0 in each 2x2 block, as the nearest palette colour and never 0;
 * a block of only index 0 stays 0. */
void mip_halve(const uint8_t *src, int w, int h, const uint8_t pal[PAL_BYTES],
               uint8_t *dst);

/* Write the file for `mip0`. mips[1..3] may supply finished levels; a NULL one
 * is computed from the level above it. */
int tex_build(const uint8_t *mip0, int w, int h, const uint8_t pal[PAL_BYTES],
              const uint8_t *const mips[4], outbuf_t *out, tool_err err);

/* Views into a .TEX image; checks the header and the tiling. */
int tex_open(const uint8_t *d, size_t n, int *w, int *h,
             const uint8_t *mips[4], tool_err err);

#endif /* TNP_TOOL_MIPGEN_H */
