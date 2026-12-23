# Verification — DEM demo parity (adversarial review)

- Reviewer model: `litellm/deepseek-v4.1-flash` (variant: `high`)
- Date: 2026-12-23
- Scope: `src/engine/net/demo.c/.h`, `src/engine/net/entity_delta.c/.h`, `src/engine/net/dispatch.c`, `src/engine/clactors/clactors_entity.c`, `src/engine/engine_demo.c/.h`, `tools/parity/demo_parity.py`, `tools/parity/parity/demo_stream.py`, and claims in `research/notes/PARITY-REPORT.md` and `research/notes/formats/dem.md`.
- Cross-check evidence: `evidence/tnp_decompiled.c`, `research/notes/analysis/netcode.md`, plus `tools/parity/DESIGN.md`, `tools/parity/parity/asset_checks.py`, `src/engine/net/tests/*`.

## Input availability (blocker)

- `research/notes/PARITY-REPORT.md` does **not exist** in the reviewed tree.
- `research/notes/formats/dem.md` does **not exist** in the reviewed tree.
- Consequently the exact claims/wording of those two subject documents could not be quoted or audited. Every "claim" finding below concerns the claims that *are* written in the shipped source comments, `tools/parity/README.md`, `tools/parity/DESIGN.md`, `tools/parity/parity/asset_checks.py`, and the parity scripts. The two missing files must be supplied before the report-level claims can be signed off.
- No `DEMO1..3.DEM` or other `.DEM` binary was present in the tree, so replay results could not be reproduced; findings are from the decompiled binary and the code.

---

## Findings

### F1 — Missing subject documents: parity report and DEM format note are absent
- **Severity:** High (verification cannot be completed as specified)
- **File:line:** `research/notes/PARITY-REPORT.md` (absent); `research/notes/formats/dem.md` (absent)
- **Evidence:** `find research -type f` lists only `research/notes/analysis/*`, `names/*`, and the new `verification/` file. `tools/parity/README.md:77` and `tools/parity/demo_parity.py:10` point at the missing report; `src/engine/net/demo.h:6` and `tools/parity/parity/demo_stream.py:5` point at the missing format note.
- **Failing scenario:** A reader following the report's claimed method/limits has no immutable document to check the harness against; any statement that "the report documents the limits" is unverifiable.
- **Fix:** Commit both files with this verification (or regenerate them), and re-run the report-claim check.

### F2 — DEM header/body descriptions contradict each other and the decompiled writer
- **Severity:** High
- **File:line:** `tools/parity/DESIGN.md:82-94`, `tools/parity/parity/asset_checks.py:680-720` vs `src/engine/net/demo.c:28-35`, `tools/parity/parity/demo_stream.py:15,177`, `evidence/tnp_decompiled.c:104608-104660` (FUN_00476d30)
- **Evidence:** The decompiled writer builds a zeroed `0x44`-byte header: `"VAMPDEMO"` + zero padding at `+0x00..+0x0b`, `0x3f000000` (`0.5f`) at `+0x0c`, `0x43` at `+0x10` (protocol), `DAT_006bc64c` (start clock) at `+0x14`, and zero at `+0x18`, then writes exactly `0x44` bytes. `demo.c:28-33` and `demo_stream.py:177` require exactly that. `DESIGN.md:87-94` instead calls `+0x10` a float duration, `+0x14` a Unix timestamp, puts `0x48` bytes of zero at `+0x18`, and starts the body at `+0x4c`; `asset_checks.py:703-718` reads a duration at `+0x10`, a tag at `+0x48`, and reports `body {len(data)-64}` (64 is neither `0x44`=68 nor `0x4c`=76). `0x44..0x4b` is actually the first record's `{float time,u32 len}` header, so `0x48 = 0x3b` is naturally the first record's length, not an unexplained header tag. Also `0x441e48e5` is not a 1997-09-09 Unix timestamp: as `u32` it is 2006-03-20, and as `float` it is 633.14; 1997-09-09 is `0x3414…`.
- **Failing scenario:** If `DESIGN.md`/`asset_checks.py`'s measured layout is true for the shipped recordings, `demo.c:28-30` and `demo_stream.py:177` reject every recording before reading a body. If the decompiler/demos layout is true, `check_dem`'s duration test reads protocol `0x43` as `9.4e-44f` and the report's header claims are false. The code and docs cannot both be right.
- **Fix:** Dump one shipped `.DEM` header and offset `0x44/0x48` with hexdump, pin one layout, make `check_dem`, `demo.c`, `demo_stream.py`, `DESIGN.md` agree, and remove the false timestamp/offset arithmetic.

