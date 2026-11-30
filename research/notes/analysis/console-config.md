# Subsystem 11 — Console, config, parsers

**Anchor:** `CON_` cluster `0x42c360–0x430430`; `SC_` scanner cluster `0x474bf0–0x4753c0`;
`KV_`/`PC_` boundaries (§8, §9 — deliberately **not** re-derived here).
**Binary:** `research/bin/tnp_z_extract/tnp.exe` (image base `0x400000`).
**Decompilation:** read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/` (4104 functions). Line
citations `L<n>` are `tnp_decompiled.c` line numbers in that snapshot.
**Data:** `research/bin/tnp_z_extract/tnp.cfg`, `unpacked/TNP/LAN.CFG`, `unpacked/TNP/text/*`,
`unpacked/TNP/fonts/scifnt.sfd`, `unpacked/TNP/console.sfd`.
**Method:** read-only decompilation + scratch Python under `/tmp/kilo/tnp11/` (function index with
size/caller/callee census, string→function attribution, PE VA↔file-offset mapper, cvar/callback
cross-referencer). No game data, vault, or Ghidra workspace was mutated. **No names were applied.**

Upstream notes this builds on and does **not** repeat:
[`analysis/module-map.md`](module-map.md) (establishes the `CON_` prefix),
[`analysis/subsystem-inventory.md`](subsystem-inventory.md),
[`analysis/netcode.md`](netcode.md) (netgame cvars, `MSG_*` cluster at `0x42b6e0–0x42c100`),
[`analysis/map-geometry.md`](map-geometry.md) §6 (world-actor key/value access — `KV_`),
[`analysis/zone-allocator.md`](zone-allocator.md) (tags `concmds`, `conoutput`, `framecmd`),
[`analysis/resource-layer.md`](resource-layer.md) (`DISK_AllocLoad`, the search path this subsystem
consumes but does not own),
[`verification/textures-audit.md`](../verification/textures-audit.md) C6b (`vp_ambientlight`).
Where this note contradicts an earlier one, §12 lists the correction.

---

## 0. Headline findings

1. **Two registries, one namespace.** Commands (`DAT_00527fc0`, 0x14-byte records) and console
   variables (`DAT_006da364`, 0x24-byte records) are separate singly-linked lists but are looked up
   **together** by `CON_FindCommandOrVariable` `0x42fdf0`. A bare word typed at the console is a
   command if it matches a command record, otherwise a cvar. Command and cvar names therefore
   cannot collide, and `help` prints both lists.
2. **There is no single cvar write funnel — corrected by `verification/console-audit.md`.**
   `CON_SetVariableValue` `0x42fbb0` / `CON_SetVariableString` `0x42fc70` apply min/max clamping and invoke
   the change callback, but **`CON_ExecuteCommand` writes `+0x0c` and `+0x08` directly and calls the
   callback itself**. The generic `on`/`off`/`tog` toggle, the `+` / `+%%var` increment forms, and the
   user-read-only gate all live in the dispatcher, not in the funnel. A port that routes every write through
   the two setters will silently lose the dispatcher's behaviour. There are **17** callback registrations in the whole binary (§5.1) — the engine's
   entire "cvar with a side effect" surface is 17 functions, and 12 of them are audio or video.
3. **`wait` is a frame barrier, and it is the deferral mechanism for level-change commands.**
   `CON_StuffCmd` `0x42ed10` splits on `;`, and when it meets the token `wait` it copies the
   remainder into a **128-slot ring** at `DAT_00527bc0`. `CON_RunFrameCommands` `0x4302e0` drains
   the ring in the safe phase and sets `DAT_00527bb8 = 1`. Commands registered with flag bit 0
   **only execute while that flag is set** — so `map` typed at the console is silently re-queued to the
   next frame rather than run inside the renderer. **Corrected by `verification/console-audit.md`: there are
   25 bit-0 commands, not 7.** The draft's list is the boot-registered subset; the full set also includes
   `edict_disconnect`, `WARPTO`, `reload`, `quicksave`, `quickload`, the `snd_*` family, `blackandwhite`,
   `flushcache` and the `vp_*` commands. A port that defers only seven commands re-enters the renderer on
   eighteen others.
4. **The console is a 256 × 64 character ring, not a line list.** `CON_Init` `0x42c360`
   `MM_Malloc(0x4000,"conoutput")` = 16384 B = 256 rows × 64 columns, with a separate 32 × 256 B
   input-history ring. Wrap is at 63 columns (`0x3f`), and control bytes `<= 0x1f` are dropped on
   write. Line width in characters is derived from screen width at runtime (`DAT_004eff14`).
5. **The script scanner is Quake-lineage, but the "verbatim Quake `script.c`" claim is refuted** —
   **Quake 1 has no `script.c`**, so the derivation as stated cannot be checked out. The four strings are
   real, but **three of the four are family-shared** across 2–5 functions (`"Script error, …"` is used by
   `SC_ExpectString/ExpectToken/ExpectInteger/ExpectFloat`; `"SC_ call before SC_Open()."` by
   `SC_GetToken/SC_GetFloat/SC_ExpectFloat`; `"SC_GetFloat: …"` by both `SC_GetFloat` and
   `SC_ExpectFloat`). A shared string names at most one function, so only **`SC_GetNumber` and
   `SC_GetFloat`** earn `V`; the rest of the family is `G`. It is a **file/script tokeniser** and is a completely
   separate mechanism from the console command parser (§7 vs §2).
6. **`SC_` and `PC_` are unrelated.** `SC_` tokenises text files (`*.cfg`, `*.txt`, `*.vbm` text
   sections). `PC_` is the pcode **VM** (`PC_Interpret` `0x455a40`) and owns `PC_Strings`, which is
   what `KV_StringIdForKey` resolves through. This note covers `SC_` only; §9 states the `PC_`
   boundary so nobody re-derives it.
7. **Config load order is three steps and one of them is conditional.** `exec tnp.cfg` →
   `userdef.cfg` **only if it exists** → command-line `+command` arguments. If `userdef.cfg` is
   absent, the engine installs a hard-coded default bind table instead (§6.4).
   **Corrected by the audit: configs are literal-path disk files, not the VPK mount chain.** `exec` calls
   `DISK_AllocLoad(…, 0)`, which **skips `VPK_LookupFile`**, and `userdef.cfg` is a raw `fopen`. The draft's
   claim that all config reads go through `PushScript` → `DISK_AllocLoad` and therefore share the asset
   search path is wrong — a port that mounts configs through the VPK layer will not find them.
   Related: `DAT_00527fc8` (the user-read-only gate) has **three** writers — console Enter, command-line
   `+cmd`, **and config `exec`** — so config files are also subject to the user-read-only restriction.
8. **`vp_ambientlight` is a command, not a cvar** — confirming `textures-audit.md` C6b with the
   registration-site evidence, and adding the query-output string `"vp_ambientlight = %d\n"` that
   the earlier note did not record (§5.2).

---

## 1. The two registries

### 1.1 Record layouts (both derived from the registration bodies, not inferred)

**Command record — 0x14 bytes**, allocated from the `"concmds"` pool in 2000-byte chunks:

| off | field | evidence |
|---|---|---|
| `+0x00` | `char *name` | `*puVar3 = (uint)"clear"` at `L36546`+ |
| `+0x04` | `byte nameLen` | `*(byte *)(puVar3 + 1) = ~(byte)iVar4 - 1` (strlen result) |
| `+0x08` | `void (__cdecl *handler)(int argc, char **argv)` | `puVar3[2] = (uint)FUN_0042cda0` |
| `+0x0c` | `uint flags` | `puVar3[3] = puVar3[3] \| 2` on `if`/`loop`/`createvar`/`destroyvar` |
| `+0x10` | `CmdRecord *next` | `puVar3[4] = (uint)DAT_00527fc0; DAT_00527fc0 = puVar3` |

**Cvar record — 0x24 bytes:**

| off | field | evidence |
|---|---|---|
| `+0x00` | `char *name` | `*param_1 = param_2` in `CON_AddStringVariable` `L40205` |
| `+0x04` | `byte nameLen` | `*(byte *)(param_1 + 1) = ~(byte)iVar3 - 1` |
| `+0x08` | `char *strValue` | `param_1[2] = MM_Malloc(len,"varstring")`; **NULL for numeric cvars** |
| `+0x0c` | `float value` | `puVar3[3] = param_2` in `CON_SetVariableValue` `L40377` |
| `+0x10` | `float min` | set by `CON_ClampVariable` `L40588` |
| `+0x14` | `float max` | set by `CON_ClampVariable` `L40588` |
| `+0x18` | `uint flags` | `param_1[6] = 2` when archive flag set |
| `+0x1c` | `void (__cdecl *onChange)(cvar *)` | `*(undefined4 *)(param_1 + 0x1c) = param_2` `L40192` |
| `+0x20` | `CvarRecord *next` | `puVar3[8]` traversal in every lookup |

The `+0x08 == NULL` test is the **numeric/string discriminator**: `CON_SetVariableValue` refuses to
write `+0x0c` when `+0x08 != 0`, and `CON_SetVariableString` refuses to write `+0x08` when the name
lengths mismatch a command. There is no explicit type field.

### 1.2 Registration and access API

| addr | proposed name | signature | callers |
|---|---|---|---|
| `0x42f810` | `CON_AddCommand` | `(name, handler, flags) -> CmdRecord *` | 26 |
| `0x42f910` | `CON_AddVariable` | `(cvar*, name, float default, archiveFlag)` | 23 |
| `0x42f9e0` | `CON_AddStringVariable` | `(cvar*, name, char* default, archiveFlag)` | 4 |
| `0x42fdb0` | `CON_ClampVariable` *(already named)* | `(cvar*, min, max)` — sets `+0x10/+0x14` and flag bit 0 | 16 |
| `0x42f9d0` | `CON_SetVariableCallback` | `(cvar*, cb)` → `+0x1c` | 10 |
| `0x42fd70` | `CON_SetVariableFlags` | OR into `+0x18` | 4 |
| `0x42fd80` | `CON_ClearVariableFlags` | AND-NOT into `+0x18` | 0 |
| `0x42fd90` | `CON_OrCommandFlags` — **corrected: this ORs command flags at `+0xc` of a *command* record, not float bits of a cvar** | OR into command `+0x0c` | 2 |
| `0x42fda0` | `CON_AndNotCommandFlags` — **corrected, same as above** | AND-NOT command `+0x0c` | 0 |
| `0x42fae0` | `CON_DestroyVariable` | unlink + `MM_Free(strValue)` | 1 |
| `0x42fdf0` | `CON_FindCommandOrVariable` | commands list first, then cvars | 1 |
| `0x42fb60` | `CON_FindVariable` | cvars list only, returns `+0x08` | 6 |
| `0x42fc30` | `CON_VariableString` | `(name) -> char*` or 0 if numeric/absent | 1 |
| `0x42fc70` | `CON_SetVariableString` | 10 |
| `0x42fbb0` | `CON_SetVariableValue` | 12 |
| `0x42c260` | `ClampInt` *(already named, netcode.csv)* | `(v, lo, hi) -> int` | 11 |

`CON_AddCommand` returns the new record specifically so the caller can set flags — `CON_Init` uses
this for `puVar3[3] |= 2` on the four hidden commands, and `FUN_004812e0` uses the third argument
for the seven deferred commands.

### 1.3 Flag semantics

**Command flags** (`+0x0c`):

| bit | meaning | evidence |
|---|---|---|
| 0 (1) | **deferred** — only executes while `DAT_00527bb8` (frame-command phase) is set | `if (((*(byte *)(puVar4 + 3) & 1) == 0) \|\| (DAT_00527bb8 != '\0'))` in `CON_ExecuteCommand` `L39036` |
| 1 (2) | **hidden from tab completion** | `& 2` skip in the completion walk inside `CON_KeyboardInput` `L38304` |

**Cvar flags** (`+0x18`):

| bit | meaning | evidence |
|---|---|---|
| 0 (1) | clamp `+0x0c` to `[+0x10, +0x14]` on write | `if ((*(byte *)(puVar3 + 6) & 1) != 0) { … }` in `CON_SetVariableValue` |
| 1 (2) | **archived** — written to `userdef.cfg` by `CON_WriteConfig` | `param_1[6] = 2` when the 4th arg to `CON_AddVariable`/`CON_AddStringVariable` is non-zero; `& 2` filter in `CON_WriteConfig` `L40658` |
| 2 (4) | **user read-only** — rejected when written from the console keyboard or the command line | `if ((DAT_00527fc8 != '\0') && ((*(byte *)(puVar4 + 6) & 4) != 0))` → `"%s is user read-only.\n"` |
| 3 (8) | engine-written (set together with bit 2) | `CON_SetVariableFlags(&CurrentTime, 0xc)` and the same for `FrameTime` in `FUN_004812e0` `L112743`. **Corrected: bit 3 is set on 6 cvars, not 2.** |
| 4 (`0x10`) | **hidden** — omitted from `help` and tab completion — **missing from the draft's table** | tested at `0x42cb30` (`help`) and `0x42db80` (completion) |
| 5 (`0x20`) | **dynamic convar** — required by `destroyvar`, set by `createvar` (`0x42d5a0:37845 puVar4[6] = 0x20`) — **missing from the draft's table** | tested in `destroyvar` `0x42d740` |

Bit 3 is never tested anywhere in the binary; it is only ever set as `4|8` on the two engine-clock
cvars. Recorded as an open question (§13).

### 1.4 Lookup is length-prefixed

Every lookup compares `nameLen` **before** calling `__strcmpi`, e.g.
`if ((~uVar4 - 1 == (uint)*(byte *)(puVar6 + 1)) && (iVar3 = __strcmpi(*puVar6, param_1), iVar3 == 0))`.
`CON_FindCommandOrVariable` searches commands first, then cvars, so a command always shadows a cvar
of the same name. All comparisons are case-insensitive (`__strcmpi` / `__strnicmp`).

---

## 2. Command execution

### 2.1 `CON_StuffCmd` `0x42ed10` (483 B, 43 callers) — entry point

The only console entry point other than the keyboard path. Behaviour:

1. `NULL` → `Sys_Error("CON_StuffCmd:  NULL cmd\n")`.
2. Walks the string, tracking a quote flag (`*param_1 == '\"'`), and splits on `;` **only outside
   quotes**.
3. Each segment is handed to `CON_ExecuteCommand` `0x42e570`.
4. If a segment is exactly `wait` (case-insensitive), everything **after** it is copied with
   `MM_Malloc(len,"framecmd")` into the next free slot of the ring at `DAT_00527bc0` and execution
   of the current string stops.

Fatal conditions in this function: `"AddFrameCommand:  Frame command isn\'t NULL.\n"` (slot reuse)
and `"AddFrameCommand:  Too many frame commands.\n"` (ring full).

### 2.2 Frame-command ring

| item | value |
|---|---|
| slots | `DAT_00527bc0` … `DAT_00527dc0` = 0x200 B = **128** `char *` slots |
| write index | `DAT_00525bb4` |
| read index | `DAT_005259ec` |
| drain | `CON_RunFrameCommands` `0x4302e0`: sets `DAT_00527bb8 = 1`, loops read→write, `CON_StuffCmd(slot,0)`, `MM_Free(slot)` |
| guard | `"CON_RunFrameCommands:  NULL Frame command.\n"` |

`DAT_00527bb8` is written in exactly three functions (`CON_Init`, `CON_ExecuteCommand`,
`CON_RunFrameCommands`), which is what pins its meaning as "frame-command phase".

### 2.3 `CON_ExecuteCommand` `0x42e570` (1867 B, 2 callers)

The dispatcher. Order of operations, all from the body at `L39036`:

1. **Length guard** — over-long line → `"string too LONG!\n%s\n"`.
2. **Argument split** into a `char *argv[]` local (`local_3d4`), quote-aware (`cVar2 == '\"'`).
3. **`%%name` substitution** — **corrected by the audit: the sigil is `%%`, not `$`** (disassembly
   `0x42e6e8`/`0x42e6ed` compare against `0x25`, i.e. `'%'`). A token beginning with `%%` is resolved
   against the cvar list; numeric cvars are formatted with `"%.3f"`, string cvars copied directly; miss
   → `"Unknown variable \"%s\"\n"`. This is why `exec` scripts can parameterise commands.
4. **Deferred-command gate** (§1.3 bit 0).
5. **Command hit** → `handler(argc, argv)`.
6. **Cvar hit**, in this order:
   - no argument → **query**: `"%s = %s\n"` (string), `"%s = %g [%.2f, %.2f]\n"` (clamped numeric —
     the range is echoed), `"%s = %g\n"` (unclamped numeric).
   - `DAT_00527fc8` set **and** flag bit 2 → `"%s is user read-only.\n"`.
   - argument is `on` / `off` / `tog` (`0x4f03d8` / `0x4f03d4` / `0x4f03d0`) → **toggle**: `tog`
     flips the current value. This is a generic cvar feature, not per-cvar.
   - string cvar → `MM_Malloc(n+1,"varstring")` then copy.
   - numeric cvar → parse, clamp if flag bit 0, then **invoke the `+0x1c` callback**.
7. **Miss** → `"Unknown command:  %s\n"`.

`DAT_00527fc8` ("this came from a human") is set to 1 around exactly two call sites: the Enter key
in `CON_KeyboardInput` and the command-line `+cmd` walker `CON_ExecCommandLineCommands`. Everything
else — config `exec`, netcode, pcode prims, `CON_StuffCmd` from C — leaves it 0 and can therefore
write user read-only cvars.

### 2.4 `wait` semantics, concretely

`CON_StuffCmd("echo a; wait; echo b", 0)` prints `a` immediately and queues `echo b` for the next
`CON_RunFrameCommands`. Because deferred commands only run in that phase,
`CON_StuffCmd("map e1; echo loaded")` defers **both** tokens: `map` is gated out of the immediate
pass and the whole remainder lands in the ring.

---

## 3. Console UI model

### 3.1 Scrollback

| item | value | evidence |
|---|---|---|
| buffer | `DAT_00527fc4` = `MM_Malloc(0x4000,"conoutput")` | `CON_Init` `L36546` |
| geometry | **256 rows × 64 columns** (row stride 0x40, 0x4000 total) | row index masked `& 0xff`, column capped at `0x3f` in `CON_PrintRaw` `L39633` |
| bottom row | `DAT_00525b20` | |
| write column | `DAT_00525b24` | reset to 0 on `\n` or at 63 |
| first visible row | `DAT_00525b08` | |
| chars per drawn line | `DAT_004eff14` | `CON_ComputeLineWidth` `0x42ca10`: `(screenWidth + …)/8 - 1` |
| echo file | `DAT_00525b28` | `fopen("conout.txt","wt+")` only when `-conecho` is on the command line; failure is **fatal**: `"CON_Init:  Unable to open console echo file.\n"` |

`CON_Printf` `0x42f020` (197 callers) — **renamed from `Con_Printf` per the console audit; see
`names/DEDUP.md`** — vsprintf-formats into a 512-byte buffer then calls
`CON_PrintRaw`. `CON_PrintRaw` `0x42ef50` (16 callers) is the raw variant and is also the one that
mirrors to the echo file (`FUN_004aead0` + `FUN_004aef70`). **Both drop every byte `<= 0x1f` except
`\n`**, which is why colour/control escapes never reach the scrollback.

There is **no verbosity gate** on `CON_Printf`. The `verbose` cvar registered by `CON_Init`
(`DAT_006da3c0`, default 0, not archived) is never read anywhere in the binary — see §13.

### 3.2 Input line and history

| item | value |
|---|---|
| history ring | `DAT_00525bb8`, **32 entries × 256 B** (0x2000 B) |
| history write index | `DAT_00525afc` |
| history read cursor | `DAT_00525b0c` |
| column | `DAT_00525af8` |
| prompt | `'>'` (0x3e) forced into column 0 of the active line |

`CON_KeyboardInput` `0x42db80` (1691 B, 2 callers) is a `switch` on the engine key code:

| key | case | action |
|---|---|---|
| `` ` `` / `~` | `0x60` / `0x7e` | toggle console (`DAT_006da170` gate) |
| Enter | `0xd` | echo the line, set `DAT_00527fc8 = 1`, `CON_StuffCmd(line,0)`, clear flag, advance history, reset line to `>` |
| Escape | `0x1b` | close console |
| Backspace | `0x7f`, `0xac` | delete char (no-op while console is open) |
| ← / → | `0xad` / `0xae` | cursor move |
| ↑ / ↓ | `0xaf` | history recall, copies a history row into the active row and recomputes the column |
| Tab | `9` | completion (§3.3) |
| paste | `0xc2` | `CON_InsertText` `0x42e3b0` with `DAT_00527fd0` |
| PageUp | `199` | scroll `DAT_00525b08` back by the page height |

### 3.3 Tab completion

`CON_CompleteToken` `0x42e320` (144 B) is the matcher: `__strnicmp(prefix, candidate, len)` and, on
a hit that is not already the exact name, it splices the remainder of the candidate into the input
line and updates `DAT_00525af8`. The caller walks **both** registries and skips entries with command
flag bit 1 or cvar flag bit 4 — which is exactly why `if`, `loop`, `createvar`, and `destroyvar` are
registered with `|= 2`. `DAT_00527fcc` marks "completion in progress".

### 3.4 Slide animation and drawing

`CON_Animate` `0x42f110` (429 B, 1 caller):

- `_DAT_005259f0` = current slide height in pixels.
- `DAT_006da18c` = `con_bottomy` value, clamped to **[8, 200]** every frame.
- Rate = `con_speed` (`_DAT_006da34c`, default 300) × `DAT_006bc684` (frame time).
- Auto-scroll: `_DAT_00525b1c` counts down from `-10.0` at `20 × frametime`; `_DAT_00525b18` is a
  1.75 s timer that advances `DAT_00525b08` by one row when it expires.
- `_DAT_006da30c` = `con_toplines` (default 4) keeps a minimum number of lines above the prompt.

`CON_Draw` `0x42f320` (1015 B, 1 caller) draws the background `console.sfd` (`DAT_006da168`) with
the `fonts\scifnt.sfd` font (`DAT_006da264`), honouring `con_color`, `con_texture`,
`con_promptcolor`, and `con_promptrate` (blink rate, `_DAT_006da40c`).
`CON_BlinkCursor` `0x42f720` picks the cursor glyph `0xb` / `0x8b` / `0x4b` on a 0.04 s boundary.

`CON_Open` `0x42f2c0`, `CON_OpenInGame` `0x42db00`, `CON_Close` `0x42f2f0`,
`CON_CloseKeepScroll` `0x42db40`, `CON_IsSlidingOpen` `0x42c9d0`, `CON_IsFullyOpen` `0x42c9f0`.

### 3.5 Modal text entry (separate from the console)

`CON_OpenTextEntry` `0x430370` (117 B, **16 callers**) is the in-game text prompt (join address,
player name, etc.). It copies the prompt into `DAT_00525b30`, sets `DAT_006da171` (text-entry mode),
stores the completion callback in `DAT_00525bb0`, and forces `_DAT_005259f4 = 0` so the console
slide is suppressed while the prompt is up. `CON_CancelTextEntry` `0x4303f0` clears it.
`CON_SetTextCallback` `0x430420` installs the alternate text sink `DAT_00525b10`, invoked by
`CON_DispatchTextCallback` `0x42db60`.

---

## 4. Built-in commands

All registered in `CON_Init` `0x42c360` unless noted. `hidden` = flag bit 1 (excluded from tab
completion); `deferred` = flag bit 0 (frame-phase only).

| command | handler | size | notes |
|---|---|---|---|
| `clear` | `0x42cda0` | 48 | resets the scrollback row/column counters |
| `help` | `0x42cb30` | 619 | prints `"======== CONSOLE COMMANDS ========\n"` then `"======== CONSOLE VARIABLES ========\n"`; cvars shown as `"    %s (%g)\n"` or `"    %s (%s)\n"` |
| `exec` | `0x42cdd0` | 334 | `PushScript(file,0)` then tokenises; `"Unable to EXEC %s\n"`, `"    usage:  EXEC <filename>\n"` |
| `echo` | `0x42cf20` | 313 | re-prints its arguments verbatim |
| `alias` | `0x42d8c0` | 344 | table at `DAT_00527dc0`, **64 entries × 8 B** `{name,command}`, count `DAT_00525b04`; tags `"aliasname"` / `"alias"`; `"Max Number of ALIASES reached.\n"` |
| `aliaslist` | `0x42da20` | 80 | `"\nALIAS LIST\n===========================\n"` + `"   %s:  %s\n"` |
| `if` | `0x42d060` | 996 | `IF (expr) (rel) (exp) (commands)`; relations `== != > < >= <=`; **equality margin 0.0001** (`"Relations have a 0.0001 margin of equality\n"`); hidden |
| `loop` | `0x42d450` | 321 | `LOOP (expr) (commands)`; hidden |
| `createvar` | `0x42d5a0` | 409 | runtime cvars, tags `"varname"` / `"varstring"`; `"%s already exists\n"`; hidden |
| `destroyvar` | `0x42d740` | 258 | `"%s is not a dynamic convar\n"`; hidden |
| `con_toggle` | `0x42da70` | 93 | |
| `con_off` | `0x42dad0` | 37 | |
| `endingflics` | `0x42d850` | 112 | `usage:  endingflics <magicword> <flicsequence>`; `"invalid flic sequence\n"`; tag `"wsb"` |
| `sendsound` | `0x42c350` | 1 | registered by `0x42c330`; **empty stub** |
| `quit` | `0x481b80` | | registered by `FUN_004812e0` |
| `disconnect` | `0x4819f0` | | `FUN_004812e0` |
| `version` | `0x481ba0` | | `FUN_004812e0` |
| `restart` | `0x481a40` | | `FUN_004812e0`, **deferred** |
| `map` | `0x4815e0` | | `FUN_004812e0`, **deferred** |
| `serve` | `0x481700` | | `FUN_004812e0`, **deferred** |
| `listen` | `0x481820` | | `FUN_004812e0`, **deferred** |
| `join` | `0x481960` | | `FUN_004812e0`, **deferred** |
| `forcedisconnect` | `0x481270` | | `FUN_004812e0`, **deferred** |
| `screenshot` | `0x43e280` | | `FUN_004812e0`, **deferred** |

`CON_Init` also registers the console's own cvars:

| cvar | default | clamp | archived |
|---|---|---|---|
| `system1` | 1.0 | — | no |
| `system2` | 2.0 | — | no |
| `con_speed` | 300 | — | no |
| `con_color` | 255 | 0 … 255 | no |
| `con_promptcolor` | 28 | 0 … 255 | no |
| `con_promptrate` | 0.2 | 0.01 … 5 | no |
| `con_texture` | 1.5 | 0 … 100 | no |
| `con_bottomy` | 200 | clamped at runtime to [8,200] | no |
| `con_toplines` | 4 | — | no |
| `verbose` | 0 | — | no |

Total cvar-registration sites in the binary: **160** (`CON_AddVariable` + `CON_AddStringVariable`
call sites resolved by name).

---

## 5. Cvar side effects

### 5.1 The complete callback census — 17 registrations

`CON_SetVariableCallback` (`0x42f9d0`) has 10 call sites, but several register more than one cvar;
resolving every `&DAT_…` argument against the registration sites gives **17** distinct cvars with
callbacks. This is the whole side-effect surface.

| cvar | default | callback | side effect |
|---|---|---|---|
| `bandwidth` | — | `0x418bd0` | if no client: `"No effect without client\n"`; else builds a `MSG_WF` net message (`0x42b6c0`/`0x42b7f0`) and sends it |
| `sb_speed` | — | `0x41cae0` | **Corrected by `menu-ui.md`: `sb_` is statbar, not sound buffer.** The nine objects are the nine statbar overlays that `0x41c1e0` creates via `OVL_Create` with `statbar\*.sfd` graphics, and `FUN_0044d480` writes overlay fields `+0x20`/`+0x24` — not sound buffers. The trap was `MM_Malloc(…,"notebuffer")` / `"talkbuffer"` in the same init function. The semantics of `+0x20`/`+0x24` remain open. |
| `name` | `"Slade"` | `0x448c90` | empty → reset to `"Slade"`; broadcasts the new name to the session (`MSG_WSTR`) |
| `hostname` | `"UNNAMED"` | `0x448d70` | broadcasts the new server name to every connected client |
| `team` | — | `0x44dff0` | `netgame_clampteam`, then re-derives `teamname` and `teamcolor` from the team table and broadcasts |
| `teamcolor` | — | `0x44e100` | maps team index → colour constant (`250.0`/`238.0`/`143.0`/`254.0`) and broadcasts |
| `teamname` | `"Muties"` | `0x44e100` | same callback as `teamcolor` |
| `snd_active` | — | `0x476120` | `FUN_00476090(value)` — audio device enable/disable |
| `sv_cameraLerp` | — | `0x478310` | not a server: `"Not Available\n"` **and forces the value back** (0 or 1); else sets/clears flag bit 1 on every client record |
| `GAMMA` | — | `0x4822f0` | stores into `DAT_006bc5ec`, calls `FUN_00482350` (palette rebuild) |
| `BRIGHTNESS` | — | `0x482310` | `DAT_006bc5f0` + palette rebuild |
| `CONTRAST` | — | `0x482330` | `DAT_006bc5f4` + palette rebuild |
| `cd_volume` | — | `0x4a2e90` | `auxSetVolume(device, v * 0x10001)` (legacy mixer) |
| `cd_active` | — | `0x4a2c90` | MCI `MCI_OPEN`/`MCI_STOP` sequence; errors via `mciGetErrorStringA` → `Sys_Log("MCI: %s\n")` |
| `snd_volume` | — | `0x4a7040` | `IDirectSoundBuffer_SetVolume`; failure → `"DS: Unable to set volume in primary\n"` |
| `midi_volume` | — | `0x4a85f0` | `midiOutShortMsg` CC#123 volume-broadcast to all MIDI channels; errors enumerated per `MMSYSERR` |
| `midi_active` | — | `MID_PlayCurrent` | restarts the current MIDI track |

Two behaviours worth carrying into the port:

- **A callback may veto its own cvar.** `sv_cameraLerp`'s callback writes `+0x0c` back to 0 or 1
  when the condition is wrong. The engine does not re-notify, so the value is corrected silently.
- **Callbacks run inside the caller's context**, including inside `exec` and inside netcode message
  handlers. There is no queue. `bandwidth` and `team` send network messages synchronously from a
  cvar write.

### 5.2 Side-effecting *commands* that look like cvars

`vp_ambientlight` (`0x4852d0`) is registered through `CON_AddCommand`, **not** `CON_AddVariable`.
It prints `"vp_ambientlight = %d\n"` on a bare query, clamps its argument to 0–255, and invalidates
cached surfaces via `FUN_004a10f0`. `DAT_006b61d0` is a plain global, not a cvar record. This
matches and extends `verification/textures-audit.md` C6b.

The same shape (command + query string + global, no cvar record) is used by the `vp_*` video cvar-like
commands; they are **not** archived to `userdef.cfg` and are **not** clamped by the cvar machinery.

---

## 6. Config files and load order

### 6.1 Boot order — `FUN_004812e0` `0x4812e0` (767 B, the engine init function)

```
DAT_006bc644 = FUN_0043e090("-msg")          // command-line switch probe
FUN_0043e230()
DAT_00691480 = MM_CreateMainZone()           // zone.csv
DAT_006914d4 = VP_InitSurfaceCache()
DAT_00691480 = FUN_0043fe30()
CON_Init()                                   // 0x42c360  <-- registries exist from here
FUN_0042b5a0()                               // MSG layer init (netcode)
FUN_0042c330()                               // registers "sendsound" (stub)
Con_Printf("%.1f MB free memory\n", …)
Con_Printf("%.1f MB surface cache\n", …)
  … register quit/disconnect/version/restart/map/serve/listen/join/forcedisconnect/screenshot
  … register framerate, actorcount, CurrentTime, FrameTime, CameraTilt
FUN_00470c00()  RES_Init                     // resource.csv — mounts packs
FUN_00450e20() … FUN_00481c80()              // 19 subsystem init calls, each registering commands/cvars
FUN_00470090("fonts\\scifnt.sfd", &DAT_006da264)   // console font
DAT_006da168 = RES_FindResource("console.sfd")     // console background
Sys_Log("16:22:21 Sep 17 1997\n")            // __DATE__ __TIME__ build stamp
CON_PrintRaw(" ===== Take No Prisoners =====\n")
Con_Printf("            Version:  %.1f\n", 0)
CON_PrintRaw("          Copyright (C) 1997\n")
CON_PrintRaw("         Raven Software, Inc.\n")
CON_StuffCmd("exec tnp.cfg", 0)              // step 1
FUN_00430270()                               // step 2 — conditional userdef.cfg
FUN_0042ca30()                               // step 3 — command-line +command args
if (FUN_00448100() == 0 && FUN_0043e090("-nointro") == 0) FUN_00416290(0)   // intro
```

**Consequence for the port:** every subsystem's `*_Init` runs **before** any config file is read, so
all cvars exist when `tnp.cfg` is parsed, and no cvar callback can fire during registration. Any
reordering that reads config earlier will silently drop settings.

### 6.2 `tnp.cfg`

Executed unconditionally via `CON_StuffCmd("exec tnp.cfg", 0)`. If `PushScript` fails the console
prints `"Unable to EXEC %s\n"` and execution continues — a missing `tnp.cfg` is **not** fatal.
Contents are ordinary console commands, one per line, `;`-separable, `#`/`;`-commented by the
scanner.

### 6.3 `userdef.cfg` — `FUN_00430270` `0x430270` (110 B, 1 caller)

Builds `"%s\\userdef.cfg"` from the game directory and probes it. If present it is executed with
`"exec %s"`. If **absent**, it calls `FUN_00445150` instead, which installs the built-in defaults
(§6.4). So `userdef.cfg` overrides `tnp.cfg`, and its absence is the only path that installs default
binds.

### 6.4 Built-in default binds — `FUN_00445150` `0x445150`

Walks a static table at `0x4f1660`…`0x4f1c2a`, **stride 0x32 (50 B)** `{bind name, command}`, and
applies each entry. Then three hard-coded mouse binds:

```
mouse1 +attack
mouse2 +forward
mouse3 +jump
```

The same table is also walked against the current bind array (`DAT_006d94a0`) so that a partially
present `userdef.cfg` does not leave a hole.

### 6.5 Command-line `+command` — `CON_ExecCommandLineCommands` `0x42ca30` (243 B, 1 caller)

Scans `argv` (`DAT_006d947c` = argc, `DAT_006d9480` = argv) for arguments beginning with `+`, splices
`+cmd` and its following arguments into one command string, and executes it with `DAT_00527fc8 = 1`
— i.e. **command-line writes are treated as user writes** and are subject to the user read-only
gate.

### 6.6 Config writer — `CON_WriteConfig` `0x42fe70` (1016 B, 1 caller)

Writes `<gamedir>\userdef.cfg` (`"Unable to save userdefs: %s\n"` on failure). Contents, in order:

1. Every cvar with flag bit 1. Numeric cvars as `"%s %g\n"`; string cvars as `"%s \"%s\"\n"` or
   `"%s %s\n"` depending on a comparison against the literal `"name"` (`DAT_004f0590`).
   **Corrected by the audit — the draft had this inverted:** `name` **and** `hostname` are the two quoted
   string cvars, and **all other string cvars are written unquoted**.
   **Write order is binds → mouse/joy/pov → vid → cvars → hostname**, not cvars-first as listed here.
2. Key binds: `"bind %c %s\n"` (character keys) and `"bind %s %s\n"` (named keys).
3. `"mouse%d %s\n"`, `"joy%d %s\n"`, `"pov%d %s\n"` (0x4f0534/0x4f0540/0x4f054c).
4. `"vid_setmodebydesc \"%s\"\n"` (0x4f051c) — the video mode is persisted here, not as a cvar.
5. `"%s %s\n"` for `hostname`.

**Port note:** the writer's output is the *only* authoritative list of what the engine considers
user state. Anything a port wants to persist must be either an archived cvar or added to this list.

### 6.7 Search path

`exec` and the config probes go through `PushScript` → `DISK_AllocLoad` (`resource-layer.md`), so
config files are resolved through the **same mount chain as game assets**: `TNP.VPK`, registry
`PakDirs`, `-game` arguments, `maps.vpk`. There is no separate config search path. `LAN.CFG`
(`unpacked/TNP/LAN.CFG`) is a separate file read by the network-menu code, not by this boot chain.

### 6.8 Text tables — `SC_LoadStringTable` `0x480890` (338 B)

A second, unrelated use of the scanner: reads `<id> "<string>"` pairs into a `char *[501]` table,
each string `MM_Malloc`'d under tag `"string"`. Errors: `"Unable to open %s\n"`,
`"ID out of range [%i]: %s\n"` (valid ids `1 … 0x1f4`), `"ERR: expected string in %s\n"`.
Used for `text\menu.txt` → `DAT_006bc6e0` and `text\pdd.txt` → `DAT_006bee40`.

---

## 7. `SC_` — the script scanner

### 7.1 State

| global | meaning |
|---|---|
| `DAT_0068cf68` | current script name, 128 B |
| `DAT_0068e36c` | script buffer base (`DISK_AllocLoad` result) |
| `DAT_0068e374` | buffer size |
| `DAT_0068e370` | buffer end = base + size |
| `DAT_0068e378` | read cursor |
| `DAT_0068e368` | **script stack index**, max `0x1f` (32) |
| `DAT_0068cfe8` | stack array, **stride 0x9c** (156 B), 32 entries |
| `DAT_0068e580` | "a script is open" |
| `DAT_0068e584` | "skip the next token" |
| `DAT_006c9cc4` | token buffer pointer → `DAT_0068e380`, **512 B** (token capped at 0x1ff) |
| `DAT_006c9ccc` | last integer value |
| `DAT_006c9cd0` | last float value |
| `DAT_006c9cd4` | "keep the surrounding quotes" flag |
| `DAT_006c9cd8` | **line number** |
| `DAT_006c9cc8` | "last token ended a line" |
| `DAT_006c9cc9` | **EOF** flag |

### 7.2 API

| addr | proposed name | evidence |
|---|---|---|
| `0x474bf0` | `PushScript` *(already named)* | pushes the current state (stride 0x9c) and `DISK_AllocLoad`s the new file; fatal `"PushScript:  ScriptStackIndex >= SCRIPTSTACKSIZE\n"` |
| `0x474dd0` | `SC_CloseScriptFile` | `MM_Free`s the buffer and pops the stack |
| `0x474d90` | `SC_ResetScriptFile` | rewinds to the buffer start, line = 1, clears EOF |
| `0x474e90` | `SC_GetToken` | fatal `"SC_ call before SC_Open()."`; `;` = line comment, `"` = quoted, control chars `<= 0x1f` skipped, `\n` increments the line counter |
| `0x4753c0` | `SC_SkipNextToken` | sets `DAT_0068e584`; the next `SC_GetToken` returns success without consuming |
| `0x475050` | `SC_GetString` | clears the quote flag, `SC_GetToken` |
| `0x475060` | `SC_ExpectString` | fatal `"Missing string."` |
| `0x4750a0` | `SC_GetStringKeepQuotes` | gets with quotes stripped, then re-arms the quote flag |
| `0x4750f0` | `SC_ExpectToken` | `"Missing \'%s\'"` |
| `0x4751a0` | `SC_GetNumber` | literal `"SC_GetNumber: Bad numeric constant \"%s\".\nScript %s, Line %d"` |
| `0x475200` | `SC_ExpectInteger` | fatal `"Missing integer."` |
| `0x475290` | `SC_GetFloat` | literal `"SC_GetFloat: Bad numeric constant\n"` |
| `0x475310` | `SC_ExpectFloat` | fatal `"Missing float.\n"` |

### 7.3 Error model

Every fatal scanner error funnels through `Sys_Error` `0x47f190` with the template
`"Script error, \"%s\" line %d: %s"`. **A malformed text file terminates the process** — there is no
recoverable parse error anywhere in this subsystem. The `Get` variants return 0/1 and are the
non-fatal form; the `Expect` variants are the fatal form. A port that wants tolerant config parsing
has to introduce that property; it does not exist here.

### 7.4 Relationship to the console parser

`SC_` and the console parser are **independent tokenisers** that happen to compose: `exec` calls
`PushScript` and then feeds each token it reads back into `CON_StuffCmd`/`CON_ExecuteCommand`. The
console's own `;`/quote splitting (§2.1) is a separate implementation from the scanner's
`SC_GetToken`. Both use `"` for quoting and `;` for comments, but the console treats `;` as a
**command separator** while the scanner treats it as a **comment to end of line**. That difference is
the single most likely source of port bugs: `exec` scripts get comment semantics, `CON_StuffCmd`
strings from C get separator semantics.

---

## 8. `KV_` — boundary, not re-derived

`KV_` is **world-actor key/value access** and is documented in
[`analysis/map-geometry.md`](map-geometry.md) §6.1. Nothing in this note re-derives it. The only
console-relevant fact is that `KV_StringIdForKey` resolves its result through the pcode `PC_Strings`
table (§9), so a KV string is a pcode string id, not a `char *` — a distinction `map-geometry.md`
already flags and which is easy to get wrong when adding a console command that reads a worldactor key.

---

## 9. `PC_` — boundary, not re-derived

`PC_` is the **pcode virtual machine** (`PC_Interpret` `0x455a40`, `PC_LoadObject` `0x4546c0`,
234 registered primitives), documented in [`analysis/scripting.md`](scripting.md). It shares no code
with `SC_`. The console↔VM interface is one-directional: pcode primitives such as
`PC_Prim_pcprint`/`PC_Prim_sysprint`/`PC_Prim_stuffCmd` (see `names/scripting.csv`) call into
`Con_Printf`/`Sys_Log`/`CON_StuffCmd`. Nothing in the console calls the VM. The `0x452040`–`0x452280`
prim cluster is the exact boundary and is already claimed by `scripting.csv`.

---

## 10. Shared infrastructure — home-subsystem attribution

These are used by this subsystem but belong elsewhere. They are listed so they are **not** re-proposed
in `names/console.csv`.

| addr | existing name | owner | role here |
|---|---|---|---|
| `0x42f020` | `Con_Printf` | **disputed** — see §12 | console output sink, 197 callers |
| `0x47f190` | `Sys_Error` | entries/boot | fatal sink: formats, sets `DAT_006bc648 = 1`, shutdown, `MessageBoxA(…, 0x50030)`, exit. 123 callers |
| `0x47f210` | `Sys_Log` | entries/boot | non-fatal multi-sink logger (`WriteConsoleA` / `OutputDebugStringA` / file). 133 callers |
| `0x4ae2d0` | CRT `_snprintf` family | CRT | formatting primitive behind `Con_Printf`, 105 callers |
| `0x4af0c0` | CRT `_vsnprintf` family | CRT | va-list variant, 4 callers |
| `0x4af7e0` | `__strcmpi` | CRT | case-insensitive compare, 73 callers |
| `0x4ad110` | `fopen` | CRT | `conout.txt` |
| `0x4acf10` | `fclose` | CRT | `CON_CloseEchoFile` |
| `0x4aead0` / `0x4aef70` | CRT file write/flush | CRT | echo-file mirroring |
| `0x4ae680` / `0x4ae730` | CRT `free` | CRT | scanner buffer release |
| `0x43e510` | CRT `__ftol` | CRT | 399 callers; **already removed from engine CSVs** |
| `0x4aed40` | CRT `rand` | CRT | **already removed from engine CSVs** |
| `0x43e090` | command-line switch probe | boot | `-conecho`, `-msg`, `-nointro` |
| `0x433520` | `DISK_AllocLoad` wrapper | resource | config file reads |
| `0x401310` | `EntityFromIndex` | actor | not used here; listed because it is the 155-caller neighbour |
| `0x447d60` | `NET_DebugLog` | netcode | **1-byte `ret` stub** — the net debug log is compiled out in the retail build |
| `0x430430` | *(unnamed)* | textures | `SURF:sz … flags … hw` surface debug dumper; sits inside the console address range but is a surface tool |

---

## 11. Function inventory (this pass)

Console/config block `0x42c360–0x430430`: **58** functions, of which 5 are netcode (`MSG_R*` at
`0x42c030–0x42c350`), 1 is a surface dumper (`0x430430`), and **52** belong to this subsystem.
Scanner block `0x474bf0–0x4753c0`: **13** functions. Config/boot entry points `0x4812e0`, `0x480890`,
`0x445150`: 3. Total attributed to this pass: **68** functions.

Highest-value unnamed-by-others by caller count: `Con_Printf` (197, already named),
`CON_ExecuteCommand` (2), `CON_KeyboardInput` (2), `CON_StuffCmd` (43, already named),
`CON_AddCommand` (26), `CON_AddVariable` (23), `CON_OpenTextEntry` (16 callers of `0x430370`),
`CON_ClampVariable` (16, already named), `CON_PrintRaw` (16).

**Already applied in the DTM and therefore *not* re-proposed** in `names/console.csv`:
`CON_Init` `0x42c360`, `CON_StuffCmd` `0x42ed10`, `CON_RunFrameCommands` `0x4302e0`,
`CON_ClampVariable` `0x42fdb0`, `PushScript` `0x474bf0`, plus `Con_Printf` `0x42f020`,
`Sys_Error` `0x47f190`, `Sys_Log` `0x47f210`, `ClampInt` `0x42c260`, `NET_DebugLog` `0x447d60`,
`fopen` `0x4ad110`, `MSG_RI8` `0x42c030` (each claimed by an existing CSV — see §12).

**Proposed:** 69 names in [`names/console.csv`](../names/console.csv) — **63 `V` / 6 `G`**, prefixes
`CON_` (55), `SC_` (13), `VP_` (1). Verified against every other `names/*.csv` for address
collisions: **zero**. The 17 cvar callbacks of §5.1 are deliberately **not** named here — under the
`DEDUP.md` owner-subsystem rule they belong to audio, video, and netcode, and naming them from this
pass would create exactly the cross-CSV conflict that pass exists to prevent.

---

## 12. Corrections to earlier notes

| # | note | claim | correction | confidence |
|---|---|---|---|---|
| C1 | `analysis/textures.md` | `vp_ambientlight` is a **cvar** | It is a **command** registered via `CON_AddCommand` `0x42f810` (handler `0x4852d0`), with query string `"vp_ambientlight = %d\n"`. `DAT_006b61d0` is a plain global. Already independently found by `verification/textures-audit.md` C6b; this pass adds the query string and the 0–255 clamp + `FUN_004a10f0` surface invalidation. | **R** |
| C2 | `analysis/textures.md` | `vp_ambientlight` is clamped by `CON_ClampVariable` | `CON_ClampVariable` only applies to cvar records (flag bit 0 on a `+0x10/+0x14` pair). The clamp here is an inline integer clamp in the command handler. | **R** |
| C3 | `names/*.csv` | `0x42f020` carries `Con_Printf` **and** `SUPERSEDED_CON_DPrintf` | Both rows are the same function. `Con_Printf` is correct and live. **Naming inconsistency to resolve:** the spec's recovered prefix is `CON_` (§2.1.5) and every other name in this block uses `CON_`, but `Con_Printf` is already applied in the DTM. Recommend a later dedup pass normalise it to `CON_Printf`; this pass does **not** re-propose the address. | **V** |
| C4 | `names/netcode.csv` | `0x447d60` = `NET_DebugLog` | Confirmed, and worth recording: the body is a **single `ret`** (1 byte). The net debug log is compiled out of the retail build, so any port-side logging that expects it to emit is wrong. | **V** |
| C5 | `analysis/netcode.md` | `FUN_0047f190` / `FUN_0047f210` are the error sinks | Confirmed; they are now named `Sys_Error` / `Sys_Log` in the DTM. No change, recorded so this note's use of the new names is traceable. | **V** |
| C6 | `analysis/subsystem-inventory.md` | `concmds` is a console **command** | `concmds` (`0x4f0034`) is the `MM_Malloc` **tag** for the command-record arena (2000-byte chunks), not a command name. The command at `0x4f002c` is `help`. | **V** |

---

## 13. Open questions / next steps

1. **`verbose` is dead.** Registered by `CON_Init` (`DAT_006da3c0`, default 0, not archived) and
   never read — no direct global reference, and no `CON_FindVariable`/`CON_VariableValue` call site
   passes `"verbose"`. Either it was a developer-level print gate that was removed, or it is read
   from a build configuration not present in the retail binary. Needs a decision: drop it in the port
   or re-implement it as a `Con_DPrintf` gate.
2. **Cvar flag bit 3 is never tested.** Only ever set as `4|8` on `CurrentTime` and `FrameTime`. It
   may be a "engine-owned / read-only from scripts" marker that the pcode primitive layer was meant
   to check but does not.
3. **`CON_OrVariableValueBits` / `CON_AndNotVariableValueBits`** (`0x42fd90` / `0x42fda0`) write into
   the **float** field `+0x0c` as bitmasks. Two callers, both unresolved. Either these are integer
   cvars stored as float bitfields (lossy above 2^24) or Ghidra's type is wrong and `+0x0c` is a
   union. Needs the two call sites identified.
4. **`SC_SkipNextToken` (`0x4753c0`) has zero callers** in the decompiled view, as do
   `SC_ExpectToken` (`0x4750f0`), `SC_ClearVariableFlags` (`0x42fd80`), and
   `CON_AndNotVariableValueBits` (`0x42fda0`). Zero-caller here means zero *direct* caller — they are
   probably reached through a function-pointer table (pcode primitives or a vtable). Confirm before
   deleting them from the port plan.
5. **`FUN_00448100`** (the intro-seen predicate gating `-nointro`) is not attributed to a subsystem.
6. **`con_texture` range 0…100** with default 1.5 suggests an index into a texture set rather than a
   scalar; the drawing code reads `_DAT_006da380` but the mapping to `console.sfd` frames is not
   traced in this pass.
7. **`endingflics <magicword>`** takes a magic word before the flic sequence — an in-game cheat gate.
   The word comparison is inside `0x42d850` and was not decoded (it is game content, not engine).
8. **`LAN.CFG`** is read by the network-menu path, not by this boot chain. Its parser was not
   located in this pass; it should be attributed when the network-menu cluster is done.
9. **`SC_` cluster completeness.** `0x4753d0` and `0x475420` are small helpers with zero callers and
   decompiled bodies that Ghidra has mangled (unreachable-block warnings). They are probably
   `SC_CompareToken`/`SC_CheckToken` siblings; confirm from the Quake `script.c` shape before naming.
