# LIFT-MAP — retail anchor → port implementation

Status: active · last brought up to date 2026-12-23. What is right, wrong or missing per subsystem:
`CONFORMANCE.md`.
Purpose: keep the semantic port code and the stripped-binary evidence connected without
renaming retail functions on hope. This is a **provenance map**, not a Ghidra name apply.

## Policy

1. **Port names are semantic.** `NetStat_WriteDelta`, `Camera_Follow`, `Clactors_EntitySpawned`,
   etc. describe behavior; they do not pretend to be retail symbol names.
2. **Retail anchors stay exact.** `FUN_<VA>` is an address anchor, not a name. Where a name is
   recovered (`CL_StatInfo`, `SV_WriteEntityDelta`, `PH_FaceTraceSetup`,
   `CL_UpdateConsolePlayerCamera`), cite the name **and** the address.
3. **Rename only with evidence.** A ledger rename needs a registration site, caller anchor, or
   unique xref; the name ledger must stay a bijection; apply serially after a snapshot and run the
   three-rule validator. A comment cannot justify a name.
4. **Never edit the decomp snapshot** (`tnp_snapshot_v2/decomp/tnp_decompiled.c`). Its lines and
   addresses are the audit coordinates.
5. **Comments in code:** one 2–4 line provenance header per lifted unit with the anchor, the
   behavior, and a pointer to this map. Keep the long explanation here; do not duplicate it in
   several files where it can drift.
6. **Update this file** when a function is lifted, a name is pinned, or a residual changes. A new
   `FUN_*` reference in `src/engine` without a row is a map gap.

Status legend: **lifted** = behavior ported and tested; **partial** = some paths ported;
**referenced** = used only as an anchor/comment, not lifted; **blocked** = evidence missing.

## Lifted / named anchors