### F3 — Python decoder does not implement class-1 framing (C decoder does), and has no 0x7ff cap
- **Severity:** High
- **File:line:** `tools/parity/parity/demo_stream.py:174-193` (esp. 184-190); `src/engine/net/demo.c:62-83`; `src/engine/net/demo.h:14-17,30`
- **Evidence:** `NetDemo_Next` accepts records whose first byte has bit 0 set, skips `{seq u32, len u16}` plus the inner class byte, rejects acks (bit 1) and nested framed inner class, and rejects `len > 0x7ff`. `read_demo` reads `cls, kind = r.u8(), r.u8()` and never inspects `cls`, never unwraps, never rejects >0x7ff, and treats an ack or framed record as an unknown message type (`r.raw`/`read_message`).
- **Failing scenario:** A recording containing one class-1 record (the form `src/engine/net/tests/demo_test.c:41-55` explicitly declares valid) is accepted/unwrapped by the C decoder but crashes `read_demo` with `DemoError: message type 9` (the low seq byte). Conversely a class-1 record with a type byte matching a valid type could be misparsed as a different message if the seq low byte happens to be a known type. A record of length `0x800` is rejected by C (`NET_DEMO_TOO_LONG`) but accepted by Python as long as the body exists.
- **Fix:** Make `demo_stream.read_demo` either use the same framing rules as `NetDemo_Next` or explicitly reject class-1/ack/oversize records with identical failure semantics; add a shared cross-language test vector for class 0, class 1, ack, nested class, and max length.

### F4 — Message taxonomy differs on signed counts, 0x42, and unknown/leftover arms
- **Severity:** Medium-High
- **File:line:** `tools/parity/parity/demo_stream.py:138-161`; `src/engine/net/dispatch.c:305-354,360-380,420-450,621-624,630-634`; `evidence/tnp_decompiled.c:23836-23900` (WELCOME/PLAYERINFO/MULTITRANSITION), `:23631-23660` (KICK), `:23980-24040` (0x42/default/leftover)
- **Evidence:**
  - C reads PLAYERINFO / MULTITRANSITION / WELCOME/PHASES counts with `signed_char_count()`/int checks and rejects `>33` or negative (`dispatch.c:309-333,365-371`); Python reads `r.u8()`/`r.s32()` unsigned (`demo_stream.py:140,159-161`) and treats `0x80..0xff` as 128..255 players.
  - C `handle_entity` rejects `count < 0` or `>512` (`dispatch.c:427-432`); Python `range(n)` on a negative `s16` silently yields zero records (`demo_stream.py:153-155`).
  - C 0x22 negative count is rejected (`dispatch.c:106-107`); Python `_players(r, r.s32())` accepts negative as empty (`demo_stream.py:138-140`).
  - Retail `CL_HandleMsgs` 0x42 falls into the `default`/clear-buffer path (`decomp:24018-24033`), while C returns `NET_DISPATCH_UNIMPLEMENTED` (`dispatch.c:621-622`) and Python raises `DemoError` (unknown type 0x42, `demo_stream.py:171`). Retail's leftover/unknown arms only call the non-fatal `FUN_0047f210` after applying the handler (`netcode.md:90-97`), whereas C returns `MALFORMED` and rolls back NetDispatch state (`dispatch.c:626-631`).
- **Failing scenario:** Corrupt/truncated recordings decode differently in the two decoders, so `--verify` can compare unrelated states or crash on records the C decoder accepts. A valid recording with a stray 0x42 (retail ignores/clears) is counted as an error by `engine_demo` and rejected by Python.
- **Fix:** Mirror signed-char semantics and count bounds in Python; decide and document one 0x42/default policy consistent with retail; distinguish "non-fatal leftover logged" from hard rejection for playback.

### F5 — +0x14c and +0x150 are stored as raw 32-bit ints in the CLACTORS record, but retail stores float values there
- **Severity:** High (field types / CLACTORS image)
- **File:line:** `src/engine/clactors/clactors_entity.c:82-90,93-109,112-134`; `src/engine/net/entity_delta.c:20-25,43-46,212-218,345-352`; `src/engine/net/entity_delta.h:37-47`; `tools/parity/parity/demo_stream.py:94-107,198-202`; `src/engine/engine_demo.c:337-343`
- **Evidence:** Retail reader `CL_ReadEntityDelta` writes:
  - mask `0x4000`: `FUN_0042c100(sb, 16.0f)` → `FUN_0043e510()` (integer) → `pfVar9[0x11] = (float)lVar13` = **float** at record `+0x44` (`decomp:24829-24833`);
  - mask `0x200000`: `fVar8 = (float)MSG_RL(sb); pfVar9[0x12] = fVar8;` = **float** at record `+0x48` (`decomp:24834-24837`);
  - writer `FUN_0047abb0` likewise reads actor `+0x14c`/`+0x150` as floats in its compare/store (`decomp:107479-107491`; note `+0x14c` also appears as a `uint` in the pcode packer at `decomp:82729` and as a `uint` at `decomp:107627`, so the actor type itself is worth pinning, but the **client record** is definitely float numeric).
  The port’s `NetEntityBaseline` stores `counter` as float but actor `+0x14c` as `int32` (`geti`), `v150` as `int32_t`, and `Clactors_FromWire` raw-`memcpy`s 4 bytes from actor `+0x14c/+0x150` into record `+0x44/+0x48`; `Clactors_ToEntity` raw copies back. `demo_stream.py` models `c14c`/`v150` as ints (`_FLOAT` omits them at lines 201-202), and `STATE_FIELDS` has no float conversion. `Clactors_FromWire`'s comment calls these "fields that keep their 32 bits" (`clactors_entity.h:46-48`), which is false if the record stores numeric `(float)int`.
