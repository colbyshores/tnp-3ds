# Spawn placement — adversarial verification

- Verifier: `litellm/deepseek-v4.1-flash` (`variant: high`)
- Date: 2026-12-05 (initial); re-verified 2026-12-05 after fixes
- Initial scope: player startspot selection and the "wedged → relocate" rule in
  `src/engine/engine_subsystems.c` (`Engine_SpawnPlayerEntity`,
  `player_free_dirs`), the sweep semantics in `src/engine/physics/physics.c`
  (`phys_hull_box`, `phys_swept_entry`, `phys_clip_face`), and the COMPANY
  startspot metadata.
- Re-verification scope: only the changed regions — `phys_swept_entry`
  (physics.c:592-615), `Engine_SpawnPlayerEntity` / startspot filter
  (engine_subsystems.c:761-831), the removal of `player_free_dirs` and the
  relocation, the function/audio headers, and the audio-listener correction.
- Method: read-only targeted source review; engine build; boundary check;
  physics selftest; world check; 2-frame COMPANY run; standalone S06 probe
  linked against the rebuilt physics objects. No repository file other than
  this note was edited. No Ghidra, vault access, or `make clean`.

## Verdict (after fixes)

**PASS — SP-1 through SP-5 are fixed and verified; the port now spawns at
STARTSPOT06 `(960,-824,48)`, and S06 is 4/4 free at the authored plane.**

The live 2-frame run reports `player_spawn rc=0 health=599 routine=35798
r=25 h=64` and `spawned at STARTSPOT06 slot 258 at 960,-824,48`. The
move-then-relocate rule is gone. The S06 tangency that produced the 0/4 is now
classified as a non-entering touch by `phys_swept_entry`, and the direct probe
reports `freeDirs=4/4` at `z=48` with no lift (previously 0/4).

### Original verdict (pre-fix, superseded)

**FAIL (fidelity) — the relocation was triggered by a ULP-scale coplanar-contact
artifact, and it landed the player on a spot the map marks `netgame=nosingle`.**

S06 is not physically wedged: its hull bottom sits on the spawn floor `z=48`,
and the four surrounding pit/cubicle walls top out at exactly `z=48`. The old
`phys_swept_entry` returned `0` for every `g0 <= 0`, so the shared boundary plane
was a blocking hit at `t=0`; a `7.6e-6` lift (one hull-centre ULP) turned the
result 0/4 → 4/4. The relocation then moved the player to STARTSPOT07, which
carries `netgame=nosingle`, because the candidate filter was name-prefix-only and
also admitted `fromlevel=dome` spots. That behavior is gone.

## Re-verification checks (after fixes)

- `make -C src/engine` → `Nothing to be done` (engine objects/binary current).
- `make -C src/engine boundary` → `engine-object undefined symbols:` (empty) /
  `PAL boundary OK`.
- `make -C src/engine/physics/tests check VPK=.../TC/MAPS.VPK` → **PASS**,
  including the synthetic sweep/slide/step/friction cases and the real COMPANY
  map (`faces=12269 entries=18999 actors=275 polyobjs=69`; downward sweeps hit
  real faces at `z=-768`; slide/step/slope/actor-polyobj cases sane).
- `make -C src/engine/world/tests -f Makefile.world check` → **PASS**
  (`world_selftest`, `world_motiontest`, `world_script_selftest`; the script
  harness reports `13 checks, 0 failures`). The motion checks include "wall
  mover advanced then stopped short", "grounded mover rests at its origin
  height (no epsilon sink)", and gravity/floor velocity kills.
- 2-frame COMPANY:
  `./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map
  'MAPS\COMPANY.VBM' --frames 2`
  → `PLAYER: player_spawn rc=0 health=599 routine=35798 r=25 h=64`;
  `PLAYER: spawned at STARTSPOT06 slot 258 at 960,-824,48`.
- `/tmp/kilo/spawn_probe3` (re-linked against the rebuilt physics object), S06
  `(960,-824,48)`, hull r=25 h=64:
  - `down trace from z50.0: hit dist=2.00 -> floor z=48.00 n=(0,0,1) type=1`
  - `up trace: no hit`
  - `z=48.00`: `freeDirs=4/4`
  - `nextafterf(48,+inf)=48.000003815`: `freeDirs=4/4`
  - `48+2^-17=48.000007629`: `freeDirs=4/4`
  - Every tested lift `0 … +4` is 4/4.

## `g0` classification review

`phys_swept_entry` (physics.c:592-615) now returns:

