/*
 * gpu_light.h - the light of retail's 3D-card mode, as numbers: no GPU, no platform call.
 *
 * research/notes/analysis/d3d-mode.md, section 2 to 5, says what is proven about it and where.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_GPU_LIGHT_H
#define TNP_GPU_LIGHT_H

#include <stdint.h>

#include "../map/map.h"

/* The contrast stretch of a map's corner colours (0x494a04 to 0x49534f): for each channel by itself,
 * new = table[old]. `count` corners of three bytes come through GpuLight_Count. */
typedef struct { uint32_t hist[256]; } GpuStretch;
void GpuLight_Count(GpuStretch *s, const uint8_t *rgb, uint32_t corners);
void GpuLight_Stretch(GpuStretch *s, uint8_t table[256]);
/* Both over all faces of a map. */
void GpuLight_MapTable(const Map *map, uint8_t table[256]);

/* The gamma table (0x482350, the curve of Tex_PresentPalette). */
void GpuLight_Gamma(float gamma, float brightness, float contrast, uint8_t table[256]);
/* clamp(32..255), then the table, one channel. */
uint8_t GpuLight_Final(float c, const uint8_t gamma[256]);
#define GPU_AMBIENT 32.0f                 /* vp_ambientlight */
/* The straight line nearest to the table between GPU_AMBIENT and 255, for a chip that cannot look the
 * sum up: value = slope * c + base, both sides in 0..255. */
void GpuLight_Line(const uint8_t gamma[256], float *slope, float *base);

/* The triangles of a face with n corners (0x493f00): the corner whose triangle with its remaining
 * neighbours is the largest goes first, and so on. Writes n - 2 triples of corners. */
void GpuLight_Triangles(const MapFace *f, uint8_t (*tri)[3]);

/* A light that moves with an actor (0x486b90). `level` is the actor's 0xRRGGBBii. */
typedef struct {
    float at[3];
    float radius;                         /* the actor's own, for sprites */
    float reach;                          /* for faces: 1.5 times that, and it flickers */
    float rgb[3];                         /* 0..255 */
} GpuLight;
void GpuLight_Set(GpuLight *l, const float at[3], float radius, uint32_t level, uint32_t random);
/* Its part at a distance: c += rgb * (R*R - d2) / (R*R). */
void GpuLight_Add(float c[3], const GpuLight *l, float radius, const float at[3]);
/* Does it reach into the box? */
int  GpuLight_Reaches(const GpuLight *l, const float mins[3], const float maxs[3]);
/* Of the lights in `mask` the `most` that are strongest at the nearest place of the box; for a chip that takes no
 * more for one draw. */
unsigned GpuLight_Strongest(const GpuLight *light, unsigned mask, const float mins[3], const float maxs[3], int most);

/* The light of a sprite at `q` over a face (0x48e520), before clamp and gamma: the corners' colours by
 * 1/distance^2, then what a glowing one gets and the moving lights. face NULL = there is none.
 * `origin` is where its actor stands, mostly below `q`: a moving light counts only when its reach comes that far. */
void GpuLight_Sprite(float out[3], const MapFace *face, const uint8_t table[256], const float q[3],
                     const float origin[3], int glowing, const GpuLight *light, int lights);

/* A corner of a face with its dimmers, before the moving lights: 0..255 and beyond. */
void GpuLight_Corner(float out[3], const MapFace *f, int corner, const uint8_t table[256]);

#endif /* TNP_GPU_LIGHT_H */
