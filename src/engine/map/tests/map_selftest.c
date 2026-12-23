/*
 * map_selftest.c — drive the engine's MAP subsystem against every `.VBM` in a
 * user-supplied pack and validate what it builds.
 *
 *   map_selftest <pack.vpk> [--zone <MiB>] [--only <name>]... [--quiet]
 *
 * The pack path is an argument, never compiled in (PROJECT-SPEC §0.3 — the tree
 * ships no game content). The entry list is enumerated from the pack's own
 * index through the shared slice-1 codec (src/asset), so the harness covers
 * whatever the pack actually contains rather than a hardcoded list.
 *
 * For each map the harness loads it through Map_Load (which goes through
 * Resource_LoadFile, i.e. the real mount + lookup + RLE path) and then checks
 * the invariants the Phase 2 notes pin:
 *
 *   - the header mirror agrees with the section counts the parser published
 *   - every face reference (plane / texsys / vertex / texture) is in range and
 *     every face bbox is non-inverted, so the cell-grid insert could not have
 *     read out of bounds
 *   - the pinned record strides are the ones the engine indexes by
 *     (0x88 face, 0x18 plane, 0x1c texsys, 0x20 texture, 0x5c bsp, 0x1c actor,
 *     0xec polyobj, 0x30 dimmer, 0x14 cell record)
 *   - the face grid's three per-cell arrays agree with each other, and the two
 *     running envelope fields plus the +0x0c bisect key are non-increasing with
 *     the record index, which is exactly the monotonicity Grid_BisectByZ
 *     (0x463a40) assumes
 *   - the actor and polyobj grids tile the same rows*cols, their totals equal
 *     the sum of their per-cell counts, and every stored index is in range
 *   - every face lightmap that the loader would have built decodes to exactly
 *     samplesU*samplesV texels through the pinned RLE codec
 *   - Zone_CheckHeap is clean after each load, and the zone's free bytes return
 *     to their pre-load value after Map_Free — which is what catches a leaked or
 *     double-freed block, the failure mode this subsystem is most exposed to
 *
 * This is a test harness, not engine code: it uses stdio for reporting and reads
 * the pack index with stdio. The subsystem under test (src/engine/map/map.c)
 * does not — see `make boundary` in src/engine.
 *
 * Provenance: original.
 */
#include "map.h"
#include "resource.h"
#include "zone.h"
#include "vpk.h"
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int quiet;
static int debug;
static int dumpBsp;
static uint32_t debugMidz;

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

/* ------------------------------------------------------------------ */
/* Pack index enumeration (slice-1 codec, read-only)                   */
/* ------------------------------------------------------------------ */

static int read_whole_file(const char *path, uint8_t **out, size_t *outSize)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    size_t n;

    if (f == NULL) {
        return 0;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 0;
    }
    {
        long sz = ftell(f);

        if (sz <= 0) {
            fclose(f);
            return 0;
        }
        rewind(f);
        buf = (uint8_t *) malloc((size_t) sz);
        if (buf == NULL) {
            fclose(f);
            return 0;
        }
        n = fread(buf, 1, (size_t) sz, f);
        fclose(f);
        if (n != (size_t) sz) {
            free(buf);
            return 0;
        }
    }
    *out = buf;
    *outSize = n;
    return 1;
}

/* Assemble the 48-byte header + packDirLen-byte index into one image, the shape
 * vpk_parse_index wants (the two regions are not adjacent in the file). */
static int load_index(const char *path, uint8_t **imageOut, vpk_archive_t *arcOut)
{
    uint8_t *file = NULL;
    uint8_t *image = NULL;
    size_t fileSize = 0u;
    vpk_header_t hdr;
    size_t need;

    if (!read_whole_file(path, &file, &fileSize)) {
        fprintf(stderr, "cannot read '%s'\n", path);
        return 0;
    }
    if (vpk_parse_header(file, fileSize, &hdr) != VPK_OK) {
        fprintf(stderr, "'%s' is not a VPK: %s\n", path, vpk_status_text(vpk_parse_header(file, fileSize, &hdr)));
        free(file);
        return 0;
    }
    need = (size_t) VPK_HEADER_SIZE + (size_t) hdr.packDirLen;
    image = (uint8_t *) malloc(need);
    if (image == NULL) {
        free(file);
        return 0;
    }
    memcpy(image, file, VPK_HEADER_SIZE);
    if ((size_t) hdr.packDirPos + (size_t) hdr.packDirLen > fileSize) {
        fprintf(stderr, "'%s': index range is past the file\n", path);
        free(image);
        free(file);
        return 0;
    }
    memcpy(image + VPK_HEADER_SIZE, file + hdr.packDirPos, hdr.packDirLen);
    free(file);
    if (vpk_parse_index(image, need, arcOut) != VPK_OK) {
        fprintf(stderr, "'%s': bad index\n", path);
        free(image);
        return 0;
    }
    *imageOut = image;
    return 1;
}

