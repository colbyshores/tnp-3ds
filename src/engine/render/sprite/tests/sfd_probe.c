/*
 * sfd_probe.c — load REAL `.SFD` sheets from a user-supplied VPK through the
 * engine's own Resource layer and the sprite loader, and report frame counts
 * and sizes. Nothing is bundled: the pack path is a required argument
 * (PROJECT-SPEC §0.3).
 *
 *   ./sfd_probe /path/TNP.VPK                       # named sample sheets
 *   ./sfd_probe /path/TNP.VPK --all                 # every .SFD in the pack
 *
 * --all enumerates the pack index through libasset (no engine enumeration
 * exists), loads every `.SFD` entry through Sprite_LoadSFD, and checks the
 * aggregate against the published census (formats/sfd.md §5: 650 files,
 * 6730 frames, frameCount 1..97, max dimension 625, 1955 frames with a
 * negative origin; the last frame ending at EOF is enforced by the loader,
 * so a parse success IS the tiling check).
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sprite.h"
#include "../../../resource/resource.h"
#include "../../../../asset/vpk.h"
#include "../../../../pal/pal.h"

static int ends_with_sfd(const char *name)
{
    size_t n = strlen(name);
    return n >= 4 && strcmp(name + n - 4, ".SFD") == 0;
}

/* Load one sheet, print its frame count and first frames. 0 ok, 1 failed. */
static int report_one(const char *name)
{
    Sprite *s = Sprite_LoadSFD(name);
    int n, j;

    if (!s) {
        printf("%-40s FAILED: %s\n", name, Sprite_LastError());
        return 1;
    }
    n = Sprite_FrameCount(s);
    printf("%-40s %4d frames  ", name, n);
    for (j = 0; j < n && j < 4; j++) {
        SpriteFrame f;
        if (Sprite_GetFrame(s, j, &f))
            printf("%dx%d@(%d,%d) ", f.width, f.height, f.originX, f.originY);
    }
    if (n > 4)
        printf("... (%d more)", n - 4);
    printf("\n");
    Sprite_Free(s);
    return 0;
}

static int load_named(int argc, char **argv)
{
    static const char *defaults[] = {
        "SPRITES\\CROC.SFD", "SPRITES\\BOT.SFD", "SPRITES\\MASTER.SFD",
        "SPRITES\\SPRITES1.SFD", "FONTS\\HLTHFNT.SFD", "FONTS\\WEPNFNT.SFD",
        "DEFAULT.SFD", "CONSOLE.SFD", "STATBAR\\SAMAPDOT.SFD",
        "STATBAR\\PIECES.SFD", "STATBAR\\MAPS\\ZOO.SFD", "SPRITES\\FLICKER.SFD"
    };
    const int defCount = (int)(sizeof(defaults) / sizeof(*defaults));
    int i, failed = 0;

    if (argc > 2) {
        for (i = 2; i < argc; i++)
            failed += report_one(argv[i]);
    } else {
        for (i = 0; i < defCount; i++)
            failed += report_one(defaults[i]);
    }
    return failed ? 1 : 0;
}

static int load_all(const char *vpkPath)
{
    void *image = NULL;
    size_t imageSize = 0;
    uint8_t *dir = NULL;
    size_t dirSize;
    vpk_header_t hdr;
    vpk_archive_t arch;
    uint32_t i;
    int files = 0, failed = 0;
    int frames = 0;
    int minCount = 1 << 30, maxCount = 0;
    int maxDim = 0, negOrigin = 0;
    long long totalPixels = 0;

    if (PAL_FS_LoadFile(vpkPath, &image, &imageSize) != PAL_OK || !image) {
        fprintf(stderr, "cannot read %s\n", vpkPath);
        return 2;
    }
    if (vpk_parse_header((const uint8_t *)image, imageSize, &hdr) != VPK_OK) {
        fprintf(stderr, "not a VPK: %s\n", vpkPath);
        PAL_FS_FreeFile(image);
        return 2;
    }
    dirSize = VPK_HEADER_SIZE + (size_t)hdr.packDirLen;
    dir = (uint8_t *)malloc(dirSize);
    if (!dir) {
        PAL_FS_FreeFile(image);
        return 2;
    }
    memcpy(dir, image, VPK_HEADER_SIZE);
    memcpy(dir + VPK_HEADER_SIZE,
           (const uint8_t *)image + hdr.packDirPos, hdr.packDirLen);
    PAL_FS_FreeFile(image);
    if (vpk_parse_index(dir, dirSize, &arch) != VPK_OK) {
        fprintf(stderr, "bad index in %s\n", vpkPath);
        free(dir);
        return 2;
    }

    for (i = 0; i < arch.count; i++) {
        vpk_entry_t e;
        Sprite *s;
        int n, j;
        vpk_index_record_parse(vpk_archive_record(&arch, i), &e);
        if (!ends_with_sfd(e.name))
            continue;
        s = Sprite_LoadSFD(e.name);
        if (!s) {
            printf("FAIL %-40s %s\n", e.name, Sprite_LastError());
            failed++;
            continue;
        }
        n = Sprite_FrameCount(s);
        files++;
        frames += n;
        if (n < minCount) minCount = n;
        if (n > maxCount) maxCount = n;
        for (j = 0; j < n; j++) {
            SpriteFrame f;
            Sprite_GetFrame(s, j, &f);
            if (f.width > maxDim) maxDim = f.width;
            if (f.height > maxDim) maxDim = f.height;
            if (f.originX < 0 || f.originY < 0) negOrigin++;
            totalPixels += f.pixelBytes;
        }
        if (files <= 12) {
            SpriteFrame f0;
            Sprite_GetFrame(s, 0, &f0);
            printf("ok   %-40s %3d frames, frame0 %dx%d@(%d,%d)\n",
                   e.name, n, f0.width, f0.height, f0.originX, f0.originY);
        }
        Sprite_Free(s);
    }
    free(dir);

    printf("\n--- census vs formats/sfd.md §5 ---\n");
    printf("files parsed      %6d  (census 650)  %s\n", files,
           files == 650 ? "OK" : "MISMATCH");
    printf("frames parsed     %6d  (census 6730) %s\n", frames,
           frames == 6730 ? "OK" : "MISMATCH");
    printf("frameCount range  %d..%d  (census 1..97) %s\n", minCount, maxCount,
           (minCount == 1 && maxCount == 97) ? "OK" : "MISMATCH");
    printf("max frame dim     %6d  (census 625)  %s\n", maxDim,
           maxDim == 625 ? "OK" : "MISMATCH");
    printf("neg-origin frames %6d  (census 1955) %s\n", negOrigin,
           negOrigin == 1955 ? "OK" : "MISMATCH");
    printf("total pixels      %lld  (census 26061215) %s\n", totalPixels,
           totalPixels == 26061215LL ? "OK" : "MISMATCH");
    printf("parse failures    %6d\n", failed);
    return (failed == 0 && files == 650 && frames == 6730) ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s /path/TNP.VPK [--all | NAME ...]\n",
                argv[0]);
        return 2;
    }
    if (PAL_Init() != PAL_OK) {
        fprintf(stderr, "PAL_Init failed\n");
        return 1;
    }
    if (Resource_Init(argv[1]) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init(%s) failed\n", argv[1]);
        return 1;
    }
    if (argc >= 3 && strcmp(argv[2], "--all") == 0)
        return load_all(argv[1]);
    return load_named(argc, argv);
}
