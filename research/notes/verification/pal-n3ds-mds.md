# Verification: 3DS PAL + MDS/synth

- Reviewer model: litellm/deepseek-v4.1-flash (variant: high)
- Mode: adversarial verification. No source files edited. One output file: this note.
- Scope: `src/pal/n3ds/*`, `src/pal/common/mds_synth.c/.h`,
  `src/pal/desktop/pal_midi.c`, `src/pal/tests/mds_selftest.c`, against the PAL
  contract in `src/pal/*.h`.
- Also consulted: `research/notes/analysis/audio-subsystem.md` (local vault note on
  disk) and `evidence/tnp_decompiled.c` (`MID_LoadMDS` @ 0x4a94a0) for the
  on-disk format. Obsidian MCP and Cognee MCP were queried first but the
  Obsidian call timed out and Cognee returned an error in this session, so the
  lookup was a degraded disk-only lookup.

## What I ran (host, no 3DS hardware / no devkitARM)

- Compiled `mds_synth.c` + `mds_selftest.c` with
  `gcc -fsanitize=address,undefined`: `mds_selftest: 7 checks, 0 failures`.
- Structured hostile-input fuzz of `Mds_Start`/`Mds_Scan`/`Mds_Mix` (200,000
  generated RIFF/MIDS images, random chunks/blocks/events/long-event lengths,
  both loop modes) under ASan/UBSan: `fuzz ok`, no parser OOB found.
- Targeted note_step test under `-fsanitize=float-cast-overflow`: confirmed
  UBSan error at `mds_synth.c:25` for rate=4000, note=127
  (`1.34689e+10 is outside the range of representable values of type 'unsigned int'`).
- Compared 3DS behaviour against desktop implementations in
  `src/pal/desktop/pal_audio.c`, `pal_midi.c`, `pal_video.c`, `pal_fs.c`,
  `pal_input.c`, `pal_avi.c`.
- Could not compile/link the 3DS target (devkitARM/libctru not installed here).

## Findings

Format: id, severity, location, evidence, concrete failing scenario, fix.

### F01 — HIGH — `PAL_Rand`/`PAL_Srand` use newlib `rand()`, not the contract's MSVC LCG
- Location: `src/pal/n3ds/pal_n3ds.c:107-108`
- Evidence: `void PAL_Srand(unsigned int seed) { srand(seed); }` and
  `int PAL_Rand(void) { return rand() & 0x7fff; }`. `pal.h:137-146` requires the
  exact MSVC LCG `seed*0x343fd + 0x269ec3`, `(seed>>16)&0x7fff`, "bit-identical
  across platforms"; `README.md:91` says the same; desktop implements it at
  `src/pal/desktop/pal_desktop.c:127-137`.
- Failing scenario: seed 1 from `src/pal/tests/selftest.c:6-7` produces 41 on
  desktop/retail; newlib's `rand()` produces a different first value and a
  different sequence. View jitter, light flicker, surface-colour jitter and
  animation desynchronisation diverge from retail and from the desktop build.
- Fix: keep a static `uint32_t` seed in `pal_n3ds.c`, advance with
  `seed = seed * 0x343fdU + 0x269ec3U`, return `(seed >> 16) & 0x7fff`.

### F02 — HIGH — `PAL_Audio_SetMasterVolume` does not affect already-playing voices (and is unlocked)
- Location: `src/pal/n3ds/pal_n3ds_audio.c:141-149`, `:243`
- Evidence: `apply()` bakes `a.master` into each voice's `v->l`/`v->r` only when
  `PAL_Audio_Play`, `PAL_Audio_SetVolume` or `PAL_Audio_SetPan` runs. The mixer
  (`mix()`, lines 67-69) uses `v->l`/`v->r` and never reads `a.master`.
  `PAL_Audio_SetMasterVolume` only writes `a.master = ...` without taking
  `a.lock`.
- Failing scenario: start a looping effect at full volume, then call
  `PAL_Audio_SetMasterVolume(0.0f)` (or move the volume slider while a sound is
  looping). The sound keeps playing at full volume because its `v->l/r` were
  computed with the old master. A concurrent `apply()` from the game thread also
  races the mixer's read of the same fields (see F09).
- Fix: either apply master gain in `mix()` (per voice or once over `acc`) or
  recompute `apply()` for every active voice while holding `a.lock` in
  `PAL_Audio_SetMasterVolume`. Take the lock in either case.

### F03 — HIGH — `make cia` cannot build: `app.rsf` is referenced but does not exist
- Location: `src/pal/n3ds/Makefile:53-55`; `src/pal/n3ds/` has no `app.rsf`
- Evidence: the CIA target is `$(OUT)/tnp.cia: $(OUT)/tnp.elf $(OUT)/tnp.smdh app.rsf`
  and invokes `makerom ... -rsf app.rsf ...`. `ls src/pal/n3ds` lists only
  `main_n3ds.c`, `Makefile`, `pal_n3ds_audio.c`, `pal_n3ds.c`; no `app.rsf`
  exists anywhere in the tree. `make cia` stops with "No rule to make target
  'app.rsf'". The README/comment advertises `make cia`.
- Failing scenario: a user runs `make cia`; the CIA build fails before makerom,
  and there is no RSF to set the required SystemMode/MemoryType/StackSize for
  CIA. Only the 3DSX target is buildable.
- Fix: add `app.rsf` with the required CIA metadata (including stack size and
  memory mode matching `__ctru_linear_heap_size`/`__stacksize__`) or remove the
  CIA target until it exists. Also invoke `$(TOOLS)/makerom` consistently if
  makerom is not expected on `PATH`.

