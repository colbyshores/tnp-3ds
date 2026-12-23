/*
 * console.c — see console.h. No PAL, no game assets: output is a callback.
 *
 * Provenance: spec-derived (GPL v2 posture), see console.h.
 */
#include "console.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char         name[CON_NAME_MAX];
    unsigned     flags;
    int          used;
    ConsoleCmdFn fn;
} con_cmd;

typedef struct ConsoleCvar {
    char            name[CON_NAME_MAX];
    char            str[CON_STRING_MAX];
    float           value;
    float           min, max;
    unsigned        flags;
    int             is_string;
    int             used;
    ConsoleChangeFn cb;
    void           *user;
} con_cvar;

static con_cmd  g_cmds[CON_MAX_COMMANDS];
static con_cvar g_cvars[CON_MAX_CVARS];
static int      g_ncmds;
static int      g_ncvars;

static char g_frame[CON_MAX_FRAME_CMDS][CON_STRING_MAX];
static int  g_frame_rd, g_frame_wr, g_frame_count;
static int  g_frame_phase;

static ConsolePrintFn g_print;
static void          *g_print_user;

/* exec / config-file loader state (console-config.md §4, §6, §7). One script
 * buffer per stack level so a nested `exec` cannot clobber its parent's text,
 * mirroring the retail scanner's 32-entry script stack (§7.1). */
static ConsoleExecReadFn g_exec_reader;
static void             *g_exec_reader_user;
static char              g_exec_buf[CON_EXEC_BUF_MAX];
static size_t            g_exec_used;       /* by the scripts that are running */
static int               g_exec_depth;

/* ---- small helpers ------------------------------------------------------ */

static int con_ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb)
            return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static void con_print(const char *line)
{
    if (g_print != NULL)
        g_print(line, g_print_user);
}

static void con_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (cap == 0)
        return;
    while (src != NULL && src[i] != '\0' && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/* Accept [+-]digits[.digits][e[+-]digits]. */
static int con_parse_float(const char *s, float *out)
{
    double v = 0.0, frac = 0.1;
    int sign = 1, expSign = 1, exp = 0, any = 0;

    if (s == NULL)
        return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') { s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10.0 + (*s - '0'); s++; any = 1; }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') { v += (*s - '0') * frac; frac *= 0.1; s++; any = 1; }
    }
    if (!any)
        return 0;
    if (*s == 'e' || *s == 'E') {
        s++;
        if (*s == '-') { expSign = -1; s++; }
        else if (*s == '+') { s++; }
        if (*s < '0' || *s > '9')
            return 0;
        while (*s >= '0' && *s <= '9') { exp = exp * 10 + (*s - '0'); s++; }
    }
    while (*s == ' ' || *s == '\t') s++;
    if (*s != '\0')
        return 0;
    if (expSign < 0) while (exp-- > 0) v /= 10.0;
    else             while (exp-- > 0) v *= 10.0;
    *out = (float)(sign * v);
    return 1;
}

/* ---- lifecycle ---------------------------------------------------------- */

void Console_Init(void)
{
    memset(g_cmds, 0, sizeof(g_cmds));
    memset(g_cvars, 0, sizeof(g_cvars));
    memset(g_frame, 0, sizeof(g_frame));
    g_ncmds = 0;
    g_ncvars = 0;
    g_frame_rd = g_frame_wr = g_frame_count = 0;
    g_frame_phase = 0;
    g_print = NULL;
    g_print_user = NULL;
    g_exec_reader = NULL;
    g_exec_reader_user = NULL;
    g_exec_depth = 0;
}

void Console_Shutdown(void)
{
    g_ncmds = 0;
    g_ncvars = 0;
    g_frame_count = 0;
}

void Console_SetPrint(ConsolePrintFn fn, void *user)
{
    g_print = fn;
    g_print_user = user;
}

/* ---- registration / lookup ---------------------------------------------- */

static int con_name_ok(const char *name)
{
    size_t n;
    if (name == NULL || name[0] == '\0')
        return 0;
    n = strlen(name);
    return n > 0 && n < CON_NAME_MAX;
}