| Anchor | Name / role | Behavior lifted | Port location | Evidence / audit |
|---|---|---|---|---|
| `FUN_0047b850` | stat delta writer | Actor/inventory → STATINFO masks, fields, one-count-per-message, mask-0 gate | `net/stat_write.c` `NetStat_WriteDelta` | `net-stat-write.md` PASS |
| `FUN_0041b220` | `CL_StatInfo` | STATINFO reader order, clamps, list rebuild | `net/stat.c` `NetStat_Read` | `net-dispatch.md` PASS |
| `FUN_0043e500` | inventory key → index | msb/bit-index mapping for item/weapon arrays | `net/stat_live.c` snapshot | `stat-live.md` PASS |
| `FUN_0047abb0` | `SV_WriteEntityDelta` | entity mask/wire order, angle16/I8/Frac8/F16 | `net/entity_delta.c` | `net-entity-delta.md` PASS |
| `FUN_0041b8d0` | `CL_ReadEntityDelta` | flag bytes → record +0x28; camera entity pitch/yaw → CLACTORS +0x10/+0x0c | `net/entity_delta.c`; `clactors_entity.c` | `net-entity-delta.md`; `camera-escalation.md` |
| `FUN_00476a50` | `SND_StopInstanceByChannel` | stop by emitter/sound; -1 stops all channels | `audio/engine_audio.c` | `audio-net-effects.md` |
| DirectPlay replacement | UDP peer transport (port) | `--netudp` engine selection + loopback fallback; no-peer stat snapshot fallback | `engine_main.c`, `engine_subsystems.c` | `engine-udp.md` PASS |
| (transport) | UDP peer transport (port) | PAL UDP seam + 18-slot driver, class frames verbatim, no retransmit; port decision | `net/udp_transport.c`, `pal/desktop/pal_udp.c` | `udp-transport.md` PASS |
| `FUN_004493d0` (receive gap) | receive-side reliable policy | port dedupe/in-order + class-2 ack; retail receive walk unpinned | `net/net_recv.c`, `net_peer.c` | `net-recv-ack.md` PASS WITH FINDINGS |
| `FUN_004493d0` | network tick | retransmit, 33×33 seq, 25-retry drop/purge | `net/reliable.c` `Net_Tick` | `net-reliable.md` PASS |
| `FUN_00419f80` | `CL_HandleMsgs` | type dispatch + leftover arm | `net/dispatch.c` | `net-dispatch.md`, `net-dispatch-handlers.md` |
| `FUN_00487860` | particle classifier | type-classified trailing block (3×RS / 3×RF / none) | `net/dispatch.c` | `net-live.md` PASS |
| `FUN_004766e0` | sound-start router | default audio consumer: SND_Play mapping via EngineAudio_PlaySoundAt (wire pos for spawn) | `audio/net_effects_audio.c`, `audio/engine_audio.c` | `audio-net-effects.md` PASS |
| `FUN_00421150` | HUD text/centerprint | channel routing + center/chat rings (5x23 / 50x30); ALT ring is a seam | `hud/hud_effects.c` | `hud-effects.md` PASS |
| `FUN_00416fa0` | changelevel/map load | retail TRANSITION/NEWLEVEL path; port stores map/args (no runtime entry) | `hud/hud_effects.c` | `hud-effects.md` |
| `FUN_0041b0f0` | `CL_Score` | per-player score table (team delta not modelled) | `hud/hud_effects.c` | `hud-effects-more.md` |
| `FUN_0041b6b0` | `CL_ActivePulse` | raw 0x48-byte block + LSB-first bit test; render reset unapplied | `hud/hud_effects.c` | `hud-effects-more.md` |
| `FUN_0047d9a0` | demo-time source | `stat8[0]` only when seeded in `prev` | `net/stat_write.c` | `net-stat-write.md` |
| `FUN_0041aef0` / `FUN_0041afb0` | `CL_StartSound` / `CL_StopSound` | parse/store + default audio provider (PLAY/STOP; -1 all, negative restart) | `net/dispatch.c`, `audio/net_effects_audio.c` | `audio-net-effects.md` PASS |
| `FUN_0045a330`…`FUN_0046b4d0` (ten) | camera-path prim set | copy/angle/dot/cross/findActor/spawn/visibility prims registered with pinned semantics; spawn/visibility host seams | `pcode/prims.c` | `camera-prims.md` PASS |
| `FUN_00415330` | `CAM_UpdatePosition` | runs the script service `CameraUpdatePosition` on the camera actor every frame (since `ac93461`); command bit 28 (`looktoggle`) is on from the start as in retail | `engine_camera.c` `EngineCamera_Frame` | `camera-wiring.md`, `camera-pcode-service.md` |
| `FUN_00414ff0` | `CL_UpdateConsolePlayerCamera` | COPY_ONLY view pitch/yaw; port spawns a camera entity and reads its dedicated present|camera CLACTORS record | `engine_frame.c` `phase_render` | `camera-actor-record.md` |
| `FUN_0046f1b0` | entity angle slew | constant-rate camera-actor angle slew; source still synthesized | `camera/camera.c` `Camera_AngleSlewAxis` | `camera-angle-v2.md`, `camera-transport.md` |
| `FUN_00480a10` | `VP_Frame` | actor tick → camera → view → render order | `engine_frame.c` frame loop | `camera-escalation.md` |
| `FUN_00402b80` | `Actor_TickEntities` | actor/physics tick ordering | `engine_frame.c`, `world` | `camera-escalation.md` |
| `FUN_00465080` | `PH_FaceTraceSetup` | ellipsoid support `sqrt((nx r)²+(ny r)²+(nz h/2)²)` | `physics/physics.c` `phys_support` | `pd-p1-cylinder.md` PASS |
| `FUN_0043e6e0` | support helper | `sqrt(sum of squares)` | `physics/physics.c` | `pd-p1-cylinder.md` |
| `FUN_00401460` | `Actor_Create` | entity slot allocation/spawn | `entity/entity.c` `Entity_Spawn` | player-spawn/physics audits |
| `FUN_00401370` | entity initializer | field/default initialization | `entity/entity.c` `Entity_Init*` | entity tests |
| `FUN_00402980` / `FUN_00402a60` | `Actor_GridLink` / `Actor_GridUnlink` | cell-grid insert/remove | `entity/entity.h` | entity/motion audits |
| `FUN_00497620` | `SV_SpawnWorldActors` | map entity spawn pass | `world/world_entity.c`, `entity/entity.c` | integration audit |
| `FUN_0048bd30` | `HUD_ComposeFrame` | 2-D HUD/status composition | `hud/hud.c` | HUD audits |
| `FUN_0048f250` | `R_TransformPoly` | projection transform | `render/project/project.c` | renderer recovery |
| `FUN_0048e520` | clipped rasterizer | partial: polygon clipping | `render/project/project.c` | renderer notes |
| `FUN_0048d670` / `FUN_0048d6c0` | span depth tests | z-test semantics | `render/span.c` | renderer notes |
| `FUN_00486670` | view sub-rect centering | centered sub-rect from stride/height + screen scale/nudge; presentation gate not PAL-wired | `render/video_sink.c` | `render-video-sinks.md` PASS WITH FINDINGS |
| `FUN_004211f0` | centerprint expiry/display | per-slot time decrement/compaction; pinned panel origin | `hud/hud_effects.c`, `hud_text.c` | `hud-panels.md` |
| `FUN_0041b0f0` | `CL_Score` | per-player + 4-team delta table | `hud/hud_effects.c` | `hud-panels.md` |
| `FUN_00486670` / `FUN_004a4200` / `FUN_004a4310` | screen scale/auto-detect | eased sub-rect, 1:1 letterbox present, software auto-detect=1 | `engine_frame.c`, `pal/pal_video.c` | `render-present.md` |
| `FUN_0041b6b0` | `CL_ActivePulse` | clear-bit record reset (LSB-first) | `render/activepulse.c` | `render-fx.md` |
| `FUN_00459280` (Translate*) | weapon/item/armor animation services | run service with AMsg key -> SEQ state -> sfd/frame descriptor; pixel provider seam | `hud/hud_frames.c` | `hud-frames.md` PASS |
| `FUN_0041d090` | six-row weapon list | recovered icon/text/hl tables, scroll-pin rows 1..4, 60x17 0xe9 highlight | `hud/hud_icons.c`, `hud_frames.c` | `hud-weapon-list.md` PASS |
| `FUN_0041d9b0` | `sb_toggle1` weaplist toggle | visibility flag + console command; Hud_Draw draws the list at (0,38) when visible | `hud/hud.c`, `engine_subsystems.c` | `weaplist-toggle.md` PASS |
| `FUN_0041f340` (scroll/team) | chat scroll + per-player team | pinned cursor transitions; WELCOME/PLAYERINFO 3rd RL team fed to HUD | `hud/hud_effects.c`, `engine_subsystems.c` | `hud-seams.md` PASS |
| `FUN_0041f340` (scroll keys) | chat scroll key table | PE key-name table 0x4f0760 -> Input_ChatScrollCode; responder owner still unported | `input/input.c` | `input-chat-keys.md` PASS |
| `FUN_0041f340` / `FUN_0041f400` | `CL_ReadFixedStringMsg` / `CL_ReadStringMsg` | chat 50x30 read cursor/window (stuck-31 quirk) and ALT 50x31 shift-ring/19-wrap; per-line color/seams disclosed | `hud/hud_effects.c`, `hud/hud_text.c` | `hud-text-window.md` PASS WITH FINDINGS |
| `FUN_0041ce50` / `FUN_0041d290` / `FUN_0041ff20` | statbar icon draw | pinned overlay origins (0/260/64), default SFD glyph provider, drawer seam wired to Hud_Draw/scripts/stat | `hud/hud_glyphs.c`, `hud_frames.c` | `hud-glyphs.md` PASS |
| `FUN_0041ce50` / `FUN_0041d090` / `FUN_0041d290` / `FUN_0041ff20` | statbar weapon/item/armor icon selection | list/current/ammo/count, six-row window (scroll-pin seam), sticky armor rotation | `hud/hud_icons.c` | `hud-icons-text.md` PASS WITH FINDINGS |
| `FUN_00443050` | menu value bar | type-2 bar draw semantics | `menu/menu.c` | `menu-values.md` PASS |
| `FUN_00403d30` / `FUN_00403d80` / `FUN_00403da0` / `FUN_004a4680` | presentation flip-vs-blit selector | DAT_0051b830: 1=flip/lock-present-unlock, 0=blit; default 1; read presentation-side | `pal/pal.h`, `pal/desktop/pal_video.c` | `pal-present-gate.md` PASS |
| `FUN_004a4310` / `FUN_004a4680` | blit-overlay consumer rule | force_on/force_off/auto -> presentation gate value (exposed, not PAL-wired) | `render/video_sink.c` | `render-video-sinks.md` |
| `FUN_0043e510` | x87 scale rounding | round-to-nearest port decision (exact mode not exposed) | `render/video_sink.c` | `render-video-sinks.md` |
| `FUN_00455a40` | `PC_Interpret` | VM opcode dispatch | `pcode/opcodes.c` | VM audits |
| `FUN_004546c0` | `PC_LoadObject` | RCC object load/info tables | `pcode/object.c` | script-provider audits |
| `FUN_00459d70` | script lookup | routine/name index resolution | `pcode/object.c`, `engine_subsystems.c` | script-spawn audit |
| `FUN_00459280` | `PC_CallScriptFunction` | name → routine call | `world/world_script.c`, `pcode` | script-spawn audit |
| `FUN_00451ea0` / `FUN_00451ef0` / `FUN_00451fc0` | playSound / forceSound / stopSound prims | prim names/arity/order; played through `EngineAudio_SoundProvider` | `pcode/prims.c` | prims audit |
| `FUN_004542c0` | particle prim | particle fields; the effect itself is `0x4878f0` below | `pcode/prims.c` | prims audit |
| `FUN_0047f7a0` | `WinMain` | init → frame → shutdown lifecycle | `engine_main.c` | engine tests |
| `FUN_004a47a0` | `VID_SwapBuffers` thunk | present/page flip | `engine_frame.c` | renderer notes |
| `FUN_00449830` | demo step | demo/VCR phase | `engine_frame.c` | engine_frame notes |