### F04 — MEDIUM — `PAL_Video_SupportsOverlayBlits()` returns 0, contrary to the pinned software-path value 1
- Location: `src/pal/n3ds/pal_n3ds.c:217`
- Evidence: `int PAL_Video_SupportsOverlayBlits(void) { return 0; }`.
  `pal.h:274-291` pins the software path (no Direct3D/overlay device) to 1, and
  `src/pal/tests/selftest.c:22` asserts `== 1`; desktop returns 1 at
  `src/pal/desktop/pal_video.c:66-69`. `engine_frame.c:665` feeds this value as
  `auto_detect` into `Ren_Present_PushBlitGate`.
- Failing scenario: with Blit Overlays set to AUTO (the default auto decision),
  the engine receives `auto_detect = 0` and disables overlay blits even though
  the 3DS software framebuffer can and does blit them (and `PAL_Video_PresentSubRect`
  always performs a blit). The 3DS selftest would fail this assertion if run.
- Fix: return 1 for the software 3DS backend, or update the header/tests and
  document why the 3DS mode genuinely cannot blit overlays.

### F05 — MEDIUM — `PAL_Video_PresentSubRect` violates return codes, clamping and presentation semantics
- Location: `src/pal/n3ds/pal_n3ds.c:219-232`
- Evidence: `pal.h:307-308` requires: "Out-of-range sources are clamped to the
  framebuffer. Returns PAL_NOTREADY before PAL_Video_Init or with a NULL src,
  else PAL_OK." The implementation returns `PAL_ERROR` when `vid.fb == NULL`,
  when `src == NULL`, when x/y are negative, or when `x + srcW > vid.w` /
  `y + srcH > vid.h`; it does not clamp, and it calls `PAL_Video_Update()` at
  line 230. `x + srcW` can also overflow signed `int` before the comparison.
  Desktop (`pal_video.c:276-304`) clips per pixel, returns `PAL_NOTREADY` for
  uninitialised/null, and does not present inside the function.
- Failing scenario: call `PAL_Video_PresentSubRect(src, w, h, -4, 0, bg)` or a
  sub-rect extending past the right edge, as the contract permits; the call
  fails with `PAL_ERROR` and no pixels are drawn, instead of clipping. A caller
  that follows the desktop flow (`PresentSubRect` then `PAL_Video_Update`) gets
  two presents/swaps and two `aptMainLoop` polls per frame on 3DS.
- Fix: validate/clamp coordinates with overflow-safe arithmetic, copy only the
  intersecting rows/columns, return `PAL_NOTREADY` for uninitialised/NULL,
  return `PAL_OK` after the blit, and do not present inside this function.

### F06 — MEDIUM — `PAL_FS_LoadFile` returns `PAL_ERROR` on a short read instead of `PAL_TRUNCATED`
- Location: `src/pal/n3ds/pal_n3ds.c:378-381`
- Evidence: contract `pal.h:571-574`: "On a short read returns PAL_TRUNCATED and
  frees." 3DS code:
  `if (buf == NULL || PAL_FS_Read(f, buf, n) != n) { free(buf); close; return PAL_ERROR; }`.
  Desktop returns `PAL_TRUNCATED` at `src/pal/desktop/pal_fs.c:130-132`.
- Failing scenario: a resource file on SD is shorter than the size reported by
  `ftell` (or read fails at EOF); the caller receives `PAL_ERROR` rather than
  `PAL_TRUNCATED`, so code keying on the resource-layer truncation result takes
  the wrong error path.
- Fix: split the allocation failure and read-short cases and return
  `PAL_TRUNCATED` when `PAL_FS_Read(...) != n`.

### F07 — MEDIUM — MDS `fmt` flags bit 0 is treated as "no stream ID"; retail treats it as "compressed stream (unsupported)"
- Location: `src/pal/common/mds_synth.c:76-78`, `:173`; `src/pal/common/mds_synth.h:11-17`
- Evidence: `mds_synth.h` says `flags (bit 0 = no stream id in events)`, and
  `event()` selects an 8-byte header instead of 12 bytes when `(s->flags & 1u)`.
  The decompiled retail loader (`evidence/tnp_decompiled.c:143268-143270`,
  `MID_LoadMDS`) tests `(param_1[7] & 1U)` and immediately logs
  `"Compressed streams not supported\n"` via the fatal path.
- Failing scenario: a stream with `flags = 1` is accepted by the port and
  parsed as 8-byte-header events. If bit 0 is the compressed flag (as retail
  says), the events are misparsed into nonsense/near-silence instead of being
  refused; if bit 0 really is a no-stream-ID flag, the port still accepts a
  format retail rejects, and the header contradicts the only retail evidence.
- Fix: reconcile with the MIDS spec/retail: reject `flags & 1` with
  `Mds_Start` returning 0 (matching retail), or if there is a separate
  no-stream-ID flag, pin its actual bit and cite the spec. In either case do not
  silently reinterpret a compressed stream as event headers.

### F08 — MEDIUM — MDS loop rewind does not reset tempo (or initial stream state)
- Location: `src/pal/common/mds_synth.c:61-62`, `:88`, `:217-224`
- Evidence: `Mds_Start` sets `s->tempo = 500000`, but `rewind_stream()` only
  resets `block`, `blockEnd` and `pos`. On loop, `Mds_Mix` calls
  `rewind_stream()` and continues with the tempo left by the end of the
  previous pass.
- Failing scenario: an MDS with a tempo change partway through (e.g. 500000 at
  start, 250000 at tick 480) loops: on every subsequent pass the first 480
  ticks run at 250000 instead of 500000 (or at whatever the last tempo event
  was), making the loop tempo-wrong until the tempo event is replayed.
