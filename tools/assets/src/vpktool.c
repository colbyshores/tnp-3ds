/* vpktool.c — CLI for the VPK reader/writer and the format validators.
 *
 *   vpktool info        <pack.vpk>
 *   vpktool list        <pack.vpk> [-e EXT]...
 *   vpktool extract     <pack.vpk> <outdir> [-e EXT]... [-n NAME] [-r]
 *   vpktool get         <pack.vpk> <NAME> [-o OUT]
 *   vpktool validate    <pack.vpk> [-e EXT]... [-v]
 *   vpktool validate-dir <dir> [-e EXT]... [-v]
 *   vpktool repack      <in.vpk> <out.vpk> [--keep-title] [--no-compress]
 *   vpktool pack        <dir> <out.vpk> [--no-compress]
 *
 * No game asset path is compiled in: every asset path is an argument.
 *
 * Provenance: original.
 */
#include "formats.h"
#include "safepath.h"
#include "vpk.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define MKDIR(p) _mkdir(p)
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#define MKDIR(p) mkdir((p), 0777)
#endif

#include <sys/stat.h>

#define MAX_FILTERS 16

typedef struct {
    const char *ext[MAX_FILTERS];
    int count;
} ext_filter_t;

static int ext_allowed(const ext_filter_t *f, const char *name)
{
    const char *dot;
    int i;
    if (f->count == 0) return 1;
    dot = strrchr(name, '.');
    if (dot == NULL) return 0;
    dot++;
    for (i = 0; i < f->count; i++) {
        const char *a = f->ext[i], *b = dot;
        while (*a && *b) {
            char ca = (char)toupper((unsigned char)*a);
            char cb = (char)toupper((unsigned char)*b);
            if (ca != cb) break;
            a++;
            b++;
        }
        if (*a == '\0' && *b == '\0') return 1;
    }
    return 0;
}

static const char *bare_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot ? dot + 1 : "";
}

static int has_validator_for(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (dot == NULL) return 0;
    return format_has_validator(dot + 1);
}

static int path_exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

