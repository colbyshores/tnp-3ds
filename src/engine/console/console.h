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
#define CON_FLAG_ARCHIVE  0x2u   /* archive-worthy (bookkeeping only here) */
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

#ifdef __cplusplus
}
#endif

#endif /* TNP_CONSOLE_H */
