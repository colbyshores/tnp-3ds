# Verification notes — exit prompt, Save Game keyboard, .moflex movies

Reviewer model: **litellm/deepseek-v4.1-flash**

Reviewed `evidence/change.diff` and the full sources in `src/` and `tools/`. Read-only: no source files were changed. Tests were built and run outside the working tree (in `/tmp`), because the supplied copy does not contain several new files (see “Working-copy note” below); those files were reconstructed from `evidence/change.diff` only for testing.

## Findings

### 1. The 0.5 s “just asked” guard misses most of the keys that answer the exit prompt — medium

`src/engine/engine_subsystems.c:1978` suppresses only `fire` (Ctrl / console A) and, on the console, `PAL_KEY_SPACE` (B). Everything else that reaches the exit through `Input_HandleKey` is allowed through immediately:

- Keyboard: `Enter` and `Space` are mapped by `src/engine/input/input.c:249` to `INPUT_MENU_ACTIVATE`. If the player is pressing Use (`Enter`) or Jump (`Space`) just as an exit script calls `EngineLevel_OfferGoto`/`OfferChoice`, the prompt is accepted in the same frame. `answer_key` does not filter either key at `engine_subsystems.c:1978` and returns them unchanged at line 1984.
- 3DS: `START` arrives as `PAL_KEY_ESCAPE` (`src/pal/n3ds/padkeys.h:51`), and at an exit `engine_subsystems.c:1984` turns that into `ENTER` even within 0.5 s. So pressing START to open the menu at the instant the prompt appears immediately accepts the exit instead. Likewise `SELECT` produces `PAL_KEY_ENTER` on release (`padkeys.h:76`), is not suppressed, and accepts the exit.
- Keyboard `W`/`S` and arrows are also not filtered, so they can change the selected destination during the guard window (`input.c:253-256`).

The test in `src/engine/tests/engine_level_selftest.c:172-175` only exercises `LCTRL` while `EngineLevel_AskedFor()` is 0 (fixed-step test never advances `Engine_TotalTime`), and `engine_second_selftest.c:438-444` only exercises keys after 0.6 s, so neither catches the missing keys. Certainty: high (code path traced; `Input_HandleKey(SPACE,1)` queues `INPUT_MENU_ACTIVATE` and `Engine_Frame`’s frozen branch calls `EngineLevel_MenuAction(INPUT_MENU_ACTIVATE)` at `engine_frame.c:684-688`).

### 2. Escape/START is swallowed and the menu is unreachable while another player is choosing an exit — low/medium

In a network game when the local player is not the chooser (`ENGINE_LEVEL_CHOICE && !chooses()`), `EngineLevel_Choosing()` is false (`src/engine/engine_level.c`), so `answer_key` returns the raw `ESCAPE`. `Engine_HandleKey` cannot open the menu because the state is not RUNNING; it queues `INPUT_MENU_BACK` through `input.c:251-252`. `Engine_Frame` then consumes it in the frozen branch (`src/engine/engine_frame.c:684-688`), and `EngineLevel_MenuAction` discards every action in `src/engine/engine_level.c:1601-1602` without cancelling or opening the menu.

Concrete input: client (or host who is not chooser) in a network game while another player has been asked at an exit; press Escape on keyboard or START on 3DS. The menu does not open and the action is lost for up to the 30 s choice timeout. This is present on both keyboard and 3DS (START does not reach the exit-mapping branch because `EngineLevel_Choosing()` is false, and the raw Escape is discarded). Certainty: high; this behavior predates the new mapping, but it is squarely in the requested Escape/START audit.

### 3. `moflex` test reports `ok` when ffmpeg is absent without testing anything — low

`tools/run_tests.sh:65`:
```
moflex||if command -v ffmpeg > /dev/null; then python3 ...; else echo "OK: no ffmpeg, not tested"; fi
```
Unlike `avi-ffmpeg|m` at line 66, the `moflex` entry has no `|m` need marker. Without ffmpeg (or in an environment where the check fails), the command prints a line containing `OK` and exits 0; `run_tests.sh:92-93` sees rc=0 and a nonempty status line and reports `ok moflex`, not skip/not-tested. With ffmpeg present the reconstructed test does run and passes (3/3 movies equal, 2744 checks, 0 failures), but the no-ffmpeg path is a test that passes without testing. Certainty: high.

