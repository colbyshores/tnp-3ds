# src/engine — engine core skeleton (Phase 3, slice 2)

The first engine code of the reconstruction: entry + lifecycle, the subsystem
dependency scaffold, and a bounded frame loop, all above the slice-1 PAL
(`src/pal/`). Its job is to prove the PAL boundary is sufficient and to pin the
subsystem order — **not** gameplay, rendering, or asset parsing. Every
subsystem `Init`/`Shutdown` is an honest empty stub; the ORDER and the
original→skeleton mapping are the deliverables.

Licensing: GPL v2 derivative posture (`docs/PROJECT-SPEC.md` §3.1.1). Decompiled
`tnp.exe` bodies are specification only; the addresses cited here and in the
source describe behaviour, and nothing is copied from the binary.

## Build and run

```sh
cd src/engine
make          # links ../pal/libpal.a (+ the SDL libs libpal.a's backend needs)
make run      # ./tnp_engine --frames 3, exits 0
```

Exit codes: `0` clean (including `--frames 0` and `--help`), `1` `PAL_Init` or
subsystem-init failure, `2` usage error. The binary is headless-safe:
`PAL_Input_Pump` and `PAL_Video_Update` are init-guarded no-ops until their
subsystems call `PAL_Input_Init` / `PAL_Video_Init`, which no stub does yet.

## Subsystem init order (the deliverable)

`engine_subsystems.c` declares and drives one `Init`/`Shutdown` pair per
PROJECT-SPEC §2.2 subsystem, in §2.2 order; shutdown is strict reverse. The
full justification (quoting §2.2's "Why this position" column, with Phase 2
anchor addresses) is in the header comment of `engine_subsystems.c`; summary:

| # | Subsystem | Init/Shutdown | Anchor | Why this position (§2.2) |
|---|---|---|---|---|
| 1 | Resource / VPK | `RES_*` | `DISK_Load 0x433660`, `VPK_LookupFile FUN_00470370` | everything else depends on it |
| 2 | Zone allocator | `MM_*` | `MM_CreateMainZone 0x43fdc0`, `MM_MallocFromZone 0x440140` | defines the memory model everything allocates from |
| 3 | Map / geometry | `MAP_*` | `ParseVBMFile 0x493f00` | level runtime is the core data structure |
| 4 | Software renderer | `R_*` | `R_RenderFrame 0x486670`, `VP_RenderActor 0x4907a0` | port-critical hot path; DirectDraw is only a framebuffer |
| 5 | Textures / colour | `TEX_*` | `VP_InitSurfaceCache 0x4a0570`, `MungeTexture 0x4a05e0` | feeds the renderer |
| 6 | Animation | `SEQ_*` | `SEQ_ModelFromHandle FUN_00475850` | links `.SEQ` to `.SFD` |
| 7 | Actor / entity | `ENT_*` | 512 × 444-byte entities | gameplay lives here |
| 8 | Scripting VM | `PC_*` | `PC_Interpret FUN_00455a40` | game logic is scripted |
| 9 | Netcode | `NET_*` | `MSG_RA`/`MSG_WA 0x42b6e0–0x42c100` | largest un-mapped subsystem |
| 10 | Audio | `AUD_*` | `DS_Init 0x4a5700`, `MID_Init 0x4a7b30`, `CD_Init 0x4a19a0` | understood; porting decisions, not analysis |
| 11 | Console / config / parsers | `CON_*` | `CON_*`, `KV_`/`SC_`/`PC_` text layer | input handling, cvars, text tables |
| 12 | Menu / UI | `MNU_*` | `MNU_Init 0x440ba0` | presentation layer |

Recorded deviations (in `engine_subsystems.c`, not silently followed):

- The **observed runtime boot order is not §2.2**. In the binary, `VP_Init
  0x4812e0` creates the zone first (`MM_CreateMainZone 0x43fdc0` before
  `VP_InitSurfaceCache 0x4a0570`) and runs `CON_Init` early, before the 19
  subsystem inits and before `RES_Init`
  (`research/notes/verification/console-audit.md` boot reconstruction).
  §2.2 is an analysis-priority order; the skeleton follows it as specified,
  and the table in `engine_subsystems.c` is the single place where real init
  behaviour will move `MM` and `CON` to their observed positions.
- §2.2 places the renderer (4) before textures (5) although textures "feed
  the renderer"; unobservable with stubs, same reconciliation note.
- The original's device bring-up is one lump, `VP_InitDevices 0x47de60`
  (video + `DS_Init` + `MID_Init` + `CD_Init` + DirectInput). Here each
  subsystem owns its own device init, so each PAL seam
  (`PAL_Video_*`, `PAL_Audio_*`, …) is reached from exactly one subsystem.

## Original → skeleton mapping

Retail `tnp.exe` (sha256 `1b67aba5…`, `docs/PHASE2-FINDINGS.md` §1). Evidence
files: `research/notes/analysis/renderer.md` §1–§2,
`research/notes/names/{console,hotpath,renderer,zone,audio,menu}.csv`,
`research/notes/verification/console-audit.md`.

