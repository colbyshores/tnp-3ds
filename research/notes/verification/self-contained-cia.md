# Verification: self-contained CIA and no-picture-on-close

- Model: litellm/deepseek-v4.1-flash
- Date: 2026-12-26
- Scope: evidence/change.diff — (1) no picture begun after close; (2) installed .cia carries game files in RomFS.
- Method: static review of evidence/change.diff and the working tree; no builds, no execution. libctru 2.7 headers/archive and makerom in the environment were inspected read-only to check syscall numbers, services, and ndspInit.

## Findings

### F1. The 8-second last-resort kill also fires against a healthy, slow shutdown
- Files: `src/pal/n3ds/pal_n3ds.c:873-878` (`CLOSING_MOST`, `last_resort`), `src/pal/n3ds/pal_n3ds.c:881-887` (`closing`), `src/pal/n3ds/pal_n3ds.c:133-134` (documented 0.7–3.8 s card stalls).
- Failure: `closing()` starts a detached thread that sleeps exactly 8 s and then unconditionally calls `svcExitProcess()`. On shutdown the engine performs `settings_save()` (`src/engine/engine_subsystems.c:2598-2604`, `src/engine/config/userdef.c:115-157`: read old file, open TEMP, write, `fsync`, rename dance on SD) and `PAL_Shutdown()` joins the log writer, whose `log_flush()` does `FSFILE_Write(..., FS_WRITE_FLUSH)` (`src/pal/n3ds/pal_n3ds.c:136-143`, `210-226`). With the SD stalls of up to 3.8 s that this same file documents, several sequential FS operations can exceed 8 s, so a normal "Close" is force-killed mid-settings-write or mid-log-flush and the last settings/log lines are lost (and a process killed during FAT metadata updates risks a corrupted file/card state). The comment at line 871 ("the settings are written long before that") is not true on a slow card: settings are written in `Engine_ShutdownSubsystems` on every orderly exit, after the watchdog has already been armed.
- Note: `threadCreate` return is discarded (`pal_n3ds.c:886`), so if creating the watchdog thread fails there is no fallback at all.
- Severity: Medium (potential data/log loss on normal close; no timeout extension or completion check).
- Status: CONFIRMED (unconditional 8 s kill; slow-card trigger is the documented environment).

