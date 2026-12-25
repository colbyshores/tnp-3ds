/*
 * automap.c - see automap.h.
 *
 * A sheet of heights around the player: each floor face of the map that they could stand on, or look down to, is drawn into
 * it, a few faces for each picture of the game, and then turned into colours; an outline is where a neighbour is missing or
 * a step too high. Walls and ceilings need not be known for that. When the player comes near the sheet's edge, or changes
 * the storey, the next one is made in the background and takes its place.
 *
 * Provenance: original.
 */
#include "automap.h"

#include <math.h>
#include <string.h>

#include "map/map.h"
#include "pal.h"
#include "render/world/world.h"

enum {
    SHEET_W = 512, SHEET_H = 448,         /* pixels of 8 units: 4096 x 3584 */
    MARGIN = 90,                          /* nearer to its edge than this, a new one is begun */
    CELL = 128, CELLS = 256,              /* what is known, in squares of 128 units */
    REVEAL = 5,                           /* squares around the player */
    LOOKED = 400, DRAWN = 16, ROWS = 8,   /* for one picture: faces looked at, faces drawn, rows coloured */
    HURRY = 3,                            /* times that while there is none yet */
    CORNERS = 64,                         /* the levels have 26 at most */
    NOTHING = -32768
};
#define UNITS 8.0f
#define STOREY 72.0f                      /* another height than this: another sheet */
#define ABOVE  56.0f                      /* floors up to so much above the feet are theirs */
#define STEP   40                         /* higher, and nobody climbs it */

/* VAMPIRE.PAL, as in STATBAR\MAPS and STATBAR\PDDMID */
enum { INK_BACK = 1, INK_GRID = 130, INK_LOW = 131, INK_FLOOR = 135, INK_LEDGE = 138, INK_WALL = 141, INK_LIQUID = 232,
       INK_SHORE = 234 };

/* A pixel of a sheet: what is there, the brighter the higher; whether a line of the grid goes through it; whether nobody has
 * been near yet. So the picture takes one look for each pixel, and k_ink turns all that into a colour. */
enum { P_NOTHING, P_LOW, P_FLOOR, P_LEDGE, P_WALL, P_LIQUID, P_SHORE, P_KINDS, P_GRID = 8, P_HIDDEN = 16, P_ALL = 32 };
static const uint8_t k_kind[P_KINDS] = { INK_BACK, INK_LOW, INK_FLOOR, INK_LEDGE, INK_WALL, INK_LIQUID, INK_SHORE };

typedef struct {
    float   x, y, z;                      /* the world at its top left corner; the height it is for */
    uint8_t ink[SHEET_H][SHEET_W];
    uint8_t half[SHEET_H / 2][SHEET_W / 2];       /* from afar: of four pixels the brightest, so no outline is lost */
} Sheet;

static struct {
    const Map *map;
    uint32_t   level, next;               /* the face to look at next */
    Sheet     *shown, *made;
    int16_t   *height;                    /* of the one that is made; bit 0: a liquid */
    int        making, row, there;
    uint8_t    known[CELLS][CELLS];
} A;

void Automap_Forget(void)
{
    PAL_Mem_Free(A.shown);
    PAL_Mem_Free(A.made);
    PAL_Mem_Free(A.height);
    memset(&A, 0, sizeof A);
}

static int memory(void)
{
    if (A.shown == NULL)
        A.shown = (Sheet *) PAL_Mem_Alloc(sizeof *A.shown);
    if (A.made == NULL)
        A.made = (Sheet *) PAL_Mem_Alloc(sizeof *A.made);
    if (A.height == NULL)
        A.height = (int16_t *) PAL_Mem_Alloc((size_t) SHEET_W * SHEET_H * sizeof *A.height);
    return A.shown != NULL && A.made != NULL && A.height != NULL;
}

static void begin(const float pos[3])
{
    int i;

    A.made->x = (floorf(pos[0] / (UNITS * 32.0f)) * 32.0f - SHEET_W / 2) * UNITS;
    A.made->y = (floorf(pos[1] / (UNITS * 32.0f)) * 32.0f + SHEET_H / 2) * UNITS;
    A.made->z = pos[2];
    for (i = 0; i < SHEET_W * SHEET_H; i++)
        A.height[i] = NOTHING;
    A.next = 0u;
    A.row = 0;
    A.making = 1;
}