- **Failing scenario:** A decoded delta with wire counter byte `0x02` gives retail record `+0x44 = 32.0f` (`0x42000000`); the port record `+0x44` holds raw int `32` (`0x00000020`). A retail consumer reading `+0x44` as float sees 32.0 in retail but `4.5e-44` in the port. The parity harness compares Python’s integer `c14c=32`/`v150` against the port’s int state and reports equality, so this mismatch is structurally invisible to `--verify` and to `compare_start`.
- **Fix:** Pin actor types for `+0x14c`/`+0x150` directly (disassembly), convert actor int↔record float in `Clactors_FromWire/ToEntity` (and baseline), make `demo_stream.py` parse/represent record types as retail (`float` for `+0x44/+0x48`, integer for actor source), and add a byte-level CLACTORS record test against a retail trace.

### F6 — Writer/reader fixed-point conversion assumes truncation while the binary calls an x87 `ROUND`/`__ftol` helper
- **Severity:** Medium (unsettled boundary behaviour)
- **File:line:** `src/engine/net/sizebuf.c:118-146,233-246`; `src/engine/net/entity_delta.c:193-199,259,264,330-338,350`; `evidence/tnp_decompiled.c:52565-52575` (`FUN_0043e510`), `:35819-35917` (`MSG_WF16/WI8/Frac8/Ratio8`), `:35566-35590` (`MSG_WA`); `research/notes/analysis/renderer.md:135-170`
- **Evidence:** The decompiled `FUN_0043e510` body is `_DAT_004f0f4c = (longlong)ROUND(in_ST0)`. The port uses C casts (`(int)`, `(int16_t)`) and explicitly tests `+0x18c = 1234.75f` yielding `1234` (`src/engine/net/tests/entity_delta_test.c:193-202`). Research notes identify `0x43e510` as CRT `__ftol` and state the outside-renderer control word is `0x037F` (round-to-nearest); Ghidra renders the helper as `ROUND`, not `TRUNC`. If the helper is a plain `fistp` under the default control word, retail returns `1235` (and `MSG_WAF16/Ratio8` quantize differently at every half-step), while the port truncates.
- **Failing scenario:** Any actor with fractional radius/scale/e4/counter or +0x18c value at a half-step boundary encodes a different wire byte than retail; decode is identical once written, so the parity harness sees no difference unless it compares actual encoded bytes against retail.
- **Fix:** Disassemble `0x43e510` and the entry/control-word state around the entity writer; emulate the exact x87 instruction and rounding mode (`fistp` vs chop) in the port; update `sizebuf.c` and tests; add golden wire bytes at fractional boundaries.

### F7 — One-shot bit-27 clear differs from retail when another flag byte also changes
- **Severity:** Medium-Low
- **File:line:** `src/engine/net/entity_delta.c:268-271,356-357`; `evidence/tnp_decompiled.c:107316-107335`
- **Evidence:** Retail clears bit 27 in both actor and baseline whenever the **entire flag word** differs and actor bit 27 is set (`if (*(float*)(actor+0x11c) != baseline[10]) { ... send differing bytes ...; if (actor_flags & 0x08000000) { actor_flags &= ~0x08000000; baseline[10] &= ~0x08000000; } }`). The port only clears when `mask & M_FLAG27` (byte-3 changed) and `flags & M_FLAG27`. Because `M_FLAG27` is also the byte-3 change bit, a record whose byte-0/1/2 changed while actor bit 27 was already set leaves bit 27 set in the port actor and baseline; retail clears it.
- **Failing scenario:** Actor flags `0x88000001` vs baseline `0x88000000` (only byte 0 differs): retail sends byte 0 and clears bit 27 in actor/baseline; the port sends byte 0 and keeps bit 27. Subsequent snap/placed handling (`bVar2` in the reader uses bit 27) and subsequent flag deltas differ.
- **Fix:** Clear bit 27 after any flag-word delta when actor has bit 27, matching the retail condition (using flag-word inequality, not just byte-3 mask).

### F8 — ENTITY dispatch is not transactional across records; a failed message partially mutates pool/baselines
- **Severity:** Medium-High (corrupt/truncated recording state)
- **File:line:** `src/engine/net/dispatch.c:420-451,581-634`; `src/engine/net/entity_delta.c:275-361`
- **Evidence:** `NetDispatch_ServerToClient` copies `tmp = *d` specifically so state commits "only after the leftover check" (`dispatch.c:592`). `handle_entity` calls `NetEntityDelta_Read(sb, &idx, &d->pool->slots[idx], &d->baselines[idx])` on the **live** pool/baseline pointers inside the tmp dispatch (`dispatch.c:445-446`). `NetEntityDelta_Read` rolls back only the one record via local `tmp`/`btmp` on short read (`entity_delta.c:292-295,353-354`), but earlier records in the same 0x2D message have already been committed. On a later record short-read, malformed index, or leftover-byte rejection, the message returns an error while the first records remain applied.
- **Failing scenario:** A 0x2D message with count 2, first record a valid delta to slot 10, second record truncated: dispatch returns `NET_DISPATCH_SHORTREAD`; `D.dispatch` fields/events roll back, but slot 10 and `D.base[10]` stay changed. A subsequent retry/replay from the same state double-applies or differs from an atomic decoder. Also removal records with trailing bytes are rejected by leftover while retail applies the removal then logs leftover (`decomp:24990-25010` vs `dispatch.c:630-631`).
- **Fix:** For each ENTITY message, stage modified slots/baselines (copy touched slots or whole `EntityPool` + baselines, or snapshot before applying) and commit only after the full record count and leftover check; align leftover handling with retail's non-fatal print or document the intentional deviation.