### 4. `moflex_selftest`’s mutated-file assertion is tautological — low

`src/pal/tests/moflex_selftest.c:90` checks `CHECK(play(&samples) <= 400)` for each of 1500 mutated files. `play()` itself stops its picture loop at `n < 400` (`moflex_selftest.c:42`) and can only return `-1..400`, so this CHECK can never fail. The mutation section therefore only tests for sanitizer/abort crashes (which is useful under ASAN/UBSAN, but the assertion adds no verification that malformed files are rejected or bounded as intended). The cut-short loop at line 79 is similarly weak for `-1` results (which are allowed by `<= pictures`). Certainty: high.

### 5. `moflex_dump` hardcodes 15 fps for sound slicing, so real-file comparisons are wrong for any other frame rate — low (test tool)

`src/pal/tests/moflex_dump.c:32` uses `(pictures + 1) * m.soundRate / 15u` to decide how many sound samples to dump per video picture. `moflex_ffmpeg.py` generates only 15 fps test movies, so that path passes, but the script explicitly accepts real `.moflex` files as extra arguments (`files = sys.argv[3:]`); a valid 24 or 30 fps `.moflex` will dump a mismatched number of audio samples per frame, and the byte-for-byte audio comparison against ffmpeg will fail even though the decoder is correct. It should use `m.fps`, or compare audio independently. Certainty: high.

### 6. Working-copy note: files added by the diff are missing from this copy — environment/package issue

The diff adds (and the N3DS build/test paths reference) `tools/moflex/make.py`, `tools/moflex/moflex_enc.c`, `src/pal/tests/moflex_ffmpeg.py`, and `src/third_party/mobiclip/{README.md,LICENSE,SHA256SUMS}`, but they are absent from this working copy (`tools/moflex/` does not exist; `src/pal/tests/` has only the two `.c` tests; `src/third_party/mobiclip/` has only the `.c/.h` files). Consequences in this copy:

- `src/pal/n3ds/Makefile`’s `movies` target invokes `$(SRC)/../tools/moflex/make.py`; a 3DS build with an `AVIS` directory fails in `make movies`.
- `tools/run_tests.sh`’s `moflex` test invokes the missing `src/pal/tests/moflex_ffmpeg.py`, so it exits 2 (`BAD moflex`) rather than passing.

The diff itself contains these files; I reconstructed them into `/tmp` to run the tests below. Certainty: high that the files are absent; whether this is a packaging/provisioning artifact or an incomplete change is unknown.

## What I checked and found right

### Hostile `.moflex` / `.avi` container and sound