int Console_AddCommand(const char *name, ConsoleCmdFn fn, unsigned flags)
{
    int i;
    if (!con_name_ok(name) || fn == NULL)
        return 0;
    for (i = 0; i < g_ncmds; i++)
        if (g_cmds[i].used && con_ci_eq(g_cmds[i].name, name))
            return 0;
    if (Console_FindVariable(name) != NULL)
        return 0;                    /* one namespace across both lists */
    if (g_ncmds >= CON_MAX_COMMANDS)
        return 0;
    con_copy(g_cmds[g_ncmds].name, sizeof(g_cmds[g_ncmds].name), name);
    g_cmds[g_ncmds].fn = fn;
    g_cmds[g_ncmds].flags = flags;
    g_cmds[g_ncmds].used = 1;
    g_ncmds++;
    return 1;
}

static ConsoleCvar *con_add_cvar(const char *name, float def, float min,
                                 float max, unsigned flags,
                                 ConsoleChangeFn cb, void *user, int is_string)
{
    ConsoleCvar *v;
    if (!con_name_ok(name) || Console_FindVariable(name) != NULL ||
        Console_FindCommand(name) >= 0)
        return NULL;
    if (g_ncvars >= CON_MAX_CVARS)
        return NULL;
    v = &g_cvars[g_ncvars];
    memset(v, 0, sizeof(*v));
    con_copy(v->name, sizeof(v->name), name);
    v->value = def;
    v->min = min;
    v->max = max;
    v->flags = flags;
    v->cb = cb;
    v->user = user;
    v->is_string = is_string;
    v->used = 1;
    g_ncvars++;
    return v;
}

ConsoleCvar *Console_AddVariable(const char *name, float def, float min,
                                 float max, unsigned flags,
                                 ConsoleChangeFn cb, void *user)
{
    ConsoleCvar *v = con_add_cvar(name, def, min, max, flags, cb, user, 0);
    if (v != NULL)
        v->value = def;
    return v;
}

ConsoleCvar *Console_AddStringVariable(const char *name, const char *def,
                                       unsigned flags, ConsoleChangeFn cb,
                                       void *user)
{
    ConsoleCvar *v = con_add_cvar(name, 0.0f, 0.0f, 0.0f, flags, cb, user, 1);
    if (v != NULL)
        con_copy(v->str, sizeof(v->str), def != NULL ? def : "");
    return v;
}

int Console_FindCommand(const char *name)
{
    int i;
    if (name == NULL)
        return -1;
    for (i = 0; i < g_ncmds; i++)
        if (g_cmds[i].used && con_ci_eq(g_cmds[i].name, name))
            return i;
    return -1;
}

/* Asked a hundred times a frame, nearly always with the same literals: where the last search
 * for a name at that address ended is looked at first. */
ConsoleCvar *Console_FindVariable(const char *name)
{
    static uint8_t last[64];
    uint8_t       *at = &last[((uintptr_t)name >> 2) % 64u];
    int            i = *at;

    if (name == NULL)
        return NULL;
    if (i < g_ncvars && g_cvars[i].used && con_ci_eq(g_cvars[i].name, name))
        return &g_cvars[i];
    for (i = 0; i < g_ncvars; i++)
        if (g_cvars[i].used && con_ci_eq(g_cvars[i].name, name)) {
            *at = (uint8_t)(i < 256 ? i : 0);
            return &g_cvars[i];
        }
    return NULL;
}

ConsoleCvar *Console_CvarAt(int index)
{
    if (index < 0 || index >= g_ncvars || !g_cvars[index].used)
        return NULL;
    return &g_cvars[index];
}

int Console_CommandCount(void) { return g_ncmds; }
int Console_CvarCount(void)    { return g_ncvars; }
const char *Console_CommandName(int index)
{
    return (index >= 0 && index < g_ncmds && g_cmds[index].used)
               ? g_cmds[index].name : "";
}
const char *Console_CvarName(int index)
{
    return (index >= 0 && index < g_ncvars && g_cvars[index].used)
               ? g_cvars[index].name : "";
}

/* ---- typed access ------------------------------------------------------- */

int Console_SetFloat(ConsoleCvar *var, float value)
{
    if (var == NULL || var->is_string)
        return 0;
    if ((var->flags & CON_FLAG_CLAMP) != 0u) {
        if (value < var->min) value = var->min;
        if (value > var->max) value = var->max;
    }
    var->value = value;
    if (var->cb != NULL)
        var->cb(var, var->user);
    return 1;
}

int Console_SetString(ConsoleCvar *var, const char *value)
{
    if (var == NULL || !var->is_string)
        return 0;
    con_copy(var->str, sizeof(var->str), value != NULL ? value : "");
    if (var->cb != NULL)
        var->cb(var, var->user);
    return 1;
}

float Console_CvarValue(const ConsoleCvar *var)
{
    return var != NULL ? var->value : 0.0f;
}

