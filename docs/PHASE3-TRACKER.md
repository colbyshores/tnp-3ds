# Phase 3 tracker — portable engine reimplementation

**Branch:** `phase3-gameplay` (earlier slices: `reconstruction`). **Licensing:** GPL v2 derivative posture (`PROJECT-SPEC.md §3.1.1`).
**Started:** 2026-11-30. Read `PHASE2-FINDINGS.md` first — it is the specification this phase is written from.

---

## Current status — 2026-12-23

What matches retail, how that is known and what is missing: `docs/CONFORMANCE.md`. In short:

| Area | State | Evidence |
|---|---|---|
| Assets, maps, textures, animation tables | done | shipped files load and rebuild; `assettool verify` |
| Scripts, message pump, level start | done; no script fault in the whole recorded game | `message-pump.md`, `script-names-stack.md`, `level-start.md`, `state-jump.md` |
| Actors, collision, motion | done; order of visiting, grid, brushes that move and turn as in retail; all 301 slot numbers of PRISON equal. MISSION's catapult is a port decision (PD-WM4) | `visiting-order-round2.md`, `brush-order.md`, `grid-birth.md`, `turn-rider.md`, `rounded-hull.md`, `catapult-throw.md`, `PARITY-REPORT.md` |
| Level changes, saved games, menus, PDD | done | `level-players-camera.md`, `save-menu-pdd.md` |
| Key bindings, working options, saved settings | done, two audits resolved | `menu-options-bindings.md`, `menu-fixes-round2.md` |
| Playback of retail recordings, demo loop | done | `demo-parity.md`, `engine_demo_selftest` |
| Software renderer (default) | done with see-through faces, liquids, moving lights and glowing lightmaps, IR goggles, remote monitors; compared with retail in one view | `see-through-faces.md`, `lights-particles.md` |
| 3D-card renderer (OpenGL, PICA200) | done with the original's coloured light; compared with the original's 3D mode at five places; names over players missing; on a real Old 3DS the whole recorded game | `GPU-RENDERER.md`, `analysis/d3d-mode.md`, `gpu-*.md`, `d3d-*.md` |
| Particles, flames, lasers, smoke | done; never compared with a retail picture | `lights-particles.md`, `actor-effects.md` |
| Camera | done; the start view equals retail's | `CONFORMANCE.md` |
| Sound, music, CD tracks | done, sound priorities included; never compared with retail by ear | `audio-*.md`, `lights-particles.md` |
| Cutscenes | done; decoding equals ffmpeg's | `cutscenes.md` |
| Authoring tools, pack codec | done except MnuGen and the 3ds Max exporter | `authoring-tools.md`, `rle-codec-similarity.md`, `level-tools-similarity.md` |
| Known original defects (3.2.5) | done, switchable | `CONFORMANCE.md`, Maps and Sound effects |
| Provenance per file (3.4) | done: 442 files | `tools/provenance_check.py` |
| All tests in one command | done: 54 suites | `tools/run_tests.sh` |
| 3DS | two processors, either renderer, even pictures. **On a real Old 3DS** the whole recorded game with the chip: 21.7 ms in the median, loads up to 8.9 s; the software renderer 54 ms in COMPANY | `PORT-3DS.md`, `HARDWARE-TEST.md`, `two-cores.md`, `pacing.md` |
| Playing it through | **done on Recruit, menu to ending, recorded keys only**; every level but KAW1 to KAW3. Harder skills: recorded through 5 levels on Mercenary, 2 on Commando, 1 on Legionnaire; the bot dies after that | `tools/playthrough/README.md` |
| Multiplayer | playable from the command line on the PC; menu and 3DS measurements missing | `MULTIPLAYER.md` |

---

## Status of 2026-12-04 (history)

