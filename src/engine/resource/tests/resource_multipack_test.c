/*
 * resource_multipack_test.c — prove the RES subsystem's multi-pack mount.
 *
 *   resource_multipack_test [TNP.VPK [MAPS.VPK]]
 *
 * Two halves, and both are needed:
 *
 * 1. SYNTHETIC packs, written by this file into the temp directory named by
 *    $TMPDIR (or /tmp) with libasset's own writer entry points. They are the
 *    only way to get two archives that contain the SAME name, which is what a
 *    precedence test needs — the shipped TNP.VPK and MAPS.VPK are disjoint, so
 *    they can never show which pack wins. Both mount orders are checked, so the
 *    result cannot be an accident of the order the harness happens to use.
 *
 * 2. The REAL archives, when their paths are given as arguments (never compiled
 *    in, PROJECT-SPEC §0.3): a `.TEX` that exists only in TNP.VPK and a `.VBM`
 *    that exists only in MAPS.VPK must both resolve with both packs mounted —
 *    and each must NOT resolve when only the other pack is mounted, which is
 *    what makes the first half more than "the same pack answered twice".
 *
 * This is a test harness, not engine code: it may use stdio for reporting and
 * for writing the synthetic packs. The subsystem under test
 * (src/engine/resource/resource.c) does not — see `make boundary` in src/engine.
 *
 * Provenance: original.
 */
#include "resource.h"

#include "vpk.h"
#include "pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int ok, const char *what, const char *detail)
{
    if (ok) {
        printf("  ok   %s%s%s\n", what, detail ? " " : "", detail ? detail : "");
    } else {
        failures++;
        printf("  FAIL %s%s%s\n", what, detail ? " " : "", detail ? detail : "");
    }
}

/* --- synthetic packs --------------------------------------------------------
 * Layout written for each pack, matching what pack_mount() validates:
 *
 *   [0,48)              header, packDirPos = 48 + payload, packDirLen = 64*n
 *   [48, packDirPos)    stored (uncompressed) payloads
 *   [packDirPos, eof)   n * 64-byte index records
 *
 * packDirPos + packDirLen == filesize exactly, because the subsystem rejects a
 * pack whose index arithmetic does not match the file size.
 */
typedef struct {
    const char *name;
    const char *body;
} pack_entry_t;

static int write_pack(const char *path, const pack_entry_t *entries, int n)
{
    static const char title[] = "MULTIPACK TEST";
    uint8_t raw[VPK_HEADER_SIZE];
    uint8_t rec[VPK_INDEX_SIZE];
    vpk_header_t hdr;
    vpk_entry_t e;
    size_t payload = 0;
    FILE *f;
    int i;

    for (i = 0; i < n; i++) payload += strlen(entries[i].body);

    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.title, title, sizeof(title) - 1);
    hdr.oneahex = VPK_ONEAHEX;
    memcpy(hdr.marker, VPK_MARKER, 3);
    hdr.versionMajor = VPK_VERSION;
    hdr.compression = 0;
    hdr.packDirPos = (uint32_t)(VPK_HEADER_SIZE + payload);
    hdr.packDirLen = (uint32_t)(VPK_INDEX_SIZE * n);

    f = fopen(path, "wb");
    if (f == NULL) return -1;
    vpk_header_write(raw, &hdr);
    if (fwrite(raw, 1, sizeof(raw), f) != sizeof(raw)) { fclose(f); return -1; }

    for (i = 0; i < n; i++) {
        size_t len = strlen(entries[i].body);
        if (len > 0 && fwrite(entries[i].body, 1, len, f) != len) {
            fclose(f);
            return -1;
        }
    }

    {
        int32_t pos = (int32_t)VPK_HEADER_SIZE;
        for (i = 0; i < n; i++) {
            size_t len = strlen(entries[i].body);
            size_t j;
            memset(&e, 0, sizeof(e));
            /* Index names are stored normalised (uppercase), exactly as the
             * retail writer wrote them; lookups normalise the query. */
            for (j = 0; entries[i].name[j] != '\0' && j < VPK_MAXNAME; j++) {
                char c = entries[i].name[j];
                if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
                e.name[j] = c;
            }
            e.compresstype = 0;
            e.filepos = pos;
            e.filelen = (int32_t)len;
            vpk_index_record_write(rec, &e);
            if (fwrite(rec, 1, sizeof(rec), f) != sizeof(rec)) {
                fclose(f);
                return -1;
            }
            pos += (int32_t)len;
        }
    }

    if (fclose(f) != 0) return -1;
    return 0;
}

/* Load a name and compare the payload against an expected NUL-terminated body. */
static void check_body(const char *name, const char *expected)
{
    void *data = NULL;
    size_t len = 0;
    resource_result rr = Resource_LoadFile(name, &data, &len);
    char info[192];

    if (rr != RESOURCE_OK) {
        snprintf(info, sizeof(info), "%s -> %s", name, Resource_StatusText(rr));
        check(0, "load", info);
        return;
    }
    if (data == NULL || len != strlen(expected) ||
        memcmp(data, expected, len) != 0) {
        snprintf(info, sizeof(info), "%s returned wrong bytes", name);
        check(0, "content", info);
    } else {
        snprintf(info, sizeof(info), "%s == \"%s\"", name, expected);
        check(1, "first match wins", info);
    }
    Resource_Free(data);
}

