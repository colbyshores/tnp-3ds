# Verification of docs changes for the console runs

**Verifier:** adversarial code verifier, model `deepseek-v4.1-flash` (Kilo).
**Scope:** `evidence/docs.diff` (docs/ only), checked against `evidence/console-figures.txt`, `src/`, and the reviews named in the prompt.
**Limitation up front:** `research/notes/verification/` was empty in this isolated copy. `console-two-cores.md`, `console-speed.md`, `console-fixes.md`, `two-cores.md`, `pacing.md`, `gpu-chip.md` and the other notes cited by the docs were not present. Claims that cite only those files are marked **unverified** below, not invented as errors.
**Also not in the file, per the brief, and therefore not counted as errors:** the by-hand picture comparison, the 512-byte card rule, and the 26 ms / 11 ms card figures. (The 512-byte rule and 4 ms penalty do agree with `src/pal/n3ds/pal_n3ds.c:880-882`; 26/11 agree with `src/pal/n3ds/pal_n3ds.c:264`; the pictures do not appear in `console-figures.txt`.)

## Findings

| # | File:line | Claim | Evidence / concrete failure | Severity | Verdict |
|---|---|---|---|---|---|
| 1 | `docs/CONFORMANCE.md:30` | 3D-card renderer: "never run on a console" | Contradicts the changed lines in the same file (`CONFORMANCE.md:49,94,384-385`) and `whole10` in `console-figures.txt`. An unchanged sentence left stale by the edit. | MEDIUM | **Wrong (stale contradiction)** |
| 2 | `docs/CONFORMANCE.md:66-67` | Open list: "two answers to audit findings wait for a console, textures that lie in two kinds of memory ... and how the chip reports that it is done" | Now contradicted by `docs/GPU-RENDERER.md:164` ("textures in both kinds of memory work side by side") and by the whole-game console run (`whole10`, video/linear/heap all in use). Same file also says the console run happened (`CONFORMANCE.md:94`). | MEDIUM | **Wrong (stale open item)** |
| 3 | `docs/PHASE3-TRACKER.md:21` | 3D-card renderer row: "no console run" | Contradicts the row added at `PHASE3-TRACKER.md:30` ("On a real Old 3DS ... whole recorded game") and the log at line 329. Not updated when line 30 was. | MEDIUM | **Wrong (stale)** |
| 4 | `docs/PROJECT-SPEC.md:7` (and `:475`) | "done but for real hardware"; "the first run on a console (4.4)" (in "Next Move", dated 2026-12-23) | The first console run is recorded as 2026-12-24 in the same diff (`PROJECT-SPEC.md:390-391`, `PORT-3DS.md:3-5`, `PHASE3-TRACKER.md:328-329`). Left stale. | LOW | **Wrong (stale)** |
| 5 | `docs/CONFORMANCE.md:3,6` | Header: "State of commit `8650fa3`, 2026-12-23"; "† = measured on `8650fa3`" | The file now adds a `1c05d92` console row at line 94 and dates the console work 2026-12-24 (`CONFORMANCE.md:385`), while the header still declares the report's state to be `8650fa3`. Mixed commit state in one report. | MEDIUM | **Wrong (stale header / mixed state)** |
| 6 | `docs/PORT-3DS.md:123-125` | By-level figures described as "`1c05d92` before the last review's fixes": DOME 15,25 ... MISSION 27,48 | Numbers match **`whole9`**, which the brief identifies as the new build *before* the last fixes — not `1c05d92`. `whole10` (`1c05d92`) gives MISSION max **47.1** (rounded 47), and the table at `PORT-3DS.md:117` itself gives `1c05d92` slowest stretch **47.1**; the text says MISSION **48**. Also `whole10` DOME max is 25.5, BAMC 30.8. A commit label cannot be both "`1c05d92`" and "before the fixes that are in `1c05d92`"; the per-level list is misattributed and contradicts the 47.1 in the table above it. | MEDIUM | **Wrong commit attribution + internal contradiction** |
| 7 | `docs/PORT-3DS.md:27`, `docs/HARDWARE-TEST.md:23` | "on a console it is twice as fast as the software"; software "is about half as fast" | The only console head-to-head in the evidence is the four COMPANY places: 53.6 ms software vs 32.4 ms 3D card (`run3a`, `run1a`), a ratio of **1.65x**, not 2x. The whole game with the software renderer was not run on the console (`PORT-3DS.md:231` lists it as not tested), so no whole-game ratio exists. Claim goes further than evidence. | MEDIUM | **Overclaim** |
| 8 | `docs/PORT-3DS.md:239`, `docs/PROJECT-SPEC.md:390-391` | Exit criterion "**Met by measurement** ... every level of the game runs on an Old 3DS at 15 to 27 ms on average, 97 % of all stretches within 33.3" | Only 27 starts / **17 levels** are in `ending_recruit.keys` (`whole10`, `PORT-3DS.md:56`); `CONFORMANCE.md:51` and `PHASE3-TRACKER.md:31` both say KAW1, KAW2, KAW3 were never played. "every level of the game" therefore includes levels with no console measurement. Also 35 of 1045 stretches are over 33.3 and the slowest is 47.1 ms, so calling the target rate "met"/"stable" on recorded keys while also saying "not yet played by hand" and "nobody has played there by hand" stretches "met". | MEDIUM | **Overclaim ("every level", "met")** |
| 9 | `docs/PORT-3DS.md:137` | "A level load (COMPANY from the start of the program, **`8650fa3`** and now): 14.4 and 7.0 s" | `load8` (source of 14.4 s: `LOAD @14392 chip done`) is identified in the brief as the build *before the change of the card's reads*, not as `8650fa3`. `wholea` (`8650fa3`) shows a first `SCENE` load of 4365 ms and a worst frame of 18360.4 ms; no line in `console-figures.txt` ties `load8` to `8650fa3`, and `load8`'s profile (`sprites=5.13`, `faces=5.72`) is not `wholea`'s. The commit attribution is unsupported (totals 14.4/7.0 and parts 3.9/0.95, 4.3/1.1, 1.3/1.3 do match `load8`/`load9`). | MEDIUM | **Unverified / likely wrong commit label** |
| 10 | `docs/PORT-3DS.md:130` | Four places in COMPANY, "3D card, original": slowest stretch **45.3** | `run2a` reports stretch `max 45.2 ms`; the 45.25 value is the slowest *frame* tuple `(1440, 45.25, 58.4, 17.0)`. Column header is "Slowest stretch". `run2a` line: `max 45.2 ms`. | LOW | **Wrong by 0.1 (column mixes stretch and frame)** |
| 11 | `docs/PHASE3-TRACKER.md:29` vs `docs/CONFORMANCE.md:88` | "done: **54** suites" vs "**51** suites, 50 pass ... Two suites ... added later" | `tools/run_tests.sh` lists 54 named entries (counted; the diff adds `gpu-scene-two` at `tools/run_tests.sh:48`). PHASE3's 54 is right; CONFORMANCE's 51 (51 + 2 added = 53 even on its own wording) is stale and now wrong. | LOW | **Wrong (stale count / contradiction)** |
| 12 | `docs/CONFORMANCE.md:49`, `docs/PORT-3DS.md:5` | "nobody has played there by hand" / "Nobody has played it there by hand yet" | Universal negative not established by `console-figures.txt` (only recorded-key logs). What the evidence supports is "no hand-play run is recorded". Also `PORT-3DS.md:225` says "All runs there were recorded keys with the lid closed", while `PORT-3DS.md:241` says "both screens seen on the console"; with the lid closed the screens are not visible and `src/pal/n3ds/pal_n3ds.c:814-821` handles `APTHOOK_ONSLEEP`, so the literal "lid closed" and "seen on the console" cannot both be true of the same run without explanation. | LOW | **Overclaim / possible contradiction (unverified)** |
| 13 | `docs/PORT-3DS.md:111`, `docs/CONFORMANCE.md:94` | Console run: "script counters ... (760,394 routine runs, 353,009 messages), no script fault, no failed allocation"; `faults=0` | `console-figures.txt` has no `SCRIPTS:` line for `wholea`, `whole9` or `whole10` (only `run1a`, `run2a`, `run3a` and `pace2` carry one). The counters and `faults=0` cannot be checked from the supplied evidence; the desktop reference counters are only in `PORT-3DS.md:204`. | LOW | **Evidence missing in `console-figures.txt` (unverified)** |