/* Its shadow on the sheet: spans between pairs of edges, for any outline. The highest floor counts. */
static void floor_face(const MapFace *f, float top)
{
    const float nz = f->plane->normal[2], slopeX = -f->plane->normal[0] / nz * UNITS;
    const int   n = f->vertexCount;
    const int   wet = (f->flags & MAP_FF_LIQUID) != 0u;
    float       x[CORNERS], y[CORNERS], low = 1e9f, high = -1e9f;
    int         i, k, row, last;

    for (i = 0; i < n; i++) {
        x[i] = (f->vertices[i]->x - A.made->x) / UNITS;
        y[i] = (A.made->y - f->vertices[i]->y) / UNITS;
        if (!(fabsf(x[i]) < 1e6f && fabsf(y[i]) < 1e6f))        /* a damaged map: also what is no number */
            return;
        low = y[i] < low ? y[i] : low;
        high = y[i] > high ? y[i] : high;
    }
    row = low < 0.0f ? 0 : (int) ceilf(low - 0.5f);
    last = high > (float) SHEET_H ? SHEET_H - 1 : (int) ceilf(high - 0.5f) - 1;
    for (; row <= last; row++) {
        const float at = (float) row + 0.5f;
        float       cut[CORNERS];
        int         cuts = 0;

        for (i = 0, k = n - 1; i < n; k = i++)
            if ((y[i] > at) != (y[k] > at)) {
                const float c = x[i] + (at - y[i]) * (x[k] - x[i]) / (y[k] - y[i]);
                int         j = cuts++;

                for (; j > 0 && cut[j - 1] > c; j--)
                    cut[j] = cut[j - 1];
                cut[j] = c;
            }
        for (i = 0; i + 1 < cuts; i += 2) {
            const int from = cut[i] < 0.0f ? 0 : (int) ceilf(cut[i] - 0.5f);
            const int to = cut[i + 1] > (float) SHEET_W ? SHEET_W : (int) ceilf(cut[i + 1] - 0.5f);
            int16_t  *h = A.height + (size_t) row * SHEET_W;
            float     z = (f->plane->dist - f->plane->normal[0] * (A.made->x + ((float) from + 0.5f) * UNITS) -
                           f->plane->normal[1] * (A.made->y - at * UNITS)) / nz;

            for (k = from; k < to; k++, z += slopeX)
                if (z <= top && z > -16000.0f && z < 16000.0f) {
                    const int16_t v = (int16_t) (((int) z & ~1) | wet);

                    if (v > h[k])
                        h[k] = v;
                }
        }
    }
}

/* The square of what is known at the sheet's corner; its rows go down, the world's up. */
static void corner(const Sheet *sh, int *column, int *line)
{
    *column = (int) floorf(sh->x / CELL) + CELLS / 2;
    *line = (int) floorf(sh->y / CELL) + CELLS / 2 - 1;
}

static int hidden(int r, int c) { return r < 0 || r >= CELLS || c < 0 || c >= CELLS || !A.known[r][c] ? P_HIDDEN : 0; }

static void colour_row(int row)
{
    const int16_t *h = A.height + (size_t) row * SHEET_W;
    uint8_t       *to = A.made->ink[row];
    const int      feet = (int) A.made->z - 24;     /* the player's middle is above them */
    int            x, column, line, flags = 0;

    corner(A.made, &column, &line);
    for (x = 0; x < SHEET_W; x++) {
        const int16_t near[4] = { x > 0 ? h[x - 1] : NOTHING, x < SHEET_W - 1 ? h[x + 1] : NOTHING,
                                  row > 0 ? h[x - SHEET_W] : NOTHING, row < SHEET_H - 1 ? h[x + SHEET_W] : NOTHING };
        int           i, wall = 0, ledge = 0, kind = P_NOTHING;

        if (x % (CELL / 8) == 0)
            flags = hidden(line - row / (CELL / 8), column + x / (CELL / 8));
        if (h[x] != NOTHING) {
            for (i = 0; i < 4; i++) {
                wall |= near[i] == NOTHING;
                ledge |= near[i] != NOTHING && near[i] - h[x] > STEP;        /* on the lower side */
            }
            if (h[x] & 1)
                kind = wall || ledge ? P_SHORE : P_LIQUID;
            else
                kind = wall ? P_WALL : ledge ? P_LEDGE : h[x] < feet - 64 ? P_LOW : P_FLOOR;
        }
        to[x] = (uint8_t) (kind | flags | (x % 32 == 0 || row % 32 == 0 ? P_GRID : 0));
    }
}

