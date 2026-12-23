/*
 * tex_selftest.c — drive the engine's TEX subsystem against every `.TEX` in a
 * user-supplied pack and validate what it loads, plus the shared colour tables.
 *
 *   tex_selftest <pack.vpk> [--zone <MiB>] [--quiet] [--only <name>]
 *
 * The pack path is an argument, never compiled in (PROJECT-SPEC §0.3 — the tree
 * ships no game content). The entry list is enumerated from the pack's own index
 * through the shared slice-1 codec (src/asset), so the harness covers whatever
 * the pack actually contains rather than a hardcoded list.
 *
 * For each `.TEX` the harness loads it through Tex_Load (which goes through
 * Resource_LoadFile, i.e. the real mount + lookup + RLE path) and then checks the
 * invariants formats/tex.md and textures.md pin:
 *
 *   - 4 mip levels are present, each with a non-NULL pointer
 *   - each mip's byte count equals (w>>i)*(h>>i) at its level — the tiling law
 *     that holds for all 1033 shipped retail `.TEX` (formats/tex.md §5)
 *   - the header mirror (width/height/mipOfs) round-trips and mipOfs[0] == 20
 *   - Tex_BytesAllocated equals 20 + the four mip sizes (no trailer)
 *   - "colors valid": the shared palette is loaded (256 entries / 768 bytes) and
 *     every mip texel is a valid palette index (0..255); index 0 is transparent
 *   - Zone_CheckHeap is clean after each load, and the zone's free bytes return
 *     to their pre-load value after Tex_Free — which catches a leaked or
 *     double-freed block, the failure mode this subsystem is most exposed to
 *
 * It also loads the colour tables through Tex_Init and asserts the addressable
 * sizes: palette 768, colormap 64*256 == 16384, transtbl 65536, and the colormap
 * row law (light 0xff -> row 0, light 0 -> row 63).
 *
 * This is a test harness, not engine code: it uses stdio for reporting and reads
 * the pack index with stdio. The subsystem under test (src/engine/tex/tex.c) does
 * not — see `make boundary` in src/engine.
 *
 * Provenance: original.
 */
#include "tex.h"
#include "liquid.h"
#include "resource.h"
#include "zone.h"
#include "vpk.h"
#include "pal.h"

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

/* ------------------------------------------------------------------ */
/* Pack index enumeration (slice-1 codec, read-only)                   */
/* ------------------------------------------------------------------ */

static int read_whole_file(const char *path, uint8_t **out, size_t *outSize)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    size_t n;
    long sz;

    if (f == NULL) {
        return 0;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 0;
    }
    sz = ftell(f);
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
        fprintf(stderr, "'%s' is not a VPK: %s\n", path,
                vpk_status_text(vpk_parse_header(file, fileSize, &hdr)));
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

static int name_ends_tex(const char *name)
{
    size_t n = strlen(name);

    return n > 4u && strcmp(name + n - 4u, ".TEX") == 0;
}

/* ------------------------------------------------------------------ */
/* Colour tables                                                       */
/* ------------------------------------------------------------------ */

static void check_color_tables(void)
{
    const uint8_t *pal = Tex_Palette();
    const uint8_t *cmap = Tex_Colormap();
    const uint8_t *trans = Tex_TransTBL();
    char msg[96];
    int row0ok;
    int row63ok;

    check(Tex_ColorTablesLoaded(), "colour tables are resident", NULL);
    snprintf(msg, sizeof msg, "%u bytes", (unsigned) Tex_PaletteSize());
    check(pal != NULL && Tex_PaletteSize() == TEX_PALETTE_BYTES,
          "palette is 256 entries (768 bytes)", msg);
    snprintf(msg, sizeof msg, "%u bytes", (unsigned) Tex_ColormapSize());
    check(cmap != NULL && Tex_ColormapSize() == TEX_COLORMAP_BYTES,
          "colormap is 64*256 == 16384 bytes", msg);
    snprintf(msg, sizeof msg, "%u bytes", (unsigned) Tex_TransTBLSize());
    check(trans != NULL && Tex_TransTBLSize() == TEX_TRANSTBL_SIZE,
          "transtbl is 256*256 == 65536 bytes", msg);

    /* Colormap row law (textures.md §3.1): light 0xff -> row 0, light 0 -> 63. */
    row0ok = (Tex_ColormapRowForLight(0xff) == Tex_Colormap());
    row63ok = (Tex_ColormapRowForLight(0) == Tex_Colormap() + 63 * TEX_COLORMAP_COLS);
    check(row0ok, "colormap row for light 0xff is row 0", NULL);
    check(row63ok, "colormap row for light 0x00 is row 63", NULL);
    check(Tex_ColormapRow(-1) == NULL && Tex_ColormapRow(64) == NULL,
          "colormap rows outside [0,63] are rejected", NULL);

    if (!quiet) {
        printf("  info  colormap size: %u bytes (64 rows x 256)\n",
               (unsigned) Tex_ColormapSize());
    }
}

