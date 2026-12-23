/*
 * avi_dump.c — writes what the movie reader makes of a file: `avi_dump FILE rgb` all
 * pictures as RGB24, `avi_dump FILE pcm` the sound. For avi_ffmpeg.py.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/avi.h"

static size_t rd(void *user, uint32_t off, void *dst, size_t n)
{
    return fseek((FILE *)user, (long)off, SEEK_SET) == 0 ? fread(dst, 1, n, (FILE *)user) : 0;
}

int main(int argc, char **argv)
{
    static AviMovie m;
    static uint8_t  buf[AVI_MAX_WIDTH * 3 + 4096];
    FILE           *f = argc > 2 ? fopen(argv[1], "rb") : NULL;
    size_t          n;
    void           *mem;
    int             x, y;

    if (f == NULL || fseek(f, 0, SEEK_END) != 0 || !Avi_Open(&m, rd, f, (uint32_t)ftell(f)))
        return 1;
    mem = malloc(Avi_BufferSize(&m));
    if (mem == NULL)
        return 1;
    Avi_SetBuffer(&m, mem);
    if (strcmp(argv[2], "pcm") == 0) {
        while ((n = Avi_ReadSound(&m, buf, 1471, 1 << 20)) > 0)
            fwrite(buf, 1, n, stdout);
    } else {
        while (Avi_NextFrame(&m, 1))
            for (y = 0; y < m.height; y++) {
                for (x = 0; x < m.width; x++)
                    memcpy(buf + 3 * x, m.palette + 3 * m.pixels[y * m.stride + x], 3);
                fwrite(buf, 3, (size_t)m.width, stdout);
            }
    }
    free(mem);
    fclose(f);
    return 0;
}