static void halve_row(int row)
{
    const uint8_t *a = A.made->ink[row - 1], *b = A.made->ink[row];
    uint8_t       *to = A.made->half[row / 2];
    int            x;

    for (x = 0; x < SHEET_W; x += 2) {
        const int p = (a[x] & 7) > (a[x + 1] & 7) ? a[x] & 7 : a[x + 1] & 7, q = (b[x] & 7) > (b[x + 1] & 7) ? b[x] & 7 : b[x + 1] & 7;

        *to++ = (uint8_t) ((p > q ? p : q) | (a[x] & (P_HIDDEN | P_GRID)));
    }
}

static void reveal(Sheet *sh, int r, int c)
{
    int column, line, x, y;

    corner(sh, &column, &line);
    y = (line - r) * (CELL / 8);
    x = (c - column) * (CELL / 8);
    if (x < 0 || x >= SHEET_W || y < 0 || y >= SHEET_H)
        return;
    for (r = 0; r < CELL / 8; r++)
        for (c = 0; c < CELL / 8; c++) {
            sh->ink[y + r][x + c] &= (uint8_t) ~P_HIDDEN;
            sh->half[(y + r) / 2][(x + c) / 2] &= (uint8_t) ~P_HIDDEN;
        }
}

/* 1 = the sheet is finished and shown. */
static int go_on(void)
{
    const uint32_t most = A.there ? LOOKED : HURRY * LOOKED;
    const int      faces = A.there ? DRAWN : HURRY * DRAWN, rows = A.there ? ROWS : HURRY * ROWS;
    uint32_t       looked = 0u;
    int            drawn = 0;

    while (A.next < A.map->faceCount) {
        const MapFace *f = &A.map->faces[A.next];
        const float    left = A.made->x, up = A.made->y;

        if (looked++ >= most || drawn >= faces)
            return 0;
        A.next++;
        if (f->plane == NULL || !(f->plane->normal[2] >= 0.7f) || f->vertexCount < 3 || f->vertexCount > CORNERS ||
            (f->flags & (WORLD_EMIT_SKIP_MASK | MAP_FF_POLYOBJ)) != 0u || f->mins[2] > A.made->z + ABOVE ||
            f->maxs[2] < A.made->z - 640.0f || f->maxs[0] < left || f->mins[0] > left + SHEET_W * UNITS ||
            f->mins[1] > up || f->maxs[1] < up - SHEET_H * UNITS)
            continue;
        floor_face(f, A.made->z + ABOVE);
        drawn++;
    }
    for (drawn = 0; drawn < rows && A.row < SHEET_H; drawn++, A.row++) {
        colour_row(A.row);
        if (A.row & 1)
            halve_row(A.row);
    }
    if (A.row < SHEET_H)
        return 0;
    {
        Sheet *was = A.shown;

        A.shown = A.made;
        A.made = was;
        A.making = 0;
        A.there = 1;
    }
    return 1;
}

int Automap_Step(const Map *map, uint32_t level, const float pos[3])
{
    const int column = (int) floorf(pos[0] / CELL) + CELLS / 2, line = (int) floorf(pos[1] / CELL) + CELLS / 2;
    int       changed = 0, r, c;

    if (map == NULL || !memory())
        return 0;
    if (A.map != map || A.level != level) {
        memset(A.known, 0, sizeof A.known);
        A.map = map;
        A.level = level;
        A.there = 0;
        begin(pos);
        changed = 1;
    }
    for (r = line - REVEAL; r <= line + REVEAL; r++)
        for (c = column - REVEAL; c <= column + REVEAL; c++)
            if (r >= 0 && r < CELLS && c >= 0 && c < CELLS && !A.known[r][c] &&
                (r - line) * (r - line) + (c - column) * (c - column) <= REVEAL * REVEAL + 2) {
                A.known[r][c] = 1u;
                if (A.there)
                    reveal(A.shown, r, c);
                if (A.making)             /* the rows that are there already; the others look for themselves */
                    reveal(A.made, r, c);
                changed = 1;
            }
    if (!A.making) {
        const float x = (pos[0] - A.shown->x) / UNITS, y = (A.shown->y - pos[1]) / UNITS;

        if (x < MARGIN + 80 || x > SHEET_W - MARGIN - 80 || y < MARGIN || y > SHEET_H - MARGIN ||
            fabsf(pos[2] - A.shown->z) > STOREY)
            begin(pos);
    }
    return (A.making && go_on()) || changed;
}