/* ------------------------------------------------------------------ */
/* Per-texture validation                                              */
/* ------------------------------------------------------------------ */

static size_t zone_free_bytes(Zone *z)
{
    ZoneStats st;

    (void) Zone_Avail(z, &st);
    return st.freeBytes;
}

/* Scan every mip byte; every texel must be a valid palette index (0..255). */
static int scan_colors(const Tex *tex, unsigned *maxIndexOut, size_t *texelsOut)
{
    TexMip mips[TEX_MIP_LEVELS];
    unsigned maxIndex = 0;
    size_t texels = 0;
    int i;
    size_t j;

    if (Tex_GetMips(tex, mips) != TEX_OK) {
        return 0;
    }
    for (i = 0; i < (int) TEX_MIP_LEVELS; i++) {
        for (j = 0; j < mips[i].size; j++) {
            unsigned v = mips[i].pixels[j];
            if (v > maxIndex) {
                maxIndex = v;
            }
            if (v >= TEX_PALETTE_ENTRIES) {
                return 0; /* not a valid palette index */
            }
            texels++;
        }
    }
    *maxIndexOut = maxIndex;
    *texelsOut = texels;
    return 1;
}

static void check_texture(Tex *tex, const char *name)
{
    TexMip mips[TEX_MIP_LEVELS];
    const TexHeader *hdr = Tex_Header(tex);
    int w = Tex_Width(tex);
    int h = Tex_Height(tex);
    int i;
    int mipOk = 1;
    int sizeOk = 1;
    int colorsOk;
    int bytesOk;
    unsigned maxIndex = 0;
    size_t texels = 0;
    size_t expectedBytes = TEX_HEADER_SIZE;
    char msg[160];

    if (Tex_GetMips(tex, mips) != TEX_OK) {
        check(0, "Tex_GetMips", name);
        return;
    }
    for (i = 0; i < (int) TEX_MIP_LEVELS; i++) {
        size_t want = (size_t) (w >> i) * (size_t) (h >> i);
        if (mips[i].pixels == NULL) {
            mipOk = 0;
        }
        if (mips[i].size != want) {
            sizeOk = 0;
        }
        expectedBytes += want;
    }
    check(mipOk, "4 mip levels present", NULL);
    snprintf(msg, sizeof msg, "%dx%d -> [%u,%u,%u,%u]", w, h,
             (unsigned) mips[0].size, (unsigned) mips[1].size,
             (unsigned) mips[2].size, (unsigned) mips[3].size);
    check(sizeOk, "each mip byte count == (w>>i)*(h>>i)", msg);

    check(hdr != NULL && hdr->mipOfs[0] == (int32_t) TEX_HEADER_SIZE,
          "mipOfs[0] == 20", NULL);
    bytesOk = (Tex_BytesAllocated(tex) == expectedBytes);
    snprintf(msg, sizeof msg, "%u == 20 + mips", (unsigned) Tex_BytesAllocated(tex));
    check(bytesOk, "blob is header + 4 mips, no trailer", msg);

    colorsOk = scan_colors(tex, &maxIndex, &texels);
    snprintf(msg, sizeof msg, "max index %u over %u texels", maxIndex,
             (unsigned) texels);
    check(colorsOk, "every texel is a valid palette index", msg);

    if (!quiet) {
        printf("  info  %s: %dx%d, %u texels, max index %u\n",
               name, w, h, (unsigned) texels, maxIndex);
    }
}