const char *Console_CvarString(const ConsoleCvar *var)
{
    return var != NULL ? var->str : "";
}

unsigned Console_CvarFlags(const ConsoleCvar *var) { return var != NULL ? var->flags : 0u; }

int Console_CvarIsString(const ConsoleCvar *var)
{
    return var != NULL && var->is_string;
}

float Console_GetFloat(const char *name, float fallback)
{
    ConsoleCvar *v = Console_FindVariable(name);
    float f;
    if (v == NULL)
        return fallback;
    if (!v->is_string)
        return v->value;
    return con_parse_float(v->str, &f) ? f : fallback;
}

const char *Console_GetString(const char *name, const char *fallback)
{
    ConsoleCvar *v = Console_FindVariable(name);
    return v != NULL && v->is_string ? v->str : fallback;
}

int Console_GetInt(const char *name, int fallback)
{
    return (int)Console_GetFloat(name, (float)fallback);
}

/* ---- frame-command ring ------------------------------------------------- */

static void con_queue_frame(const char *cmd)
{
    if (cmd == NULL || cmd[0] == '\0')
        return;
    if (g_frame_count >= CON_MAX_FRAME_CMDS) {
        con_print("AddFrameCommand:  Too many frame commands.\n");
        return;
    }
    con_copy(g_frame[g_frame_wr], sizeof(g_frame[g_frame_wr]), cmd);
    g_frame_wr = (g_frame_wr + 1) % CON_MAX_FRAME_CMDS;
    g_frame_count++;
}

void Console_RunFrameCommands(void)
{
    int guard = 0;

    g_frame_phase = 1;
    while (g_frame_count > 0 && guard++ < CON_MAX_FRAME_CMDS * 4) {
        char line[CON_STRING_MAX];
        con_copy(line, sizeof(line), g_frame[g_frame_rd]);
        g_frame_rd = (g_frame_rd + 1) % CON_MAX_FRAME_CMDS;
        g_frame_count--;
        Console_StuffCmd(line, 0);
    }
    g_frame_phase = 0;
}

/* ---- tokenizer + dispatcher -------------------------------------------- */

static int con_tokenize(const char *line, char tok[][CON_STRING_MAX],
                        char *argv[], int maxArgs)
{
    int argc = 0;
    const char *s = line;

    while (*s != '\0' && argc < maxArgs) {
        char quote = 0;
        size_t n = 0;

        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
            s++;
        if (*s == '\0')
            break;
        if (*s == '"') { quote = '"'; s++; }
        while (*s != '\0') {
            if (quote != 0) {
                if (*s == quote) { s++; break; }
            } else if (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
                break;
            }
            if (n + 1 < CON_STRING_MAX)
                tok[argc][n++] = *s;
            s++;
        }
        tok[argc][n] = '\0';
        argv[argc] = tok[argc];
        argc++;
    }
    return argc;
}

static void con_query_cvar(ConsoleCvar *v)
{
    char line[CON_STRING_MAX + 96];

    if (v->is_string) {
        snprintf(line, sizeof(line), "%s = %s\n", v->name, v->str);
    } else if ((v->flags & CON_FLAG_CLAMP) != 0u) {
        snprintf(line, sizeof(line), "%s = %g [%.2f, %.2f]\n", v->name,
                 (double)v->value, (double)v->min, (double)v->max);
    } else {
        snprintf(line, sizeof(line), "%s = %g\n", v->name, (double)v->value);
    }
    con_print(line);
}