### Lifted since 2026-12-08

| Anchor | Name / role | Port location | Evidence / audit |
|---|---|---|---|
| `0x459ba0`, `0x459b30`, `0x459510`, `0x459280` | message queue, pump, service call | `world/world_msg.c` | `message-pump.md` |
| `0x5154f8` (data) | dispatch stub `I_CALLD <entity+0x60>; I_END` | `world/world_msg.c` | `analysis/pcode-messages.md` §4 |
| `0x497ae0`, `0x497ea0`, `0x497fb0`, `0x47de10` | actor filter, start spot, native service query | `world/world_level.c` | `level-players-camera.md`, `PARITY-REPORT.md` F1 |
| `0x461700`, `0x462920`, `0x467c20` | actor mover, per-actor motion, brush pushing | `world/world_collide.c`, `world_motion.c` | `actor-physics.md` |
| `0x494aec`-`0x494c74` | collision outline without inward corners | `map/map.c` `Map_ConvexOutline` | `actor-physics.md` |
| `0x464310`, `0x45fb00`, `0x46e9d0`, `0x46c290` | world queries of the scripts | `world/world_query.c` | `script-prims.md` |
| `0x473fb0`/`0x474090`, `0x4815e0`, `0x473db0`, `0x44d790` | WARPTO, `map`, `reload`, player spawn | `engine_level.c` | `level-players-camera.md` |
| `0x417930`, `0x417a80`, `0x421420`, `0x41dad0`, `0x4211f0`, `0x420c30` | `say`, `sayteam`, `talktoggle`, the line that is written, the PDD's Talk page | `engine_chat.c`, `hud/hud_pdd.c` | not audited yet |
| `0x47c510` (0x46), `0x47d0d0` | what is said, in pieces of 23 letters, to all or the team | `engine_net_host.c` `NetHost_Say` | not audited yet |
| `0x472c30`, `0x473670`, `0x47db10` | save, load, saved rules (content, not format) | `save/save.c` | `save-menu-pdd.md` |
| `0x414e90` | `CAM_Init`, camera actor | `engine_camera.c` | `level-players-camera.md` |
| `0x476d30`, `0x477120`, `0x477470` | recordings: format, playback (reading only) | `net/demo.c`, `engine_demo.c` | `demo-parity.md`, `formats/dem.md` |
| `0x420ef0`, `0x420480` | PDD pages, exit map | `hud/hud_pdd.c`, `engine_players.c` | `save-menu-pdd.md` |
| `0x41c1e0`, `0x41c940`, `0x44d030` | status bar overlays | `hud/hud_statbar.c` | retail capture, `CONFORMANCE.md` |
| `0x482350` | palette through gamma, brightness, contrast | `tex/tex.c` | `render-surface-mapping.md` F6 |
| `0x4a13f0`, `0x4a15dc`, `0x4a1750`, `0x4a188a`; mip choice in `0x48d890` | light blitters per mip, mip by depth | `render/munge/munge.c` | `render/munge/README.md` |
| `0x4a67a0` | `DS_LoadSound`, fixed 8-bit format | `audio/audio.c`, `Audio_SetWav16` | `audio-audit.md`, `audio/tests` |
| `0x43c7c0`, end of `IN_Init` | `looktoggle`, on at start | `input/input.c` | recordings, `CONFORMANCE.md` Camera |
| `0x493970`, `0x4934c0` | see-through faces, drawers with holes | `scene/scene.c`, `render/span.c` | `see-through-faces.md` |
| `0x4860c0`, `0x499780` | warped and scrolling liquids, picture sequences (`LIQUID.TXT`) | `tex/liquid.c` | `see-through-faces.md` F-13 |
| `0x460da7`-`0x460de0` | contact with a damaging liquid | `world/world_collide.c` | `see-through-faces.md` F-12 |
| `0x4856b0`, `0x48fc10` | near clip at 20 units | `render/project/project.c` | `1a48511` |
| `0x415570` to `0x415fb0`, `0x416200`, `0x416290` | queue of movies and commands, demo loop, endings | `engine_flic.c` | `cutscenes.md` |
| `0x404c40`, `0x414660` to `0x414e60`, `0x40a2f0` | movie player | `pal/common/avi_play.c`, `engine_flic.c` | `cutscenes.md`, ffmpeg comparison |
| `0x4a25d0`, `0x41b010` | CD pause and resume, choice of MIDI or CD | `engine_players.c`, `pal/desktop/pal_cd.c` | `cutscenes.md` F-01, F-07 |
| `0x43b4d0`, `0x43b7a0`, `0x4f0760`, `0x445150`, `0x444390` | bindings, key names, remapping | `input/bind.c` | `menu-options-bindings.md`, `menu-fixes-round2.md` |
| `0x43dba0`, `0x43da50` | item and weapon keys | `input/inventory.c` | `menu-options-bindings.md`, `menu-fixes-round2.md` |
| `0x416fa0` during playback | level change in a recording | `engine_demo.c` `next_level` | `demo-parity.md` F9 |
| `0x486b90`, `0x491851` | moving lights on faces and sprites | `scene/scene.c` | `lights-particles.md` |
| `0x486430`, `0x484480` | glowing lightmaps (`DIM_GLOW`) | `scene/scene.c` | `lights-particles.md` |
| `0x487450`, `0x48bb00`, `0x48bc20`, `0x48bd30`, `0x4878f0`, `0x48d230`, `0x48cfc0` | particles: pool, emitters, movement, effects, picture, colours (replaces an earlier partial port that took `0x48ca50`, the 3D card's drawer, for the software one) | `render/particle.c` | `lights-particles.md` |
| `0x4907a0`, table `0x4efc08`, `0x421a10` | effects of actors: smoke, flames, beams, trails (26 of 61 numbers) | `scene/actor_fx.c` | `actor-effects.md` |
| `0x476600` | an important sound replaces another | `audio/engine_audio.c` | `lights-particles.md` |
| `0x402b80` | order of a tick: brushes, then actors | `world/world_motion.c`, `world_effects.c` | `brush-order.md` |
| `0x402980`, `0x402a60`, `0x4022f0`, `0x401370` | grid of actors and brushes, linked at birth | `world/world_effects.c`, `entity/entity.c` | `grid-birth.md`, `brush-order.md` |
| `0x401460`, `0x402660` | reuse of a slot, destruction with inventory | `entity/entity.c`, `world/world_level.c` | `level-start.md` |
| `0x474b10`, `0x473b00` | copied actors are linked again | `world/world_effects.c` `WorldEffects_Relink` | `state-jump.md` |
| `PC_Interpret` cases `0x76`, `0x77` | jump on zero, on the bare value | `pcode/vm.c` | `state-jump.md` |

## Frontier — referenced but not lifted

Not ported at all: `0x463100`, whose caller is not known. The 3D card's renderer is not lifted function by function:
`src/engine/gpu` draws by the rules found in `research/notes/analysis/d3d-mode.md` (`GPU-RENDERER.md`).

These are anchors used in port comments but whose behavior is not (fully) ported. They are the
next naming/lifting candidates; keep the row even if the name is still a `FUN_*`.

| Anchor | Known role | Port location | Status |
|---|---|---|---|
| `FUN_00401000` | map grid builder (rows×cols) | `map/map.h` | referenced |
| `FUN_00401170` | `a_momentummax` registration | `engine_frame.c`, `camera.h` | referenced (value pinned) |
| `FUN_00401310` | entity pool indexing | `entity/entity.h` | referenced |
| `FUN_00401560` | `moveActor` origin write | `pcode/prims.c` | referenced |
| `FUN_00402f10` / `FUN_00402fe0` | link / offset prims | `pcode/prims.h` | referenced |
| `FUN_0043e510` | float to int, rounds to nearest (an earlier row called it truncation) | `pcode/values.c` `Pcode_FloatToInt` | lifted (`a309f4d`) |
| `FUN_0043e720` / `FUN_00484640` | view/frustum matrix | `render/view` | partial |
| `FUN_0043fc70` | angle add with single wrap | `pcode/prims.c` | referenced |
| `FUN_0044db30` / `FUN_0044db70` | player lookup prims | `pcode/prims.h` | referenced |
| `FUN_00455900` / `FUN_00455940` | push-float / player-flag prims | `pcode/prims.c` | referenced |
| `FUN_0046d100` | reciprocal-sqrt LUT | `pcode/prims.c` | referenced |
| `FUN_0046ff70` | zone magic `0x1d4a11` | `zone/zone.h` | referenced |
| `FUN_00470370` / `FUN_00470c00` / `FUN_00475850` | init chain | `engine_subsystems.c` | referenced |
| `FUN_00475c70` | scene animation driver | `scene/scene.c` | referenced |
| `FUN_00475f30` | SEQ lookup | `seq/seq.h` | referenced |
| `FUN_00478fd0` / `FUN_004791d0` | sound net routers | `pcode/prims.h` | referenced |
| `FUN_0047e360` | view effect | `render/view` | referenced |
| `FUN_0047f190` / `FUN_0047f210` | `Sys_Error` / `Sys_Log` | `zone/zone.c` | referenced |
| `FUN_0048d890` | `R_DrawFace` front half | `render/project` | partial |
| `FUN_0048f460` | view transform | `render/view` | partial |
| `FUN_0048fe80` | bbox rejection | `render/project` | referenced |
| `FUN_0048ff60` / `FUN_00499120` | span path | `render/project` | referenced |
| `FUN_00498080`…`FUN_004981a0` | spawn-key handlers | `entity/entity.c` | partial |
| `FUN_004980c0` | script index lookup | `engine_subsystems.c` | referenced |
| `FUN_00499780` | `R_PolysetDrawSpans` | `render/project` | referenced |
| `FUN_004acd30` | parse int | `entity/entity.c` | referenced |
| `FUN_004ad270` | parse/truncate float | `entity/entity.c` | referenced |
| `FUN_004aeb1a` | fmod | `pcode/values.c` | referenced |
| `FUN_004aed40` | RNG | `pcode/prims.h` | referenced |
| `FUN_004aed70` | asin | `pcode/prims.c` | referenced |
| `FUN_004af930` / `FUN_004b7ca0` | sscanf helpers | `pcode/prims.c` | referenced |

## How to keep it current

Inventory anchors currently referenced in the port:

```sh
rg -o 'FUN_[0-9a-fA-F]{6,8}' src/engine --glob '*.c' --glob '*.h' | sort -u
```

For each new anchor:
1. Add a row (or extend the existing row) with the anchor, known role, port location, status.
2. If a name is proposed, record the evidence **in the row** and in the relevant analysis note.
3. If behavior is lifted, add the audit path and the test lane.
4. Do not rename the decomp; the map is the crosswalk.

## Naming candidates (next gated apply)

High-value anchors for a future ledger apply, in rough order: `FUN_0047abb0`,
`FUN_0047b850`, `FUN_0041b8d0`, `FUN_004493d0`, `FUN_00465080`, `FUN_00455a40`,
`FUN_004546c0`, `FUN_0048f250`, `FUN_0048bd30`. Each needs caller/anchor evidence and the
`DEDUP.md` three-rule validation before it enters the live Ghidra workspace.