- Fix: reset `tempo = 500000` (the `Mds_Start` default) in `rewind_stream`, or
  record/restore the initial tempo and other stream-level defaults at rewind.

### F09 — MEDIUM — Audio shared state is mutated/read outside `a.lock`; feeder starts before init is published
- Location: `src/pal/n3ds/pal_n3ds_audio.c:152-160`, `:213`, `:225`, `:229`,
  `:242-243`, `:262`, `:281-283`; mixer reads at `:52-76`
- Evidence: the mixer thread reads `a.sfx`, `a.music`, `a.paused`,
  `a.musicGain`, `a.slot`, active voices and `MdsSynth` while holding `a.lock`,
  but several game-thread accesses do not take it:
  - `PAL_Audio_Stop` and `PAL_Audio_IsPlaying` read/write `v->active` unlocked;
  - `PAL_Audio_SetMasterVolume` writes `a.master` unlocked;
  - `PAL_MIDI_Pause`, `PAL_MIDI_SetVolume`, `PAL_MIDI_IsPlaying` and
    `PAL_MIDI_Shutdown`'s `a.music = 0` access mixer-visible fields unlocked;
  - `PAL_Audio_Play` checks `a.slot[slot].pcm` before taking the lock and reads
    `a.slot[slot].instances` after unlocking;
  - `PAL_Audio_Init` calls `dsp_up()`, which creates and starts the feeder
    thread at line 123, and only afterwards (lines 156-160) allocates `a.slot`,
    sets `a.rate`/`a.master` and publishes `a.sfx = 1` without a lock.
- Failing scenario: on ARM11 that is permitted to observe stores out of order,
  the feeder can see `a.sfx == 1` before `a.slot`/`a.rate` is visible and
  dereference a null/garbage slot (or read an uninitialised rate). In the
  common case, pausing music or toggling master volume may not be observed by
  the mixer promptly, and `PAL_MIDI_IsPlaying`/`PAL_Audio_IsPlaying` can return a
  stale answer because the reads are C11 data races.
- Fix: take `a.lock` in every audio/MIDI accessor and writer, including
  `PAL_Audio_Init` (publish `a.slot`, `a.rate`, `a.master`, `a.sfx` before
  starting the feeder, or start the thread last with release ordering), or use
  C11 atomics for the scalar flags.

### F10 — MEDIUM — HOME-button exit calls `exit(0)` inside `PAL_Video_Update`, bypassing shutdown order
- Location: `src/pal/n3ds/pal_n3ds.c:195-201`; normal teardown order is
  `src/engine/engine_main.c:1140-1146` and `src/engine/engine_players.c:386-389`
- Evidence: `if (!aptMainLoop()) { PAL_Log(...); exit(0); }` runs inside the PAL
  on the present path. The engine normally shuts down
  `EngineDemo_Shutdown -> EnginePlayers_Shutdown (PAL_MIDI_Stop/Shutdown) ->
  EngineLevel_Shutdown -> Engine_ShutdownSubsystems (PAL_Audio_Shutdown,
  PAL_Video_Shutdown...) -> PAL_Shutdown`, which is what drains the DSP feeder
  and closes the log/graphics handles.
- Failing scenario: press HOME/close while a song or effect is playing. The
  process exits directly from `PAL_Video_Update`: `PAL_MIDI_Shutdown`/
  `PAL_Audio_Shutdown` never run, `dsp_down()` is never called, `PAL_Shutdown`
  is not called, and `g_log`/gfx teardown is skipped. (stdout/atexit may flush
  some state, but the audio thread and DSP channel are torn down abruptly; no
  engine code can persist state.)
- Fix: do not call `exit()` from the PAL. Record a quit flag / return a quit
  indication to the engine (or expose a `PAL_ShouldQuit`), let `Engine_Main`
  break its loop and run the normal reverse-order shutdown. If a last-resort
  cleanup is needed, call `PAL_Audio_Shutdown`/`PAL_MIDI_Shutdown`/`PAL_Shutdown`
  in the correct order before exiting.

### F11 — MEDIUM — `PAL_FS_FindFirst/FindNext` wildcard matching is a prefix match and includes `.`/`..`
- Location: `src/pal/n3ds/pal_n3ds.c:405-408`, `:425-427`
- Evidence: `PAL_FS_FindFirst` strips everything from the first `*` in the
  name portion, leaving a prefix. `PAL_FS_FindNext` accepts any directory entry
  for which `strncasecmp(e->d_name, prefix, strlen(prefix)) == 0`. For the usual
  pattern `MAPS/*.VBM` the prefix is empty, so every entry matches, including
  `"."` and `".."`; the suffix `.VBM` is ignored. Desktop explicitly skips dot
  entries in `find_copy_name` (`pal_fs.c:172-182`).
- Failing scenario: a loose-directory mount scan calls
  `PAL_FS_FindFirst("MAPS\\*.VBM", ...)`; the first names returned are `"."`,
  `".."`, and all non-VBM files (`TNP.VPK`, subdirectories, etc.). A caller
  trying to open/mount each returned name gets spurious entries (or can
  recurse into `.`/`..`).
- Fix: skip `.` and `..`; actually implement wildcard matching for the
  filename part (`*` and optionally `?`) or at minimum check that a pattern
  with no `*` is an exact case-insensitive match and that a `*.EXT` pattern
  compares the suffix; treat the portion before the directory separator as the
  directory only.

