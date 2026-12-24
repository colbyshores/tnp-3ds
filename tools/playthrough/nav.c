/* nav.c — see nav.h.
 * Provenance: original. Test tool, no counterpart in the game. */
#include "nav.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "world/world_collide.h"

#define BUCKET 128.0f
#define HURTS    0x0e000000u             /* floors that do damage (script DoMyTileDamage) */

static int    *g_owner;                  /* face -> polyobj, or -1                        */
static int   **g_cell;                   /* bucket -> static faces, -1 ends the list      */
static int     g_cols, g_rows;
static int    *g_hurt, g_hurts;          /* the faces that do damage                      */
static float   g_ox, g_oy;

static float nz(const MapFace *f)
{ return (f->flags & MAP_FF_DISAGREE) ? -f->plane->normal[2] : f->plane->normal[2]; }

static int open_face(const MapFace *f)
{
    return f->plane == NULL || f->vertices == NULL || f->vertexCount < 3 ||
           (f->flags & (MAP_FF_NOCLIP | MAP_FF_SKIP_UNLESS)) != 0u;
}

void Nav_Load(Nav *n, const Map *map, EntityPool *pool, World *world)
{
    uint32_t i;
    int      c, *cnt;

    if (g_cell != NULL)
        for (c = 0; c < g_cols * g_rows; c++) free(g_cell[c]);
    free(g_cell); free(g_owner);
    n->map = map; n->pool = pool; n->world = world;
    n->avoidCount = 0; n->drop = 200.0f;
    g_owner = malloc(sizeof(int) * (map->faceCount + 1u));
    for (i = 0; i < map->faceCount; i++) g_owner[i] = -1;
    for (i = 0; i < map->polyobjCount; i++) {
        int k;
        for (k = 0; k < map->polyobjs[i].faceCount; k++) g_owner[map->polyobjs[i].startFace + k] = (int)i;
    }
    g_ox = map->worldMins[0]; g_oy = map->worldMins[1];
    g_cols = (int)((map->worldMaxs[0] - g_ox) / BUCKET) + 1;
    g_rows = (int)((map->worldMaxs[1] - g_oy) / BUCKET) + 1;
    g_cell = calloc((size_t)(g_cols * g_rows), sizeof *g_cell);
    cnt = calloc((size_t)(g_cols * g_rows), sizeof *cnt);
    for (i = 0; i < map->faceCount; i++) {
        const MapFace *f = &map->faces[i];
        int x, y;
        if (open_face(f) || g_owner[i] >= 0) continue;
        for (y = (int)((f->mins[1] - g_oy) / BUCKET); y <= (int)((f->maxs[1] - g_oy) / BUCKET); y++)
            for (x = (int)((f->mins[0] - g_ox) / BUCKET); x <= (int)((f->maxs[0] - g_ox) / BUCKET); x++) {
                c = y * g_cols + x;
                if (x < 0 || y < 0 || x >= g_cols || y >= g_rows) continue;
                if (cnt[c] % 32 == 0) g_cell[c] = realloc(g_cell[c], sizeof(int) * (size_t)(cnt[c] + 33));
                g_cell[c][cnt[c]++] = (int)i;
                g_cell[c][cnt[c]] = -1;
            }
    }
    free(cnt);
    free(g_hurt); g_hurts = 0;
    g_hurt = malloc(sizeof(int) * (map->faceCount + 1u));
    for (i = 0; i < map->faceCount; i++)
        if ((map->faces[i].flags & HURTS) != 0u && !open_face(&map->faces[i])) g_hurt[g_hurts++] = (int)i;
}

static uint32_t flags_of(const Nav *n, int slot)
{ return Entity_GetRaw(Entity_ConstAt(n->pool, slot), ENTITY_O_FLAGS / 4u); }

/* Live brushes, with their bounds where they are now. */
static struct { int poly, slot; float lo[3], hi[3]; } g_brush[1024];
static int g_brushes;
static int g_solid[ENTITY_MAX_SLOTS], g_solids;