| Area | State | Evidence / audit |
|---|---|---|
| PAL, resource/VPK, zone, MAP, TEX, SEQ, renderer, entities, pcode, physics | complete slices | committed through `5252ed5`; asset suite 167/0, map/tex/zone/sprite/render selftests |
| Audio (mixer, WAV, sound prims, SEQ sound table) | complete | `3dc4b4e`; `verification/audio-mixer-sound-prims.md` PASS (81/18 + prims 292) |
| Audio end-to-end provider (entity-routed SND_Play) | complete | `5775111`; `verification/audio-integration.md` PASS (realtest 40) |
| SEQ registry single-owner | complete | `b5a170c`; `verification/seq-ownership.md` PASS |
| Audio per-emitter cap + 10 Hz refresh | complete (3-channel form) | `b5a170c`; `verification/audio-cap-refresh.md` PASS (realtest 60) |
| Live frame loop: video/palette, world+entity render, present, statbar | complete | `f650f45`; `verification/live-render.md`; warm frame ~23 ms |
| Baked-surface cache (Munge_Bake) | complete | `f650f45`; `verification/scene-munge-cache.md` PASS (cold 480 ms -> warm 24 ms) |
| Player entity + input + follow camera | working port seam | `f650f45`; `verification/input-player-live.md` PASS; player at COMPANY STARTSPOT06; movement currently limited by the spawn cubicle |
| Motion grounding (resting contact, gravity) | complete | `f650f45`; `verification/physics-resting-contact.md` PASS (R1-R6) |
| HUD | lane complete + live composition | `engine/hud` selftest; `f650f45` draws it; health/ammo/armor field values still placeholders |
| Console core (commands, cvars, wait/frame ring, `+cmd`, `quit`) | complete | `verification/console-core.md` PASS; selftest 50/0 |
| Text/.SFD font lane | complete | `verification/text-font.md` PASS; selftest 10/0 (scifnt + console sheets) |
| Menu core (main/skill, draw, `--menu`, input/nav) | complete | `verification/menu-core.md`; selftest 20/0; live menu -> start works |
| Console UI overlay (256x64 ring, input line, history, console.sfd) | complete | `verification/console-ui.md`; selftest 21/0; backquote opens, `echo hi` runs live |
| Script spawn providers + integration fixes | complete | `verification/phase3-integration.md` PASS (INT-03 intentional); spawn selftest 13/0; map-only boot spawns 258+player; menu START stuffs RULE_SKILL |
| Audio snd_pow seam + cvar (1.04f pinned) | complete | `5066038`; `verification/audio-sndpow.md` PASS; cvar wiring in the wiring commit |
| CLACTORS render-object array + 6-channel cap seam | complete (seam; entity/render-flag wiring pending) | `qwen-round2-review.md` PASS; clactors 47/0, audio 81/18/108 |
| Menu Options + console exec/config loader | complete | `0e398bd`/`df416f6`; `verification/menu-console-2.md` PASS; menu, console 62/0; exec searches VPK/TC and refuses oversize |
| Menu Controls/Audio/Video submenus + type-aware cvar routing | complete | `menu-cvar-routing.md`; toggles flip, sliders/choices now have pinned [lo,hi]/step and values route; `menu-values.md`; menu 96/0 |
| Menu slider/choice value sets | complete | `menu-values.md`; 17 records [lo,hi], step 0.05, clamp/no-wrap, choice labels; Menu_SetItemValue clamps; INPUT_MENU_LEFT/RIGHT wired via `menu-input.md`; both arrows toggle type-1 too |
| Pcode content prims + primitive-registry init | complete | `verification/pcode-content-prims*.md` PASS; named queries/moveActor in `136ffa2`; prims 337/0 |
| Player class spawn (`player_spawn`, health/routine) | complete | `600470b`; `verification/player-class-spawn.md` PASS WITH LOW; rc=0, health=599, routine player_ai; input wins at the motion boundary |
| Player spawn placement (valid single-player S06; tangential-contact fix) | complete | `verification/spawn-placement.md`; live W at S06 moved 74 units; PD-P1 AABB corner remains a disclosed limit |
| Live audio listener (follow camera + panYaw=yaw-pi/2) | complete (pin exercised at S06) | `verification/audio-listener-live.md`; pre-tick + pre-refresh publish, no-player reset, console path |
| Netcode: Huffman codec (NET_Encode/Decode) | complete | `huffman-codec.md`; table dumped bit-exact from 0x513ee0; test 26/0; not yet wired to a transport |
| Netcode: sizebuf/MSG primitive layer | complete | `sizebuf-msg.md`; 27/0; LE writers/readers, angle/fixed-point, non-fatal overflow/under-read, poison; N1/N2/N4 fixed |
| Netcode: transport seam + loopback | complete | `net-transport.md`; 18-slot C seam, caller-owned 0x1fa0 ring, 42/0; framing/one-queue are port decisions |
| Netcode: STATINFO server writer + event ring | complete | `net-stat-write.md`; FUN_0047b850 masks, full loopback convergence, one-count-per-message, removal 9 bytes; effects are events (not applied) |
| Particle frame integration | complete (deterministic) | `particle-frame.md`; spawn/think/age/draw wired, RNG cases/additive/blend seams |
| Render particles/activepulse | partial | `particle-color.md`; deterministic colour/palette/box fill added; RNG/blend/Z seams | `particle-draw.md`; projection/size/reject/clamp/vertex draw added; colour palette/rasterizer remain seams | `particle-thinker.md`; thinker aging/free, deterministic emits/thinker spawns, render walk/class; RNG bodies and draw consumer unpinned | `render-fx.md`; bounded pool + emit/classifier + case 0, activepulse clear-bit reset; remaining RNG cases/thinker/render consumer unpinned |
| Net effects: text/transition/newlevel | complete (pinned subset) | `hud-effects.md`; center/chat rings with pinned caps/channels, transition/newlevel store-only, ALT seam; particle/score/welcome/playerinfo still NULL |
| Net effects: sound consumer | complete | `audio-net-effects.md`; 0x28/0x29 -> EngineAudio_PlaySoundAt (wire pos spawn, refresh entity origin), other §7 events consumed with NULL callbacks (not applied) |
| Engine net stat loop (local loopback) | complete | `engine-net-loop.md`; STATINFO delta -> NetLive class-1 -> dispatch -> HUD stat, one pump/frame; no DirectPlay peer; effects remain events |
| Camera path prims | complete | `camera-prims.md`; ten prims registered (copy/angle/dot/cross/findActor/spawn/visibility seams); cameraCode has no writer; service still not executed |
| UDP engine selection | complete (port decision) | `engine-udp.md`; --netudp swap, loopback fallback, no-peer stat snapshot; DirectPlay absent |
| UDP peer transport | complete (port decision) | `udp-transport.md`; PAL non-blocking UDP seam + 18-slot driver, class frames verbatim, no fragmentation/retransmit; not engine-wired |
| Net receive/ack policy | complete (port decision) | `net-recv-ack.md`; class-1 dedupe/in-order gate, class-2 ack port frame, Net_Ack retirement, two-endpoint harness; retail receive walk unpinned |
| Netcode: app-reliable send + retransmit tick | complete | `net-reliable.md`; 33x33 seq, class-1 framing, 25-retry drop/purge, 37/0; ack/receive deferred |
| Netcode: entity delta codec | complete | `net-entity-delta.md`; mask/wire order, angle16/I8/Frac8/F16, selective baseline, 0x8000 rejected, 47/0; reader yaw-discard/owner-index deferred |
| Camera pcode position follow (standalone) | complete | `camera-pcode.md`/`camera-position.md`; XY=target XY (no behind offset), heights/floor/slew/springs, velocity-only + snap writes; 46/0; view-angle bridge unresolved (not wired) |
| Camera actor record | complete | `camera-actor-record.md`; real camera entity + dedicated present|camera CLACTORS record, player record untouched, trace shows slot/flags; angle source synthesized |
| Camera view-angle transport | partial | `camera-transport.md`; camera angles mirrored into the console-player CLACTORS record (+0x10/+0x0c) and read back COPY_ONLY (loopback collapse); angle source synthesized; camera-actor index route unported; default -65 |
| Physics PD-P1 ellipsoid support | complete | `pd-p1-cylinder.md`, `physics-broadphase.md`; support = sqrt((nx r)^2+(ny r)^2+(nz h/2)^2); broadphase is the pinned swept AABB (port omits retail slop; floor vs nearest rounding, completeness proved); physics 69/69 |
| HUD weaplist toggle | complete (pinned command) | `weaplist-toggle.md`; sb_toggle1 console toggle, visibility flag, draw at (0,38); drawer installed after script bind |
| HUD chat scroll keys | complete (binding pinned) | `input-chat-keys.md`; Input_ChatScrollCode maps the six keys; responder owner gate remains unported |
| HUD chat scroll/team | complete (pinned) | `hud-seams.md`; chat scroll transitions pinned (return 0, binding/owner seam), WELCOME/PLAYERINFO team 3rd RL wired to HUD |
| HUD panels/expiry/team score | complete | `hud-panels.md`; pinned panel origins + text draw wiring, centerprint expiry quirks, 4-team score delta; chat scroll/ALT caret/per-player team seams |
| HUD weapon list | complete (pinned) | `hud-weapon-list.md`; six rows, scroll-pin rows 1..4, 60x17 0xe9 highlight; weaplist visibility caller seam |
| HUD icon glyphs | complete (pinned draw) | `hud-glyphs.md`; pinned origins (0/260/64), default SFD provider, drawer connected after SCRIPTS.RPC bind, shutdown disconnect |
| HUD icon frame resolver | complete (descriptor) | `hud-frames.md`; Translate* services via VM -> SEQ sfd/frame; glyph pixel/position seam remains |
| HUD icons/text (pinned state) | partial | `hud-icons-text.md`; weapon/item/armor selection, six-row window, stat shorts, center/chat/ALT draw; icon frames pcode/SEQ, scroll-pin and engine draw wiring are seams |
| HUD live NetStatState snapshot (ammo/armor runtime) | complete | `stat-live.md`; FUN_0047b850 mapping, chain walks, clamps, HUD refresh; stat_live 25/0; weaponIndex key fixed |
| Netcode: message dispatch (pinned parse/store set) | complete (pinned subset) | `net-dispatch.md`; 0x27/0x2d applied; 0x02/0x21/0x23/0x24/0x25/0x2a/0x2f/0x30/0x33/0x34/0x35 parse/store; leftover/unknown/short-read arms, transactional state; dispatch 36/0; other types UNIMPLEMENTED, effects not ported |
| HUD health/ammo/armor from live player state | complete | `hud-player-state.md`; +0xec health, +0xb4 armor mask (numeric placeholder = popcount), +0x144 current weapon validated against the +0x140 chain, +0x2c ammo, +0x58 key; stat[]/item icons deferred |
| CLACTORS ↔ entity spawn/destroy + audio flag provider | complete | `clactors-entity.md`; slot identity pinned (netcode §6.2/camera §3), present+model handle produced, pool observers, provider wired; cap6 producer pinned via CL_ReadEntityDelta (+0x11c -> +0x28) in `clactors-cap6-producer.md`; camera record pose still unpinned |
| Remaining menu sub-screens (Save/Load/Credits, netgame) | open | data/runtime-populated |

