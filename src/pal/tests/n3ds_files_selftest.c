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

int main(void)
{
    pal_file f;
    int      i;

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