static int name_ends_vbm(const char *name)
{
    size_t n = strlen(name);

    return n > 4u && strcmp(name + n - 4u, ".VBM") == 0;
}

/* ------------------------------------------------------------------ */
/* Per-map validation                                                  */
/* ------------------------------------------------------------------ */

static size_t zone_free_bytes(Zone *z)
{
    ZoneStats st;

    (void) Zone_Avail(z, &st);
    return st.freeBytes;
}

static void report_sizes(void)
{
    printf("pinned strides: face 0x%02x plane 0x%02x texsys 0x%02x tex 0x%02x "
           "bsp 0x%02x actor 0x%02x polyobj 0x%02x dimmer 0x%02x cell 0x%02x\n",
           (unsigned) sizeof (MapFace), (unsigned) sizeof (MapPlane),
           (unsigned) sizeof (MapTexSys), (unsigned) sizeof (MapTexture),
           (unsigned) sizeof (MapBspNode), (unsigned) sizeof (MapWorldActor),
           (unsigned) sizeof (MapPolyobj), (unsigned) sizeof (MapDimmer),
           (unsigned) sizeof (MapFaceCellRecord));
}

static void check_faces(Map *map, const MapHeader *hdr)
{
    uint32_t i;
    uint32_t badRef = 0;
    uint32_t badBox = 0;
    uint32_t badDim = 0;
    uint32_t lmBuilt = 0;
    uint32_t lmBad = 0;
    uint8_t *decode = NULL;
    size_t decodeCap = 0u;

    for (i = 0; i < map->faceCount; i++) {
        const MapFace *f = &map->faces[i];
        int c;

        if (f->plane == NULL || f->texSys == NULL || f->vertices == NULL
            || f->vertexColors == NULL || f->vertexCount == 0u
            || f->textureId >= map->textureCount) {
            badRef++;
            continue;
        }
        for (c = 0; c < 3; c++) {
            if (f->mins[c] > f->maxs[c]) {
                badBox++;
                break;
            }
        }
        {
            uint32_t v;

            for (v = 0; v < f->vertexCount; v++) {
                if (f->vertices[v] < map->vertices
                    || f->vertices[v] >= map->vertices + map->vertexCount) {
                    badRef++;
                    break;
                }
            }
        }
        if (f->dimCount != 0u && f->dims == NULL) {
            badDim++;
        }
        if ((f->flags & MAP_FF_NOLIGHTMAP) == 0u && f->lightmap != NULL) {
            size_t need = (size_t) f->lightWidth * (size_t) f->lightHeight;

            lmBuilt++;
            if (need > decodeCap) {
                free(decode);
                decode = (uint8_t *) malloc(need);
                decodeCap = (decode != NULL) ? need : 0u;
            }
            if (decode == NULL || Map_LightmapDecode(f, decode, need) != (int) need) {
                lmBad++;
            }
        }
    }
    free(decode);
    check(badRef == 0u, "face references in range", NULL);
    check(badBox == 0u, "face bounding boxes non-inverted", NULL);
    check(badDim == 0u, "dims array present whenever dimCount is not 0", NULL);
    check(lmBad == 0u, "lightmaps decode to samplesU*samplesV", NULL);
    if (!quiet) {
        printf("  info  faces: %u/%u, lightmapped %u, header faceCount %d\n",
               map->faceCount, (unsigned) hdr->faceCount, lmBuilt, (int) hdr->faceCount);
    }
}

static float midz_of(const MapFace *f)
{
    return (f->mins[2] + f->maxs[2]) * 0.5f;
}