void Nav_Frame(Nav *n, int self)
{
    int i, k;

    n->self = self;
    n->radius = Entity_GetFloat(Entity_ConstAt(n->pool, self), ENTITY_O_RADIUS / 4u);
    n->height = Entity_GetFloat(Entity_ConstAt(n->pool, self), ENTITY_O_HEIGHT / 4u);
    if (n->height < 64.0f && !n->low) n->height = 64.0f;      /* wading: plan for standing */
    n->step   = Entity_GetFloat(Entity_ConstAt(n->pool, self), WC_O_STEP / 4u);
    for (i = 0; i < 2048; i++) n->polySlot[i] = -1;
    g_brushes = g_solids = 0;
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        uint32_t f;
        int      p, c;
        if (!Entity_IsLive(n->pool, i) || i == self) continue;
        f = flags_of(n, i);
        if ((f & WC_F_SOLID) == 0u) continue;
        if ((f & ENTITY_FLAG_POLYOBJ) == 0u) {
            if (f & ENTITY_FLAG_GRID_LINKED) g_solid[g_solids++] = i;
            continue;
        }
        p = Entity_GetInt(Entity_ConstAt(n->pool, i), ENTITY_O_UNION_08 / 4u);
        if (p < 0 || p >= (int)n->map->polyobjCount || p >= 2048 || g_brushes >= 1024) continue;
        n->polySlot[p] = i;
        g_brush[g_brushes].poly = p; g_brush[g_brushes].slot = i;
        for (c = 0; c < 3; c++) { g_brush[g_brushes].lo[c] = 1e9f; g_brush[g_brushes].hi[c] = -1e9f; }
        for (k = 0; k < n->map->polyobjs[p].faceCount; k++) {
            const MapFace *mf = &n->map->faces[n->map->polyobjs[p].startFace + k];
            for (c = 0; c < 3; c++) {
                if (mf->mins[c] < g_brush[g_brushes].lo[c]) g_brush[g_brushes].lo[c] = mf->mins[c];
                if (mf->maxs[c] > g_brush[g_brushes].hi[c]) g_brush[g_brushes].hi[c] = mf->maxs[c];
            }
        }
        g_brushes++;
    }
}

/* ---- polygons ----------------------------------------------------------- */

/* Distance in plan from (x, y) to the part of the face between z0 and z1, or 1e9. */
static float slab_distance(const MapFace *f, float x, float y, float z0, float z1)
{
    float a[96][3], b[96][3], best = 1e9f;
    int   i, k, n = f->vertexCount, m, in = 0;

    if (n > 40) n = 40;
    for (i = 0; i < n; i++) { a[i][0] = f->vertices[i]->x; a[i][1] = f->vertices[i]->y; a[i][2] = f->vertices[i]->z; }
    for (k = 0; k < 2; k++) {
        float s = k ? -1.0f : 1.0f, z = k ? -z1 : z0;
        for (m = 0, i = 0; i < n; i++) {
            const float *p = a[i], *q = a[(i + 1) % n];
            float dp = s * p[2] - z, dq = s * q[2] - z;
            if (dp >= 0.0f) memcpy(b[m++], p, sizeof b[0]);
            if ((dp >= 0.0f) != (dq >= 0.0f)) {
                float t = dp / (dp - dq); int c;
                for (c = 0; c < 3; c++) b[m][c] = p[c] + t * (q[c] - p[c]);
                m++;
            }
        }
        n = m;
        memcpy(a, b, sizeof(a[0]) * (size_t)n);
    }
    for (i = 0; i < n; i++) {
        const float *p = a[i], *q = a[(i + 1) % n];
        float ex = q[0] - p[0], ey = q[1] - p[1], l = ex * ex + ey * ey, t, dx, dy, d;
        t = l > 0.0f ? ((x - p[0]) * ex + (y - p[1]) * ey) / l : 0.0f;
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        dx = p[0] + t * ex - x; dy = p[1] + t * ey - y;
        d = sqrtf(dx * dx + dy * dy);
        if (d < best) best = d;
        if ((p[1] > y) != (q[1] > y) && x < p[0] + (y - p[1]) * ex / ey) in = !in;
    }
    return in ? 0.0f : best;
}

static int in_plan(const MapFace *f, float x, float y)
{
    int i, n = f->vertexCount, in = 0;
    for (i = 0; i < n; i++) {
        const MapVertex *p = f->vertices[i], *q = f->vertices[(i + 1) % n];
        if ((p->y > y) != (q->y > y) && x < p->x + (y - p->y) * (q->x - p->x) / (q->y - p->y)) in = !in;
    }
    return in;
}

