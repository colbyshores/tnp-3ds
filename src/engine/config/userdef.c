/*
 * userdef.c — see userdef.h.
 *
 * Provenance: spec-derived (GPL v2 posture), see userdef.h.
 */
#include "userdef.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "console/console.h"
#include "input/bind.h"
#include "pal.h"

#define FILE_MAX  16384u
#define DEPTH_MAX 16
#define TEMP      USERDEF_FOLDER "/settings.tmp"
#define BAD       USERDEF_FOLDER "/settings.bad"
#define OLD       "userdef.cfg"             /* of earlier versions: console commands */
#define OLD_KEPT  USERDEF_FOLDER "/userdef.cfg"
#define OLD_END   "# end of settings"       /* its last line: a file without it lost some */

static int g_old;                           /* there is an OLD, to be moved once USERDEF_FILE holds the settings */
static int g_handsOff;                      /* there is a file that could be neither read nor put aside: it is not replaced */

int Userdef_MakeFolder(void)
{
    if (PAL_FS_MakeDir(USERDEF_FOLDER) == PAL_OK)
        return 1;
    PAL_Log("SETTINGS: no folder \"" USERDEF_FOLDER "\", and it cannot be made");
    return 0;
}

/* ---- writing ---------------------------------------------------------------------- */

typedef struct { char *text; size_t used; int full, items; } Out;

static void put(Out *o, const char *s)
{
    const size_t n = strlen(s);

    if (o->full || o->used + n >= FILE_MAX) {
        o->full = 1;
        return;
    }
    memcpy(o->text + o->used, s, n + 1u);
    o->used += n;
}

/* One byte is one letter: what is no plain ASCII becomes \u00xx, and comes back as the same byte. */
static void put_string(Out *o, const char *s)
{
    char c[8];

    put(o, "\"");
    for (; *s != '\0'; s++) {
        const unsigned char b = (unsigned char)*s;

        if (b == '"' || b == '\\')
            snprintf(c, sizeof c, "\\%c", b);
        else
            snprintf(c, sizeof c, b < 0x20u || b > 0x7eu ? "\\u%04x" : "%c", b);
        put(o, c);
    }
    put(o, "\"");
}

static void put_name(Out *o, const char *name)
{
    put(o, o->items++ == 0 ? "\n    " : ",\n    ");
    put_string(o, name);
    put(o, ": ");
}

/* As short as it can be and still the same number when it is read again. */
static void put_number(Out *o, float v)
{
    char s[32];
    int  digits = 6;

    do snprintf(s, sizeof s, "%.*g", digits, (double)v); while (strtof(s, NULL) != v && ++digits <= 9);
    put(o, s);
}

static void compose(Out *o)
{
    int i;

    put(o, "{\n  \"version\": 1,\n  \"settings\": {");
    for (i = 0; i < Console_CvarCount(); i++) {
        const ConsoleCvar *v = Console_CvarAt(i);

        if (v == NULL || (Console_CvarFlags(v) & CON_FLAG_ARCHIVE) == 0u)
            continue;
        if (!Console_CvarIsString(v) && !isfinite(Console_CvarValue(v)))
            continue;                       /* JSON has no such number */
        put_name(o, Console_CvarName(i));
        if (Console_CvarIsString(v))
            put_string(o, Console_CvarString(v));
        else
            put_number(o, Console_CvarValue(v));
    }
    put(o, "\n  },\n  \"keys\": {");
    o->items = 0;
    for (i = 0; i < BIND_SLOTS; i++)
        if (Bind_Get(i)[0] != '\0' && Bind_Canon(i) == i) {
            put_name(o, Bind_Name(i));
            put_string(o, Bind_Get(i));
        }
    put(o, "\n  }\n}\n");
}