Known open items: camera service still not executed (prims registered; cameraCode has no writer; synthesized source retained); chat/ALT panel input owner (N/T/W mode transition unported), ALT caret/console-edit; particle RNG bodies/additive blend; DirectPlay unavailable (UDP driver wired via --netudp); presentation SDL flip/hardware auto-detect branch; weaplist origin Y is a disclosed derivation (38 from weapcur frame height).

---

## Slice 1 — foundations (complete 2026-11-30)

Three parallel deliverables, each drafted by a `qwen` agent, audited by `deepseek-v4.1-flash`
(`research/notes/verification/phase3-slice1-audit.md`), then fixed and re-verified by the coordinator.

| Deliverable | Path | State | Verified |
|---|---|---|---|
| Platform abstraction layer | `src/pal/` | ✅ complete | `libpal.a` builds `-Wall -Wextra` clean; self-test: FPU begin `0x0C7F` / end `0x037F`, FS write round-trip |
| Differential parity harness | `tools/parity/` | ✅ complete | selftest 7/7; asset suite 22 PASS / 4 WARN / 0 FAIL |
| Asset tooling (VPK) | `tools/assets/` | ✅ complete | 167 unit checks / 0 fail; TNP.VPK 1686/1686, MAPS.VPK 23/23; repack byte-identical |