### F12 — MEDIUM — 3DS input: vertical axis sign is inconsistent/inverted; gamepad buttons and character events are incomplete; documented menu mapping not implemented
- Location: `src/pal/n3ds/pal_n3ds.c:252-309`
- Evidence:
  - `PAL_Input_Gamepad` sets `axes[1] = -c.dy / 156.0f` (circle pad up ⇒ +1) but
    then D-pad up sets `axes[1] = -1.0f` (up ⇒ −1). Desktop uses SDL's left-Y,
    where up is negative (`pal_input.c:207-212`). The two 3DS sources disagree
    with each other and circle-pad vertical is inverted relative to desktop.
  - `*buttons` sets only bit0 (A) and bit1 (B); X/Y and shoulder buttons
    (mapped to keys elsewhere in the file) are never exposed in the gamepad
    mask, although `pal.h:663-667` says standard face/shoulder buttons.
  - `g_charfn` is assigned but never called anywhere in `PAL_Input_Pump`
    (`pal_n3ds.c:246`, `:252-287`); there is no software-keyboard path. No key
    maps to `PAL_KEY_BACKQUOTE`/`PAL_KEY_BACKSPACE`, so the engine console
    (`input.c:227-235`) cannot be opened or typed in on 3DS.
  - The comment at `pal_n3ds.c:238-239` says D-pad doubles as arrow keys and A
    as Enter in menus, but D-pad left/right are mapped to `PAL_KEY_A`/`PAL_KEY_D`
    (gameplay strafe) and A is mapped to `PAL_KEY_LCTRL`, not `PAL_KEY_ENTER`
    (`pal_n3ds.c:257-260`); menu activation is actually B (SPACE) or SELECT
    (ENTER). Menu left/right navigation only works through L/R shoulders.
  - `PAL_Input_Gamepad` returns 0 if `axes == NULL` even when the caller only
    wants `buttons` (desktop allows NULL axes and still fills buttons).
- Failing scenario: a gamepad consumer that uses `axes[1]` moves down when the
  Circle Pad is pushed up, while D-pad up moves up. A menu user following the
  documented controls cannot enter text/console or use D-pad left/right as
  arrow keys. A consumer cannot see X/Y/shoulder buttons through the gamepad
  API.
- Fix: choose one vertical convention (match desktop: up = −1, so
  `axes[1] = c.dy / 156.0f` or leave D-pad inverted consistently), populate
  the full face/shoulder button mask, allow `axes == NULL` when only buttons
  are requested, add a `swkbd`/char event path for `g_charfn` (or explicitly
  document console/chat as unavailable on 3DS), and fix either the comment or
  the D-pad/A mapping to agree.

### F13 — LOW — Mixer loop-wrap can read past `sl->pcm` when output rate > 22050 and a clip is tiny (or `rate<<12` overflows)
- Location: `src/pal/n3ds/pal_n3ds_audio.c:60-67`, `:219`, `:155`, `:183`
- Evidence: `PAL_Audio_Init` accepts any `rate >= 4000` with no upper bound
  (`:155-158`); `PAL_Audio_Play` computes
  `v->step = (a.rate << 12) / RATE` (`:219`), and the mixer wraps a looping
  voice with a single subtraction `v->pos -= sl->len << 12` (`:64`). If
  `step > len<<12`, one subtraction leaves `p = v->pos >> 12 >= sl->len` and
  line 67 reads `sl->pcm[p]` out of bounds before the next iteration rechecks.
  For example rate=48000, len=1: step=8916, `len<<12=4096`; after wrap p stays
  ≥1 and the read at p=1 is past the one-byte allocation. Separately,
  `a.rate << 12` overflows for rates ≥ 1,048,576.
- Failing scenario: an asset with a one-sample looping clip plus an
  `PAL_Audio_Init(48000, ...)` call (the contract does not restrict rate to
  11025/22050). The engine currently passes 11025, so this is not hit by the
  current engine, but the PAL accepts the input.
- Fix: use `while (v->pos >= (sl->len << 12))` or a modulo/wrap loop, check
  `p` after wrapping, compute step in 64-bit (`((uint64_t)a.rate << 12) / RATE`)
  and clamp/reject rates or clips whose step exceeds the loop length.

### F14 — LOW — `dsp_up()` leaks linear buffers and reports allocation/thread failures as `PAL_NOTAVAILABLE`
- Location: `src/pal/n3ds/pal_n3ds_audio.c:112-124`, `:151-157`
- Evidence: allocating `a.buf[i]` in a loop, on failure line 114 calls
  `ndspExit()` and returns without freeing earlier `a.buf[0..i-1]` or resetting
  `a.buf[i]`. On `threadCreate` failure line 124 calls `ndspExit()` without
  freeing any of the three linear buffers. `dsp_up` returns 0 for both
  allocation/thread failure and `ndspInit` failure, so `PAL_Audio_Init` returns
  `PAL_NOTAVAILABLE` even though the device existed and the failure was memory.
  Because `a.sfx` remains 0, a later `PAL_Audio_Shutdown` returns early and the
  leaked buffers are never freed.
- Failing scenario: linear heap exhaustion or thread-creation failure during
  `PAL_Audio_Init`; the game reports "audio unavailable", leaks up to 3×2944
  bytes of linear memory, and repeated init attempts leak again.
- Fix: free all previously allocated buffers and null them on every failure
  path; distinguish `ndspInit` failure (`PAL_NOTAVAILABLE`) from allocation/
  thread failure (`PAL_ERROR`).

### F15 — LOW — `PAL_AVI_DecodeFrame` returns 0 (end of stream) instead of `PAL_NOTAVAILABLE`
- Location: `src/pal/n3ds/pal_n3ds.c:466`
- Evidence: `int PAL_AVI_DecodeFrame(...) { ...; return 0; }`; `pal.h:864-868`
  says return `PAL_NOTAVAILABLE (-2)` if the backend cannot play movies.
  Desktop returns `PAL_NOTAVAILABLE` at `src/pal/desktop/pal_avi.c:20`.