static float height_at(const MapFace *f, float x, float y)
{
    const float *v = f->plane->normal;
    return (f->plane->dist - v[0] * x - v[1] * y) / v[2];
}

static int g_square;                             /* the hull of anybody but a player: walls go on for one radius past their ends */

static int touches(const MapFace *f, const float p[3], float r, float z0, float z1)
{
    float l = hypotf(f->plane->normal[0], f->plane->normal[1]);
    if (g_square && l > 0.95f && f->mins[2] < z1 && f->maxs[2] > z0) {
        const float *v = f->plane->normal;
        float d = (v[0] * p[0] + v[1] * p[1] + v[2] * 0.5f * (z0 + z1) - f->plane->dist) / l;
        float s = (v[0] * p[1] - v[1] * p[0]) / l, lo = 1e9f, hi = -1e9f;
        int   i;
        for (i = 0; i < f->vertexCount; i++) {
            float t = (v[0] * f->vertices[i]->y - v[1] * f->vertices[i]->x) / l;
            if (t < lo) lo = t;
            if (t > hi) hi = t;
        }
        return d < r && d > -0.5f * r && s > lo - r && s < hi + r;
    }
    return f->mins[2] < z1 && f->maxs[2] > z0 && f->mins[0] < p[0] + r && f->maxs[0] > p[0] - r &&
           f->mins[1] < p[1] + r && f->maxs[1] > p[1] - r && slab_distance(f, p[0], p[1], z0, z1) < r;
}

/* Static faces near (x, y): the buckets within r. Returns 1 when `fn` found something. */
#define EACH_STATIC(n, px, py, r, body) do { \
    int x_, y_, c_, *l_; \
    for (y_ = (int)(((py) - (r) - g_oy) / BUCKET); y_ <= (int)(((py) + (r) - g_oy) / BUCKET); y_++) \
        for (x_ = (int)(((px) - (r) - g_ox) / BUCKET); x_ <= (int)(((px) + (r) - g_ox) / BUCKET); x_++) { \
            if (x_ < 0 || y_ < 0 || x_ >= g_cols || y_ >= g_rows) continue; \
            c_ = y_ * g_cols + x_; \
            for (l_ = g_cell[c_]; l_ != NULL && *l_ >= 0; l_++) { const MapFace *f = &(n)->map->faces[*l_]; body } \
        } } while (0)

int Nav_Blocked(const Nav *n, const float p[3], float r)
{
    float z0 = p[2] + n->step + 1.0f, z1 = p[2] + n->height;
    int   i, k;

    g_square = n->square;

    EACH_STATIC(n, p[0], p[1], r, { if (touches(f, p, r, z0, z1)) return NAV_WORLD; });
    for (i = 0; i < g_brushes; i++) {
        const MapPolyobj *po = &n->map->polyobjs[g_brush[i].poly];
        if (g_brush[i].lo[2] >= z1 || g_brush[i].hi[2] <= z0 || g_brush[i].lo[0] >= p[0] + r ||
            g_brush[i].hi[0] <= p[0] - r || g_brush[i].lo[1] >= p[1] + r || g_brush[i].hi[1] <= p[1] - r) continue;
        for (k = 0; k < po->faceCount; k++) {
            const MapFace *f = &n->map->faces[po->startFace + k];
            if (!open_face(f) && touches(f, p, r, z0, z1)) return g_brush[i].slot;
        }
    }
    for (i = 0; i < g_solids; i++) {
        const Entity *e = Entity_ConstAt(n->pool, g_solid[i]);
        float o[3], rr = Entity_GetFloat(e, ENTITY_O_RADIUS / 4u) + r, h = Entity_GetFloat(e, ENTITY_O_HEIGHT / 4u);
        if (g_solid[i] == n->self) continue;               /* the vehicle one sits in */
        Entity_GetOrigin(e, o);
        if (o[2] < z1 && o[2] + h > z0 && (o[0] - p[0]) * (o[0] - p[0]) + (o[1] - p[1]) * (o[1] - p[1]) < rr * rr)
            return g_solid[i];
    }
    return -1;
}

