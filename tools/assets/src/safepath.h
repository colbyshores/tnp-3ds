/* safepath.h — pack entry names as paths below a directory.
 *
 * Names in a pack are data. They are used as file names only after
 * entry_name_check, and files are only written through write_below.
 * Provenance: original. */
#ifndef TNP_TOOL_SAFEPATH_H
#define TNP_TOOL_SAFEPATH_H

#include <stddef.h>
#include <stdint.h>

/* 0 when `name` is one or more plain components separated by '/' or '\\':
 * printable ASCII, no ':', no empty, "." or ".." component and none that ends in
 * a dot or a blank (Windows drops those, which would make two names one).
 * Otherwise -1 with the reason in *why, a static string. */
int entry_name_check(const char *name, const char **why);

/* Order without regard to case, '/' equal to '\\'; 0 = the same file on some
 * system. */
int entry_name_cmp(const char *a, const char *b);

/* Create `name` below the existing directory `root`, with the directories it
 * needs. A regular file in the way is replaced. Nothing below `root` is reached
 * through a symbolic link: one in the way is an error. (On Windows only the name
 * check applies.) */
int write_below(const char *root, const char *name, const uint8_t *data, size_t len,
                char *err, size_t errlen);

#endif /* TNP_TOOL_SAFEPATH_H */