static void check_grids(Map *map)
{
    const MapFaceGrid *g = &map->faceGrid;
    uint32_t cells = g->cols * g->rows;
    uint32_t cell;
    uint32_t sum = 0u;
    uint32_t mismatch = 0u;
    uint32_t nonMonoMin = 0u;
    uint32_t nonMonoMax = 0u;
    uint32_t nonMonoBis = 0u;
    uint32_t nonMonoMid = 0u;
    uint32_t bisectBad = 0u;
    uint32_t ceilingCells = 0u;

    for (cell = 0; cell < cells; cell++) {
        uint32_t n = 0u;
        const MapFaceCellRecord *recs = Map_CellFaces(g, cell, &n);

        sum += n;
        if (n == 0u) {
            if (recs != NULL) {
                mismatch++;
            }
            continue;
        }
        if (recs == NULL) {
            mismatch++;
            continue;
        }
        if (g->hasCeiling[cell] != 0u) {
            ceilingCells++;
        }
        {
            uint32_t i;

            for (i = 1u; i < n; i++) {
                if (recs[i].runMinZ > recs[i - 1u].runMinZ) {
                    nonMonoMin++;
                }
                if (recs[i].runMaxZ > recs[i - 1u].runMaxZ) {
                    nonMonoMax++;
                }
                if (recs[i].bisectZ > recs[i - 1u].bisectZ) {
                    nonMonoBis++;
                }
                if (midz_of(recs[i].face) < midz_of(recs[i - 1u].face) - MAP_Z_EPS) {
                    nonMonoMid++;
                    if (debug && debugMidz < 6u) {
                        debugMidz++;
                        printf("    midz cell %u [%u]=%.6f (%g..%g) < [%u]=%.6f (%g..%g)\n",
                               cell, i, (double) midz_of(recs[i].face),
                               (double) recs[i].face->mins[2], (double) recs[i].face->maxs[2],
                               i - 1u, (double) midz_of(recs[i - 1u].face),
                               (double) recs[i - 1u].face->mins[2],
                               (double) recs[i - 1u].face->maxs[2]);
                    }
                }
            }
        }
        {
            float z = recs[n / 2u].face->mins[2];
            int idx = Map_BisectByZ(g, cell, z);

            if (idx < -1 || (uint32_t) ((idx < 0) ? 0 : idx) >= n) {
                bisectBad++;
            }
        }
    }
    check(sum == g->totalRecords, "face grid counts sum to totalRecords", NULL);
    check(mismatch == 0u, "face grid arrays match their counts", NULL);
    check(nonMonoMin == 0u, "cell +0x08 running min is non-increasing", NULL);
    check(nonMonoMax == 0u, "cell +0x04 running max is non-increasing", NULL);
    check(nonMonoBis == 0u, "cell +0x0c bisect key is non-increasing", NULL);
    check(nonMonoMid == 0u, "cell records are mid-Z ascending as inserted", NULL);
    check(bisectBad == 0u, "Map_BisectByZ stays inside the cell", NULL);
    if (!quiet) {
        printf("  info  face grid: %u x %u cells, %u records, %u cells with a ceiling\n",
               g->cols, g->rows, g->totalRecords, ceilingCells);
    }
}

static void check_index_grid(const MapIndexGrid *grid, const char *label,
                             uint32_t recordCount)
{
    uint32_t cells = grid->cols * grid->rows;
    uint32_t cell;
    uint32_t sum = 0u;
    uint32_t bad = 0u;
    uint32_t filled = 0u;

    for (cell = 0; cell < cells; cell++) {
        uint32_t n = 0u;
        const uint32_t *idx = Map_CellActors(grid, cell, &n);
        uint32_t i;

        sum += n;
        if (n == 0u) {
            if (idx != NULL) {
                bad++;
            }
            continue;
        }
        if (idx == NULL) {
            bad++;
            continue;
        }
        filled++;
        for (i = 0; i < n; i++) {
            if (idx[i] >= recordCount) {
                bad++;
                break;
            }
        }
    }
    check(sum == grid->totalEntries, label, NULL);
    check(bad == 0u, "grid indices are in range", NULL);
    if (!quiet) {
        printf("  info  %s: %u x %u cells, %u entries in %u cells\n",
               label, grid->cols, grid->rows, grid->totalEntries, filled);
    }
}

static void check_polyobjs(Map *map)
{
    uint32_t i;
    uint32_t bad = 0u;

    for (i = 0; i < map->polyobjCount; i++) {
        const MapPolyobj *po = &map->polyobjs[i];

        if (po->startFace < 0 || po->faceCount < 0
            || (uint32_t) po->startFace + (uint32_t) po->faceCount > map->faceCount) {
            bad++;
        }
    }
    check(bad == 0u, "polyobj face ranges are valid", NULL);
}