static int floor_point(const Nav *n, float x, float y, float z, float up, float down, float *out, uint32_t *ff)
{
    float best = -1e9f;
    int   i, k;

#define TRY(f) if (nz(f) > 0.7f && f->mins[0] <= x && f->maxs[0] >= x && f->mins[1] <= y && f->maxs[1] >= y && \
                   f->mins[2] <= z + up && f->maxs[2] >= z - down && in_plan(f, x, y)) { \
        float h_ = height_at(f, x, y); \
        if (h_ <= z + up && h_ >= z - down && h_ > best) { best = h_; if (ff) *ff = f->flags; } }
    EACH_STATIC(n, x, y, 0.0f, { TRY(f) });
    for (i = 0; i < g_brushes; i++) {
        const MapPolyobj *po = &n->map->polyobjs[g_brush[i].poly];
        if (g_brush[i].lo[0] > x || g_brush[i].hi[0] < x || g_brush[i].lo[1] > y || g_brush[i].hi[1] < y) continue;
        for (k = 0; k < po->faceCount; k++) {
            const MapFace *f = &n->map->faces[po->startFace + k];
            if (!open_face(f)) { TRY(f) }
        }
    }
    if (best < -1e8f) return 0;
    *out = best;
    return 1;
}

/* The hull also stands on the edge of a floor: small holes (the rosettes of COMPANY's lifts)
 * carry a player although there is nothing under the middle. Returns 2 for such a place. */
int Nav_Floor(const Nav *n, float x, float y, float z, float up, float down, float *out, uint32_t *ff)
{
    static const float ox[8] = { 1, 0.7f, 0, -0.7f, -1, -0.7f, 0, 0.7f }, oy[8] = { 0, 0.7f, 1, 0.7f, 0, -0.7f, -1, -0.7f };
    float best = -1e9f, h, r = 0.7f * n->radius;
    int   i, mid = floor_point(n, x, y, z, up, down, out, ff);

    if (mid && *out > z - 8.0f) return 1;
    for (i = 0; i < 8; i++)
        if (floor_point(n, x + r * ox[i], y + r * oy[i], z, 4.0f, 4.0f, &h, NULL) && h > best) best = h;
    if (best < -1e8f) return mid;
    if (ff && !mid) *ff = 0;
    *out = best;
    return 2;
}

/* A floor that does damage within reach of the feet: the hull is as wide as a pace. */
static int hurts_near(const Nav *n, const float p[3])
{
    int i;
    for (i = 0; i < g_hurts; i++) {
        const MapFace *f = &n->map->faces[g_hurt[i]];
        if (f->mins[2] <= p[2] + n->step && f->maxs[2] >= p[2] - n->step && nz(f) > 0.7f &&
            f->mins[0] < p[0] + 28.0f && f->maxs[0] > p[0] - 28.0f && f->mins[1] < p[1] + 28.0f && f->maxs[1] > p[1] - 28.0f &&
            slab_distance(f, p[0], p[1], p[2] - n->step, p[2] + n->step) < 28.0f) return 1;
    }
    return 0;
}

/* ---- sight -------------------------------------------------------------- */

static int ray_face(const MapFace *f, const float a[3], const float b[3])
{
    const float *v = f->plane->normal;
    float da = v[0] * a[0] + v[1] * a[1] + v[2] * a[2] - f->plane->dist;
    float db = v[0] * b[0] + v[1] * b[1] + v[2] * b[2] - f->plane->dist, t, h[3];
    int   i, k = 0, u, w, n = f->vertexCount, in = 0;

    if ((da > 0.0f) == (db > 0.0f)) return 0;
    t = da / (da - db);
    for (i = 0; i < 3; i++) h[i] = a[i] + t * (b[i] - a[i]);
    if (fabsf(v[1]) > fabsf(v[k])) k = 1;
    if (fabsf(v[2]) > fabsf(v[k])) k = 2;
    u = (k + 1) % 3; w = (k + 2) % 3;
    for (i = 0; i < n; i++) {
        const float *p = &f->vertices[i]->x, *q = &f->vertices[(i + 1) % n]->x;
        if ((p[w] > h[w]) != (q[w] > h[w]) && h[u] < p[u] + (h[w] - p[w]) * (q[u] - p[u]) / (q[w] - p[w])) in = !in;
    }
    return in;
}

