/* nav_gap_test.c: Nav_BrushGap against (1) the two made cases of the audit and their neighbours,
 * (2) every brush of every map, by a different method: the solid angle the brush fills around the
 * middle of the axis (4 pi inside, 0 outside), and a plain cut of the axis with each triangle.
 *   nav_gap_test TNP.VPK MAPS.VPK
 * Provenance: original. */
#include NAVC
#include "resource/resource.h"
#include "vpk.h"
static int bad, done;
static void is(const char *what, float got, float want)
{ done++; if (fabsf(got - want) > 0.01f) { bad++; printf("WRONG %s: %.2f, should be %.2f\n", what, (double)got, (double)want); } }

/* a prism over a rectangle whose top slopes along x: z = a at x0, b at x1 */
static MapFace     F[8];  static MapPlane P[8]; static MapVertex V[8]; static MapVertex *I[8][4]; static MapPolyobj O; static Map M; static Nav N;
static void prism(float x0, float x1, float y0, float y1, float z0, float a, float b, int nobottom)
{
    static const int q[6][4] = { {0,3,2,1}, {4,5,6,7}, {0,1,5,4}, {1,2,6,5}, {2,3,7,6}, {3,0,4,7} };
    int i, k, n = 0;
    float x[4] = { x0, x1, x1, x0 }, y[4] = { y0, y0, y1, y1 }, zt[4] = { a, b, b, a };
    memset(F, 0, sizeof F);
    for (i = 0; i < 4; i++) { V[i] = (MapVertex){ x[i], y[i], z0 }; V[i + 4] = (MapVertex){ x[i], y[i], zt[i] }; }
    for (i = nobottom ? 1 : 0; i < 6; i++, n++) {
        float e[3], g[3], *v = P[n].normal, l;
        for (k = 0; k < 4; k++) I[n][k] = &V[q[i][k]];
        F[n].vertices = I[n]; F[n].vertexCount = 4; F[n].plane = &P[n];
        for (k = 0; k < 3; k++) { e[k] = (&I[n][1]->x)[k] - (&I[n][0]->x)[k]; g[k] = (&I[n][2]->x)[k] - (&I[n][0]->x)[k]; }
        v[0] = e[1]*g[2]-e[2]*g[1]; v[1] = e[2]*g[0]-e[0]*g[2]; v[2] = e[0]*g[1]-e[1]*g[0];
        l = sqrtf(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]); for (k = 0; k < 3; k++) v[k] /= l;
        if (i & 1) { for (k = 0; k < 3; k++) v[k] = -v[k]; F[n].flags = MAP_FF_DISAGREE; }      /* both ways a map may store it */
        P[n].dist = v[0]*I[n][0]->x + v[1]*I[n][0]->y + v[2]*I[n][0]->z;
        for (k = 0; k < 3; k++) { int j; F[n].mins[k] = 1e9f; F[n].maxs[k] = -1e9f;
            for (j = 0; j < 4; j++) { float c = (&I[n][j]->x)[k]; if (c < F[n].mins[k]) F[n].mins[k] = c; if (c > F[n].maxs[k]) F[n].maxs[k] = c; } }
    }
    O.startFace = 0; O.faceCount = n; M.faces = F; M.polyobjs = &O; M.polyobjCount = 1; N.map = &M;
}
static float gap(float x, float y, float z, float h) { float p[3] = { x, y, z }; return Nav_BrushGap(&N, 0, p, h); }

