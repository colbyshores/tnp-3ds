/*
 * world_selftest.c — validation for the BSP world-face collection lane.
 *
 *   world_selftest [<pack.vpk>] [--map <name>] [--quiet]
 *
 * Part 1 is synthetic and always runs: a hand-built BSP pins the traversal order
 * for a camera on each side of the splitting plane, the on-plane case, the leaf
 * sentinel, the out-of-range child, the cycle guard, the depth guard, every
 * R_EmitFace / R_DrawFace reject, the translucent deferral and the face cap.
 *
 * Part 2 needs a USER-SUPPLIED pack (nothing is bundled) and drives the real
 * geometry through the engine's Resource/Zone/MAP subsystems:
 *
 *   - the traversal terminates: nodesVisited <= bspCount, neither guard fired
 *   - a camera inside the map yields a non-zero face list, and every entry is a
 *     real MapFace of that map with vertexCount in 3..61, no flags & 0x11000 and
 *     no textureId == -1
 *   - faceCap is honoured: the count is <= the cap and the stop flag is set
 *   - the output bound behaves the same way
 *
 * The BSP list fixup (world/README.md PD-W1): src/engine/map/map.c currently
 * loads the four always-zero front/back shorts into MapBspNode.countA..countD
 * instead of the agree/disagree shorts the engine keeps, so on real maps every
 * node list range is zero and no traversal could emit anything. The harness
 * re-reads the raw VBM through the resource layer and patches the loaded Map in
 * memory, which lets this lane be tested end to end without editing another
 * lane's file. If map.c is fixed, the fixup detects it and does nothing.
 *
 * This is a test harness, not engine code: it uses stdio, malloc and libm. The
 * subsystem under test (../world.c) does not.
 *
 * Provenance: original.
 */
#include "world.h"
#include "map.h"
#include "resource.h"
#include "zone.h"
#include "pal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int quiet;

