/* console_selftest.c — synthetic validation of the console core (no PAL/assets).
 * Provenance: original. */
#include "console/console.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static char out[16384];
static size_t outlen;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static void capture(const char *line, void *user)
{
    (void)user;
    if (outlen < sizeof(out))
        snprintf(out + outlen, sizeof(out) - outlen, "%s", line);
    outlen = strlen(out);
}

static void reset_out(void) { out[0] = '\0'; outlen = 0; }

static int  cmd_argc;
static char cmd_a1[64], cmd_a2[64];
static void testcmd(int argc, char **argv)
{
    cmd_argc = argc;
    snprintf(cmd_a1, sizeof(cmd_a1), "%s", argc > 1 ? argv[1] : "");
    snprintf(cmd_a2, sizeof(cmd_a2), "%s", argc > 2 ? argv[2] : "");
}

/* Mirrors the retail `sb_toggle1` (FUN_0041d9b0) toggle command: a no-arg command
 * whose callback flips a flag. The engine binds this exact name to
 * Hud_ToggleWeaplist (engine_subsystems CON_Init); here the callback flips a local
 * flag so the test locks the named-command dispatch contract that binding relies
 * on, without linking the HUD lane. */
static int sb_toggle_state;
static void sb_toggle1_cb(int argc, char **argv)
{
    (void)argc; (void)argv;
    sb_toggle_state = sb_toggle_state ? 0 : 1;
}

static float last_cb = -1.0f;
static void on_speed(ConsoleCvar *v, void *user)
{
    (void)user;
    last_cb = Console_CvarValue(v);
}

/* exec reader seam: serves canned content from exec_content, or -1 when
 * exec_fail is set. No file I/O — the lane never opens a file itself. */
static char exec_content[1024];
static int  exec_fail, exec_big;
static int exec_reader(const char *path, char *out, size_t cap, void *user)
{
    size_t n;
    (void)path;
    (void)user;
    if (exec_fail)
        return -1;
    if (exec_big) {                     /* "outer" runs "big" halfway */
        const int big = strcmp(path, "outer.cfg") != 0;
        int       i, at = snprintf(out, cap, "echo %s\n", big ? "big" : "first");

        for (i = 0; i < 300; i++)
            at += snprintf(out + at, cap - (size_t)at, "%s\n",
                           !big && i == 150 ? "exec big.cfg" : "# thirty characters of comment");
        return at + snprintf(out + at, cap - (size_t)at, "echo %s end\n", big ? "big" : "outer");
    }
    n = strlen(exec_content);
    if (n >= cap)
        n = cap - 1;
    memcpy(out, exec_content, n);
    out[n] = '\0';
    return (int)n;
}