int Nav_Sight(const Nav *n, const float a[3], const float b[3], int except)
{
    float lo[3], hi[3];
    int   i, k, c, x, y;

    for (c = 0; c < 3; c++) { lo[c] = a[c] < b[c] ? a[c] : b[c]; hi[c] = a[c] < b[c] ? b[c] : a[c]; }
#define HIT(f) (f->mins[0] <= hi[0] && f->maxs[0] >= lo[0] && f->mins[1] <= hi[1] && f->maxs[1] >= lo[1] && \
                f->mins[2] <= hi[2] && f->maxs[2] >= lo[2] && ray_face(f, a, b))
    for (y = (int)((lo[1] - g_oy) / BUCKET); y <= (int)((hi[1] - g_oy) / BUCKET); y++)
        for (x = (int)((lo[0] - g_ox) / BUCKET); x <= (int)((hi[0] - g_ox) / BUCKET); x++) {
            const int *l;
            if (x < 0 || y < 0 || x >= g_cols || y >= g_rows) continue;
            for (l = g_cell[y * g_cols + x]; l != NULL && *l >= 0; l++) {
                const MapFace *f = &n->map->faces[*l];
                if (HIT(f)) return 0;
            }
        }
    for (i = 0; i < g_brushes; i++) {
        const MapPolyobj *po = &n->map->polyobjs[g_brush[i].poly];
        if (g_brush[i].slot == except) continue;
        for (k = 0; k < po->faceCount; k++) {
            const MapFace *f = &n->map->faces[po->startFace + k];
            if (!open_face(f) && HIT(f)) return 0;
        }
    }
    return 1;
}

/* ---- search ------------------------------------------------------------- */

#define NODES 400000
#define HASH  (1 << 20)
typedef struct Node { int ix, iy, parent, by, jump; float z, g, f; int closed; } Node;
static Node g_node[NODES];
static int  g_hash[HASH], g_heap[NODES * 4], g_nodes, g_heapn;

static int slot_for(int ix, int iy, float z)
{
    int      iz = (int)floorf(z / 24.0f + 0.5f), k;
    unsigned h = ((unsigned)ix * 73856093u ^ (unsigned)iy * 19349663u ^ (unsigned)iz * 83492791u) & (HASH - 1);
    for (; g_hash[h] != 0; h = (h + 1) & (HASH - 1)) {
        Node *q = &g_node[g_hash[h] - 1];
        if (q->ix == ix && q->iy == iy && fabsf(q->z - z) < 24.0f) return g_hash[h] - 1;
    }
    if (g_nodes >= NODES) return -1;
    k = g_nodes++;
    g_node[k].ix = ix; g_node[k].iy = iy; g_node[k].z = z; g_node[k].g = 1e9f; g_node[k].closed = 0;
    g_hash[h] = k + 1;
    return k;
}

static void push(int k)
{
    int i = g_heapn++, p;
    if (g_heapn >= NODES * 4) { g_heapn--; return; }
    for (; i > 0 && g_node[g_heap[p = (i - 1) / 2]].f > g_node[k].f; i = p) g_heap[i] = g_heap[p];
    g_heap[i] = k;
}

static int pop(void)
{
    int top = g_heap[0], last = g_heap[--g_heapn], i = 0, c;
    for (; (c = 2 * i + 1) < g_heapn; i = c) {
        if (c + 1 < g_heapn && g_node[g_heap[c + 1]].f < g_node[g_heap[c]].f) c++;
        if (g_node[g_heap[c]].f >= g_node[last].f) break;
        g_heap[i] = g_heap[c];
    }
    g_heap[i] = last;
    return top;
}

float g_nearest[3];                      /* as close as the last search came */

#define JUMP_UP   84.0f                  /* a running jump rises 70 and the mover adds a step; it carries 135 */
#define JUMP_OVER 42.0f                  /* plus the step height, which Nav_Blocked leaves out */
#define JUMP_LONG 7                      /* cells */

static void relax(const Nav *n, int from, int ix, int iy, float z, float g, int by, int jump, const float to[3])
{
    int m = slot_for(ix, iy, z);
    (void)n;
    if (m < 0 || g_node[m].closed || g >= g_node[m].g) return;
    g_node[m].z = z; g_node[m].g = g; g_node[m].parent = from; g_node[m].by = by; g_node[m].jump = jump;
    g_node[m].f = g + hypotf((float)ix * NAV_CELL - to[0], (float)iy * NAV_CELL - to[1]);
    push(m);
}

/* Nav_Blocked on the grid, remembered for the length of one search. */
#define MEMO (1 << 18)
static struct { int ix, iy, iz, stamp, by; } g_memo[MEMO];
static int g_stamp;