static void check_dimmers(Map *map)
{
    uint32_t i;
    uint32_t bad = 0u;

    for (i = 0; i < map->dimmerCount; i++) {
        const MapDimmer *d = &map->dimmers[i];

        if (d->dimMapStart < 0 || d->dimMapCount < 0
            || (uint32_t) d->dimMapStart + (uint32_t) d->dimMapCount > map->dimMapCount) {
            bad++;
        }
    }
    check(bad == 0u, "dimmer ranges stay inside the dim-map face array", NULL);
}

static void check_world_bounds(Map *map)
{
    uint32_t i;
    uint32_t bad = 0u;
    int c;

    for (i = 0; i < map->faceCount; i++) {
        for (c = 0; c < 3; c++) {
            if (map->faces[i].mins[c] < map->worldMins[c]
                || map->faces[i].maxs[c] > map->worldMaxs[c]) {
                bad++;
                break;
            }
        }
    }
    check(bad == 0u, "world AABB contains every face", NULL);

    /*
     * PD-17: the grid datum here is the face-box union, because that is the
     * extent the face grid is queried through. The BSP root bbox is the other
     * candidate the engine could have used; it is reported, not asserted — the
     * on-disk BSP bbox fields are int16, so it only ever agrees after truncation,
     * and on two shipped maps its Z extent is materially larger than the faces
     * reach. See the PD-17 comment in map.c.
     */
    if (map->bspCount > 0u) {
        const MapBspNode *root = &map->bspNodes[0];
        int exact = 1;
        int loose = 1;

        for (c = 0; c < 3; c++) {
            if (root->mins[c] != (float) (int) map->worldMins[c]
                || root->maxs[c] != (float) (int) map->worldMaxs[c]) {
                exact = 0;
            }
            if (fabsf(root->mins[c] - (float) (int) map->worldMins[c]) > 1.0f
                || fabsf(root->maxs[c] - (float) (int) map->worldMaxs[c]) > 1.0f) {
                loose = 0;
            }
        }
        if (!quiet) {
            printf("  info  BSP root bbox vs face union (PD-17): %s\n",
                   exact ? "equal after int16 truncation"
                         : (loose ? "agrees within 1 unit" : "DIFFERS from the face union"));
        }
    }
}

/*
 * Map_TexturePath must build a well-formed "textures\<name>.TEX" name for every
 * record. Whether that name RESOLVES depends on which pack is mounted — the
 * engine mounts exactly one pack (Resource_Init), and a maps pack contains no
 * textures — so resolution is reported, not asserted. Pass --textures to also
 * require resolution (only meaningful when the mounted pack does hold textures).
 */
static int requireTextures;

static void check_texture_paths(Map *map, uint32_t sample)
{
    char path[128];
    uint32_t i;
    uint32_t badName = 0u;
    uint32_t resolved = 0u;
    uint32_t tested = 0u;

    for (i = 0; i < map->textureCount && i < sample; i++) {
        size_t n;

        if (Map_TexturePath(map, i, path, sizeof path) != MAP_OK) {
            badName++;
            continue;
        }
        n = strlen(path);
        if (n < 4u || strcmp(path + n - 4u, ".TEX") != 0
            || strncmp(path, "textures\\", 9u) != 0) {
            badName++;
        }
        tested++;
        if (Resource_Exists(path)) {
            resolved++;
        }
    }
    check(badName == 0u, "texture names are well-formed textures\\*.TEX", NULL);
    if (requireTextures) {
        check(resolved == tested, "texture names resolve through the resource layer", NULL);
    }
    if (!quiet) {
        printf("  info  textures: %u records, %u/%u sampled names resolve in '%s'\n",
               map->textureCount, resolved, tested, Resource_MountPath());
    }
}

/* ------------------------------------------------------------------ */
/* Negative tests: prove Map_Validate actually rejects faults          */
/* ------------------------------------------------------------------ */

/*
 * A small synthetic map that Map_Validate accepts, used to prove the validator
 * rejects each fault class. It is built with malloc (the harness may use libc;
 * the subsystem under test may not) and never touches the zone, so it cannot
 * perturb the 23-map run or the zone-balance checks.
 *
 * Geometry: one square face (4 verts) inside a 1x1 cell grid at the origin, one
 * plane, one texsys, one texture, and one BSP node whose children are both the
 * -1 leaf sentinel.
 */