int Userdef_Save(void)
{
    Out      o = { NULL, 0u, 0, 0 };
    void    *old = NULL;
    size_t   size = 0;
    pal_file f = PAL_FILE_NONE;
    int      ok;

    if (g_handsOff) {
        PAL_Log("SETTINGS: not saved; " USERDEF_FILE " is there and could not be read at the start");
        return 0;
    }
    if (!Userdef_MakeFolder() || (o.text = (char *)PAL_Mem_Alloc(FILE_MAX)) == NULL)
        return 0;
    compose(&o);
    if (o.full) {
        PAL_Log("Unable to save the settings: too long");
        PAL_Mem_Free(o.text);
        return 0;
    }
    ok = PAL_FS_LoadFile(USERDEF_FILE, &old, &size) == PAL_OK && old != NULL && size == o.used &&
         memcmp(old, o.text, o.used) == 0;
    if (old == NULL && PAL_FS_Exists(USERDEF_FILE)) {   /* what it holds is not known: it stays */
        PAL_Log("SETTINGS: not saved; " USERDEF_FILE " cannot be read");
        PAL_Mem_Free(o.text);
        return 0;
    }
    PAL_FS_FreeFile(old);
    if (!ok && PAL_FS_OpenMode(TEMP, &f, NULL, PAL_FS_WRITE) == PAL_OK) {
        ok = PAL_FS_Write(f, o.text, o.used) == o.used;
        ok = PAL_FS_Flush(f) == PAL_OK && ok;
        PAL_FS_Close(f);
        ok = ok && PAL_FS_Rename(TEMP, USERDEF_FILE) == PAL_OK;
        if (!ok)
            (void)PAL_FS_Remove(TEMP);
    }
    PAL_Mem_Free(o.text);
    if (!ok)
        PAL_Log("Unable to save the settings: " USERDEF_FILE);
    else if (g_old && PAL_FS_Rename(OLD, OLD_KEPT) == PAL_OK)
        g_old = 0;
    return ok;
}

/* ---- reading ---------------------------------------------------------------------- */

typedef enum { NOTHING, SETTINGS, KEYS } Part;      /* what the members of an object are */

typedef struct { const char *p, *end; int bad, keys; } In;     /* keys: it says something about them */

static int next(In *in)                     /* the next letter that is no space, not taken; 0 at the end */
{
    while (in->p < in->end && (*in->p == ' ' || *in->p == '\t' || *in->p == '\n' || *in->p == '\r'))
        in->p++;
    return in->p < in->end ? (unsigned char)*in->p : 0;
}

static int take(In *in, char c)
{
    if (in->bad || next(in) != c)
        return 0;
    in->p++;
    return 1;
}

static void need(In *in, char c) { if (!take(in, c)) in->bad = 1; }

static int hex4(In *in)
{
    int v = 0, i;

    for (i = 0; i < 4; i++, in->p++) {
        const char c = in->p < in->end ? *in->p : '\0';

        v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                      c >= 'A' && c <= 'F' ? c - 'A' + 10 : 1 << 24);
        if (v >= 1 << 24) {
            in->bad = 1;
            return 0;
        }
    }
    return v;
}

/* 1 = `out` holds the string. 0 = it was read past: too long, or with letters the game has none for. */
static int string(In *in, char *out, size_t cap)
{
    static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
    size_t n = 0;
    int    fits = 1;

    out[0] = '\0';
    need(in, '"');
    while (!in->bad && in->p < in->end && *in->p != '"') {
        int c = (unsigned char)*in->p++;

        if (c == '\\' && in->p < in->end) {
            const char *e = strchr(from, *in->p);

            if (*in->p == 'u') {
                in->p++;
                c = hex4(in);
            } else if (e != NULL && *e != '\0') {
                in->p++;
                c = to[e - from];
            } else {
                in->bad = 1;
            }
        } else if (c < 0x20) {
            in->bad = 1;                    /* a line's end: a missing quotation mark */
        }
        if (c < 0x20 || c > 0xff || n + 1u >= cap)
            fits = 0;
        else
            out[n++] = (char)c;
    }
    if (in->bad || in->p >= in->end) {
        in->bad = 1;
        return 0;
    }
    in->p++;
    out[n] = '\0';
    return fits;
}

/* A number, true or false. */
static int number(In *in, double *v)
{
    static const struct { const char *word; double v; } k[] = { { "true", 1.0 }, { "false", 0.0 }, { "null", NAN } };
    char   s[48], *stop;
    size_t n = 0, i, all = 0;

    (void)next(in);
    while (in->p < in->end &&
           ((*in->p >= '0' && *in->p <= '9') || (*in->p >= 'a' && *in->p <= 'z') || strchr("+-.E", *in->p) != NULL) &&
           *in->p != '\0') {
        if (n + 1u < sizeof s)
            s[n++] = *in->p;
        in->p++;
        all++;
    }
    s[n] = '\0';
    if (all > n)
        return 0;                           /* nobody writes a setting so long; the rest of the file counts */
    for (i = 0; i < sizeof k / sizeof k[0]; i++)
        if (strcmp(s, k[i].word) == 0) {
            *v = k[i].v;
            return isfinite(*v);
        }
    *v = strtod(s, &stop);
    if (n == 0u || *stop != '\0' || strspn(s, "+-.0123456789eE") != n)
        in->bad = 1;
    return !in->bad && fabs(*v) < 1e30;     /* more is no setting, and may be no float */
}

static void value(In *in, Part part, const char *name, int depth);

