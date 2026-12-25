/*
 * pal_fs.c — desktop file backend (POSIX).
 *
 * Raw byte access to user-supplied files, mirroring the DISK_* primitives
 * (resource-layer.md §1.1) and hexen2's Sys_File* (sys.h:10-17, GPL-derived).
 * The VPK container, codecs, name normalisation and DEFAULT.<ext> fallback are
 * engine asset-format logic (resource §4/§6), not platform, so they are absent
 * here. No game content is bundled (PROJECT-SPEC §0.3).
 *
 * Provenance: GPL-derived names and roles (hexen2, see src/pal/README.md); original code.
 */
#include "pal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/*
 * The original mixed raw file descriptors (_open, DISK_Open) with stdio FILE*
 * (DISK_AllocLoad). The PAL unifies on a POSIX fd in the handle; stdio is used
 * only for whole-file load and directory scan.
 */

pal_result PAL_FS_OpenMode(const char *path, pal_file *out, size_t *outSize, int mode)
{
    if (out) *out = PAL_FILE_NONE;
    if (outSize) *outSize = 0;
    if (!path)
        return PAL_NOTFOUND;
    int fd;
    if (mode == PAL_FS_WRITE) {
        /* Writable/create entry point: config and savegame writes (PHASE2-FINDINGS
         * §4 "Console config": userdef.cfg is raw fopen; savegames are fwrite'd).
         * O_TRUNC matches the original's rewrite-whole-file behaviour. */
        fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0)
            return PAL_NOTFOUND;
        if (out)
            *out = (pal_file)fd;
        return PAL_OK; /* a fresh file is empty: *outSize stays 0 */
    }
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return PAL_NOTFOUND;
    struct stat st;
    if (fstat(fd, &st) != 0) { /* "Error fstating %s" (resource §7) */
        close(fd);
        return PAL_ERROR;
    }
    if (outSize)
        *outSize = (size_t)st.st_size;
    if (out)
        *out = (pal_file)fd;
    return PAL_OK;
}

pal_result PAL_FS_Open(const char *path, pal_file *out, size_t *outSize)
{
    return PAL_FS_OpenMode(path, out, outSize, PAL_FS_READ);
}

pal_result PAL_FS_Flush(pal_file f)
{
    return f != PAL_FILE_NONE && fsync((int)f) == 0 ? PAL_OK : PAL_ERROR;
}

void PAL_FS_Close(pal_file f)
{
    if (f != PAL_FILE_NONE)
        close((int)f);
}

pal_result PAL_FS_Seek(pal_file f, long offset)
{
    if (f == PAL_FILE_NONE)
        return PAL_ERROR;
    if (lseek((int)f, offset, SEEK_SET) == (off_t)-1)
        return PAL_ERROR;
    return PAL_OK;
}

size_t PAL_FS_Read(pal_file f, void *dst, size_t count)
{
    size_t total = 0;
    if (f == PAL_FILE_NONE || !dst)
        return 0;
    while (total < count) {
        ssize_t n = read((int)f, (char *)dst + total, count - total);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;                        /* EOF */
        total += (size_t)n;
    }
    return total;
}

size_t PAL_FS_Write(pal_file f, const void *src, size_t count)
{
    if (f == PAL_FILE_NONE || !src)
        return 0;
    ssize_t n = write((int)f, src, count);
    return n < 0 ? 0 : (size_t)n;
}

pal_result PAL_FS_LoadFile(const char *path, void **out, size_t *outSize)
{
    if (out) *out = NULL;
    if (outSize) *outSize = 0;
    if (!path)
        return PAL_NOTFOUND;
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return PAL_NOTFOUND; /* DISK_AllocLoad fopen failure is silent -1 (resource §7) */
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size < 0) {
        fclose(fp);
        return PAL_ERROR;
    }
    void *buf = malloc((size_t)size + 1); /* +1 so callers may NUL-terminate */
    if (!buf) {
        fclose(fp);
        return PAL_ERROR;
    }
    size_t got = fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    if (got != (size_t)size) { /* short read -> PAL_TRUNCATED, freed (resource §7) */
        free(buf);
        return PAL_TRUNCATED;
    }
    ((uint8_t *)buf)[size] = 0;
    if (out) *out = buf;
    if (outSize) *outSize = (size_t)size;
    return PAL_OK;
}