/* Returns 0 = handled, 1 = deferred (queued), -1 = unknown/error. */
int Console_Execute(const char *line, int from_user)
{
    char tok[CON_MAX_ARGS][CON_STRING_MAX];
    char *argv[CON_MAX_ARGS];
    int argc, ci;
    ConsoleCvar *v;

    if (line == NULL)
        return -1;
    if (strlen(line) >= 512u) {
        con_print("string too LONG!\n");
        return -1;
    }
    argc = con_tokenize(line, tok, argv, CON_MAX_ARGS);
    if (argc <= 0)
        return 0;

    /* %%name substitution: numeric %.3f, string verbatim (console-config §2.3,
     * sigil corrected by console-audit X6). */
    for (ci = 0; ci < argc; ci++) {
        if (argv[ci][0] == '%' && argv[ci][1] == '%') {
            ConsoleCvar *rv = Console_FindVariable(argv[ci] + 2);
            if (rv == NULL) {
                char msg[CON_STRING_MAX + 48];
                snprintf(msg, sizeof(msg), "Unknown variable \"%s\"\n", argv[ci] + 2);
                con_print(msg);
                return -1;
            }
            if (rv->is_string)
                con_copy(tok[ci], sizeof(tok[ci]), rv->str);
            else
                snprintf(tok[ci], sizeof(tok[ci]), "%.3f", (double)rv->value);
            argv[ci] = tok[ci];
        }
    }

    ci = Console_FindCommand(argv[0]);
    if (ci >= 0) {
        if ((g_cmds[ci].flags & CON_CMD_FRAME) != 0u && !g_frame_phase) {
            con_queue_frame(line);
            return 1;
        }
        g_cmds[ci].fn(argc, argv);
        return 0;
    }

    v = Console_FindVariable(argv[0]);
    if (v == NULL) {
        char msg[CON_STRING_MAX + 48];
        snprintf(msg, sizeof(msg), "Unknown command:  %s\n", argv[0]);
        con_print(msg);
        return -1;
    }

    if (argc == 1) {
        con_query_cvar(v);
        return 0;
    }

    if (from_user && (v->flags & CON_FLAG_USER_RO) != 0u) {
        char msg[CON_NAME_MAX + 32];
        snprintf(msg, sizeof(msg), "%s is user read-only.\n", v->name);
        con_print(msg);
        return 0;
    }

    if (!v->is_string && argc == 2) {
        int is_on  = con_ci_eq(argv[1], "on");
        int is_off = con_ci_eq(argv[1], "off");
        int is_tog = con_ci_eq(argv[1], "tog");
        if (is_on || is_off || is_tog) {
            float nv = is_tog ? (v->value != 0.0f ? 0.0f : 1.0f)
                              : (is_on ? 1.0f : 0.0f);
            (void)Console_SetFloat(v, nv);
            return 0;
        }
    }

    if (v->is_string) {
        (void)Console_SetString(v, argv[1][0] != '\0' ? argv[1] : "Default");
        return 0;
    }

    {
        float f;
        if (!con_parse_float(argv[1], &f)) {
            char msg[CON_STRING_MAX + 48];
            snprintf(msg, sizeof(msg), "Bad value \"%s\" for %s\n",
                     argv[1], v->name);
            con_print(msg);
            return -1;
        }
        (void)Console_SetFloat(v, f);
    }
    return 0;
}

/* Split on ';' outside quotes; a segment exactly "wait" queues the remainder. */
void Console_StuffCmd(const char *cmds, int from_user)
{
    const char *p = cmds;

    if (cmds == NULL)
        return;
    while (*p != '\0') {
        const char *start = p;
        char quote = 0;
        char seg[512];
        size_t n = 0;
        int deferred;

        while (*p != '\0') {
            if (quote != 0) {
                if (*p == quote) quote = 0;
            } else if (*p == '"') {
                quote = '"';
            } else if (*p == ';') {
                break;
            }
            p++;
        }
        while (start < p && (*start == ' ' || *start == '\t')) start++;
        {
            const char *end = p;
            while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
            n = (size_t)(end - start);
            if (n >= sizeof(seg) - 1) {
                con_print("string too LONG!\n");
                return;                /* do not silently truncate a command */
            }
            memcpy(seg, start, n);
            seg[n] = '\0';
        }

        if (con_ci_eq(seg, "wait")) {
            if (*p == ';') p++;
            con_queue_frame(p);
            return;
        }
        deferred = Console_Execute(seg, from_user);
        (void)deferred;               /* Execute queues only its own segment */
        if (*p == ';') p++;
    }
}

/* ---- builtins ----------------------------------------------------------- */

void Console_Echo(int argc, char **argv)
{
    char line[CON_STRING_MAX + 16];
    size_t p = 0;
    int i;

    for (i = 1; i < argc; i++) {
        size_t n = strlen(argv[i]);
        if (i > 1 && p + 1 < sizeof(line)) line[p++] = ' ';
        if (p + n >= sizeof(line)) n = sizeof(line) - p - 1;
        memcpy(line + p, argv[i], n);
        p += n;
    }
    if (p + 1 < sizeof(line)) line[p++] = '\n';
    line[p] = '\0';
    con_print(line);
}

static int con_ci_prefix(const char *name, const char *prefix)
{
    while (*prefix) {
        char a = *name, b = *prefix;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b)
            return 0;
        name++; prefix++;
    }
    return 1;
}