static int blocked_at(const Nav *n, int ix, int iy, float z)
{
    int      iz = (int)lrintf(z * 2.0f);
    unsigned h = ((unsigned)ix * 73856093u ^ (unsigned)iy * 19349663u ^ (unsigned)iz * 83492791u) & (MEMO - 1);
    if (g_memo[h].stamp != g_stamp || g_memo[h].ix != ix || g_memo[h].iy != iy || g_memo[h].iz != iz) {
        float p[3] = { (float)ix * NAV_CELL, (float)iy * NAV_CELL, z };
        g_memo[h].ix = ix; g_memo[h].iy = iy; g_memo[h].iz = iz; g_memo[h].stamp = g_stamp;
        g_memo[h].by = Nav_Blocked(n, p, n->radius);
    }
    return g_memo[h].by;
}

/* Cells to the nearest place in that direction which takes a jump to reach (over a gap, or up
 * a ledge), 0 = none. */
static int leap(const Nav *n, const Node *a, int dx, int dy, float *z)
{
    int m, i, most = dx != 0 && dy != 0 ? 5 : JUMP_LONG;
    for (m = 1; m <= most; m++) {
        float p[3] = { (float)(a->ix + m * dx) * NAV_CELL, (float)(a->iy + m * dy) * NAV_CELL, 0.0f }, h;
        uint32_t ff = 0;
        if (Nav_Floor(n, p[0], p[1], a->z, JUMP_UP, 100.0f, &h, &ff) != 1 || (ff & HURTS)) continue;
        if (h > a->z + n->step && m > 4) continue;
        p[2] = h;
        if (blocked_at(n, a->ix + m * dx, a->iy + m * dy, h) != -1) continue;
        for (i = 0; i <= m; i++) {
            float q[3] = { (float)(a->ix + i * dx) * NAV_CELL, (float)(a->iy + i * dy) * NAV_CELL, h > a->z ? h : a->z };
            float under;
            ff = 0;
            if (Nav_Floor(n, q[0], q[1], a->z, n->step, 60.0f, &under, &ff) != 0 && (ff & HURTS)) return 0;
            if (blocked_at(n, a->ix + i * dx, a->iy + i * dy, q[2]) == -1) continue;
            /* a bar or a low wall in between */
            if (i == 0 || i == m || blocked_at(n, a->ix + i * dx, a->iy + i * dy, a->z + JUMP_OVER) != -1) break;
        }
        if (i <= m) continue;
        *z = h;
        return m;
    }
    return 0;
}

unsigned g_searches, g_expanded;
float g_seconds;