| condition | return | meaning | check |
|-----------|--------|---------|-------|
| `g0 < 0` | `0` | already overlapping | unchanged from pre-fix; correct |
| `g0 == 0`, `denom >= 0` | `-1` | touching/parallel/away; not entering | **new**; this is the S06 fix |
| `g0 == 0`, `denom < 0` | `0` | on the plane, moving into it | correct on-plane entry |
| `g0 > 0`, `denom < 0` | `g0 / -denom` | enters at `t>0` | unchanged |
| `g0 > 0`, `denom >= 0` | `-1` | away/parallel; never enters | unchanged |

The branch order is load-bearing: the `g0 < 0` overlap test stays first (a true
overlap must report `t=0`), and the new `denom >= 0` test runs before the
`g0 == 0` entry test, so a tangent contact that is not moving into the plane is
rejected instead of being reported as an entry.

Checked against the real cases:

- **Floor rest / ground contact.** Downward probe: `g0 == 0`, `denom = n·d < 0`
  (floor normal +z, d −z) → `0`, a hit at `t=0`. Unchanged; the down trace still
  finds the floor at `z=48`.
- **Floor slide.** Horizontal movement while touching the floor: `g0 == 0`,
  `denom = 0` → `-1`, so the floor is not a self-hit for a horizontal slide.
  Correct (the ground probe is separate and still hits).
- **Wall approach from outside.** `g0 > 0`, `denom < 0` → positive entry time.
  Unchanged; normal walls still block at the correct `t`.
- **Wall slide / move away while touching.** `g0 == 0`, `denom >= 0` → `-1`.
  This also fixes a latent "sticky wall" (the old code returned 0 for
  `g0 == 0` even when moving away), and it is what makes S06's four horizontal
  cardinal sweeps free.
- **True overlap.** `g0 < 0` → `0` regardless of `denom`. Unchanged.
- **S06 top-edge planes.** Horizontal movement makes `denom = 0`; at hull bottom
  `z=48` the top-edge `g0 == 0`, so `te = -1`. `phys_clip_face` rejects the face
  on `te < 0` (physics.c:685), so the pit/cubicle walls no longer block the
  spawn-plane probes.

The exact `g0 == 0.0f` comparison is intentional and not knife-edge for
horizontal motion: any `g0 >= 0` with `denom = 0` returns `-1`, so near-tangent
positive values behave the same as exact zero. For non-horizontal motion a tiny
positive `g0` with `denom < 0` yields a tiny positive `t`, which is the correct
"slightly above and falling" entry.

## Physics regression risk

