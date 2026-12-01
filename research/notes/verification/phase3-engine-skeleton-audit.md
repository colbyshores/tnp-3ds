# Phase 3 engine skeleton — adversarial audit

**Reviewer model:** `litellm/deepseek-v4.1-flash` (independent adversarial verifier, GLM unavailable to this session).
**Scope:** `src/engine/` skeleton only. Files read: `engine.h`, `engine_main.c`, `engine_subsystems.c`,
`engine_subsystems.h`, `engine_frame.c`, `engine_frame.h`, `README.md`, `Makefile`, `src/pal/pal.h`,
and `docs/PROJECT-SPEC.md` §2.2 / §3.4. No decompile, no Ghidra, no git.
**Method:** source read + `grep`, `nm -u` on the three objects, `make && ./tnp_engine --frames 3`.

**Posture:** assumed wrong until proven. "Cite in a comment" is treated as a claim, not evidence.

---

## Verdicts per check

### 1. Subsystem order — **P (partial)**

Literal transcription check against §2.2 (spec lines 228–241):

`RES MM MAP R TEX SEQ ENT PC NET AUD CON MNU` — **exactly** the spec's rows 1–12.
`engine_subsystems.c:139-152` (`g_subsystems[]`) is in this order; `engine_subsystems.c:172-177`
iterates `ENGINE_SUBSYSTEM_COUNT-1 .. 0`, so shutdown is strict reverse. Twelve entries, no
missing/extra subsystem. **Correct as a literal transcription.**

But the check asks whether a deviation *proves the table wrong*. Findings:

- **Deviation (b) is the real one, and it is mis-scoped.** §2.2 puts R at row 4 and TEX at row 5,
  yet its own justification for TEX is *"Feeds the renderer"* (spec line 234). A renderer whose
  textures have not been built is not initialised. So §2.2's *order* contradicts §2.2's *stated
  dependency*. The skeleton reproduces that contradiction verbatim and files it as
  "unobservable with stubs" (`engine_subsystems.c:64-66`, `README.md:59-60`). True that it is
  unobservable today, but the delivered artifact is presented as "THE ORDER" (`engine_subsystems.c:4`),
  which is false: it is the *spec-literal* order, not a dependency-correct order. This is not a
  transcription error; it is an inherited spec defect that the skeleton declines to correct.
  The deviation description is accurate; the framing ("the order is the deliverable") overstates it.
- **Deviation (a) is unverified here and actually concedes the table will not match runtime.**
  `engine_subsystems.c:55-63` / `README.md:51-58` claim the binary boots zone-first and `CON_Init`
  before `RES_Init`, citing `research/notes/verification/console-audit.md`. That note is outside the
  allowed read set, so this verifier cannot confirm it. More importantly it is an admission that the
  shipped order is knowingly not the observed boot order — correct for a spec-following skeleton, but
  it means the table cannot be used as evidence of runtime order.
- **Deviation (c)** (device bring-up lump vs per-subsystem init) is a design statement, not an
  ordering claim, and is consistent with the code (stubs own no devices yet). Accurate.
- Minor: the spec anchors are transcribed loosely — §2.2 row 4 lists `VP_RenderActor`/`SetupRenderSprite`/
  `VP_RenderSpriteQuad`/`DR_DrawFont`, not `R_RenderFrame 0x486670`; row 5 lists `VP_BuildTextureCache
  FUN_00493b80`, not `VP_InitSurfaceCache 0x4a0570`; row 2 lists only `MM_MallocFromZone`. These extra
  anchors come from analysis notes and are not wrong, but they are not §2.2's anchors.

### 2. PAL boundary — **U (pass), with one false verification recipe**

| Probe | Result |
|---|---|
| `#include` in `src/engine/**` | only `engine.h`, `engine_frame.h`, `engine_subsystems.h`, `pal.h`. No libc, SDL, Windows, POSIX. |
| Grep for `SDL/windows.h/unistd/fcntl/socket/time.h/fopen/printf/malloc/free/exit/getenv/memcpy/strlen/...` | two hits, both **comments**: `MM_MallocFromZone` (`engine_subsystems.c:22`, `engine_subsystems.h:21`) — the substring "malloc" inside the original function name, not a call. No real hit. |
| `nm -u` on the three engine objects | **only** `Engine_Frame`, `Engine_InitSubsystems`, `Engine_ShutdownSubsystems`, `PAL_Init`, `PAL_Input_Pump`, `PAL_Log`, `PAL_Shutdown`, `PAL_Time_Seconds`, `PAL_Time_Sleep`, `PAL_Video_Update`, `__stack_chk_fail`. No libc, no SDL, no platform symbol. `engine_subsystems.o` has **no** undefined symbols. |
| `./tnp_engine --frames 3` | exit 0, no video/input init, no crash. Confirms the two PAL seams are init-guarded no-ops as claimed (their bodies live in `src/pal/`, out of scope). |