static void object(In *in, Part part, int depth)
{
    char name[CON_NAME_MAX];

    need(in, '{');
    if (take(in, '}'))
        return;
    do {
        const int known = string(in, name, sizeof name);

        need(in, ':');
        if (!in->bad)
            value(in, known ? part : NOTHING, known ? name : "", depth);
    } while (take(in, ','));
    need(in, '}');
}

/* The value of `name`, and what it means there. */
static void value(In *in, Part part, const char *name, int depth)
{
    ConsoleCvar *v = part == SETTINGS ? Console_FindVariable(name) : NULL;
    char         text[CON_STRING_MAX];
    double       x;
    const int    c = next(in);

    if (v != NULL && (Console_CvarFlags(v) & CON_FLAG_ARCHIVE) == 0u)
        v = NULL;
    if (depth >= DEPTH_MAX) {
        in->bad = 1;
    } else if (c == '{') {
        const int keys = depth == 1 && strcmp(name, "keys") == 0;

        in->keys |= keys;
        object(in, keys ? KEYS : depth == 1 && strcmp(name, "settings") == 0 ? SETTINGS : NOTHING, depth + 1);
    } else if (c == '[') {
        in->p++;
        if (!take(in, ']')) {
            do value(in, NOTHING, "", depth + 1); while (take(in, ','));
            need(in, ']');
        }
    } else if (c == '"') {
        const int fits = string(in, text, sizeof text);

        if (fits && part == KEYS)
            (void)Bind_Set(Bind_Slot(name), text);
        else if (fits && v != NULL && Console_CvarIsString(v))
            (void)Console_SetString(v, text);
    } else if (number(in, &x) && v != NULL && !Console_CvarIsString(v)) {
        (void)Console_SetFloat(v, (float)x);
    }
}

/* 1 = a complete one; `keys`: with the keys. */
static int load_json(const char *text, size_t size, int *keys)
{
    In in = { text, text + size, 0, 0 };

    if (size >= 3u && memcmp(text, "\xef\xbb\xbf", 3) == 0)
        in.p += 3;                          /* some editors put this in front */
    object(&in, NOTHING, 1);
    *keys = in.keys;
    return !in.bad && next(&in) == 0 && in.p == in.end;
}

/* 1 = a complete one. */
static int load_old(const char *file, size_t size)
{
    char *text = (char *)PAL_Mem_Alloc(size + 1u);      /* zero filled: the text ends */
    int   whole;

    if (text == NULL)
        return 0;
    memcpy(text, file, size);
    whole = strstr(text, OLD_END) != NULL;  /* not when a zero byte hides the rest */
    Console_RunScript(text);
    PAL_Mem_Free(text);
    return whole;
}

/* The power went after the settings were taken over and before the old file was moved. One that is not ours stays. */
static int left_behind(void)
{
    void  *file = NULL;
    size_t size = 0;
    int    ours;

    if (PAL_FS_Exists(OLD_KEPT) || PAL_FS_LoadFile(OLD, &file, &size) != PAL_OK || file == NULL)
        return 0;
    ours = size > sizeof OLD_END && memcmp((char *)file + size - sizeof OLD_END, OLD_END "\n", sizeof OLD_END) == 0;
    PAL_FS_FreeFile(file);
    return ours;
}

void Userdef_Load(void)
{
    void  *file = NULL;
    size_t size = 0;
    int    whole = 0, keys = 1, had;

    g_handsOff = 0;
    g_old = 0;
    Bind_Clear();
    Console_StuffCmd("exec tnp.cfg", 0);
    if (PAL_FS_LoadFile(USERDEF_FILE, &file, &size) == PAL_OK && file != NULL) {
        whole = load_json((const char *)file, size, &keys);
        if (!whole) {
            PAL_Log("SETTINGS: a mistake in " USERDEF_FILE ", kept as " BAD);
            g_handsOff = PAL_FS_Rename(USERDEF_FILE, BAD) != PAL_OK;
        }
        g_old = left_behind();
    } else if (PAL_FS_Exists(USERDEF_FILE)) {
        PAL_Log("SETTINGS: " USERDEF_FILE " cannot be read; this run leaves it alone");
        g_handsOff = 1;
    } else if (PAL_FS_LoadFile(OLD, &file, &size) == PAL_OK && file != NULL) {
        whole = load_old((const char *)file, size);
        g_old = 1;
    }
    PAL_FS_FreeFile(file);
    if (!whole || !keys)
        Bind_Defaults(1);
    /* A file from before there was chat: nobody would find the key. Whoever has something else on T keeps that. */
    if (Bind_Find("talktoggle", &had, 1) == 0 && Bind_Get(PAL_KEY_T)[0] == '\0')
        (void)Bind_Set(PAL_KEY_T, "talktoggle");
}