void Console_Help(int argc, char **argv)
{
    const char *prefix = (argc > 1) ? argv[1] : "";
    int i;
    con_print("Commands:\n");
    for (i = 0; i < g_ncmds; i++)
        if (g_cmds[i].used && con_ci_prefix(g_cmds[i].name, prefix)) {
            char line[CON_NAME_MAX + 4];
            snprintf(line, sizeof(line), "  %s\n", g_cmds[i].name);
            con_print(line);
        }
    con_print("Variables:\n");
    for (i = 0; i < g_ncvars; i++)
        if (g_cvars[i].used && con_ci_prefix(g_cvars[i].name, prefix)) {
            char line[CON_NAME_MAX + 4];
            snprintf(line, sizeof(line), "  %s\n", g_cvars[i].name);
            con_print(line);
        }
}

/* ---- exec / config-file loader (console-config.md §4, §6, §7) ----------- */

void Console_SetExecReader(ConsoleExecReadFn fn, void *user)
{
    g_exec_reader = fn;
    g_exec_reader_user = user;
}

/* Strip a trailing comment from a config line. In an exec script the scanner
 * treats ';' as a comment to end of line (console-config.md §7.4) and §6.2
 * records '#' as a comment too; both are stripped here, outside double quotes.
 * This is deliberately NOT the ';' command-separator semantics that
 * Console_StuffCmd applies to C strings — §7.4 flags that difference as the
 * single most likely source of port bugs. */
static void exec_strip_comment(char *line)
{
    char quote = 0;
    char *p;

    for (p = line; *p != '\0'; p++) {
        if (quote != 0) {
            if (*p == quote)
                quote = 0;
        } else if (*p == '"') {
            quote = '"';
        } else if (*p == '#' || *p == ';') {
            *p = '\0';
            return;
        }
    }
}

/* Walk a loaded script buffer one line at a time (console-config.md §6.2: one
 * command per line). Each comment-stripped, trimmed line is handed to
 * Console_StuffCmd, which owns the ';'/'wait' handling for the surviving text. */
static void exec_run_buffer(char *buf)
{
    char *line = buf;
    char  seg[CON_EXEC_LINE_MAX];

    while (*line != '\0') {
        char  *nl = strchr(line, '\n');
        size_t len;

        if (nl != NULL)
            *nl = '\0';
        len = strlen(line);
        if (len >= sizeof(seg)) {
            /* Bounded-buffer policy: an overlong line is reported and skipped,
             * never silently truncated into a command (mirrors the "string too
             * LONG!" guard in Console_Execute/Console_StuffCmd). */
            con_print("string too LONG!\n");
        } else {
            char *s, *end;
            memcpy(seg, line, len + 1);
            exec_strip_comment(seg);
            s = seg;
            while (*s == ' ' || *s == '\t' || *s == '\r') s++;
            end = s + strlen(s);
            while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
                end--;
            *end = '\0';
            if (*s != '\0')
                Console_StuffCmd(s, 0);
        }
        if (nl == NULL)
            break;
        line = nl + 1;
    }
}

void Console_RunScript(char *text)
{
    if (text != NULL)
        exec_run_buffer(text);
}

void Console_Exec(int argc, char **argv)
{
    char  *buf;
    size_t cap;
    int    n;

    if (argc < 2) {
        con_print("    usage:  EXEC <filename>\n");   /* console-config.md §4 */
        return;
    }
    if (g_exec_depth >= CON_EXEC_MAX_DEPTH) {
        /* Recursive exec past the script-stack cap (console-config.md §7.1). */
        con_print("PushScript:  ScriptStackIndex >= SCRIPTSTACKSIZE\n");
        return;
    }
    if (g_exec_reader == NULL) {
        char msg[CON_NAME_MAX + 32];
        snprintf(msg, sizeof(msg), "Unable to EXEC %s\n", argv[1]);
        con_print(msg);
        return;
    }

    buf = g_exec_buf + g_exec_used;
    cap = sizeof g_exec_buf - g_exec_used;
    n = cap > 1u ? g_exec_reader(argv[1], buf, cap, g_exec_reader_user) : -1;
    if (n < 0 || (size_t)n >= cap) {
        char msg[CON_NAME_MAX + 32];
        snprintf(msg, sizeof(msg), "Unable to EXEC %s\n", argv[1]);
        con_print(msg);
        return;
    }
    buf[n] = '\0';
    g_exec_used += (size_t)n + 1u;
    g_exec_depth++;
    exec_run_buffer(buf);
    g_exec_depth--;
    g_exec_used -= (size_t)n + 1u;
}