### F9 — Mid-playback NEWLEVEL/TRANSITION is parsed but never loaded; KICK/transition effects absent
- **Severity:** High (playback state)
- **File:line:** `src/engine/engine_demo.c:87-108,206-278`; `src/engine/net/dispatch.c:518-549`; `src/engine/net/net_effects.h:186`; `src/engine/net/net_effects.c:91-99`; `evidence/tnp_decompiled.c:23860-23925` (CL_HandleMsgs 0x2f/0x30) and `:24140-24166` (KICK)
- **Evidence:** Retail `CL_HandleMsgs` 0x30 reads map and calls `FUN_00416fa0(map)` (loads level/resets client arrays), then sends 0x44/0x4d. Port `handle_newlevel` only stores `newLevelMap`/event; `EngineDemo` installs no `provider.newlevel`/`transition` callback (`engine_demo.c:97-104`); `NET_EVENT_NEWLEVEL` is drained with no provider (`net_effects.c:90-99`). `play_frame` always renders against the initial `Engine_Map()` loaded once in `EngineDemo_Begin` (`engine_demo.c:463`). `KICK` only stores reason; retail ends the transition and queues demo loop/start, not ported (`dispatch.c:461-474`).
- **Failing scenario:** A recording that transitions between levels (NEWLEVEL 0x30, TRANSITION 0x2f, CANCELTRANS, or a map change in a multi-level demo) continues playing against the original map with slot numbers from the new level; actors appear at wrong positions/clip through old geometry, and the camera/level state never resets. A kick at demo end doesn't end playback as retail does.
- **Fix:** Implement a newlevel/transition handler in `engine_demo` that resets client slots/baselines/CLACTORS, loads the new map, updates `D.map`, and continues playback; at minimum, make unsupported transitions end playback with a logged error rather than silently rendering the old map. Handle KICK as playback termination.

### F10 — Playback cannot be left to start a normal game; follow mode contaminates global state
- **Severity:** Medium-High
- **File:line:** `src/engine/engine_demo.c:272-277,312-330,448-497`; `src/engine/engine_main.c:1091,1151`
- **Evidence:** At recording end `play_frame` and `follow_frame` both call `Engine_RequestQuit()` (`:276,327`); there is no "demo finished → menu/normal game" path. `EngineDemo_Frame` unconditionally intercepts every frame while `D.mode != MODE_NONE` (`:473-485`), and `D.mode` is cleared only in `EngineDemo_Shutdown()` during process teardown (`engine_main.c:1151`). `follow_frame` overwrites the live port player entity origin/velocity/yaw/health from the recording every frame (`:312-323`) and sets `Engine_SetFixedStep()` to recording deltas (`:329`). `EngineDemo_Shutdown` only frees the file and clears `stateOpen/file/mode`; it leaves `D.client/base/dispatch/effects/provider`, `D.errors`, `D.messages`, `D.clock`, `D.stateClock`, and the fixed step untouched.
- **Failing scenario:** After a demo ends while quitting is not honored (or after a caller stops playback), any attempt to start/continue a normal game keeps running `play_frame`/`follow_frame` (playback intercepts all frames), or if mode is forced to NONE, the port simulates with the recorded player's last origin/zero velocity, forced yaw/health, and fixed step from the last demo frame. Reusing `EngineDemo_Begin` later also carries stale `D.errors/D.messages/D.stateClock` and could run with stale fixed step until follow sets it.
- **Fix:** Add `EngineDemo_Stop()`/cleanup that resets mode, client/dispatch/baselines/provider, clock/error counters, fixed step, and restores normal level/player state; transition to menu/normal state instead of forcibly quitting; only enter follow-mode state mutation while playback is active.