- Failing scenario: a caller that calls `DecodeFrame` without first checking
  `PAL_AVI_Open` (or after Open failed) interprets 0 as "end of movie" and
  skips silently rather than taking the unavailable path; any logic
  distinguishing "no movie decoder" from "movie finished" gets the wrong
  answer.
- Fix: return `PAL_NOTAVAILABLE` when the 3DS AVI backend is absent.

### F16 — LOW — `PAL_FS_OpenMode` does not check `ftell` failure; `n+1` can wrap in `PAL_FS_LoadFile`
- Location: `src/pal/n3ds/pal_n3ds.c:346-350`, `:377-378`
- Evidence: `fseek(..., SEEK_END); *outSize = (size_t)ftell(...);` ignores both
  return values. If `ftell` returns `-1`, `*outSize` becomes `SIZE_MAX`.
  `PAL_FS_LoadFile` then does `malloc(n + 1)`: with `n == SIZE_MAX`, `n + 1`
  wraps to 0, `malloc(0)` may return a small non-null pointer, and
  `PAL_FS_Read(f, buf, SIZE_MAX)` attempts a huge `fread` into that buffer
  (heap overflow if the stream yields data). Even for a non-wrapping short
  file, `ftell` errors are silently reported as size 0.
- Failing scenario: opening a non-seekable or directory-like path on SD that
  `fopen` accepts (or any `ftell` error) makes `PAL_FS_LoadFile` perform an
  enormous read into a zero-sized allocation.
- Fix: check `fseek`/`ftell` results, return `PAL_ERROR` if `ftell < 0`, reject
  size `== SIZE_MAX`, and in write mode skip the size query entirely (contract
  says `*outSize = 0`).

### F17 — LOW — `PAL_Init`/`PAL_Shutdown` are not re-entrant/idempotent and `PAL_Shutdown` leaves `up = 1`
- Location: `src/pal/n3ds/pal_n3ds.c:42-69`
- Evidence: `static int up` is set to 1 but never cleared by `PAL_Shutdown`.
  `PAL_Shutdown` always calls `gfxExit()` (even if called twice), and
  `PAL_Video_Init` calls `PAL_Init()`; after a `PAL_Shutdown`, any subsequent
  `PAL_Init`/`PAL_Video_Init` returns `PAL_OK` without reinitialising `gfx`,
  re-opening `g_log`, or reinitialising the console. `PAL_Shutdown` also does
  not free `vid.fb` or stop audio if the caller uses it directly instead of the
  engine's subsystem shutdown.
- Failing scenario: run the pal selftest pattern `PAL_Init → PAL_Shutdown →
  PAL_Video_Init` (or a second test phase) in one process: `PAL_Video_Update`
  then calls `gfxGetFramebuffer`/`gfxSwapBuffers` on an exited graphics system;
  `PAL_Log` has no log file. Calling `PAL_Shutdown` twice calls `gfxExit` twice.
- Fix: guard `gfxExit` with `up`, set `up = 0` and `g_log = NULL` in
  `PAL_Shutdown`, and either make re-init fully re-run setup or make `PAL_Init`
  return `PAL_ERROR` after shutdown. Consider `PAL_Video_Shutdown()` in
  `PAL_Shutdown`.

### F18 — LOW — Default palette is all black; missing VAMPIRE.PAL leaves the screen black
- Location: `src/pal/n3ds/pal_n3ds.c:117-123`, `:161-169`
- Evidence: `vid.pal[256]` is zero-initialised and `PAL_Video_Init` does not
  upload a fallback palette. The engine calls `PAL_Video_SetPalette` only when
  `Tex_Palette()` succeeds (`engine_subsystems.c:506-507`); if only MAPS.VPK is
  mounted or VAMPIRE.PAL is missing, TEX logs "colour tables unavailable;
  continuing" and never sets a palette. Desktop's `video_make_surface` installs
  a neutral grayscale ramp (`pal_video.c:71-107`).
- Failing scenario: run with no palette asset (or before TEX init). The 3DS
  present converts every index through `vid.pal[256] = {0}`, producing a fully
  black top screen even though the rasteriser is drawing; desktop shows a grey
  ramp.
- Fix: initialise `vid.pal` to a grayscale (or other neutral) 256-entry RGB565
  ramp in `PAL_Video_Init`, matching the desktop fallback.

### F19 — LOW — `note_step()` has undefined float→uint32 conversion at low `rate` / high notes
- Location: `src/pal/common/mds_synth.c:20-26`, `:70`
- Evidence: `return (uint32_t)(f / (double)rate * 4294967296.0);`. For note 127
  at rate 4000 the value is `1.34689e10`, outside `uint32_t`; UBSan
  (`-fsanitize=float-cast-overflow`) reports this at line 25. `Mds_Start`
  accepts any `rate >= 4000`; at the normal 22050 rate the maximum is below
  2^32, so the desk/3DS engines do not hit it today (they pass 22050), but the
  shared API permits it.
- Failing scenario: `Mds_Start(..., rate=11025 or 4000)` plus a high note
  (e.g. 127) causes UB/implementation-defined saturation or wrap in the phase
  increment, making pitch wrong and potentially producing a non-monotonic step.
- Fix: compute in `uint64_t`/`double` with range checking and clamp to
  `UINT32_MAX` (or reject notes/rates whose fundamental exceeds Nyquist),
  avoiding an out-of-range float-to-unsigned conversion.

