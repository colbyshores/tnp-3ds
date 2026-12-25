/*
 * gpu_pack_selftest.c - texture packs (gpu_pack.c): found by name, smaller sizes, broken files; ETC1 (pal/common/etc1.h)
 * against the values of an independent decoder (tools/hd/pica_etc1.py).
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu/gpu_pack.h"
#include "../pal/common/etc1.h"
#include "pal.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static const uint8_t k_small[64] = {
    130, 183, 14, 238, 127, 26, 80, 57, 190, 240, 126, 194, 52, 127, 6, 110, 208, 143, 93, 199,
    81, 36, 71, 227, 64, 67, 0, 2, 107, 110, 84, 85, 148, 160, 101, 104, 93, 100, 196, 152,
    11, 184, 212, 84, 74, 135, 33, 169, 154, 1, 173, 33, 158, 181, 156, 246, 161, 94, 246, 241,
    90, 29, 131, 11 };
static const uint8_t k_wide[256] = {
    237, 191, 136, 70, 95, 3, 173, 237, 41, 171, 20, 194, 86, 231, 216, 80, 86, 121, 26, 56,
    67, 32, 196, 52, 149, 104, 114, 215, 44, 136, 107, 203, 143, 174, 22, 102, 2, 210, 28, 193,
    251, 71, 12, 121, 217, 57, 1, 62, 101, 103, 169, 4, 42, 68, 8, 43, 254, 101, 215, 35,
    203, 98, 47, 74, 88, 21, 27, 138, 76, 137, 17, 62, 206, 121, 82, 22, 187, 44, 177, 56,
    187, 231, 107, 205, 101, 9, 194, 168, 0, 221, 57, 109, 113, 227, 138, 166, 45, 157, 145, 52,
    28, 13, 195, 219, 254, 177, 127, 33, 217, 118, 49, 205, 190, 189, 71, 148, 87, 132, 15, 25,
    88, 134, 84, 61, 75, 6, 24, 31, 230, 106, 199, 150, 7, 181, 145, 72, 246, 142, 70, 44,
    151, 60, 33, 215, 231, 72, 196, 86, 140, 253, 178, 50, 24, 141, 65, 88, 43, 83, 113, 6,
    103, 90, 242, 233, 198, 42, 88, 246, 134, 34, 14, 223, 158, 33, 153, 32, 114, 70, 52, 51,
    251, 232, 30, 250, 27, 14, 191, 124, 234, 118, 190, 253, 124, 18, 43, 24, 209, 208, 35, 41,
    96, 17, 92, 43, 33, 15, 181, 240, 243, 13, 38, 170, 43, 164, 4, 237, 229, 76, 197, 244,
    70, 54, 178, 118, 231, 66, 98, 113, 55, 56, 26, 61, 38, 42, 190, 53, 12, 239, 102, 189,
    41, 120, 2, 131, 101, 7, 224, 129, 11, 52, 213, 29, 128, 243, 161, 112 };

static uint32_t crc(const uint8_t *p, size_t n)
{
    uint32_t c = 0xffffffffu;
    int      k;

    while (n-- > 0)
        for (c ^= *p++, k = 0; k < 8; k++)
            c = c >> 1 ^ (c & 1u ? 0xedb88320u : 0u);
    return ~c;
}

static void test_etc1(void)
{
    static uint8_t out[32 * 16 * 4];
    uint8_t        tone[256], block[64];
    int            i, c[2][3], was[2][3];

    etc1_decode(k_small, 8, 8, 1, NULL, out);
    CHECK(crc(out, 256) == 0x5c51ca10u);
    etc1_decode(k_small, 8, 8, 0, NULL, out);
    CHECK(crc(out, 256) == 0x7a87b8fau);
    etc1_decode(k_wide, 32, 16, 0, NULL, out);
    CHECK(crc(out, sizeof out) == 0x552a34au);
    for (i = 0; i < 256; i++)
        tone[i] = (uint8_t)i;
    memcpy(block, k_small, sizeof block);
    etc1_tone(block, 64, 0, tone);
    for (i = 0; i < 64; i += 8) {         /* as it was: the same colours */
        etc1_colors(k_small + i, was);
        etc1_colors(block + i, c);
        CHECK(memcmp(c, was, sizeof c) == 0);
    }
    memset(tone, 255, sizeof tone);
    memcpy(block, k_small, sizeof block);
    etc1_tone(block, 64, 1, tone);        /* all white, transparency and steps untouched */
    for (i = 0; i < 64; i += 16) {
        etc1_colors(block + i + 8, c);
        CHECK(c[0][0] == 255 && c[1][2] == 255 && memcmp(block + i, k_small + i, 8) == 0 && block[i + 12] == k_small[i + 12]);
    }
}

static void put(uint8_t *p, uint64_t v, int n) { for (; n-- > 0; v >>= 8) *p++ = (uint8_t)v; }

