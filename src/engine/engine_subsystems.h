/*
 * engine_subsystems.h — subsystem bring-up/teardown surface (Phase 3 slice 2).
 *
 * One Init/Shutdown pair per PROJECT-SPEC §2.2 subsystem, driven in §2.2
 * order by Engine_InitSubsystems / Engine_ShutdownSubsystems. #1 RES and #2 MM
 * have behaviour since slice 4 (they mount the configured pack and create the
 * main zone); the other ten are still honest stubs — no behaviour, no assets.
 * The deliverable remains the ORDER and the mapping, both recorded in
 * engine_subsystems.c and src/engine/README.md.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_ENGINE_SUBSYSTEMS_H
#define TNP_ENGINE_SUBSYSTEMS_H

#include "engine.h"
#include "pal.h"

/* Opaque handles owned by the entity/scripting subsystems. Forward-declared so
 * this header stays free of the entity/pcode/world headers; callers that want to
 * drive them include the real header (world/world.h for World_Tick). */
struct World;
struct EntityPool;
struct NetStatState;
struct Ren_ParticlePool;

/* 1. Resource / VPK layer — DISK_Load 0x433660, VPK_LookupFile FUN_00470370,
 *    RES_Init (boot position inside VP_Init 0x4812e0, cited as FUN_00470c00 in
 *    research/notes/verification/console-audit.md).
 *    Wired: Resource_Init(first) + Resource_Mount(each remaining)
 *    over Config_Get()->vpk_paths[]. No --vpk leaves
 *    the subsystem disabled and still returns ENGINE_OK; a --vpk that was
 *    explicitly asked for and will not mount returns ENGINE_ERROR. */
int  RES_Init(void);
void RES_Shutdown(void);

/* 2. Zone allocator — MM_CreateMainZone 0x43fdc0, MM_MallocFromZone 0x440140
 *    (research/notes/analysis/foundation.md).
 *    Wired in slice 4: Zone_Create("main", Config_Get()->zone_bytes), released
 *    by Zone_Destroy in MM_Shutdown. */
int  MM_Init(void);
void MM_Shutdown(void);

/* 3. Map loading and geometry — ParseVBMFile 0x493f00, BuildFaceCellGrid
 *    0x496cd0, InitializePolyobjData 0x498200
 *    (research/notes/analysis/map-geometry.md). */
int  MAP_Init(void);
void MAP_Shutdown(void);

/* 4. Software renderer — R_RenderFrame 0x486670, VP_RenderActor 0x4907a0,
 *    SetupRenderSprite 0x4909f0 (research/notes/analysis/renderer.md). */
int  R_Init(void);
void R_Shutdown(void);

/* 5. Textures and colour — VP_InitSurfaceCache 0x4a0570, MungeTexture
 *    0x4a05e0, colormap/TBL binding (research/notes/analysis/textures.md). */
int  TEX_Init(void);
void TEX_Shutdown(void);

/* 6. Animation — SEQ_ModelFromHandle FUN_00475850, .SEQ -> .SFD link
 *    (research/notes/analysis/animation.md). */
int  SEQ_Init(void);
void SEQ_Shutdown(void);

/* 7. Actor / entity model — 512 x 444-byte entities, RCC "establish entity"
 *    (research/notes/analysis/actor-entity.md). */
int  ENT_Init(void);
void ENT_Shutdown(void);

/* 8. Scripting VM — PC_Interpret FUN_00455a40, PC_LoadObject FUN_004546c0,
 *    138-opcode pcode table (research/notes/analysis/scripting.md). */
int  PC_Init(void);
void PC_Shutdown(void);

/* 9. Netcode — MSG_RA/MSG_WA cluster 0x42b6e0-0x42c100, 18-slot transport
 *    vtable, Huffman framing (research/notes/analysis/netcode.md). */
int  NET_Init(void);
void NET_Shutdown(void);

/* 10. Audio — DS_Init 0x4a5700, MID_Init 0x4a7b30, CD_Init 0x4a19a0
 *    (research/notes/analysis/audio-subsystem.md).
 *    Wired: AUD_Init brings up the mixer (audio/audio.c) and the entity-routed
 *    sound provider (audio/engine_audio.c) and installs it as the pcode sound
 *    seam; EngineAudio_Update reaps voices per frame. No device is not a boot
 *    failure (headless-safe). */