static Map *synthetic_map(void)
{
    Map *m = (Map *) calloc(1, sizeof (Map));
    MapFace *f;
    MapFaceCellRecord *recs;
    uint32_t v;

    m->vertices = (MapVertex *) calloc(4, sizeof (MapVertex));
    m->vertices[0].x = 10.0f;  m->vertices[0].y = 10.0f;  m->vertices[0].z = 0.0f;
    m->vertices[1].x = 100.0f; m->vertices[1].y = 10.0f;  m->vertices[1].z = 0.0f;
    m->vertices[2].x = 100.0f; m->vertices[2].y = 100.0f; m->vertices[2].z = 0.0f;
    m->vertices[3].x = 10.0f;  m->vertices[3].y = 100.0f; m->vertices[3].z = 0.0f;
    m->vertexCount = 4;

    m->planes = (MapPlane *) calloc(1, sizeof (MapPlane));
    m->planes[0].normal[2] = 1.0f;
    m->planeCount = 1;

    m->texSystems = (MapTexSys *) calloc(1, sizeof (MapTexSys));
    m->texSystemCount = 1;
    m->textureCount = 1;

    m->faces = (MapFace *) calloc(1, sizeof (MapFace));
    f = &m->faces[0];
    f->vertexCount = 4;
    f->vertices = (MapVertex **) calloc(4, sizeof (MapVertex *));
    for (v = 0; v < 4u; v++) {
        f->vertices[v] = &m->vertices[v];
    }
    f->plane = &m->planes[0];
    f->texSys = &m->texSystems[0];
    f->textureId = 0;
    f->mins[0] = 10.0f;  f->mins[1] = 10.0f;  f->mins[2] = 0.0f;
    f->maxs[0] = 100.0f; f->maxs[1] = 100.0f; f->maxs[2] = 0.0f;
    m->faceCount = 1;

    m->worldMins[0] = 10.0f;  m->worldMins[1] = 10.0f;  m->worldMins[2] = 0.0f;
    m->worldMaxs[0] = 100.0f; m->worldMaxs[1] = 100.0f; m->worldMaxs[2] = 0.0f;

    m->faceGrid.cols = 1;
    m->faceGrid.rows = 1;
    m->faceGrid.originX = 0.0f;
    m->faceGrid.originY = 0.0f;
    m->faceGrid.cells = (MapFaceCellRecord **) calloc(1, sizeof (MapFaceCellRecord *));
    m->faceGrid.counts = (uint32_t *) calloc(1, sizeof (uint32_t));
    m->faceGrid.hasCeiling = (uint8_t *) calloc(1, 1u);
    recs = (MapFaceCellRecord *) calloc(1, sizeof (MapFaceCellRecord));
    recs[0].face = f;
    m->faceGrid.cells[0] = recs;
    m->faceGrid.counts[0] = 1;
    m->faceGrid.totalRecords = 1;

    m->bspNodes = (MapBspNode *) calloc(1, sizeof (MapBspNode));
    m->bspNodes[0].planeNum = 0;
    m->bspNodes[0].childFront = -1;
    m->bspNodes[0].childBack = -1;
    m->bspNodes[0].numFacesSubtree = 1;
    m->bspCount = 1;

    return m;
}

static void free_synthetic(Map *m)
{
    uint32_t c;

    if (m == NULL) {
        return;
    }
    free(m->vertices);
    free(m->planes);
    free(m->texSystems);
    if (m->faces != NULL) {
        free(m->faces[0].vertices);
    }
    free(m->faces);
    if (m->faceGrid.cells != NULL) {
        for (c = 0; c < m->faceGrid.cols * m->faceGrid.rows; c++) {
            free(m->faceGrid.cells[c]);
        }
    }
    free(m->faceGrid.cells);
    free(m->faceGrid.counts);
    free(m->faceGrid.hasCeiling);
    free(m->bspNodes);
    free(m);
}

/*
 * Inject one fault at a time into the synthetic map and assert Map_Validate
 * rejects it, then undo it. The three faults the review named (bad vertex index,
 * face missing from its cell, node child out of range) are the first three; the
 * rest cover the other index-range and world-box classes.
 */