### What the audit caught (and the fixes)

The audit graded all three **usable-with-fixes**, not rework. Real defects found and corrected:

- **PAL FPU bracket was a no-op** — `(saved & ~0x30300) | 0x20300` truncated to `0x037F`, the same
  64-bit/nearest it started in. Now `0x0C7F` (24-bit/chop) on begin, `0x037F` on end, observed via
  `fnstcw`. This matters for pixel-exact parity.
- **`PAL_FS_Write` unreachable** — only an `O_RDONLY` open existed. Added `PAL_FS_OpenMode(..., PAL_FS_WRITE)`.
- **`0x27F` mislabelled "64-bit"** in the trace schema — it is **53-bit**; `0x37F` is 64-bit. Now the trace
  records the raw word and decodes PC/RC from bits 8-11.
- **`.RPC` "unpinned tail" warning was false** — the harness parser stopped early. With the full layout it
  lands on EOF, delta 0, matching Phase 2's two independent parses. Short walk is now a hard FAIL.
- **`.SEQ` partition** — the validator now proves it by traversal: all 3,922 frames visited exactly once
  across 999 chains (0 orphans, 0 shared), 206 loops / 793 one-shots.
- **Repack fidelity** — verified with `cmp` against both real archives: byte-identical.

### Locked decisions

- **GPL v2 posture** in force; lineage sources consultable, `tnp.exe` bodies remain specification-only, assets
  never bundled.
- **Asset-less by construction**: every tool takes the asset path as an argument; `TC/` and `unpacked/` are
  gitignored.
- **The trace format omits roll/pitch/yaw** until the `Entity +0xa4/+0xac` axis dispute is settled — capturing
  them under a guess would bake a wrong axis into every golden trace.
- **Floats compare in float32 ULPs**, not epsilon, because the divergence is x87-80-bit-vs-SSE.
- **Velocity is captured only from engine state**, never from a `.DEM`, because it is not on the wire.

---

## Slice 3 — RES + MM subsystems (complete 2026-12-01)