| Original | Address | Skeleton |
|---|---|---|
| PE entry (`WinMainCRTStartup`) | `0x4B0920` | `main()` |
| `WinMain` | `FUN_0047f7a0` | `Engine_Main()` (`engine_main.c`) |
| `Sys_InitCommandLine` | `0x4812c0` | `--frames N` parse in `Engine_Main` |
| `VP_Init` (zone → CON_Init → 19 inits → banner → `exec tnp.cfg`) | `0x4812e0` | `Engine_InitSubsystems()` + `PAL_Log` banner |
| timed main loop | WinMain body | bounded loop in `Engine_Main` |
| `VP_Frame` | `0x480a10` | `Engine_Frame()` (`engine_frame.c`) |
| — demo/time bookkeeping (`DAT_006bc684`/`DAT_006bc64c`) | | `Engine_FrameTime()` / `Engine_TotalTime()` via `PAL_Time_Seconds` |
| — "DemoCmds" marker `FUN_004493d0` | | `phase_demo_cmds()` (stub) |
| — tic pump `FUN_00419f80` | | `phase_tic_pump()` (stub) |
| — "Input"; `VP_PollInputDevices 0x47e8e0` | | `phase_input()` → `PAL_Input_Pump()` |
| — "CL_Update"; `CL_SendMove 0x419d30` | | `phase_client_update()` (stub) |
| — "SV_Update"; `SV_RunServerThink 0x44d930` | | `phase_server_update()` (stub) |
| — VID service `0x47e630` / `0x4848e0` | | `phase_vid_service()` (stub) |
| — "Before Render"; `SND_Update 0x476390`, `HUD_ComposeFrame 0x48bd30` | | `phase_before_render()` (stub) |
| — counter resets `DAT_006b61cc/61d4/73bc/bc60c` | | `reset_frame_counters()` |
| — `R_RenderFrame` `0x486670` (x87 bracket `0x47e360`/`0x47e380` lives inside it) | | `phase_render()` (stub; `PAL_FpuBeginRender`/`EndRender` arrive with the renderer) |
| — `NET_EndFrame` / `NET_IdleFrame` `0x449830`/`0x449d00` | | `phase_net_end()` (stub) |
| — stat line `%2.2f fps %u/%u/%u S: L:` behind `_DAT_006914bc` | | `report_frame_stats()` → `PAL_Log` |
| — "Before Blit"; `ANIM_TickFrames 0x415c70` | | `phase_before_blit()` (stub) |
| — present `thunk_FUN_004a47a0` = `VID_SwapBuffers 0x47e640` | | `phase_present()` → `PAL_Video_Update()` |
| — "AfterBlit"; `OVL_DrawList 0x44d030`, `CON_Draw 0x42f320` | | `phase_after_blit()` (stub) |
| `Sys_Shutdown` (config write, echo close, sound/zone release, subsystem teardown) | `0x481be0` | `Engine_ShutdownSubsystems()` (reverse order) |
| Win32 entry-point init | WinMain prologue | `PAL_Init()` / `PAL_Shutdown()` (pal.h §0) |

## PAL boundary — explicit statement

**No platform API is called or included anywhere in `src/engine/` outside
`src/pal/pal.h`.** The engine core includes no libc header at all (not even
`<stdio.h>` — output goes through `PAL_Log`, number formatting is hand-rolled
in `engine_frame.c`), no `<windows.h>`, no `<x86intrin.h>`, no SDL, no POSIX
file/socket/time/framebuffer calls. `argc`/`argv` are the C runtime entry, not
a platform API. This satisfies the Phase 3 exit criterion
(`docs/PROJECT-SPEC.md` §3.4): "No platform API outside the PAL; the engine
core compiles unmodified for a non-Windows target."

Reviewer verification (all run from `src/engine/`):

```sh
# 1. The only includes are engine headers and pal.h:
grep -rn "#include" --include='*.c' --include='*.h' .

# 2. No platform API names anywhere (code or comments):
grep -rniE "SDL|windows\.h|x86intrin|intrin\.h|unistd|fcntl|sys/socket|sys/time|\
X11|opendir|fopen|printf|socket\(|clock_gettime|<time\.h>" --include='*.c' --include='*.h' .

# 3. The engine objects' only external references are PAL_* (plus the
#    compiler's __stack_chk_fail):
nm -u engine_main.o engine_subsystems.o engine_frame.o | grep ' U '
```

The final link pulls `-lSDL2 -lSDL2_mixer` because `libpal.a`'s **desktop
backend** wraps SDL (its `nm -u` shows the undefined `SDL_*`/`Mix_*` symbols);
the engine objects themselves reference no SDL symbol — check 3 proves it.
A non-Windows / non-SDL target re-implements `pal.h` and rebuilds this
directory unmodified.

## Deliberately not here

Gameplay, rendering, asset parsing, console commands, netcode behaviour,
assets of any kind. Stubs return OK and do nothing — per the slice brief, that
is correct at this stage. `src/asset/` does not exist yet and this slice did
not need to mention it.
