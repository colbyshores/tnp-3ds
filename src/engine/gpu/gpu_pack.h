/*
 * gpu_pack.h - a file of prepared wall and floor textures (tools/hd/pack.py): each is found by its name and comes with all
 * its smaller sizes, so that a small machine leaves out the large ones without reading them.
 *
 * Provenance: original; the idea of one file for all machines is from the owner's port of Turok.
 */
#ifndef TNP_GPU_PACK_H
#define TNP_GPU_PACK_H

#include <stdint.h>

typedef struct GpuPack GpuPack;
typedef struct {
    int      w, h, levels;                /* of the largest size */
    int      originalW, originalH;        /* what the maps' coordinates are made for */
    int      alpha;                       /* ETC1A4, else ETC1 */
    uint32_t at, bytes;
} GpuPackItem;

GpuPack       *GpuPack_Open(const char *path);           /* NULL = not there, or not one */
void           GpuPack_Close(GpuPack *p);
int            GpuPack_Find(const GpuPack *p, const char *name, GpuPackItem *out);
/* The tone that is in the pictures already: 256 values. */
const uint8_t *GpuPack_Tone(const GpuPack *p);
/* Leaves out sizes until none of the sides is longer than `most`; the smallest stays. */
void           GpuPack_Limit(GpuPackItem *item, int most);
int            GpuPack_Read(GpuPack *p, const GpuPackItem *item, void *to);

#endif /* TNP_GPU_PACK_H */