#define PIECE 16
/* PIECE pixels that all lie on the sheet, not on its rim, four at a time: what the Old 3DS does best. Both places are in one
 * word, 9 bits and 7 behind the point each; that is exact enough for so few. */
static inline void piece(uint8_t *to, const uint8_t *ink, const uint8_t *colour, int a, int b, int du, int dv, int bits)
{
    const uint32_t across = (1u << bits) - 1u, step = ((uint32_t) (dv >> 9) << 16) + (uint32_t) (du >> 9);
    uint32_t       at = ((uint32_t) (b >> 9) << 16) + (uint32_t) (a >> 9);
    int            i;

    for (i = 0; i < PIECE; i += 4) {
        uint8_t four[4];

#define NEXT(k) four[k] = colour[ink[(at >> 23 << bits) | (at >> 7 & across)]]; at += step
        NEXT(0); NEXT(1); NEXT(2); NEXT(3);
#undef NEXT
        memcpy(to + i, four, 4);
    }
}

/* The view lies anyhow on the sheet: along a row of the picture go two sums, in 1/65536 pixels of the sheet. Its corner
 * is on the grid's lines, and on a corner of the squares that are known or not. A sheet is convex: when both ends of a
 * piece are on it, so is all between them. */
void Automap_Draw(uint8_t *fb, int w, const AutomapView *v)
{
    const int      shift = v->far ? 1 : 0, grid = (32 >> shift) - 1;
    const unsigned wide = SHEET_W >> shift, high = SHEET_H >> shift;
    const float    unit = v->far ? 2.0f * UNITS : UNITS, s = sinf(v->up), c = cosf(v->up);
    /* one that is far away, for a player who has just been put elsewhere, is as good as none */
    const int      there = A.there && fabsf(v->at[0] - A.shown->x) < 65536.0f && fabsf(v->at[1] - A.shown->y) < 65536.0f;
    const float    left = there ? A.shown->x : (floorf(v->at[0] / 256.0f) * 32.0f - SHEET_W / 2) * UNITS;
    const float    top = there ? A.shown->y : (floorf(v->at[1] / 256.0f) * 32.0f + SHEET_H / 2) * UNITS;
    const uint8_t *ink = !there ? NULL : v->far ? A.shown->half[0] : A.shown->ink[0];
    const int      du = (int) (s * 65536.0f), dv = (int) (c * 65536.0f);
    uint8_t        colour[P_ALL];
    int            x, y, i;

    for (i = 0; i < P_ALL; i++) {
        const int kind = i & P_HIDDEN ? P_NOTHING : i & 7;

        colour[i] = kind == P_NOTHING && (i & P_GRID) ? INK_GRID : kind < P_KINDS ? k_kind[kind] : INK_BACK;
    }
    /* In strips from the top down: across the sheet's rows the cache of an Old 3DS holds 32 of them, not a whole row of the
     * picture. Down the picture the sums change by (-dv, du). */
    for (x = v->x0; x < v->x1; x += PIECE) {
        const float dx = (float) (x - v->x), dy = (float) (v->y0 - v->y);
        const int   n = v->x1 - x < PIECE ? v->x1 - x : PIECE;
        int         a0 = (int) (((v->at[0] - left) / unit + dx * s - dy * c) * 65536.0f);
        int         b0 = (int) (((top - v->at[1]) / unit + dx * c + dy * s) * 65536.0f);

        for (y = v->y0; y < v->y1; y++, a0 -= dv, b0 += du) {
            uint8_t  *to = fb + (size_t) y * (size_t) w + x;
            const int a1 = a0 + n * du, b1 = b0 + n * dv;
            int       a = a0, b = b0;

            if (ink != NULL && n == PIECE && (unsigned) (a >> 16) - 1u < wide - 2u && (unsigned) (b >> 16) - 1u < high - 2u &&
                (unsigned) (a1 >> 16) - 1u < wide - 2u && (unsigned) (b1 >> 16) - 1u < high - 2u) {
                if (shift)
                    piece(to, ink, colour, a, b, du, dv, 8);
                else
                    piece(to, ink, colour, a, b, du, dv, 9);
                continue;
            }
            for (i = 0; i < n; i++, a += du, b += dv) {
                const int p = a >> 16, q = b >> 16;

                if (ink != NULL && (unsigned) p < wide && (unsigned) q < high)
                    *to++ = colour[ink[(unsigned) q * wide + (unsigned) p]];
                else
                    *to++ = (p & grid) == 0 || (q & grid) == 0 ? INK_GRID : INK_BACK;
            }
        }
    }
}