### F11 — `recorded_player()` chooses the first PLAYERINFO entry, not necessarily the local/recorded player; `follow_origin()` uses a brittle heuristic and leaks state on failure
- **Severity:** Medium
- **File:line:** `src/engine/engine_demo.c:133-142,410-446,448-470`; `evidence/tnp_decompiled.c:23925-23995` (PLAYERINFO writes per-player table), `:23477-23495` / `:244xx` (camera target/local player)
- **Evidence:** `recorded_player()` returns the first `playerInfoC[i] > 0` (`:138-140`), with no check of player id vs the recording client's local id or that the actor is present/has received a delta. PLAYERINFO contains multiple entries in multiplayer; retail stores each entry at its own player-record slot and maps local identity separately. `follow_origin()` calls `client_run(0.15f)` and picks the nearest map startspot within 64 units of that slot's origin (`:416-435`), treating an uninitialized/default origin 0 as valid; it returns early (`:422-423`) before `client_reset(0)` (`:445`), leaving `D.demo` advanced 0.15 s and `D.clock` stale. `EngineDemo_Begin` never verifies that `--map` equals the recording's `D.map` despite the comment at `:459`.
- **Failing scenario:** In a multiplayer demo where the first PLAYERINFO entry is another client, `--demo-follow` carries the wrong actor and reports wrong parity; if PLAYERINFO/origin hasn't arrived by 0.15 s, `follow_origin` selects a wrong `fromlevel`/startspot (or returns with no player and a partially consumed demo); if `--map` names a different map, `--demo-follow` quietly simulates the wrong level.
- **Fix:** Resolve the recorded/local player by id from PLAYERINFO/WELCOME (and validate its slot is present/live), wait for the first valid origin/level load rather than a fixed 0.15 s, reset on all exit paths, and reject or log a `--map`/recording-map mismatch.

### F12 — Actor removal leaves stale bytes in the CLACTORS record and treats trailing bytes differently from retail
- **Severity:** Medium
- **File:line:** `src/engine/clactors/clactors_entity.c:93-110,112-134`; `src/engine/engine_demo.c:220-225`; `evidence/tnp_decompiled.c:24990-25010`
- **Evidence:** Retail `CL_ReadEntityDelta` removal path zeroes all `0x2c` dwords (`0xb0` bytes) and applies defaults (`decomp:24995-25007`). `Clactors_FromWire` never `memset`s the destination record; it writes only the fields in `WIRE` plus `+0x2c,+0x2d,+0x60,+0x62,+0x70` (`clactors_entity.c:101-109`). On removal, `NetEntityDelta_Defaults` zeroes the port actor, so those written fields become zero/default, but record bytes `+0x04`, `+0x18..+0x20`, `+0x64..+0x6f`, etc. retain the previous actor's values. Also `Clactors_FromWire` does not clear `+0x20`/`+0x28`? (`+0x28` is written from flags; `+0x20` is port back-pointer, not retail). A removal record with extra bytes is rejected by the leftover check (`dispatch.c:630-631`) before the removal is committed, while retail applies removal first and only logs leftover.
- **Failing scenario:** Slot reused after death/removal shows stale non-wire record bytes to any consumer of those fields; a corrupt/padded removal leaves the actor present/old state in the port while retail would have cleared it. On respawn, stale fields persist until overwritten.
- **Fix:** Zero the full `CLACTORSRecord` before populating in `Clactors_FromWire` (or on removal), preserving only the port-side back-pointer if intentionally kept; decide removal/leftover semantics to match retail or document deviation.