int Nav_Path(Nav *n, const float from[3], const float to[3], float r, float zr, NavPoint *out, int cap)
{
    int k, i, len, found = -1;
    float best = 1e9f;

    memset(g_hash, 0, sizeof g_hash);
    g_stamp++;
    g_searches++;
    clock_t began = clock();
    g_nodes = g_heapn = 0;
    k = slot_for((int)lrintf(from[0] / NAV_CELL), (int)lrintf(from[1] / NAV_CELL), from[2]);
    g_node[k].g = 0.0f; g_node[k].f = 0.0f; g_node[k].parent = -1; g_node[k].by = -1; g_node[k].jump = 0;
    push(k);
    while (g_heapn > 0) {
        Node *a;
        float ax, ay;
        k = pop();
        a = &g_node[k];
        if (a->closed) continue;
        a->closed = 1;
        g_expanded++;
        ax = (float)a->ix * NAV_CELL; ay = (float)a->iy * NAV_CELL;
        if ((ax - to[0]) * (ax - to[0]) + (ay - to[1]) * (ay - to[1]) <= r * r && fabsf(a->z - to[2]) <= zr) { found = k; break; }
        {
            float far = hypotf(ax - to[0], ay - to[1]) + fabsf(a->z - to[2]);
            if (far < best) { best = far; g_nearest[0] = ax; g_nearest[1] = ay; g_nearest[2] = a->z; }
        }
        for (i = 0; i < 8; i++) {
            static const int dx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 }, dy[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
            float    p[3], z = 0.0f, cost = i < 4 ? NAV_CELL : NAV_CELL * 1.4142f;
            uint32_t ff = 0;
            int      b, m, v, on;
            p[0] = (float)(a->ix + dx[i]) * NAV_CELL; p[1] = (float)(a->iy + dy[i]) * NAV_CELL;
            on = Nav_Floor(n, p[0], p[1], a->z, n->step, n->drop, &z, &ff);
            p[2] = z;
            if (on == 0 || z < a->z - n->step || (ff & HURTS) || blocked_at(n, a->ix + dx[i], a->iy + dy[i], z) == NAV_WORLD) {
                float h;
                if ((m = leap(n, a, dx[i], dy[i], &h)) > 0)
                    relax(n, k, a->ix + m * dx[i], a->iy + m * dy[i], h, a->g + 100.0f + cost * (float)m, -1, 1, to);
            }
            if (on == 0) continue;
            if (on == 2) cost += 12.0f;
            p[2] = z;
            if (z < a->z - n->step) {              /* a drop: the way over the edge must be clear */
                if (blocked_at(n, a->ix + dx[i], a->iy + dy[i], a->z) != -1) continue;
                cost += 40.0f + (a->z - z);
            }
            b = blocked_at(n, a->ix + dx[i], a->iy + dy[i], z);
            if (b == NAV_WORLD) continue;
            if (b >= 0) { if (n->passable == NULL || !n->passable(b)) continue; cost += 60.0f; }
            if (ff & HURTS) cost += 2000.0f;
            else if (g_hurts && hurts_near(n, p)) cost += 150.0f;
            if (ff & MAP_FF_LIQUID) cost += 60.0f;
            if (b < 0 && Nav_Blocked(n, p, n->radius + 10.0f) != -1) cost += 10.0f;
            for (v = 0; v < n->avoidCount; v++)
                if (fabsf(p[0] - n->avoid[v][0]) < n->avoid[v][3] && fabsf(p[1] - n->avoid[v][1]) < n->avoid[v][3] &&
                    fabsf(p[2] - n->avoid[v][2]) < 48.0f) cost += 200.0f;
            relax(n, k, a->ix + dx[i], a->iy + dy[i], z, a->g + cost, b, 0, to);
        }
    }
    g_seconds += (float)(clock() - began) / CLOCKS_PER_SEC;
    if (found < 0) return 0;
    for (len = 0, k = found; k >= 0; k = g_node[k].parent) len++;
    if (len > cap) return 0;
    for (i = len - 1, k = found; k >= 0; k = g_node[k].parent, i--) {
        out[i].p[0] = (float)g_node[k].ix * NAV_CELL; out[i].p[1] = (float)g_node[k].iy * NAV_CELL;
        out[i].p[2] = g_node[k].z; out[i].by = g_node[k].by; out[i].jump = g_node[k].jump;
    }
    return len;
}

int Nav_Straight(const Nav *n, const float a[3], const float b[3])
{
    float l = hypotf(b[0] - a[0], b[1] - a[1]), z = a[2];
    int   i, m = (int)(l / 8.0f) + 1;

    for (i = 1; i <= m; i++) {
        float t = (float)i / (float)m, p[3];
        uint32_t ff = 0;
        p[0] = a[0] + t * (b[0] - a[0]); p[1] = a[1] + t * (b[1] - a[1]);
        if (!Nav_Floor(n, p[0], p[1], z, n->step, n->step + 2.0f, &p[2], &ff) || (ff & HURTS) || (g_hurts && hurts_near(n, p))) return 0;
        z = p[2];
        if (Nav_Blocked(n, p, n->radius + 2.0f) != -1) return 0;
    }
    return fabsf(z - b[2]) < 24.0f;
}

void Nav_Column(const Nav *n, float x, float y)
{
    uint32_t i;
    for (i = 0; i < n->map->faceCount; i++) {
        const MapFace *f = &n->map->faces[i];
        if (g_owner[i] >= 0 && g_owner[i] < 2048 && n->polySlot[g_owner[i]] >= 0 && f->mins[0] - 60.0f < x && f->maxs[0] + 60.0f > x &&
            f->mins[1] - 60.0f < y && f->maxs[1] + 60.0f > y) {
            int k;
            printf("BRUSH %d face %u nz=%.2f z=%.0f..%.0f:", g_owner[i], i, (double)nz(f), (double)f->mins[2], (double)f->maxs[2]);
            for (k = 0; k < f->vertexCount; k++) printf(" %.0f,%.0f", (double)f->vertices[k]->x, (double)f->vertices[k]->y);
            printf("\n");
        }
        if (f->plane == NULL || f->vertices == NULL || fabsf(nz(f)) < 0.1f || !in_plan(f, x, y)) continue;
        printf("COLUMN %.0f,%.0f face %u z=%.1f nz=%.2f flags=%08x brush=%d slot=%d tex=%.32s\n", (double)x, (double)y, i, (double)height_at(f, x, y),
               (double)nz(f), f->flags, g_owner[i], g_owner[i] >= 0 && g_owner[i] < 2048 ? n->polySlot[g_owner[i]] : -1,
               n->map->textureNames + 32 * f->textureId);
    }
}

