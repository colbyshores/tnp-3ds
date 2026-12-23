/*
 * colormap_orient.c — confirm the COLORMAP.LMP row orientation empirically.
 *
 *   colormap_orient <TNP.vpk>
 *
 * textures.md §3.1 pins row = (0xff - light) >> 2 with light 0xff -> row 0 and
 * light 0x00 -> row 63, and says "row 0 is a remap, not an identity row." This
 * prints the mean palette luminance of each row (row[p] indexes the shared
 * VAMPIRE.PAL) so the claim "row 0 is the bright end, row 63 the dark end" is
 * measured, not assumed. The bake direction depends on it.
 *
 * Provenance: original.
 */
#include "tex.h"
#include "resource.h"
#include "zone.h"
#include "pal.h"

#include <stdio.h>

int main(int argc, char **argv)
{
    Zone *zone;
    const uint8_t *pal;
    int rows[] = { 0, 8, 16, 24, 31, 32, 40, 48, 56, 63 };
    size_t i;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <TNP.vpk>\n", argv[0]);
        return 2;
    }
    if (PAL_Init() != PAL_OK) { fprintf(stderr, "PAL_Init failed\n"); return 1; }
    if (Resource_Init(argv[1]) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init failed\n"); PAL_Shutdown(); return 1;
    }
    zone = Zone_Create("orient", 32u * 1024u * 1024u);
    Zone_SetCurrent(zone);
    if (Tex_Init() != TEX_OK) {
        fprintf(stderr, "Tex_Init failed: %s\n", Tex_LastError());
        return 1;
    }
    pal = Tex_Palette();
    printf("row : mean palette luminance over all 256 source indices\n");
    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        const uint8_t *r = Tex_ColormapRow(rows[i]);
        double sum = 0.0;
        int p;

        if (r == NULL) { printf("  %2d : <null>\n", rows[i]); continue; }
        for (p = 0; p < 256; p++) {
            const uint8_t *c = pal + (size_t) r[p] * 3u;
            sum += 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
        }
        printf("  %2d : %7.2f\n", rows[i], sum / 256.0);
    }
    Tex_Shutdown();
    Zone_SetCurrent(NULL);
    Resource_Shutdown();
    PAL_Shutdown();
    return 0;
}