/* TEXT\LIQUID.TXT of the pack: the names, the two kinds, and the warp against its definition. */
static void check_liquids(void)
{
    static uint8_t raw[128 * 128];
    LiquidImage    a, b;
    Map            map;
    MapFace        face[3];
    char           names[3 * MAP_TEXTURENAME_LEN] = { 0 };
    Tex           *t;
    TexMip         mip[TEX_MIP_LEVELS];
    const int      mud = Tex_LiquidFind("Mud00"), acid = Tex_LiquidFind("ACID02");
    const int      elec = Tex_LiquidFind("Elec01");
    int            x, y, sx, sy, wrong = 0;

    check(mud >= 0 && acid >= 0 && elec >= 0 && mud != elec, "LIQUID.TXT names are found", NULL);
    check(Tex_LiquidFind("Elec02") < 0 && Tex_LiquidFind("Mud0") < 0 && Tex_LiquidFind("") < 0,
          "and only those, a sequence by its first picture", NULL);

    /* mud00: amplitude 4, speed 15, no scroll; acid02: amplitude 2, speed 15, v scroll -100 */
    t = Tex_Load("textures\\mud00.TEX");
    check(t != NULL && Tex_GetMips(t, mip) == TEX_OK && Tex_Width(t) == 128 && Tex_Height(t) == 128,
          "mud00 loads", NULL);
    memcpy(raw, mip[0].pixels, sizeof raw);
    Tex_Free(t);
    check(Tex_LiquidImage(mud, 2.5f, &a) && !a.sequence && a.width == 128, "a warped liquid", NULL);
    for (y = 0; y < 128; y++)
        for (x = 0; x < 128; x++) {
            Tex_LiquidWarpTexel(4, 37, 0, 0, 128, 128, x, y, &sx, &sy);
            wrong += a.pixels[y * 128 + x] != raw[sy * 128 + sx];
        }
    check(wrong == 0, "is warped as 0x4860c0 does it", NULL);
    Tex_LiquidWarpTexel(4, 0, 0, 0, 128, 128, 16, 0, &sx, &sy);
    check(sx == 16 && sy == 4, "a quarter turn moves a texel by the amplitude", NULL);
    Tex_LiquidWarpTexel(4, 0, 0, 0, 128, 128, 48, 5, &sx, &sy);
    check(sy == 1, "and back three quarters on", NULL);

    t = Tex_Load("textures\\acid02.TEX");
    check(t != NULL && Tex_GetMips(t, mip) == TEX_OK, "acid02 loads", NULL);
    memcpy(raw, mip[0].pixels, sizeof raw);
    Tex_Free(t);
    check(Tex_LiquidImage(acid, 1.5f, &a), "a scrolling liquid", NULL);
    for (wrong = 0, y = 0; y < 128; y++)
        for (x = 0; x < 128; x++) {
            Tex_LiquidWarpTexel(2, 22, 0, -150, 128, 128, x, y, &sx, &sy);
            wrong += a.pixels[y * 128 + x] != raw[sy * 128 + sx];
        }
    check(wrong == 0, "scrolls", NULL);

    /* elec0%d: 8 pictures, 10 a second */
    t = Tex_Load("textures\\elec04.TEX");
    check(t != NULL && Tex_GetMips(t, mip) == TEX_OK && mip[0].size <= sizeof raw, "elec04 loads", NULL);
    memcpy(raw, mip[0].pixels, mip[0].size);
    check(Tex_LiquidImage(elec, 0.35f, &a) && a.sequence && a.width == Tex_Width(t) &&
              memcmp(a.pixels, raw, mip[0].size) == 0,
          "a sequence shows its fourth picture after 0.35 s", NULL);
    check(Tex_LiquidImage(elec, 1.15f, &b) && b.pixels == a.pixels, "and again 8 pictures later", NULL);
    Tex_Free(t);

    memset(&map, 0, sizeof map);
    memset(face, 0, sizeof face);
    strcpy(names, "Conc12");
    strcpy(names + MAP_TEXTURENAME_LEN, "Acid01");
    strcpy(names + 2 * MAP_TEXTURENAME_LEN, "Mud00");
    map.textureNames = names;
    map.textureCount = 3;
    map.faces = face;
    map.faceCount = 3;
    for (x = 0; x < 3; x++) { face[x].textureId = (uint16_t)x; face[x].flags = MAP_FF_TRANSLUCENT; }
    check(Tex_LiquidMarkFaces(&map) == 2 && face[0].flags == MAP_FF_TRANSLUCENT &&
              face[1].flags == (MAP_FF_TRANSLUCENT | MAP_FF_LIQUID | MAP_FF_NOLIGHTMAP | 0x02000000u) &&
              face[2].flags == (MAP_FF_TRANSLUCENT | MAP_FF_LIQUID | MAP_FF_NOLIGHTMAP),
          "faces are marked, with the damage class", NULL);
    Tex_LiquidFlush();
}