static void run_negative_tests(void)
{
    char err[256];
    Map *m;
    MapVertex *saveVert;
    MapFaceCellRecord *saveRecs;
    uint32_t saveCount;
    int16_t saveChild;
    int16_t savePlane;
    uint16_t saveTex;
    float saveX;
    float saveMax;

    printf("negative tests (Map_Validate must reject each injected fault)\n");

    m = synthetic_map();
    check(Map_Validate(m, err, sizeof err) == MAP_OK,
          "synthetic map validates clean before injection", err);

    /* 1. bad vertex index: a face vertex pointer outside the vertex array */
    saveVert = m->faces[0].vertices[0];
    m->faces[0].vertices[0] = m->vertices + m->vertexCount + 8u;
    check(Map_Validate(m, err, sizeof err) != MAP_OK,
          "rejects an out-of-range face vertex index", err);
    m->faces[0].vertices[0] = saveVert;

    /* 2. face missing from its cell: empty the only cell its AABB overlaps */
    saveRecs = m->faceGrid.cells[0];
    saveCount = m->faceGrid.counts[0];
    m->faceGrid.cells[0] = NULL;
    m->faceGrid.counts[0] = 0u;
    check(Map_Validate(m, err, sizeof err) != MAP_OK,
          "rejects a face missing from a cell its AABB overlaps", err);
    m->faceGrid.cells[0] = saveRecs;
    m->faceGrid.counts[0] = saveCount;

    /* 3. BSP child out of range: neither the -1 leaf sentinel nor < bspCount */
    saveChild = m->bspNodes[0].childFront;
    m->bspNodes[0].childFront = (int16_t) m->bspCount;   /* == bspCount: out of range */
    check(Map_Validate(m, err, sizeof err) != MAP_OK,
          "rejects a BSP node child out of range", err);
    m->bspNodes[0].childFront = saveChild;

    /* 4. BSP planeNum out of range */
    savePlane = m->bspNodes[0].planeNum;
    m->bspNodes[0].planeNum = (int16_t) m->planeCount;   /* == planeCount: out of range */
    check(Map_Validate(m, err, sizeof err) != MAP_OK,
          "rejects a BSP node planeNum out of range", err);
    m->bspNodes[0].planeNum = savePlane;

    /* 5. moving a vertex off the published world box changes the face union,
     *    so it is caught by the world-box == union check (there is no separate
     *    per-vertex walk; that would be redundant). */
    saveX = m->vertices[0].x;
    m->vertices[0].x = 100000.0f;   /* far outside worldMaxs[0] */
    check(Map_Validate(m, err, sizeof err) != MAP_OK,
          "rejects a vertex that moves the face union off the world box (via the union check)", err);
    m->vertices[0].x = saveX;

    /* 6. face texture index out of range */
    saveTex = m->faces[0].textureId;
    m->faces[0].textureId = (uint16_t) m->textureCount;  /* == count: out of range */
    check(Map_Validate(m, err, sizeof err) != MAP_OK,
          "rejects a face texture index out of range", err);
    m->faces[0].textureId = saveTex;

    /* 7. world box is not the union of the face vertices */
    saveMax = m->worldMaxs[0];
    m->worldMaxs[0] = 5.0f;   /* below the face's max x (100) */
    check(Map_Validate(m, err, sizeof err) != MAP_OK,
          "rejects a world box that is not the union of the face vertices", err);
    m->worldMaxs[0] = saveMax;

    /* after every injection the map must validate clean again (no residual damage) */
    check(Map_Validate(m, err, sizeof err) == MAP_OK,
          "synthetic map validates clean again after every fault is undone", err);

    free_synthetic(m);
    printf("\n");
}

static void print_map_line(const char *name, Map *map)
{
    const MapHeader *h = Map_Header(map);

    printf("%-24s v%d.%d  faces %5u verts %5u planes %5u tex %4u texsys %4u "
           "bsp %5u actors %4u polys %3u dimmers %2u dimmaps %4u  grid %ux%u  %u KiB\n",
           name, (int) h->majorVersion, (int) h->minorVersion,
           map->faceCount, map->vertexCount, map->planeCount, map->textureCount,
           map->texSystemCount, map->bspCount, map->worldActorCount,
           map->polyobjCount, map->dimmerCount, map->dimMapCount,
           map->faceGrid.cols, map->faceGrid.rows,
           (unsigned) (Map_BytesAllocated(map) / 1024u));
}

/*
 * --dump-bsp: report the per-node agree/disagree face lists the loader now
 * populates (countA/countB = agree first/count, countC/countD = disagree
 * first/count). The engine's ParseVBMFile BSP loop keeps a high-water mark
 * DAT_006919a4 = max(first+count) over both lists (decomp 129159-129174). The
 * shipped data tiles the face array so the agree+disagree ranges are pairwise
 * disjoint and cover the contiguous prefix [0,H) exactly, where
 * H = sum(agree.num+disagree.num) = max(first+count) <= faceCount. Faces
 * [H,faceCount) are polyobj faces, referenced by no BSP node (verified: the
 * polyobj face ranges start exactly at H in all 23 maps).
 */