| Deliverable | Path | Verified |
|---|---|---|
| Shared asset codec | `src/asset/` (`libasset.a`) | 104 checks; I/O-agnostic (no stdio) |
| Resource subsystem | `src/engine/resource/` | **5/5 TNP.VPK + 1/1 MAPS.VPK entries byte-identical to `vpktool`**, stored + RLE |
| Zone allocator | `src/engine/zone/` | 178 checks; ILP32 and LP64 layout asserts; PAL-only |
| Netcode types | `research/notes/types/netcode-types.h` | 5 open items resolved |

The `deepseek` review graded both subsystems **usable-with-fixes** and found real defects the 172-check
suite had missed, all now fixed and regression-tested: size-overflow corruptions in reserve/alloc/shrink
(`zone_size_fits` guard), an inline-purge hang where coalescing invalidated the cached wrap pointer (scan
now bounded by block count), a zero-length-compressed error-code mix-up, and a harness arg-parse bug.

**Wired (slice 4, 2026-12-02):** a config layer (`src/engine/config/`, `--vpk` / `--zone-mb`) drives the
table, so `RES_Init` now mounts the user VPK (2169 entries on TNP.VPK) and `MM_Init` creates the 16 MiB main
zone at boot; both release cleanly on shutdown. The ten unimplemented subsystems remain honest stubs. MAP
(`Map_`) is built and tested standalone but not yet in the table -- that is the next wiring step.

## Slice 4 — boot integration + MAP + trace (complete 2026-12-02)

| Deliverable | Verified |
|---|---|
| Config layer | `--vpk`, `--zone-mb`, `--map`; RES/MM/MAP wired into the §2.2 table |
| MAP subsystem | **23/23 `.VBM` loaded and validated** (all shipped maps); ILP32 layout asserts |
| Engine trace writer | byte-identical to the Python `TraceWriter`; `parity trace-info` reads C output |
| Reference-harness bugs | 2 fixed: EntityRecord u8/u32 `flags` collision (crashed on real flag words); scrambled `DECODERS` field names |

**Runnable now:** `./tnp_engine --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames N` mounts the pack
(23 entries), creates the 16 MiB zone, parses a real map, runs, and releases — `make boundary` OK.

**Lightmap direction resolved (2026-12-02):** port reads raw then RLE-compresses, matching `loader-validation.md` §1.4 and `types/vbm.md`; `map-geometry.md` §8.1's "RLE-decodes" was the inverted statement and is corrected. **MAP open items:** PD-17 (BSP root bbox == face-box union) is **false** -- int16 truncation on 8 maps,
±1 unit on 13, materially larger Z on 2. Reported, not asserted; documented as open.




1. ~~**Netcode types**~~ — **done** (`research/notes/types/netcode-types.h`, 14 structs, 118 fields). Baseline 176 B confirmed; yaw/roll transposition fixed. A few items remain OPEN in the audit (0x8000 conflation, writer-bit 30 vs 29, incomplete baseline map) — a dedicated pass before netcode reimplementation.
2. ~~**`Entity +0xa4/+0xac` axis**~~ — **done.** `{yaw=+0xa4, pitch=+0xa8, roll=+0xac}` settled by
   `PC_Prim_thrustPitch`'s forward vector; `netcode.md` corrected; the ENTITY trace record now carries
   `yaw/pitch/roll` (62 B payload).
3. **Engine core** — reimplement subsystems in §2.2 dependency order against the PAL, validated by replay.

---

## Slice 5 — MAP hardening + TEX + renderer core (complete 2026-12-02)

| Deliverable | Verified |
|---|---|
| MAP `Map_Validate` | falsifiable oracle; 7 injected faults rejected; 23/23 maps; -m32 layout |
| TEX subsystem | 1033/1033 `.TEX` (raw mips), palette 768, colormap 16384, transtbl 65536 |
| Renderer span core | 32 exact-byte checks; x87 `0x0C00` inside -> `0x0300` after; ASan clean |

**Multi-pack mount — RESOLVED.** `Resource` holds up to 8 packs with first-mount-wins lookup; `--vpk` is
repeatable. The engine now mounts `TNP.VPK` + `MAPS.VPK` together: colour tables from pack 1, map from pack 2,
in one run (2192 index entries, exit 0).

**Renderer hooks left:** translucency (transtbl), lightmap/colormap blend, per-16-pixel w/U/V re-derivation
(1/z), view setup / visible-set / entities / sprites / translucent passes.

## Renderer camera model — CORRECTED (2026-12-02)

