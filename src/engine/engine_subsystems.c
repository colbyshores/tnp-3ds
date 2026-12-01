/*
 * engine_subsystems.c — the subsystem dependency order, as a buildable artifact.
 *
 * THE ORDER IS THE DELIVERABLE. It is PROJECT-SPEC §2.2 ("Subsystem priority
 * order"), rows 1-12, top to bottom; the justification column below quotes or
 * paraphrases §2.2's "Why this position" and cites the Phase 2 anchor for each
 * subsystem. Destroy runs in strict reverse order: teardown unwinds
 * construction, which is also what the original's exit path does —
 * Sys_Shutdown 0x481be0 writes the config (console), closes the console echo
 * file, releases sound and the zone, then runs Sys_ShutdownSubsystems
 * (research/notes/names/hotpath.csv, "Sys_Shutdown" row).
 *
 * Init order and why (PROJECT-SPEC §2.2):
 *   1  RES   Resource / VPK layer      "Everything else depends on it" — VPK/DISK
 *                                      is the only path to game data
 *                                      (DISK_Load 0x433660, VPK_LookupFile
 *                                      FUN_00470370).
 *   2  MM    Zone allocator            "Defines the memory model Phase 3 must
 *                                      reproduce or replace" — every later
 *                                      subsystem allocates from zones
 *                                      (MM_CreateMainZone 0x43fdc0,
 *                                      MM_MallocFromZone 0x440140).
 *   3  MAP   Map loading / geometry    "Level runtime is the core data
 *                                      structure" (ParseVBMFile 0x493f00,
 *                                      BuildFaceCellGrid 0x496cd0,
 *                                      InitializePolyobjData 0x498200).
 *   4  R     Software renderer         "The port-critical hot path; DirectDraw
 *                                      is only a framebuffer here"
 *                                      (R_RenderFrame 0x486670, VP_RenderActor
 *                                      0x4907a0).
 *   5  TEX   Textures and colour       "Feeds the renderer"
 *                                      (VP_InitSurfaceCache 0x4a0570,
 *                                      MungeTexture 0x4a05e0).
 *   6  SEQ   Animation                 "Links .SEQ to .SFD; needed for any
 *                                      visible motion" (SEQ_ModelFromHandle
 *                                      FUN_00475850).
 *   7  ENT   Actor / entity model      "Largest un-mapped subsystem; gameplay
 *                                      lives here" (512 x 444-byte entities).
 *   8  PC    Scripting VM              "Game logic is scripted"
 *                                      (PC_Interpret FUN_00455a40,
 *                                      PC_LoadObject FUN_004546c0).
 *   9  NET   Netcode                   "Largest un-mapped subsystem; decide
 *                                      explicitly whether the port needs it"
 *                                      (MSG_RA/MSG_WA 0x42b6e0-0x42c100).
 *   10 AUD   Audio                     "Understood; needs porting decisions
 *                                      more than analysis" (DS_* 0x4a5700,
 *                                      MID_* 0x4a7b30, CD_* 0x4a19a0).
 *   11 CON   Console, config, parsers  "Input handling, cvars, text tables"
 *                                      (CON_*, KV_/SC_/PC_ text layer).
 *   12 MNU   Menu / UI                 "Presentation layer" (MNU_Init 0x440ba0,
 *                                      STATUS.ME).
 *
 * Honest deviations, recorded rather than silently followed (all three are
 * reconciliation items for the slice that gives these stubs behaviour):
 *   a) The observed runtime boot order is NOT §2.2. §2.2 is an analysis
 *      priority order. In the binary, VP_Init 0x4812e0 creates the zone FIRST
 *      (MM_CreateMainZone 0x43fdc0 runs before VP_InitSurfaceCache 0x4a0570,
 *      research/notes/names/zone.csv) and runs CON_Init early, before the 19
 *      subsystem inits and before RES_Init (boot sequence reconstructed in
 *      research/notes/verification/console-audit.md: "zone -> ... -> CON_Init
 *      -> ... -> RES_Init (FUN_00470c00) -> 19 calls"). So real init will
 *      likely move MM to slot 0 and CON ahead of the data subsystems; the
 *      table below is the single place that change happens.
 *   b) §2.2 places the renderer (4) before textures (5) although its own
 *      justification says textures "feed the renderer". With empty stubs the
 *      difference is unobservable; same reconciliation note as (a).
 *   c) Device bring-up in the original is one lump — VP_InitDevices 0x47de60
 *      calls D3D_InitVideo, DS_Init 0x4a5700, MID_Init 0x4a7b30, CD_Init
 *      0x4a19a0 and DirectInput init (research/notes/names/hotpath.csv).
 *      Here each subsystem owns its own device init inside its own Init, so
 *      the PAL seams (PAL_Video_*, PAL_Audio_*, ...) are reached from exactly
 *      one subsystem each.
 *
 * All twelve Init/Shutdown pairs are deliberate no-ops in this slice: "an
 * empty SB_Init that returns OK is correct here" (slice brief). No platform
 * API is called in this file — not even through the PAL — because none of the
 * stubs has behaviour yet.
 */
#include "engine_subsystems.h"

/* ---- 1. Resource / VPK layer (DISK_Load 0x433660, RES_Init) ------------ */
int  RES_Init(void)     { return ENGINE_OK; }
void RES_Shutdown(void) { }

