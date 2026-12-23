/*
 * world_collide.h — the actor mover: retail's move mode 1 (0x461700) with its sweeps
 * against world faces, live actors and polyobjs, the collision messages it raises, and
 * the actor-pushing half of the polyobj mover (0x467c20).
 *
 * Provenance: spec-derived, GPL v2 posture. Retail addresses are cited per function in
 * world_collide.c; the binary is specification only.
 *
 * Who calls what:
 *   world_motion.c   per actor: WorldCollide_Begin -> _Move -> _Finish -> _SendMessages
 *   world_effects.c  per moving brush: WorldCollide_PushLinear / _PushTurn, which push
 *                    the actors in the way and say how much of the step is free
 *
 * Polyobjs are found through the entity that owns them and tested where their faces are
 * NOW (world_effects.c moves MapFace geometry in place). Actors are read from the entity
 * pool: one takes part when it is solid and carries the grid-linked flag.
 */
#ifndef TNP_WORLD_COLLIDE_H
#define TNP_WORLD_COLLIDE_H

#include <stdint.h>

#include "world.h"

/* Members the mover shares with the driver (byte offsets). */
#define WC_O_SPEED       0x14u   /* measured speed                                   */
#define WC_O_HEADING     0x18u   /* measured heading                                 */
#define WC_O_CARRY       0x80u   /* extra velocity for one frame (movers, scripts)   */
#define WC_O_TURN_DELTA  0x8cu   /* polyobj: angle change of its last step           */
#define WC_O_STEP        0x16cu  /* step height                                      */
#define WC_O_RIDING      0x1b4u  /* slot of the polyobj stood on, -1 = none          */

/* +0x11c. The bit names say what the mover does with them. */
#define WC_F_FRICTION    0x00000002u
#define WC_F_SOLID       ENTITY_FLAG_SOLID  /* other movers collide with it                */
#define WC_F_GRAVITY     0x00000008u
#define WC_F_GHOST       0x00000040u  /* moves without collision                     */
#define WC_F_NO_SLIDE    0x00000100u  /* stops dead where it hits (projectiles)      */
#define WC_F_STEPS       0x00000400u  /* climbs steps of up to +0x16c                */
#define WC_F_GROUNDED    0x00000800u  /* maintained by the mover                     */
#define WC_F_LEDGE_STOP  0x00002000u  /* refuses to walk off a drop                  */
#define WC_F_NO_GRID     0x00010000u
#define WC_F_LOW_GRAVITY 0x00800000u
#define WC_F_WORLD_ONLY  0x02000000u  /* collides with world faces alone             */
#define WC_F_PLAYER      0x04000000u  /* rounded hull; also "airborne" reporting     */
#define WC_F_SUBACTOR    0x20000000u

/* +0x120. */
#define WC_F1_TURN_MSG   0x00000010u
#define WC_F1_NO_RIDERS  0x00000020u  /* polyobj: standing on it does not ride it    */
#define WC_F1_NO_ASLIDE  0x00000400u  /* does not slide along actors                 */
#define WC_F1_FACE80     0x00010000u  /* standing on a face with flag 0x80           */
#define WC_F1_RESTING    0x00020000u  /* came to rest on world floor: mover sleeps   */
#define WC_F1_CRUSH      0x00040000u  /* polyobj: never slowed by actors             */
#define WC_F1_AIRBORNE   0x00080000u  /* player: nothing underfoot                   */
#define WC_F1_NO_PUSH    0x00800000u  /* polyobj: stops at actors, pushes none       */
#define WC_F1_FACE10000  0x01000000u  /* face flag 0x10000 is solid to it            */
#define WC_F1_LIQUID     0x02000000u  /* standing on a face with flag 8              */
#define WC_F1_ON_ACTOR   0x20000000u  /* standing on an actor taller than 32         */

#define WC_MASK_GRAVITY  0x00000020u  /* WorldMove.mask: gravity acts on this move    */

enum { WC_HIT_FACE = 0, WC_HIT_POLYOBJ = 1, WC_HIT_ACTOR = 2 };

typedef struct WorldHit {
    int            hit;
    int            type;        /* WC_HIT_*                                          */
    float          dist;        /* along the move; negative = already through        */
    const MapFace *face;        /* NULL for an actor                                 */
    float          n[3], w;     /* plane: n.x + w = 0, n pointing at the mover       */
    int            owner;       /* slot of the polyobj's or hit actor, else -1       */
} WorldHit;

/* Non-solid polyobjs a sweep passed through (triggers); retail's collision chain. */
#define WC_MAX_TOUCH 64
typedef struct WorldTouch { float dist; const MapFace *face; int owner; } WorldTouch;

/* Things to tell the scripts about, in order (retail's PHC_* event stack). */
#define WC_MAX_EVENT 32
typedef struct WorldEvent {
    int      kind;              /* 0 actor, 1 face, 2 floor, 3 on actor, 4 ledge     */
    int      other;
    uint32_t faceFlags;
    float    n[3];
    float    at[3], angle;      /* ledge only                                        */
} WorldEvent;

