/*
 * gpu_scene.h - the GPU renderer's half of a picture: scene.c says what is to be seen, this makes
 * corners, textures and draws of it and hands them to PAL_Gpu_Show. See docs/GPU-RENDERER.md.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_GPU_SCENE_H
#define TNP_GPU_SCENE_H

#include <stdint.h>

#include "../map/map.h"
#include "../render/r3d.h"
#include "../render/sprite/sprite.h"
#include "gpu_light.h"

/* What "Light" in the menu starts with (the variable gpu_light): 0 = as the 3D mode of 1998, 1 = bright. */
#define GPU_LIGHT_START 1

/* The static light (docs/GPU-RENDERER.md, 3). */
enum { GPU_LOOK_ORIGINAL, GPU_LOOK_COMBINED, GPU_LOOKS };

/* 1 = pictures come from the chip from now on. */
int  Gpu_Start(void);
void Gpu_Stop(void);
int  Gpu_On(void);
void Gpu_SetLook(int look);
/* Wall and floor textures from this pack (gpu_pack.h), where it has them; NULL = the game's own. The next picture has them. */
void Gpu_SetPack(const char *path);
/* All light times this before it is cut at 255; 1 = as the original. */
void Gpu_SetBrightness(float factor);
/* 1 = the textures go through GAMMA as well, as in the software modes; 0 = as in the original's 3D mode. */
void Gpu_SetTexelGamma(int on);
void Gpu_SetGamma(float gamma, float brightness, float contrast);
void Gpu_SetGreenOnly(int on);

/* PORT DECISION: the view was made for a screen of 4:3. On a wider one (3DS, 5:3) things keep their shape
 * and the picture shows more at both sides. */
void Gpu_FitView(Ren_View *view);
/* Before a picture: how far the camera is from whom it follows. A console that shows depth (pal_gpu_info.depth) has
 * the glass of its screen near there. */
void Gpu_SetFocus(float distance);
/* Its kind, 0 = classic, 1 = deep (gpu_scene.c), and how much of it, 0..1; the console's slider works on top. */
void Gpu_SetDepth(int deep, float amount);
/* 1 = twice the dots across, on a screen that has them (pal_gpu_picture.wide). */
void Gpu_SetWide(int on);
/* A picture: Gpu_Begin, the others in the order the things are to be drawn in, Gpu_End. `level` tells two
 * maps at the same address apart. `seconds`: the clock of the liquids. */
void Gpu_Begin(const Map *map, uint32_t level, const Ren_View *view, const GpuLight *light, int lights,
               float seconds);
/* The opaque faces of the BSP. `late` is given the see-through ones in view, near to far, and returns 1 when it
 * keeps one for Gpu_Face; else it is drawn like the others. `brush`: opaque faces of brushes, to go with them. */
struct WorldFace;                         /* render/world/world.h */
void Gpu_Static(int (*late)(const MapFace *face, void *ctx), void *ctx, const struct WorldFace *brush, int brushes);
/* With a second processor Gpu_Static only begins: it works on, and calls `late`, while the game goes on with
 * sprites, particles and lines. Until Gpu_Join the map, the view and `brush` have to stay as they are, and what
 * `late` writes belongs to it. Gpu_World, Gpu_Face and Gpu_End join by themselves. */
void Gpu_Join(void);
/* Flags or textures of the BSP's faces are not what they were (a brush's may change at any time). */
void Gpu_FacesChanged(void);
/* Any opaque faces, all at once, whatever they are. */
void Gpu_World(const struct WorldFace *face, int n);
/* One with holes (alpha 255) or a see-through one. */
void Gpu_Face(const MapFace *face, int brush, int alpha);
/* A sprite: its four corners in the world, from the top left clockwise. `sheet` and `frame` name the
 * picture; rgb is its light before clamp and gamma, or with `final` its colour. */
void Gpu_Sprite(int sheet, int frame, const SpriteFrame *picture, const uint8_t *tint, int tintNo,
                const Ren_Vec3 corner[4], int mirror, const float rgb[3], int final, int alpha);
/* That light for a sprite with its middle at `q` and its actor at `origin`, over a face of the floor or none (0x48e520). */
void Gpu_SpriteLight(float rgb[3], const MapFace *floor, const float q[3], const float origin[3], int glowing);
/* A particle: its middle on the screen, in the view's pixels, its depth and its half size in pixels of a
 * 640 x 480 screen; a line in the world. `ink`: a palette index. */
void Gpu_Particle(float x, float y, float depth, float half, uint8_t ink, int alpha);
void Gpu_Line(const float a[3], const float b[3], uint8_t ink);
void Gpu_End(void);

/* Show it, with an 8 bit picture over it (0 = clear) or NULL. */
void Gpu_Show(const uint8_t *over, int w, int h);

/* What the last picture took, for the profile and the tests. */
typedef struct { int faces, triangles, draws, sprites, textures, textureBytes, groups; } GpuStats;
const GpuStats *Gpu_Stats(void);

/* Everything that belongs to the map goes. */
void Gpu_Forget(void);

#endif /* TNP_GPU_SCENE_H */