/* ---- 2. Zone allocator (MM_CreateMainZone 0x43fdc0) -------------------- */
int  MM_Init(void)      { return ENGINE_OK; }
void MM_Shutdown(void)  { }

/* ---- 3. Map loading and geometry (ParseVBMFile 0x493f00) ---------------- */
int  MAP_Init(void)     { return ENGINE_OK; }
void MAP_Shutdown(void) { }

/* ---- 4. Software renderer (R_RenderFrame 0x486670) ---------------------- */
int  R_Init(void)       { return ENGINE_OK; }
void R_Shutdown(void)   { }

/* ---- 5. Textures and colour (VP_InitSurfaceCache 0x4a0570) -------------- */
int  TEX_Init(void)     { return ENGINE_OK; }
void TEX_Shutdown(void) { }

/* ---- 6. Animation (SEQ_ModelFromHandle FUN_00475850) -------------------- */
int  SEQ_Init(void)     { return ENGINE_OK; }
void SEQ_Shutdown(void) { }

/* ---- 7. Actor / entity model (512 x 444-byte entities) ------------------ */
int  ENT_Init(void)     { return ENGINE_OK; }
void ENT_Shutdown(void) { }

/* ---- 8. Scripting VM (PC_Interpret FUN_00455a40) ------------------------ */
int  PC_Init(void)      { return ENGINE_OK; }
void PC_Shutdown(void)  { }

/* ---- 9. Netcode (MSG_RA/MSG_WA 0x42b6e0-0x42c100) ----------------------- */
int  NET_Init(void)     { return ENGINE_OK; }
void NET_Shutdown(void) { }

/* ---- 10. Audio (DS_Init 0x4a5700, MID_Init 0x4a7b30, CD_Init 0x4a19a0) -- */
int  AUD_Init(void)     { return ENGINE_OK; }
void AUD_Shutdown(void) { }

/* ---- 11. Console, config, parsers (CON_*, KV_/SC_/PC_) ------------------ */
int  CON_Init(void)     { return ENGINE_OK; }
void CON_Shutdown(void) { }

/* ---- 12. Menu / UI (MNU_Init 0x440ba0) ----------------------------------- */
int  MNU_Init(void)     { return ENGINE_OK; }
void MNU_Shutdown(void) { }

/*
 * The ordered table. Index order IS the §2.2 init order; shutdown iterates in
 * reverse. Adding a subsystem means adding one row here — nowhere else.
 */
typedef struct {
    const char *name;
    int  (*init)(void);
    void (*shutdown)(void);
    void (*update)(void);   /* per-frame tick; NULL until a subsystem has behaviour */
} engine_subsystem_t;

static const engine_subsystem_t g_subsystems[] = {
    { "resource",  RES_Init, RES_Shutdown, 0 },  /* §2.2 #1  */
    { "zone",      MM_Init,  MM_Shutdown, 0 },  /* §2.2 #2  */
    { "map",       MAP_Init, MAP_Shutdown, 0 },  /* §2.2 #3  */
    { "renderer",  R_Init,   R_Shutdown,   0 },  /* §2.2 #4  */
    { "textures",  TEX_Init, TEX_Shutdown, 0 },  /* §2.2 #5  */
    { "animation", SEQ_Init, SEQ_Shutdown, 0 },  /* §2.2 #6  */
    { "entity",    ENT_Init, ENT_Shutdown, 0 },  /* §2.2 #7  */
    { "scripting", PC_Init,  PC_Shutdown, 0 },  /* §2.2 #8  */
    { "netcode",   NET_Init, NET_Shutdown, 0 },  /* §2.2 #9  */
    { "audio",     AUD_Init, AUD_Shutdown, 0 },  /* §2.2 #10 */
    { "console",   CON_Init, CON_Shutdown, 0 },  /* §2.2 #11 */
    { "menu",      MNU_Init, MNU_Shutdown, 0 }   /* §2.2 #12 */
};

#define ENGINE_SUBSYSTEM_COUNT \
    ((int)(sizeof(g_subsystems) / sizeof(g_subsystems[0])))

engine_result Engine_InitSubsystems(void)
{
    int i;
    for (i = 0; i < ENGINE_SUBSYSTEM_COUNT; i++) {
        if (g_subsystems[i].init() != ENGINE_OK) {
            /* Unwind what already came up, in reverse. */
            int j;
            for (j = i - 1; j >= 0; j--)
                g_subsystems[j].shutdown();
            return ENGINE_ERROR;
        }
    }
    return ENGINE_OK;
}

void Engine_ShutdownSubsystems(void)
{
    int i;
    for (i = ENGINE_SUBSYSTEM_COUNT - 1; i >= 0; i--)
        g_subsystems[i].shutdown();
}

/* Per-frame dispatch point: each subsystem's tick, in §2.2 order. Every
 * update is NULL in this slice (honest stub); Engine_Frame calls this once
 * per frame so behaviour has a single place to attach as subsystems land. */
void Engine_UpdateSubsystems(void)
{
    int i;
    for (i = 0; i < ENGINE_SUBSYSTEM_COUNT; i++)
        if (g_subsystems[i].update != 0)
            g_subsystems[i].update();
}