**Boundary is real, not apparent.** Output goes through `PAL_Log`; number formatting is hand-rolled
(`engine_frame.c:96-118`); `argv/argc` are the C runtime entry; `<stddef.h>/<stdint.h>` reach the engine
only transitively through `pal.h` and are ISO freestanding headers, not platform APIs. The engine objects
carry no platform symbol.

**Caveat / defect:** `Makefile:11` instructs `nm tnp_engine | grep ' U SDL' -> empty`. That is **false** on
this build: the linked binary *does* show `U SDL_AllocPalette`, `U SDL_CreateWindow`, … (32 SDL symbols),
because `-lSDL2`/`-lSDL2_mixer` and the SDL static objects are pulled into the final image. The precise
README claim (`README.md:120-127`: engine *objects* reference no SDL) is correct; the Makefile's shortcut
is the wrong test and would mislead a reviewer into thinking the boundary failed — or, worse, into
"fixing" it by hiding symbols. The object-level `nm -u` is the valid test. Also note: "compiles unmodified
for a non-Windows target" (§3.4) is *not demonstrated* here — no cross-compile was run; the source-level
boundary holds, but the cross-build claim is unproven by this slice.

### 3. Frame loop — **P (partial)**

`Engine_Frame` (`engine_frame.c:156-181`) is **not** a generic sleep loop dressed up: it does real
time bookkeeping against `PAL_Time_Seconds`, resets four counters, and drives two PAL seams —
`PAL_Input_Pump` (`phase_input`, line 55) and `PAL_Video_Update` (`phase_present`, line 148). The
pacing sleep lives in `Engine_Main` (`engine_main.c:118-126`), not in the frame. Ordering is
input-pump → (empty) client/server update → render → present, which is consistent with the stated
"init input → run subsystems → update video" shape.

Weaknesses that keep it at partial:

- **"Run subsystems" is not mirrored.** No phase calls the twelve subsystems; there is no per-frame
  subsystem tick (only `Engine_InitSubsystems`/`Shutdown`). `phase_client_update`/`phase_server_update`/
  `phase_render` are empty placeholders, so the frame does not actually *run the engine*. The claim
  "reproduces its PHASE STRUCTURE" (`engine_frame.h:6-8`) is true of the *names*, not of *routing into
  the subsystem layer*.
- **Fidelity to `VP_Frame 0x480a10` is unverified.** The phase list is sourced from
  `research/notes/analysis/renderer.md §2` (profile markers), a secondary reconstruction not in the
  allowed read set. The code matches the sequence it *claims*; that is not proof it matches the binary.
  Per the audit brief, the address comment is not evidence.
- **Input is pumped, never initialised.** `PAL_Input_Init` is never called; `phase_input` pumps an
  uninitialised subsystem. Safe/no-op today, but the "init input" half of the pattern is absent.
- **Doc/code drift.** `engine_frame.h:13-16` summarises the sequence as
  "demo -> tic -> input -> CL_Update -> SV_Update -> VID service -> HUD -> render -> stats -> present",
  omitting `phase_net_end`, `phase_before_blit`, `phase_after_blit` and relabelling `phase_before_render`
  as "HUD". Actual calls: 14 (`engine_frame.c:167-180`).
- `report_frame_stats()` (`engine_frame.c:120-139`, called line 177) runs **unconditionally**, whereas the
  code's own comment (line 94) says the original gates the stat line behind `_DAT_006914bc`. Logs every
  frame; the gating flag is missing.

### 4. Stubs honest? — **U (pass)**

All twelve `Init`s return `ENGINE_OK` and all twelve `Shutdown`s are empty
(`engine_subsystems.c:82-127`). No stub logs success it did not achieve, allocates, opens a file, or
touches a device. `report_frame_stats` prints the *actual* (zero) counters, and the only other log lines
are the build stamp (`engine_main.c:109`) and real frame timings. Nothing pretends to work. This is the
correct, honest skeleton behaviour. Caveat: returning `ENGINE_OK` means the engine proceeds as if the
subsystem is up; that is intentional here and documented (`engine_subsystems.c:74-77`, `README.md:133-135`).

---

## Deliverable verdict: **usable-with-fixes**

The exit criterion that matters most — "no platform API outside the PAL" — **passes at source and object
level** (`nm -u` clean; includes clean; no libc). The subsystem table is a faithful literal transcription
of §2.2 with the right count and reverse shutdown. Stubs are honest. The frame loop is a real
timing+input+present skeleton, not a fake.

It is not "usable" unbent because (i) the delivered order is spec-literal but dependency-incorrect
(R before TEX) and is presented as settled, (ii) the frame loop runs no subsystems, and (iii) the
Makefile ships a verification command that is factually wrong on this build. All are correctable without
rework.

