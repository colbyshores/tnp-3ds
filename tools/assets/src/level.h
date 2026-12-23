/* level.h — a compiled level in memory, and the three files that hold one:
 * .VBM (what the game reads) and .ra3 + .rb3 (what BSPBIN reads).
 * Layouts: research/notes/formats/vbm.md.
 * Provenance: spec-derived (vbm.md, from the recovered BSPBIN source and the game's loader). */
#ifndef TNP_TOOL_LEVEL_H
#define TNP_TOOL_LEVEL_H

#include "common.h"

#define LV_NAME 32                /* on-disk width of names, keys and values */

/* Face flags with a meaning in the file (vr_defs.h names). */
#define LV_FF_FLOOR    0x00000001u
#define LV_FF_DISAGREE 0x00000020u

typedef struct { float n[3], d; } lv_plane_t;
typedef struct { float m[3], n[3]; } lv_texsys_t;

typedef struct {
    int      plane, texsys, texture;
    uint32_t flags;
    int      nv, *v;              /* indices into vert */
    uint8_t *color;               /* nv * 3 */
    int      nd;                  /* dimmers that light this face */
    uint8_t *dim_color;           /* nd * nv * 3 */
    int      su, sv;              /* light map size; 0 x 0 = none */
    float    ou, ov, origin[3];
    uint8_t *light;               /* su * sv */
} lv_face_t;

/* front, back, agree, disagree: first face and count of each list. */
typedef struct {
    int pos, neg, plane, faces_below;
    int front[2], back[2], agree[2], disagree[2];
    int box[10];                  /* min xyz, max xyz, centre xyz, radius */
} lv_node_t;

typedef struct { int poly; float origin[3]; int nkv, *kv; } lv_actor_t;
typedef struct { int first, count; } lv_poly_t;
typedef struct { int first, count; char name[LV_NAME]; } lv_dimmer_t;
typedef struct { int face, dimmer; uint8_t *light; } lv_dimmap_t;
typedef struct { char key[LV_NAME], value[LV_NAME]; } lv_kv_t;

typedef struct {
    arena_t      mem;
    int          ntex, nkv, nvert, nplane, ntexsys, nface, nnode, nactor, npoly, ndimmer, ndimmap;
    char       (*tex)[LV_NAME];
    lv_kv_t     *kv;
    float      (*vert)[3];
    lv_plane_t  *plane;
    lv_texsys_t *texsys;
    lv_face_t   *face;
    lv_node_t   *node;
    lv_actor_t  *actor;
    lv_poly_t   *poly;
    lv_dimmer_t *dimmer;
    lv_dimmap_t *dimmap;
} level_t;

void level_free(level_t *lv);

/* Every index and count against its table; both writers call it. */
int  level_check(const level_t *lv, tool_err err);

/* Set FLOOR from the plane the way BSPBIN does. */
void level_floor_flag(const level_t *lv, lv_face_t *f);

/* The flags that a `transparency` value of the text files stands for. */
uint32_t level_face_flags(int transparency);

int  vbm_encode(const level_t *lv, outbuf_t *out, tool_err err);
int  vbm_decode(const uint8_t *d, size_t n, level_t *lv, tool_err err);

/* `bin` is the .rb3 content; `bin_name` goes into the table's title. */
int  ra3_encode(const level_t *lv, const char *bin_name, outbuf_t *txt, outbuf_t *bin, tool_err err);
int  ra3_decode(const char *txt, size_t len, const uint8_t *bin, size_t binlen, level_t *lv, tool_err err);

/* Actors out of the entities of a text level: classname "polyentity" and
 * "actor", with equal key/value pairs stored once. Needs lv->npoly set. */
struct tri_entity;
int  level_actors(level_t *lv, const struct tri_entity *first, tool_err err);

#endif /* TNP_TOOL_LEVEL_H */