No regression found in the exercised set: the physics selftest (synthetic +
real COMPANY), the world motion/script harness, and the engine boundary all
pass. The floor/resting-contact cases are explicitly covered ("grounded mover
rests at its origin height (no epsilon sink)") and still pass.

Residual risk (LOW): no dedicated synthetic test pins the new
`g0 == 0 && denom >= 0` branch. It is exercised indirectly by the S06 probe and
by the world harness's touching/resting cases, but a future refactor could drop
the `denom >= 0` ordering without a named test failing. Adding one
"touching + moving away/parallel does not enter" case to `physics_selftest.c`
would close this.

## Startspot filter and S06 / fallback behavior

`Engine_SpawnPlayerEntity` (engine_subsystems.c:781-831) now collects startspots
and marks a spot valid when `fromlevel == "start"` and
`netgame != "nosingle"` (`:809-815`); it prefers `STARTSPOT06` (`:811-812`),
falls back to the first valid spot (`:813-814`, `:822-823`), and only then to the
first startspot (`:823`). The relocation and free-direction metric are gone.

- COMPANY: S06 is the only valid `fromlevel=start` / non-`nosingle` spot; the
  live run confirms it is selected. This is the correct single-player outcome.
- Fallback ordering is correct by inspection: `valid` is 1-based, so
  `valid - 1` is the first valid index; `pref < 0` with no valid spot selects
  index 0 as the documented last resort.
- Residual (LOW): the spot array is capped at 16 (`nspots < 16`); a map with
  more than 16 startspots and S06 after the 16th would miss the preference. Not
  exercised by COMPANY. Duplicate `STARTSPOT06` names would take the last
  occurrence. Neither is a regression.

## Docs accuracy

- `engine_subsystems.c:761-769` now states the valid-startspot rule, the S06
  preference, the first-valid/first-startspot fallback, and that this is a port
  convention rather than a retail-service claim. Accurate.
- `engine_audio.h:42-47` now states the port spawns at the pinned single-player
  spot (COMPANY STARTSPOT06) with no relocation. Accurate for COMPANY.
- `audio-listener-live.md:208-217` appends a coordinator correction that
  supersedes ALV-1's "wedged" premise and records the S06 spawn. The earlier
  ALV-1 row text (`:19`, `:50`) still contains the pre-fix wording but is
  explicitly superseded by the appended correction. Acceptable as an addendum;
  an inline strike-through would read cleaner.

## Findings

| id | status | sev | location | claim | evidence | resolution |
|----|--------|-----|----------|-------|----------|------------|
| SP-1 | **FIXED** | HIGH | `engine_subsystems.c:877-896` (pre-fix); `physics.c:592-615` | S06 had 0 free directions / was wedged for the 25/64 hull. | The 0/4 was a coplanar top-edge artifact: floor and all four walls top out at `z=48`, hull bottom `z=48`. | `phys_swept_entry` returns `-1` for `g0==0 && denom>=0`; the S06 probe is now 4/4 at `z=48` (and at every lift), and the down trace still finds the floor at 48. Live run spawns S06. |
| SP-2 | **FIXED** | HIGH | `engine_subsystems.c:781-831` | The filter admitted `nosingle` and `fromlevel=dome` spots; relocation left the only valid single-player spot. | Pre-fix: name-prefix-only filter; live run relocated to `netgame=nosingle` S07. | Filter requires `fromlevel=start` and excludes `netgame=nosingle`; S06 is preferred. Live run spawns `STARTSPOT06` at `(960,-824,48)`. |
| SP-3 | **FIXED (removed)** | MEDIUM | pre-fix `engine_subsystems.c:777-802` | The free-direction metric probed at the authored z and used a 0.05f escape. | Pre-fix `player_free_dirs`. | The metric and `player_free_dirs` are deleted; no replacement scoring is used. |
| SP-4 | **FIXED (removed)** | MEDIUM | pre-fix `engine_subsystems.c:877-895` | Relocation ranked candidates and could select a `fromlevel=dome` spot on a tie. | Pre-fix tie between S07 and dome spots. | The relocation is deleted; selection is a validity filter, not a score. |
| SP-5 | **FIXED** | LOW | `engine_subsystems.c:761-769`; `engine_audio.h:42-47`; `audio-listener-live.md:208-217` | The headers omitted/contradicted the relocation and the `nosingle` rule. | Pre-fix header said "falling back to the first startspot" and the audio header implied S06 was always used. | Both headers now describe the valid-startspot rule and the actual S06 spawn; the audio-listener audit has an appended correction. |
| SP-6 | **OPEN (INFO)** | INFO | `engine_subsystems.c` (selfIndex); `world_motion.c:131-134` | The sweep does not honor `selfIndex`. | Latent: the player has no actor brush at spawn (`type=1`, FACE). | No action for this slice; keep the `world_motion.c` caveat. |

## Original evidence (pre-fix, retained)

- S06 `(960,-824,48)`: floor `z=48`; all four blocking faces are vertical
  pit/cubicle walls with max `z=48` (`+x/-x: x[912,960] y[-912,-768]`;
  `+y: x[960,1056] y=-912`; `-y: x[912,1008] y=-768`). Hull `z[48,112]`; the
  only intersection was the `z=48` boundary. The old `g0 <= 0` → `0` made that
  boundary a hit at `t=0` for all four cardinals; a `7.6e-6` lift gave 4/4.
- The `-x` face also showed the AABB corner-support effect (origin ~27.8 in
  front of the infinite plane, AABB support `1.265·25=31.6`, cylinder support 25),
  but that was not the cause of 0/4: the one-hull-centre-ULP lift freed all four.
- S07 `(960,-712,32)`: floor `z=0`, two real blocked directions; its 2/4 was
  real geometry, so the old relocation replaced a 4/4 spot with a 2/4 spot.
  Moot now that the relocation is gone.

## Limitations

- The re-verification is targeted to the changed regions and COMPANY. I did not
  re-run a full interactive input test; the controller's reported live W move
  `(960,-824,48) -> (960,-898,48)` is consistent with the probe's 4/4 free
  result but was not independently reproduced here.
- Retail start-spot service semantics (`SV_PickStartSpot`) were not decompiled;
  the `netgame`/`fromlevel` reading is from the map keys and existing port
  comments.
- The exact normal-orientation convention (`PHYS_FF_DISAGREE`) was not needed
  for the verdict.
- Only COMPANY was exercised; a map whose S06 is genuinely enclosed would still
  need a real spawn-service fallback (the port's last-resort first-startspot
  fallback remains a disclosed convention, not retail behavior).