int main(void)
{
    ConsoleCvar *speed, *name, *flag, *locked, *evar;

    Console_Init();
    Console_SetPrint(capture, NULL);

    check(Console_AddCommand("echo", Console_Echo, 0), "add echo command");
    check(Console_AddCommand("help", Console_Help, 0), "add help command");
    check(Console_AddCommand("testcmd", testcmd, 0), "add testcmd");
    check(Console_AddCommand("gated", testcmd, CON_CMD_FRAME), "add gated command");
    check(!Console_AddCommand("echo", Console_Echo, 0), "duplicate command rejected");

    speed  = Console_AddVariable("speed", 100.0f, 50.0f, 200.0f, CON_FLAG_CLAMP,
                                 on_speed, NULL);
    name   = Console_AddStringVariable("name", "default", 0, NULL, NULL);
    flag   = Console_AddVariable("flag", 0.0f, 0.0f, 0.0f, 0, NULL, NULL);
    locked = Console_AddVariable("locked", 1.0f, 0.0f, 10.0f, CON_FLAG_USER_RO,
                                 NULL, NULL);
    evar   = Console_AddVariable("e", 0.0f, 0.0f, 0.0f, 0, NULL, NULL);
    check(speed && name && flag && locked && evar, "add cvars");
    check(Console_FindCommand("ECHO") >= 0, "command lookup is case-insensitive");
    check(Console_FindVariable("SPEED") == speed, "cvar lookup is case-insensitive");

    /* argument splitting + quotes */
    check(Console_Execute("testcmd hello \"two words\"", 0) == 0, "execute testcmd");
    check(cmd_argc == 3 && strcmp(cmd_a1, "hello") == 0 &&
          strcmp(cmd_a2, "two words") == 0, "quote-aware argument split");

    /* sb_toggle1 (retail FUN_0041d9b0, registered by the engine to Hud_ToggleWeaplist):
     * a bare no-arg command dispatches to its callback, which flips state. */
    check(Console_AddCommand("sb_toggle1", sb_toggle1_cb, 0), "add sb_toggle1 command");
    check(Console_FindCommand("sb_toggle1") >= 0, "sb_toggle1 is registered");
    sb_toggle_state = 0;
    check(Console_Execute("sb_toggle1", 0) == 0 && sb_toggle_state == 1,
          "sb_toggle1 dispatch flips the toggle on");
    check(Console_Execute("sb_toggle1", 0) == 0 && sb_toggle_state == 0,
          "sb_toggle1 dispatch flips the toggle back off");

    reset_out();
    Console_Execute("echo a b", 0);
    check(strcmp(out, "a b\n") == 0, "echo joins arguments");

    /* query formatting */
    reset_out();
    Console_Execute("speed", 0);
    check(strstr(out, "speed = 100 [50.00, 200.00]") != NULL,
          "clamped numeric query echoes the range");
    reset_out();
    Console_Execute("name", 0);
    check(strstr(out, "name = default") != NULL, "string query");

    /* clamp + callback */
    last_cb = -1.0f;
    Console_Execute("speed 500", 0);
    check(Console_CvarValue(speed) == 200.0f && last_cb == 200.0f,
          "numeric write clamps and calls the change callback");
    Console_Execute("speed 75", 0);
    check(Console_CvarValue(speed) == 75.0f, "numeric write in range");

    /* on/off/tog on an unclamped cvar */
    Console_Execute("flag on", 0);
    check(Console_CvarValue(flag) == 1.0f, "on -> 1");
    Console_Execute("flag tog", 0);
    check(Console_CvarValue(flag) == 0.0f, "tog flips");
    Console_Execute("flag off", 0);
    check(Console_CvarValue(flag) == 0.0f, "off -> 0");
    Console_Execute("flag tog", 0);
    check(Console_CvarValue(flag) == 1.0f, "tog flips back");

    /* string write */
    Console_Execute("name BOB", 0);
    check(strcmp(Console_GetString("name", ""), "BOB") == 0, "string write");

    /* user read-only */
    reset_out();
    Console_Execute("locked 5", 1);
    check(Console_CvarValue(locked) == 1.0f && strstr(out, "locked is user read-only.") != NULL,
          "human write to a user-read-only cvar is rejected");
    Console_Execute("locked 5", 0);
    check(Console_CvarValue(locked) == 5.0f, "non-human write bypasses the user-read-only gate");

    /* %% substitution (the retail sigil is two percent signs) */
    reset_out();
    Console_Execute("echo %%speed", 0);
    check(strcmp(out, "75.000\n") == 0, "%%numeric substitution uses %.3f");
    reset_out();
    Console_Execute("echo %%name", 0);
    check(strcmp(out, "BOB\n") == 0, "%%string substitution");
    reset_out();
    check(Console_Execute("echo %%nope", 0) == -1 &&
          strstr(out, "Unknown variable \"nope\"") != NULL,
          "unknown %%variable is reported");
    reset_out();
    Console_Execute("echo %speed", 0);
    check(strcmp(out, "%speed\n") == 0, "a single % is not a substitution");

    /* unknown command */
    reset_out();
    check(Console_Execute("bogus", 0) == -1 &&
          strstr(out, "Unknown command:  bogus") != NULL, "unknown command");

    /* float parser exponent */
    Console_Execute("e 1.5e2", 0);
    check(Console_CvarValue(evar) == 150.0f, "float parser accepts exponents");

    /* command/cvar names share one namespace: a collision is rejected */
    check(!Console_AddCommand("speed", testcmd, 0),
          "command with an existing cvar name is rejected");
    check(Console_FindCommand("speed") < 0, "no colliding command registered");
    reset_out();
    check(Console_Execute("speed", 0) == 0 &&
              strstr(out, "speed = 75 [50.00, 200.00]") != NULL,
          "the cvar still owns the name");

    /* ; splitting outside quotes */
    reset_out();
    Console_StuffCmd("echo one; echo two", 0);
    check(strstr(out, "one\n") && strstr(out, "two\n"), "StuffCmd splits on ;");
    reset_out();
    Console_StuffCmd("echo \"a;b\"", 0);
    check(strcmp(out, "a;b\n") == 0, "quoted ; is not a separator");

    /* wait + frame ring */
    reset_out();
    Console_StuffCmd("echo a; wait; echo b", 0);
    check(strcmp(out, "a\n") == 0, "wait stops the current string");
    Console_RunFrameCommands();
    check(strstr(out, "b\n") != NULL, "wait remainder runs in the frame phase");

    /* gated command requeue */
    cmd_argc = -1;
    reset_out();
    check(Console_Execute("gated", 0) == 1 && cmd_argc == -1,
          "frame-gated command is deferred outside the phase");
    Console_RunFrameCommands();
    check(cmd_argc == 1, "frame-gated command runs in the phase");
    cmd_argc = -1;
    reset_out();
    Console_StuffCmd("gated; echo after", 0);
    check(cmd_argc == -1 && strcmp(out, "after\n") == 0,
          "only the gated segment defers; the tail executes immediately");
    Console_RunFrameCommands();
    check(cmd_argc == 1, "the gated segment runs in the frame phase");

    /* help lists both registries, optionally filtered by prefix */
    reset_out();
    Console_Execute("help", 0);
    check(strstr(out, "Commands:") && strstr(out, "gated") &&
          strstr(out, "Variables:") && strstr(out, "speed"),
          "help lists commands and cvars");
    reset_out();
    Console_Execute("help ga", 0);
    check(strstr(out, "gated") && !strstr(out, "speed"),
          "help <prefix> filters both lists");

    /* empty string cvar write falls back to "Default" */
    Console_Execute("name \"\"", 0);
    check(strcmp(Console_GetString("name", ""), "Default") == 0,
          "empty string write uses the Default fallback");

    /* overlong line guard */
    {
        char longline[600];
        int i;
        for (i = 0; i < 599; i++) longline[i] = 'x';
        longline[599] = '\0';
        reset_out();
        check(Console_Execute(longline, 0) == -1 &&
                  strstr(out, "string too LONG!") != NULL,
              "overlong line is rejected");
    }

    /* typed getters + registry introspection */
    check(Console_GetFloat("speed", -1.0f) == 75.0f, "GetFloat");
    check(Console_GetInt("speed", -1) == 75, "GetInt truncates");
    check(Console_GetFloat("missing", -3.0f) == -3.0f, "GetFloat fallback");
    check(Console_GetString("missing", "x") != NULL, "GetString fallback");
    check(Console_CommandCount() >= 4 && Console_CvarCount() >= 5, "registry counts");
    check(strcmp(Console_CvarName(0), "speed") == 0, "CvarName");
    check(Console_CvarAt(Console_CvarCount()) == NULL, "CvarAt range guard");

    /* ---- exec / config-file loader (console-config.md §4, §6, §7) ---- */
    check(Console_AddCommand("exec", Console_Exec, 0), "add exec command");

    /* missing reader: clear error, no crash */
    Console_SetExecReader(NULL, NULL);
    reset_out();
    Console_Execute("exec tnp.cfg", 0);
    check(strstr(out, "Unable to EXEC tnp.cfg") != NULL,
          "exec with no reader installed reports Unable to EXEC");

    /* usage line when no filename is given */
    reset_out();
    Console_Execute("exec", 0);
    check(strstr(out, "usage:  EXEC <filename>") != NULL, "exec usage line");

    /* install the reader; a reader failure still reports Unable to EXEC */
    Console_SetExecReader(exec_reader, NULL);
    exec_fail = 1;
    reset_out();
    Console_Execute("exec missing.cfg", 0);
    check(strstr(out, "Unable to EXEC missing.cfg") != NULL,
          "reader failure prints Unable to EXEC");
    exec_fail = 0;

    /* one command per line */
    snprintf(exec_content, sizeof(exec_content), "echo one\necho two\n");
    reset_out();
    Console_Execute("exec tnp.cfg", 0);
    check(strstr(out, "one\n") && strstr(out, "two\n"),
          "exec runs one command per line");

    /* comments: '#' and ';' both comment to end of line (§6.2/§7.4) */
    snprintf(exec_content, sizeof(exec_content),
             "echo keep # trailing\n; whole line comment\necho also ; semi\n");
    reset_out();
    Console_Execute("exec tnp.cfg", 0);
    check(strstr(out, "keep\n") && strstr(out, "also\n") &&
              !strstr(out, "trailing") && !strstr(out, "whole") &&
              !strstr(out, "semi"),
          "exec strips # and ; comments");

    /* wait/semicolon interaction: in an exec script ';' is a comment, not the
     * StuffCmd separator (§7.4), so only the first command runs. */
    snprintf(exec_content, sizeof(exec_content), "echo a; wait; echo b\n");
    reset_out();
    Console_Execute("exec tnp.cfg", 0);
    check(strcmp(out, "a\n") == 0,
          "exec treats ';' as a comment, not a StuffCmd separator");

    /* a bare wait line is a safe no-op (defers nothing) */
    snprintf(exec_content, sizeof(exec_content), "echo x\nwait\necho y\n");
    reset_out();
    Console_Execute("exec tnp.cfg", 0);
    check(strcmp(out, "x\ny\n") == 0, "a bare wait line in exec is a no-op");

    /* a quoted ';' survives comment stripping and is not a separator */
    snprintf(exec_content, sizeof(exec_content), "echo \"a;b\"\n");
    reset_out();
    Console_Execute("exec tnp.cfg", 0);
    check(strcmp(out, "a;b\n") == 0, "quoted ';' survives exec");

    /* a script of 9 KB runs whole, and so does one that runs it in the middle */
    exec_big = 1;
    reset_out();
    Console_Execute("exec outer.cfg", 0);
    check(strstr(out, "first\n") != NULL && strstr(out, "big end\n") != NULL &&
              strstr(out, "outer end\n") != NULL, "nested scripts larger than 4 KB");
    exec_big = 0;

    /* overlong line is reported and skipped; later lines still run */
    {
        int i;
        for (i = 0; i < 600; i++) exec_content[i] = 'x';
        exec_content[600] = '\0';
        strncat(exec_content, "\necho ok\n",
                sizeof(exec_content) - strlen(exec_content) - 1);
    }
    reset_out();
    Console_Execute("exec tnp.cfg", 0);
    check(strstr(out, "string too LONG!") != NULL && strstr(out, "ok\n") != NULL,
          "overlong exec line is reported and skipped");

    /* nested/recursive exec is bounded by the script-stack guard (§7.1) */
    snprintf(exec_content, sizeof(exec_content), "exec loop.cfg\n");
    reset_out();
    Console_Execute("exec loop.cfg", 0);
    check(strstr(out, "SCRIPTSTACKSIZE") != NULL,
          "recursive exec is bounded by the script-stack guard");

    /* the guard unwinds: a fresh single-level exec works after the recursion */
    snprintf(exec_content, sizeof(exec_content), "echo after\n");
    reset_out();
    Console_Execute("exec tnp.cfg", 0);
    check(strcmp(out, "after\n") == 0, "exec unwinds the script stack to zero");

    Console_Shutdown();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
