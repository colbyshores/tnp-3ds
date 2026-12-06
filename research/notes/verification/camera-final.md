# Camera final audit — entity-origin follow, citations, and comments

- **Auditor:** `litellm/deepseek-v4.1-flash` (adversarial verifier; independent of the drafter)
- **Date:** 2026-12-06
- **Scope:** read-only audit of the final post-audit camera edits in the working tree
  (HEAD `2fd05d5`, parent `cd58467`). The only pre-existing working-tree change was
  `research/notes/verification/pal-present-gate.md`, left untouched.
- **Method:** source read, `git blame`, forced rebuild, unit suites, headless runs, and
  `gdb` breakpoints on `Entity_SetOrigin` (no Ghidra).
- **Verdict:** **PASS WITH FINDINGS** — no behavioral defect found; the findings are
  stale text in a prior verification note plus a comment-completeness gap.

---

## 1. Edits audited

| Edit | Where | Result |
|---|---|---|
| Camera entity origin follows `g_cam_origin` each frame, in addition to angles | `src/engine/engine_frame.c:403-405` (blame `cd58467`) | **Correct, per-frame** |
| `present\|camera` scan citation `0x414ff0 (snapshot 19135-19148)` replaces `19223-19244` | `camera.h:238,317`; `engine_frame.c:36,271,386,798` | **Correct / consistent** |
| Prim mapping: `crossProduct (0x117f0)`, `dotProduct (0x1188e/0x118c7)` | `camera.h:257-258` | **Correct** (matches camera-pcode-service.md F2) |
| `cameraCode` default 0 is inferred, not pinned | `camera.h:267-268` | **Correct** |
| Service aborts before the angle state machine; +pi is paired with a subtract | `camera.h:268-272` | **Correct** (matches pcode-service F1) |
| Duplicate "See camera.h" citation removed | `engine_frame.c` | **Confirmed absent** |

`git status` before and after audit: only `research/notes/verification/pal-present-gate.md`
modified (pre-existing, unrelated). No source edit was made by this audit.

## 2. Origin follow — mechanism and runtime evidence

- Spawn seeds the camera entity from the player origin: `engine_frame.c:328-329`
  (`camera_entity_spawn`).
- `camera_actor_step` then writes the eye origin each frame:
  `engine_frame.c:403-405` (`Entity_SetOrigin(ce, g_cam_origin...)`), under
  `g_cam_origin_ready`, after the angle writes.
- Ordering is correct: `camera_follow_step()` (which publishes `g_cam_origin`,
  `engine_frame.c:257-260`) runs before `camera_actor_step()` at
  `engine_frame.c:999-1001`.
- `Entity_SetOrigin` only stores the three floats (`entity.c:299-307`); it has no
  collision/animation side channel.

`gdb` breakpoint on `Entity_SetOrigin` (`--frames 2`, COMPANY):
- `camera_entity_spawn` → camera entity `0x…f9834` set to `(960, -824, 48)` (player origin).
- frame 1 `camera_actor_step` → same entity set to `(960, -824, 432.5)`.
- frame 2 `camera_actor_step` → same entity set to `(960, -824, 432.2)`.
So the write is the camera entity's origin, every frame, tracking `g_cam_origin`.

### No side effects (position / view / listener / render)

- **View:** `Scene_FollowCamera` + `phase_render` overwrite `cam.origin` from
  `g_cam_origin` (`engine_frame.c:793-796`) and read the record angles via COPY_ONLY
  (`engine_frame.c:798-805`); the entity origin is not read.
- **Listener:** `EngineAudio_SetListener` uses `g_cam_origin`
  (`engine_frame.c:500-501`), not the camera entity.
- **Position:** headless stat line keeps `player (960,-824,48) v 0,0,0 yaw -90`,
  identical across frames.
- **Motion:** `world_motion_apply` gates on non-zero velocity (`world_motion.c:99-105`);
  the camera entity is zero-velocity, and the gdb log shows no `world_motion_apply`
  write to the camera entity.
- **Render:** camera entity has `state = 0` and `KVIndex = -1`
  (`Entity_InitTimed` memsets and sets KV to `-1`), so `scene_entity_resolve`
  (`scene.c:1210-1215`) returns 0 before any frame lookup — the camera is not drawn.
  Headless confirms `drawn=5266`, `sprites=3` (gurney pillow + toilet only) both with
  the camera entity present and after its origin moves.

## 3. Citation / comment verification

- `0x414ff0 (snapshot 19135-19148)` is the correct present|camera COPY_ONLY scan
  (`camera-actor-record.md` §2 independently confirms 19135-19148; `19223-19244` was the
  decomp window for the next function).
- Prim mapping `crossProduct 0x117f0` / `dotProduct 0x1188e,0x118c7` matches
  `camera-pcode-service.md` F2 exactly (earlier mapping had these swapped).
- No `19223`/`19244` remains in camera/engine/clactors code (`grep` clean).
- `cameraCode` text now says "inferred, not pinned" (`camera.h:268`) and the abort point
  (`findNonThinkingVisible 0x11582` default; `copyFloatToInt 0x11617` on 706) matches the
  pcode-service note F1/F2. The `+pi` add is correctly described as paired with the
  `0x11587` subtract.
- Duplicate "See camera.h for the full citation." sentence is gone.

## 4. Verification runs

| Check | Result |
|---|---|
| `make -B -C src/engine` | clean rebuild, no warnings/errors |
| `make -C src/engine boundary` | `PAL boundary OK` |
| `make -C src/engine/camera/tests test` | `camera_test` 105/0; `camera_transport_test` 45/0 |
| `make -C src/engine/clactors/tests test` | `clactors_test` 75/0; `clactors_entity_test` 24/0 |
| `./tnp_engine --frames 5` (no map) | 5 frames, exit 0 |
| `./tnp_engine … --map MAPS/COMPANY.VBM --frames 3 --trace-player` | exit 0; frame 1-3: player `(960,-824,48)` v 0,0,0 yaw -90; cam `(960,-824,432)` tilt 25; `view_pitch -65`; `cam_slot 259`; `cam_flags 3355443200`; `faces 5266` |

## 5. Findings

1. **F-1 (stale prior note, not behavior).** `camera-actor-record.md:256` still says
   "Camera entity origin is set once at spawn. It is not updated as the player moves."
   Current code updates it every frame (`engine_frame.c:403-405`), proven by gdb. This
   residual is **stale**; it is not a defect in the code.
2. **F-2 (stale prior note, resolved).** The same note's residual #4 (`camera-actor-record.md:260-264`)
   still lists the `19223-19244` citation and "reserved slot" wording as unfixed. Both are
   gone in the current tree (`grep` clean; `0x414ff0 (19135-19148)` used throughout).
3. **F-3 (comment completeness, advisory).** The `camera_actor_step`/file-header comments
   describe the angle transport but do not mention the new per-frame origin write. Not a
   contradiction, but the behavior is undocumented beside the code that does it.
4. **F-4 (cosmetic).** `camera.h:251` says "Ten normal-path prims" and then names two in
   the preceding sentence and eight in the list. The set is correct; the "normal-path"
   label is loose because `copyFloatToInt` is the 706-path fault.

No behavioral regression, citation error, or prim-mapping error was found. The
disclosed residual (renderer yaw stays the port convention; camera entity is not a
persistent retail entity) is unchanged and does not affect this edit.