/* triangles of a face, oriented outwards */
static double turn_of(const MapFace *f, const float p[3], const float q[3], int *cut)
{
    double nn[3] = { 0, 0, 0 }, sum = 0, s; int i, k, n = f->vertexCount;
    for (i = 0; i < n; i++) { const float *a = &f->vertices[i]->x, *b = &f->vertices[(i+1)%n]->x;
        nn[0] += (a[1]-b[1])*(double)(a[2]+b[2]); nn[1] += (a[2]-b[2])*(double)(a[0]+b[0]); nn[2] += (a[0]-b[0])*(double)(a[1]+b[1]); }
    s = nn[0]*f->plane->normal[0] + nn[1]*f->plane->normal[1] + nn[2]*f->plane->normal[2];
    if (f->flags & MAP_FF_DISAGREE) s = -s;
    s = s > 0 ? 1 : -1;
    for (i = 1; i + 1 < n; i++) {
        const float *t[3] = { &f->vertices[0]->x, &f->vertices[i]->x, &f->vertices[i+1]->x };
        double r[3][3], l[3], det, den, a2;
        for (k = 0; k < 3; k++) { int c; for (c = 0; c < 3; c++) r[k][c] = t[k][c] - p[c]; l[k] = sqrt(r[k][0]*r[k][0]+r[k][1]*r[k][1]+r[k][2]*r[k][2]); }
        det = r[0][0]*(r[1][1]*r[2][2]-r[1][2]*r[2][1]) - r[0][1]*(r[1][0]*r[2][2]-r[1][2]*r[2][0]) + r[0][2]*(r[1][0]*r[2][1]-r[1][1]*r[2][0]);
#define D(i,j) (r[i][0]*r[j][0]+r[i][1]*r[j][1]+r[i][2]*r[j][2])
        den = l[0]*l[1]*l[2] + D(0,1)*l[2] + D(1,2)*l[0] + D(2,0)*l[1];
        a2 = 2.0 * atan2(det, den); sum += s * a2;
    }
    /* the axis p..q (upright) against the face: height of its plane there, and an even-odd test */
    if (fabs(f->plane->normal[2]) > 1e-4 && in_plan(f, p[0], p[1])) { float z = height_at(f, p[0], p[1]); if (z > (p[2] < q[2] ? p[2] : q[2]) && z < (p[2] < q[2] ? q[2] : p[2])) *cut = 1; }
    return sum;
}