### F13 — Parity method can hide differences: start comparison, alignment, tolerances, medians, and same-author decoder
- **Severity:** High (methodological; this is the central parity claim)
- **File:line:** See each bullet; `tools/parity/demo_parity.py:101-128,146-182,185-201,204-275,299-325,337-363,366-389,392-438,472-482,534-555,590-619`; `tools/parity/parity/demo_stream.py:174-232`
- **Evidence / failing scenarios:**
  1. **`compare_start` only checks first appearance of actors live at the first pulse.** `R = sorted(live)` from `info["pulses"][0]` (`demo_parity.py:148-151`); actors spawned later are never aligned/compared. Only `first` state is compared (`:218-241`), not trajectories. An actor that spawns after t0 or whose first record is later is excluded; a port with no such actor can still pass.
  2. **Pairing is by DP slot order + a 2-unit position window, not identity.** `align` scores same-slot `0.6/0.3`, same-place within 2 units `10+2*model`, otherwise negative (`:153-163`). Two identical-model actors near each other can swap pairs; DP gaps label `missing/extra` but nothing asserts they are zero (`:253-259` prints only). A port that swaps actor identities at the same spawn spot can pass.
  3. **"Same place within 2 units" skips all field comparisons when outside 2 units** (`:221-228`); `distance` is Chebyshev max-axis (`:142-143`). Even inside, `q` falls back to port's state at `t0` when the actor is far at `t` (`:219-222`), so a port that wandered away is still compared using its initial state. Player and camera actors are skipped entirely (`:222-224`).
  4. **Field tolerances are too loose for large integer flags.** `ok = abs(x-y) <= STEP.get(k, 1e-3*max(1,abs(x)))` (`:231-238`). For `flags` (~`0x88000000` ≈ 2.28e9), the default tolerance is ~2.28e6; differences in low/mid flag bits such as `0x00010000`, `0x00080000`, `0x00100000`, `0x00200000` all pass. `VOLATILE=0x08004000` also masks two bits unconditionally (`:31`). `v150`/`c14c` as large ints get 0.1% tolerance. `radius`/`height` tolerance `1.01` (`:200-201`) accepts a full one-unit step; `e4=1.01/255`, `hscale/vscale=1.01/256` are quantization tolerances that can also mask off-by-one.
  5. **Fields that are mostly defaults hide errors.** `EMPTY` defaults (`demo_stream.py:17-19`) are shared assumptions between both decoders and the state reader; defaults (radius=height=2, e4=0.5, hscale/vscale=1, v1b8=-1) are never compared against an independent retail memory snapshot. `compare_start` only reports fields for paired same-place actors at first appearance.
  6. **Animated frame / speed / brush / player claims rely on medians and no-fail printouts.**
     - `compare_frames` (`:299-325`) checks only linked `(model→model)` transitions with ≥5 samples in both sides, compares **medians** within 35 ms; doesn't check port-only transitions or distributions/multi-modality.
     - `compare_speeds` (`:337-363`) filters speed 5..3000, groups by `anims.of(a["model"])`, requires ≥12 samples on both sides, and compares **medians** within `max(6, 8%)`; excludes many chance animations by regex (`:350`) and doesn't fail on "recording only" animations.
     - `compare_gravity` (`:366-389`) only prints the most-common 50-unit histogram bin per side; **there is no equality or pass/fail test at all**.
     - `compare_brushes` (`:392-438`) compares one `max(lives)` longest life per brush, medians of travel/speed/turn/turn-rate with tolerances 1.0 u, 4 u/s, 0.05 rad, 0.1 rad/s (`:424-428`), and even accepts port-only motion from separate `SWITCHES` scripted runs (`:420,605-613`); `SWITCHES` is hardcoded only for `PRISON` (`:514-516`); it prints "same ... good of rows" with no assertion.
     - `compare_player` (`:472-482`) compares retail recording to a separate synthetic walk script on `MISSION.VBM` (`:580-588`), only most-common steady speed and a printed max turn; no pass/fail, no acceleration/collision/strafe, and turning prints port only.
     - `lives()` (`:82-98`) splits actor tracks on presence/POLY/placed/distance heuristic `>max(150,3000*dt)`; a port divergence that produces a jump becomes a new "life" and is excluded from speed/gravity/frame statistics instead of failing. `load_port` never sets `placed`, while `load_retail` does, so the segmentations differ asymmetrically.
  7. **The C decoder is checked only against a second decoder by the same author.** `verify()` (`:534-555`) runs `--playdemo` and compares the C decoder's state against `demo_stream.py`, both written from the same decompilation assumptions. It also:
     - samples only every 10th frame (`if frames % 10 == 0`, `:548`);
     - compares only entity slot fields in `ds.EMPTY`, not message events/STATINFO/WELCOME/PLAYERINFO/particle/sound/text/NEWLEVEL; does not check message counts or `D.errors`;
     - uses relative tolerance `1e-4*max(1,abs(a))` (`:552-553`), giving flags tolerance ≈ 2.28e5 and NaN values pass (`abs(NaN) > tol` is false);
     - can crash with `UnboundLocalError` on `snap` if the first state frame precedes the first demo message (`:543-549`); and if `read_state` yields no frames (e.g., failed `--playdemo`), the loop simply reports `0 frames, 0 actor records compared, 0 differ` and passes;
     - `read_state` silently `break`s on a cut state file (`demo_stream.py:216-217`), and `verify` never requires the file/message stream to finish, `D.ended`, or zero errors. `--frames 20000` (`demo_parity.py:538,595`) also bounds long recordings (DEMO3 is listed as 1606.8 s in DESIGN; at 1/60 target frame this is far more than 20k frames/wall-clock seconds), so verification can stop early without failing;
     - `read_demo`/verify share state assumptions (`c14c`/`v150` int, record field layouts, mask handling, `0x8000` discard), so a bug common to both (F5, F6) is invisible.
  8. **The port's C encoder is not exercised against retail.** `compare_start` runs `--demo-follow` (server state files) and applies a Python re-implementation `on_wire()` (`:185-196`) rather than recording actual C messages or comparing encoded bytes. `--verify` uses `--playdemo` (decoder path). Thus the port's `NetEntityDelta_Write` is only unit-tested against its own assumptions; no retail wire-byte oracle exists.
  9. **Only "visible"/live actors are compared in effect.** `compare_start` excludes non-live-at-t0 and player/camera; `counts` (`:615-619`) only prints counts of tracked slots at 8 pulses, not identities/health/damage/AI/RNG/input/state transitions. Claims of "demos play to completion" or "server parity" are stronger than the evidence.

- **Fix:** Replace print-only summaries with explicit pass/fail assertions and denominators; compare all actors across the full recording by stable identity (not slot-order/position pairing), check full trajectories and every frame/message, record/compare actual wire bytes from both sides, use exact bit/field-aware tolerances (especially flags), expose NaN, validate completeness/end/error counts, and use an independent oracle (retail replay trace or memory dump) rather than two same-author decoders.