/* The move block (0x46d150), minus the fields only polyobj movers use. */
typedef struct WorldMove {
    float      origin[3], velocity[3], delta[3];
    float      radius, height, step;
    int        self, spawner;
    uint32_t   flags0, flags1, mask;
    float      mins[3], maxs[3];           /* swept bounds of the current trace      */
    WorldHit   wall, floor, ceiling;
    int        touchCount, eventCount;
    WorldTouch touch[WC_MAX_TOUCH];
    WorldEvent event[WC_MAX_EVENT];
} WorldMove;

/* Fill the block from the entity; delta = velocity * dt. */
void WorldCollide_Begin(const World *w, int slot, float dt, WorldMove *m);

/* Run the move. 0 = refused (ledge, or dt <= 0): do not call _Finish, so the entity keeps
 * its origin, velocity and +0x11c. (The driver has by then cleared "resting" and "on an
 * actor" in +0x120, as retail does.) Messages that retail sends from inside the mover are
 * posted here. */
int  WorldCollide_Move(World *w, WorldMove *m, float dt);

/* Write origin, velocity, flags and measured speed / heading back. With dt <= 0 the speed
 * is 0. */
void WorldCollide_Finish(World *w, const WorldMove *m, float dt);

/* Post the collected events, then the touches of non-solid polyobjs. `total` is the
 * velocity the move was made with (own plus carried). */
void WorldCollide_SendMessages(World *w, const WorldMove *m, const float total[3]);

/*
 * A polyobj is about to move by step[] / turn by turn[] (pitch, roll, yaw), its faces
 * still being at the old pose. Pushes every solid actor in the way (posting 0x11 to the
 * brush for one that gave way, 0x14 for one that did not) and returns the fraction of the
 * step the brush may take, 0..1.
 */
float WorldCollide_PushLinear(World *w, int slot, const float step[3], float dt);
float WorldCollide_PushTurn(World *w, int slot, const float turn[3], float dt);

/* Where a point carried by a polyobj goes when the polyobj turns from angles `from` to
 * `to` (pitch, roll, yaw) about `pivot`: the displacement (0x4627e0). */
void WorldCollide_TurnOffset(const float pivot[3], const float from[3], const float to[3],
                             const float point[3], float out[3]);

/*
 * The mover keeps lists of the solid actors and the brushes (see `lists_build`). On its own
 * it makes them anew for every call. The driver may carry them from one mover to the next:
 * Keep(1) before a move, Moved for the slot that moved, Keep(0) after it, and Drop as soon as
 * anything else may have moved an actor. Who is there, and who is solid, they find out by
 * themselves (Entity_roleChanges). A call that comes in between, outside
 * Keep(1)..Keep(0), makes its own and leaves none behind.
 */
void WorldCollide_ListsKeep(int keep);
void WorldCollide_ListsDrop(void);
void WorldCollide_ListsMoved(const World *w, int slot);

/*
 * The order in which retail meets things. Its cells are lists, and whoever is linked goes to
 * the head: an actor on every move (0x402980), a brush only into cells it was not in yet
 * (0x4022f0). For actors the port keeps the time of linking instead, a brush's order is that
 * of the cells of PhysGrids.polyobjs, read from the end (world_effects.c files them that way).
 * A trace goes through its cells row by row. After a level start or a load the order is that
 * of the slots, highest first, in retail (0x473b00) and here.
 *
 *   _Linked     the actor was linked just now
 *   _LinkNew    nobody has said yet when the slot's next owner is linked: newest of all
 *   _LinkedAt   for comparing with an earlier _LinkClock: has it been linked since?
 *   _ActorKey   ascending = the order in which a trace over all cells meets actors
 *   _BrushFirst 1 = polyobj a is met before b by a trace whose first cell is (col, row)
 */
void     WorldCollide_Linked(int slot);
void     WorldCollide_LinkNew(int slot);
uint32_t WorldCollide_LinkedAt(int slot);
uint32_t WorldCollide_LinkClock(void);
uint64_t WorldCollide_ActorKey(const struct PhysGrid *g, const Entity *e, int slot);
int      WorldCollide_BrushFirst(const struct PhysGrid *g, const Map *map, int col, int row,
                                 int a, int b);

/* Forget everything remembered about the map and the pool: a level was loaded or freed, or
 * a saved one put back. World_SetMotion and World_DisableMotion call it. */
void WorldCollide_Reset(void);

/* The last step of the overlap test 0x466c00: does the hull (middle c, semi-axes r, r, half)
 * reach the point of the face nearest to c, as 0x465f40 finds it? */
int WorldCollide_FaceTouches(const MapFace *f, const double c[3], double r, double half);

/* For the selftest: is the point in one of the cells {c0, c1, r0, r1} or next to them? By
 * the interval test the mover uses (byFloor 0), or by the floor of the grid coordinate. */
int WorldCollide_CellTest(const float v[2], const int cells[4], const struct PhysGrid *g,
                          int byFloor);

#endif /* TNP_WORLD_COLLIDE_H */