**Take No Prisoners is THIRD-PERSON.** A live Wine capture of COMPANY gameplay (26
framing-identical grabs over 40 s, sim live: armour 80->20, ammo 22->21, and the
player model rendered in-frame at lower centre) shows the persistent, player-controlled
**follow camera above and behind the character** -- NOT an eye-level first-person view.
The earlier "overhead intro" was this gameplay camera, not an intro shot. Corroborated by
camera-control bindings (`+raisecamera`/`+lowercamera`/`+midcamera`, `aimcenter`, `looktoggle`),
`CameraSpotBoxMaxZ` volumes in `COMPANY.VBM`, and the skill-select showing the same camera live.

**Consequence:** the port's eye-level renderer (`Scene_RenderMapToIndex8`, `--camera ... yaw
pitch`) is the **wrong camera model**. The structural differential can never match until the
port implements the third-person follow rig. Validated and still valid: the map/geometry/BSP/
projection pipeline (calibration probes show the same room, desk, keyboard correctly placed).

**Next slice:** implement the third-person follow camera (position above/behind the player,
`CameraSpotBoxMaxZ` Z-clamp rig, raise/lower/mid controls) and render the player model (sprite),
then re-run `tools/renderdiff` against the captured gameplay frame. Remaining gaps unchanged:
lighting (MungeTexture bake), sprites, HUD, FOV, 4:3->16:10 scaling.

## Renderer status (2026-12-03)

**Sprite path PROVEN, but the composed frame does not structurally match the original yet.**

- **Sprites resolve 9/9.** A probe of all nine COMPANY prop types resolves cleanly
  (`b_gurney_pillow`->Sprite2c, `c_officechair`->Sprite1t, `c_potted_plant1`->Sprite1u,
  `p_toilet`->Sprite1r, ...). So the earlier "only 3 sprites" is NOT a resolution failure.
- **The camera pose was the cause.** Sprite coverage scales with the follow pose:
  `--follow 192 192` sees 3 props, `384 640` sees 12, `300 900` sees 21. The earlier
  calibration (boom 192 / height 192) is far too tight. At `300 900` the frame is a
  recognizable overhead office (desk/console centred, wood floor grid, walls, props),
  178 distinct colours vs the reference's 201 -- visually close.
- **But renderdiff says the views do NOT align.** At `300 900`: composite 0.101,
  margin 0.183 over the null -- yet `S_grad` -0.09 and `S_density` -0.23 are NEGATIVE
  (edges do not land together); the composite is carried by `S_lum` 0.62 and the
  spurious `S_orient` 0.997. Visual resemblance is not structural alignment here.

**Camera calibration done, and it is NOT camera-pose-only (2026-12-03).** A search over
player position/yaw/boom/height/fov, scored on `S_grad`/`S_density`, found `S_grad`
positive (+0.08) ONLY at poses that destroy the framing (near-empty, oblique, or the room
rotated to yaw -105 to correlate wallpaper stripes). The upright recognizable office stays
negative. Those positives are metric artifacts, not alignment.

**Root cause isolated: the projection FOV is hardcoded.** `Proj_Face` projects with a fixed
focal term `centreX + xScale*aspect*(rx/w)`; `--fov` only builds frustum-CULLING planes and
never reaches the projection -- best-pose renders are byte-identical at fov 40 vs 110. So FOV
cannot be calibrated without changing `project.c`.

**Projection fixed (2026-12-03), camera pose still unpinned.** The projection was genuinely
wrong (4 defects) and is now corrected from the engine: `fx=stride/vp_fov`,
`fy=fx*aspect`, centre `-0.5`, true 1/w, `vp_fov=1.5` (vFOV 58.72). Re-calibration under the
correct projection could NOT find a pose that matches: `S_grad` goes positive only on
degenerate framings (near-empty floor scores +0.08 because it has few mismatched edges); the
best sane pose is +0.026 and too close. So `S_grad`/`S_density` is too spoofable to pin the
camera, and the follow pose remains UNPINNED.

**Definitive next step for the camera: decompile `Camera`/`CameraUpdatePosition` pcode**
(native only has the directly-above debug rig; the shipping follow pose is pcode). No further
pose search will settle it.

~~Old next — a `project.c` projection-convention audit against the decomp
(`FUN_0043e720` view matrix + the projection constants), and/or decompile the
`Camera`/`CameraUpdatePosition` pcode for the exact shipping pose+FOV. Then re-calibrate.
Remaining content: player model + HUD.

## Camera/projection VALIDATED; residual is CONTENT (2026-12-03)

Definitive paired capture (frame + camera read at the same instant, private Xvfb):
eye (960,-824,432.485), forward (-3.7e-8,-0.41796,-0.90847) -> yaw -90.000, pitch -65.294.
Rendering the port from that EXACT camera lifts `S_grad` from the old ~-0.04 to **-0.007**
(≈0) and beats every perturbed pose -- so the **camera pose, projection and FOV are all
correct** and the earlier inconclusive diffs were camera-state mismatch.

`S_density` stays negative and `S_grad` doesn't go positive, so the residual is **content**,
not camera/projection:
- only 3 of 30 props drawn (sprites under-represented), no player model, no HUD;
- lighting bake differs from the original's.

**Aspect ruled out:** a 4:3 (320x240) dump scored WORSE (S_grad -0.037 vs -0.007); the 320x200
dump is not the problem. Do not reopen projection/FOV/aspect.

**Next (content):** why only 3/30 sprites in frustum at the pinned camera (frustum test vs
sprite scale -- 1 world unit per .SFD pixel is likely too small), then the player model and HUD.
The renderer geometry/camera pipeline is now trustworthy for doing that against the oracle.

## Renderer — what is left (2026-12-03)

Camera, projection, FOV, geometry, lighting and the sprite pipeline are all validated:
- exact-camera paired diff: `S_grad` ~= 0 (beats every perturbed pose);
- sprite coverage is CORRECT -- the 3 props the port draws are exactly the 3 in this frame
  (chair + 2 plants), chair apparent size within ~5%; the other 27 are in other rooms.

Remaining differences vs the original are CONTENT + presentation, not the render pipeline:
1. **Player + enemies -- SPRITES, not 3D models** (user-confirmed). They use the SAME
   `.SEQ`->`.SFD` animated-billboard path as the props; the port already has the rasteriser.
   The work is only to draw RUNTIME sprite actors (the player and spawned enemies) at their
   position with their current animation state -- they are not map `def_sprite` records, so
   their type/state must be obtained (type from the player/enemy class; frame from the
   animation state), e.g. read from the live entity or a known class animation name.
2. **HUD** -- not drawn.
3. **Aspect** -- port dumps 320x200 (16:10) vs the original 4:3; a 4:3 dump scored no better
   in an earlier test, so this is unresolved and lower priority.
4. **Lighting bake fidelity** -- the munge resamples at 16*su x 16*sv; exactness vs the
   original's per-mip bake is unverified.

The map loader, geometry, camera, projection, lighting and sprites are trustworthy; the next
substantial work is the player model and HUD.

## Renderer adversarial audits (2026-12-03)

Independent deepseek audits of the previously coordinator-only renderer work:

- **Projection+camera (AUDITED, held):** all 4 projection defects confirmed; runtime math sound.
  Fixed: per-vertex [-0.5,dim-0.5] clamp; eye-citation (eye=0x6b8090, forward=0x6b8270); view-basis
  producer (R_BeginWorldFrame 0x4856b0). verdict P.
- **Munge (AUDITED):** row law (255-light)>>2 -> colormap[row*256+texel] PASS. Fixed: the 0x16900 cap
  was on the wrong dims/unenforced -- now the retail staging cap texW*(texW+texH) on the TEXTURE dims.
  `light = stored<<1` PASS-conditional: justified by the measured stored range 44..127 (7-bit) -> 88..255
  raw; not by the (circular) selftest. OPEN: texture mapping when outW!=texW tiles instead of using the
  face UV (approx; needs face texSys UV).
- **Sprite/SEQ (AUDITED):** FIXED memory bugs -- seq OOB frame-table read (bounds added), OOM leak on
  partial alloc, sprite int-cast UB (clamp in float first). Oracle is data-driven (no hardcoded table).
  OPEN: **no RLE decode for compressed .SFD sheets** (e.g. Sprite1r, the toilet) -- those render
  garbage; spritetype FULL(0)/VECTOR(3) are camera-facing stubs and FLOOR(2) is guessed.

## Log

- 2026-12-24 — **On a real Old 3DS.** The recorded game ran to its ending at the first try, with the desktop's script counters, but at
  37 ms a picture (12 of them the test's own) and with loads of up to 18 s; the emulator had promised 19 and 7. Made faster by what the console showed (`1c05d92`): faces on the
  second core beside the actors, tree and faces close together in memory, short lists for floors, more room for sprite pictures,
  reads that begin on the card's blocks, and the system's core given back while a level is read. Now 21.7 ms and 8.9 s. Reviews:
  `console-two-cores.md`, `console-speed.md`, `console-fixes.md`; one of them found that a door could count as standing still.
  Open: 3.4 for replay parity over whole levels, playing by hand on the console, the later levels on the harder skills.
- 2026-12-25 — **3DS: 3D, sound, textures and the lower screen.** Stereoscopic 3D, effects and CD music in the sound chip's own formats, texture packs
  (19 of 807 textures remade; the style waits for the owner), and nothing over the game any more: gauges, live map, weapons, items, PDD and menu are on
  the lower screen (`108f02b`, `2604397`; reviews `lower-screen.md`, `lower-screen-fixes.md`). Whole recorded game in 3D on an Old 3DS: 98.2 % of the pictures on time.
- 2026-12-23 (night) — **A second renderer with the original's coloured light, and every level but KAW played.** The original's 3D
  mode was run and measured (`7ea068f`, `45ee1ca`), and the 3D-card renderer made from that for OpenGL and the 3DS (`5df780a`; menu
  `30ff42a`; reviews resolved up to `8650fa3`). Even pictures on the 3DS, 30 a second and 20 when late (`bfa8523`); cheaper pushes
  (`f565ffc`); walls marked for the choice of mips (`879c8dd`); IR goggles and remote monitors (`30daf57`); turning brushes and
  rounded hulls (`6bac4a1`); MISSION's catapult and the scripts' square root (`bb848aa`). Four recordings made anew on
  `bb848aa`, RIVER and MALL among them. Test runs for a console prepared (`HARDWARE-TEST.md`). Documents brought to `8650fa3`.
  Open: 3.4 for replay parity over whole levels, 4.4 for want of a console, the later levels on the harder skills.
- 2026-12-23 (evening) — **The game is played to its ending.** 68,078 frames of recorded keys on Recruit, 17
  levels, no script fault (`2617ddc`, `ad3479f`). On the way: helper scripts of every level run
  (`a86ef72`), inventory goes with its actor (`7750406`), moving lights, particles and actor effects
  (`69b89b8`, `e453471`), liquids in menu games (`d057fe7`), retail's order of visiting, brushes before
  actors, the actor grid as a state (`7c28a84`, `e6dc59b`, `0f693b0`), jump on zero for every type
  (`b422cc3`), and the second processor of the 3DS (`af0fdd1`). Documents measured again on `ad3479f`.
  Criterion 3.4 stays open for replay parity over whole levels, 4.4 for want of a console.
- 2026-12-23 (later) — **The gaps of the conformance report closed.** Camera default, see-through faces and
  liquids (`96ce32a`), menu options, bindings and `userdef.cfg` (`2268ac8`), a pack codec without the Raven
  source (`9b583c3`), cutscenes and CD music (`f89a043`), demo loop (`1513d55`), near clip (`1a48511`), and a
  bot that plays from COMPANY to GENERATE (`9fcedc9`). `CONFORMANCE.md` rewritten and measured again on
  `9fcedc9`; frame times of all 23 maps in `PORT-3DS.md`. Exit criterion 3.4 stays open.
- 2026-12-23 — **Conformance report and loose ends of 3.2 to 3.4.** `docs/CONFORMANCE.md` written, every
  cheap test run again. Found on the way: the default camera view is wrong (retail starts with
  `looktoggle` on), translucent faces are never drawn, nine menu options do nothing, and the RLE codec
  was labelled GPL although its source states no licence. The two original defects of 3.2.5 are
  switchable: `snd_wav16` (16-bit sounds) and `--no-map-check` (unused map header fields).
  `tools/provenance_check.py` added; 252 files got their provenance line. Four notes corrected where
  `formats/authoring-tools.md` had shown them wrong, and the dispatch stub in `pcode-messages.md` closed
  from the bytes of the program.
- 2026-12-01 — **Slice 2 complete: engine skeleton + netcode types.** Skeleton proves the PAL boundary (`make boundary` checks engine objects, `nm -u` shows only Engine_*/PAL_*, `__stack_chk_fail`) and runs `--frames N` headless; subsystem order is literal §2.2 with three documented deviations. Netcode types: 14 structs, 118 fields (98 proven / 3 reader-only / 17 open). Two reviews caught: a cross-lane yaw/roll race in the types file (fixed), a false Makefile boundary recipe (fixed), and a set of netcode items left OPEN rather than guessed.
- 2026-12-01 — **Entity axis settled.** `{+0xa4=yaw, +0xa8=pitch, +0xac=roll}` from `PC_Prim_thrustPitch`'s forward vector `(cos a4·cos a8, sin a4·cos a8, sin a8)`; writer mask↔offset pairing corroborates. `netcode.md` had yaw/roll transposed (names only; masks unchanged) and is corrected; the parity ENTITY record now carries orientation (selftest 7/7).
- 2026-11-30 — Slice 1 complete. PAL, parity harness, asset tooling drafted → audited (deepseek) → fixed →
  re-verified. All three green; committed on `reconstruction` (`b79fa7b`..`cfa6184`).
- 2026-11-30 — Banking: Phase 2 findings consolidated in `PHASE2-FINDINGS.md` and mirrored to the Obsidian
  vault (`10-projects/take-no-prisoners/`).
