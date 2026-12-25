/*
 * automap.h - a live map of the level for a second screen, in the look of the original's own maps (STATBAR\MAPS): dark red
 * rooms with bright red outlines. It shows the storey the player is on, and what they have come near to.
 *
 * Provenance: original. PORT DECISION: the game had only drawn overviews.
 */
#ifndef TNP_AUTOMAP_H
#define TNP_AUTOMAP_H

#include <stdint.h>

struct Map;

typedef struct {
    int   x0, y0, x1, y1;                 /* the part of the picture it fills */
    int   x, y;                           /* the pixel of the picture where `at` is */
    float at[2];
    float up;                             /* the direction of the world that is up, radians: the view's */
    int   far;                            /* 0: 8 units a pixel, 1: 16 */
} AutomapView;

void Automap_Forget(void);                /* and give the memory back */
/* Once a picture, `level` another number for each map that was loaded (two may have the same address): remembers where the player has been and goes on drawing the map a little. 1 = it has become another. */
int  Automap_Step(const struct Map *map, uint32_t level, const float pos[3]);
/* Into an 8 bit picture w wide; what is not known shows the grid. */
void Automap_Draw(uint8_t *fb, int w, const AutomapView *v);

#endif /* TNP_AUTOMAP_H */
