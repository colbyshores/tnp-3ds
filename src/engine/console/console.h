/*
 * console.h — subsystem 11 console core: command + cvar registries, the
 * quote/`;`/`wait` tokenizer, and the CON_ExecuteCommand dispatcher.
 *
 * Authority: research/notes/analysis/console-config.md §0–§2 and
 * research/notes/verification/console-audit.md. Pinned behaviours reproduced:
 *   - one namespace: commands and cvars are separate registries, and a
 *     registration that collides across the two is rejected (§0.1);
 *   - `;` splitting outside quotes; a segment that is exactly `wait` queues the
 *     remainder into the 128-slot frame ring (§2.1/§2.4);
 *   - commands registered with CON_CMD_FRAME only run inside
 *     Console_RunFrameCommands; a gated command met outside that phase is
 *     re-queued (§1.3, §2.3 step 4);
 *   - `%%name` token substitution (two percent signs; numeric formatting is
 *     `%.3f`, strings copied verbatim; a miss prints Unknown variable)
 *     (§2.3 step 3, corrected by console-audit X6);
 *   - cvar dispatch order: query when no argument, user-read-only gate, then
 *     on/off/tog, then string/numeric write with clamp (flag bit 0) and the
 *     change callback (§2.3 step 6);
 *   - text output goes through a callback so this lane is PAL-free and
 *     testable; the console UI/ring-buffer renderer is a separate slice.
 *
 * OPEN (audit C8/C10/C11): the `+%%var` relative-arithmetic forms and the
 * exact quote-retention/`wait`-whitespace edge cases are not reproduced yet;
 * no `exec`/config-file loader (the config lane covers boot flags).
 *
 * Layout/record sizes are C-friendly, not the retail 0x14/0x24 byte records:
 * the port needs the semantics, not the 1997 ABI. Registry capacity is fixed
 * (no allocator) and documented in console.c.
 *
 * Provenance: spec-derived (GPL v2 posture), from console-config.md and console-audit.md.
 */
#ifndef TNP_CONSOLE_H
#define TNP_CONSOLE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ConsoleCvar ConsoleCvar;
typedef void (*ConsoleCmdFn)(int argc, char **argv);
typedef void (*ConsoleChangeFn)(ConsoleCvar *var, void *user);
typedef void (*ConsolePrintFn)(const char *line, void *user);

/* Cvar flags (retail 0x18 flag word; bits used by the dispatcher). */
#define CON_FLAG_CLAMP    0x1u   /* numeric writes clamp to [min,max] */
#define CON_FLAG_ARCHIVE  0x2u   /* kept in userdef.cfg (config/userdef.h) */
#define CON_FLAG_USER_RO  0x4u   /* rejected for human/console+command-line writes */

/* Command flags. */
#define CON_CMD_FRAME     0x1u   /* only executes in the frame-command phase */

#define CON_MAX_COMMANDS  192
#define CON_MAX_CVARS     384
#define CON_MAX_ARGS      32
#define CON_MAX_FRAME_CMDS 128
#define CON_NAME_MAX      64
#define CON_STRING_MAX    256

void Console_Init(void);
void Console_Shutdown(void);

/* Output sink. `user` is passed through; the callback must not retain `line`. */
void Console_SetPrint(ConsolePrintFn fn, void *user);

/* Registration. Returns 1 on success, 0 on bad input/duplicate/full. */
int  Console_AddCommand(const char *name, ConsoleCmdFn fn, unsigned flags);
ConsoleCvar *Console_AddVariable(const char *name, float def, float min,
                                 float max, unsigned flags,
                                 ConsoleChangeFn cb, void *user);
ConsoleCvar *Console_AddStringVariable(const char *name, const char *def,
                                       unsigned flags, ConsoleChangeFn cb,
                                       void *user);

/* Lookup (case-insensitive). The two registries share one namespace, so a
 * registered name belongs to exactly one of them. */
