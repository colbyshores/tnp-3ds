/*
 * gpu_atlas.h - the fine shape of a map's light as textures: every face's lightmap samples, one byte
 * each, side by side on a few pages.
 *
 * Provenance: original.
 */
#ifndef TNP_GPU_ATLAS_H
#define TNP_GPU_ATLAS_H

#include <stdint.h>

#include "../map/map.h"

#define GPU_PAGE   1024
#define GPU_PAGES  4
#define GPU_NOPAGE 255

typedef struct { uint16_t x, y; uint8_t page; } GpuPlace;

/* Places for the lightmaps of all faces, the highest first, on shelves; place[face]. Returns the pages
 * used, or -1 without memory. GPU_NOPAGE: a face without a lightmap, one that does not fit, and (PORT
 * DECISION) one that glows, whose light changes: these keep the light of their corners alone. */
int GpuAtlas_Pack(const Map *map, GpuPlace *place);

/* Where a point of a face lies in its lightmap, in samples: 0 .. lightWidth - 1. */
void GpuAtlas_Sample(const MapFace *f, const float at[3], float out[2]);

/*
 * How bright a stored sample (0..127) is, on the scale of the corners' colours after the stretch. Both
 * come from the same lamps, but not by the same curve, so it is taken from the map itself: the mean of
 * the channels, none under ambient, over all corners whose nearest sample has that value.
 */
typedef struct { uint32_t sum[128], count[128]; } GpuBright;
/* Count a face's corners; `samples` is its decoded lightmap, `table` GpuLight_MapTable's. */
void GpuAtlas_Learn(GpuBright *b, const MapFace *f, const uint8_t *samples, const uint8_t table[256]);
void GpuAtlas_Brightness(const GpuBright *b, uint8_t bright[128]);
/*
 * Light = hue x brightness. The hue belongs to a corner: its colour, not under ambient, with the largest
 * channel at 1. The brightness belongs to a sample. So that hue x texel has the brightness as the mean of its
 * channels, the texel is the brightness over the `share` of the hue there, the mean of its channels. A texel
 * ends at 255: then all channels are darker by one factor and the colour stays; none is ever cut by itself.
 */
/* Returns the share. */
float GpuAtlas_Hue(const uint8_t *rgb, const uint8_t table[256], float hue[3]);
/* The bytes for the texture; `out` may be `samples`. `tri`: the face's triangles; `factor`: brighter light. */
void  GpuAtlas_Shape(const MapFace *f, const uint8_t *samples, const uint8_t bright[128],
                     const uint8_t table[256], const uint8_t (*tri)[3], float factor, uint8_t *out);

#endif /* TNP_GPU_ATLAS_H */