## Unverified claims (reviews absent, or not in `console-figures.txt`)

- `PORT-3DS.md:122` / `PHASE3-TRACKER.md:329`: "About 12 ms ... the test's own" — not derivable from the file; `wholea` vs `whole9` total delta is 44.79−25.01 = 19.78 ms and median delta 15.4 ms. `wholea` `input=7.53`, `other=7.73` vs `whole10` `input=0.17`, `other=4.09` gives ~11 ms, consistent in order but not 12 from the file alone. **Unverified (review not present).**
- `PORT-3DS.md:125`: "fights with 130 to 180 sprites and many particles in view" — no sprite counts in `console-figures.txt`; profile `sprites` column is milliseconds, not counts. **Unverified.**
- `PORT-3DS.md:133`: "70 s standing in COMPANY" — `pace2` shows 1800 pictures at 30/s = 60 s plus load; 70 s not in file. `1792 of 1799` matches `pace2` (`0/1792/4/3`, total 1799). **70 s unverified; 1792/1799 right.**
- `PORT-3DS.md:138-139`: "card answers a request after 3 to 7 ms and then gives about 10 MB a second"; "4 ms more" for unaligned — reviews absent; 4 ms/512 B also in `src/pal/n3ds/pal_n3ds.c:880-882` (by-hand rule, accepted per brief). **3-7 ms and 10 MB/s unverified.**
- `PORT-3DS.md:141-142`: "walk through the BSP 2.6 against 8.7 ms, floors under sprites 0.7 against 4.5" — not in `console-figures.txt` (14.5 ms Azahar and 32.4 ms console do match `PORT-3DS.md:155` and `run1a`). **unverified.**
- `PORT-3DS.md:62`: video 53 KB "(DOWNTOWN, ZOO)" — `whole10` says least video 53 KB and `maps 27`, but does not name the level; ZOO 53 KB is from the emulator run (`PORT-3DS.md:207`), DOWNTOWN from the old 8650fa3 table. **level attribution unverified.**
- `GPU-RENDERER.md:117`: "with 2 MB MISSION made seven anew for every picture" — 4 MB matches `src/pal/n3ds/Makefile:39` (`GPU_SPRITE_BYTES 4u*1024u*1024u`); "seven" is not in the evidence. **unverified.**
- `PHASE3-TRACKER.md:332`: "one of them found that a door could count as standing still" — reviews absent. **unverified.**
- `PORT-3DS.md:109`: "with sound" — `console-figures.txt` has no audio line. **unverified.**