static void check(int ok, const char *what, const char *detail)
{
    if (ok) {
        if (!quiet) {
            printf("  ok    %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
        }
        return;
    }
    failures++;
    printf("  FAIL  %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
}

static void note(const char *fmt, ...)
{
    va_list ap;

    if (quiet) {
        return;
    }
    fputs("  info  ", stdout);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}

/* ------------------------------------------------------------------ */
/* Synthetic world                                                     */
/* ------------------------------------------------------------------ */

/*
 * Three nodes, all planes normal (1,0,0) so the side test is camX - dist:
 *
 *   plane 0  dist     0   side = camX          (the tested split)
 *   plane 1  dist  -1000  always the front side
 *   plane 2  dist  +1000  always the back side
 *
 *   node 0  plane 0  front=1 back=2  agree=[0,2)  disagree=[2,3)
 *   node 1  plane 1  leaf children   agree=[3,4)
 *   node 2  plane 2  leaf children   disagree=[4,5)
 *
 * camX > 0.25  -> node1(f3), node0 agree(f0,f1), node2(f4)
 * camX < -.25  -> node2(f4), node0 disagree(f2), node1(f3)
 * |camX|<=.25  -> node2(f4), node1(f3)          (no list at the root)
 */
#define SYNTH_FACES 16
#define SYNTH_PLANES 3
#define SYNTH_NODES 3

static MapFace g_faces[SYNTH_FACES];
static MapPlane g_planes[SYNTH_PLANES];
static MapBspNode g_nodes[SYNTH_NODES];
static Map g_synth;

static void synth_set_face(int i, uint32_t flags, uint16_t texId, uint16_t nVerts)
{
    MapFace *f = &g_faces[i];

    memset(f, 0, sizeof *f);
    f->flags = flags;
    f->textureId = texId;
    f->vertexCount = nVerts;
    f->mins[0] = (float) i;
    f->maxs[0] = (float) i;
}

static void synth_set_node(int i, int plane, int front, int back,
                           int agreeFirst, int agreeNum, int disFirst, int disNum)
{
    MapBspNode *n = &g_nodes[i];

    memset(n, 0, sizeof *n);
    n->planeNum = (int16_t) plane;
    n->childFront = (int16_t) front;
    n->childBack = (int16_t) back;
    n->countA = (int16_t) agreeFirst;
    n->countB = (int16_t) agreeNum;
    n->countC = (int16_t) disFirst;
    n->countD = (int16_t) disNum;
}

static void synth_build(void)
{
    int i;

    memset(g_planes, 0, sizeof g_planes);
    memset(g_faces, 0, sizeof g_faces);
    memset(g_nodes, 0, sizeof g_nodes);
    memset(&g_synth, 0, sizeof g_synth);

    g_planes[0].normal[0] = 1.0f;
    g_planes[0].dist = 0.0f;
    g_planes[1].normal[0] = 1.0f;
    g_planes[1].dist = -1000.0f;
    g_planes[2].normal[0] = 1.0f;
    g_planes[2].dist = 1000.0f;

    /* f0 opaque, f1 translucent, f2 root disagree, f3 front child, f4 back
     * child (translucent). */
    synth_set_face(0, 0u, 3u, 4u);
    synth_set_face(1, WORLD_FF_TRANSLUCENT, 3u, 4u);
    synth_set_face(2, 0u, 3u, 4u);
    synth_set_face(3, 0u, 3u, 4u);
    synth_set_face(4, WORLD_FF_TRANSLUCENT2, 3u, 4u);

    synth_set_node(0, 0, 1, 2, 0, 2, 2, 1);
    synth_set_node(1, 1, -1, -1, 3, 1, 0, 0);
    synth_set_node(2, 2, -1, -1, 0, 0, 4, 1);

    g_synth.planeCount = SYNTH_PLANES;
    g_synth.planes = g_planes;
    g_synth.faceCount = 5u;
    g_synth.faces = g_faces;
    g_synth.bspCount = SYNTH_NODES;
    g_synth.bspNodes = g_nodes;
    for (i = 0; i < 8; i++) {
        g_synth.name[i] = 't';
    }
}

/* wantFaces / wantTrans are parallel, -1 terminated. */
static int order_matches(const WorldFace *got, int n, const int *wantFaces,
                         const int *wantTrans)
{
    int i = 0;

    while (wantFaces[i] >= 0) {
        if (i >= n || got[i].face != &g_faces[wantFaces[i]]
            || got[i].translucent != wantTrans[i]) {
            return 0;
        }
        i++;
    }
    return i == n;
}

static void test_order(void)
{
    WorldFace out[16];
    int stop = -1;
    int n;
    const int frontWant[] = { 3, 0, 1, 4, -1 };
    const int frontTrans[] = { 0, 0, 1, 1, -1 };
    const int backWant[] = { 4, 2, 3, -1 };
    const int backTrans[] = { 1, 0, 0, -1 };
    const int onWant[] = { 4, 3, -1 };
    const int onTrans[] = { 1, 0, -1 };
    Ren_Vec3 cam;

    synth_build();

    cam = Ren_V3(10.0f, 0.0f, 0.0f);
    n = World_CollectFaces(NULL, &cam, &g_synth, out, 16, -1, &stop);
    check(n == 4 && order_matches(out, n, frontWant, frontTrans),
          "front side: front child, agree list, back child", NULL);
    check(stop == 0, "front side: no truncation", NULL);
    check(World_LastStats()->nodesVisited == SYNTH_NODES,
          "front side: every node visited once", NULL);
    check(World_LastStats()->leafChildren == 4,
          "leaf sentinel: four -1 children not recursed", NULL);
    check(World_LastStats()->translucentEmitted == 2,
          "translucent classes deferred", NULL);

    cam = Ren_V3(-10.0f, 0.0f, 0.0f);
    n = World_CollectFaces(NULL, &cam, &g_synth, out, 16, -1, &stop);
    check(n == 3 && order_matches(out, n, backWant, backTrans),
          "back side: back child, disagree list, front child", NULL);

    cam = Ren_V3(0.0f, 0.0f, 0.0f);
    n = World_CollectFaces(NULL, &cam, &g_synth, out, 16, -1, &stop);
    check(n == 2 && order_matches(out, n, onWant, onTrans),
          "on-plane (|d| <= 0.25): children only, no list", NULL);

    cam = Ren_V3(0.2f, 0.0f, 0.0f);
    n = World_CollectFaces(NULL, &cam, &g_synth, out, 16, -1, &stop);
    check(n == 2, "inside the epsilon band behaves as on-plane", NULL);
}

static void test_filter(void)
{
    WorldFace out[16];
    int stop = -1;
    int n;
    int i;
    int sawTrans = 0;
    Ren_Vec3 cam = Ren_V3(10.0f, 0.0f, 0.0f);

    synth_build();
    /* Put every face in the root's agree list so each filter runs. */
    synth_set_face(5, WORLD_FF_NODRAW, 3u, 4u);
    synth_set_face(6, WORLD_FF_MONSTERBLOCK, 3u, 4u);
    synth_set_face(7, 0u, WORLD_NO_TEXTURE, 4u);
    synth_set_face(8, 0u, 3u, 62u);
    synth_set_face(9, 0u, 3u, 2u);
    synth_set_face(10, WORLD_FF_FLATSHADE | WORLD_FF_TRANSLUCENT, 3u, 4u);
    g_synth.faceCount = 11u;
    synth_set_node(0, 0, -1, -1, 0, 11, 0, 0);

    n = World_CollectFaces(NULL, &cam, &g_synth, out, 16, -1, &stop);
    check(n == 6, "filter keeps only the six drawable faces", NULL);
    for (i = 0; i < n; i++) {
        const MapFace *f = out[i].face;
        if ((f->flags & WORLD_EMIT_SKIP_MASK) != 0u) {
            check(0, "no face with flags & 0x11000 is emitted", NULL);
        }
        if (f->textureId == WORLD_NO_TEXTURE) {
            check(0, "no face with textureId == -1 is emitted", NULL);
        }
        if ((int) f->vertexCount > WORLD_MAX_FACE_VERTICES
            || (int) f->vertexCount < 3) {
            check(0, "no face outside vertexCount 3..61 is emitted", NULL);
        }
        if (out[i].translucent) {
            sawTrans = 1;
        }
    }
    check(sawTrans == 1, "at least one deferred translucent face", NULL);
    check(World_LastStats()->skipMask == 2 && World_LastStats()->noTexture == 1
          && World_LastStats()->tooManyVerts == 1
          && World_LastStats()->tooFewVerts == 1,
          "each reject counted separately", NULL);
    check(World_LastStats()->opaqueEmitted == 4
          && World_LastStats()->translucentEmitted == 2,
          "FF_FLATSHADE translucent face stays on the opaque path", NULL);
    check(World_OpaqueFaces(out, n, NULL, 0) == -1, "partition rejects NULL out",
          NULL);
}

static void test_partition(void)
{
    WorldFace out[16];
    const MapFace *opaque[16];
    const MapFace *trans[16];
    int stop = -1;
    int n;
    int no;
    int nt;
    Ren_Vec3 cam = Ren_V3(10.0f, 0.0f, 0.0f);

    synth_build();
    n = World_CollectFaces(NULL, &cam, &g_synth, out, 16, -1, &stop);
    no = World_OpaqueFaces(out, n, opaque, 16);
    nt = World_TranslucentFaces(out, n, trans, 16);
    check(no + nt == n, "opaque + translucent partition covers the list", NULL);
    check(no == 2 && nt == 2, "partition split matches the synthetic world", NULL);
    check(opaque[0] == &g_faces[3] && opaque[1] == &g_faces[0],
          "partition preserves traversal order", NULL);
    check(trans[0] == &g_faces[1] && trans[1] == &g_faces[4],
          "translucent order is traversal order (draw it reversed)", NULL);
}

static void test_cap(void)
{
    WorldFace out[16];
    int stop = -1;
    int n;
    Ren_Vec3 cam = Ren_V3(10.0f, 0.0f, 0.0f);

    synth_build();
    n = World_CollectFaces(NULL, &cam, &g_synth, out, 16, 2, &stop);
    check(n == 2 && stop == 1, "faceCap honoured: count <= cap and stop set", NULL);
    check(World_LastStats()->truncatedByCap == 1, "faceCap stop counted", NULL);
    check(World_LastStats()->nodesVisited < SYNTH_NODES,
          "faceCap aborts the whole traversal, not just the list", NULL);

    n = World_CollectFaces(NULL, &cam, &g_synth, out, 2, -1, &stop);
    check(n == 2 && stop == 1, "output bound honoured", NULL);
    check(World_LastStats()->truncatedByOutput == 1,
          "output-bound stop counted", NULL);

    n = World_CollectFaces(NULL, &cam, &g_synth, out, 16, 0, &stop);
    check(n == 0 && stop == 1, "faceCap 0 collects nothing and reports the stop",
          NULL);

    n = World_CollectFaces(NULL, &cam, &g_synth, out, 0, -1, &stop);
    check(n == -1, "max <= 0 rejected", NULL);
    n = World_CollectFaces(NULL, &cam, NULL, out, 4, -1, &stop);
    check(n == -1, "NULL map rejected", NULL);
}

/* World_BoxVisible answers for the view of the last collection, not for an older one from the
 * same place, and leaves nothing out when it is asked about another place. */
static void test_box_visible(void)
{
    static const float mins[3] = { 90.0f, -5.0f, -5.0f }, maxs[3] = { 110.0f, 5.0f, 5.0f };
    WorldFace out[64];
    Ren_Vec3  eye = Ren_V3(0.0f, 0.0f, 0.0f), other = Ren_V3(1.0f, 0.0f, 0.0f);
    Ren_View  v;
    int       stop, ahead, beside;

    synth_build();
    memset(&v, 0, sizeof v);
    v.width = 320; v.height = 200;
    v.centreX = 160.0f; v.centreY = 100.0f;
    v.vpFov = 1.5f; v.aspect = 0.8333f;
    v.origin = eye;
    v.up = Ren_V3(0.0f, 0.0f, 1.0f);
    v.forward = Ren_V3(1.0f, 0.0f, 0.0f);
    v.right = Ren_V3(0.0f, -1.0f, 0.0f);
    (void)World_CollectFaces(&v, &eye, &g_synth, out, 64, -1, &stop);
    ahead = World_BoxVisible(&eye, mins, maxs);
    v.forward = Ren_V3(0.0f, 1.0f, 0.0f);
    v.right = Ren_V3(1.0f, 0.0f, 0.0f);
    (void)World_CollectFaces(&v, &eye, &g_synth, out, 64, -1, &stop);
    beside = World_BoxVisible(&eye, mins, maxs);
    check(ahead == 1 && beside == 0, "World_BoxVisible follows a turn on the spot", NULL);
    check(World_BoxVisible(&other, mins, maxs) == 1, "and culls nothing for another eye", NULL);
    (void)World_CollectFaces(NULL, &eye, &g_synth, out, 64, -1, &stop);
    check(World_BoxVisible(&eye, mins, maxs) == 1, "nor after a collection without a view", NULL);
}

static void test_termination(void)
{
    WorldFace out[64];
    int stop = -1;
    int n;
    int i;
    int chainLen = WORLD_MAX_DEPTH + 8;
    static MapBspNode chain[WORLD_MAX_DEPTH + 8];
    static MapFace chainFace[1];
    Map chainMap;
    Ren_Vec3 cam = Ren_V3(10.0f, 0.0f, 0.0f);

    /* Cycle: node0 -> node1 -> node0. */
    synth_build();
    synth_set_node(1, 1, 0, -1, 3, 1, 0, 0);
    n = World_CollectFaces(NULL, &cam, &g_synth, out, 64, -1, &stop);
    check(World_LastStats()->stoppedByNodeCap == 1 && stop == 1,
          "cyclic BSP stopped by the visited-node cap", NULL);
    check(World_LastStats()->nodesVisited <= SYNTH_NODES,
          "node cap never exceeds the node count", NULL);
    check(n >= 0, "cyclic BSP returns a count instead of hanging", NULL);

    /* Out-of-range child index. */
    synth_build();
    synth_set_node(0, 0, 99, -1, 0, 2, 2, 1);
    n = World_CollectFaces(NULL, &cam, &g_synth, out, 64, -1, &stop);
    check(World_LastStats()->badChildren == 1 && n == 2,
          "out-of-range child treated as a leaf", NULL);

    /* Chain deeper than the depth cap. */
    memset(chain, 0, sizeof chain);
    memset(chainFace, 0, sizeof chainFace);
    memset(&chainMap, 0, sizeof chainMap);
    chainFace[0].textureId = 1u;
    chainFace[0].vertexCount = 3u;
    synth_build();
    chainMap.planeCount = SYNTH_PLANES;
    chainMap.planes = g_planes;
    chainMap.faceCount = 1u;
    chainMap.faces = chainFace;
    chainMap.bspCount = (uint32_t) chainLen;
    chainMap.bspNodes = chain;
    for (i = 0; i < chainLen; i++) {
        chain[i].planeNum = 1; /* always the front side */
        chain[i].childFront = (int16_t) ((i + 1 < chainLen) ? i + 1 : -1);
        chain[i].childBack = -1;
        chain[i].countA = 0;
        chain[i].countB = 1;
    }
    n = World_CollectFaces(NULL, &cam, &chainMap, out, 64, -1, &stop);
    check(World_LastStats()->stoppedByDepth == 1 && stop == 1,
          "over-deep BSP stopped by the depth cap", NULL);
    check(World_LastStats()->maxDepth == WORLD_MAX_DEPTH,
          "depth cap is the recorded maximum", NULL);
    check(n >= 0, "deep chain returns instead of overflowing the stack", NULL);
}

static void test_distance(void)
{
    MapFace f;
    Ren_Vec3 cam = Ren_V3(0.0f, 0.0f, 0.0f);
    float want;

    synth_build();
    f = g_faces[0];
    f.mins[0] = 3.0f;
    f.maxs[0] = 5.0f;
    f.mins[2] = -1.0f;
    f.maxs[2] = 1.0f;
    want = sqrtf(4.0f * 4.0f);
    check(fabsf(World_FaceDistance(&cam, &f) - want) < 1e-4f,
          "dist is camPos to bbox centre", NULL);
    check(World_FaceDistance(NULL, &f) == 0.0f, "NULL distance is 0", NULL);
}

/* ------------------------------------------------------------------ */
/* Real map                                                            */
/* ------------------------------------------------------------------ */

static int16_t rd_i16(const uint8_t *p)
{
    return (int16_t) ((unsigned) p[0] | ((unsigned) p[1] << 8));
}

static int32_t rd_i32(const uint8_t *p)
{
    return (int32_t) ((unsigned) p[0] | ((unsigned) p[1] << 8)
                      | ((unsigned) p[2] << 16) | ((unsigned) p[3] << 24));
}

/*
 * PD-W1 fixup: copy the agree/disagree shorts (on-disk rec+16..rec+23) into
 * MapBspNode.countA..countD, which is where the engine keeps them and where
 * world.c reads them. Returns the number of nodes patched, 0 when the loaded
 * lists were already populated (map.c fixed), or -1 when the raw blob could not
 * be read.
 */
static int bsp_list_fixup(Map *map, const char *name)
{
    void *blob = NULL;
    size_t len = 0u;
    uint32_t i;
    uint32_t rawCount;
    long rawOffset;
    int patched = 0;
    int already = 0;
    const uint8_t *b;

    if (Resource_LoadFile(name, &blob, &len) != RESOURCE_OK || blob == NULL) {
        return -1;
    }
    b = (const uint8_t *) blob;
    if (len < 108u || memcmp(b, "VBM ", 4) != 0) {
        Resource_Free(blob);
        return -1;
    }
    rawCount = (uint32_t) rd_i32(b + 0x40);
    rawOffset = (long) rd_i32(b + 0x44);
    if (rawCount != map->bspCount || rawOffset < 0
        || (size_t) rawOffset + (size_t) rawCount * 44u > len) {
        Resource_Free(blob);
        return -1;
    }
    /* First: did the loader populate ANY list? The old loader left all nodes
     * zero; the fixed loader populates the non-empty ones (empty nodes are
     * legitimately empty). If any node is populated, the loader is fixed and we
     * must NOT patch the legitimately-empty nodes (that would inject spurious
     * faces). */
    for (i = 0; i < map->bspCount; i++) {
        const MapBspNode *n = &map->bspNodes[i];
        if (n->countA != 0 || n->countB != 0 || n->countC != 0 || n->countD != 0) {
            already++;
        }
    }
    if (already != 0) {
        Resource_Free(blob);
        note("bsp list fixup: loader populated %lu nodes; fixup disabled",
             (unsigned long) already);
        return 0;
    }
    /* Old loader: every node zero -> copy agree/disagree from rec+16..+22. */
    for (i = 0; i < map->bspCount; i++) {
        const uint8_t *rec = b + rawOffset + (size_t) i * 44u;
        MapBspNode *n = &map->bspNodes[i];
        n->countA = rd_i16(rec + 16);
        n->countB = rd_i16(rec + 18);
        n->countC = rd_i16(rec + 20);
        n->countD = rd_i16(rec + 22);
        if (n->countA || n->countB || n->countC || n->countD) patched++;
    }
    Resource_Free(blob);
    note("bsp list fixup: old loader (all zero); patched %lu nodes", (unsigned long) patched);
    return patched;
}

static int face_in_map(const Map *map, const MapFace *f)
{
    return f >= &map->faces[0] && f < &map->faces[map->faceCount];
}

static void test_real_map(const char *packPath, const char *mapName)
{
    Map *map;
    Zone *zone;
    WorldFace *out;
    const World_Stats *st;
    Ren_Vec3 cam;
    int stop = -1;
    int n;
    int i;
    int j;
    int bad = 0;
    int dup = 0;
    int cap;
    int capStop = -1;
    int patched;

    if (PAL_Init() != PAL_OK) {
        printf("  FAIL  PAL_Init\n");
        failures++;
        return;
    }
    if (Resource_Init(packPath) != RESOURCE_OK) {
        printf("  FAIL  Resource_Init('%s')\n", packPath);
        failures++;
        PAL_Shutdown();
        return;
    }
    zone = Zone_Create("world_selftest", 256u * 1024u * 1024u);
    if (zone == NULL) {
        printf("  FAIL  Zone_Create\n");
        failures++;
        Resource_Shutdown();
        PAL_Shutdown();
        return;
    }
    Zone_SetCurrent(zone);

    map = Map_Load(mapName);
    if (map == NULL) {
        printf("  FAIL  Map_Load('%s'): %s\n", mapName, Map_LastError());
        failures++;
        Resource_Shutdown();
        PAL_Shutdown();
        return;
    }
    printf("  info  loaded %s: %u faces, %u bsp nodes, %u planes\n", mapName,
           (unsigned) map->faceCount, (unsigned) map->bspCount,
           (unsigned) map->planeCount);

    patched = bsp_list_fixup(map, mapName);
    if (patched > 0) {
        printf("  info  PD-W1 fixup applied to %d nodes (map.c loads the wrong "
               "list shorts)\n", patched);
    }

    out = (WorldFace *) malloc(sizeof(WorldFace) * (size_t) (map->faceCount + 8u));
    if (out == NULL) {
        printf("  FAIL  out of memory\n");
        failures++;
        Map_Free(map);
        Resource_Shutdown();
        PAL_Shutdown();
        return;
    }

    cam = Ren_V3((map->worldMins[0] + map->worldMaxs[0]) * 0.5f,
                 (map->worldMins[1] + map->worldMaxs[1]) * 0.5f,
                 (map->worldMins[2] + map->worldMaxs[2]) * 0.5f);

    n = World_CollectFaces(NULL, &cam, map, out, (int) map->faceCount + 8, -1, &stop);
    st = World_LastStats();
    printf("  info  camera (%.0f, %.0f, %.0f): %d faces (%d opaque, %d translucent), "
           "%d nodes visited, max depth %d\n", cam.x, cam.y, cam.z, n,
           st->opaqueEmitted, st->translucentEmitted, st->nodesVisited,
           st->maxDepth);
    note("faces examined %lu, rejected skipMask %lu, noTexture %lu",
         (unsigned long) st->facesExamined, (unsigned long) st->skipMask,
         (unsigned long) st->noTexture);
    note("rejected tooManyVerts %lu, tooFewVerts %lu, badFaceIndex %lu",
         (unsigned long) st->tooManyVerts, (unsigned long) st->tooFewVerts,
         (unsigned long) st->badFaceIndex);

    check(n > 0, "camera inside the map emits a non-zero face list", NULL);
    check(st->stoppedByNodeCap == 0 && st->stoppedByDepth == 0,
          "traversal terminated without hitting a guard", NULL);
    check(st->nodesVisited <= (int) map->bspCount,
          "each BSP node visited at most once", NULL);
    note("nodes reachable from the root %lu of %lu (the shipped trees contain "
         "unreachable nodes)", (unsigned long) st->nodesVisited,
         (unsigned long) map->bspCount);
    check(stop == 0, "uncapped run reports no truncation", NULL);
    check(st->facesEmitted == n
          && st->opaqueEmitted + st->translucentEmitted == n,
          "counters agree with the returned count", NULL);

    for (i = 0; i < n; i++) {
        const MapFace *f = out[i].face;
        int expectTrans;

        if (!face_in_map(map, f)) {
            bad++;
            continue;
        }
        if ((int) f->vertexCount < 3 || (int) f->vertexCount > WORLD_MAX_FACE_VERTICES) {
            bad++;
        }
        if ((f->flags & WORLD_EMIT_SKIP_MASK) != 0u) {
            bad++;
        }
        if (f->textureId == WORLD_NO_TEXTURE) {
            bad++;
        }
        expectTrans = ((f->flags & WORLD_EMIT_TRANS_MASK) != 0u)
                   && ((f->flags & WORLD_FF_FLATSHADE) == 0u);
        if (out[i].translucent != expectTrans) {
            bad++;
        }
        if (!(out[i].dist >= 0.0f) || out[i].dist > 1e9f) {
            bad++;
        }
    }
    check(bad == 0, "every emitted face is a valid MapFace of this map", NULL);

    for (i = 1; i < n; i++) {
        for (j = 0; j < i; j++) {
            if (out[j].face == out[i].face) {
                dup++;
            }
        }
    }
    note("duplicate emissions %lu of %lu", (unsigned long) dup, (unsigned long) n);
    check(dup == 0, "no face is emitted twice", NULL);

    cap = 100;
    n = World_CollectFaces(NULL, &cam, map, out, (int) map->faceCount + 8, cap,
                           &capStop);
    check(n <= cap && capStop == 1, "faceCap honoured on the real map", NULL);
    printf("  info  faceCap %d -> %d faces, stop %d\n", cap, n, capStop);

    n = World_CollectFaces(NULL, &cam, map, out, 37, -1, &capStop);
    check(n <= 37 && capStop == 1, "output bound honoured on the real map", NULL);

    cam = Ren_V3(100000.0f, 100000.0f, 100000.0f);
    n = World_CollectFaces(NULL, &cam, map, out, (int) map->faceCount + 8, -1, &stop);
    check(World_LastStats()->stoppedByNodeCap == 0
          && World_LastStats()->stoppedByDepth == 0,
          "far-outside camera still terminates", NULL);
    printf("  info  camera far outside: %d faces\n", n);

    free(out);
    Map_Free(map);
    Resource_Shutdown();
    PAL_Shutdown();
}

int main(int argc, char **argv)
{
    const char *packPath = NULL;
    const char *mapName = "maps\\company.vbm";
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--map") == 0 && i + 1 < argc) {
            mapName = argv[++i];
        } else {
            packPath = argv[i];
        }
    }

    printf("world_selftest: synthetic BSP\n");
    test_order();
    test_filter();
    test_partition();
    test_cap();
    test_box_visible();
    test_termination();
    test_distance();

    if (packPath == NULL) {
        printf("world_selftest: no pack given — real-map tests skipped\n");
        printf("usage: %s <pack.vpk> [--map <name>] [--quiet]\n"
               "  e.g. %s ../../../../TC/MAPS.VPK\n", argv[0], argv[0]);
    } else {
        printf("world_selftest: real map\n");
        test_real_map(packPath, mapName);
    }

    printf("%s: %d failure(s)\n", argv[0], failures);
    return failures == 0 ? 0 : 1;
}
