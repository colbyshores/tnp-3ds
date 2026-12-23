/*
 * resource_selftest.c — drive the engine's RES subsystem against a real,
 * user-supplied .VPK and dump what it loads, for byte comparison against the
 * independent oracle in tools/assets (vpktool).
 *
 *   resource_selftest <pack.vpk> <outdir> <NAME> [<NAME> ...]
 *
 * The pack path is an argument, never compiled in (PROJECT-SPEC §0.3 — the tree
 * ships no game content). The comparison script next to this file runs
 * `vpktool get` for the same names and `cmp`s the results, so a passing run
 * means the engine's mount + lookup + two-pass RLE decode agrees byte-for-byte
 * with the slice-1 tool that was itself validated by byte-exact repack of both
 * shipped archives (docs/PHASE3-TRACKER.md slice 1).
 *
 * This is a test harness, not engine code: it may use stdio for reporting and
 * for writing the extracted blobs. The subsystem under test
 * (src/engine/resource/resource.c) does not — see `make boundary` in
 * src/engine and src/asset/tests/check_engine_boundary.sh.
 *
 * Provenance: original.
 */
#include "resource.h"

#include "pal.h"

#include <stdio.h>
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

static void sanitize(const char *in, char *out, size_t cap)
{
    size_t i = 0;
    while (in[i] != '\0' && i + 1 < cap) {
        char c = in[i];
        if (c == '\\' || c == '/') c = '_';
        out[i] = c;
        i++;
    }
    out[i] = '\0';
}

static void dump_hex(const unsigned char *p, size_t n, char *out, size_t cap)
{
    static const char hex[] = "0123456789abcdef";
    size_t i = 0, o = 0;
    while (i < n && o + 2 < cap) {
        out[o++] = hex[p[i] >> 4];
        out[o++] = hex[p[i] & 15];
        i++;
    }
    out[o] = '\0';
}

static int write_file(const char *dir, const char *name, const void *data, size_t len)
{
    char path[1024];
    char safe[128];
    FILE *f;

    sanitize(name, safe, sizeof(safe));
    if (snprintf(path, sizeof(path), "%s/%s.bin", dir, safe) >= (int)sizeof(path))
        return -1;
    f = fopen(path, "wb");
    if (f == NULL) return -1;
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        return -1;
    }
    fclose(f);
    printf("  wrote %s (%lu bytes)\n", path, (unsigned long)len);
    return 0;
}

int main(int argc, char **argv)
{
    const char *vpath;
    const char *outdir;
    resource_result rr;
    int i;

    if (argc < 3) {
        fprintf(stderr,
                "usage: %s <pack.vpk> <outdir> <NAME> [<NAME> ...]\n", argv[0]);
        return 2;
    }
    vpath = argv[1];
    outdir = argv[2];

    /* The engine calls PAL_Init first; PAL_FS_* is plain POSIX today, but the
     * selftest follows the real boot order so a backend that needs init cannot
     * pass by accident. */
    (void)PAL_Init();

    printf("== mount %s\n", vpath);
    rr = Resource_Init(vpath);
    if (rr != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init failed: %s\n", Resource_StatusText(rr));
        return 1;
    }
    printf("  mounted %s: %u entries\n", Resource_MountPath(),
           Resource_EntryCount());
    check(Resource_EntryCount() > 0, "index is non-empty", NULL);
    check(Resource_WarnVersion() == 0, "versionMajor is 1", NULL);

    printf("== lookups\n");
    for (i = 3; i < argc; i++) {
        const char *name = argv[i];
        void *data = NULL;
        size_t len = 0;
        char info[160];
        char hex[3 * 8 + 1];

        check(Resource_Exists(name) == 1, "Resource_Exists", name);
        rr = Resource_LoadFile(name, &data, &len);
        if (rr != RESOURCE_OK) {
            snprintf(info, sizeof(info), "Resource_LoadFile -> %s",
                     Resource_StatusText(rr));
            check(0, info, name);
            continue;
        }
        if (len == 0 || data == NULL) {
            check(0, "empty payload", name);
            Resource_Free(data);
            continue;
        }
        dump_hex((const unsigned char *)data, len < 4 ? len : 4, hex, sizeof(hex));
        snprintf(info, sizeof(info), "size=%lu first4=%s",
                 (unsigned long)len, hex);
        check(1, "Resource_LoadFile", info);
        printf("  ok   %s %s\n", name, info);
        if (write_file(outdir, name, data, len) != 0) {
            snprintf(info, sizeof(info), "could not write dump for %s", name);
            check(0, "write", info);
        }
        Resource_Free(data);

        /* Names are stored uppercased; a lowercase query must resolve to the
         * same bytes (resource-layer.md §8.4). */
        {
            char lower[128];
            size_t j = 0;
            void *d2 = NULL;
            size_t l2 = 0;
            while (name[j] != '\0' && j + 1 < sizeof(lower)) {
                char c = name[j];
                lower[j] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
                j++;
            }
            lower[j] = '\0';
            if (Resource_LoadFile(lower, &d2, &l2) == RESOURCE_OK && l2 == len) {
                check(1, "case-insensitive lookup", lower);
            } else {
                snprintf(info, sizeof(info), "case-insensitive lookup %s", lower);
                check(0, "lookup failed", info);
            }
            Resource_Free(d2);
        }
    }

    printf("== negative paths\n");
    check(Resource_Exists("NO_SUCH_ENTRY.XYZ") == 0, "missing name is absent", NULL);
    {
        void *data = NULL;
        size_t len = 0;
        rr = Resource_LoadFile("NO_SUCH_ENTRY.XYZ", &data, &len);
        check(rr == RESOURCE_ERR_NOTFOUND && data == NULL && len == 0,
              "missing name reports NOTFOUND", Resource_StatusText(rr));
    }

    printf("== shutdown\n");
    Resource_Shutdown();
    Resource_Shutdown(); /* idempotent */
    check(Resource_EntryCount() == 0 && Resource_MountPath()[0] == '\0',
          "state is cleared", NULL);
    {
        void *data = NULL;
        size_t len = 0;
        rr = Resource_LoadFile("ANIMS.SEQ", &data, &len);
        check(rr == RESOURCE_ERR_NOTMOUNTED, "load after shutdown reports",
              Resource_StatusText(rr));
    }

    PAL_Shutdown();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