static void dump_bsp(const char *name, const Map *map)
{
    uint32_t i;
    int s;
    long k;
    uint32_t nodesAny = 0u;
    long sumAgree = 0, sumDisagree = 0;
    long high = 0;
    long covered = 0, overlap = 0, viol = 0;
    long minFirst = (long) map->faceCount;
    int *cover;

    cover = (int *) calloc((map->faceCount ? map->faceCount : 1u), sizeof(int));
    if (cover == NULL) {
        printf("  bsp-dump  %s: out of memory\n", name);
        return;
    }
    for (i = 0; i < map->bspCount; i++) {
        const MapBspNode *n = &map->bspNodes[i];
        long af = n->countA, an = n->countB, df = n->countC, dn = n->countD;
        long f, c;

        if (af || an || df || dn) {
            nodesAny++;
        }
        sumAgree += an;
        sumDisagree += dn;
        if (af + an > high) {
            high = af + an;
        }
        if (df + dn > high) {
            high = df + dn;
        }
        for (s = 0; s < 2; s++) {
            f = s ? df : af;
            c = s ? dn : an;
            if (c <= 0) {
                continue;
            }
            if (f < 0 || f + c > (long) map->faceCount) {
                viol++;
                continue;
            }
            if (f < minFirst) {
                minFirst = f;
            }
            for (k = f; k < f + c; k++) {
                cover[k]++;
                if (cover[k] > 1) {
                    overlap++;
                }
            }
        }
    }
    for (i = 0; i < map->faceCount; i++) {
        if (cover[i] >= 1) {
            covered++;
        }
    }
    printf("  bsp-dump  %s: nodes=%u any-list=%u sum(agree.num+disagree.num)=%ld "
           "max(first+num)=%ld covered=%ld prefix[0,%ld)-tiling=%s overlap=%ld "
           "viol=%ld faceCount=%u tail[%ld,%u)=polyobj\n",
           name, (unsigned) map->bspCount, (unsigned) nodesAny,
           sumAgree + sumDisagree, high, covered, high,
           (covered == high && minFirst == 0 && overlap == 0 && viol == 0) ? "YES" : "NO",
           overlap, viol, (unsigned) map->faceCount, high, (unsigned) map->faceCount);
    free(cover);
}