int  AUD_Init(void);
void AUD_Shutdown(void);

/* 11. Console, config, parsers — CON_* / KV_ / SC_ / PC_ text layer
 *    (research/notes/analysis/console-config.md). */
int  CON_Init(void);
void CON_Shutdown(void);

/* 12. Menu / UI — MNU_Init 0x440ba0, 17 static menu_t records, overlays
 *    (research/notes/analysis/menu-ui.md). */
int  MNU_Init(void);
void MNU_Shutdown(void);

/* Drive the twelve pairs in §2.2 order (init) and reverse order (shutdown).
 * On a failed Init, the already-initialised subsystems are shut down in
 * reverse before returning ENGINE_ERROR. */
engine_result Engine_InitSubsystems(void);
void          Engine_ShutdownSubsystems(void);
void          Engine_UpdateSubsystems(void);

/* ------------------------------------------------------------------ */
/* Entity tick driver (ENT #7 + PC #8)                                 */
/*                                                                     */
/* The engine owns ONE World (a PcodeVm + one script slot per entity   */
/* slot) and ONE EntityPool, created by ENT_Init and bound to          */
/* SCRIPTS.RPC by PC_Init. engine_frame.c drives World_Tick from the   */
/* entity-update phase (the SV_Update position where Actor_TickEntities */
/* sits in VP_Frame, decomp:116276). See research/notes/analysis/      */
/* pcode-messages.md for what the per-frame entry is and what is open.  */
/* ------------------------------------------------------------------ */

/* The engine's World, or NULL before ENT_Init / after ENT_Shutdown. Borrowed;
 * do not free. Include world/world.h to call World_Tick on it. */
struct World *Engine_World(void);
unsigned Engine_MapSerial(void);                          /* another one for each map that is loaded */
const struct PcodeObject *Engine_Scripts(void);           /* SCRIPTS.RPC, or NULL */

/* The engine's EntityPool, or NULL when the world is not up. Borrowed. */
struct EntityPool *Engine_EntityPool(void);

/* The retro render-object array (CLACTORS) and its per-frame mirror refresh.
 * The array is static storage owned by the subsystem set; do not free it. */
struct ClactorsArray;
struct ClactorsArray *Engine_Clactors(void);
void Engine_SyncClactors(void);

/* The map loaded by MAP_Init (--map), or NULL when none is loaded. Borrowed;
 * valid until MAP_Shutdown. Used by the live render phase. */
struct Map *Engine_Map(void);

/* Spawn the loaded map's world-actor entities into the engine pool and, when
 * SCRIPTS.RPC is bound, bind each one's pinned spawn-time `actortype` service
 * (the PC_CallScriptFunction rule). No-op unless the world and map are up; a
 * missing SCRIPTS.RPC only makes the binding opportunistic (and the player is
 * still spawned). Returns the number of entities CREATED. */
int Engine_SpawnWorldEntities(void);

/* Publish time/command naturals and run PlayerThink on the player's actor; call
 * once per simulated frame, before World_Tick (retail SV_RunServerThink). */
void Engine_RunPlayerThink(float dt);

/* After World_Tick: hand the natural variables that scripts wrote back to the console. */
void Engine_ShareNaturals(void);
void Engine_ReadyNaturals(void);          /* also the first time, without a level having been spawned */

/* Upload the palette through GAMMA/BRIGHTNESS/CONTRAST; without `force` only when one
 * of them changed. */
void Engine_ApplyPalette(int force);
int  Engine_ScreenPalette(uint8_t rgb[768]);      /* what that sets; 0 = there is none yet */
/* 1 = the picture is a remote monitor's: grey, or green on the chip, and without the status bar. */
int  Engine_BlackAndWhite(void);
/* Once a frame, after the scripts: the local player's power bits (setPower). */
void Engine_FollowPowers(uint32_t powers);
/* Before a picture: start, stop and set the GPU renderer as the variables gpu_* say. */
void Engine_FollowRenderer(void);
float Engine_MenuValue(const char *name, float fallback);     /* what counts for a variable of the menu now */