## Checked and found right

- `PORT-3DS.md:56` "27 level starts, 17 levels" — `whole10` `maps 27`; 17 level rows in the table.
- `PORT-3DS.md:110` "64,500 pictures" — `--frames 64500`; `PROF n=64440` is 64500 minus the first 60 (`PORT-3DS.md:203`).
- `PORT-3DS.md:113-120` whole-game table (`8650fa3` / `1c05d92`): median 37.2/21.7, p90 51.3/28.9, max 89.6/47.1, over 33.3 765 of 1035 / 35 of 1045, load 18.4/8.9 (18360.4 / 8852.5 ms worst), chip 9.1,24.0 / 9.2,22.3 — all match `wholea` and `whole10`.
- `PORT-3DS.md:127-130` means 32.4/31.3/53.6 and worst 47.0/78.6 match `run1a`/`run2a`/`run3a` (only 45.3 vs 45.2 above).
- `PORT-3DS.md:134-136`: 1792 of 1799 stayed two refreshes and 30/s matches `pace2`.
- `PORT-3DS.md:138` load parts: sheets 3.9/0.95 s, textures 4.3/1.1 s, light 1.3/1.3 s, totals 14.4/7.0 s — all match `load8`/`load9` timestamps and `SCENE` lines (commit label aside).
- `PORT-3DS.md:60-62` memory: heap 7.5 MB of 47.9 (7523/47900 KB), linear 3.1 MB (3090 KB), video 53 KB — match `whole10` (decimal units consistent with `f the heap's 47900`).
- `PORT-3DS.md:141` "14.5 ms in COMPANY in Azahar" — matches emulator table 14.47 at `PORT-3DS.md:155`.
- `PORT-3DS.md:239` "97 % of all stretches" — (1045−35)/1045 = 96.65 %, rounds to 97 %. Ranges 15-27 ms match per-level means; software 54 ms matches 53.55.
- `GPU-RENDERER.md:117` 4 MB sprite pictures — matches `src/pal/n3ds/Makefile:39` and the 2MB→4MB change in `evidence/change.diff:2186-2188`.
- `GPU-RENDERER.md:135-137` real-console median/chip figures and emulator-table warning — match `whole10` and the diff.
- `GPU-RENDERER.md:164` "textures in both kinds of memory work side by side" — consistent with `whole10` (video 53 KB, linear 3.1 MB, heap 7.5 MB all used) and the M4 note (review absent, but not contradicted).
- `PHASE3-TRACKER.md:30` 21.7 ms median, 8.9 s loads, software 54 ms — match table.
- `PHASE3-TRACKER.md:329` "37 ms ... loads of up to 18 s; the emulator had promised 19 and 7" — matches `wholea` 37.2 median / 18.4 s and the emulator whole-game 19.4 ms / 7.1 s (`PORT-3DS.md:202-206`).
- `PHASE3-TRACKER.md:29` 54 suites — matches `tools/run_tests.sh` (54 entries, including the new `gpu-scene-two`).
- `HARDWARE-TEST.md:27` "first level ... after about 7 seconds" — matches `load9` `LOAD @7033 chip done` (7.0 s) and `PORT-3DS.md:137`.
- `HARDWARE-TEST.md:46-47` unattended command and "27 minutes": options exist in `src/engine/engine_main.c:490-504`; `--script play.txt` resolves under `sdmc:/3ds/tnp/` via `fix_path` (`src/pal/n3ds/pal_n3ds.c:888-899`); 64500 × 24.98 ms = 26.9 min. Args fit `tnp.args` (512 B) and `argv` (48) limits in `src/pal/n3ds/main_n3ds.c:22-35`.
- `HARDWARE-TEST.md:10-13,19,22-23`: VPK paths, `AVIS` under `3ds/tnp/AVIS`, `3ds/dspfirm.cdc`, GPU package args vs software default when `tnp.args` missing — match `src/pal/n3ds/main_n3ds.c:23-42`, `pal_n3ds.c:37`, `pal_n3ds_avi.c:28-34`, `pal_n3ds_audio.c:9`.
- `PORT-3DS.md:28` "30 % during reads; 26 ms at 80 %, 11 ms at 30 %" — matches `src/pal/n3ds/pal_n3ds.c:261-278` (`SHARE_READING 30`, every 3rd request); by-hand figures accepted per brief.
- `PORT-3DS.md:28` "prepares the next one's faces while the game does the actors" and `PHASE3:330` list of changes — consistent with `evidence/change.diff` (`gpu_scene.c`/`gpu_walk.c`/`pal_n3ds.c`/`Makefile` changes); not individually re-derived here.

## Resolution (after the review)

| | |
|---|---|
| 1 to 5, 11 | Stale sentences brought up to date |
| 6 | The list by level is of the committed build now |
| 7 | Measured with `1c05d92` at the same places: 27.1 and 53.1 ms, so about twice |
| 8 | Said as it is: 17 levels of the recording, by recorded keys; what was not measured is named |
| 9, 10, 12 | Reworded, 45.2 |
| 13 | The logs of all whole runs end with `runs=760394 ... messages=353009/353159 dropped=0 ... faults=0`; my extract had left the line out |
| Not in the extract | Sprites in the slow places (128 to 181), seven new pictures, walk and floor times: from runs with fine timers. The card's 3 to 7 ms and 10 MB a second: from a test program on the console |