### F14 — Available docs contain claims stronger than their code (report absent; surrounding claims listed)
- **Severity:** Medium-High (documentation truthfulness)
- **File:line / claim:**
  - `tools/parity/parity/asset_checks.py:683-721`: claims `.DEM` header body is unpinned/Huffman-coded and replay "designed-but-pending"; contradicts `src/engine/net/demo.h:13-17` and `tools/parity/demo_parity.py` which decode and replay raw uncompressed records. Also `check_dem` does not assert `+0x0c == 0x3f000000` or `+0x48`, despite `DESIGN.md:546-547` saying "the check asserts them"; it only warns on duration/tag and prints `body len(data)-64`.
  - `tools/parity/README.md:72-77`: "Decodes DEMO1..3.DEM ... prints one table per recording" — not supported for class-1/ack/oversize records (F3), signed counts (F4), long recordings beyond the frame cap (F13), or failed/truncated runs (F13). The report it points to is absent.
  - `tools/parity/DESIGN.md:82-94`: header offsets/values/timestamp arithmetic contradicted by decomp and decoders (F2).
  - `src/engine/engine_demo.h:8-15`: "the world, the actors, the HUD, sounds and particles are drawn from them through the recorded camera. The map is the recording's" — only the initial map; mid-demo NEWLEVEL/TRANSITION unhandled (F9); sound/particle playback is not verified and KICK/transition state is not reproduced; `--demo-follow` "Nothing else is taken from the file" omits that `fromlevel`/startspot, `rule_skill=0`, and player-info slot selection are also derived from the file/assumption.
  - `src/engine/net/dispatch.h:8-26,95-99`: "every recognized type ... parsed and stored"; 0x42 returns UNIMPLEMENTED, 0x43 empty; "events commit with the message ... leftover rejection pushes nothing" is false for external pool/baseline mutations (F8); retail leftover is non-fatal print (`netcode.md:90-97`).
  - `src/engine/clactors/clactors_entity.h:45-50` and `clactors_entity.c:81-90`: "The whole retail record as CL_ReadEntityDelta fills it ... fields that keep their 32 bits" — false for `+0x44/+0x48` numeric-float conversions and omitted/stale bytes (F5/F12).
  - `src/engine/net/demo.h:14-17`: describes unwrapping framed records because retail player runs 0x449870. The recorder in `CL_HandleMsgs` records the already-unwrapped *inner* class byte from the receive queue (decomp `23560-23605`, `0x449870` at `64609-64720`), so legitimate recordings contain class 0; class-1 handling is defensive and absent from Python (F3). Either way the C/Python pair disagrees.
  - `src/engine/clactors/clactors_entity.c:104-108` / test `clactors_entity_test.c:148-163`: "wire record has the retail field offsets" / "wire record converts back to an actor" only checks a self round-trip on the port's own layout, not retail semantics for +0x14c/+0x150 or full-record zeroing.
- **Failing scenario:** A reader trusts these statements as verified results; the code and independent decomp evidence show narrower coverage or opposite behavior.
- **Fix:** Align docs with code/decomp, add tests for the missing record fields and mid-demo transitions, and publish the missing `PARITY-REPORT.md`/`formats/dem.md` with exact claim strength.

### F15 — `NetDemo` sentinel/negative-time and state-rollback edge cases
- **Severity:** Low-Medium
- **File:line:** `src/engine/net/demo.c:44-49,57-67,102-105`; `src/engine/engine_demo.c:111-130,283-297`
- **Evidence:** `NetDemo_NextTime` returns `-1.0f` for both end/truncated-header and any genuinely negative timestamp; `client_run` treats `t < 0` as "due now" (`if (t >= 0 && t > clock) return;`), so a corrupt record with a negative time is dispatched immediately, while `next_frame_time` treats it as end (`if (n < 0) return -1`). `NetDemo_Next` returns `NET_DEMO_END` only when `pos == len`; if `pos > len` (caller-corrupted public struct or future arithmetic bug), `len - pos` underflows and `NetDemo_Next`/`NextTime` can read outside the buffer. `NetDemo_MapName` silently returns `""` on the first decode error and does not skip malformed records.
- **Failing scenario:** A corrupt recording with a negative time causes different playback between `--playdemo` and `--demo-follow`; a caller that advances/copies a `NetDemo` past EOF can trigger out-of-bounds reads in `NetDemo_NextTime`/`NetDemo_Next` (both use unsigned `len - pos` without checking `pos <= len`).
- **Fix:** Use a distinct end/truncated sentinel (or out-parameter), reject/clamp negative/NaN timestamps in both paths, and check `pos > len` before subtraction in `NetDemo_Next`/`NetDemo_NextTime`.

---

## Verdict

**Not verified / fails adversarial verification for a "parity proven" claim.** The C decoder/entity code is mostly memory-safe on truncated records in isolation (bounds checks in `demo.c`, dispatch count/index checks, `Msg_Read*` poisoning, per-record rollback), and the mask order (including `0x8000` between `+0x18c` and `+0x1b8`) and default values in `NetEntityDelta_Defaults` match the decompiled writer/reader. However:

