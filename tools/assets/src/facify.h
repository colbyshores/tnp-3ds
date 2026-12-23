/* facify.h — .ra2 (triangles in a tree) to a level with merged faces, light
 * maps and vertex colours. Behaviour specified by the recovered FACIFY.EXE
 * source; README.md lists where the lighting is simpler.
 * Provenance: spec-derived; the recovered FACIFY source (no licence stated) was read as
 * documentation. */
#ifndef TNP_TOOL_FACIFY_H
#define TNP_TOOL_FACIFY_H

#include "level.h"

typedef struct {
    int   max_samples;            /* -l: largest light map of a face, 1000   */
    int   max_floor;              /* -L: the same for floors, 0 = as above   */
    float scale;                  /* -f: brightness, 512                     */
    int   smooth;                 /* -i: light with blended corner normals   */
} facify_opts_t;

typedef struct {
    int  triangles, merged, faces, dropped, lights, lit_faces, added_verts;
    long samples;
} facify_stats_t;

int facify(const char *ra2, size_t len, const facify_opts_t *opt, level_t *lv,
           facify_stats_t *st, tool_err err);

#endif /* TNP_TOOL_FACIFY_H */