int main(int argc, char **argv)
{
    const char *packPath = NULL;
    size_t zoneMiB = 512u;
    size_t fileSize = 0u;
    uint8_t *indexImage = NULL;
    vpk_archive_t arc;
    Zone *zone;
    uint32_t i;
    uint32_t loaded = 0u;
    uint32_t vbmCount = 0u;
    int rc = 1;

    for (i = 1u; i < (uint32_t) argc; i++) {
        if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--zone") == 0 && i + 1u < (uint32_t) argc) {
            zoneMiB = (size_t) strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--debug") == 0) {
            debug = 1;
        } else if (strcmp(argv[i], "--dump-bsp") == 0) {
            dumpBsp = 1;
        } else if (strcmp(argv[i], "--textures") == 0) {
            requireTextures = 1;
        } else if (packPath == NULL) {
            packPath = argv[i];
        }
    }
    if (packPath == NULL) {
        fprintf(stderr,
                "usage: %s <pack.vpk> [--zone <MiB>] [--quiet] [--dump-bsp]\n"
                "  e.g. %s ../../../../TC/MAPS.VPK\n", argv[0], argv[0]);
        return 2;
    }

    if (PAL_Init() != PAL_OK) {
        fprintf(stderr, "PAL_Init failed\n");
        return 1;
    }
    if (!load_index(packPath, &indexImage, &arc)) {
        PAL_Shutdown();
        return 1;
    }
    if (Resource_Init(packPath) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init('%s') failed\n", packPath);
        free(indexImage);
        PAL_Shutdown();
        return 1;
    }

    zone = Zone_Create("map_selftest", zoneMiB * 1024u * 1024u);
    if (zone == NULL) {
        fprintf(stderr, "Zone_Create(%u MiB) failed\n", (unsigned) zoneMiB);
        Resource_Shutdown();
        free(indexImage);
        PAL_Shutdown();
        return 1;
    }
    Zone_SetCurrent(zone);

    for (i = 0; i < arc.count; i++) {
        vpk_entry_t e;

        vpk_index_record_parse(vpk_archive_record(&arc, i), &e);
        if (name_ends_vbm(e.name)) {
            vbmCount++;
        }
    }
    printf("pack: %s (%u entries, %u are .VBM)\n", packPath,
           (unsigned) arc.count, vbmCount);
    report_sizes();
    printf("validating %u .VBM entries\n\n", vbmCount);

    for (i = 0; i < arc.count; i++) {
        vpk_entry_t e;
        size_t freeBefore = zone_free_bytes(zone);
        size_t freeAfter;
        char heapMsg[128];
        Map *map;

        vpk_index_record_parse(vpk_archive_record(&arc, i), &e);
        if (!name_ends_vbm(e.name)) {
            continue;
        }
        debugMidz = 0u;
        printf("%s\n", e.name);
        map = Map_Load(e.name);
        if (map == NULL) {
            check(0, "Map_Load", Map_LastError());
            continue;
        }
        loaded++;
        print_map_line(e.name, map);

        check(Map_Header(map)->majorVersion == MAP_VERSION_MAJOR, "major version 10", NULL);
        check(map->faceCount == (uint32_t) Map_Header(map)->faceCount
              && map->vertexCount == (uint32_t) Map_Header(map)->vertexCount
              && map->planeCount == (uint32_t) Map_Header(map)->planeCount
              && map->textureCount == (uint32_t) Map_Header(map)->textureCount
              && map->texSystemCount == (uint32_t) Map_Header(map)->textureSystemCount
              && map->bspCount == (uint32_t) Map_Header(map)->bspCount
              && map->worldActorCount == (uint32_t) Map_Header(map)->actorCount
              && map->polyobjCount == (uint32_t) Map_Header(map)->polyCount
              && map->dimmerCount == (uint32_t) Map_Header(map)->dimmerCount
              && map->dimMapCount == (uint32_t) Map_Header(map)->dimMapCount,
              "section counts match the header", NULL);
        check(Map_Header(map)->collDataOffset == -1, "collDataOffset is the dead -1", NULL);
        check(Map_HeaderMismatch(map) == 0u && map->lowestLightmap > 0,
              "lightMapOffset is the first lightmap of the file", NULL);
        check(Map_Header(map)->minorVersion == MAP_VERSION_MINOR_WRITTEN,
              "minor version is the 5 BSPBIN writes", NULL);

        check_faces(map, Map_Header(map));
        check_world_bounds(map);
        check_grids(map);
        check_index_grid(&map->actorGrid, "actor grid", map->worldActorCount);
        check_index_grid(&map->polyobjGrid, "polyobj grid", map->polyobjCount);
        check_polyobjs(map);
        check_dimmers(map);
        check_texture_paths(map, 8u);

        /*
         * The falsifiable oracle: index ranges, cell-grid membership and the
         * world-box re-derivation, recomputed from the raw records rather than
         * echoed back. This is what the Phase 3 audit (§4) said the old checks
         * could not prove.
         */
        {
            char verr[256];
            map_result vr = Map_Validate(map, verr, sizeof verr);

            check(vr == MAP_OK,
                  "Map_Validate: index ranges + cell membership + world bounds",
                  (vr == MAP_OK) ? NULL : verr);
        }

        if (dumpBsp) {
            dump_bsp(e.name, map);
        }

        check(Zone_CheckHeap(zone, heapMsg, sizeof heapMsg) == 0,
              "zone heap is sound after load", heapMsg);

        Map_Free(map);
        freeAfter = zone_free_bytes(zone);
        check(freeAfter == freeBefore, "Map_Free returns every byte to the zone", NULL);
        check(Zone_CheckHeap(zone, heapMsg, sizeof heapMsg) == 0,
              "zone heap is sound after Map_Free", heapMsg);
        printf("\n");
    }

    run_negative_tests();

    printf("%u/%u .VBM entries loaded and validated\n", loaded, vbmCount);
    if (loaded != vbmCount || failures != 0) {
        printf("FAILURES: %d\n", failures);
        rc = 1;
    } else {
        printf("ALL OK\n");
        rc = 0;
    }

    Zone_Destroy(zone);
    Resource_Shutdown();
    free(indexImage);
    (void) fileSize;
    PAL_Shutdown();
    return rc;
}
