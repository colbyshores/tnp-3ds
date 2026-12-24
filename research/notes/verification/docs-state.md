# Verification: docs state (docs/, src/engine/README.md)

Model: litellm/deepseek-v4.1-flash
Status: complete. Read-only review; only this file was created. No builds or simulations run.

Scope: the post-update documents (`docs/*.md`, `src/engine/README.md`) against `evidence/change.diff`,
`evidence/commits.txt`, `evidence/verification/*.md`, `evidence/whole_game_emulated.txt`,
`evidence/replays.txt`, `evidence/hw/*.args`, and the corresponding C sources under `src/`.

---

## Findings

### F1 (MEDIUM) PD-WM4 is described as always throwing at 20 fps; the code only clamps short steps
- **File:** `docs/CONFORMANCE.md:268`
- **Wrong:** "`world_motion.c` PD-WM4: MISSION's catapult always throws as at 20 frames a second."
- **Right:** `throw_step()` uses `dt` whenever `dt >= THROW_STEP` (`0.05f`) and only substitutes
  `0.05f` for shorter steps. It is a step of *at least* 1/20 s, not "always as at 20".
  Concrete input: 10 frames/s, `dt = 0.1` -> `world_motion.c:173` returns `dt = 0.1`, not `0.05`.
  The code's own decision text says "by a step of at least THROW_STEP" (`world_motion.c:27-30`).
