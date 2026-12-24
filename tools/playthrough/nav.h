/*
 * nav.h — walkability of the loaded map for the playthrough bot, worked out from the map's
 * polygons directly. It shares no code with the engine's movers on purpose: where the bot
 * says "a player fits here" and the engine will not let one through, one of them is wrong.
 *
 * Provenance: original. Test tool, no counterpart in the game.
 */
#ifndef PLAYTHROUGH_NAV_H
#define PLAYTHROUGH_NAV_H

#include "entity/entity.h"
#include "map/map.h"
#include "world/world.h"

#define NAV_CELL 16.0f
#define NAV_MAX_PATH 4096

enum { NAV_FREE = 0, NAV_WORLD = -2, NAV_NOFLOOR = -3 };   /* >= 0: slot of what is in the way */

typedef struct NavPoint {
    float p[3];
    int   by;                            /* slot to open or break on the way here, or -1  */
    int   jump;                          /* reached from the point before by jumping      */
} NavPoint;

typedef struct Nav {
    const Map  *map;
    EntityPool *pool;
    World      *world;
    int         self;                    /* the player's slot                             */
    float       radius, height, step;
    float       drop;                    /* how far down it may jump                      */
    int         square;                  /* not a player: its hull is not rounded at the ends of walls */
    int         low;                     /* the plan has it crouch: use the real height   */
    int         polySlot[2048];          /* slot that owns polyobj i now, or -1           */
    int       (*passable)(int slot);     /* may the way lead through this slot? (doors)   */
    float       avoid[64][4];            /* x y z r: places given up on                   */
    int         avoidCount;
} Nav;

/* Call when the level changed. */
void  Nav_Load(Nav *n, const Map *map, EntityPool *pool, World *world);
/* Call once per frame: brushes move and disappear. */
void  Nav_Frame(Nav *n, int self);

/* What an upright cylinder at (x, y, z = feet) touches above its step height. */
int   Nav_Blocked(const Nav *n, const float p[3], float radius);
/* Highest floor under (x, y) between z - down and z + up; its height goes to *z. */
int   Nav_Floor(const Nav *n, float x, float y, float z, float up, float down, float *out,
                uint32_t *faceFlags);
/* Nothing solid on the segment (props and actors do not count). */
int   Nav_Sight(const Nav *n, const float a[3], const float b[3], int except);
/* Number of points from `from` to within `r` of `to` (dz <= zr), 0 = there is no way. */
int   Nav_Path(Nav *n, const float from[3], const float to[3], float r, float zr,
               NavPoint *out, int cap);
/* Where the last search that found nothing came closest. */
extern float g_nearest[3];
/* A straight walk from a to b stays on the floor and touches nothing. */
int   Nav_Straight(const Nav *n, const float a[3], const float b[3]);

/* How far brush `poly` is from the axis of an upright cylinder at p (feet), in plan, between feet and
 * head; 0 when a face crosses the axis or the axis is in the solid, 1e9 when it is all above or below. */
float Nav_BrushGap(const Nav *n, int poly, const float p[3], float height);
/* Prints every floor and ceiling over and under a point. */
void  Nav_Column(const Nav *n, float x, float y);
/* Prints every polygon an upright cylinder at p touches. */
void  Nav_Touching(const Nav *n, const float p[3], float r);

#endif