int main(int argc, char **argv)
{
    const char *packPath = NULL;
    const char *only = NULL;
    size_t zoneMiB = 512u;
    size_t fileSize = 0u;
    uint8_t *indexImage = NULL;
    vpk_archive_t arc;
    Zone *zone;
    uint32_t i;
    uint32_t loaded = 0u;
    uint32_t texCount = 0u;
    int rc = 1;
    tex_result tr;

    for (i = 1u; i < (uint32_t) argc; i++) {
        if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--zone") == 0 && i + 1u < (uint32_t) argc) {
            zoneMiB = (size_t) strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--only") == 0 && i + 1u < (uint32_t) argc) {
            only = argv[++i];
        } else if (packPath == NULL) {
            packPath = argv[i];
        }
    }
    if (packPath == NULL) {
        fprintf(stderr,
                "usage: %s <pack.vpk> [--zone <MiB>] [--quiet] [--only <name>]\n"
                "  e.g. %s ../../../../TC/TNP.VPK\n", argv[0], argv[0]);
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

    zone = Zone_Create("tex_selftest", zoneMiB * 1024u * 1024u);
    if (zone == NULL) {
        fprintf(stderr, "Zone_Create(%u MiB) failed\n", (unsigned) zoneMiB);
        Resource_Shutdown();
        free(indexImage);
        PAL_Shutdown();
        return 1;
    }
    Zone_SetCurrent(zone);

    /* Colour tables first: the per-texture color check needs the palette loaded. */
    tr = Tex_Init();
    if (tr != TEX_OK) {
        fprintf(stderr, "Tex_Init failed: %s (%s)\n", Tex_StatusText(tr), Tex_LastError());
        Zone_Destroy(zone);
        Resource_Shutdown();
        free(indexImage);
        PAL_Shutdown();
        return 1;
    }

    printf("pack: %s (%u entries)\n", packPath, (unsigned) arc.count);
    printf("colour tables:\n");
    check_color_tables();
    printf("\n");

    for (i = 0; i < arc.count; i++) {
        vpk_entry_t e;

        vpk_index_record_parse(vpk_archive_record(&arc, i), &e);
        if (name_ends_tex(e.name)) {
            texCount++;
        }
    }
    printf("validating %u .TEX entries\n\n", texCount);

    for (i = 0; i < arc.count; i++) {
        vpk_entry_t e;
        size_t freeBefore;
        size_t freeAfter;
        char heapMsg[128];
        Tex *tex;

        vpk_index_record_parse(vpk_archive_record(&arc, i), &e);
        if (!name_ends_tex(e.name)) {
            continue;
        }
        if (only != NULL && strcmp(e.name, only) != 0) {
            continue;
        }
        freeBefore = zone_free_bytes(zone);
        if (!quiet) {
            printf("%s\n", e.name);
        }
        tex = Tex_Load(e.name);
        if (tex == NULL) {
            check(0, "Tex_Load", Tex_LastError());
            continue;
        }
        loaded++;
        check_texture(tex, e.name);

        check(Zone_CheckHeap(zone, heapMsg, sizeof heapMsg) == 0,
              "zone heap is sound after load", heapMsg);

        Tex_Free(tex);
        freeAfter = zone_free_bytes(zone);
        check(freeAfter == freeBefore, "Tex_Free returns every byte to the zone", NULL);
        check(Zone_CheckHeap(zone, heapMsg, sizeof heapMsg) == 0,
              "zone heap is sound after Tex_Free", heapMsg);
        if (!quiet) {
            printf("\n");
        }
    }

    check_liquids();
    Tex_Shutdown();

    printf("%u/%u .TEX entries loaded and validated\n", loaded, texCount);
    printf("colormap: %u bytes (64*256)\n", (unsigned) TEX_COLORMAP_BYTES);
    if (loaded != texCount || failures != 0) {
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