### F20 — LOW — MDS end-of-stream/loop voice handling: residual voices are dropped/carry over
- Location: `src/pal/common/mds_synth.c:61-62`, `:116-140`, `:217-245`
- Evidence: `Mds_Mix` sets `s->playing = 0` when `event()` fails on a non-loop
  stream and stops mixing after the current call; active voices' release tails
  are not rendered past the one-beat tail (`d = s->ppq` when peek fails).
  On a loop it rewinds without clearing/silencing voices; any note still on at
  the loop point (or a file whose final event is a note-on without note-off)
  remains active and is stacked with newly triggered notes on the next pass.
  With `MDS_VOICES = 24`, repeated loops can fill/steal voices and leave
  carried notes sounding until stolen.
- Failing scenario: a loop that ends with a held chord or a missing note-off:
  after 24 iterations the oldest voices are stolen on every note-on and the
  held notes never receive a clean release. A non-loop track ending on a
  long-release note is cut within a fraction of the next audio buffer rather
  than decaying to zero.
- Fix: when looping, issue all-notes-off (or clear voices) at the loop point
  if the stream does not carry its own note-offs, or preserve only voices that
  have a matching note-off in the stream; when `playing` becomes 0, keep
  rendering voices until their envelopes reach 0 before stopping (or document
  the one-beat tail). Consider a minimum loop? (loop is whole stream, matching
  retail).

### F21 — LOW — 3DS pan law/clamp differs from PAL contract and desktop; hard pan is never reached
- Location: `src/pal/n3ds/pal_n3ds_audio.c:143-148`, `:236-241`
- Evidence: contract `pal.h:403-405` specifies pan `-1000 (left) .. 1000
  (right)`; desktop clamps to ±1000 and linearly maps to hard left/right
  (`pal_audio.c:270-289`). 3DS clamps to ±10000 and only attenuates the far
  channel by `10^(-pan/2000)`; at pan=+1000, `v->l = 128*10^-0.5 ≈ 40` while
  `v->r = 128` (still about −10 dB in the left, not silent). At pan=0 both
  channels are 128 (no equal-power centre reduction).
- Failing scenario: pan an emitter fully right (`+1000`); the 3DS still sends
  about 31.6% amplitude to the left channel, so the sound does not pan fully to
  the right. Passing `pan=10000` (allowed by the implementation, forbidden by
  contract) gives a different response than desktop.
- Fix: clamp to ±1000 and use a law that reaches zero on the opposite channel
  at ±1000 (e.g. linear like desktop or equal-power with matching centre
  scaling); keep desktop and 3DS consistent.

### F22 — LOW/INFO — 8-bit SFX level/clipping: single full-scale voice is −6 dBFS; two clip; hard limit only at output
- Location: `src/pal/n3ds/pal_n3ds_audio.c:67-78`, `:141-149`
- Evidence: `v->l = l * 128.0f`; `x = pcm[p] - 128` is −128..127, so at
  `cb=0`, `master=1`, `pan=0` one voice peaks at 127*128 = 16256 (half of
  int16 full scale). 64 active voices can accumulate ~1.04M into `int32_t acc`,
  and line 78 hard-clips to [-32768,32767] with no limiter. The synth's max
  per-voice output is ~2048 (`x*l>>5`), much quieter than SFX. Comment at
  line 142 acknowledges two full-scale voices before clipping.
- Failing scenario: a single full-volume 8-bit sample is 6 dB quieter than a
  full-scale 16-bit output would allow; two loud effects at full volume clip
  hard, and many SFX produce heavy distortion. Not a contract violation per
  se, but worth noting for clipping review.
- Fix: decide the intended gain staging (convert 8-bit to 16-bit with <<8 and
  add a master headroom/soft limiter, or keep 128 scaling and document the
  −6 dB design); balance synth gain against SFX.

### F23 — LOW — Absent-hardware stubs: `PAL_UDP_AddrPort` returns 0 instead of −1; `PAL_UDP_Close` does not mark closed
- Location: `src/pal/n3ds/pal_n3ds.c:454-461`
- Evidence: `PAL_UDP_AddrPort` returns 0 unconditionally; `pal.h:833-835`
  specifies the port or −1. `PAL_UDP_Close` is a no-op; `pal.h:807-808` says
  "close the socket and mark it closed (idempotent)". `PAL_UDP_Open` does set
  `fd=-1, bound=0`, but a caller that closes an uninitialised or previously
  valid struct does not see the documented closed state change.
- Failing scenario: code that tests `PAL_UDP_AddrPort(&addr) < 0` to detect an
  invalid/unsupported address sees 0 (a plausible port) instead. Code that
  checks `sock.fd == -1` after `PAL_UDP_Close` still sees the old value (if it
  was not from `PAL_UDP_Open`).
- Fix: return −1 from `PAL_UDP_AddrPort` on this backend and set
  `s->fd = -1; s->bound = 0;` (if `s != NULL`) in `PAL_UDP_Close`.

### F24 — LOW — `PAL_Mem_Realloc` does not zero newly grown bytes; `PAL_Mem_Alloc` does not force non-NULL for 0
- Location: `src/pal/n3ds/pal_n3ds.c:97-99`
- Evidence: contract line 42 says allocations are zero-filled. `PAL_Mem_Alloc`
  uses `calloc(1, n)` (good), but `PAL_Mem_Realloc` is bare `realloc(p, n)`
  (new tail uninitialised). Desktop also uses bare realloc
  (`pal_mem.c:12-16`) and forces `bytes=0` to 1. `calloc(1, 0)` on newlib may
  return NULL, whereas desktop's `PAL_Mem_Alloc(0)` returns a valid allocation.
- Failing scenario: a zone allocator that grows an arena with
  `PAL_Mem_Realloc` and relies on zeroed new memory observes stale heap data;
  a caller asking for a zero-byte allocation can get NULL on 3DS but not on
  desktop.