/* Load a name and check it produces a non-empty blob whose first bytes match
 * `magic` (magiclen 0 to skip the byte check). */
static void load_magic(const char *name, const char *label,
                       const unsigned char *magic, size_t magiclen)
{
    void *data = NULL;
    size_t len = 0;
    resource_result rr = Resource_LoadFile(name, &data, &len);
    char info[192];

    if (rr != RESOURCE_OK || data == NULL) {
        snprintf(info, sizeof(info), "%s (%s) -> %s", name, label,
                 Resource_StatusText(rr));
        check(0, "load", info);
        Resource_Free(data);
        return;
    }
    if (len < magiclen || memcmp(data, magic, magiclen) != 0) {
        snprintf(info, sizeof(info), "%s (%s) %lu bytes, unexpected first bytes",
                 name, label, (unsigned long)len);
        check(0, "content", info);
    } else {
        snprintf(info, sizeof(info), "%s (%s) %lu bytes", name, label,
                 (unsigned long)len);
        check(1, "resolved from its own pack", info);
    }
    Resource_Free(data);
}

int main(int argc, char **argv)
{
    char dir[512];
    char pathA[544];
    char pathB[544];
    const pack_entry_t packA[] = {
        { "SHARED.TXT",     "from-A" },
        { "ONLY_A.TXT",     "only A" }
    };
    const pack_entry_t packB[] = {
        { "SHARED.TXT",     "from-B" },
        { "ONLY_B.TXT",     "only B" }
    };
    const char *tnp = (argc > 1) ? argv[1] : NULL;
    const char *maps = (argc > 2) ? argv[2] : NULL;

    snprintf(dir, sizeof(dir), "%s", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    snprintf(pathA, sizeof(pathA), "%s/tnp_multipack_a.vpk", dir);
    snprintf(pathB, sizeof(pathB), "%s/tnp_multipack_b.vpk", dir);

    (void)PAL_Init();

    if (write_pack(pathA, packA, (int)(sizeof(packA) / sizeof(packA[0]))) != 0 ||
        write_pack(pathB, packB, (int)(sizeof(packB) / sizeof(packB[0]))) != 0) {
        fprintf(stderr, "could not write the synthetic packs in %s\n", dir);
        return 1;
    }

    printf("== two synthetic packs, A mounted first (%s + %s)\n", pathA, pathB);
    check(Resource_Init(pathA) == RESOURCE_OK, "Resource_Init(pack A)", NULL);
    check(Resource_Mount(pathB) == RESOURCE_OK, "Resource_Mount(pack B)", NULL);
    check(Resource_MountCount() == 2, "Resource_MountCount", NULL);
    check(Resource_EntryCount() == 4, "Resource_EntryCount sums the mounts (2+2)", NULL);
    check(Resource_PackEntryCount(0) == 2 && Resource_PackEntryCount(1) == 2,
          "per-pack counts stay separate", NULL);
    check(strcmp(Resource_MountPath(), pathA) == 0 &&
          strcmp(Resource_MountPathAt(0), pathA) == 0 &&
          strcmp(Resource_MountPathAt(1), pathB) == 0,
          "mount paths are in mount order", NULL);
    check(Resource_MountPathAt(2)[0] == '\0' && Resource_PackEntryCount(2) == 0,
          "out-of-range introspection is empty, not a crash", NULL);
    check_body("SHARED.TXT", "from-A");
    check_body("ONLY_A.TXT", "only A");
    check_body("ONLY_B.TXT", "only B");
    check_body("shared.txt", "from-A"); /* normalisation across packs */
    check(Resource_Exists("NOPE.TXT") == 0, "absent in every pack", NULL);

    printf("== the same two packs, B mounted first (order decides)\n");
    check(Resource_Init(pathB) == RESOURCE_OK, "Resource_Init(pack B) re-mounts", NULL);
    check(Resource_Mount(pathA) == RESOURCE_OK, "Resource_Mount(pack A)", NULL);
    check(Resource_MountCount() == 1 + 1, "Init reset the table before mounting", NULL);
    check_body("SHARED.TXT", "from-B");
    check_body("ONLY_B.TXT", "only B");
    check_body("ONLY_A.TXT", "only A");

    printf("== mount failures do not disturb the mounts that work\n");
    check(Resource_Mount("/nonexistent/tnp-no-such-pack.vpk") == RESOURCE_ERR_IO,
          "a missing pack reports IO", NULL);
    check(Resource_MountCount() == 2, "the failed mount added nothing", NULL);
    check_body("SHARED.TXT", "from-B");
    check(Resource_Init("") == RESOURCE_ERR_FORMAT, "empty path is refused", NULL);
    check(Resource_MountCount() == 0, "failed Init leaves nothing mounted", NULL);
    {
        void *data = NULL;
        size_t len = 0;
        check(Resource_LoadFile("SHARED.TXT", &data, &len) == RESOURCE_ERR_NOTMOUNTED,
              "load with nothing mounted reports", Resource_StatusText(RESOURCE_ERR_NOTMOUNTED));
    }

    printf("== the pack table is bounded, and full is an error not a drop\n");
    {
        int i;
        int ok = 1;
        check(Resource_Init(pathA) == RESOURCE_OK, "Resource_Init(pack A)", NULL);
        for (i = 1; i < RES_MAX_PACKS; i++) {
            if (Resource_Mount((i & 1) ? pathB : pathA) != RESOURCE_OK) ok = 0;
        }
        check(ok && Resource_MountCount() == RES_MAX_PACKS,
              "RES_MAX_PACKS packs mount", NULL);
        check(Resource_Mount(pathB) == RESOURCE_ERR_FULL,
              "one more reports RESOURCE_ERR_FULL", Resource_StatusText(RESOURCE_ERR_FULL));
        check(Resource_MountCount() == RES_MAX_PACKS, "the table is unchanged", NULL);
        check_body("SHARED.TXT", "from-A");
    }

    printf("== shutdown releases every mount\n");
    Resource_Shutdown();
    Resource_Shutdown(); /* idempotent */
    check(Resource_MountCount() == 0 && Resource_EntryCount() == 0 &&
          Resource_MountPath()[0] == '\0', "state is cleared", NULL);

    if (tnp != NULL && maps != NULL) {
        const unsigned char vbm_magic[4] = { 'V', 'B', 'M', ' ' };
        /* TEXTURES\ACID01.TEX is 128x128: the 20-byte rmiptex_t header opens
         * with int16 width, int16 height. Checking it proves the blob arrived
         * DECOMPRESSED (the entry is compresstype=1), not as raw RLE bytes. */
        const unsigned char tex_magic[4] = { 0x80, 0x00, 0x80, 0x00 };
        uint32_t tnp_count, maps_count;

        printf("== the shipped archives: colour tables from one, maps from the other\n");
        printf("   %s + %s\n", tnp, maps);
        check(Resource_Init(tnp) == RESOURCE_OK, "Resource_Init(TNP.VPK)", NULL);
        tnp_count = Resource_EntryCount();
        check(Resource_Init(maps) == RESOURCE_OK, "Resource_Init(MAPS.VPK)", NULL);
        maps_count = Resource_EntryCount();
        /* The cross-pack checks below only mean something if each name is in
         * exactly one of the two packs. Prove that first. */
        check(Resource_Init(tnp) == RESOURCE_OK &&
              Resource_Exists("MAPS\\COMPANY.VBM") == 0,
              "MAPS\\COMPANY.VBM is NOT in TNP.VPK", NULL);
        check(Resource_Init(maps) == RESOURCE_OK &&
              Resource_Exists("TEXTURES\\ACID01.TEX") == 0,
              "TEXTURES\\ACID01.TEX is NOT in MAPS.VPK", NULL);

        check(Resource_Init(tnp) == RESOURCE_OK, "mount TNP.VPK", NULL);
        check(Resource_Mount(maps) == RESOURCE_OK, "mount MAPS.VPK", NULL);
        check(Resource_MountCount() == 2, "two packs mounted", NULL);
        check(Resource_EntryCount() == tnp_count + maps_count,
              "Resource_EntryCount is the sum of both indexes", NULL);
        load_magic("TEXTURES\\ACID01.TEX", "TNP.VPK only, RLE", tex_magic, 4);
        load_magic("MAPS\\COMPANY.VBM", "MAPS.VPK only, stored", vbm_magic, 4);
        check(Resource_Exists("VAMPIRE.PAL") == 1, "VAMPIRE.PAL resolves", NULL);
        check(Resource_Exists("COLORMAP.LMP") == 1, "COLORMAP.LMP resolves", NULL);
        check(Resource_Exists("TRANSTBL.LMP") == 1, "TRANSTBL.LMP resolves", NULL);

        printf("== the same two archives, mounted the other way round\n");
        check(Resource_Init(maps) == RESOURCE_OK, "mount MAPS.VPK first", NULL);
        check(Resource_Mount(tnp) == RESOURCE_OK, "mount TNP.VPK second", NULL);
        load_magic("MAPS\\COMPANY.VBM", "MAPS.VPK", vbm_magic, 4);
        load_magic("TEXTURES\\ACID01.TEX", "TNP.VPK", tex_magic, 4);
    } else {
        printf("\n== shipped archives skipped: pass the paths to run this half\n");
        printf("   %s /path/to/TC/TNP.VPK /path/to/TC/MAPS.VPK\n", argv[0]);
    }

    Resource_Shutdown();
    remove(pathA);
    remove(pathB);
    PAL_Shutdown();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