static uint64_t key(const char *s)
{
    uint64_t k = 0xcbf29ce484222325u;

    for (; *s != '\0'; s++)
        k = (k ^ (uint8_t)*s) * 0x100000001b3u;
    return k;
}

static void save(const char *path, const uint8_t *b, size_t n)
{
    FILE *f = fopen(path, "wb");

    CHECK(f != NULL && fwrite(b, 1, n, f) == n);
    if (f != NULL)
        fclose(f);
}

static void test_pack(const char *path)
{
    enum { FIRST = 272 + 80, A = (64 * 64 + 32 * 32 + 16 * 16 + 8 * 8) / 2, B = 16 * 8, ALL = FIRST + A + B };
    static const char *const names[2] = { "wall01", "pc01" };
    static uint8_t  file[ALL], got[A];
    const int       swap = key(names[0]) > key(names[1]);
    GpuPackItem     item;
    GpuPack        *p;
    int             i;

    memcpy(file, "TNPTEX01", 8);
    put(file + 8, 2, 4);
    put(file + 12, ALL, 4);
    for (i = 0; i < 256; i++)
        file[16 + i] = (uint8_t)(i / 2);
    for (i = 0; i < 2; i++) {
        uint8_t *e = file + 272 + 40 * (i ^ swap);

        put(e, key(names[i]), 8);
        put(e + 16, i == 0 ? 64 : 16, 2);
        put(e + 18, i == 0 ? 64 : 8, 2);
        put(e + 20, 32, 2);
        put(e + 22, 32, 2);
        e[24] = (uint8_t)i;
        e[25] = i == 0 ? 4 : 1;
        put(e + 28, i == 0 ? FIRST : FIRST + A, 4);
        put(e + 32, i == 0 ? A : B, 4);
    }
    for (i = FIRST; i < ALL; i++)
        file[i] = (uint8_t)(i * 7);
    save(path, file, ALL);
    p = GpuPack_Open(path);
    CHECK(p != NULL);
    if (p == NULL)
        return;
    CHECK(GpuPack_Tone(p)[3] == 1 && !GpuPack_Find(p, "wall02", &item) && !GpuPack_Find(p, "", &item));
    CHECK(GpuPack_Find(p, "PC01", &item) && item.alpha && item.w == 16 && item.h == 8 && item.levels == 1);
    GpuPack_Limit(&item, 8);
    CHECK(item.w == 16 && item.levels == 1);                       /* the last one stays */
    CHECK(GpuPack_Read(p, &item, got) && memcmp(got, file + FIRST + A, B) == 0);
    CHECK(GpuPack_Find(p, "Wall01", &item) && !item.alpha && item.w == 64 && item.originalW == 32 && item.levels == 4);
    GpuPack_Limit(&item, 32);
    CHECK(item.w == 32 && item.h == 32 && item.levels == 3 && item.at == FIRST + 2048 && item.bytes == A - 2048);
    CHECK(GpuPack_Read(p, &item, got) && memcmp(got, file + FIRST + 2048, A - 2048) == 0);
    GpuPack_Close(p);
    file[272 + 40 * swap + 25] = 1;       /* a large one without its smaller ones: no limit would help */
    put(file + 272 + 40 * swap + 32, 64 * 64 / 2, 4);
    save(path, file, ALL);
    p = GpuPack_Open(path);
    CHECK(p != NULL && !GpuPack_Find(p, "wall01", &item) && GpuPack_Find(p, "pc01", &item));
    GpuPack_Close(p);
    file[272 + 25] = 9;                   /* sizes that cannot be */
    file[272 + 40 + 25] = 0;
    save(path, file, ALL);
    p = GpuPack_Open(path);
    CHECK(p != NULL && !GpuPack_Find(p, "wall01", &item) && !GpuPack_Find(p, "pc01", &item));
    GpuPack_Close(p);
    file[16] = 9;                         /* a tone that goes down */
    save(path, file, ALL);
    CHECK(GpuPack_Open(path) == NULL);
    file[16] = 0;
    put(file + 272 + 40, 0, 8);           /* not in order */
    save(path, file, ALL);
    CHECK(GpuPack_Open(path) == NULL);
    save(path, file, ALL - 1);            /* cut short */
    CHECK(GpuPack_Open(path) == NULL);
    file[0] = 'X';
    save(path, file, ALL);
    CHECK(GpuPack_Open(path) == NULL);
    save(path, file, 100);
    CHECK(GpuPack_Open(path) == NULL && GpuPack_Open("no/such.pak") == NULL);
    GpuPack_Close(NULL);
    remove(path);
}

int main(int argc, char **argv)
{
    test_etc1();
    test_pack(argc > 1 ? argv[1] : "gpu_pack_selftest.pak");
    printf("gpu_pack_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