- Fix: decide whether the zero-fill guarantee applies to realloc; if so,
  zero `[oldsize, newsize)` (requires old size awareness) or add a zeroed
  realloc helper; mirror desktop's zero-size handling if the contract expects
  non-NULL.

### F25 — LOW — `maxVoices`, minimum rate, and clip-length limits are not honoured as contract states
- Location: `src/pal/n3ds/pal_n3ds_audio.c:153`, `:155`, `:183`
- Evidence: `PAL_Audio_Init` ignores `maxVoices` (`(void)maxVoices`) and the
  mixer has a hard-coded `ACTIVE 64` cap; the contract says the PAL "just
  honours whatever number it is given" (`pal.h:360-362`). Rates below 4000
  return `PAL_NOTAVAILABLE` without documentation in the header; lengths above
  `0xfffff` are rejected with `PAL_ERROR` though the header has no length cap.
  (The engine currently passes ≤31 voices and 11025 Hz, and clips are much
  smaller, so this is not hit in normal runs.)
- Failing scenario: a caller passes `maxVoices=100`; all slots/instances can be
  active but the mixer only renders the first 64 (`live < ACTIVE`), while
  `PAL_Audio_IsPlaying` still reports the extra voices as playing; sounds 65+
  are silent. A 1.1 MiB clip that the contract would allow is rejected.
- Fix: either enforce `maxVoices` consistently (reject/don't allocate beyond
  it, or document the 64 cap) and fold rate/length preconditions into `pal.h`;
  or remove the undocumented limits. Set the mixer voice budget from
  `maxVoices` (capped by available voices) so IsPlaying and mixing agree.

### F26 — INFO/UNVERIFIED — Real-hardware DSP dependency can look fine in an emulator
- Location: `src/pal/n3ds/pal_n3ds_audio.c:9-10`, `:103`, `:155`; `main_n3ds.c`
- Evidence: comment says `ndspInit()` needs `sdmc:/3ds/dspfirm.cdc`; on real
  Old/New 3DS without a DSP firmware dump `ndspInit` fails and both
  `PAL_Audio_Init`/`PAL_MIDI_Init` return `PAL_NOTAVAILABLE` (silent game). On
  common emulators NDSP is HLE and `ndspInit` may succeed without that file, so
  audio can appear to work in an emulator and be silent on hardware. The port
  degrades cleanly (no crash), but gives no user-facing diagnostic beyond the
  engine's NOTREADY log.
- Failing scenario: testers validate audio only on Citra; on hardware with no
  dspfirm the user gets silent SFX and music and no indication that the DSP
  dump is the missing piece.
- Fix/note: document the dspfirm requirement and log a clear message when
  `ndspInit` fails; consider an alternative silent/CSND path if the project
  requires sound without user firmware.

## Things that checked out (not findings)

- All `PAL_*` functions declared in `pal.h` have definitions in
  `src/pal/n3ds/*.c` (symbol comparison found only the macro names
  `PAL_FILE_NONE`, `PAL_FIND_NONE`, `PAL_NOTAVAILABLE`,
  `PAL_UDP_MAX_DATAGRAM` missing, as expected).
- Memory backing: `PAL_Mem_Alloc` is calloc/zero-filled; `PAL_FS_LoadFile`
  appends a NUL though not required; write mode truncates and reports size 0 in
  normal operation.
- Timing units: `PAL_Time_Seconds` uses `svcGetSystemTick`/`SYSCLOCK_ARM11`
  correctly; `PAL_Time_Milliseconds` and `PAL_Time_Sleep` use expected units.
- Framebuffer layout arithmetic: for a 320×200 (or any ≤65535 high) source, the
  240×400 rotated top-screen mapping `dst[x*240 + y]` with `fy` stepping
  `sh<<16/240` and y reversed is self-consistent, produces in-bounds LUT
  indices (`srcx[x] < sw`, `(fy>>16) < sh`), and RGB565 packing
  `(R>>3)<<11 | (G>>2)<<5 | B>>3` is correct for `GSP_RGB565_OES`. A fresh
  `gfxGetFramebuffer` is fetched per present and `gfxFlushBuffers`/
  `gfxSwapBuffers` are called. (Hardware orientation/double-buffer defaults not
  directly testable here; see below.)
- Absent subsystems: CD, Net/UDP, AVI Init/Open correctly report
  `PAL_NOTAVAILABLE`; `PAL_UDP_Send/Recv` return −1 = `PAL_ERROR`;
  `PAL_Fpu*` are documented no-ops for non-x86.
- Audio: the mixer clamps output to int16, left/right pan indices are valid,
  volume conversion uses the correct centibel law `10^(cb/2000)` and clamps
  `cb` to [-10000,0]; DSP buffers are linearAlloc'd, flushed with
  `DSP_FlushDataCache` **after** mixing and before `ndspChnWaveBufAdd`, double
  buffered/triple buffered with `nsamples = FRAMES` for 736 stereo PCM16
  frames (4 bytes/frame), and freed only after `threadJoin` and `ndspExit` in
  `dsp_down`. Normal engine shutdown order (`PAL_MIDI_Shutdown` before
  `PAL_Audio_Shutdown`, both feeding `dsp_down`) drains the feeder once both
  `music` and `sfx` are clear. `mix()` holds the lock while reading slots and
  calling `Mds_Mix`; `LoadSound`/`FreeSound` swap the PCM pointer under the same
  lock before freeing the old buffer.