static int mkdir_p(const char *path)
{
    char buf[1024];
    size_t i, n = strlen(path);
    if (n == 0 || n >= sizeof(buf)) return -1;
    memcpy(buf, path, n + 1);
    for (i = 1; i < n; i++) {
        if (buf[i] == '/' || buf[i] == '\\') {
            char save = buf[i];
            buf[i] = '\0';
            if (!path_exists(buf) && MKDIR(buf) != 0 && errno != EEXIST) return -1;
            buf[i] = save;
        }
    }
    if (!path_exists(buf) && MKDIR(buf) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int read_whole_file(const char *path, uint8_t **out, size_t *out_len,
                           char *err, size_t errlen)
{
    FILE *f = fopen(path, "rb");
    long end;
    uint8_t *buf;
    size_t got;

    *out = NULL;
    *out_len = 0;
    if (f == NULL) {
        snprintf(err, errlen, "cannot open '%s'", path);
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0 || (end = ftell(f)) < 0) {
        snprintf(err, errlen, "cannot size '%s'", path);
        fclose(f);
        return -1;
    }
    rewind(f);
    buf = (uint8_t *)malloc((size_t)end + 1);
    if (buf == NULL) {
        snprintf(err, errlen, "out of memory for '%s' (%ld bytes)", path, end);
        fclose(f);
        return -1;
    }
    got = fread(buf, 1, (size_t)end, f);
    fclose(f);
    if (got != (size_t)end) {
        snprintf(err, errlen, "short read on '%s'", path);
        free(buf);
        return -1;
    }
    *out = buf;
    *out_len = (size_t)end;
    return 0;
}

static void upper_copy(const char *in, char *out, size_t outsz)
{
    size_t i;
    for (i = 0; in[i] && i + 1 < outsz; i++)
        out[i] = (char)toupper((unsigned char)in[i]);
    out[i] = '\0';
}

/* --- info ----------------------------------------------------------------- */

static void print_census(const vpk_t *v)
{
    /* Extension census: count, stored bytes, compressed entries. */
    struct row { char ext[16]; long count; long bytes; long compressed; };
    struct row rows[64];
    int nrows = 0, i, j;
    long totalBytes = 0, totalComp = 0;

    memset(rows, 0, sizeof(rows));
    for (i = 0; i < (int)v->count; i++) {
        const char *e = bare_ext(v->entries[i].name);
        char key[16];
        struct row *hit = NULL;
        snprintf(key, sizeof(key), "%s", *e ? e : "(none)");
        for (j = 0; j < nrows; j++) {
            if (strcmp(rows[j].ext, key) == 0) { hit = &rows[j]; break; }
        }
        if (hit == NULL && nrows < 64) {
            hit = &rows[nrows++];
            snprintf(hit->ext, sizeof(hit->ext), "%s", key);
        }
        if (hit == NULL) continue;
        hit->count++;
        hit->bytes += v->entries[i].filelen;
        hit->compressed += (v->entries[i].compresstype != 0);
        totalBytes += v->entries[i].filelen;
        totalComp += (v->entries[i].compresstype != 0);
    }
    printf("%-8s %8s %14s %11s\n", "EXT", "count", "stored bytes", "compressed");
    for (j = 0; j < nrows; j++)
        printf("%-8s %8ld %14ld %11ld\n", rows[j].ext, rows[j].count,
               rows[j].bytes, rows[j].compressed);
    printf("%-8s %8d %14ld %11ld\n", "TOTAL", (int)v->count, totalBytes, totalComp);
}

static int cmd_info(const vpk_t *v)
{
    char title[VPK_TITLE_SIZE + 1];
    size_t tl;

    memcpy(title, v->raw_title, VPK_TITLE_SIZE);
    title[VPK_TITLE_SIZE] = '\0';
    tl = strlen(title);

    printf("file            %s\n", v->path);
    printf("filesize        %ld\n", v->filesize);
    printf("title           \"%s\" (%zu visible of %d bytes; tail is uninitialised "
           "in the originals)\n", title, tl, VPK_TITLE_SIZE);
    printf("oneahex         0x%02X%s\n", v->hdr.oneahex,
           v->warn_oneahex ? "  [WARNING: expected 0x1A]" : "");
    printf("marker          %c%c%c\n", v->hdr.marker[0], v->hdr.marker[1],
           v->hdr.marker[2]);
    printf("versionMajor    %u%s\n", v->hdr.versionMajor,
           v->warn_version ? "  [WARNING: expected 1]" : "");
    printf("compression     %u (%s)\n", v->hdr.compression,
           v->hdr.compression ? "SFD/TEX compression enabled" : "disabled");
    printf("packDirPos      %u\n", v->hdr.packDirPos);
    printf("packDirLen      %u\n", v->hdr.packDirLen);
    printf("entries         %u\n", v->count);
    printf("sum(filelen)    %u  (packDirPos - sum = %u, expected %d)\n",
           v->sum_filelen, v->hdr.packDirPos - v->sum_filelen, VPK_HEADER_SIZE);
    if (v->warn_padding)
        printf("                  [WARNING: blobs are not packed back-to-back "
               "with zero padding]\n");
    printf("\n");
    print_census(v);
    return 0;
}

/* --- list ----------------------------------------------------------------- */

static int cmd_list(const vpk_t *v, const ext_filter_t *flt)
{
    uint32_t i;
    long shown = 0;
    for (i = 0; i < v->count; i++) {
        const vpk_entry_t *e = &v->entries[i];
        long ulen;
        if (!ext_allowed(flt, e->name)) continue;
        ulen = vpk_blob_size(v, i);
        printf("%-40s c=%u pos=%-10d len=%-9d ulen=%-9ld\n", e->name,
               e->compresstype, e->filepos, e->filelen, ulen);
        shown++;
    }
    fprintf(stderr, "%s: %ld of %u entries listed\n", v->path, shown, v->count);
    return 0;
}

/* --- extract / get -------------------------------------------------------- */

static int write_out(const char *dest, const uint8_t *data, size_t len)
{
    FILE *f = fopen(dest, "wb");
    if (f == NULL) {
        fprintf(stderr, "cannot write '%s': %s\n", dest, strerror(errno));
        return -1;
    }
    if (len && fwrite(data, 1, len, f) != len) {
        fprintf(stderr, "short write on '%s'\n", dest);
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

typedef struct { const char *name; uint32_t index; } picked_t;

static int by_entry(const void *a, const void *b)
{
    const picked_t *p = a, *q = b;
    int c = entry_name_cmp(p->name, q->name);
    return c != 0 ? c : p->index < q->index ? -1 : 1;
}

/* Entry names are data from the pack: a bad one is refused and the rest are
 * still extracted. Of names that would be one file the first counts, as it does
 * when the game looks a name up. */
static int cmd_extract(vpk_t *v, const char *outdir, const ext_filter_t *flt,
                       const char *only_name, int raw)
{
    picked_t *pick = (picked_t *)malloc(((size_t)v->count + 1) * sizeof(*pick));
    uint8_t *skip = (uint8_t *)calloc((size_t)v->count + 1, 1);
    uint32_t i, n = 0, hit = 0;
    long done = 0, failed = 0;

    if (pick == NULL || skip == NULL) {
        fprintf(stderr, "out of memory\n");
        free(pick);
        free(skip);
        return 1;
    }
    if (only_name != NULL && vpk_find(v, only_name, &hit) != 0) hit = v->count;
    for (i = 0; i < v->count; i++) {
        const char *name = v->entries[i].name, *why;
        skip[i] = 1;
        if (only_name != NULL ? i != hit : !ext_allowed(flt, name)) continue;
        if (entry_name_check(name, &why) != 0) {
            fprintf(stderr, "REFUSED entry %u: its name has %s\n", i, why);
            failed++;
            continue;
        }
        skip[i] = 0;
        pick[n].name = name;
        pick[n++].index = i;
    }
    qsort(pick, n, sizeof(*pick), by_entry);
    for (i = 1; i < n; i++) {
        if (entry_name_cmp(pick[i].name, pick[i - 1].name) != 0) continue;
        fprintf(stderr, "REFUSED entry %u: a second '%s'\n", pick[i].index, pick[i].name);
        skip[pick[i].index] = 1;
        failed++;
    }
    if (mkdir_p(outdir) != 0) {
        fprintf(stderr, "cannot create directory '%s'\n", outdir);
        free(pick);
        free(skip);
        return 1;
    }
    for (i = 0; i < v->count; i++) {
        const vpk_entry_t *e = &v->entries[i];
        uint8_t *data = NULL;
        size_t len = 0;
        vpk_err err;

        if (skip[i]) continue;
        if (vpk_read_blob(v, i, raw ? 0 : 1, &data, &len, err) != 0 ||
            write_below(outdir, e->name, data, len, err, sizeof(err)) != 0) {
            fprintf(stderr, "FAIL %s: %s\n", e->name, err);
            failed++;
        } else {
            done++;
        }
        free(data);
    }
    free(pick);
    free(skip);
    printf("extracted %ld entries (%s) to %s, %ld failed\n", done,
           raw ? "raw stored bytes" : "decompressed", outdir, failed);
    return failed ? 1 : 0;
}

static int cmd_get(vpk_t *v, const char *name, const char *out)
{
    uint32_t idx;
    uint8_t *data = NULL;
    size_t len = 0;
    vpk_err err;

    if (vpk_find(v, name, &idx) != 0) {
        fprintf(stderr, "'%s' is not in %s\n", name, v->path);
        return 1;
    }
    if (vpk_read_blob(v, idx, 1, &data, &len, err) != 0) {
        fprintf(stderr, "%s\n", err);
        return 1;
    }
    if (out == NULL) {
        fwrite(data, 1, len, stdout);
    } else if (write_out(out, data, len) != 0) {
        free(data);
        return 1;
    }
    fprintf(stderr, "%s: %lu bytes (compresstype=%u)\n", v->entries[idx].name,
            (unsigned long)len, v->entries[idx].compresstype);
    free(data);
    return 0;
}

/* --- validate ------------------------------------------------------------- */

typedef struct {
    long total;
    long pass;
    long fail;
    long skipped_compressed;
} tally_t;

typedef struct {
    char ext[16];
    tally_t t;
} tally_row_t;

#define MAX_TALLY 32

static tally_row_t tally[MAX_TALLY];
static int ntally;

static tally_t *tally_for(const char *ext)
{
    int i;
    char up[16];
    upper_copy(ext, up, sizeof(up));
    for (i = 0; i < ntally; i++)
        if (strcmp(tally[i].ext, up) == 0) return &tally[i].t;
    if (ntally == MAX_TALLY) return &tally[0].t;
    snprintf(tally[ntally].ext, sizeof(tally[ntally].ext), "%s", up);
    memset(&tally[ntally].t, 0, sizeof(tally_t));
    return &tally[ntally++].t;
}

static void report(const char *name, const fmt_result_t *fr, int verbose)
{
    if (verbose || fr->ok == 0)
        printf("%-6s %-40s %s %s\n", "", name, fr->ok ? "PASS" : "FAIL",
               fr->msg);
}

static int validate_buffer(const char *name, const uint8_t *data, size_t len,
                           int verbose)
{
    fmt_result_t fr;
    const char *ext = bare_ext(name);
    tally_t *t = tally_for(*ext ? ext : "(none)");
    int rc;

    t->total++;
    rc = format_validate_ext(ext, data, len, &fr);
    if (rc == -2) {
        t->total--;
        return 0;
    }
    if (rc == 0) {
        t->pass++;
        report(name, &fr, verbose);
        return 0;
    }
    t->fail++;
    report(name, &fr, verbose);
    return 1;
}

static void print_tally(const char *subject)
{
    int i;
    long tp = 0, tf = 0, tt = 0;
    printf("\n%s: per-extension results\n", subject);
    printf("%-8s %8s %8s %8s\n", "EXT", "checked", "pass", "fail");
    for (i = 0; i < ntally; i++) {
        printf("%-8s %8ld %8ld %8ld\n", tally[i].ext, tally[i].t.total,
               tally[i].t.pass, tally[i].t.fail);
        tp += tally[i].t.pass;
        tf += tally[i].t.fail;
        tt += tally[i].t.total;
    }
    printf("%-8s %8ld %8ld %8ld\n", "TOTAL", tt, tp, tf);
}

static int cmd_validate(vpk_t *v, const ext_filter_t *flt, int verbose)
{
    uint32_t i;
    int failures = 0;

    ntally = 0;
    printf("== %s: %u entries, %ld bytes\n", v->path, v->count, v->filesize);
    if (v->warn_padding) printf("   WARNING: packDirPos != 48 + sum(filelen)\n");
    if (v->warn_version) printf("   WARNING: versionMajor != 1\n");
    if (v->warn_oneahex) printf("   WARNING: byte 34 != 0x1A\n");

    for (i = 0; i < v->count; i++) {
        const vpk_entry_t *e = &v->entries[i];
        uint8_t *data = NULL;
        size_t len = 0;
        vpk_err err;
        fmt_result_t fr;

        if (!has_validator_for(e->name) || !ext_allowed(flt, e->name)) continue;
        /* Always decompress: the on-disk form of a .TEX/.SFD with
         * compresstype==1 is still an RLE blob and cannot tile as stored. */
        if (vpk_read_blob(v, i, 1, &data, &len, err) != 0) {
            tally_t *t = tally_for(bare_ext(e->name));
            t->total++;
            t->fail++;
            failures++;
            printf("       %-40s FAIL %s\n", e->name, err);
            continue;
        }
        (void)fr;
        failures += validate_buffer(e->name, data, len, verbose);
        free(data);
    }
    print_tally(v->path);
    return failures ? 1 : 0;
}

#ifdef _WIN32
static int cmd_validate_dir(const char *dir, const ext_filter_t *flt,
                            int verbose)
{
    (void)dir; (void)flt; (void)verbose;
    fprintf(stderr, "validate-dir uses <dirent.h> and is not built for "
                    "Windows in this revision\n");
    return 2;
}
#else
static int walk_dir(const char *dir, const ext_filter_t *flt, int verbose,
                    int *failures)
{
    DIR *d = opendir(dir);
    struct dirent *de;
    if (d == NULL) {
        fprintf(stderr, "cannot open directory '%s': %s\n", dir, strerror(errno));
        return -1;
    }
    while ((de = readdir(d)) != NULL) {
        char path[1400];
        struct stat st;
        uint8_t *data = NULL;
        size_t len = 0;
        char err[1600];

        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        if (lstat(path, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) {
            fprintf(stderr, "skipped symbolic link '%s'\n", path);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            walk_dir(path, flt, verbose, failures);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        if (!has_validator_for(de->d_name) || !ext_allowed(flt, de->d_name))
            continue;
        if (read_whole_file(path, &data, &len, err, sizeof(err)) != 0) {
            tally_t *t = tally_for(bare_ext(de->d_name));
            t->total++;
            t->fail++;
            (*failures)++;
            printf("       %-40s FAIL %s\n", de->d_name, err);
            continue;
        }
        (*failures) += validate_buffer(de->d_name, data, len, verbose);
        free(data);
    }
    closedir(d);
    return 0;
}

static int cmd_validate_dir(const char *dir, const ext_filter_t *flt,
                            int verbose)
{
    int failures = 0;
    ntally = 0;
    printf("== %s (loose files, validated as stored on disk)\n", dir);
    if (walk_dir(dir, flt, verbose, &failures) != 0) return 2;
    printf("\nNOTE: loose files are validated byte-for-byte as found. Files "
           "produced by a non-decompressing extractor are still RLE-compressed "
           "and will fail; use `vpktool extract` (which decompresses) first.\n");
    print_tally(dir);
    return failures ? 1 : 0;
}
#endif

/* --- repack --------------------------------------------------------------- */

static int cmd_repack(const char *src, const char *dst, int keep_title,
                      int allow_compress, int verbose)
{
    vpk_t v;
    vpk_writer_t w;
    vpk_err err;
    uint32_t i;
    long failed = 0;

    if (vpk_open(&v, src, err) != 0) {
        fprintf(stderr, "%s\n", err);
        return 1;
    }
    if (vpk_writer_begin(&w, dst, "Pack File", allow_compress, err) != 0) {
        fprintf(stderr, "%s\n", err);
        vpk_close(&v);
        return 1;
    }
    if (keep_title) vpk_writer_set_raw_title(&w, v.raw_title);

    for (i = 0; i < v.count; i++) {
        uint8_t *data = NULL;
        size_t len = 0;
        if (vpk_read_blob(&v, i, 1, &data, &len, err) != 0) {
            fprintf(stderr, "FAIL %s: %s\n", v.entries[i].name, err);
            failed++;
            continue;
        }
        if (vpk_writer_add(&w, v.entries[i].name, data, len, allow_compress,
                           err) != 0) {
            fprintf(stderr, "FAIL %s: %s\n", v.entries[i].name, err);
            failed++;
        }
        free(data);
    }
    if (vpk_writer_finish(&w, err) != 0) {
        fprintf(stderr, "%s\n", err);
        vpk_close(&v);
        return 1;
    }
    printf("repacked %u entries from %s into %s (%s title, %s compression), "
           "%ld failed\n",
           v.count, src, dst, keep_title ? "verbatim" : "normalised",
           allow_compress ? "SFD/TEX gate" : "none", failed);
    if (verbose) {
        vpk_t r;
        if (vpk_open(&r, dst, err) == 0) {
            printf("reopened %s: %u entries, %ld bytes\n", dst, r.count,
                   r.filesize);
            vpk_close(&r);
        } else {
            fprintf(stderr, "reopened repack failed: %s\n", err);
            failed++;
        }
    }
    vpk_close(&v);
    return failed ? 1 : 0;
}

/* --- pack ----------------------------------------------------------------- */

#ifdef _WIN32
static int cmd_pack(const char *dir, const char *dst, int allow_compress)
{
    (void)dir; (void)dst; (void)allow_compress;
    fprintf(stderr, "pack uses <dirent.h> and is not built for Windows in this "
                    "revision\n");
    return 2;
}
#else
typedef struct { char **v; size_t n, cap; } paths_t;

/* Paths of the regular files below `root`, relative to it. Names that start
 * with '.' are left out. Symbolic links are never followed, so nothing from
 * outside the directory gets in and a link cannot make a loop. */
static int collect(const char *root, const char *rel, paths_t *out)
{
    char path[1400];
    DIR *d;
    struct dirent *de;
    int rc = 0;

    snprintf(path, sizeof(path), "%s%s%s", root, rel[0] ? "/" : "", rel);
    d = opendir(path);
    if (d == NULL) {
        fprintf(stderr, "cannot open directory '%s': %s\n", path, strerror(errno));
        return -1;
    }
    while (rc == 0 && (de = readdir(d)) != NULL) {
        char sub[1024];
        const char *why = "a '\\', which separates directories in a pack";
        struct stat st;
        if (de->d_name[0] == '.') continue;
        if (snprintf(sub, sizeof(sub), "%s%s%s", rel, rel[0] ? "/" : "",
                     de->d_name) >= (int)sizeof(sub) ||
            snprintf(path, sizeof(path), "%s/%s", root, sub) >= (int)sizeof(path)) {
            fprintf(stderr, "path too long below '%s'\n", root);
            rc = -1;
        } else if (lstat(path, &st) != 0) {
            fprintf(stderr, "cannot read '%s': %s\n", path, strerror(errno));
            rc = -1;
        } else if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) {
            fprintf(stderr, "skipped '%s': %s\n", path,
                    S_ISLNK(st.st_mode) ? "a symbolic link" : "not a plain file");
        } else if (strchr(de->d_name, '\\') != NULL ||
                   entry_name_check(de->d_name, &why) != 0) {
            fprintf(stderr, "'%s' cannot be packed: the name has %s\n", path, why);
            rc = -1;
        } else if (S_ISDIR(st.st_mode)) {
            rc = collect(root, sub, out);
        } else if (st.st_size == 0) {
            fprintf(stderr, "'%s' is empty\n", path);
            rc = -1;
        } else {
            if (out->n == out->cap) {
                size_t cap = out->cap ? out->cap * 2 : 64;
                char **v = (char **)realloc(out->v, cap * sizeof(*v));
                if (v == NULL) { rc = -1; break; }
                out->v = v;
                out->cap = cap;
            }
            out->v[out->n] = (char *)malloc(strlen(sub) + 1);
            if (out->v[out->n] == NULL) { rc = -1; break; }
            memcpy(out->v[out->n++], sub, strlen(sub) + 1);
        }
    }
    closedir(d);
    return rc;
}

static int by_name(const void *a, const void *b)
{
    const char *p = *(char *const *)a, *q = *(char *const *)b;
    int c = entry_name_cmp(p, q);
    return c != 0 ? c : strcmp(p, q);
}

static int same_name(const void *a, const void *b)
{
    return entry_name_cmp(*(char *const *)a, *(char *const *)b);
}

/* Names that the pack could not tell apart, or a file where another entry needs
 * a directory. The list is sorted. */
static int collisions(const paths_t *list)
{
    size_t i, k;
    int bad = 0;
    for (i = 0; i < list->n; i++) {
        if (i > 0 && entry_name_cmp(list->v[i - 1], list->v[i]) == 0) {
            fprintf(stderr, "'%s' and '%s' are one name in a pack\n",
                    list->v[i - 1], list->v[i]);
            bad = 1;
        }
        for (k = 0; list->v[i][k]; k++) {
            char dir[1024], *key = dir;
            if (list->v[i][k] != '/') continue;
            memcpy(dir, list->v[i], k);
            dir[k] = '\0';
            if (bsearch(&key, list->v, list->n, sizeof(*list->v), same_name) == NULL) continue;
            fprintf(stderr, "'%s' is a file, and a directory in '%s'\n", dir, list->v[i]);
            bad = 1;
        }
    }
    return bad;
}

static int cmd_pack(const char *dir, const char *dst, int allow_compress)
{
    paths_t list = { NULL, 0, 0 };
    vpk_writer_t w;
    vpk_err err;
    size_t i;
    int rc = 1, open = 0;

    if (collect(dir, "", &list) != 0) goto done;
    if (list.n == 0) {
        fprintf(stderr, "'%s' holds no files\n", dir);
        goto done;
    }
    qsort(list.v, list.n, sizeof(*list.v), by_name);
    if (collisions(&list)) goto done;
    if (vpk_writer_begin(&w, dst, "Pack File", allow_compress, err) != 0) {
        fprintf(stderr, "%s\n", err);
        goto done;
    }
    open = 1;
    for (i = 0; i < list.n; i++) {
        char path[2500], why[2700];
        uint8_t *data = NULL;
        size_t len = 0;
        snprintf(path, sizeof(path), "%s/%s", dir, list.v[i]);
        if (read_whole_file(path, &data, &len, why, sizeof(why)) != 0) {
            fprintf(stderr, "%s\n", why);
            goto done;
        }
        if (vpk_writer_add(&w, list.v[i], data, len, allow_compress, err) != 0) {
            fprintf(stderr, "%s: %s\n", list.v[i], err);
            free(data);
            goto done;
        }
        free(data);
    }
    open = 0;
    if (vpk_writer_finish(&w, err) != 0) {
        fprintf(stderr, "%s\n", err);
        goto done;
    }
    printf("packed %lu file(s) from %s into %s\n", (unsigned long)list.n, dir, dst);
    rc = 0;
done:
    if (open) vpk_writer_abort(&w);
    for (i = 0; i < list.n; i++) free(list.v[i]);
    free(list.v);
    return rc;
}
#endif

/* --- main ----------------------------------------------------------------- */

static void usage(void)
{
    fprintf(stderr,
        "usage: vpktool <command> ...\n"
        "  info          <pack.vpk>\n"
        "  list          <pack.vpk> [-e EXT]...\n"
        "  extract       <pack.vpk> <outdir> [-e EXT]... [-n NAME] [-r]\n"
        "  get           <pack.vpk> <NAME> [-o OUT]\n"
        "  validate      <pack.vpk> [-e EXT]... [-v]\n"
        "  validate-dir  <dir> [-e EXT]... [-v]\n"
        "  repack        <in.vpk> <out.vpk> [--keep-title] [--no-compress] [-v]\n"
        "  pack          <dir> <out.vpk> [--no-compress]\n"
        "\n"
        "EXT filters are bare extensions (TEX, SFD, VBM, SEQ, RPC, WAV, ...).\n"
        "Validators: TEX SFD VBM SEQ RPC. `validate` decompresses in memory.\n");
}

int main(int argc, char **argv)
{
    ext_filter_t flt;
    int i, npos = 0;
    const char *pos[3];
    int verbose = 0;
    int raw = 0;
    int keep_title = 0;
    int allow_compress = 1;
    const char *only_name = NULL;
    const char *out_file = NULL;
    const char *cmd;

    if (argc < 2) {
        usage();
        return 2;
    }
    cmd = argv[1];
    memset(&flt, 0, sizeof(flt));
    memset(pos, 0, sizeof(pos));

    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-e") == 0 && i + 1 < argc) {
            if (flt.count < MAX_FILTERS) flt.ext[flt.count++] = argv[++i];
            else { fprintf(stderr, "too many -e filters\n"); return 2; }
        } else if (strcmp(argv[i], "-v") == 0) {
            verbose = 1;
        } else if (strcmp(argv[i], "-r") == 0) {
            raw = 1;
        } else if (strcmp(argv[i], "--keep-title") == 0) {
            keep_title = 1;
        } else if (strcmp(argv[i], "--no-compress") == 0) {
            allow_compress = 0;
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            only_name = argv[++i];
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_file = argv[++i];
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "unknown option '%s'\n", argv[i]);
            usage();
            return 2;
        } else {
            if (npos >= 3) {
                fprintf(stderr, "too many positional arguments\n");
                return 2;
            }
            pos[npos++] = argv[i];
        }
    }

    if (strcmp(cmd, "validate-dir") == 0) {
        if (npos < 1) { fprintf(stderr, "validate-dir needs a directory\n"); return 2; }
        return cmd_validate_dir(pos[0], &flt, verbose);
    }

    if (strcmp(cmd, "repack") == 0) {
        if (npos < 2) {
            fprintf(stderr, "repack needs <in.vpk> <out.vpk>\n");
            return 2;
        }
        return cmd_repack(pos[0], pos[1], keep_title, allow_compress, verbose);
    }

    if (strcmp(cmd, "pack") == 0) {
        if (npos < 2) {
            fprintf(stderr, "pack needs <dir> <out.vpk>\n");
            return 2;
        }
        return cmd_pack(pos[0], pos[1], allow_compress);
    }

    if (npos < 1) { fprintf(stderr, "a .vpk argument is required\n"); usage(); return 2; }
    {
        vpk_t v;
        vpk_err err;
        int rc;
        if (vpk_open(&v, pos[0], err) != 0) {
            fprintf(stderr, "%s\n", err);
            return 1;
        }
        if (strcmp(cmd, "info") == 0) {
            rc = cmd_info(&v);
        } else if (strcmp(cmd, "list") == 0) {
            rc = cmd_list(&v, &flt);
        } else if (strcmp(cmd, "extract") == 0) {
            if (npos < 2) {
                fprintf(stderr, "extract needs an output directory\n");
                vpk_close(&v);
                return 2;
            }
            rc = cmd_extract(&v, pos[1], &flt, only_name, raw);
        } else if (strcmp(cmd, "get") == 0) {
            if (npos < 2) {
                fprintf(stderr, "get needs a NAME\n");
                vpk_close(&v);
                return 2;
            }
            rc = cmd_get(&v, pos[1], out_file);
        } else if (strcmp(cmd, "validate") == 0) {
            rc = cmd_validate(&v, &flt, verbose);
        } else {
            usage();
            vpk_close(&v);
            return 2;
        }
        vpk_close(&v);
        return rc;
    }
}