- `src/pal/common/moflex.c`: reviewed all cursor arithmetic (`next_byte`, `go`, `number`, `length`, `block_begin`, `piece`, `packet`), block/stream descriptor limits, `size - pos` guards, monotonic cursor progress and hop bounds. Stream numbers are only compared, never used as table indices. Packet length is capped against `cap - *got`; `length`/`number` cannot move the cursor backwards or past `m->size`. `Moflex_Open` validates width/height (16-aligned, 16..640/480), fps 1..60, audio rate 4000..48000 before allocation/client use. `Moflex_BufferSize` is bounded for the accepted dimensions.
- `Moflex_ReadSound`: `soundLeft = (soundGot - 4) * 2` is samples vs nibble bytes correctly; index `sound[4 + soundAt/2]` maxes at `soundGot-1 <= 4099` (array 4100); step/guess and IMA arithmetic stay within int; `soundGot` is capped by `packet`; hops bound partial-packet scans. 16-bit output counts are samples consistently: `P.slice` is `int16_t[AVI_SOUND_SLICE]`, `refill` passes sample counts, desktop `SDL_QueueAudio` uses `n*each`, N3DS `nsamples=n` and byte copy/flush use `n*2`. Narrow AVI 8-bit path still uses `each=1` and byte counts.
- `Mobiclip`: checked motion-vector bounds for luma and subsampled chroma including odd/negative vectors and all interpolation modes; `move` array has 67 entries for width up to 1024 and max index `x/16+3 <=66`; `which` indices stay within `pre[32]`; `residual` bounds `pos < size*size` before indexing `z[pos]`/`mat[z[pos]]`; table indices are range-checked for `g_mv`/`g_rl` symbol lookup (`0` rejection, `mv_len`/`bits0` tables); `residual`’s `quantizer < 64` guard keeps the worst-case signed multiply bounded and deliberate (for `q >= 64` it drops scaled coefficients instead of overflowing — no memory error); inverse transform worst-case growth stays below `INT_MAX` (computed 536M bound).
- Fuzzed the decoder and container with ASAN/UBSAN: direct `Mobiclip_Picture` random/structured inputs, mutated real `.moflex` (header and payload focused), random structured containers: no ASAN/UBSAN findings, no hangs under timeouts.
- Checked the residual code table behavior against ffmpeg: I-frame table=1 followed by P-frames matches ffmpeg (the decoder’s per-frame reset to table 0 is consistent with ffmpeg behavior; my first patched-encoder test using table 1 on P frames was rejected by both decoders identically).
- `avi_play.c` / desktop/N3DS backends: `PAL_AVI_Close` stops sound before `g_aviBackend.close()`, frees `P.mem` afterwards, then zeroes `P`; no callback touches `P.own` after `PAL_Mem_Free(P.mem)`; `P.own` and all decoder buffers live inside `P.mem` at an aligned offset with sufficient slack. `PAL_AVI_Open` failure paths close the partially opened movie. Native branch sets `width/height/fps/soundRate/soundEnd/cram`, and `PAL_AVI_Info` returning `frames=0` for native is not used by the engine (native `draw` returns before the fade/index calculations).
- Ran `avi_selftest` built with ASAN/UBSAN: 41,327 checks, 0 failures; ran a custom native `.moflex` through `PAL_AVI_Open`/`Info`/`Start`/`Frame`/`Show`/`Close` under ASAN/UBSAN (30 frames shown, close leaves `PAL_AVI_Info` NOTREADY) with no issue.

### N3DS movie code

- Cross-compiled `pal_n3ds_avi.c`, `moflex.c`, `mobiclip.c`, `avi_play.c` with devkitARM (`-Wall -Wextra`, no warnings).
- Y2R: conversion params fully initialized (`ROTATION_NONE`, RGB565, BT.601 scaling, line width/lines set); sending/receiving sizes match plane allocations (`luma`, `luma/4`, `luma*2`); receiving transfer unit `w*2*8` bytes is a divisor of the RGB565 image size because `h` is a multiple of 16; source planes flushed before conversion; `V.line` invalidated before/after conversion; top buffer flushed before `n3ds_top_ready`.
- Y2R lifecycle: `y2rInit`/`y2rExit` are balanced on both success and error paths; `V.done` handle is closed in `show_end` and `V` is zeroed; `StopConversion` is called on timeout and on close; `show_begin` resets prior state before reinitializing. `show_end` is called from `movie_close`, so closing an AVI or native movie always stops any converter and frees `V.line`.
- Top buffers: after the conversion wait succeeds, `n3ds_top_take()` is always paired with `n3ds_top_ready()`; the timeout path returns before taking a buffer. Bounds in the transpose loop are in range for any accepted `w<=400,h<=240` (multiples of 16), and `to` writes fit the left half of a top buffer.
- DSP sound: linear allocation is `5 * AVI_SOUND_SLICE * 2` bytes with 8192-byte strides; wide `memcpy` copies at most 4096 samples (8192 bytes) per buffer; `nsamples` is samples; flush length is `n*2` bytes wide / `n` bytes narrow; `done`/`heard` count samples. Cache flush/linear heap alignment and `N3dsAudio_MovieHold/Release` pairing on normal close (and on `sound_open` allocation/init failure) are consistent.
- HOME/sleep: `on_apt` suspends pad keys and `top_back` resends the last top buffer and bottom screen; `top_back` uses `pace_back`, which cannot pick a buffer currently being written. I found no memory error here. (I could not run this on 3DS hardware.)