/* No sound effects while a movie plays; off = back to SND_VOLUME. */
void Engine_MuteEffects(int on);

/* Draw the PDD, when it is open, into any index-8 buffer; panelRows is the height it is
 * stretched to (hud/hud_pdd.h), time what its markers blink by. Returns pixels written. */
int  Engine_DrawPdd(uint8_t *fb, int w, int h, int panelRows, float time);

/* Where the way out leads and which keys there are, while the player is asked at an exit. 1 = something is drawn. */
int  Engine_DrawExitHelp(uint8_t *fb, int w, int h);

/* Keyboard events go through here: function keys, Escape and the PDD keys act, the rest
 * is Input_HandleKey. */
void Engine_HandleKey(pal_key key, int down);

/* Level change primitives (used by engine_level.c). See the definitions. */
const char *Engine_LevelName(void);              /* bare name, e.g. "COMPANY" */
void        Engine_SetFromLevel(const char *name);
const char *Engine_FromLevel(void);
int         Engine_SwapMap(const char *level);
void        Engine_SetPlayerSlot(int slot);

/* Locate the player entity by spawn proximity (see engine_subsystems.c) and
 * return its slot, or -1 when none is within 64 units. Engine_PlayerSlot returns
 * the last result without rescanning. */
int Engine_FindPlayerSlot(void);
int Engine_PlayerSlot(void);

/* P_SpawnPlayer 0x44d790 and the client's entering 0x47d390 at once, for the place `player` of the table: an actor
 * at the spot, player_spawn, a camera. Returns its slot, -1 = no free actor. */
struct WorldStartSpot;
int Engine_SpawnPlayerActor(const struct WorldStartSpot *at, int player);

/* The live player STATINFO snapshot, built from the player entity by
 * NetStat_SnapshotFromPlayer (the FUN_0047b850 mapping). Engine_UpdateStatState
 * refreshes it from the current player entity; call it after the entity/world
 * update and before the HUD. Engine_StatState returns the borrowed snapshot, or
 * NULL when it is unpopulated (no live player), so the HUD can fall back to
 * Hud_FromPlayer. Include net/stat.h to read the fields. */
void Engine_UpdateStatState(void);
const struct NetStatState *Engine_StatState(void);

/* The live particle pool (render lane Ren_Particle*), or NULL when the entity
 * subsystem is not up. Borrowed; the engine owns the storage (static, ~90 KB).
 * The §7 net drain spawns deterministic cases into it; the render phase thinks
 * and draws it. Include render/particle.h to call the Ren_Particle* entry points
 * on it. */
struct Ren_ParticlePool *Engine_Particles(void);

/* ------------------------------------------------------------------ */
/* Transport selection (PORT DECISION: DirectPlay -> UDP)              */
/*                                                                     */
/* The engine boots on the local loopback transport (single-player stat */
/* /effect round-trip). Engine_NetUseUdp swaps the live NetLive over   */
/* to a real UDP peer driver (net/udp_transport.c) so the engine can   */
/* talk to an off-process peer. It is called once after subsystems     */
/* init and before the frame loop.                                     */
/*                                                                     */
/* Open a caller-owned NetUdp bound to localPort (0 = ephemeral),       */
/* re-point NetLive at its transport (preserving the NetDispatch /      */
/* NetEffects state and buffers; only the transport pointer, the       */
/* endpoints, and the transport-specific sequence/ack counters change), */
/* register peerHost:peerPort as the outbound peer when peerHost is     */
/* non-empty, and close the old loopback transport. Returns 1 on        */
/* success. On any failure (bad args, no socket permission, bad peer)   */
/* it returns 0 and leaves the loopback path fully intact — the engine  */
/* still boots and frames-exit 0 with no peer and no packets arriving.  */
/* The UDP socket is closed by Engine_ShutdownSubsystems.               */
/* ------------------------------------------------------------------ */
int Engine_NetUseUdp(int localPort, const char *peerHost, int peerPort);

#endif /* TNP_ENGINE_SUBSYSTEMS_H */