1. The two central format/parity documents are absent, and the present docs contradict the decoders and decomp on the `.DEM` header/body layout (F1–F2).
2. C and Python decoders disagree on framing, signed counts, 0x42, and limits (F3–F4).
3. Field-type/modeling errors at `+0x44/+0x48` (raw int record vs retail float) and fixed-point rounding assumptions are invisible to the self-referential check (F5–F6).
4. Playback does not handle mid-demo level transitions and cannot return to a normal game; follow mode leaks state (F9–F11).
5. The parity method is structurally weaker than its own docstrings: first-appearance-only, slot-order/2-unit pairing, huge relative tolerance on flags, medians with no assertions, print-only gravity/brush/player tables, partial-frame sampling, silent truncation, and a second decoder by the same author (F13–F14).

**Required before any positive verdict:** supply `PARITY-REPORT.md`/`formats/dem.md`; resolve F2 with a hexdump of a real DEMO; fix/verify F3–F6; add full-record/transition tests; replace self-referential verification with an independent oracle (retail playback/state or byte-level wire comparison) and explicit pass/fail assertions.

## What I did NOT verify

- I did not read the absent `research/notes/PARITY-REPORT.md` or `research/notes/formats/dem.md`, so their literal claim list could not be audited.
- I did not run the engine, `demo_parity.py`, or any C test binary (no `.DEM`/assets were present, and I avoided creating build artifacts beyond the required report file); results here are static-analysis/decomp comparisons.
- I did not verify the actual shipped `DEMO1..3.DEM` bytes/header values; the F2 contradiction is unresolved without them.
- I did not disassemble `0x43e510` or the x87 control-word state at runtime; F6 states the risk/evidence from decomp and notes, not a confirmed bit-level result.
- I did not verify renderer/audio/HUD consumer behavior for stale CLACTORS bytes or record `+0x44/+0x48` types beyond identifying the producers/consumers in the reviewed files.
- I did not audit `huffman.c`, `net_live.c`, `net_peer.c`, `net_recv.c`, or `stat.c` beyond their use in dispatch/tests; nor `engine_frame.c`/`engine_level.c` beyond the demo hook and level-load/quit paths.

---

## Resolution (coordinator, 2026-12-22)

| Finding | Outcome |
|---|---|
| F1 | Not a defect: both documents exist; the audit copy left them out |
| F2 | The decoder is right (it reads all three recordings to the end). `DESIGN.md` and `asset_checks.py` still describe the old layout: open |
| F13.4, F13.7 (tolerances, NaN) | Hold. Whole-number fields are now compared exactly and NaN fails. The rerun is in the parity report: 404 of 407 actors equal in every field, 3 explained |
| F13, the rest | Accepted as limits of the method. The report must not be read as "the server matches everywhere": it covers actors in the same place, shown to the recorded client, and medians |
| F6 | Holds for the encoder: 0x43e510 rounds. Playback and single-player do not use it: open |
| F9 | Held, fixed: a NEWLEVEL after the first resets the client's actors, sound and music and loads the map (0x416fa0); a KICK ends playback. Tested with a recording joined from DEMO1 and DEMO2: after the change the actors on show equal DEMO2 played alone. `--demo-follow` stops there, since the simulation stays on its level. The transition banner (0x2f) is not drawn |
| F10 | Held for playback, fixed: `EngineDemo_Stop`, the demo loop, and a game started from the middle of a recording that equals one started without it (`engine_demo_selftest.c`). `--playdemo` in a window is followed by the menu; with `--frames`, `--script`, `--demo-state` or no window the program still ends. Does not apply to `--demo-follow`: it carries the actor on purpose and its end is the program's |
| F3, F4, F5, F7, F8, F11, F12 | Not yet examined |

### Resolution, continued (Claude Opus 5.6, 2026-12-23)

| Finding | Outcome |
|---|---|
| F2 | Fixed in `asset_checks.py`: the header of `formats/dem.md`, and every message decoded to the last byte |
| F3 | Fixed: `demo_stream.py` refuses class 1 and acknowledgements, records over 0x7ff bytes and under 2. The C reader still unwraps class 1, which no recording has |
| F4 | Fixed: the count limits of `dispatch.c`, negative player counts mean none as in retail. 0x42 is refused by both. Leftover bytes stay an error in both: for a decoder that is checked against the files they are a sign of a misread. Test: `python3 -m parity demo-selftest`, 24 cases |
| F6 | **Holds for two fields only.** `0x43e510` rounds, but `0x42ba00`, `0x42baa0`, `0x42baf0`, `0x42bb40` and `0x42b730` first call `0x4ad270`, the C library's `floor` (control word 0x173f), so their bytes are the floor. In the recordings the fraction byte of 6642 entity messages is the floor 6642 times and the nearest value about half the time. Without the floor, hence rounded: the one-byte angle (`0x42b709`) and `+0x18c` (`0x47b304`). Both fixed, and negative values now take the floor instead of being cut toward zero. Golden bytes at the half steps in `sizebuf_test.c` and `entity_delta_test.c` |
| F7 | Holds, fixed: bit 27 goes after any change of the flag word (`0x47acc1` to `0x47acf7`) |
| F8 | Refuted: retail applies actor records one by one too. The comments in `dispatch.c` said otherwise and are corrected |
| F12 | Fixed: `Clactors_FromWire` clears the record first and keeps only the back-pointer at `+0x20` |

After these changes the port's simulation along all three recordings is byte for byte what it
was before.