void Nav_Touching(const Nav *n, const float p[3], float r)
{
    uint32_t i;
    g_square = n->square;
    for (i = 0; i < n->map->faceCount; i++) {
        const MapFace *f = &n->map->faces[i];
        int k;
        if (f->plane == NULL || f->vertices == NULL || !touches(f, p, r, p[2] + n->step + 1.0f, p[2] + n->height)) continue;
        printf("TOUCH face %u%s n=%.2f,%.2f,%.2f flags=%08x brush=%d tex=%.32s:", i, open_face(f) ? " (open)" : "", (double)f->plane->normal[0], (double)f->plane->normal[1],
               (double)nz(f), f->flags, g_owner[i], n->map->textureNames + 32 * f->textureId);
        for (k = 0; k < f->vertexCount && k < 8; k++) printf(" %.0f,%.0f,%.0f", (double)f->vertices[k]->x, (double)f->vertices[k]->y, (double)f->vertices[k]->z);
        printf("\n");
    }
}

/* Is p in the solid of a brush? Along an axis one then leaves more solids than one enters, both ways.
 * One axis of the three is enough: some brushes lack the faces nobody sees. One that lacks a face on
 * every axis counts as empty, and between two separate halves without inner faces is "inside". */
static int in_brush(const Map *map, const MapPolyobj *po, const float p[3])
{
    int c, k, i;
    for (c = 0; c < 3; c++) {
        int left[2] = { 0, 0 }, u = (c + 1) % 3, w = (c + 2) % 3;
        for (k = 0; k < po->faceCount; k++) {
            const MapFace *f = &map->faces[po->startFace + k];
            const float   *v;
            int            in = 0, n = f->vertexCount, down, out;   /* down the axis; its front looks up the axis */
            if (open_face(f) || fabsf(f->plane->normal[c]) < 1e-4f) continue;
            for (i = 0; i < n; i++) {
                const float *a = &f->vertices[i]->x, *b = &f->vertices[(i + 1) % n]->x;
                if ((a[w] > p[w]) != (b[w] > p[w]) && p[u] < a[u] + (p[w] - a[w]) * (b[u] - a[u]) / (b[w] - a[w])) in = !in;
            }
            if (!in) continue;
            v = f->plane->normal;
            down = (f->plane->dist - v[0] * p[0] - v[1] * p[1] - v[2] * p[2]) / v[c] < 0.0f;
            out = (v[c] > 0.0f) != ((f->flags & MAP_FF_DISAGREE) != 0u);
            left[down] += out != down ? 1 : -1;
        }
        if (left[0] > 0 && left[1] > 0) return 1;
    }
    return 0;
}

/* How far a brush is from the axis of an upright cylinder at p, in plan, between its feet and its
 * head; 0 when a face crosses the axis or the axis is in the solid. */
float Nav_BrushGap(const Nav *n, int poly, const float p[3], float height)
{
    const MapPolyobj *po = &n->map->polyobjs[poly];
    float best = 1e9f, mid[3];
    int   k;
    for (k = 0; k < po->faceCount; k++) {
        const MapFace *f = &n->map->faces[po->startFace + k];
        float d;
        if (open_face(f) || f->mins[2] >= p[2] + height || f->maxs[2] <= p[2]) continue;
        d = slab_distance(f, p[0], p[1], p[2], p[2] + height);
        if (d < best) best = d;
    }
    if (best <= 0.0f) return 0.0f;
    mid[0] = p[0]; mid[1] = p[1]; mid[2] = p[2] + 0.5f * height;          /* no face crosses the axis: any point of it will do */
    return in_brush(n->map, po, mid) ? 0.0f : best;
}