void PAL_FS_FreeFile(void *p)
{
    free(p);
}

pal_result PAL_FS_MakeDir(const char *path)
{
    struct stat st;

    if (!path)
        return PAL_ERROR;
    return mkdir(path, 0755) == 0 || (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? PAL_OK : PAL_ERROR;
}

pal_result PAL_FS_Remove(const char *path)
{
    return path != NULL && unlink(path) == 0 ? PAL_OK : PAL_ERROR;
}

pal_result PAL_FS_Rename(const char *from, const char *to)
{
    int fd, ok;

    if (!from || !to)
        return PAL_ERROR;
    fd = open(from, O_RDONLY);
    if (fd < 0)
        return PAL_NOTFOUND;
    ok = fsync(fd) == 0;              /* the contents reach the disk before the name */
    close(fd);
    return ok && rename(from, to) == 0 ? PAL_OK : PAL_ERROR;
}

int PAL_FS_Exists(const char *path)
{
    struct stat st;
    return (path && stat(path, &st) == 0) ? 1 : 0;
}

/*
 * Directory scan. The original used _findfirst/_findnext for the loose-directory
 * mount scan (resource §4.1 step 3). We model a pattern as a directory plus an
 * optional trailing wildcard. pal_find is an int, so DIR* handles live in a
 * small slot table (handle = slot index + 1; PAL_FIND_NONE = 0).
 */
#define PAL_FIND_SLOTS 32
static DIR *pal_find_table[PAL_FIND_SLOTS];

static pal_find find_slot_acquire(DIR *d)
{
    for (int i = 0; i < PAL_FIND_SLOTS; i++) {
        if (pal_find_table[i] == NULL) {
            pal_find_table[i] = d;
            return (pal_find)(i + 1);
        }
    }
    return PAL_FIND_NONE;
}

static int find_copy_name(DIR *d, char *outName, size_t cap)
{
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        strncpy(outName, ent->d_name, cap - 1);
        outName[cap - 1] = 0;
        return 1;
    }
    return 0;
}

pal_find PAL_FS_FindFirst(const char *pattern, char *outName, size_t cap)
{
    if (!pattern || !outName || cap == 0)
        return PAL_FIND_NONE;
    char dir[1024];
    strncpy(dir, pattern, sizeof(dir) - 1);
    dir[sizeof(dir) - 1] = 0;
    /* strip a trailing wildcard to get the directory */
    char *slash = strrchr(dir, '/');
    if (slash)
        *slash = 0;
    else
        strcpy(dir, ".");
    DIR *d = opendir(dir);
    if (!d)
        return PAL_FIND_NONE;
    if (!find_copy_name(d, outName, cap)) {
        closedir(d);
        return PAL_FIND_NONE;
    }
    pal_find h = find_slot_acquire(d);
    if (h == PAL_FIND_NONE) {
        closedir(d);
        return PAL_FIND_NONE;
    }
    return h;
}

int PAL_FS_FindNext(pal_find h, char *outName, size_t cap)
{
    if (h <= 0 || h > PAL_FIND_SLOTS || !outName || cap == 0)
        return 0;
    DIR *d = pal_find_table[h - 1];
    if (!d)
        return 0;
    return find_copy_name(d, outName, cap);
}

void PAL_FS_FindClose(pal_find h)
{
    if (h <= 0 || h > PAL_FIND_SLOTS)
        return;
    if (pal_find_table[h - 1]) {
        closedir(pal_find_table[h - 1]);
        pal_find_table[h - 1] = NULL;
    }
}