int          Console_FindCommand(const char *name);   /* index or -1 */
ConsoleCvar *Console_FindVariable(const char *name);
ConsoleCvar *Console_CvarAt(int index);               /* NULL past the end */
int          Console_CommandCount(void);
int          Console_CvarCount(void);
const char  *Console_CommandName(int index);
const char  *Console_CvarName(int index);

/* Typed access/setters. The setters clamp (CON_FLAG_CLAMP) and call the
 * registration callback, matching CON_SetVariableValue/String. Console_SetString
 * is the raw setter: the empty -> "Default" fallback is dispatcher-only
 * (CON_ExecuteCommand), as in retail. */
float       Console_CvarValue(const ConsoleCvar *var);
const char *Console_CvarString(const ConsoleCvar *var);
int         Console_CvarIsString(const ConsoleCvar *var);
unsigned    Console_CvarFlags(const ConsoleCvar *var);

float       Console_GetFloat(const char *name, float fallback);
const char *Console_GetString(const char *name, const char *fallback);
int         Console_GetInt(const char *name, int fallback);
int         Console_SetFloat(ConsoleCvar *var, float value);
int         Console_SetString(ConsoleCvar *var, const char *value);

/* Dispatcher entry points. `from_user` is retail's human-write gate
 * (DAT_00527fc8): console Enter and `+cmd` set it; config/net/pcode do not. */
int  Console_Execute(const char *line, int from_user);
void Console_StuffCmd(const char *cmds, int from_user);
void Console_RunFrameCommands(void);

/* Built-in testable helpers. */
void Console_Echo(int argc, char **argv);       /* joins args with spaces     */
void Console_Help(int argc, char **argv);       /* lists commands and cvars   */

/* ---- exec / config-file loader (console-config.md §4, §6, §7) -----------
 *
 * The retail `exec` (0x42cdd0) pushes the file onto the scanner stack and feeds
 * each line back through the command parser. This lane owns the loader core but
 * does no file I/O: the engine installs a reader seam that fills a buffer with
 * the named file's bytes. The loader applies the config-file comment/line rules
 * and hands each command line to Console_StuffCmd, so `;`/`wait` semantics stay
 * consistent with the rest of the console.
 *
 * Comment rules (the §7.4 callout — the top port-bug source): in an exec script
 * the scanner treats ';' as a comment to end of line, and §6.2 records '#' as a
 * comment too. Both are stripped here (outside quotes) BEFORE the line reaches
 * Console_StuffCmd, so a config ';' is a comment, NOT the command separator that
 * a C-string Console_StuffCmd call uses. Commands are one per line (§6.2).
 *
 * Bounded policy: one fixed buffer that nested scripts share (CON_EXEC_BUF_MAX), a per-line
 * cap (CON_EXEC_LINE_MAX, overlong lines are reported and skipped), and a script
 * stack depth cap (CON_EXEC_MAX_DEPTH = SCRIPTSTACKSIZE, §7.1) that guards
 * recursive `exec`. */
#define CON_EXEC_MAX_DEPTH 32   /* SCRIPTSTACKSIZE, console-config.md §7.1 */
#define CON_EXEC_BUF_MAX   131072 /* all running scripts together          */
#define CON_EXEC_LINE_MAX  512  /* per-line cap, matches StuffCmd's segment */

/* Reader seam: fill `out` (NUL-terminated) with up to `cap` bytes of `path` and
 * return the byte count, or -1 when the file cannot be read. `user` is passed
 * through. The lane performs no file I/O itself. */
typedef int (*ConsoleExecReadFn)(const char *path, char *out, size_t cap,
                                 void *user);
void Console_SetExecReader(ConsoleExecReadFn fn, void *user);

/* `exec <file>` handler (console-config.md §4). Register with
 * Console_AddCommand("exec", Console_Exec, 0). With no reader installed it
 * prints "Unable to EXEC <file>" and does nothing. */
void Console_Exec(int argc, char **argv);
/* Run a script held in memory, line by line. `text` is written to. */
void Console_RunScript(char *text);

#ifdef __cplusplus
}
#endif

#endif /* TNP_CONSOLE_H */