- **Evidence:** `src/engine/world/world_motion.c:52,165-179`;
  `evidence/verification/catapult-throw.md:179-186` ("for 10-20 steps/s dt >= 0.05, so `throw_step`
  returns `dt` ... the rule does nothing there"). The audit also notes the 1e-4 threshold, so
  even the "short step" rule has a limit.

### F2 (MEDIUM) Five-place picture-difference range 0.7–1.4 does not match the cited five-place table
- **Files:** `docs/CONFORMANCE.md:186-187`, `docs/GPU-RENDERER.md:157`, `docs/PROJECT-SPEC.md:385`
- **Wrong:** the port's look "original" differs from the captures "by 0.7 to 1.4 of 255 on average at
  five places"; `PROJECT-SPEC.md` cites `research/notes/analysis/d3d-mode.md` for this, and
  `CONFORMANCE.md` calls it "(measured on `5df780a`; 1024x768, without sprites and status bar)".
- **Right:** the only five-place static-world comparison in `d3d-mode.md` §8.1 reports
  NUCLEAR east 0.9, NUCLEAR south 0.7, NUCLEAR GAMMA 0.4 1.1, MISSION west 0.55, MISSION east 0.45
  (range **0.45 to 1.1**, not 0.7 to 1.4). That table was produced by "a small renderer of ours",
  not the port on `5df780a`; no `5df780a` picture-difference output or screenshot measurement exists
  in `evidence/` (searched `evidence/verification/` and `evidence/`).
- **Evidence:** `research/notes/analysis/d3d-mode.md:425-451`; no matching log under `evidence/`.

### F3 (MEDIUM) DOWNTOWN memory figures conflict with `whole_game_emulated.txt` (53 KB is ZOO, not DOWNTOWN)
- **Files:** `docs/PORT-3DS.md:57-61`, `docs/PORT-3DS.md:63`, `docs/GPU-RENDERER.md:126-127`,
  `docs/HARDWARE-TEST.md:30`
- **Wrong:** the memory table says for DOWNTOWN, on `8650fa3` emulated: video free after loading
  **53 KB**, linear free **7354 KB**, least linear during the run **5874 KB**. `HARDWARE-TEST.md:30`
  repeats "In the emulator only 53 KB of the chip's own memory were left" for DOWNTOWN.
- **Right / conflict:** the only emulator log in evidence (`whole_game_emulated.txt:28-29`) says
  DOWNTOWN left **59 KB** of video memory and **7348 KB** of linear memory, with "(4984 at the worst)";
  **53 KB** is ZOO (`:18-19`, `:24-25`). The final log line gives "at least 4257 KB of linear memory"
  (`:64`). `PORT-3DS.md:176` itself correctly reports "video memory 53 KB (ZOO)" for the whole-game
  run, so the table's 53 KB for DOWNTOWN contradicts its own whole-game sentence if both describe the
  same run. COMPANY's 965 KB / 9709 KB match `:7`, but the least-linear 6946 KB does not appear there
  (`:7` says 9709 at the worst for the first load; whole-game final worst 4257).
- **Caveat (unverified):** the table could be from a standalone 540/600-frame DOWNTOWN run (and the
  1381-frame COMPANY run) whose log is not in `evidence/`; in that case the table must say which run,
  and there is no evidence for 53/7354/5874/6946. As written it reads as the same emulated state/run.
- **Evidence:** `evidence/whole_game_emulated.txt:7,18-29,64`;
  `docs/PORT-3DS.md:55-63,176`; `docs/GPU-RENDERER.md:126`; `docs/HARDWARE-TEST.md:30`.

### F4 (MEDIUM) Whole-game timing claims are absent from the log; "all frames" excludes 60 frames; 2.8 ms is not a logged field
- **File:** `docs/PORT-3DS.md:171-175`
- **Wrong (precision):** "Mean over all frames, level loads included: 19.4 ms, of which 2.8 are the
  test's own". The log's `PROF all>60 n=64440` covers frames after the first 60 of 64,500
  (`all>60` drops frames 1-60 by construction: `engine_frame.c:1276-1290,1312`).
  The closest logged field is `other=2.90`, not 2.8 (`whole_game_emulated.txt:61`); nothing labels
  a 2.8 ms test overhead.
- **Wrong (no evidence):** these specific figures from the same paragraph are not in
  `evidence/whole_game_emulated.txt` or any other evidence file: "7 of 1,048 stretches of 60 frames
  in play were over 33.3 ms", every per-level value (DOME 10 ... MISSION 20), "slowest single frames
  in play took 80 to 92 ms (DOWNTOWN, MISSION, COMPANY, GENERATE)", lower bound "3.1 s" for a level
  load, "three times a level exit held the picture for 0.5 to 1 s", and "in the same order as on the
  desktop". The log supports total=19.44, worst=7099.8, n=64440, counters 760394/353009, 27 starts,
  4257 KB and ZOO 53 KB (`:61-64`) and nothing more granular.
- **Right:** total 19.4 ms, worst 7.1 s, 27 starts, counters, 4257 KB and 53 KB (ZOO) match the log;
  the rest should be attributed to a named analysis/log or marked unverified.
- **Evidence:** `evidence/whole_game_emulated.txt:61-65`;
  `src/engine/engine_frame.c:1241-1315`.

### F5 (MEDIUM, followability) HARDWARE-TEST cannot be executed from the files in `evidence/hw` alone
- **File:** `docs/HARDWARE-TEST.md:12-13,20-32,38,57`
- **Wrong:** §1 says "Copy the folder `3ds` of the test package" but no such folder, test package,
  build of `tnp.3dsx`, or contents list exists in this copy. All six runs plus `whole.args` refer to
  scripts `spot.txt` (run1-3) and `play.txt` (run4-6, whole) that are **not** in `evidence/hw` and
  not mentioned or described anywhere in the doc. §3 says start `tu1` and keep `unit1.txt`, but
  `tu1` has no source, location or build instruction in the repo/evidence (only mentioned in
  `CONFORMANCE.md:67` and `HARDWARE-TEST.md:38`), and "top of the card" does not give a path.
  The copy step also omits `AVIS/` movies, which `PORT-3DS.md:20` says are needed for cutscenes
  (the scripted `whole.args` would skip them). Run4's "first eight levels" cannot be checked without
  `play.txt`.
- **Right:** a newcomer holding `evidence/hw/run1..6.args`, `whole.args`, `play-new.args`,
  `play-old.args` has only flags; every run needs external scripts (`spot.txt`, `play.txt`), the
  `tu1` executable, and the `3ds` package/AVIS media. Provide an inventory with where each comes from
  (and how to build/install `tnp.3dsx` and `tu1`), or include the scripts in the package/hw folder.
- **Evidence:** `evidence/hw/*.args` (all nine files); `src/pal/n3ds/main_n3ds.c:22-39`
  (base argv and `tnp.args`); `docs/PORT-3DS.md:8-20`; repository tree has no `3ds/`, `tu1`,
  `spot.txt`, `play.txt` (`find`).

### F6 (LOW) PROJECT-SPEC still calls the second renderer "(in progress)"
- **File:** `docs/PROJECT-SPEC.md:7`
- **Wrong:** "the owner asked for a second renderer on the graphics chip with coloured light, beside
  the software one (in progress)."
- **Right:** the same document's status table (`:384,390`) lists two renderers present and GPU
  timings on `8650fa3`; `CONFORMANCE.md:27-28` and `PHASE3-TRACKER.md:21` call the 3D-card renderer
  done (only names over players open, no console run). Only hardware verification remains open.
- **Evidence:** `docs/PROJECT-SPEC.md:7,384,390`; `docs/CONFORMANCE.md:27-28`;
  `docs/PHASE3-TRACKER.md:21,30`.

### F7 (LOW) Commit/recording provenance is stale against `commits.txt`
- **Files:** `docs/CONFORMANCE.md:3,398,408`, `docs/PORT-3DS.md:3`, `docs/PHASE3-TRACKER.md:332-333`
- **Wrong:** documents claim "State of commit `8650fa3`", "Documents brought to `8650fa3`", and the
  four recordings "made on `bb848aa`" / replayed "as on `bb848aa`".
- **Conflict:** `evidence/commits.txt:1` is `caa569b playthrough: all four recordings made anew on
  the present movement, SEWER now through to NUCLEAR`, newer than `8650fa3` (`:2`) and `bb848aa`
  (`:3`). The documents already report the new `mission_sewer` result "ends in NUCLEAR"
  (`CONFORMANCE.md:91,405`) and 23,300 frames matching `replays.txt`, i.e. the caa569b recording
  state, while still naming `8650fa3`/`bb848aa`. Route headers also say `bb848aa`
  (`tools/playthrough/routes/*.keys:1`), so either the headers and docs were not updated to caa569b
  or the commit attribution is wrong. Not a behaviour bug, but the provenance chain is inconsistent.
- **Evidence:** `evidence/commits.txt:1-3`; `evidence/replays.txt`;
  `tools/playthrough/routes/mission_sewer.keys:1`; `docs/CONFORMANCE.md:3,91,398,405,408`.

### F8 (LOW) Memory-budget pointer names files that do not contain all the values
- **File:** `docs/PORT-3DS.md:53`
- **Wrong:** "The values are in `src/pal/n3ds/Makefile` and `main_n3ds.c`."
- **Right:** 8 MB bake cache and 6 MB sprite cache are in `src/pal/n3ds/Makefile:34`;
  linear 14 MB / stack 256 KB are in `src/pal/n3ds/main_n3ds.c:16-17`; bake budget 64K in
  `Makefile:33`; but Main zone 16 MB comes from `CONFIG_DEFAULT_ZONE_MB` in
  `src/engine/config/config.h:64-66` (and `engine_main.c` default), not from either n3ds file.
- **Evidence:** `src/pal/n3ds/Makefile:33-39`; `src/pal/n3ds/main_n3ds.c:16-17`;
  `src/engine/config/config.h:64-66`; `src/engine/config/config.c:52,196`.

### F9 (LOW) "Multiplayer is greyed out" is not what the main menu does
- **File:** `docs/CONFORMANCE.md:302`
- **Wrong:** "Multiplayer is greyed out."
- **Right:** `Menu_ItemGreyed()` for `MENU_MAIN` only greys Save when not in a game
  (`menu.c:566-568`); the main menu `Multiplayer` entry is active and `Menu_Activate()` opens
  `MENU_MULTI` (`menu.c:804`). Only `Host Game` / `Join Game` inside that screen are greyed by the
  note "Network games are not in this port" (`menu.c:595-596`). Wording should say the Multiplayer
  submenu's Host/Join entries are greyed.
- **Evidence:** `src/engine/menu/menu.c:63-71,574-596,801-805,858-860`.

### F10 (LOW) "All four mips of the TEX" is not true for small textures
- **File:** `docs/GPU-RENDERER.md:99-100`
- **Wrong:** "Textures: all four mips of the TEX, chosen and blended by the GPU for each pixel".
- **Right:** `load_textures` only loads mips while side length is at least 8
  (`gpu_scene.c:210-215`: `while (n < TEX_MIP_LEVELS && w >> n >= 8 && h >> n >= 8)`), so a 16x16
  texture has 2 mips, 8x8 has 1; the selftest itself expects `side>=64 ? 4 : side>=32 ? 3 : ...`
  (`gpu_scene_selftest.c:857`). Wording should be "mips down to 8 texels a side".
- **Evidence:** `src/engine/gpu/gpu_scene.c:210-215`; `src/engine/gpu/tests/gpu_scene_selftest.c:853-857`.

---

## Unverified claims (no evidence in the provided logs/audits; not asserted wrong)

- `docs/PORT-3DS.md:120-164`: all 3D-card/software frame-time tables (14.47/49.3, 11.20/19.6,
  four-place tables, per-map table, gunfight/DEMO1 numbers) and their footnotes have no raw logs in
  `evidence/`; cannot be checked against anything supplied.
- `docs/PORT-3DS.md:171-175`: the derived per-level timings, 1,048 stretches, 80-92 ms play frames,
  3.1 s minimum load, 0.5-1 s exit holds and "same order as on the desktop" are not in
  `whole_game_emulated.txt`.
- `docs/PORT-3DS.md:107`: "A redraw costs 22 ms (e453471; 63 before)" - no measurement artifact.
- `docs/GPU-RENDERER.md:133-151` (§6 figures for earlier build `5df780a` / 68,578 pictures) and
  `docs/GPU-RENDERER.md:158` (3DS vs desktop 2.8-2.9) - no arithmetic/log in `evidence/`.
- `docs/CONFORMANCE.md:88` "51 suites, 50 pass": the suite count is verified (51 entries in
  `tools/run_tests.sh`), but the pass count cannot be verified here (no builds/packs); the
  `provenance_check.py` tool referenced by `run_tests.sh` is not present in this copy.
- Asset/counter claims such as 1033 `.TEX`, 650 `.SFD`, 21 `.MDS`, 14 movies, 2516 pictures,
  3,700,397 samples, 136 primitives, 130,048 sqrt inputs were not re-derived (packs/binaries absent);
  only the `130,048` sqrt figure agrees with `evidence/verification/table-sqrt.md:68`.
- `docs/CONFORMANCE.md:185-186` "93,888 corners no difference" is verified arithmetically
  (NUCLEAR 46255 + MISSION 47633 = 93888) and matches `d3d-mode.md:436`; the "0.7 to 1.4" picture
  range is F2.

---

## Checked and found right

- **Default renderer and look:** code defaults are software and look original:
  `config.c:52` (`gpu=-1, look=-1`), `engine_subsystems.c:552-582,
  2390-2394`, `gpu_scene.h:18` (`GPU_LIGHT_START 0`), menu labels `"SOFTWARE"/"3D CARD"`,
  `"1998"/"FINE"`, `"1998"/"BRIGHT"` (`menu.c:141-147`). Docs agree:
  `PORT-3DS.md:27,30`, `HARDWARE-TEST.md:7-8`, `CONFORMANCE.md:9`, `GPU-RENDERER.md:84-90`.
- **Menu path and names:** Options > Video > Video Modes exists with Renderer/Shadows/Light
  (`menu.c:63-71,87-90,126-152`), matching `HARDWARE-TEST.md:8`, `PORT-3DS.md:27`,
  `CONFORMANCE.md:182`, `GPU-RENDERER.md:3-4,84-86`.
- **8 moving lights on 3DS / 16 desktop:** `LIGHTS 8` (`pal_gpu_n3ds.c:35,298`), desktop
  `out->lights=16` (`pal_gpu.c:251`), trimming by power via `GpuLight_Strongest`
  (`gpu_light.c:180-207`, `gpu_scene.c:132,697`). Docs `PORT-3DS.md:30`,
  `GPU-RENDERER.md:40-42,62`, `CONFORMANCE.md:190-191` match.
- **Pacing 2 refreshes / 3 when late, 0 for tests:** `pace.h:6-10,71-98`;
  `engine_main.c:1176` sets pace 2 only when `!profile && !EngineScript_Active() &&
  frames >= 1e9`; `HARDWARE-TEST` play args use `--frames 2000000000` (paced) and run/whole args
  use `--script`/`--profile`/small frames (unpaced). Docs `PORT-3DS.md:29`,
  `HARDWARE-TEST.md:34` match. (Note `PORT-3DS.md:29` wording "test runs with --profile or a script"
  omits the `frames >= 1e9` condition, but all listed tests meet it.)
- **Light "Bright" = 165 % + texel GAMMA; `--light N`; `--texel-gamma`; missing chip keeps
  choice and note:** `engine_subsystems.c:560,565,581-582`; `menu.c:580-594`;
  `GPU-RENDERER.md:84-90`, `CONFORMANCE.md:302-304`. The audit's F2 note-draw bug was fixed in
  `menu.c:1112-1119` (note always drawn; plain look also draws it at `1146-1158`).
- **`--renderer`/`--look` one run only, saved settings:** `engine_subsystems.c:534-556,2502-2504`;
  `GPU-RENDERER.md:86-90`; matches.
- **Controls table:** every chord in `PORT-3DS.md:79-100` maps to `padkeys.h:38-61` and
  `bind.c:58-96` (D-Pad/C-stick, SELECT chords, touch, ZL/ZR); found right.
- **`src/engine/README.md`:** boundary suite and build targets exist (`engine/Makefile:64-79`,
  `run_tests.sh` boundary entry); `--help`, exit codes 0/1/2 exist (`engine_main.c:483-542, 594-740,
  820-838`); directory table entries all exist (`ls src/engine` including `gpu`, `render`,
  `camera`, `scene`); `render` is the default software renderer. Found right.
- **Test-suite count:** `tools/run_tests.sh` list has 51 named suites (`awk` over the
  `cat > $W/list` block), matching `CONFORMANCE.md:88` and `PHASE3-TRACKER.md:29` (old "49 suites"
  is gone).
- **Routes/table:** key-event counts in `CONFORMANCE.md:403-406` equal the non-comment lines of
  `routes/{ending_recruit,ending_recruit_flics,mission_sewer,river_mall}.keys`
  (29,402 / 31,660 / 11,098 / 22,978). Frames in the table/`replays.txt` match route headers:
  64,500 / 80,000 (66,097 non-movie) / 23,300 / 65,400. `replays.txt` `levels=18` for
  `ending_recruit` is not a contradiction: the log has 17 distinct level names plus a separate
  `LEVEL: started COMPANY` string (`whole_game_emulated.txt:6,8-60` = 17 unique names, 27 starts).
- **`whole_game_emulated.txt` figures that do match:** 27 starts; counters 760,394/353,009;
  faults=0; missing=0/nofree=0; total=19.44 ms; worst=7099.8 ms (7.1 s); least linear 4257 KB;
  video 53 KB at ZOO; heap 44530-51868 KB of 80692 (the doc's "44 to 52 MB of 81" works in
  decimal MB; 30.8+3.2+14.7 = 48.7 -> "about 49" also works).
- **Old-state leftovers:** no "no coloured light", "no graphics chip", "video modes greyed",
  "RIVER/MALL not played" remain in the updated docs (searched `docs/` and `README`); 68,078 frames
  appear only as explicitly historical "(since replaced)" (`PORT-3DS.md:178`) and in the dated
  tracker log (`PHASE3-TRACKER.md:335`); 51 suites is used throughout.
- **HARDWARE-TEST arg mapping:** `run1` = gpu/combined, `run2` = gpu/original, `run3` = software,
  `run4` = software/menu/13000, `run5` = gpu/combined/menu/13000, `run6` = DOWNTOWN/gpu/600,
  `whole` = gpu/combined/menu/64500, `play-new` = gpu/combined, `play-old` = software; all nine
  files match the prose apart from the missing prerequisites in F5.
- **Memory budgets/constants that are right:** 16 MB main zone (`config.h:64-66`), 8 MB munge cache
  and 6 MB sprite cache (`n3ds/Makefile:34`), 64K bake budget (`Makefile:33`), 14 MB linear and
  256 KB stack (`main_n3ds.c:16-17`); 80/50/30 second-core percentages (`pal_n3ds.c:267`).
- **Other PDs:** `PD-WC4` (`world_collide.c:32,2192`), `PD-B1..B3` (`bind.h:12-18`),
  `PD-I2` (`input.c:20-29`), `PD-FL1..FL8` (`engine_flic.h:27-41`) match the docs' descriptions.
  Only PD-WM4 (F1) is misstated.
- **Graphics renderer rules vs notes:** 28-byte vertex format and light formula
  (`GPU-RENDERER.md:35,45-46`), near/far projection, 8-frame warped liquids, 512/1024/2048 limits
  are consistent with `gpu_scene.c`/`pal.h`/`d3d-mode.md` at the level checked; the 0.7-1.4 range
  is the one numeric mismatch (F2).

---

## Resolution (coordinator, 2026-12-23)

| Finding | Answer |
|---|---|
| F1, F6, F8, F9, F10 | Right, corrected |
| F2 | 0.7 to 1.4 is the port's own renderer against the captures, measured by its author on `5df780a` (commit message, `GPU-RENDERER.md` 7); 0.45 to 1.1 in `d3d-mode.md` 8.1 is the small test renderer. PROJECT-SPEC cited the wrong place, corrected |
| F3 | Two different runs: the table is of single levels (runs 1 and 6), 59 KB is DOWNTOWN within the whole game. Said in the table now |
| F4 | The figures are from the full log's `PROF` lines, of which the auditor had only an extract; the coordinator worked them out from there. "input" (2.84) is the search in the key script. The first 60 frames are named now |
| F5 | The auditor had only the start files. A list of what the package holds was added |
| F7 | No conflict: recorded with a program built from `bb848aa`, stored in the repository by `caa569b`, replayed on `8650fa3`. No engine code changed after `8650fa3` |