### F2. Close is only observed on the main thread, so an in-flight GPU job or blocking FS call prevents the watchdog from ever being armed
- Files: `src/pal/n3ds/pal_n3ds.c:874-887`, `src/pal/n3ds/pal_n3ds.c:889-901` (`system_turn`: `jobs_wait()`/`n3ds_gpu_idle()` before `aptMainLoop()`), `src/pal/n3ds/pal_n3ds.c:1000-1007` (`on_apt` ignores `APTHOOK_ONEXIT`), `src/pal/n3ds/pal_gpu_n3ds.c:920-934` (`PAL_Gpu_Show`: `PAL_Gpu_Wait()` and `n3ds_top_turn()` before the new quit check), `src/pal/n3ds/pal_n3ds.c:939-953` (`finish()`/`present()` never check quit).
- Failure: `g_quit` is only set in `closing()`, which is only reached from main-thread paths (`system_turn` after `jobs_wait()`/`n3ds_gpu_idle()`/`top_wait()`, `board_after`, `PAL_Input_KeyboardDone`). If the system closes the program while the main thread is blocked in `jobs_wait()` waiting for a `draw` job already running on the helper thread (the job itself waits for GPU events), or in a slow/blocking FS operation, `aptMainLoop()` is never called, `g_quit` stays 0, `closing()` never runs, and `last_resort` is never created. That is exactly the "Closing suspended software" hang the commit targets. The new `PAL_Gpu_Show` guard is placed after `PAL_Gpu_Wait()`/`n3ds_top_turn()`, so a picture queued before close is still waited for; `draw()`/`finish()`/`present()` have no quit check and no abandonment path. Handling `APTHOOK_ONEXIT` (or arming the watchdog from the APT event callback / checking quit inside the before-wait points) would close this window.
- Severity: High (the original hang can remain when close arrives during a frame's GPU job or a blocking FS call).
- Status: PLAUSIBLE (timing/state-dependent; the missing paths are confirmed in code).

### F3. `top_back()` still presents a picture without checking `g_quit`
- Files: `src/pal/n3ds/pal_n3ds.c:436-449` (`top_back`), `src/pal/n3ds/pal_n3ds.c:1005-1006` (`on_apt` calls it on ONRESTORE/ONWAKEUP when `gspHasGpuRight()`).
- Failure: After `closing()` has set `g_quit`, a late `APTHOOK_ONRESTORE`/`APTHOOK_ONWAKEUP` (or a restore racing the close request) still runs `top_back()`, which re-registers the VBlank callback, calls `top_send()` (`gspPresentBuffer`) and `gfxScreenSwapBuffers()`. That is a new presentation after the program was told to close, contradicting the guarantee stated in the comment at lines 867-871 and touching GSP after the chip may already be gone. `top_back` also has no `PAL_QuitRequested()`/`board.away` guard.
- Severity: Medium (can present/touch GSP while closing; exact APT ordering varies by firmware).
- Status: PLAUSIBLE (missing guard confirmed; triggering APT event order not proven here).

### F4. Movie path starts Y2R conversion and waits up to 100 ms before honouring the quit flag
- Files: `src/pal/n3ds/pal_n3ds_avi.c:229-244`.
- Failure: If `g_quit` is already set when `movie_show()` runs (or is set during `n3ds_top_turn()`), the code still calls `show_begin()` (which may call `y2rInit()` and Y2R configuration), issues `Y2RU_SetSending*`/`Y2RU_StartConversion()`, and only then tests `PAL_QuitRequested()` after `svcWaitSynchronization(..., 100 ms)`. It never captures a GPU picture, so this is not the main hang, but it does begin a Y2R conversion after close and can add up to 100 ms plus a Y2R service call while the system is tearing services down. A quit check before `show_begin()` and before `Y2RU_StartConversion()` would avoid touching Y2R at all.
- Severity: Low.
- Status: PLAUSIBLE (logic confirmed; failure depends on Y2R behaviour during close).

### F5. Silent omission of game data from the CIA: `make cia` can succeed without movies, music, demos, or texture packs
- Files: `src/pal/n3ds/Makefile:58-61` (`movies` prints "left out" and exits 0 on missing AVIS/ffmpeg), `src/pal/n3ds/Makefile:69-72` (`music` prints "none ... left out" and exits 0 when no Music dir), `src/pal/n3ds/Makefile:80-85` (`romfs` copy loops and `[ ! -f ... ] || cp` conditionals silently skip missing DEMO/AVIS/Music/paks), `tools/hd/packs.sh:12-13` (preflight missing numpy/Pillow/tex3ds or TNP.VPK prints "left out" and exits 0).
- Failure: None of these steps fails the build. A machine without ffmpeg, without a Music directory, without Python imaging deps/tex3ds, or with a differently-cased/missing AVIS directory still gets `make cia` exit 0, a RomFS with no `AVIS/*.moflex`, no `Music/*.dsp`, no `Textures/HD.pak`/`Original.pak`, and/or missing `DEMO*.DEM`. The installed game then silently skips cutscenes/recordings and falls back to MIDI/VPK textures, while the docs/comments claim the CIA carries all of them. The `romfs` recipe also copies over an existing tree without pruning (`Makefile:75`), so old files from a previous `GAME` stay if `make clean` was not run. The per-line `@for ...; do [ ! -f "$f" ] || cp ...; done` also hides a failed `cp` if a later glob match succeeds.
- Severity: Medium (silently incomplete "complete" artifact).
- Status: CONFIRMED (control flow and exit statuses read directly in Makefile/packs.sh).

### F6. Music/texture-pack staleness checks can package stale or missing tracks/textures
- Files: `src/pal/n3ds/Makefile:68-72` (music up-to-date test), `tools/hd/packs.sh:22-27` (`one` up-to-date test), `tools/hd/packs.sh:15-21` (`TNP_HD/art/ready` extraction cache).
- Failure: `music` is considered up to date solely by `find "$(MUSIC)" -newer $(OUT)/Music/ready`; it does not hash or compare the track list, does not rebuild when `cdmusic.sh` or `dspadpcm` changes, ignores source files whose mtime is older than `ready`, and never removes `.dsp` files for deleted tracks (so they are copied into the RomFS). `packs.sh one` considers a pack up to date by existence plus webp/`*.py` mtimes only: changes to `hd_rules.tsv`/`hd_materials.tsv`, to the C compiler, or to `TNP.VPK`/`GAME` do not rebuild it, and the extracted original textures are cached under `TNP_HD/art/ready` forever. In particular `Original_3ds.pak` is built from that extraction cache, so rebuilding with a different/modified `TNP.VPK` without `make clean` silently installs the previous copy's original textures. (Conversely, any newer webp also forces a pointless rebuild of `Original_3ds.pak`, which does not use assets/hd at all.)
- Severity: Low-Medium (stale content, no crash).
- Status: CONFIRMED (logic in Makefile/packs.sh).

### F7. Installed-CIA audio and the RomFS music need `sdmc:/3ds/dspfirm.cdc`; without it all DSP audio is dead despite Music being in the RomFS
- Files: `src/pal/n3ds/pal_n3ds_audio.c:63-79` (`dsp_up`/`ndspInit`), `src/pal/n3ds/pal_n3ds_music.c:298-308` (`PAL_CD_Init` returns `PAL_NOTAVAILABLE` if `N3dsAudio_MusicHold()` fails), `src/pal/n3ds/main_n3ds.c:6-8` and `src/pal/n3ds/app.rsf:1-2` ("needs nothing on the card").
- Failure: libctru 2.7's `ndspInit` first tries to read `/3ds/dspfirm.cdc` from SDMC; if that fails it falls back to `envGetHandle("hb:ndsp")`, which only exists in a homebrew-loader environment (`envGetHandle` returns 0 when `__service_ptr` is NULL, i.e. for an installed CIA). So on an installed title without `/3ds/dspfirm.cdc` (normal Luma3DS usually dumps it, but not guaranteed/on other CFW) `ndspInit` fails, `PAL_CD_Init` never creates the music reader thread, and CD music placed in the RomFS, movie sound, MIDI and effects are all silent. The code comment in `pal_n3ds_audio.c` acknowledges the firmware dump, but the new RomFS/comment says the installed game needs nothing on the card; the audio dependency on an SD file remains.
- Severity: Medium (complete silence, and RomFS music effectively unused, on configurations lacking the dump).
- Status: CONFIRMED (ndspInit control flow verified in libctru archive; trigger is absence of SD file).

## Checked items that are NOT defects (or are mitigated)

- **`M.fd` before first track**: `M` is zero-initialized (`fd = 0`), but `PAL_CD_Init` sets `M.open = 0` and the reader never calls `read_at`/`shut` on an open file before `begin()`; `begin()` does `shut()` (no-op while `open == 0`) and then sets `M.fd = -1` before either branch. No `close(0)`/stale-fd path found.
- **File handles across tracks / HOME / sleep**: `shut()` closes either `M.fd` or `FSFILE_Close(M.file)` based on `M.fd`, `begin()` resets `M.fd` to -1, and only the reader thread touches `M.fd`/`M.file`; `PAL_CD_Shutdown` joins the reader before freeing buffers. `M.fd` is left stale after close, but `M.open` is cleared and the next `begin()` overwrites it. No double-close or leaked handle path found. (Suspend/HOME freezing threads also leaves handles valid; no code closes them behind the reader's back.)
- **Concurrent RomFS readers**: libctru's `romfs_dev` uses per-open state and thread-local `__ctru_dev_path_buf`/`__ctru_dev_utf16_buf` (TLS relocations verified), and the music thread uses its own fd; no shared file cursor or global path buffer race found between the music reader and main-thread VPK/DEMO/texture reads.
- **Case-sensitive names in RomFS**: `Engine_MediaRoot` derives root `romfs:` from `romfs:/TNP.VPK`; `find_kind` tries `AVIS` first and matches `UPPER.moflex` (make.py output), `find_demo` tries uppercase and matches `DEMO1..3.DEM`, `cd_find` tries `Music` and `look()` matches `TrackNN.dsp` case-insensitively while `PAL_CD_Play` builds `Track%02d.dsp`, matching `cdmusic.sh`, and `texture_pack` asks for `Textures/HD.pak`/`Original.pak`, matching the Makefile copies. All ROMFS names line up.
- **Services/syscalls vs app.rsf**: all syscalls used by the code and by the libctru modules it links (thread/sync/event/memory-block/IPC/APT/DSP/GSP/HID/FS/SOC/Y2R/NDSP) are in 1–61, all of which are granted, plus 84 (`FlushProcessDataCache`). Services used are granted: `APT:U`, `ac:u`, `cfg:u`, `dsp::DSP`, `fs:USER`, `gsp::Gpu`, `hid:USER`, `ptm:u`, `ptm:sysm`, `soc:U`, `y2r:u`; `csnd:SND` removal is safe because libctru 2.7 `ndsp` references no CSND service (`dsp::DSP` only). The omitted `am` dependency matches the proven `n2o_remix` RSF (which also omits `am` while listing `APT:U`, and omits `fs` too), so it is not flagged here; note that `y2r:u`/`camera`, `DirectSdmcWrite` and `FlushProcessDataCache:84` are **not** in that n2o baseline, so the "proven on consoles" comment overstates what was proven for those additions (camera TID 0x1602 does match the Y2R host module).
- **`svcFlushProcessDataCache` failure**: even if the installed kernel refuses/flushes an invalid range, `n3ds_flush` falls back to `GSPGPU_FlushDataCache` (`pal_n3ds.c:364-368`), so failure is not fatal; setting `g_direct = 1` for all non-homebrew only costs a failing syscall per flush in that case. The syscall number (0x54 = 84) is correct per libctru `svc.o`, and makerom accepts syscall numbers up to 0xB8.
- **`PAL_Video_Update`/`UpdateAfter` skipping jobs on quit**: dropping the remaining job/callback after `system_turn()` sets `g_quit` is acceptable on the shutdown path (engine loop exits on next check); no state required for cleanup was found in those callbacks.

## Verdict

CHANGES NEED REVISION before accepting as complete. The two headline mechanisms are directionally right, but:
1. The close watchdog is armed too late (only after main-thread observation, after `jobs_wait()`/GPU waits) and is too blunt (unconditional 8 s `svcExitProcess()` against a shutdown path that can legitimately exceed it on the SD card speeds documented in the same file); `top_back` and the movie/Y2R path still touch presentation/conversion without a `g_quit` guard. F1/F2/F3 should be fixed before relying on this for the "Closing suspended software" hang.
2. The RomFS CIA build can silently produce an incomplete package (missing movies/music/demos/HD/Original packs) because `movies`, `music`, `packs.sh` and the `romfs` copy loops exit 0 on missing inputs, and music/Original-pack caches are mtime-only. Either fail the build on missing game inputs or check/print a manifest of what was packed.

No blocking defect was found in the RomFS path/name mapping, the fd lifetime across tracks, concurrent RomFS reads, or the syscall/service whitelist for the code as written (F7 is an environment dependency on the DSP firmware dump, not a missing service entry).

## What came of it (the drafter, 2026-12-26; not reviewed again)

| | |
|---|---|
| F1 | Changed: 20 seconds instead of 8, counted from the system's order |
| F2 | Changed: the last resort is a thread that runs from the start and asks `aptShouldClose()` itself, so it does not need the game's thread. A stuck game still means 20 seconds of waiting. Not seen on a console |
| F3 | Left: `top_send` and the swap only write into memory shared with the graphics service, nobody waits for an answer. Said so in the code |
| F4 | Changed: asked before the converter is touched |
| F5 | Changed: `make romfs` names what is missing and stops, unless `PARTIAL=1` |
| F6 | In part: a newer `cdmusic.sh` or `TNP.VPK` makes music and textures anew. The rest is `make clean` |
| F7 | Known, `docs/HARDWARE-TEST.md` says so; the same for every homebrew program with sound |