---

## Numbered correction list

1. **`engine_subsystems.c:139-152` — dependency-invalid order.** `g_subsystems[]` initialises the
   renderer (slot 3, `R_Init`) before textures (slot 4, `TEX_Init`), contradicting §2.2's own reason for
   TEX ("Feeds the renderer", spec line 234). Either swap TEX before R in the table and in the README's
   rows 4/5, or relabel the table explicitly as "spec-literal, dependency-order NOT yet corrected" and
   add a hard gate before any subsystem gains behaviour. Do not let behaviour land on the current order.
2. **`engine_subsystems.c:4` and `README.md:27-32` — overclaim.** The table is called "THE ORDER / the
   deliverable"; it is the §2.2 order, and the file itself (`:55-63`) concedes the binary boots
   zone-first / `CON_Init` early. Reword to "§2.2 analysis-priority order (not observed boot order)".
3. **`engine_subsystems.c:55-63` / `README.md:51-58` — unverifiable citation.** The observed-order claim
   rests on `console-audit.md`, not in this review's evidence set. Mark it explicitly as
   "from console-audit.md, not re-verified in the skeleton audit" so the evidence chain is honest.
4. **`Makefile:11` — wrong boundary test.** `nm tnp_engine | grep ' U SDL'` is **not** empty (32 `U SDL_*`
   symbols from the PAL backend / `-lSDL2`). Replace with the object-level check
   `nm -u engine_main.o engine_subsystems.o engine_frame.o | grep ' U '` and the allowlist
   (`Engine_*`, `PAL_*`, `__stack_chk_fail`).
5. **`engine_frame.c:156-181` — no subsystem dispatch.** Add an explicit per-frame subsystem update entry
   (even a no-op `Engine_UpdateSubsystems()`) or state in the header that "run subsystems" is not yet
   routed, so "mirrors VP_Frame phases" is scoped to phase names, not execution.
6. **`engine_frame.h:13-16` — stale phase summary.** It omits `phase_net_end`, `phase_before_blit`,
   `phase_after_blit` and mislabels `phase_before_render` as "HUD". Sync with the 14-call sequence at
   `engine_frame.c:167-180`.
7. **`engine_frame.c:94,120-139,177` — ungated stat line.** The original gates the `%2.2f fps ...` line
   behind `_DAT_006914bc`; the skeleton logs every frame. Add a flag or document the deliberate deviation.
8. **`engine_frame.c:156-165` — frame-0 frametime.** `fr.frame_time` is forced to 0 on frame 0
   (`fr.frame_count == 0`); the original's `DAT_006bc684` value on the first frame is unstated. Harmless,
   but record why 0 was chosen rather than `now - init`.
9. **`engine_main.c:50-67` — `eng_parse_long` overflow.** `v = v*10 + digit` is signed-overflow UB for a
   large `--frames` argument; clamp/reject above a sane maximum. Not a PAL violation, but a real defect.
10. **`engine_main.c:109` — build-stamp log.** `__DATE__/__TIME__` are compiler macros, not platform API
    (boundary is intact); note this so the PAL claim is not overstated.
11. **Cross-compile claim (§3.4) untested.** No non-Windows build was performed; the source-level boundary
    holds but "compiles unmodified for a non-Windows target" is unproven by this slice. If the exit
    criterion is to be claimed, add an actual cross-target compile to the slice evidence.

---

## Evidence log (commands actually run, from `src/engine/`)

```
grep -rn "#include" --include='*.c' --include='*.h' .        # only engine headers + pal.h
grep -rniE "SDL|windows.h|unistd|fopen|printf|malloc|..." .  # only MM_MallocFromZone (comments)
make                                                          # builds clean, -Wall -Wextra
nm -u engine_main.o engine_subsystems.o engine_frame.o        # only Engine_*, PAL_*, __stack_chk_fail
./tnp_engine --frames 3                                       # exit 0; 3 honest zero-counter frames
nm -u tnp_engine | grep SDL                                   # 32 U SDL_* (PAL backend) — Makefile:11 claim false
```

---

## Scope discipline (appended)

- Exactly one file created by this review: `research/notes/verification/phase3-engine-skeleton-audit.md`.
- No other repo file edited. No writes to `/mnt/nas/Vaults`. No Ghidra. No git.
- Build artefacts (`src/engine/*.o`, `src/engine/tnp_engine`) were regenerated by the permitted
  `make` in the allowed test command; they are build outputs, not source edits.
- Summary verdict: **usable-with-fixes** — PAL boundary passes at object level; §2.2 order is a faithful
  literal match (12/12) but inherits the R-before-TEX dependency flaw; frame loop is a genuine
  timing/input/present skeleton that does not yet dispatch subsystems; stubs are honest no-ops.
