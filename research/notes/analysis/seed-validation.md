# Seed validation — anchors from accelerators.md / recomp-findings.md

**Target:** canonical retail `tnp.exe` (`1b67aba5…af92b`). **Date:** 2026-11-29.
Each anchor decompiled via `retrokit show` (or capstone where the decompiler failed) and judged against recomp's claim.

## Verdicts

| # | Anchor (brief) | recomp claim | Our verdict | Confidence |
|---|---|---|---|---|
| 1 | `main` = `0x4B0920` | `global_aliases.sci:1` `loc_4B0920,main_` | **CONFIRMED as PE entry point = MSVC CRT startup (`WinMainCRTStartup`)**, not the user `main`/`WinMain`. Real game entry = `FUN_0047f7a0`. | confirmed |
| 2 | video-mode chooser = `0x444021..0x44405F` | `WinApi-game-impl.c:77-92` | **CONFIRMED** — `FUN_00443fc0` enumerates display modes and filters resolutions. | confirmed |
| 3 | CRT `acos` = `0x4AE780` | `instruction_flags.sci:4` | **CONFIRMED as MSVC CRT math** (acos entry thunk). | confirmed (CRT math); probable (acos label) |
| 4 | CRT `asin` = `0x4AED8D` | `instruction_flags.sci:4` | **CONFIRMED as MSVC CRT math** (asin: `fpatan(x,√(1−x²))`). | confirmed (CRT math); probable (asin label) |
| 5 | bot-sight caller = `0x4AF60C` | `instruction_flags.sci:5-6` "caller reading ZF (bots' sight test)" | **REJECTED as engine bot-sight code** — `0x4AF60C` lies inside a **CRT math routine** (log/log10 family). The engine bot-sight loop is the *caller* of the trig routines, not this address. | confirmed (address is CRT math) |
| 6 | 1295-entry code-start map | `fixup_interpret_as_code.sci` | **CONFIRMED usable** — 1185/1294 (91.6 %) already have a function; 105 uncovered (see coverage.md). | confirmed |

## Evidence

### 1. `main` / entry — `FUN_004b0920` (Ghidra name `entry`), size 372
Body: SEH frame setup (`*unaff_FS_OFFSET = &local_14`), `GetVersion()` (stores version bytes), `__amsg_exit(0x1c)` on failure, `GetCommandLineA()`, command-line quote parsing, `GetStartupInfoA(&STARTUPINFOA)`, `GetModuleHandleA(0)`, then `FUN_0047f7a0(hModule)` whose result is passed to `FUN_004ad930` (exit). This is the textbook MSVC `WinMainCRTStartup` (GUI subsystem app). The EP RVA `0x000B0920` was independently read from the PE header (toolchain.md §5), so `0x4B0920 == EP` is confirmed.
**Refinement:** recomp's `main_` label is the CRT startup stub. The **actual game entry** is `FUN_0047f7a0` (called with the module handle; return value → exit) — proposed name `WinMain` (G).

### 2. Video-mode chooser — `FUN_00443fc0` (anchor is +0x61 into it), size 292
Loop over `DAT_006c0e68` modes: `FUN_0047e5f0(i, name, &flags)` then `FUN_0047e610(i, &w, &h)`; keeps modes where `w ∈ {0x140=320, 0x280=640, 800}` and `h ∈ {200, 400, 0x1e0=480, 600}` (with flag `&2` gating 800×600), copies the mode name into a 58-byte (`0x3a`) stride array at `param_1+0x2c`, and formats `"VID_SETMODE %d"`. This is exactly a DirectDraw-style mode enumerator/chooser. **Confirmed.** Proposed name `VID_EnumModes` (G — name constructed; behaviour confirmed).

### 3. `acos` — `FUN_004ae780`, size 20
Thin wrapper: takes `float10 in_ST0`, calls `FUN_004b5b18` then `FUN_004ae79d`. 15 callers. Classic MSVC CRT math entry (double-in/out, FPU stack). CRT math confirmed; the specific `acos` label is recomp's (same binary) → probable.

### 4. `asin` — `FUN_004aed8d`, size 174
Uses `fpatan(in_ST0, SQRT((1−in_ST0)*(1+in_ST0)))` = `atan(x/√(1−x²))` = **asin identity**; checks FPU control word `0x27f`, calls `__math_exit` / `__startOneArgErrorHandling`, reads `DAT_0069860c` (CRT math error flag). Unambiguously MSVC CRT `asin`. CRT math confirmed; label probable.

### 5. bot-sight caller — `0x4AF60C` inside `FUN_004af5e2` (size 467)
Ghidra decompile **fails** ("Overlapping input varnodes"), so disassembled with capstone:
```
0x4af5e6  fnstcw word [esp] ; cmp word [esp],0x27f   ; FPU control word (CRT math prologue)
0x4af5f6  and ecx,0x7ff00000 ; cmp ecx,0x7ff00000    ; exponent mask = NaN/Inf test
0x4af60c  call 0x4b5ad5        ; <== anchor
0x4af611  je   0x4af6a5        ; <== reads ZF set by the call
0x4af62f  fyl2x                ; log2 — this is a log/log10 CRT routine
0x4af631  call 0x4b5a90
```
`fyl2x` + FPU-control-word `0x27f` + exponent-mask NaN checks ⇒ this is a **CRT math library routine (log/log10 family)**, not engine bot code. The recomp `instruction_flags.sci` flag on `0x4AF60C`/`0x4AF611` marks a call whose return flags (ZF) SRW could not model; the "bots' sight test looped forever" note describes the **runtime symptom in the engine caller** (a sight test that calls a trig routine which returns NaN for an out-of-range angle), not this address. **The literal "bot-sight caller = 0x4AF60C" is rejected.** The engine sight code is the caller of the trig routines (`acos` at `0x4ae780`, 15 callers) — a later decompile target.

## recomp code-start map
See coverage.md §2: 1185/1294 (91.6 %) exact function-start match, 4 inside existing functions, 105 uncovered. The map is a high-quality seed source; the 105 uncovered starts are ready-made additional `--entries`.

## Names applied
`notes/names_seeds.csv` → `retrokit names`: **52 functions renamed** (46 V from unique embedded assert/log strings + 6 G anchors/labels incl. `ParseVBMFile`). Verified present in `functions.csv` (e.g. `CAM_Init` 0x414e90, `VP_RenderActor` 0x4907a0, `ParseVBMFile` 0x493f00).
