/* safepath.c — see safepath.h.
 * Provenance: original. */
#include "safepath.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static int is_sep(char c) { return c == '/' || c == '\\'; }

int entry_name_check(const char *name, const char **why)
{
    size_t i, start = 0;
    for (i = 0;; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c != '\0' && !is_sep((char)c)) {
            if (c < 0x20 || c > 0x7e) { *why = "a character outside printable ASCII"; return -1; }
            if (c == ':') { *why = "a ':'"; return -1; }
            continue;
        }
        if (i == start) { *why = "an empty component, or an absolute path"; return -1; }
        if (name[i - 1] == '.' || name[i - 1] == ' ') {
            *why = "a component that is '.' or '..' or ends in a dot or a blank";
            return -1;
        }
        if (c == '\0') return 0;
        start = i + 1;
    }
}

int entry_name_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x == '/') x = '\\';
        if (y == '/') y = '\\';
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return x < y ? -1 : 1;
        if (x == 0) return 0;
    }
}

#ifdef _WIN32
int write_below(const char *root, const char *name, const uint8_t *data, size_t len,
                char *err, size_t errlen)
{
    const char *why;
    char   path[1024];
    size_t i, base = strlen(root);
    FILE  *f;
    int    bad;
    if (entry_name_check(name, &why) != 0) { snprintf(err, errlen, "the name has %s", why); return -1; }
    if (snprintf(path, sizeof path, "%s/%s", root, name) >= (int)sizeof path) {
        snprintf(err, errlen, "the path is too long");
        return -1;
    }
    for (i = base + 1; path[i]; i++)
        if (is_sep(path[i])) { path[i] = '\0'; _mkdir(path); path[i] = '/'; }
    f = fopen(path, "wb");
    if (f == NULL) { snprintf(err, errlen, "%s", strerror(errno)); return -1; }
    bad = len != 0 && fwrite(data, 1, len, f) != len;
    if (fclose(f) != 0) bad = 1;
    if (bad) snprintf(err, errlen, "write error");
    return bad ? -1 : 0;
}
#else
int write_below(const char *root, const char *name, const uint8_t *data, size_t len,
                char *err, size_t errlen)
{
    const char *why, *p = name;
    char        part[256];
    struct stat st;
    int         dir, fd, next, bad = 0;

    if (entry_name_check(name, &why) != 0) { snprintf(err, errlen, "the name has %s", why); return -1; }
    dir = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) { snprintf(err, errlen, "cannot open '%.200s': %s", root, strerror(errno)); return -1; }
    for (;;) {
        size_t n = strcspn(p, "/\\");
        if (n >= sizeof part) { snprintf(err, errlen, "a name component is too long"); goto fail; }
        memcpy(part, p, n);
        part[n] = '\0';
        if (p[n] == '\0') break;
        p += n + 1;
        if (mkdirat(dir, part, 0777) != 0 && errno != EEXIST) {
            snprintf(err, errlen, "cannot create directory '%s': %s", part, strerror(errno));
            goto fail;
        }
        next = openat(dir, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (next < 0) {
            snprintf(err, errlen, "'%s' is not a plain directory: %s", part, strerror(errno));
            goto fail;
        }
        close(dir);
        dir = next;
    }
    if (fstatat(dir, part, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) {
            snprintf(err, errlen, "'%s' exists and is not a plain file", part);
            goto fail;
        }
        /* Replaced, not overwritten: a hard link may lead elsewhere. */
        if (unlinkat(dir, part, 0) != 0) {
            snprintf(err, errlen, "cannot replace '%s': %s", part, strerror(errno));
            goto fail;
        }
    }
    fd = openat(dir, part, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
    if (fd < 0) { snprintf(err, errlen, "cannot create '%s': %s", part, strerror(errno)); goto fail; }
    while (len > 0) {
        ssize_t w = write(fd, data, len);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { bad = 1; break; }
        data += w;
        len -= (size_t)w;
    }
    if (close(fd) != 0) bad = 1;
    close(dir);
    if (bad) snprintf(err, errlen, "write error on '%s'", part);
    return bad ? -1 : 0;
fail:
    close(dir);
    return -1;
}
#endif
