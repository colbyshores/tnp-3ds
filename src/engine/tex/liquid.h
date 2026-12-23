/*
 * liquid.h — TEXT\LIQUID.TXT: textures that move, and what the faces wearing them do.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 *
 * Each line names a texture and gives amplitude, speed, u and v scroll and a damage class.
 * Retail reads it at 0x483e.. (decomp 114786-114900) and marks every face that wears one of
 * them while it loads the map (124411, 124981-125030):
 *   - "mud00": the picture is warped along a sine every frame (0x4860c0);
 *   - "elec0%d": a sequence, elec01 ... elec0<amplitude>, `speed` pictures a second.
 * Such a face is never lit (FF_NOLIGHTMAP), always uses mip 0, and carries the damage class in
 * bits 25-27; the mover sends an actor that touches one a message now and then (world_collide.c
 * surface_contact), and what that does is up to the scripts.
 *
 * Portable C11; the engine's own lanes only.
 */
#ifndef TNP_LIQUID_H
#define TNP_LIQUID_H

#include <stdint.h>

#include "map.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LIQUID_DAMAGE_SHIFT 25                /* face flags 0x0e000000 */

typedef struct LiquidImage {
    const uint8_t *pixels;                    /* mip 0, width bytes a row; valid for this time */
    int            width, height;             /* powers of two */
    int            sequence;                  /* 1 = a sequence, 0 = warped */
} LiquidImage;

/* The entry for a texture name as the map has it ("Elec01"), or -1. Reads the list at the
 * first call; without a pack there is none. */
int Tex_LiquidFind(const char *texture);

/* The flags of a face that wears `texture`: FF_LIQUID, FF_NOLIGHTMAP and the damage class are
 * added for an entry of the list, the others come back as they are. For Map_SetFaceFlagsHook. */
uint32_t Tex_LiquidFaceFlags(const char *texture, uint32_t flags);

/* The picture of an entry at `seconds` of level time. 0 = not available. */
int Tex_LiquidImage(int entry, float seconds, LiquidImage *out);

/* The same for a chip (0x493b80): a warped liquid is one of LIQUID_GPU_FRAMES ready pictures, `frame`,
 * and its scroll comes apart from it, to be added to (u, v). A sequence has its picture in `frame`, too.
 * 0 = there is no such entry. */
#define LIQUID_GPU_FRAMES 8
int Tex_LiquidChip(int entry, float seconds, int *frame, float scroll[2], int *sequence);
/* That picture: width * height bytes into `out`, or its size only (out NULL). 0 = not available. */
int Tex_LiquidChipImage(int entry, int frame, int *width, int *height, uint8_t *out);

/* Give back textures and buffers (a level ends); the list stays. */
void Tex_LiquidFlush(void);

/* Retail's row and column source offsets for one warped texel (0x4860c0), for the tests. */
void Tex_LiquidWarpTexel(int amplitude, int phase, int uScroll, int vScroll, int width, int height,
                      int x, int y, int *srcX, int *srcY);

#ifdef __cplusplus
}
#endif

#endif /* TNP_LIQUID_H */
