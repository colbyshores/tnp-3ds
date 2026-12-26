/*
 * moflex_dump.c - every picture and all sound of a .moflex as the 3DS shows it, raw, for the comparison with ffmpeg (moflex_ffmpeg.py):
 *   moflex_dump FILE PICTURES SOUND
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>

#include "../common/moflex.h"

static size_t from_file(void *user, uint32_t at, void *dst, size_t n)
{ return fseek((FILE *)user, (long)at, SEEK_SET) == 0 ? fread(dst, 1, n, (FILE *)user) : 0; }

int main(int argc, char **argv)
{
    static int16_t pcm[777];
    static Moflex  m;
    FILE          *f = argc == 4 ? fopen(argv[1], "rb") : NULL, *v = argc == 4 ? fopen(argv[2], "wb") : NULL, *a = argc == 4 ? fopen(argv[3], "wb") : NULL;
    void          *mem;
    size_t         n, sounds = 0;
    long           size;
    int            pictures = 0;

    if (f == NULL || v == NULL || a == NULL || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || !Moflex_Open(&m, from_file, f, (uint32_t)size) ||
        (mem = malloc(Moflex_BufferSize(&m))) == NULL || !Moflex_SetBuffer(&m, mem))
        return 1;
    for (; Moflex_NextFrame(&m); pictures++) {
        n = (size_t)m.width * (size_t)m.height;
        if (fwrite(m.plane[0], 1, n, v) != n || fwrite(m.plane[1], 1, n / 4, v) != n / 4 || fwrite(m.plane[2], 1, n / 4, v) != n / 4)
            return 1;
        while (!m.soundEnd && sounds < (size_t)(pictures + 1) * (size_t)m.soundRate / 15u) {    /* by turns, as when it plays */
            n = Moflex_ReadSound(&m, pcm, sizeof pcm / 2, 4);
            sounds += n;
            if (fwrite(pcm, 2, n, a) != n)
                return 1;
        }
    }
    while (!m.soundEnd) {
        n = Moflex_ReadSound(&m, pcm, sizeof pcm / 2, 4);
        sounds += n;
        if (fwrite(pcm, 2, n, a) != n)
            return 1;
    }
    printf("%d %zu\n", pictures, sounds);
    free(mem);
    return fclose(v) != 0 || fclose(a) != 0;
}