### Exit/key/menu behavior

- Traced `answer_key` in every listed state: normal menu (A/SELECT activate, B/START back; keyboard Enter activate, Escape back), menu typing (raw keys so START/Escape exits typing, Enter/SELECT commits; A/B do nothing), remap capture waiting (raw keys so A/B/others can be bound, START/Escape cancels), remap question (A/SELECT yes, B/START no/cancel), exit choosing (A/START/SELECT or Ctrl accept, B/Escape cancel), ENDED (Escape/START or Space/Enter leave/continue according to client flag), client in running/choosing network game, and someone else choosing. Apart from Findings 1 and 2, the key mappings are reachable and releases clear `held`/input state; suppressed down events are not fed to `Input_HandleKey`, and release events still clear correctly.
- `EngineLevel_OfferGoto` writing `L.choice[0]`/`L.choices`/`L.selected`: checked all readers. `EngineLevel_Choices` now returns the one-element list only in GOTO; `EngineLevel_Accept` for GOTO ignores the array (except the existing client-at-exit branch), `EngineLevel_Asked` still requires CHOICE so host list serialization is unchanged, save/load does not read the array, `EngineBots_AtExit` only loops on CHOICE, and the next `OfferTo` zeroes/copies the full array. No stale-array corruption found in reachable flows. Minor edge: an invalid GOTO target (`World_LevelForName <= 0`, e.g. `spawnLevel(0)`) leaves `choices=0`, so the second screen stays on the map page while the first screen/keys still treat it as an exit; not memory-unsafe.
- MENU_SAVE keyboard path: empty slots prefill `levelTitle` only when a host keyboard exists, `entry_begin`/`entry_set` cap at `ENTRY_MAX` (31), cancel (`k==0`) explicitly clears `g_typing`, host backend failure (`k<0`) leaves typing state for the key fallback, and `Menu_Close`/`Menu_Back`/`open_screen` clear typing. No row left stuck in typing in normal or cancel paths. Tested with `menu_selftest`: 222 checks, 0 failures (including the new keyboard accept/refuse/error tests).
- Reconstructed `moflex_ffmpeg.py` test: 3/3 movies byte-equal to ffmpeg, `moflex_selftest`: 2744 checks, 0 failures. `avi_selftest`: 41,327 checks, 0 failures. Cross-compiles of changed 3DS/common files clean.

### Remaining notes

- No memory-safety, use-after-free, endless-loop, Y2R handle/state, picture-buffer leak, or sound-size mismatch was found in the movie paths beyond the test-tool issues above.
- The `moflex` code and `mobiclip` rewrite are careful about hostile inputs; the only real behavioral defects I found are in the key guard and remote-choice key swallowing, plus the test/packaging issues listed above.

## Resolution (2026-12-25, the drafter, not the reviewer)

| # | Answer |
|---|---|
| 1 | Fixed: within half a second of the question every key but F1 to F12 is ignored, on both machines. Recorded keys (`--script`) are exempt, but for fire, which no recording knew as an answer. Tested in `engine_level_selftest.c` |
| 2 | Fixed: Escape and START open the menu while somebody else is asked. Tested in `engine_netgame_selftest.c` |
| 3 | Fixed: the suite is reported as skipped without ffmpeg |
| 4 | Fixed: the useless comparison is gone; it is counted instead how many damaged movies still play to their end |
| 5 | Fixed: the movie's own rate |
| 6 | The copy the reviewer was given left those files out (the script that makes it knew neither `tools/moflex` nor `.py` files); they are in the repository. The reviewer rebuilt them from the diff |
| minor edge | An exit to a level without a title: the page stays the map, the first screen and the buttons say what to do. Left so; no script of the game does it |
