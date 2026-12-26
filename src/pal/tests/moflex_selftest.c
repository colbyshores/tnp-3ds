/*
 * moflex_selftest.c - the reader of the 3DS's own movies on damaged ones: whatever a file says, nothing is read or written outside, and it
 * ends. Built with -fsanitize=address,undefined by moflex_ffmpeg.py, which makes the good one.   moflex_selftest FILE
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/moflex.h"

static uint8_t *g_file;
static uint32_t g_size;
static int      g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

static size_t from_memory(void *user, uint32_t at, void *dst, size_t n)
{
    (void)user;
    if (at >= g_size)
        return 0;
    n = n < g_size - at ? n : g_size - at;
    memcpy(dst, g_file + at, n);
    return n;
}

/* Through the whole file; how many pictures, or -1 when it is refused. */
static int play(size_t *samples)
{
    static Moflex m;
    int16_t       pcm[512];
    void         *mem;
    int           n = 0, turns = 0;

    *samples = 0;
    if (!Moflex_Open(&m, from_memory, NULL, g_size))
        return -1;
    mem = malloc(Moflex_BufferSize(&m));
    if (!Moflex_SetBuffer(&m, mem))
        n = -1;
    while (n >= 0 && n < 400 && Moflex_NextFrame(&m)) {
        n++;
        *samples += Moflex_ReadSound(&m, n % 3 == 0 ? NULL : pcm, 512, 4);
    }
    while (n >= 0 && !m.soundEnd && turns++ < 20000)
        *samples += Moflex_ReadSound(&m, pcm, 512, 4);
    CHECK(turns < 20000);
    free(mem);
    return n;
}

int main(int argc, char **argv)
{
    FILE    *f = argc == 2 ? fopen(argv[1], "rb") : NULL;
    uint8_t *good;
    uint32_t whole, seed = 1998u;
    size_t   samples;
    int      pictures, i, k, all = 0;

    if (f == NULL || fseek(f, 0, SEEK_END) != 0)
        return 1;
    whole = (uint32_t)ftell(f);
    rewind(f);
    good = malloc(whole);
    if (fread(good, 1, whole, f) != whole)
        return 1;
    fclose(f);
    g_file = malloc(whole);
    memcpy(g_file, good, whole);
    g_size = whole;
    pictures = play(&samples);
    CHECK(pictures > 10 && samples > 4000);
    for (i = 0; i < 40; i++) {                          /* cut short */
        free(g_file);                                   /* a block of just that size, so that a byte too many is noticed */
        g_size = i < 20 ? (uint32_t)i * 3u : whole - (uint32_t)i * 331u % whole;
        g_file = malloc(g_size + (g_size == 0u));
        memcpy(g_file, good, g_size);
        CHECK(play(&samples) <= pictures);
    }
    free(g_file);
    g_file = malloc(whole);
    g_size = whole;
    for (i = 0; i < 1500; i++) {                        /* bytes changed: a few anywhere, or near the beginning */
        memcpy(g_file, good, whole);
        for (k = 0; k < 1 + i % 12; k++) {
            seed = seed * 1103515245u + 12345u;
            g_file[(seed >> 8) % (i % 3 == 0 ? 60u : whole)] = (uint8_t)(seed >> 3);
        }
        all += play(&samples) == pictures;              /* what else comes out is all the same, if only nothing breaks */
    }
    CHECK(all > 100);                                   /* a few bytes in the middle do not end a movie */
    printf("moflex_selftest: %d checks, %d failures\n", g_checks, g_failed);
    free(g_file);
    free(good);
    return g_failed != 0;
}