int main(int c, char **v)
{
    Zone *z; vpk_header_t h; vpk_archive_t arc; uint8_t *file = NULL, *im; size_t len = 0; uint32_t e; FILE *fp; int maps = 0;
    long brushes = 0, samples = 0, in = 0, cutn = 0, vague = 0, edge = 0, corners = 0, c03 = 0, c10 = 0, wrongin = 0, wrongout = 0, openb = 0; unsigned most = 0;
    prism(-100, 100, -100, 100, 0, 400, 400, 0);
    is("F1: deep inside a closed brush", gap(0, 0, 100, 64), 0);
    is("F1: off the middle", gap(70, -30, 100, 64), 0);
    is("beside it", gap(130, 0, 100, 64), 30);
    is("off its corner", gap(130, 140, 100, 64), 50);
    is("under it", gap(0, 0, -80, 64), 1e9f);
    is("on it", gap(0, 0, 400, 64), 1e9f);
    is("head in its bottom", gap(0, 0, -20, 64), 0);
    is("feet in its top", gap(0, 0, 380, 64), 0);
    prism(-100, 100, -100, 100, 0, 400, 400, 1);
    is("inside one without a bottom", gap(0, 0, 100, 64), 0);
    is("under one without a bottom", gap(0, 0, -80, 64), 1e9f);
    prism(-200, 200, -100, 100, -10, 0, 150, 0);              /* the top slopes: nz 0.94, z = 75 at x = 0 */
    is("F2: over a slope, its higher end beside the body", gap(0, 0, 100, 64), 200.0f * 25.0f / 75.0f);
    is("F2: the slope through the body", gap(0, 0, 50, 64), 0);
    is("F2: under the slope, in the solid", gap(150, 0, 20, 64), 0);
    is("F2: over the slope", gap(-150, 0, 160, 64), 1e9f);
    printf("made cases: %d, wrong %d\n", done, bad);
    if (c < 3) return bad != 0;
    z = Zone_Create("t", 256u << 20); Zone_SetCurrent(z);
    if (Resource_Init(v[1]) != RESOURCE_OK || Resource_Mount(v[2]) != RESOURCE_OK) return 2;
    fp = fopen(v[2], "rb"); fseek(fp, 0, SEEK_END); len = (size_t)ftell(fp); rewind(fp); file = malloc(len); if (fread(file, 1, len, fp) != len) return 2; fclose(fp);
    vpk_parse_header(file, len, &h); im = malloc(VPK_HEADER_SIZE + (size_t)h.packDirLen); memcpy(im, file, VPK_HEADER_SIZE); memcpy(im + VPK_HEADER_SIZE, file + h.packDirPos, h.packDirLen);
    vpk_parse_index(im, VPK_HEADER_SIZE + (size_t)h.packDirLen, &arc);
    srand(1);
    for (e = 0; e < Resource_PackEntryCount(1); e++) {
        vpk_entry_t en; Map *m; uint32_t b; size_t L;
        vpk_index_record_parse(vpk_archive_record(&arc, e), &en); L = strlen(en.name);
        if (L < 4 || strcasecmp(en.name + L - 4, ".vbm") != 0) continue;
        if ((m = Map_Load(en.name)) == NULL) { printf("cannot load %s\n", en.name); return 2; }
        maps++; N.map = m;
        for (b = 0; b < m->polyobjCount; b++) {
            const MapPolyobj *o = &m->polyobjs[b]; const float *lo = &m->polyobjMins[b*3], *hi = &m->polyobjMaxs[b*3]; int s, k, vg = 0;
            brushes++;
            for (k = 0; k < o->faceCount; k++) { const MapFace *f = &m->faces[o->startFace+k]; int j; if (f->vertexCount > most) most = f->vertexCount;
                for (j = 0; j < f->vertexCount; j++) { float d = fabsf(f->plane->normal[0]*f->vertices[j]->x + f->plane->normal[1]*f->vertices[j]->y + f->plane->normal[2]*f->vertices[j]->z - f->plane->dist); corners++; if (d > 0.3f) c03++; if (d > 1.0f) c10++; } }
            for (s = 0; s < 200; s++) {
                float r[3], p[3], q[3], g, near = 1e9f; double w = 0; int cut = 0, sure = 0, i;
                for (i = 0; i < 3; i++) r[i] = (float)rand() / (float)RAND_MAX;
                for (i = 0; i < 2; i++) p[i] = lo[i] - 8.0f + r[i] * (hi[i] - lo[i] + 16.0f);
                p[2] = lo[2] - 64.0f + r[2] * (hi[2] - lo[2] + 64.0f);
                q[0] = p[0]; q[1] = p[1]; q[2] = p[2] + 32.0f;
                { float top[3] = { p[0], p[1], p[2] + 64.0f }, dummy[3]; int c2 = 0; memcpy(dummy, q, 12);
                  for (k = 0; k < o->faceCount; k++) { const MapFace *f = &m->faces[o->startFace+k]; if (open_face(f)) continue; { float d = slab_distance(f, p[0], p[1], p[2] - 1.0f, p[2] + 65.0f); if (d < near) near = d; if (slab_distance(f, p[0], p[1], p[2] + 1.0f, p[2] + 63.0f) <= 0.0f && fabsf(f->plane->normal[2]) > 0.1f) sure = 1; } w += turn_of(f, q, dummy, &c2); (void)turn_of(f, p, top, &cut); } }
                w /= 4.0 * 3.14159265358979;
                samples++;
                g = Nav_BrushGap(&N, (int)b, p, 64.0f);
                if (near < 1.0f && !sure) { edge++; continue; }               /* plane and corners of a face differ by up to 1: no telling */
                if (cut) { cutn++; if (g > 0.0f) wrongout++; continue; }
                if (fabs(w - floor(w + 0.5)) > 0.02) { vague++; vg = 1; continue; }
                if (w > 0.5) { in++; if (g > 0.0f) { if (wrongin < 5) printf("  %s brush %u at %.0f,%.0f,%.0f: inside, gap %.1f\n", en.name, b, p[0], p[1], p[2], (double)g); wrongin++; } }
                else if (g <= 0.0f) { if (wrongout < 10) printf("  %s brush %u at %.1f,%.1f,%.1f: outside (w %.3f), gap 0\n", en.name, b, p[0], p[1], p[2], w); wrongout++; }
            }
            openb += vg;
        }
        Map_Free(m);
    }
    printf("%d maps, %ld brushes (%ld not closed), faces of at most %u corners\n", maps, brushes, openb, most);
    printf("corners off the plane of their face: of %ld, by more than 0.3 units %ld, more than 1 %ld\n", corners, c03, c10);
    printf("%ld places: a face crosses the axis %ld, inside %ld, vague (brush not closed) %ld, too near a face to tell %ld; inside but gap > 0: %ld; else wrong: %ld\n", samples, cutn, in, vague, edge, wrongin, wrongout);
    return bad || wrongin || wrongout;
}