- MDS parsing: `Mds_Start` validates RIFF/MIDS, fmt size, ppq in
  1..0x7fff (division by zero in tempo math prevented), block count nonzero;
  `next_block` and `event` bound every read against `s->len`/`blockEnd`,
  including long-event rounded byte counts and block headers; the decompiled
  `MID_LoadMDS` layout matches the port's `blockCount` + 8-byte
  `(startTick, byteCount)` headers + events. `Mds_Scan` uses double timing and
  the parser passed ASan/UBSan fuzzing with 200k hostile images. Tempo events
  apply after the preceding delta and the selftest confirms 100 ppq/250000 µs
  yields 0.75 s for 300 ticks. Running status is not synthesised: a short event
  whose low byte is <0x80 is counted in `badEvents` and dropped (`midi()`
  default); MIDS short events are documented here as carrying full status, so
  this is not an observed failure for that format, but if a file uses running
  status those notes are silently lost (no OOB/wrong status decode).
- Voice stealing in `note_on` picks a free voice, else lowest envelope
  (quietest), breaking ties by oldest age; note_off releases all matching
  non-releasing voices; CC 120/123 release all notes on non-drum channels;
  channel 9 percussion is one-shot. No memory-safety issue found in 24-voice
  mixer paths.
- Selftest: `mds_selftest.c` 7 checks pass under sanitizers; it does not cover
  loop tempo, flags bit 0, hostile long counts, running status, or a real
  retail .MDS (none is included in the workspace).

## Verdict

**Not ready to call the 3DS backend contract-complete.** The core 3DS
implementations are structurally sound for the normal engine path (all symbols
present, timing/palette/rotation/stride arithmetic consistent, audio buffer
lifetime/cache-flush ordering mostly correct, MDS bounds parse safely under
fuzzing), but there are real contract and lifecycle defects that would be hit
by the engine or by the PAL's own selftests:

- Must fix before sign-off: **F01** (RNG is not the contract's sequence),
  **F02** (master volume has no effect on active sounds and is racy), **F03**
  (`make cia` cannot build without `app.rsf`), **F04** (overlay auto-detect
  returns the opposite of the pinned software value), **F05** (`PresentSubRect`
  contract), **F06** (`PAL_TRUNCATED`), **F07** (MDS flag/compressed handling),
  **F08** (loop tempo), **F09** (audio thread races/init ordering), **F10**
  (HOME exit bypasses shutdown).
- Should fix/decide: F11–F12, F14–F18, F21; the rest are low-severity edge
  cases/observations.

## What I did NOT verify (no hardware available)

- No real Nintendo Old/New 3DS or Citra/emulator run of `tnp.3dsx`; no
  devkitARM/libctru compile/link was possible in this environment.
- Actual 3DS LCD orientation/stride (confirmed only by arithmetic against the
  known 240×400 top framebuffer layout), RGB565 display appearance, double
  buffering default (`gfxSetDoubleBuffering` is not called; reliance on libctru
  default), VBlank/tearing behaviour, and whether `gfxSwapBuffers` swapping the
  bottom console buffer loses console text (consoleInit/printf are used for the
  bottom screen).
- Real hardware DSP behaviour: `ndspInit`/`dspfirm.cdc` availability,
  `ndspSetCallback` callback timing/threading, `DSP_FlushDataCache`/linear
  memory behaviour on hardware vs emulator, underrun/latency on Old 3DS,
  `threadCreate` priority/affinity (`0x18`, `-2`) and 16 KB feeder stack.
- Real `sleep`/lid-close and HOME-button transitions, and whether
  `svcGetSystemTick` jumps across sleep; engine dt is clamped to 0.1 s but the
  hardware lifecycle itself is untested. `PAL_Video_Update`'s `exit(0)` path is
  analysed statically only.
- Real SD-card file I/O and FAT directory enumeration order, SD full/error
  behaviour, `setvbuf` on newlib, and `ftell` failure modes.
- Actual retail `.MDS` files (none present): whether retail files set `fmt`
  flags bit 0, whether any use running status, and real block layout/tempo
  values beyond the decompiled `MID_LoadMDS` and the synthetic selftest/fuzz
  inputs. No audio was rendered to a speaker.
- Performance/frame-rate on Old 3DS hardware (software rasteriser + 22050 Hz
  mixer + MDS synth), and memory headroom under the 64 MB Old 3DS budget after
  the 4 MB linear heap + 256 KB stack reservation; `main_n3ds.c` budgets were
  not measured on hardware.
- Any gamepad/touch/soft-keyboard hardware input (the missing `g_charfn`/
  console path is static analysis; no software keyboard was implemented).

---

## Resolution (coordinator, 2026-12-22)

| Finding | Outcome |
|---|---|
| F01, F02, F05, F06, F09, F11, F13 to F19, F21, F23, F24 (zero size) | Hold; fixed |
| F03 | Refuted: `app.rsf` exists and `make cia` builds. The audit copy had left the file out |
| F04 | Now returns 1, the software-path value |
| F07 | Holds: retail refuses flag bit 0. All 21 shipped tracks have flags 0. Now refused; test added |
| F08 | Fixed. Not audible in the shipped music: every track sets its tempo in its first event |
| F10 | Fixed with `PAL_QuitRequested`, which also makes the desktop window's close button work |
| F12 | The sign claim is refuted (libctru's Circle Pad `dy` is positive upwards). Button mask, NULL axes and the wrong comment are fixed. There is no text entry on the console |
| F20 | Held notes are released at the loop seam |
| F22, F25, F26 | Accepted. A missing DSP firmware dump is now logged |

Checked with `mds_selftest` (34 checks, all 21 tracks, address/undefined sanitizers) and by running
levels in Azahar set to Old 3DS. HOME-menu exit, DSP sound and anything on hardware are not tested.
