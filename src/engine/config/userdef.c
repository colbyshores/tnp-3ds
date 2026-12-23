/*
 * userdef.c — see userdef.h.
 *
 * Provenance: spec-derived (GPL v2 posture), see userdef.h.
 */
#include "userdef.h"

#include <stdio.h>
#include <string.h>

#include "console/console.h"
#include "input/bind.h"
#include "pal.h"

#define FILE_MAX 16384u
#define TEMP     "userdef.tmp"
#define END      "# end of settings"    /* the last line: a file without it lost some */

/* FILE_MAX = it did not fit, and nothing after it does. */
static size_t put(char *b, size_t at, const char *line)
{
    size_t n = strlen(line);

    if (at + n >= FILE_MAX)
        return FILE_MAX;
    memcpy(b + at, line, n + 1u);
    return at + n;
}

static size_t compose(char *b)
{
    char   line[CON_NAME_MAX + CON_STRING_MAX + 16];
    size_t at = 0;
    int    i;

    b[0] = '\0';
    for (i = 0; i < BIND_SLOTS; i++) {
        const char *c = Bind_Get(i), *name = Bind_Name(i);
        const char *q = strchr(c, ' ') || strchr(c, ';') || strchr(c, '#') ? "\"" : "";

        if (c[0] == '\0' || Bind_Canon(i) != i)
            continue;
        /* Buttons are commands of their own in retail: "mouse1 +attack". */
        if (i >= BIND_PAD(0) || i == PAL_KEY_MOUSE1 || i == PAL_KEY_MOUSE2 || i == PAL_KEY_MOUSE3)
            snprintf(line, sizeof line, "%s %s%s%s\n", name, q, c, q);
        else
            snprintf(line, sizeof line, "bind %s %s%s%s\n", name, q, c, q);
        at = put(b, at, line);
    }
    for (i = 0; i < Console_CvarCount(); i++) {
        const ConsoleCvar *v = Console_CvarAt(i);

        if (v == NULL || (Console_CvarFlags(v) & CON_FLAG_ARCHIVE) == 0u)
            continue;
        if (Console_CvarIsString(v))
            snprintf(line, sizeof line, "%s \"%s\"\n", Console_CvarName(i), Console_CvarString(v));
        else
            snprintf(line, sizeof line, "%s %g\n", Console_CvarName(i), (double)Console_CvarValue(v));
        at = put(b, at, line);
    }
    return put(b, at, END "\n");
}

void Userdef_Load(void)
{
    void  *file = NULL;
    size_t size = 0;
    int    mine = PAL_FS_LoadFile(USERDEF_FILE, &file, &size) == PAL_OK && file != NULL;
    char  *text;

    Bind_Clear();
    Console_StuffCmd("exec tnp.cfg", 0);
    if (!mine) {
        Bind_Defaults(1);
        return;
    }
    text = (char *)PAL_Mem_Alloc(size + 1u);
    if (text != NULL) {                     /* zero filled: the text ends */
        memcpy(text, file, size);
        mine = strstr(text, END) != NULL;   /* not when a zero byte hides the rest */
        Console_RunScript(text);
        PAL_Mem_Free(text);
    }
    PAL_FS_FreeFile(file);
    if (!mine || text == NULL)
        Bind_Defaults(1);
}

int Userdef_Save(void)
{
    char    *text = (char *)PAL_Mem_Alloc(FILE_MAX);
    void    *old = NULL;
    size_t   n, size = 0;
    pal_file f = PAL_FILE_NONE;
    int      ok;

    if (text == NULL)
        return 0;
    if ((n = compose(text)) >= FILE_MAX) {
        PAL_Log("Unable to save userdefs: too long");
        PAL_Mem_Free(text);
        return 0;
    }
    ok = PAL_FS_LoadFile(USERDEF_FILE, &old, &size) == PAL_OK && old != NULL && size == n &&
         memcmp(old, text, n) == 0;
    PAL_FS_FreeFile(old);
    if (!ok && PAL_FS_OpenMode(TEMP, &f, NULL, PAL_FS_WRITE) == PAL_OK) {
        ok = PAL_FS_Write(f, text, n) == n;
        ok = PAL_FS_Flush(f) == PAL_OK && ok;
        PAL_FS_Close(f);
        ok = ok && PAL_FS_Rename(TEMP, USERDEF_FILE) == PAL_OK;
        if (!ok)
            (void)PAL_FS_Remove(TEMP);
    }
    if (!ok)
        PAL_Log("Unable to save userdefs: " USERDEF_FILE);
    PAL_Mem_Free(text);
    return ok;
}
