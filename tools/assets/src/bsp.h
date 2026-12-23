/* bsp.h — .ra1 (exported triangles) to .ra2 (triangles in a BSP tree).
 * Behaviour specified by the recovered BSP.EXE source; the differences are
 * listed in research/notes/formats/authoring-tools.md section 6.
 * Provenance: spec-derived; the recovered BSP source (no licence stated) was read as
 * documentation. */
#ifndef TNP_TOOL_BSP_H
#define TNP_TOOL_BSP_H

#include "common.h"

typedef struct {
    int keep_down;                /* -k: keep faces that look down */
    int balance;                  /* -b: prefer an even tree over large faces */
} bsp_opts_t;

typedef struct {
    int read, bad, down, repaired, misnamed;  /* triangles in, and why some left */
    int out, nodes, planes, depth, splits, polyentities;
} bsp_stats_t;

int bsp_build(const char *ra1, size_t len, const bsp_opts_t *opt, outbuf_t *ra2,
              bsp_stats_t *st, tool_err err);

/* u = (q - p) . m and v = (q - p) . n for every q in the plane of the three
 * points; 0 when the points or their coordinates do not span it. */
int texture_axes(double at[3][3], double uv[3][2], const double normal[3],
                 double m[3], double n[3], double p[3]);

#endif /* TNP_TOOL_BSP_H */
