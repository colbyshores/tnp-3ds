/*
 * n3ds_files_selftest.c — the file functions of n3ds/pal_n3ds.c on the desktop: a write that
 * does not fit is reported, and an interrupted rename loses nothing. The Makefile cuts
 * them out of that file (n3ds_files.inc): they use nothing of the 3DS.
 *
 * Provenance: original.
 */
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pal.h"
#define N3DS_ROOT "./"
static int g_requests;
static void reading(void) { g_requests++; }
#include "n3ds_files.inc"

static int g_fails, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static int put(const char *name, const char *text)
{
    pal_file f;
    int      ok = PAL_FS_OpenMode(name, &f, NULL, PAL_FS_WRITE) == PAL_OK &&
                  PAL_FS_Write(f, text, strlen(text)) == strlen(text);
    ok = ok && PAL_FS_Flush(f) == PAL_OK;
    PAL_FS_Close(f);
    return ok;
}
static int holds(const char *name, const char *text)
{
    void  *b = NULL;
    size_t n = 0;
    int    ok = PAL_FS_LoadFile(name, &b, &n) == PAL_OK && n == strlen(text) && memcmp(b, text, n) == 0;
    PAL_FS_FreeFile(b);
    return ok;
}

/* Pieces of every size from every place are what the file holds, also at its end; few requests, and all but the
 * very large ones' ends from a block's beginning. */
static void test_pieces(void)
{
    enum { SIZE = 700001 };
    uint8_t *all = malloc(SIZE), *to = malloc(SIZE + 8);
    pal_file f;
    size_t   n = 0, i;
    int      k, wrong = 0;
    unsigned r = 1u;
    FILE    *out = fopen("n3f.big", "wb");

    for (i = 0; i < SIZE; i++)
        all[i] = (uint8_t)((r = r * 1103515245u + 12345u) >> 16);
    CHECK(out != NULL && fwrite(all, 1, SIZE, out) == SIZE && fclose(out) == 0);
    CHECK(PAL_FS_Open("n3f.big", &f, &n) == PAL_OK && n == SIZE);
    for (k = 0; k < 4000; k++) {
        size_t at, want, right;

        r = r * 1103515245u + 12345u;
        at = (r >> 4) % (SIZE + 100u);
        r = r * 1103515245u + 12345u;
        want = (r >> 8) % (k % 4 == 0 ? 600000u : k % 4 == 1 ? 140000u : 9000u);
        if (k % 7 == 0)
            at &= ~(size_t)511u;
        right = at >= SIZE ? 0u : want < SIZE - at ? want : SIZE - at;
        to[right] = 0xa5u;
        wrong += PAL_FS_Seek(f, (long)at) != PAL_OK || PAL_FS_Read(f, to, want) != right ||
                 (right > 0u && memcmp(to, all + at, right) != 0) || to[right] != 0xa5u;
    }
    CHECK(wrong == 0);
    g_requests = 0;                             /* small neighbours: one request; a large piece: three at most */
    CHECK(PAL_FS_Seek(f, 1000) == PAL_OK);
    for (k = 0; k < 6; k++)
        CHECK(PAL_FS_Read(f, to, 5000) == 5000 && memcmp(to, all + 1000 + k * 5000, 5000) == 0);
    CHECK(g_requests == 1);
    CHECK(PAL_FS_Seek(f, 100001) == PAL_OK);
    g_requests = 0;
    CHECK(PAL_FS_Read(f, to, 500000) == 500000 && memcmp(to, all + 100001, 500000) == 0 && g_requests <= 3);
    PAL_FS_Close(f);
    remove("n3f.big");
    free(all);
    free(to);
}

static void test_folder(void)
{
    struct stat st;

    rmdir("n3f.dir");
    CHECK(PAL_FS_MakeDir("n3f.dir") == PAL_OK && stat("n3f.dir", &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(PAL_FS_MakeDir("n3f.dir") == PAL_OK);         /* there already */
    CHECK(put("n3f.dir\\a.txt", "one") && holds("n3f.dir/a.txt", "one"));
    CHECK(PAL_FS_Rename("n3f.dir/a.txt", "n3f.b") == PAL_OK && holds("n3f.b", "one"));
    CHECK(PAL_FS_MakeDir("n3f.b") != PAL_OK);           /* a file is no folder */
    CHECK(PAL_FS_MakeDir("n3f.none/x") != PAL_OK && PAL_FS_MakeDir(NULL) != PAL_OK);
    remove("n3f.b");
    rmdir("n3f.dir");
}

int main(void)
{
    pal_file f;
    int      i;

    test_folder();
    test_pieces();

    CHECK(put("n3f.a", "good") && holds("n3f.a", "good"));
    CHECK(put("n3f.b", "newer") && PAL_FS_Rename("n3f.b", "n3f.a") == PAL_OK && holds("n3f.a", "newer"));
    CHECK(!PAL_FS_Exists("n3f.b") && !PAL_FS_Exists("n3f.a~"));
    CHECK(rename("n3f.a", "n3f.a~") == 0 && PAL_FS_Exists("n3f.a"));       /* power lost in between */
    CHECK(access("n3f.a", F_OK) == 0 && access("n3f.a~", F_OK) != 0 && holds("n3f.a", "newer"));
    CHECK(rename("n3f.a", "n3f.a~") == 0 && holds("n3f.a", "newer") && access("n3f.a", F_OK) == 0);
    CHECK(PAL_FS_Remove("n3f.a") == PAL_OK && !PAL_FS_Exists("n3f.a") && PAL_FS_Remove("n3f.a") != PAL_OK);
    CHECK(PAL_FS_Flush(PAL_FILE_NONE) != PAL_OK);
    if (access("/dev/full", W_OK) == 0) {       /* the buffer takes it, the card does not */
        CHECK(PAL_FS_OpenMode("/dev/full", &f, NULL, PAL_FS_WRITE) == PAL_OK);
        CHECK(PAL_FS_Write(f, "lost", 4) == 4 && PAL_FS_Flush(f) != PAL_OK);
        PAL_FS_Close(f);
    }
    for (i = 0; i < 40; i++)                    /* every handle came back */
        CHECK(put("n3f.a", "x") && holds("n3f.a", "x"));
    (void)remove("n3f.a");
    printf("n3ds_files_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
