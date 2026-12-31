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
 * What is wired and what is still a stub (slice 4, multi-pack mount in slice 6):
 *   #1 RES and #2 MM have behaviour now. RES_Init mounts every pack named by a
 *      repeatable --vpk, in that order, through Resource_Init + Resource_Mount
 *      (src/engine/resource); MM_Init creates the main zone through Zone_Create
 *      (src/engine/zone). Both read their input from src/engine/config, and both
 *      release what they took in their Shutdown. The remaining ten pairs are
 *      still deliberate no-ops: "an empty SB_Init that returns OK is correct
 *      here" (slice brief).
 *   Because two subsystems now do real work, this file is no longer free of
 *   platform effects: it calls PAL_Log for its boot lines. That is still the
 *   whole platform surface — `make boundary` passes on these objects, which is
 *   the mechanical form of PROJECT-SPEC §3.4.
 *
 * Provenance: spec-derived (GPL v2 posture), see engine_subsystems.h.
 */
#include "engine_camera.h"
#include "engine_chat.h"
#include "engine_demo.h"
#include "engine_flic.h"
#include "engine_players.h"
#include "engine_rules.h"
#include "engine_second.h"
#include "engine_level.h"
#include "engine_script.h"
#include "engine_net.h"
#include "hud/hud_pdd.h"
#include "hud/hud_scores.h"
#include "hud/hud_text.h"
#include "save/save.h"
#include "world/world_players.h"
#include "hud/hud_statbar.h"
#include "engine_subsystems.h"

#include "config/config.h"
#include "resource/resource.h"
#include "zone/zone.h"
#include "map/map.h"
#include "render/render.h"
#include "render/particle.h"
#include "tex/liquid.h"
#include "tex/tex.h"
#include "entity/entity.h"
#include "pcode/object.h"
#include "pcode/prims.h"
#include "pcode/opcodes.h"
#include "audio/engine_audio.h"
#include "audio/audio.h"
#include "world/world.h"
#include "world/world_effects.h"
#include "world/world_level.h"
#include "world/world_query.h"
#include "world/world_script.h"
#include "physics/physics.h"
#include "clactors/clactors_entity.h"
#include "config/userdef.h"
#include "input/bind.h"
#include "input/input.h"
#include "input/inventory.h"
#include "scene/scene.h"
#include "console/console.h"
#include "console/ui.h"
#include "menu/menu.h"
#include "engine_frame.h"
#include "seq/seq.h"
#include "net/stat.h"
#include "net/net_live.h"
#include "net/udp_transport.h"
#include "net/stat_write.h"
#include "net/net_effects.h"
#include "audio/net_effects_audio.h"
#include "hud/hud_effects.h"
#include "hud/hud_frames.h"
#include "hud/hud_glyphs.h"
#include "gpu/gpu_scene.h"
#include "net/stat_live.h"

#include "pal.h"

#include <stdio.h>
#include <math.h>
#include <string.h>

static int engine_player_index(void *user, int entityIndex);

#define PC_UNREG_SEEN 32
static char pc_unreg_names[PC_UNREG_SEEN][64];
static int  pc_unreg_count;

static void pc_unregistered_reset(void)
{
    pc_unreg_count = 0;
}

static void pc_fault_observer(unsigned opcode, int fault, int fromTag, int toTag)
{
    static int logged;
    char line[128];
    const char *name = Pcode_OpcodeName(opcode);

    if (fault != 6 || logged >= 8)         /* 6 = PCVM_TYPE */
        return;
    logged++;
    snprintf(line, sizeof(line), "VM: type fault %s fromTag=%d toTag=%d",
             name != NULL ? name : "?", fromTag, toTag);
    PAL_Log(line);
}

static void pc_unregistered_observer(const char *name)
{
    char line[128];
    int  i;

    if (name == NULL)
        return;
    for (i = 0; i < pc_unreg_count; i++)
        if (strcmp(pc_unreg_names[i], name) == 0)
            return;                       /* log each distinct prim once */
    if (pc_unreg_count < PC_UNREG_SEEN) {
        snprintf(pc_unreg_names[pc_unreg_count], sizeof(pc_unreg_names[0]),
                 "%s", name);             /* owned copy, not the blob pointer */
        pc_unreg_count++;
    }
    snprintf(line, sizeof(line), "VM: unregistered prim %s", name);
    PAL_Log(line);
}

/* --- boot log lines --------------------------------------------------------
 * Hand-rolled for the same reason engine_frame.c and resource.c hand-roll
 * theirs: the engine objects must not reference libc, so `make boundary` sees
 * PAL_* and the subsystem entry points and nothing else. Every writer is
 * bounded and NUL-terminates. */

#define SUB_LOG_CAP 256

typedef struct {
    char   text[SUB_LOG_CAP];
    size_t len;
} sub_line_t;

static void sub_line(sub_line_t *l)
{
    l->text[0] = '\0';
    l->len = 0;
}

static void sub_put(sub_line_t *l, const char *s)
{
    if (s == NULL)
        return;
    while (*s != '\0' && l->len + 1 < sizeof(l->text))
        l->text[l->len++] = *s++;
    l->text[l->len] = '\0';
}

static void sub_put_ulong(sub_line_t *l, unsigned long v)
{
    char tmp[24];
    int n = 0;

    if (v == 0)
        tmp[n++] = '0';
    while (v > 0) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0 && l->len + 1 < sizeof(l->text))
        l->text[l->len++] = tmp[--n];
    l->text[l->len] = '\0';
}

static void sub_put_long(sub_line_t *l, long v)
{
    if (v < 0) {
        sub_put(l, "-");
        v = -v;
    }
    sub_put_ulong(l, (unsigned long)v);
}

static void sub_emit(const sub_line_t *l)
{
    PAL_Log(l->text);
}

/* ---- 1. Resource / VPK layer (DISK_Load 0x433660, RES_Init) ------------ */

/*
 * RES_Init — mount every pack the config names, in the order it names them.
 *
 * The two no-pack / bad-pack cases are deliberately different, and the split is
 * the one the shared pattern note prescribes (src/engine/config/config.h,
 * `hardcoded-per-title-asset-names-break-engine-reuse`): an absent optional
 * input is lenient, an explicitly requested one is strict.
 *
 *   no --vpk      resources disabled, ENGINE_OK. The engine is asset-less by
 *                 construction (PROJECT-SPEC §0.3) — there is no built-in pack
 *                 to fall back on, so booting without one is a supported
 *                 configuration, not a degraded one.
 *   --vpk <path>  a pack the operator explicitly asked for that will not mount
 *                 is ENGINE_ERROR: Engine_InitSubsystems unwinds and the process
 *                 exits 1. Letting it pass would boot an engine whose every
 *                 later lookup misses silently — the failure mode that costs
 *                 the most to debug because the symptom lands far from the cause.
 *
 * Why a list at all: the shipped assets are split. TNP.VPK holds the data and
 * the colour tables, MAPS.VPK holds the 23 maps, so a run that loads a map and
 * its textures has to mount both (docs/PHASE3-TRACKER.md, slice 5 open item).
 * Mount order is the resource search order, so --vpk order on the command line
 * decides which pack answers a name both of them hold.
 *
 * A later pack that fails to mount unwinds the whole subsystem: Resource_Shutdown
 * releases the packs already up, because Engine_InitSubsystems only calls the
 * shutdowns of the subsystems BEFORE the one that failed, never its own.
 *
 * Resource_Init/Resource_Mount already log a specific line (path + reason) on
 * each of their failure paths and the mount summary on success; the lines here
 * name the subsystem so the boot log reads as a sequence of subsystem results.
 */
static int res_mounted = 0;

int RES_Init(void)
{
    const TnpConfig *cfg = Config_Get();
    resource_result rr;
    sub_line_t l;
    int i;

    if (cfg->vpk_count == 0) {
        PAL_Log("RES: no pack configured (--vpk), resources disabled");
        res_mounted = 0;
        return ENGINE_OK;
    }

    rr = Resource_Init(cfg->vpk_paths[0]);
    if (rr != RESOURCE_OK) {
        sub_line(&l);
        sub_put(&l, "RES: mount failed: ");
        sub_put(&l, Resource_StatusText(rr));
        sub_emit(&l);
        res_mounted = 0;
        return ENGINE_ERROR;
    }
    res_mounted = 1;

    for (i = 1; i < cfg->vpk_count; i++) {
        rr = Resource_Mount(cfg->vpk_paths[i]);
        if (rr != RESOURCE_OK) {
            sub_line(&l);
            sub_put(&l, "RES: mount failed on pack ");
            sub_put_ulong(&l, (unsigned long)(i + 1));
            sub_put(&l, " of ");
            sub_put_ulong(&l, (unsigned long)cfg->vpk_count);
            sub_put(&l, ": ");
            sub_put(&l, Resource_StatusText(rr));
            sub_emit(&l);
            Resource_Shutdown();
            res_mounted = 0;
            return ENGINE_ERROR;
        }
    }

    /* Positive heartbeat with the count: "mounted" and "mounted nothing" must
     * not read the same (config.h pattern note, recipe step 2). The entry count
     * is the sum over the mounts, so this line also proves the second pack
     * contributed its index and was not silently ignored. */
    sub_line(&l);
    sub_put(&l, "RES: resource subsystem up, ");
    sub_put_ulong(&l, (unsigned long)Resource_MountCount());
    sub_put(&l, " pack(s), ");
    sub_put_ulong(&l, (unsigned long)Resource_EntryCount());
    sub_put(&l, " index entries available");
    sub_emit(&l);
    return ENGINE_OK;
}

void RES_Shutdown(void)
{
    sub_line_t l;
    int packs;

    if (!res_mounted)
        return;
    packs = Resource_MountCount();
    Resource_Shutdown();
    res_mounted = 0;
    sub_line(&l);
    sub_put(&l, "RES: ");
    sub_put_ulong(&l, (unsigned long)packs);
    sub_put(&l, " pack(s) released");
    sub_emit(&l);
}

/* ---- 2. Zone allocator (MM_CreateMainZone 0x43fdc0) -------------------- */

/*
 * MM_Init — the main zone, the one every later subsystem allocates from
 * (MM_CreateMainZone 0x43fdc0 / MM_Init 0x43fe30 in the original). Size comes
 * from --zone-mb; the retail main zone was a single block sized from the
 * memory cvar, so the size is an operator input here rather than a constant.
 *
 * Zone_Create returns NULL only for a size it cannot represent (zone.c
 * zone_size_fits / zone_min_size); a backing-allocation failure is fatal inside
 * Zone_Create with the original's "Memory allocation failed" report, so a NULL
 * return here is the recoverable case and becomes ENGINE_ERROR.
 */
static Zone *mm_main_zone = NULL;

int MM_Init(void)
{
    const TnpConfig *cfg = Config_Get();
    sub_line_t l;

    mm_main_zone = Zone_Create("main", cfg->zone_bytes);
    if (mm_main_zone == NULL) {
        sub_line(&l);
        sub_put(&l, "MM: main zone of ");
        sub_put_ulong(&l, (unsigned long)cfg->zone_bytes);
        sub_put(&l, " bytes could not be created");
        sub_emit(&l);
        return ENGINE_ERROR;
    }

    sub_line(&l);
    sub_put(&l, "MM: main zone '");
    sub_put(&l, Zone_ZoneName(mm_main_zone));
    sub_put(&l, "' ");
    sub_put_ulong(&l, (unsigned long)Zone_TotalSize(mm_main_zone));
    sub_put(&l, " bytes, ");
    sub_put_ulong(&l, (unsigned long)Zone_Avail(mm_main_zone, NULL));
    sub_put(&l, " free");
    sub_emit(&l);
    return ENGINE_OK;
}

void MM_Shutdown(void)
{
    if (mm_main_zone == NULL)
        return;
    Zone_Destroy(mm_main_zone);
    mm_main_zone = NULL;
    PAL_Log("MM: main zone released");
}

/* ---- 3. Map loading and geometry (ParseVBMFile 0x493f00) ---------------- */
static Map *g_map;
static unsigned g_mapSerial;              /* counts maps; two may have the same address */
unsigned Engine_MapSerial(void) { return g_mapSerial; }

static void engine_unhook_level(void);
static char g_level_name[WORLD_LEVEL_NAME];
static char g_from_level[WORLD_LEVEL_NAME];

int MAP_Init(void)
{
    const TnpConfig *c = Config_Get();

    /* For every map, also those the menu starts: retail's loader itself looks each face up in
     * LIQUID.TXT (decomp 124411-124424). */
    Map_SetFaceFlagsHook(Tex_LiquidFaceFlags);
    if (c->map_name == NULL) {
        PAL_Log("MAP: no --map supplied, map loading skipped");
        return ENGINE_OK;
    }
    g_map = Map_Load(c->map_name);
    g_mapSerial++;
    if (g_map == NULL) {
        PAL_Log("MAP: failed to load map");
        return ENGINE_ERROR;
    }
    World_LevelNameFromPath(c->map_name, g_level_name);
    PAL_Log("MAP: loaded");
    return ENGINE_OK;
}
void MAP_Shutdown(void)
{
    engine_unhook_level();
    /* Baked surfaces key off this map: release them before the map memory. */
    Scene_FlushMungeCache();
    if (g_map != NULL) {
        Map_Free(g_map);
        g_map = NULL;
    }
}

struct Map *Engine_Map(void)
{
    return g_map;
}

/* ---- 4. Software renderer (R_RenderFrame 0x486670) ---------------------- */
static int g_video_up;

/* ---- what a player's powers do to his picture ----
 *
 * The scripts' setPower gives bits: 1 = the IR goggles (R_DrawEntities 0x486ac0, see
 * Scene_SetHeatVision), 2 = the picture of a remote monitor. CL_StatInfo 0x41b220 turns the second one
 * into the console command `blackandwhite 1` or `0` when it changes; a new level says 0 as well. The command (0x482550)
 * gives the software modes a palette of greys, (r + g + b) / 3 of the raw colours without GAMMA, and the
 * 3D mode only green light; 0x41cd00 hides the whole status bar meanwhile. The menu takes it off while it is
 * open (MNU_Responder 0x441220). */
static int      g_blackAndWhite;
static uint32_t g_powers;

int Engine_BlackAndWhite(void) { return g_blackAndWhite && !Menu_IsOpen(); }

static void con_cmd_blackandwhite(int argc, char **argv)
{
    const char *n = argc > 1 ? argv[1] : "";

    n += *n == '-' || *n == '+';
    while (*n == '0')
        n++;
    g_blackAndWhite = argc > 1 ? *n >= '1' && *n <= '9' : !g_blackAndWhite;      /* any number but 0 */
}

/* A new level is a new client: its picture has colours and it knows no powers (0x4173d0). But the server keeps them
 * (0x479460 clears a player's entity, camera and score, nothing else), starts to compare from 0 again (0x47c030) and
 * sends them with the first stat message: who comes with a power still has it. */
void Engine_FollowPowers(uint32_t powers)
{
    static unsigned level;

    if (level != g_mapSerial) {
        level = g_mapSerial;
        g_blackAndWhite = 0;
        g_powers = 0u;
    }
    if (((powers ^ g_powers) & 2u) != 0u)
        (void)Console_Execute((powers & 2u) != 0u ? "blackandwhite 1" : "blackandwhite 0", 0);
    g_powers = powers;
    Scene_SetHeatVision((powers & 1u) != 0u);
}

int Engine_ScreenPalette(uint8_t rgb[768])
{
    const uint8_t *raw = Tex_Palette();
    int            i;

    if (!Engine_BlackAndWhite() || raw == NULL)
        return Tex_PresentPalette(Console_GetFloat("GAMMA", 0.8f), Console_GetFloat("BRIGHTNESS", 0.5f),
                                  Console_GetFloat("CONTRAST", 0.5f), rgb);
    for (i = 0; i < 768; i++)
        rgb[i] = (uint8_t)((raw[i / 3 * 3] + raw[i / 3 * 3 + 1] + raw[i / 3 * 3 + 2]) / 3);
    return 1;
}

void Engine_ApplyPalette(int force)
{
    static float last[3] = { -1.0f, -1.0f, -1.0f };
    static int   grey;
    const int    greyNow = Engine_BlackAndWhite();
    float        now[3];
    uint8_t      rgb[768];

    now[0] = Console_GetFloat("GAMMA", 0.8f);
    now[1] = Console_GetFloat("BRIGHTNESS", 0.5f);
    now[2] = Console_GetFloat("CONTRAST", 0.5f);
    if (!force && now[0] == last[0] && now[1] == last[1] && now[2] == last[2] && grey == greyNow)
        return;
    memcpy(last, now, sizeof last);
    grey = greyNow;
    Gpu_SetGreenOnly(grey);
    Gpu_SetGamma(now[0], now[1], now[2]);
    if (Engine_ScreenPalette(rgb))
        (void)PAL_Video_SetPalette(rgb);
}

/* --renderer and --look hold until their variable is written, by the menu or at the console; the variable, which
 * the settings keep, is left alone (-1 = not given, or over). Likewise a chip that cannot be opened: the choice stays
 * and can be taken back, the software draws, and choosing again tries again. */
static int g_given[2] = { -1, -1 }, g_givenTextures = -1;
static int g_noChip;
/* PORT DECISION, the owner's: with a chip the game starts with it, its light bright and with the light maps' shadows. */
#define CHIP_START    1.0f
#define SHADOWS_START 1.0f

static void con_cb_renderer(ConsoleCvar *v, void *which)
{
    (void)v;
    g_given[which != NULL] = -1;
    if (which == NULL)
        g_noChip = 0;
    Menu_Refresh();                       /* it may be open and show the old one */
}

static void con_cb_textures(ConsoleCvar *v, void *unused)
{
    (void)v;
    (void)unused;
    g_givenTextures = -1;
    Menu_Refresh();
}

/* What counts for a variable of the menu, whatever it holds itself. */
float Engine_MenuValue(const char *name, float fallback)
{
    if (strcmp(name, "gpu_renderer") == 0 && g_given[0] >= 0)
        return (float)g_given[0];
    if (strcmp(name, "gpu_shadows") == 0 && g_given[1] >= 0)
        return (float)g_given[1];
    if (strcmp(name, "gpu_textures") == 0 && g_givenTextures >= 0)
        return (float)g_givenTextures;
    return Console_GetFloat(name, fallback);
}

/* What the variables say about who draws, before each picture: they may come from the menu, userdef.cfg or the
 * command line. PORT DECISION: gpu_light 1, "bright", is 165 % light and GAMMA for the textures as well; that has the software
 * picture's mean brightness where light is not very coloured (docs/GPU-RENDERER.md, 3). */
/* The texture packs beside the game's own (gpu/gpu_pack.h): the remade ones, and the original's prepared for a chip that is
 * faster with those. */
static const char *texture_pack(int remade)
{
    static char path[2][512];
    static int  looked[2];
    char        root[400];
    int         n;

    for (n = 0; !looked[remade] && Engine_MediaRoot(n, root, sizeof root); n++) {
        snprintf(path[remade], sizeof path[0], "%s/Textures/%s.pak", root, remade ? "HD" : "Original");
        if (PAL_FS_Exists(path[remade]))
            break;
        path[remade][0] = '\0';
    }
    looked[remade] = 1;
    return path[remade][0] != '\0' ? path[remade] : NULL;
}

static int hd_present(void) { return texture_pack(1) != NULL; }

void Engine_FollowRenderer(void)
{
    const TnpConfig *c = Config_Get();
    const int        only = PAL_Gpu_Only() && g_given[0] < 0;       /* --renderer still counts, for tests */
    const int        want = !g_noChip && (only || Engine_MenuValue("gpu_renderer", CHIP_START) != 0.0f);
    const int        bright = Console_GetFloat("gpu_light", (float)GPU_LIGHT_START) != 0.0f;

    if (!g_video_up)
        return;
    if (want && !Gpu_On()) {
        if (!Gpu_Start()) {               /* there is none: the menu says so beside the choice */
            g_noChip = 1;
            return;
        }
        Engine_ApplyPalette(1);
    } else if (!want && Gpu_On()) {
        Gpu_Stop();
        Engine_ApplyPalette(1);
    }
    if (!Gpu_On())
        return;
    Gpu_SetLook(Engine_MenuValue("gpu_shadows", SHADOWS_START) != 0.0f ? GPU_LOOK_COMBINED : GPU_LOOK_ORIGINAL);
    {
        const char *remade = (g_givenTextures >= 0 ? g_givenTextures : Console_GetFloat("gpu_textures", 1.0f) != 0.0f) ? texture_pack(1) : NULL;

        Gpu_SetPack(remade != NULL ? remade : texture_pack(0));
    }
    Gpu_SetBrightness(c->light != 0 ? (float)c->light * 0.01f : bright ? 1.65f : 1.0f);
    Gpu_SetTexelGamma(c->texel_gamma || bright);
    Gpu_SetDepth(Console_GetFloat("stereo_style", 1.0f) != 0.0f, Console_GetFloat("stereo_depth", 10.0f) * 0.1f);
    Gpu_SetWide(Console_GetFloat("wide_800", 0.0f) != 0.0f);
}

int  R_Init(void)
{
    const TnpConfig *c = Config_Get();

    Ren_Init();
    /* The engine's 8-bit indexed surface. PAL_Video_Init falls back to an
     * offscreen surface when there is no display, so the render phase always
     * has a real framebuffer; the window is hidden unless --window was given. */
    if (PAL_Video_Init(320, 200, 0) != PAL_OK) {
        PAL_Log("R: video init failed; live rendering disabled");
        g_video_up = 0;
        return ENGINE_OK;
    }
    g_video_up = 1;
    if (c->show_window)
        PAL_Log("R: video 320x200 (window will be shown after the palette)");
    else
        PAL_Log("R: video 320x200 (hidden; pass --window to show)");
    return ENGINE_OK;
}
void R_Shutdown(void)
{
    if (g_video_up) {
        Gpu_Stop();
        PAL_Video_Shutdown();
        g_video_up = 0;
    }
}

/* ---- 5. Textures and colour (VP_InitSurfaceCache 0x4a0570) -------------- */
static int g_tex_up;

int  TEX_Init(void)
{
    if (Config_Get()->vpk_count == 0) {
        PAL_Log("TEX: no pack, colour tables unavailable");
        return ENGINE_OK;
    }
    /* Colour tables (VAMPIRE.PAL/COLORMAP.LMP/TRANSTBL.LMP) live in TNP.VPK; a
     * run that mounted only MAPS.VPK, or a partial install, must not block boot
     * -- the engine runs, textures are simply unavailable. With multi-pack mount
     * (--vpk TNP.VPK --vpk MAPS.VPK) the colour tables and the maps resolve in
     * the same run, which is what this line used to warn about. */
    if (Tex_Init() != TEX_OK) {
        PAL_Log("TEX: colour tables unavailable in these packs; continuing");
        g_tex_up = 0;
        return ENGINE_OK;
    }
    g_tex_up = 1;
    /* R (4) inits video before TEX (5); upload the shared palette now. If video
     * is not up the PAL returns NOTREADY and the render phase stays offscreen. */
    if (Tex_Palette() != NULL)
        Engine_ApplyPalette(1);
    if (Config_Get()->show_window) {
        PAL_Video_Show(1);
        PAL_Log("R: video window shown (palette applied)");
    }
    PAL_Log("TEX: colour tables loaded");
    return ENGINE_OK;
}
void TEX_Shutdown(void)
{
    /* The cache key includes the colormap; drop it before the tables go. */
    Scene_FlushMungeCache();
    if (g_tex_up) {
        Tex_Shutdown();
        g_tex_up = 0;
    }
}

/* ---- 6. Animation (SEQ_ModelFromHandle FUN_00475850) -------------------- */
/*
 * Owns the ANIMS.SEQ registry for the process. The scene renders call Seq_Init
 * (idempotent) but no longer unload it, and the audio lane copies the sound
 * records without taking ownership, so this is the single owner.
 */
int SEQ_Init(void)
{
    if (Seq_Init() != SEQ_OK) {
        PAL_Log("SEQ: ANIMS.SEQ unavailable; animation registry stays empty");
    } else {
        sub_line_t l;
        sub_line(&l);
        sub_put(&l, "SEQ: anims=");
        sub_put_ulong(&l, (unsigned long)Seq_AnimCount());
        sub_put(&l, " sfd=");
        sub_put_ulong(&l, (unsigned long)Seq_SfdCount());
        sub_put(&l, " frames=");
        sub_put_ulong(&l, (unsigned long)Seq_FrameCount());
        sub_put(&l, " (process-owned)");
        sub_emit(&l);
    }
    return ENGINE_OK;
}
void SEQ_Shutdown(void)
{
    Seq_Shutdown();
}

/* ---- 7. Actor / entity model (512 x 444-byte entities) ------------------ */
/*
 * The engine owns ONE EntityPool and ONE World (the runtime tick driver,
 * src/engine/world). The pool is ~222 KB and the World embeds a PcodeVm plus one
 * script slot per entity slot (~30 KB), so both live in static storage here —
 * never on a stack (entity.h PD-E5, world.h PD-W5). ENT_Init creates them;
 * PC_Init binds SCRIPTS.RPC (below); engine_frame.c drives World_Tick from the
 * entity-update phase.
 *
 * The retail per-frame entry is the entity message pump (PC_RunEntityMessages),
 * whose handler dispatch is unpinned (research/notes/analysis/pcode-messages.md
 * §4). So the engine runs the caller-set / pinned spawn-time `actortype` entry
 * per entity — the documented port convention — not a fabricated message queue.
 */
static EntityPool  g_entity_pool;
static ClactorsArray g_clactors;
static World       g_world;
static int         g_world_up = 0;

/* Local loopback net path (PORT SEAM: single-player has no DirectPlay peer).
 * The server-side stat delta is written with the pinned FUN_0047b850 layout,
 * framed by NetLive (class 1, reliable), pumped back through the loopback
 * transport, and dispatched into the client NetStatState the HUD reads. */
static NetLoopback       g_net_loop;
static NetLive           g_net_live;
static NetEntityBaseline g_net_baselines[ENTITY_MAX_SLOTS];
static NetStatState      g_net_prev;
static int               g_net_stat_seen = 0;
static NetEffects        g_net_effects;
static NetEffectsProvider g_fx_provider;   /* audio sound slots + HUD text/transition/newlevel */
static int               g_net_up = 0;
static uint8_t           g_net_send_buf[NET_LIVE_MAX_MESSAGE];

/* Optional UDP peer transport (PORT DECISION: DirectPlay -> BSD UDP, see
 * net/udp_transport.h). NULL transport means the loopback path is live; when
 * Engine_NetUseUdp succeeds it owns a bound socket and NetLive is re-pointed at
 * it. g_net_udp_up gates the shutdown close so a never-selected UDP path frees
 * nothing. NET_UDP_PEER_SLOT is the player id the configured peer is registered
 * at, so NetLive_Send(to=NET_UDP_PEER_SLOT) reaches it; the local endpoint keeps
 * NetUdp's default local player id (1), matching the loopback's from=1. */
static NetUdp            g_net_udp;
static int               g_net_udp_up = 0;
#define NET_UDP_PEER_SLOT 0

/* ---- Particle pool (render lane Ren_Particle*, engine-owned storage) --------
 * The single live particle pool the §7 PARTICLE net events spawn into and the
 * render phase thinks/draws from. Retail keeps it as an MM_Malloc block
 * (FX_InitParticleThinkers @ 0x487450, "particle" tag); the port owns it as
 * static storage alongside the entity pool (particle.h LIFETIME/OWNERSHIP: the
 * pool is caller-owned, never a stack temporary). No other particle state is
 * allocated anywhere. */
static Ren_ParticlePool g_particles;
static int              g_particles_up = 0;

/* The HUD lane's §7 particle consumer (installed by Hud_Effects_CombineProvider
 * into g_fx_provider.particle). It only STORES the parsed request
 * (Hud_Effects_PushParticle) — it does not spawn. The engine chains it so the
 * HUD's storage keeps receiving events while the deterministic spawn path also
 * runs; clobbering it would silently drop the HUD's particle ring. */
static void (*g_hud_particle_cb)(void *ctx, const NetParticleEvent *ev);

/* The §7 PARTICLE -> Ren_ParticleSpawn seam. NetEffects_Drain invokes this once
 * per PARTICLE event (ring order) with the decoded fields. */
static void engine_particle_event(void *ctx, const NetParticleEvent *ev)
{
    if (g_hud_particle_cb != NULL)
        g_hud_particle_cb(ctx, ev);          /* preserve the HUD's particle store */
    if (ev == NULL || !g_particles_up)
        return;
    (void)Ren_ParticleSpawn(&g_particles, ev->type0, ev->type1, ev->pos,
                            ev->f, ev->extraKind, ev->extra);
}

static int engine_destroy_entity(void *user, int entityIndex)
{
    EntityPool *pool = (EntityPool *)user;
    if (pool == NULL || !Entity_IsLive(pool, entityIndex))
        return 0;
    World_DestroyActor(&g_world, pool, entityIndex);
    return 1;
}

/* The slot is already free here: World_DestroyActor did what needs a live actor. */
static void engine_entity_gone(void *user, int slot)
{
    EngineCamera_ActorGone(slot);
    World_ClearMessages(&g_world, slot);
    Clactors_EntityDestroyObserver(user, slot);
}

static void engine_entity_born(void *user, const Entity *entity, int slot)
{
    Clactors_EntitySpawnObserver(user, entity, slot);
    WorldEffects_OnSpawn(slot);
    EngineNet_Born(slot);
}

/* What a script makes heard here, others may hear at their machines. */
static int engine_sound(void *user, int entityIndex, int soundIndex, int mode)
{
    EngineNet_Sound(entityIndex, soundIndex, mode);
    return EngineAudio_SoundProvider(user, entityIndex, soundIndex, mode);
}

int ENT_Init(void)
{
    sub_line_t l;

    EntityPool_Init(&g_entity_pool);
    Clactors_Init(&g_clactors);
    memset(g_net_baselines, 0, sizeof g_net_baselines);
    if (NetLoopback_Init(&g_net_loop) != NULL &&
        NetLive_Init(&g_net_live, &g_net_loop.transport, &g_entity_pool,
                     g_net_baselines)) {
        NetStat_Init(&g_net_prev);
        g_net_stat_seen = 0;
        g_net_up = 1;
    }
    EntityPool_SetEventCallbacks(&g_entity_pool, engine_entity_born,
                                 engine_entity_gone, &g_clactors);
    g_entity_pool.reclaim = engine_destroy_entity;
    EngineAudio_SetRenderFlagsProvider(Clactors_RenderFlagsProvider, &g_clactors);
    PcodePrims_SetDestroyProvider(engine_destroy_entity, &g_entity_pool);
    World_Init(&g_world, &g_entity_pool, NULL);
    g_world_up = 1;
    /* The live particle pool (render lane). Zeroed + free-list threaded here,
     * before AUD_Init chains the §7 spawn provider and before any frame thinks
     * or draws it. */
    Ren_ParticleInit(&g_particles);
    g_particles_up = 1;
    /* The pcode `spawn` prim's host providers (Actor_Create + level clock). */
    World_InstallScriptSpawn(&g_world, g_map, &g_entity_pool);
    PcodePrims_SetPlayerProvider(engine_player_index, NULL);

    sub_line(&l);
    sub_put(&l, "ENT: entity pool + world tick driver up, ");
    sub_put_ulong(&l, (unsigned long)ENTITY_MAX_SLOTS);
    sub_put(&l, " entity slots");
    sub_emit(&l);
    return ENGINE_OK;
}
void ENT_Shutdown(void)
{
    /* The pool and World are static; nothing to free. Drop the script-provider
     * bindings and the world so a later World_Tick sees no world. */
    World_InstallScriptSpawn(NULL, NULL, NULL);
    PcodePrims_SetPlayerProvider(NULL, NULL);
    PcodePrims_SetDestroyProvider(NULL, NULL);
    EngineAudio_SetRenderFlagsProvider(NULL, NULL);
    EntityPool_SetEventCallbacks(&g_entity_pool, NULL, NULL, NULL);
    /* Close the UDP socket if --netudp brought it up (loopback needs no free). */
    if (g_net_udp_up) {
        NetUdp_Destroy(&g_net_udp);
        g_net_udp_up = 0;
    }
    g_net_up = 0;
    g_world_up = 0;
    g_particles_up = 0;
    g_hud_particle_cb = NULL;
}

/* ---- 8. Scripting VM (PC_Interpret FUN_00455a40) ------------------------ */
/*
 * PC_Init loads SCRIPTS.RPC (the retail script object, the one PC_LoadObject
 * binds as the live object) and points the World's VM at it, so
 * World_BindActorType can resolve an `actortype` to a Service exactly as
 * PC_CallScriptFunction does. Like TEX, a missing object is non-fatal: the
 * engine boots, the entity tick simply has no object to bind entries from.
 */
static PcodeObject *g_scripts_rpc = NULL;
static int          g_scripts_new;        /* engine_sync_naturals has not seen it yet */
static void        *g_scripts_blob = NULL;   /* Resource_LoadFile buffer, caller-free */

static int engine_statbar(uint8_t *fb, int w, int h, const Hud_State *st);

int PC_Init(void)
{
    sub_line_t l;
    void          *blob = NULL;
    size_t         len = 0;
    PcodeObject   *obj = NULL;
    ObjectWarnings warn;
    object_result  or_;

    /* The primitive registry is process-global and must be populated before any
     * script runs (spawn services, entity ticks, console services). This was a
     * missing engine-side call: every prim looked unregistered and spawn services
     * faulted at their first call. */
    PcodePrims_Init();

    if (Resource_MountCount() == 0) {
        PAL_Log("PC: no pack mounted, SCRIPTS.RPC unavailable");
        return ENGINE_OK;
    }
    if (Resource_LoadFile("SCRIPTS.RPC", &blob, &len) != RESOURCE_OK || blob == NULL) {
        PAL_Log("PC: SCRIPTS.RPC not found in the mounted packs; entity tick has no object");
        return ENGINE_OK;
    }
    or_ = Object_Load(blob, len, &obj, &warn);
    if (or_ != OBJECT_OK || obj == NULL) {
        sub_line(&l);
        sub_put(&l, "PC: SCRIPTS.RPC failed to parse: ");
        sub_put(&l, Object_StatusText(or_));
        sub_emit(&l);
        Resource_Free(blob);
        return ENGINE_OK;
    }
    g_scripts_blob = blob;
    g_scripts_rpc  = obj;
    g_scripts_new  = 1;
    pc_unregistered_reset();
    PcodePrims_SetUnregisteredObserver(pc_unregistered_observer);
    PcodeVm_FaultProbe = pc_fault_observer;
    if (g_world_up) {
        World_SetObject(&g_world, g_scripts_rpc);
        World_EnableMessagePump(&g_world, 1);
    }
    /* Statbar icons: descriptors resolve through the live script object; the
     * provider lazily loads the sfd frames. Harmless before a player exists. */
    Hud_Icons_Connect(g_scripts_rpc, Hud_DefaultGlyphProvider, NULL,
                      Engine_StatState());
    Hud_InstallStatbarDrawer(engine_statbar);

    sub_line(&l);
    sub_put(&l, "PC: SCRIPTS.RPC bound to the world tick driver (");
    sub_put_ulong(&l, (unsigned long)Object_ServiceCount(g_scripts_rpc));
    sub_put(&l, " services)");
    sub_emit(&l);
    return ENGINE_OK;
}
/* One-line account of what the scripts did this run. A headless run that "passes"
 * while its actors fault or never think is otherwise indistinguishable from a
 * healthy one, which is how the missing pump and providers went unnoticed. */
extern const char *PcodeVm_FaultText(int fault);   /* vm.c; not in vm.h */
static void ent_log_script_summary(void)
{
    const WorldStats *st = World_Stats(&g_world);
    sub_line_t l;
    int slot, routines = 0, i;

    if (!g_world_up || st == NULL)
        return;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++)
        if (Entity_IsLive(&g_entity_pool, slot) &&
            Entity_GetInt(Entity_At(&g_entity_pool, slot), 0x60u / 4u) > 0)
            routines++;
    sub_line(&l);
    sub_put(&l, "SCRIPTS: live=");       sub_put_ulong(&l, EntityPool_LiveCount(&g_entity_pool));
    sub_put(&l, " with-routine=");       sub_put_ulong(&l, (unsigned long)routines);
    sub_put(&l, " runs=");               sub_put_ulong(&l, st->runs);
    sub_put(&l, " thinks=");             sub_put_ulong(&l, g_world.msg.thinks);
    sub_put(&l, " messages=");           sub_put_ulong(&l, g_world.msg.delivered);
    sub_put(&l, "/");                    sub_put_ulong(&l, g_world.msg.posted);
    sub_put(&l, " dropped=");            sub_put_ulong(&l, g_world.msg.dropped);
    sub_put(&l, " nodelay=");            sub_put_ulong(&l, g_world.msg.noDelay);
    sub_put(&l, " faults=");             sub_put_ulong(&l, st->faults);
    sub_emit(&l);
    for (i = 0; i < 8 && st->faultAtCount[i] != 0u; i++) {
        const char *where = "?";
        uint32_t    best = 0u, r;
        for (r = 0; g_scripts_rpc != NULL && r < g_scripts_rpc->routineCount; r++) {
            uint32_t a = g_scripts_rpc->routines[r].codeAddr;
            if (a <= st->faultAt[i] && a > best) { best = a; where = g_scripts_rpc->routines[r].name; }
        }
        sub_line(&l);
        sub_put(&l, "SCRIPTS:   at ");
        sub_put(&l, where);
        sub_put(&l, "+");
        sub_put_ulong(&l, st->faultAt[i] - best);
        sub_put(&l, " x");
        sub_put_ulong(&l, st->faultAtCount[i]);
        sub_emit(&l);
    }
    for (i = 0; i < 32; i++) {
        if (st->faultByCode[i] == 0u)
            continue;
        sub_line(&l);
        sub_put(&l, "SCRIPTS:   fault ");
        sub_put(&l, i == 31 ? "driver" : PcodeVm_FaultText(i));
        sub_put(&l, " x");
        sub_put_ulong(&l, st->faultByCode[i]);
        sub_emit(&l);
    }
}

void PC_Shutdown(void)
{
    ent_log_script_summary();              /* needs the object: before it is freed */
    Hud_Icons_Connect(NULL, NULL, NULL, NULL);   /* drop the script pointer first */
    PcodePrims_SetUnregisteredObserver(NULL);
    PcodeVm_FaultProbe = NULL;
    pc_unregistered_reset();
    if (g_scripts_rpc != NULL) {
        if (g_world_up)
            World_SetObject(&g_world, NULL);
        Object_Free(g_scripts_rpc);
        g_scripts_rpc = NULL;
    }
    if (g_scripts_blob != NULL) {
        Resource_Free(g_scripts_blob);
        g_scripts_blob = NULL;
    }
}

/* --- entity tick driver accessors (see engine_subsystems.h) -------------- */

const struct PcodeObject *Engine_Scripts(void) { return g_scripts_rpc; }
struct World *Engine_World(void)
{
    return g_world_up ? &g_world : NULL;
}

ClactorsArray *Engine_Clactors(void)
{
    return &g_clactors;
}

void Engine_SyncClactors(void)
{
    Clactors_SyncAll(&g_clactors, &g_entity_pool);
}

struct EntityPool *Engine_EntityPool(void)
{
    return g_world_up ? &g_entity_pool : NULL;
}

/* The player entity: the port has no P_ConsolePlayer index yet, so the player
 * spawned at the map's startspot (Engine_SpawnPlayerEntity) is designated by its
 * slot. The slot is revalidated on demand; a destroyed player is not silently
 * replaced by whatever entity reuses the slot. */
static int g_player_slot = -1;

/* Player-record seam for the pcode handicap/assassin prims: the player at this machine is at
 * g_player_slot, also before he has a record; the others are in the table. */
static int engine_player_index(void *user, int entityIndex)
{
    int i;

    (void)user;
    if (g_player_slot >= 0 && entityIndex == g_player_slot)
        return EnginePlayers_Local();
    i = World_PlayerForEntity(EnginePlayers_Table(), entityIndex);
    return i == EnginePlayers_Local() ? -1 : i;         /* what he was before has gone */
}

static int engine_handicap(void *user, int playerIndex)
{
    (void)user;
    return EnginePlayers_Handicap(playerIndex);
}

int Engine_FindPlayerSlot(void)
{
    if (!g_world_up) {
        g_player_slot = -1;
        return -1;
    }
    if (g_player_slot >= 0 && Entity_IsLive(&g_entity_pool, g_player_slot))
        return g_player_slot;
    g_player_slot = -1;
    return -1;
}

/*
 * The player entity. Startspot actors do not become entities in
 * Entity_World_Spawn (entity.c records them for the engine's start-spot table);
 * the retail player is created by the level's spawn path. The port has no
 * P_ConsolePlayer/spawn-script path yet, so create the local player at a valid
 * single-player startspot: `fromlevel=start` and not `netgame=nosingle`
 * (COMPANY: STARTSPOT06), preferring STARTSPOT06, then the first valid spot,
 * then the first startspot as a last resort. This is a port convention, not a
 * claim about the retail spawn service.
 */
static int Engine_SpawnPlayerEntity(void)
{
    WorldStartSpot spot;

    if (!g_world_up || g_map == NULL)
        return -1;
    if (World_PickStartSpot(&spot) == 0)
        PAL_Log("PLAYER: map has no usable start spot: using the origin");
    return Engine_SpawnPlayerActor(&spot, EnginePlayers_Local());
}

int Engine_SpawnPlayerActor(const WorldStartSpot *at, int player)
{
    const WorldStartSpot spot = *at;
    int                  slot;

    if (!g_world_up || g_map == NULL)
        return -1;
    slot = Entity_Spawn(&g_entity_pool, spot.x, spot.y, spot.z, spot.yaw, 0.0f, 0.0f);
    if (slot < 0) {
        PAL_Log("PLAYER: could not spawn the player entity");
        return -1;
    }
    if (player == EnginePlayers_Local())
        g_player_slot = slot;

    {
        Entity  *pe = Entity_At(&g_entity_pool, slot);
        uint32_t flags;
        uint32_t pcsav;
        int      rc;

        if (pe != NULL) {
            flags = Entity_GetRaw(pe, ENTITY_O_FLAGS / 4u);
            flags |= 0x04000000u;
            Entity_SetRaw(pe, ENTITY_O_FLAGS / 4u, flags);
            Entity_SetInt(pe, ENTITY_O_SPAWNER / 4u, -1 - player);
        }
        if (player == EnginePlayers_Local())
            EnginePlayers_OnPlayerSpawned(slot);        /* and joins him, the first time */
        else
            EnginePlayers_OnSpawned(player, slot);
        rc = World_RunService(&g_world, slot, "player_spawn");
        if (pe != NULL) {
            flags = Entity_GetRaw(pe, ENTITY_O_FLAGS / 4u);
            flags &= ~0x00000004u;
            flags |= 0x000000a0u;
            Entity_SetRaw(pe, ENTITY_O_FLAGS / 4u, flags);
            pcsav = Entity_GetRaw(pe, ENTITY_O_PCSAV_FLAG / 4u);
            pcsav |= 0x00004000u;
            Entity_SetRaw(pe, ENTITY_O_PCSAV_FLAG / 4u, pcsav);
            /* PINNED second half (0x47d390, the client's "entered" message): the actor
             * is spawned undrawn (0x20) and frozen, then released. Local play has no
             * such round trip, so both halves happen here. */
            Entity_SetRaw(pe, ENTITY_O_FLAGS / 4u,
                          (Entity_GetRaw(pe, ENTITY_O_FLAGS / 4u) & ~0x000000a0u) | 0x4u);
            Entity_SetRaw(pe, ENTITY_O_PCSAV_FLAG / 4u, pcsav & ~0x00004000u);
            EngineCamera_Spawn(slot);
            Clactors_SyncEntity(&g_clactors, pe, slot);
        }
        {
            sub_line_t l;
            sub_line(&l);
            sub_put(&l, "PLAYER: player_spawn rc=");
            sub_put_long(&l, (long)rc);
            if (pe != NULL) {
                sub_put(&l, " health=");
                sub_put_long(&l, (long)Entity_Health(pe));
                sub_put(&l, " routine=");
                sub_put_long(&l, (long)Entity_GetInt(pe, 0x60u / 4u));
                sub_put(&l, " r=");
                sub_put_long(&l, (long)Entity_GetFloat(pe, 0xdcu / 4u));
                sub_put(&l, " h=");
                sub_put_long(&l, (long)Entity_GetFloat(pe, 0xe0u / 4u));
            }
            sub_emit(&l);
        }
    }
    {
        sub_line_t l;
        sub_line(&l);
        sub_put(&l, "PLAYER: spawned slot ");
        sub_put_ulong(&l, (unsigned long)slot);
        sub_put(&l, " at ");
        sub_put_long(&l, (long)spot.x);
        sub_put(&l, ",");
        sub_put_long(&l, (long)spot.y);
        sub_put(&l, ",");
        sub_put_long(&l, (long)spot.z);
        sub_emit(&l);
    }
    return slot;
}

int Engine_PlayerSlot(void)
{
    return g_player_slot;
}

/* The live player STATINFO snapshot (FUN_0047b850 mapping). Static storage; the
 * HUD reads it through Engine_StatState after Engine_UpdateStatState refreshes
 * it each frame. g_stat_populated records whether the last refresh saw a live
 * player, so an unpopulated snapshot (no world / dead player) drives the HUD's
 * Hud_FromPlayer fallback instead of a stale frame. */
static NetStatState g_stat_state;
static int          g_stat_populated;

void Engine_UpdateStatState(void)
{
    EntityPool *pool = Engine_EntityPool();
    int         slot = Engine_FindPlayerSlot();

    if (EngineNet_Joined()) {           /* what he has is known at the host */
        g_stat_populated = EngineNet_Stat() != NULL;
        if (g_stat_populated)
            g_stat_state = *EngineNet_Stat();
        Hud_Icons_SetStat(g_stat_populated ? &g_stat_state : NULL);
        return;
    }
    if (pool != NULL && slot >= 0 && Entity_IsLive(pool, slot)) {
        if (g_net_up) {
            SizeBuf     sb;
            NetStatState next;
            Msg_Init(&sb, g_net_send_buf, (int)sizeof g_net_send_buf);
            next = g_net_prev;
            if (NetStat_WriteDelta(&sb, &next, pool, slot) > 0 &&
                NetLive_Send(&g_net_live, &sb, 1) > 0)
                g_net_prev = next;      /* commit only after a successful send */
            (void)NetLive_Pump(&g_net_live, 0);
            if (g_net_live.dispatch.lastType == 0x27)
                g_net_stat_seen = 1;
            (void)NetEffects_Drain(&g_net_effects, &g_net_live.dispatch);
            /* WELCOME/PLAYERINFO carry the per-player team as the 3rd RL (B).
             * Feed the HUD team table here; the net seam delivers notification
             * only, so the owning drain supplies the arrays. */
            if (g_net_live.dispatch.welcomeSeen) {
                int i, n = g_net_live.dispatch.welcomeCount;
                if (n > NET_DISPATCH_MAX_PLAYERS) n = NET_DISPATCH_MAX_PLAYERS;
                for (i = 0; i < n; i++)
                    (void)Hud_Effects_SetPlayerTeam(
                        g_net_live.dispatch.welcomeId[i],
                        (int)g_net_live.dispatch.welcomeB[i]);
            }
            if (g_net_live.dispatch.playerInfoSeen) {
                int i, n = g_net_live.dispatch.playerInfoCount;
                if (n > NET_DISPATCH_MAX_PLAYERS) n = NET_DISPATCH_MAX_PLAYERS;
                for (i = 0; i < n; i++)
                    (void)Hud_Effects_SetPlayerTeam(
                        g_net_live.dispatch.playerInfoId[i],
                        (int)g_net_live.dispatch.playerInfoB[i]);
            }
            if (g_net_stat_seen) {
                g_stat_state = g_net_live.dispatch.stat;
            } else {
                /* UDP with no returning peer: the loopback stat self-delivery is
                 * absent, so use the direct snapshot until a STATINFO arrives. */
                NetStat_SnapshotFromPlayer(&g_stat_state, pool, slot);
            }
            g_stat_populated = 1;
            Hud_Icons_SetStat(&g_stat_state);   /* refresh the drawer's latched ptr */
        } else {
            NetStat_SnapshotFromPlayer(&g_stat_state, pool, slot);
            g_stat_populated = 1;
            Hud_Icons_SetStat(&g_stat_state);
        }
    } else {
        NetStat_Init(&g_stat_state);
        g_stat_populated = 0;
        Hud_Icons_SetStat(NULL);
    }
}

const NetStatState *Engine_StatState(void)
{
    return g_stat_populated ? &g_stat_state : NULL;
}

/* The live particle pool (render lane), or NULL before ENT_Init / after
 * ENT_Shutdown. Borrowed; the engine owns the storage. The render phase thinks
 * and draws it; the §7 net drain spawns into it via engine_particle_event. */
struct Ren_ParticlePool *Engine_Particles(void)
{
    return g_particles_up ? &g_particles : NULL;
}

/* The level being played and the one the player came from (retail 0x6c15c8 and
 * 0x6c16c8); the start-spot filter keys on the pair. */

/*
 * Console variables the scripts read as naturals, with retail's registered
 * defaults (raw float operands of the 0x42f910 calls): rules at 0x47d4e0, actor
 * physics at 0x401170, input speeds at decomp:49847-49851, CameraTilt at 112812.
 */
static void engine_register_rule_cvars(void)
{
    static const struct { const char *name; float def, lo, hi; } v[] = {
        { "rule_netgame", 0, 0, 256 },        { "rule_monsters", 0, 0, 1 },
        { "rule_friendlyfire", 1, 0, 1 },     { "rule_respawn", 1, 0, 1 },
        { "rule_crystal_respawn", 1, 0, 1 },  { "rule_inv_limit", 0, 0, 1 },
        { "rule_auto_handicap", 0, 0, 1 },    { "rule_extra_shiny", 0, 0, 1 },
        { "rule_vehicles", 1, 0, 1 },         { "rule_transitions", 0, 0, 1 },
        { "rule_never_discard", 0, 0, 1 },    { "rule_teammode", 0, 0, 16 },
        { "rule_timelimit", 0, 0, 1e6f },     { "rule_scorelimit", 0, 0, 1e6f },
        { "rule_gameflags", 0, 0, 1e9f },     { "rule_maxplayers", 8, 1, 32 },
        { "a_friction", 6.5f, 0, 1e6f },      { "a_momentummin", 12, 0, 1e6f },
        { "a_momentummax", 300, 0, 1e6f },    { "a_gravity", 2400, -1e6f, 1e6f },
        { "a_lowgravity", 1200, -1e6f, 1e6f },{ "a_jumpheight", 600, 0, 1e6f },
        { "a_acceleration", 10, 0, 1e6f },    { "CameraTilt", 25, 0, 25 },
        { "in_ForwardSpeed", 100, 0, 1e4f },  { "in_SideSpeed", 100, 0, 1e4f },
        { "in_TurnSpeed", 160, 0, 1e4f },     { "in_VerticalSpeed", 80, 0, 1e4f },
        { "in_SpeedModifier", 3, 0, 100 },
    };
    size_t i;
    for (i = 0; i < sizeof v / sizeof v[0]; i++)
        if (Console_FindVariable(v[i].name) == NULL)
            (void)Console_AddVariable(v[i].name, v[i].def, v[i].lo, v[i].hi, 0, NULL, NULL);
}

/* A natural IS a console variable in retail (one storage). The port has two, so:
 * the console wins when it changed since the last sync, otherwise a script's write
 * is carried back to the console. Engine-fed naturals (AMsg*, times) have no
 * console twin and are skipped. */
static float g_nat_shadow[PC_NATS_MAX];
static uint8_t g_nat_seen[PC_NATS_MAX];

static void engine_sync_naturals(void)
{
    static int          cvars;          /* how many variables there were to find twins among */
    static ConsoleCvar *twin[PC_NATS_MAX];
    static int          at[PC_NATS_MAX];       /* where the world has it */
    static const void  *object;                /* in these scripts */
    uint32_t i;

    if (g_scripts_rpc == NULL)
        return;
    if (g_scripts_new || cvars != Console_CvarCount() || object != (const void *)g_world.object) {
        g_scripts_new = 0;
        object = (const void *)g_world.object;
        cvars = Console_CvarCount();
        for (i = 0; i < PC_NATS_MAX; i++) {
            twin[i] = i < g_scripts_rpc->natCount
                          ? Console_FindVariable(g_scripts_rpc->nats[i].name) : NULL;
            at[i] = twin[i] != NULL ? World_NaturalAt(&g_world, g_scripts_rpc->nats[i].name) : -1;
        }
    }
    for (i = 0; i < g_scripts_rpc->natCount && i < PC_NATS_MAX; i++) {
        ConsoleCvar *c = twin[i];
        float        con, vm;

        if (c == NULL || Console_CvarIsString(c))
            continue;
        con = Console_CvarValue(c);
        if (!g_nat_seen[i] || con != g_nat_shadow[i]) {
            (void)World_StoreNatural(&g_world, at[i], con);
        } else if (World_LoadNatural(&g_world, at[i], &vm) && vm != con) {
            (void)Console_SetFloat(c, vm);
            con = Console_CvarValue(c);
        }
        g_nat_shadow[i] = con;
        g_nat_seen[i] = 1;
    }
}

/* To be called when the scripts of a frame have run. PlayerControl scales p_CmdForward in
 * place (backward is 0.75 of forward: 0x79d8, I_DPNF 1d). Retail's scripts write the
 * console variable itself, and 0x44d930 loads it afresh before every PlayerThink. Unless
 * the write reaches the port's console here, the next frame's identical command looks
 * unchanged, is not passed on, and gets scaled a second time. */
void Engine_ShareNaturals(void) { engine_sync_naturals(); }

/* All of them, for a machine on which no level was spawned: who has joined a network game. */
void Engine_ReadyNaturals(void)
{
    engine_register_rule_cvars();
    engine_sync_naturals();
}

/* Publish the player's command block and designate the actor whose PlayerThink the
 * next World_Tick runs (World_BeginFrame, retail SV_RunServerThink 0x44d930). */
void Engine_RunPlayerThink(float dt)
{
    int          slot = Engine_FindPlayerSlot(), aim = Input_TakeAim();
    ConsoleCvar *up = Console_FindVariable("p_CmdVertical");

    /* 0x43d520: crouch and stand, and the pitch of the player's actor. */
    if (up != NULL)
        (void)Console_SetFloat(up, Input_Vertical() * Console_GetFloat("in_VerticalSpeed", 80.0f));
    if (aim != INPUT_AIM_NONE && Entity_IsLive(&g_entity_pool, slot))
        Entity_SetFloat(Entity_At(&g_entity_pool, slot), 0xa8u / 4u,
                        aim == INPUT_AIM_UP ? 0.78539819f : aim == INPUT_AIM_DOWN ? -0.78539819f : 0.0f);
    engine_sync_naturals();
    (void)dt;
    (void)World_SetNatural(&g_world, "actorsInUse",
                           (float)EntityPool_LiveCount(&g_entity_pool));
    /* Slot 0 is as good as any: the allocator wraps round to it (0x401460), and a level one
     * comes back to is full enough for that. */
    g_world.playerSlot = g_scripts_rpc != NULL ? slot : -1;
    g_world.playersThink = g_scripts_rpc != NULL && EnginePlayers_Others() ? EnginePlayers_Think : NULL;
}

/* Everything bound to the CURRENT map: script spawn/key-value providers and mover
 * physics. Installed before the actors spawn, because their constructors already
 * read key-values, link into the grids and trace. */
static void engine_hook_level(void)
{
    PhysParams pp;

    World_InstallScriptSpawn(&g_world, g_map, &g_entity_pool);
    Phys_DefaultParams(&pp);
    if (World_SetMotion(&g_world, g_map, &pp) != WORLD_OK)
        PAL_Log("WORLD: collision grids unavailable; movers will not collide");
    /* Brush ownership, animation, actor grid, effects; then sight/trace queries over
     * the same grids. Both must exist before the constructors run. */
    if (WorldEffects_Install(&g_world, g_map, &g_entity_pool, &g_particles) == 0) {
        World_SetPolyClaim(WorldEffects_InitPolyobj);
        World_SetDestroyHook(WorldEffects_OnDestroy);
        Scene_SetFaceMerge(WorldEffects_MergePolyFaces);
        Scene_SetBrushFaces(WorldEffects_PolyFaces);
        g_world.animate = WorldEffects_AdvanceAnimation;
        Scene_UseEntityCursors(1);
    } else {
        PAL_Log("WORLD: effects provider unavailable; doors and animation are inert");
    }
    (void)WorldQuery_Install(&g_world, g_map, &g_entity_pool);
}

static void engine_unhook_level(void)
{
    WorldQuery_Uninstall();
    World_SetPolyClaim(NULL);
    World_SetDestroyHook(NULL);
    Scene_SetFaceMerge(NULL);
    Scene_SetBrushFaces(NULL);
    g_world.animate = NULL;
    WorldEffects_Uninstall();          /* restores the map's own arrays: before Map_Free */
    World_InstallScriptSpawn(NULL, NULL, NULL);
}

int Engine_SpawnWorldEntities(void)
{
    WorldLevelStats lv;
    int             spawned;

    /* Spawning is engine-owned; a missing SCRIPTS.RPC is non-fatal (PC_Init).
     * Binding each actortype simply fails without the object, but entities and
     * the player are still created. */
    if (!g_world_up || g_map == NULL)
        return 0;

    engine_register_rule_cvars();
    engine_sync_naturals();
    engine_hook_level();
    EngineRules_LevelStarts(&g_world);
    if (g_scripts_rpc != NULL) {
        /* Retail level start: pre services, each actor created and constructed in
         * map order, post services (world_level.h). */
        spawned = World_SpawnLevel(&g_world, g_map, &g_entity_pool, g_level_name,
                                   g_from_level, &lv);
        {
            sub_line_t l;
            sub_line(&l);
            sub_put(&l, "LEVEL: ");           sub_put(&l, g_level_name);
            sub_put(&l, " from '");           sub_put(&l, g_from_level);
            sub_put(&l, "' spawned=");        sub_put_long(&l, lv.spawned);
            sub_put(&l, " filtered=");        sub_put_long(&l, lv.filtered);
            sub_put(&l, " startspots=");      sub_put_long(&l, lv.startSpots);
            sub_put(&l, " services=");        sub_put_long(&l, lv.services);
            sub_put(&l, " missing=");         sub_put_long(&l, lv.missingService);
            sub_put(&l, " nofree=");          sub_put_long(&l, lv.spawnFailed);
            sub_emit(&l);
        }
    } else {
        /* No script object: still create the actors so the world renders. */
        spawned = Entity_World_Spawn(&g_entity_pool, g_map, NULL);
    }
    if (spawned < 0)
        return 0;

    /* Designate the player the follow camera tracks and the input seam drives:
     * a script-spawned entity at the start if one exists, else the port's own
     * startspot player. */
    if (Engine_FindPlayerSlot() < 0)
        (void)Engine_SpawnPlayerEntity();
    Engine_LevelStarted();
    return spawned;
}

const char *Engine_LevelName(void) { return g_level_name; }
const char *Engine_FromLevel(void) { return g_from_level; }
void Engine_SetFromLevel(const char *name)
{
    size_t n = 0;
    for (; name != NULL && name[n] != '\0' && n + 1 < sizeof g_from_level; n++)
        g_from_level[n] = name[n];
    g_from_level[n] = '\0';
}

/*
 * Replace the loaded map and leave an EMPTY world on it (no actors, no player, clock
 * kept). `level` is a bare name; the pack member is MAPS\<level>.VBM. The caller then
 * spawns or restores the level. On failure the old map is already gone (both do not
 * fit the zone together), so the caller must load another or quit; returns 0.
 */
int Engine_SwapMap(const char *level)
{
    char       path[64];
    size_t     n = 0, i;
    const char *pre = "MAPS\\", *suf = ".VBM";

    if (!g_world_up || level == NULL || level[0] == '\0')
        return 0;
    for (i = 0; pre[i] != '\0'; i++) path[n++] = pre[i];
    for (i = 0; level[i] != '\0' && n + 5 < sizeof path; i++) path[n++] = level[i];
    for (i = 0; suf[i] != '\0'; i++) path[n++] = suf[i];
    path[n] = '\0';

    MAP_Shutdown();
    World_DisableMotion(&g_world);
    EntityPool_Init(&g_entity_pool);
    EntityPool_SetEventCallbacks(&g_entity_pool, engine_entity_born,
                                 engine_entity_gone, &g_clactors);
    g_entity_pool.reclaim = engine_destroy_entity;
    Clactors_Init(&g_clactors);
    Ren_ParticleInit(&g_particles);
    World_ResetMessages(&g_world);
    g_player_slot = -1;

    g_map = Map_Load(path);
    g_mapSerial++;
    if (g_map == NULL) {
        PAL_Log("MAP: level change failed to load the map");
        return 0;
    }
    World_LevelNameFromPath(path, g_level_name);
    engine_hook_level();
    return 1;
}

/* Designate the player's actor after a level change re-created it. */
void Engine_SetPlayerSlot(int slot) { g_player_slot = slot; }

/* ---- 9. Netcode (MSG_RA/MSG_WA 0x42b6e0-0x42c100) ----------------------- */
int  NET_Init(void)     { return ENGINE_OK; }
void NET_Shutdown(void) { }

/*
 * Engine_NetUseUdp — swap the live NetLive from the local loopback driver onto a
 * real UDP peer driver (net/udp_transport.c). This is the engine-side answer to
 * the retail netdriver swap behind the 18-slot transport vtable (netcode.md §4):
 * the original picked DirectPlay / VCR / loopback drivers at DAT_0052b34c; the
 * port has loopback (default) and UDP (this), and DirectPlay is unavailable on
 * Linux (disclosed port decision, udp_transport.h).
 *
 * It is called once from Engine_Main after Engine_InitSubsystems (so ENT_Init has
 * already wired NetLive to the loopback and AUD_Init has installed the NetEffects
 * provider) and before the frame loop.
 *
 * State handling ("preserve where possible"): the NetDispatch (welcome/stat/
 * entity state the HUD and NetEffects read) and the NetLive send/recv buffers are
 * left untouched — only the transport pointer and the endpoints change, then
 * NetLive_Reset clears the transport-specific sequence/ack counters (a new
 * transport is a new sequence space). Because this runs before any frame, that
 * state is empty anyway; the reset makes the swap safe if it is ever called after
 * traffic. NetEffects is untouched: it reads g_net_live.dispatch, which survives.
 *
 * Failure is non-destructive: if the socket cannot be opened/bound or the peer
 * string is rejected, the loopback transport stays wired and the function returns
 * 0 — the engine boots and frames-exit 0 exactly as without --netudp.
 */
int Engine_NetUseUdp(int localPort, const char *peerHost, int peerPort)
{
    NetTransport *t;
    sub_line_t    l;
    int           have_peer;

    if (!g_net_up) {
        PAL_Log("NET: live net path not up; --netudp ignored (loopback unavailable)");
        return 0;
    }
    if (g_net_udp_up) {
        PAL_Log("NET: --netudp already applied; ignoring repeat");
        return 1;
    }
    if (localPort < 0 || localPort > 65535) {
        PAL_Log("NET: --netudp local port out of range; keeping loopback");
        return 0;
    }

    t = NetUdp_Init(&g_net_udp, localPort);
    if (t == NULL) {
        sub_line(&l);
        sub_put(&l, "NET: UDP socket could not be opened/bound on port ");
        sub_put_long(&l, (long)localPort);
        sub_put(&l, "; keeping loopback");
        sub_emit(&l);
        return 0;
    }

    /* Register the peer (if any) so NetLive_Send(to=NET_UDP_PEER_SLOT) reaches
     * it. An empty/absent peer is allowed: the socket is up, sends to the empty
     * slot fail harmlessly, and receives stay empty — the no-peer boot case. */
    have_peer = (peerHost != NULL && peerHost[0] != '\0' &&
                 peerPort > 0 && peerPort <= 65535);
    if (have_peer &&
        NetUdp_AddPeer(&g_net_udp, NET_UDP_PEER_SLOT, peerHost, peerPort) < 0) {
        sub_line(&l);
        sub_put(&l, "NET: UDP peer '");
        sub_put(&l, peerHost);
        sub_put(&l, "' rejected; keeping loopback");
        sub_emit(&l);
        NetUdp_Destroy(&g_net_udp);
        return 0;
    }

    /* Re-point NetLive at the UDP transport, preserving dispatch + buffers. */
    g_net_live.transport = t;
    g_net_live.from = NetUdp_LocalPlayer(&g_net_udp);   /* local id (1) */
    g_net_live.to   = NET_UDP_PEER_SLOT;                /* outbound peer slot */
    NetLive_Reset(&g_net_live);                         /* fresh seq/ack space */
    g_net_udp_up = 1;

    /* Nothing references the loopback now; close it. */
    NetLoopback_Destroy(&g_net_loop);

    sub_line(&l);
    sub_put(&l, "NET: UDP transport active, local port ");
    sub_put_long(&l, (long)NetUdp_LocalPort(&g_net_udp));
    if (have_peer) {
        sub_put(&l, " peer ");
        sub_put(&l, peerHost);
        sub_put(&l, ":");
        sub_put_long(&l, (long)peerPort);
    } else {
        sub_put(&l, " (no peer; sends idle until a peer is reachable)");
    }
    sub_emit(&l);
    return 1;
}

/* ---- 10. Audio (DS_Init 0x4a5700, MID_Init 0x4a7b30, CD_Init 0x4a19a0) -- */
/*
 * The mixer (audio/audio.c) and the entity-routed provider (audio/engine_audio.c)
 * are this subsystem. SND_Play's actor-based effect path is pcode -> sound prim
 * -> provider -> Audio_*; the provider only becomes reachable here, after ENT
 * (7) has created the pool and PC (8) has bound the scripts. A missing audio
 * device is not a boot failure: the PAL stays headless and the provider is
 * inert, matching the platform boundary's headless-safe rule.
 */
int AUD_Init(void)
{
    int audio_ok;

    /* Combine the audio lane's sound provider with the HUD lane's §7 text /
     * transition / newlevel provider into the single consumer NetEffects_Drain
     * uses (net_effects.h: one provider per NetEffects). Installed before the
     * audio-failure early return so the non-sound effects are wired even on a
     * headless / no-mixer boot; the sound slots are inert until the mixer is
     * ready (engine-net-effects.md F1: early install is safe because the
     * provider is only invoked post-init from the frame-loop drain). */
    Hud_Effects_CombineProvider(&EngineAudio_NetEffectsProvider, &g_fx_provider);
    /* Chain the engine's deterministic particle spawn onto the combined
     * provider's particle slot: the HUD's fx_particle only stores the request,
     * so the engine wraps it to also spawn the reproducible dispatcher cases
     * into g_particles (engine_particle_event). Set before NetEffects_Init so the
     * drain reads the wrapped callback. */
    g_hud_particle_cb = g_fx_provider.particle;
    g_fx_provider.particle = engine_particle_event;
    NetEffects_Init(&g_net_effects, &g_fx_provider, NULL);

    audio_ok = (EngineAudio_Init() == 0);
    if (!audio_ok)
        return ENGINE_OK;
    EngineAudio_SetEntityPool(Engine_EntityPool());
    PcodePrims_SetSoundProvider(engine_sound, NULL);
    PAL_Log("AUD: mixer up (11025 Hz, 31 voices), entity sound provider wired");
    return ENGINE_OK;
}
void AUD_Shutdown(void)
{
    PcodePrims_SetSoundProvider(NULL, NULL);
    NetEffects_Init(&g_net_effects, NULL, NULL);
    Hud_Effects_Reset();
    EngineAudio_Shutdown();
}

/* ---- 11. Console, config, parsers (CON_*, KV_/SC_/PC_) ------------------ */
static ConsoleCvar *cv_snd_active;
static ConsoleCvar *cv_forwardspeed;
static ConsoleCvar *cv_sidespeed;

static void con_print_bridge(const char *line, void *user)
{
    char   buf[CON_STRING_MAX + 8];
    size_t n = strlen(line);
    (void)user;
    ConsoleUI_Write(line);           /* the in-game console output ring */
    if (n > 0 && line[n - 1] == '\n')
        n--;
    if (n >= sizeof(buf))
        n = sizeof(buf) - 1;
    memcpy(buf, line, n);
    buf[n] = '\0';
    PAL_Log(buf);
}

static void con_cb_snd_active(ConsoleCvar *v, void *user)
{
    (void)user;
    EngineAudio_SetActive(Console_CvarValue(v) != 0.0f);
}

static void con_cb_snd_pow(ConsoleCvar *v, void *user)
{
    (void)user;
    EngineAudio_SetSoundPower(Console_CvarValue(v));
}

/* 1 (default) reads 16-bit WAVs as such, 0 as retail's 8-bit loader (audio.h). */
static void con_cb_snd_wav16(ConsoleCvar *v, void *user)
{
    (void)user;
    Audio_SetWav16(Console_CvarValue(v) != 0.0f);
}

static void con_apply_speeds(void)
{
    Input_SetMoveSpeeds(cv_forwardspeed != NULL ? Console_CvarValue(cv_forwardspeed) : 200.0f,
                        cv_sidespeed != NULL ? Console_CvarValue(cv_sidespeed) : 200.0f);
}

static void con_cb_forward(ConsoleCvar *v, void *user)
{
    (void)v; (void)user;
    con_apply_speeds();
}

static void con_cb_side(ConsoleCvar *v, void *user)
{
    (void)v; (void)user;
    con_apply_speeds();
}

/* exec file reader: the console lane owns the loader, the engine owns I/O.
 * Search order follows the retail config path: mounted resources first, then the
 * current directory, then the game directory TC/ (TNP.CFG ships on disk there).
 * A file larger than the bounded loader buffer is rejected rather than silently
 * truncated. */
static int exec_read_disk_exact(const char *path, char *out, size_t cap)
{
    pal_file f = PAL_FILE_NONE;
    size_t   size = 0, n;

    if (PAL_FS_Open(path, &f, &size) != PAL_OK || f == PAL_FILE_NONE)
        return -1;
    if (size > cap - 1) {
        PAL_FS_Close(f);
        return -1;                        /* would truncate: refuse */
    }
    n = PAL_FS_Read(f, out, cap - 1);
    PAL_FS_Close(f);
    if (n > cap - 1)
        n = cap - 1;
    out[n] = '\0';
    return (int)n;
}

/* The retail game shipped on a case-insensitive filesystem; the port's disk
 * fallback emulates that for config files by also trying an upper-cased path
 * (retail config names are upper-case: TC/TNP.CFG). */
static int exec_read_disk(const char *path, char *out, size_t cap)
{
    char upper[CON_STRING_MAX + 8];
    size_t i;
    int    n;

    n = exec_read_disk_exact(path, out, cap);
    if (n >= 0)
        return n;
    for (i = 0; path[i] != '\0' && i + 1 < sizeof(upper); i++) {
        char c = path[i];
        upper[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    upper[i] = '\0';
    return exec_read_disk_exact(upper, out, cap);
}

static int engine_exec_reader(const char *path, char *out, size_t cap, void *user)
{
    void         *buf = NULL;
    size_t        size = 0;
    resource_result rr;
    int           n;
    char          gamepath[CON_STRING_MAX + 8];

    (void)user;
    if (path == NULL || out == NULL || cap < 2)
        return -1;

    rr = Resource_LoadFile(path, &buf, &size);
    if (rr == RESOURCE_OK && buf != NULL) {
        if (size > cap - 1) {
            Resource_Free(buf);
            return -1;                    /* refuse silent truncation */
        }
        memcpy(out, buf, size);
        out[size] = '\0';
        Resource_Free(buf);
        return (int)size;
    }

    n = exec_read_disk(path, out, cap);
    if (n >= 0)
        return n;
    snprintf(gamepath, sizeof(gamepath), "TC/%s", path);
    return exec_read_disk(gamepath, out, cap);
}

static void con_cmd_quit(int argc, char **argv)
{
    (void)argc; (void)argv;
    Engine_RequestQuit();
}

static void con_cmd_menu(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (Menu_IsOpen())
        Menu_Close();
    else
        Menu_Open();
}

/* Retail registers `sb_toggle1` -> FUN_0041d9b0 in SB_LoadGraphics
 * (tnp_decompiled.c:25288); it flips the weaplist visibility (DAT_00525668) and
 * OVL_MoveTo's the overlay on/off. The port has no statbar OVL system, so the
 * command drives the HUD lane's modelled visibility flag (Hud_ToggleWeaplist),
 * which Hud_Draw consults via the Hud_WeaplistDrawer seam. */
static void con_cmd_sb_toggle1(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (!Engine_SecondList(0))
        Hud_ToggleWeaplist();
}

/* The item list, sb_toggle1's sibling. */
static void con_cmd_sb_toggle2(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (!Engine_SecondList(1))
        Hud_ToggleItemlist();
}

/* ShowScore, 0x418500: 0 shows it, 1 hides it, nothing turns it over; only in a game with others. */
static void con_cmd_showscore(int argc, char **argv)
{
    const int now = Hud_Scores_Shown();

    if (EngineLevel_NetGame() == 0)
        return;
    if (!Engine_SecondScores())
        Hud_Scores_Show(argc < 2 ? !now : argv[1][0] == '0');
}

/* ---- menu, PDD and the keys that belong to neither the game nor the console ---- */

/* The PDD panel into the first panelRows rows of any index-8 buffer (hud_pdd.h). */
int Engine_DrawPdd(uint8_t *fb, int w, int h, int panelRows, float time)
{
    Hud_PddInput in;

    memset(&in, 0, sizeof in);
    in.pdd = EnginePlayers_Pdd();
    in.stat = EngineDemo_Stat() != NULL ? EngineDemo_Stat() : Engine_StatState();
    in.scripts = g_scripts_rpc;
    in.provide = Hud_DefaultGlyphProvider;
    in.level = g_level_name;
    in.choiceCount = EngineLevel_Choices(&in.choices, &in.choice);
    in.time = time;
    in.chat = EngineNet_CanSay();
    in.writing = EngineChat_Line();
    return Hud_PddDraw(fb, w, h, panelRows, &in);
}

static const char *menu_level_title(void)
{
    int n = World_LevelForName(g_level_name);
    return n > 0 ? World_LevelTitle(n) : g_level_name;
}

/*
 * The keys at an exit, 0x420480 (retail's third line says TILDA, which is the console here). PORT DECISION: retail's lines stand still,
 * and there are none where only one way leads out: the game stops and nothing says why. Here the one to press blinks, everywhere, and
 * where the PDD is on another screen it names that console's buttons and says where the way leads.
 */
int Engine_DrawExitHelp(uint8_t *fb, int w, int h)
{
    const int  *levels = NULL;
    int         selected = 0, i;
    const int   count = EngineLevel_Choices(&levels, &selected), pad = Engine_HasSecondScreen();
    const double t = Engine_TotalTime();
    int         n = 0;
    char        where[48] = "";
    const char *help[4] = { where, count > 1 ? "ARROWS to select" : NULL, "ENTER to travel", "ESCAPE to cancel" };

    if (!EngineLevel_Choosing() || Menu_IsOpen() || Menu_Font() == NULL)
        return 0;
    if (pad) {
        snprintf(where, sizeof where, "Leave for %s", count > 0 ? World_LevelTitle(levels[selected]) : "the next level");
        help[1] = count > 1 ? "CIRCLE PAD to select" : NULL;
        help[2] = "Press A or START to go";
        help[3] = "B to stay";
    }
    if (t - floor(t) >= 0.7)
        help[2] = NULL;
    for (i = 0; i < 4; i++)
        if (help[i] != NULL)
            n += Text_Draw(fb, w, h, w / 2 - Text_Measure(help[i], Menu_Font()) / 2,
                           (160 + 10 * i) * h / HUD_VIRT_H, help[i], Menu_Font(), -1);
    return n > 0;
}

/* The status bar, over the PDD while that is open (0x41c1e0: overlays 100..104). */
static int engine_statbar(uint8_t *fb, int w, int h, const Hud_State *st)
{
    int        n = Engine_HasSecondScreen() ? 0 : Engine_DrawPdd(fb, w, h, h * HUD_PDD_H / HUD_VIRT_H, (float)Engine_TotalTime());

    (void)st;
    (void)Engine_DrawExitHelp(fb, w, h);
    /* The centreprint overlay (99) lies under the PDD (100). */
    Hud_Text_SetFont(n > 0 ? NULL : Menu_Font(), -1);
    if (EngineLevel_NetGame() != 0 && !Engine_HasSecondScreen() && !Menu_IsOpen() &&
        (EngineLevel_State() == ENGINE_LEVEL_ENDED || Hud_Scores_Shown()))
        n += Hud_Scores_Draw(fb, w, h, EnginePlayers_Table(), EngineLevel_NetGame(), EnginePlayers_Local(), menu_level_title(), Menu_Font());
    if (!Menu_IsOpen())
        n += EngineChat_Draw(fb, w, h, Menu_Font(), Engine_TotalTime() - floor(Engine_TotalTime()) > 0.5);
    /* A recording has its own player's numbers; there is no other player then. */
    return n + Hud_DrawStatbar(fb, w, h, EngineDemo_Stat() != NULL ? EngineDemo_Stat()
                                                                     : Engine_StatState(), g_scripts_rpc,
                               Hud_DefaultGlyphProvider, NULL);
}

static int menu_slot_text(int slot, char *out, size_t cap)
{
    SaveInfo info;

    if (!Save_Describe(slot, &info))
        return 0;
    snprintf(out, cap, "%s", info.description);
    return 1;
}

static void engine_char(int c)
{
    if (!EngineChat_Char(c))
        Menu_TypeChar(c);
}

/* The remap screen has the keyboard: Escape gives up, y or Enter confirms. */
static void capture_key(pal_key key)
{
    if (key == PAL_KEY_ESCAPE)
        Menu_CaptureCancel();
    else if (Menu_Asking())
        Menu_CaptureAnswer(key == PAL_KEY_Y || key == PAL_KEY_ENTER);
    else if (key != PAL_KEY_BACKQUOTE)
        Menu_CaptureKey(Bind_Canon((int)key));
}

/*
 * PORT DECISION: a console has buttons and no Enter: at an exit and in the menu A goes on and B goes back, as everywhere on it; at an
 * exit START goes on as well. On a keyboard Ctrl goes on at an exit, too, as in retail (0x41edd0). What is pressed in the moment the
 * question comes was meant for the game.
 */
#define ASKED_FIRST 0.5                 /* s */
static pal_key answer_key(pal_key key)
{
    const int pad = Engine_HasSecondScreen(), fire = key == PAL_KEY_LCTRL || key == PAL_KEY_RCTRL;
    const int menu = Menu_IsOpen() && !Menu_Typing() && (!Menu_Capturing() || Menu_Asking());

    if (ConsoleUI_IsOpen() || (!menu && (Menu_IsOpen() || !EngineLevel_Choosing())))
        return key;
    if (!menu && EngineLevel_AskedFor() < ASKED_FIRST && (key < PAL_KEY_F1 || key > PAL_KEY_F12) && (fire || !EngineScript_Active()))
        return PAL_KEY_NONE;            /* (recorded keys were pressed as they are) */
    if (fire && (pad || !menu))
        return PAL_KEY_ENTER;
    if (pad && key == PAL_KEY_SPACE)
        return PAL_KEY_ESCAPE;
    return pad && !menu && key == PAL_KEY_ESCAPE ? PAL_KEY_ENTER : key;
}

/* Keys fixed by the port: Escape for the menu, the PDD's own while it is open, and what
 * the menu and the console need. Everything else does what it is bound to (input/bind.h).
 * Every release is Input's. */
void Engine_HandleKey(pal_key key, int down)
{
    static const struct { pal_key key; Hud_PddKey pdd; } k[] = {
        { PAL_KEY_LBRACKET, PDD_KEY_PREV }, { PAL_KEY_RBRACKET, PDD_KEY_NEXT },
        { PAL_KEY_UP, PDD_KEY_UP }, { PAL_KEY_DOWN, PDD_KEY_DOWN },
        { PAL_KEY_LEFT, PDD_KEY_LEFT }, { PAL_KEY_RIGHT, PDD_KEY_RIGHT },
        { PAL_KEY_ENTER, PDD_KEY_ENTER }, { PAL_KEY_ESCAPE, PDD_KEY_BACK }
    };
    static uint8_t held[PAL_KEY_MAX];
    size_t i;
    int    repeat, game, running;

    if (key <= PAL_KEY_NONE || key >= PAL_KEY_MAX)
        return;
    /* A held key comes again and again (SDL). Only lists, sliders and the backspace want
     * that; anything else acts once per press, whatever it opened or closed meanwhile. */
    repeat = down && held[key];
    held[key] = down != 0;
    if (repeat && key != PAL_KEY_UP && key != PAL_KEY_DOWN && key != PAL_KEY_LEFT &&
        key != PAL_KEY_RIGHT && key != PAL_KEY_BACKSPACE)
        return;
    if (!down) {
        Input_HandleKey(key, 0);
        return;
    }
    if (Engine_FlicKey(key, repeat))    /* 0x43aea0 asks the queue before all others */
        return;
    if (EngineChat_Key(key))            /* a line for the others is being written */
        return;
    key = answer_key(key);
    if (key == PAL_KEY_NONE)
        return;
    game = !Menu_IsOpen() && !ConsoleUI_IsOpen();
    running = EngineLevel_State() == ENGINE_LEVEL_RUNNING;

    if (Menu_Capturing()) {
        if (!repeat)
            capture_key(key);
        return;
    }
    if (Menu_Typing()) {                /* the characters themselves come to engine_char */
        if (key == PAL_KEY_BACKSPACE)
            Menu_TypeChar(8);
        if (key != PAL_KEY_ENTER && key != PAL_KEY_ESCAPE)
            return;
    }
    /* While somebody else is asked at an exit, everybody waits, but not without the menu. */
    if (game && key == PAL_KEY_ESCAPE && EngineLevel_State() == ENGINE_LEVEL_CHOICE && !EngineLevel_Choosing()) {
        Menu_Open();
        return;
    }
    if (game && running) {
        if (key == PAL_KEY_ENTER && EnginePlayers_Pdd()->openSection == PDD_TALK && EngineNet_CanSay()) {
            EngineChat_Open();
            return;
        }
        for (i = 0; i < sizeof k / sizeof k[0]; i++)
            if (k[i].key == key && Hud_PddInputKey(EnginePlayers_Pdd(), Engine_StatState(), k[i].pdd))
                return;
        if (key == PAL_KEY_ESCAPE) {
            Menu_Open();                /* 0x443110 */
            return;
        }
    }
    Input_HandleKey(key, 1);
    if (game && running) {
        if (!repeat)
            Input_RunBinding((int)key);
        return;
    }
    /* At an exit the keys choose, but saving and loading stay possible (F1 to F12), and talking, also over the scores at the end. */
    if (game && ((key >= PAL_KEY_F1 && key <= PAL_KEY_F12) || strcmp(Bind_Get((int)key), "talktoggle") == 0))
        Input_RunBinding((int)key);
    /* A key pressed for the menu or at an exit is not also held in the game behind it. */
    if (!ConsoleUI_IsOpen())
        Input_HandleKey(key, 0);
}

/* ---- commands behind the bindings (retail 0x43b880, 0x43da50) -------------------- */

static void run_binding(const char *command) { Console_StuffCmd(command, 0); }

/* "+forward", "-forward": the first character says which. */
static void con_cmd_action(int argc, char **argv)
{
    int i;

    (void)argc;
    for (i = 0; Input_ActionName(i) != NULL; i++)
        if (EngineLevel_SameName(Input_ActionName(i), argv[0] + 1))
            Input_Latch(i, argv[0][0] == '+');
}

static void con_cmd_looktoggle(int argc, char **argv)
{ (void)argc; (void)argv; (void)Input_ToggleLook(); }

static void con_cmd_aimcenter(int argc, char **argv)
{ (void)argc; (void)argv; Input_AimCenter(); }

static void con_cmd_speedtoggle(int argc, char **argv)          /* 0x43c750 */
{
    (void)argc; (void)argv;
    Hud_Effects_PushCenterprint(Input_ToggleRunLock() ? "AutoRun Activated"
                                                      : "AutoRun Deactivated", 3.0f, 0xfe);
}

static void inventory_key(InventoryKey key)
{
    if (EngineNet_Joined())
        EngineNet_Key(key);
    else
        (void)Inventory_Key(&g_world, Engine_FindPlayerSlot(), key);
}

static void con_cmd_impulse(int argc, char **argv)              /* 0x43c830, 0x43b090 */
{
    int n = 0, i;

    if (argc < 2) {
        PAL_Log("Usage: IMPULSE <n>");
        return;
    }
    for (i = 0; argv[1][i] >= '0' && argv[1][i] <= '9' && n < 100000; i++)
        n = n * 10 + (argv[1][i] - '0');
    if (n >= INVENTORY_PREV_ITEM)
        inventory_key((InventoryKey)n);
    else
        Input_Impulse(n);
}

static const struct { const char *name; InventoryKey key; } k_inventory[] = {
    { "nextweapon", INVENTORY_NEXT_WEAPON }, { "prevweapon", INVENTORY_PREV_WEAPON },
    { "dropweapon", INVENTORY_DROP_WEAPON }, { "nextitem", INVENTORY_NEXT_ITEM },
    { "previtem", INVENTORY_PREV_ITEM },     { "dropitem", INVENTORY_DROP_ITEM },
    { "useitem", INVENTORY_USE_ITEM }
};

static void con_cmd_inventory(int argc, char **argv)
{
    size_t i;

    (void)argc;
    if (EngineLevel_IsFrozen())
        return;
    for (i = 0; i < sizeof k_inventory / sizeof k_inventory[0]; i++)
        if (EngineLevel_SameName(k_inventory[i].name, argv[0]))
            inventory_key(k_inventory[i].key);
}

static void con_cmd_togglepdd(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (EngineLevel_State() == ENGINE_LEVEL_RUNNING)
        (void)Hud_PddInputKey(EnginePlayers_Pdd(), Engine_StatState(), PDD_KEY_TOGGLE);
}

static void con_cmd_size(int argc, char **argv)     /* sizeup, sizedown: index 0 is full */
{
    int i = Scene_ScreenSizeIndex() + (EngineLevel_SameName(argv[0], "sizeup") ? -1 : 1);

    (void)argc;
    if (i >= 0 && i <= 6)
        Scene_SetScreenSize(i);
}

static void con_print2(const char *a, const char *b, const char *c)
{
    char line[160];

    snprintf(line, sizeof line, "%s%s%s", a, b, c);
    PAL_Log(line);
}

static void con_cmd_bind(int argc, char **argv)                 /* 0x43b4d0 */
{
    int slot;

    if (argc < 2) {
        PAL_Log("usage:  BIND <key> <action>  |  BIND LoadAllDefaults  |  BIND LoadRetail");
        return;
    }
    if (EngineLevel_SameName(argv[1], "LoadAllDefaults")) {
        Bind_Defaults(0);
        PAL_Log("Key configuration reset to default");
        return;
    }
    if (EngineLevel_SameName(argv[1], "LoadRetail")) {
        Bind_Retail();
        PAL_Log("Key configuration as in the retail game");
        return;
    }
    slot = Bind_Slot(argv[1]);
    if (slot < 0)
        con_print2("Unknown key \"", argv[1], "\"");
    else if (argc < 3)
        con_print2(argv[1], Bind_Get(slot)[0] != '\0' ? " is bound to " : " is UNBOUND", Bind_Get(slot));
    else if (!Bind_Set(slot, argv[2]))
        con_print2("Key \"", argv[1], "\" cannot be bound");
}

static void con_cmd_unbind(int argc, char **argv)
{
    if (argc < 2)
        PAL_Log("usage:  UNBIND <key>");
    else
        (void)Bind_Set(Bind_Slot(argv[1]), "");
}

static void con_cmd_button(int argc, char **argv)       /* mouse1 <command>, joy1 <command> */
{
    if (argc < 2)
        con_print2(argv[0], Bind_Get(Bind_Slot(argv[0]))[0] != '\0' ? " bound to " : " is unbound",
                   Bind_Get(Bind_Slot(argv[0])));
    else
        (void)Bind_Set(Bind_Slot(argv[0]), argv[1]);
}

static int g_userdef;               /* the settings were read, so they may be written */

/* The Video choices live in the renderer; the rest of the settings are the console's. */
static int settings_save(void)
{
    static const struct { const char *name; int (*now)(void); } video[] = {
        { "vid_screensize", Scene_ScreenSizeIndex }, { "vid_blitoverlays", Scene_BlitOverlayIndex }
    };
    size_t i;

    for (i = 0; i < sizeof video / sizeof video[0]; i++) {
        ConsoleCvar *v = Console_FindVariable(video[i].name);

        if (v != NULL && (int)Console_CvarValue(v) != video[i].now())
            (void)Console_SetFloat(v, (float)video[i].now());
    }
    return Userdef_Save();
}

static void con_cmd_writeconfig(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (g_userdef)
        (void)settings_save();
    else
        PAL_Log("WRITECONFIG: this run did not read the player's settings and leaves them alone");
}

static void con_register_input(void)
{
    static const struct { const char *name; ConsoleCmdFn fn; } c[] = {
        { "bind", con_cmd_bind },               { "unbind", con_cmd_unbind },
        { "impulse", con_cmd_impulse },         { "looktoggle", con_cmd_looktoggle },
        { "speedtoggle", con_cmd_speedtoggle }, { "aimcenter", con_cmd_aimcenter },
        { "sb_togglepdd", con_cmd_togglepdd },  { "sizeup", con_cmd_size },
        { "sizedown", con_cmd_size },           { "writeconfig", con_cmd_writeconfig },
        { "blackandwhite", con_cmd_blackandwhite }
    };
    char   name[24];
    size_t i;
    int    a;

    for (i = 0; i < sizeof c / sizeof c[0]; i++)
        (void)Console_AddCommand(c[i].name, c[i].fn, 0);
    for (i = 0; i < sizeof k_inventory / sizeof k_inventory[0]; i++)
        (void)Console_AddCommand(k_inventory[i].name, con_cmd_inventory, 0);
    for (a = 0; Input_ActionName(a) != NULL; a++) {
        snprintf(name, sizeof name, "+%s", Input_ActionName(a));
        (void)Console_AddCommand(name, con_cmd_action, 0);
        name[0] = '-';
        (void)Console_AddCommand(name, con_cmd_action, 0);
    }
    for (a = 0; a < BIND_SLOTS; a++)
        if (a >= BIND_PAD(0) || a == PAL_KEY_MOUSE1 || a == PAL_KEY_MOUSE2 || a == PAL_KEY_MOUSE3)
            (void)Console_AddCommand(Bind_Name(a), con_cmd_button, 0);
    Input_SetCommandHandler(run_binding);
}

/* ---- options ----------------------------------------------------------------------- */

static void con_cb_input(ConsoleCvar *v, void *user)
{
    InputTuning t;

    (void)v; (void)user;
    t.turnSpeed  = Console_GetFloat("in_TurnSpeed", 160.0f);
    t.mouse      = Console_GetFloat("MOUSE", 1.0f) != 0.0f;
    t.mouseX     = Console_GetFloat("MouseSensitivityX", 0.5f);
    t.mouseY     = Console_GetFloat("MouseSensitivityY", 0.5f);
    t.mouseFlipY = Console_GetFloat("in_FlipMouseY", 1.0f) != 0.0f;
    t.pad        = Console_GetFloat("JOYSTICK", 0.0f) != 0.0f;
    t.padX       = Console_GetFloat("JoySensitivityX", 0.5f);
    t.padY       = Console_GetFloat("JoySensitivityY", 0.5f);
    t.padStrafe  = Console_GetFloat("joyStrafe", 0.0f) != 0.0f;
    t.padFlipX   = Console_GetFloat("in_FlipJoyX", 0.0f) != 0.0f;
    t.padFlipY   = Console_GetFloat("in_FlipJoyY", 1.0f) != 0.0f;
    Input_SetTuning(&t);
}

/* 0x4a7040: hundredths of a decibel on the primary buffer, a natural logarithm that is 0
 * at full and -10000 (silence) at nothing. */
static void con_cb_snd_volume(ConsoleCvar *v, void *user)
{
    float mb = (logf(65535.0f * Console_CvarValue(v) + 1.0f) - 11.0904f) * 901.713f;

    (void)user;
    Audio_SetMaster(Console_CvarValue(v) <= 0.0f ? 0.0f : powf(10.0f, mb / 2000.0f));
}

void Engine_MuteEffects(int on)
{
    if (on)
        Audio_SetMaster(0.0f);
    else
        con_cb_snd_volume(Console_FindVariable("SND_VOLUME"), NULL);
}

static void keys_of(const char *command, char *out, size_t cap)
{
    int slot[3], n = Bind_Find(command, slot, 3), i;

    out[0] = '\0';
    for (i = 0; i < n && i < 3; i++) {
        if (i > 0)
            strncat(out, " ", cap - strlen(out) - 1u);
        strncat(out, Bind_Name(slot[i]), cap - strlen(out) - 1u);
    }
}

static void menu_rebind(const char *command, int slot) { (void)Bind_Remap(command, slot); }
static void menu_rebind_defaults(void)                 { Bind_Defaults(0); }

static void con_cb_screen_size(ConsoleCvar *v, void *user)
{
    (void)user;
    Scene_SetScreenSize((int)Console_CvarValue(v));
}

static void con_cb_blit_overlays(ConsoleCvar *v, void *user)
{
    (void)user;
    Scene_SetBlitOverlays((int)Console_CvarValue(v));
    Ren_Present_PushBlitGate(Scene_BlitOverlayDecision(), PAL_Video_SupportsOverlayBlits());
}

int CON_Init(void)
{
    static const struct { const char *name; float def; } in[] = {
        { "in_ForwardSpeed", 100 }, { "in_SideSpeed", 100 },   { "in_TurnSpeed", 160 },
        { "in_VerticalSpeed", 80 }, { "in_SpeedModifier", 3 }, { "in_FlipMouseY", 1 },
        { "in_FlipJoyX", 0 },       { "in_FlipJoyY", 1 },      { "joyStrafe", 0 }
    };
    const TnpConfig *c = Config_Get();
    size_t           i;

    Console_Init();
    g_scripts_new = 1;                  /* engine_sync_naturals looks for its variables again */
    ConsoleUI_Init();
    Console_SetPrint(con_print_bridge, NULL);
    Input_Init();
    PAL_Input_SetKeyHandler(Engine_HandleKey);
    PAL_Input_SetCharHandler(engine_char);
    PAL_Input_SetMouseHandler(Engine_SecondMouse);
    Input_SetScriptDriven(1);
    if (c->show_window)
        Input_SetGrab(1);            /* relative mouse when a window is shown */

    (void)Console_AddCommand("echo", Console_Echo, 0);
    (void)Console_AddCommand("help", Console_Help, 0);
    (void)Console_AddCommand("quit", con_cmd_quit, 0);
    (void)Console_AddCommand("menu", con_cmd_menu, 0);
    (void)Console_AddCommand("exec", Console_Exec, 0);
    /* Retail: CON_AddCommand("sb_toggle1", FUN_0041d9b0, 0) in SB_LoadGraphics. */
    (void)Console_AddCommand("sb_toggle1", con_cmd_sb_toggle1, 0);
    (void)Console_AddCommand("sb_toggle2", con_cmd_sb_toggle2, 0);
    (void)Console_AddCommand("showscore", con_cmd_showscore, 0);
    Console_SetExecReader(engine_exec_reader, NULL);
    con_register_input();

    cv_snd_active = Console_AddVariable("snd_active", 1.0f, 0.0f, 1.0f,
                                        CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, con_cb_snd_active,
                                        NULL);
    /* Retail does not invoke a cvar's callback at registration (audio-audit
     * H21-style); AUD_Init already set the same default, so the initial value
     * matches until the cvar changes. */
    (void)Console_AddVariable("snd_pow", AUDIO_SND_POW_DEFAULT,
                              ENGINE_AUDIO_SND_POW_MIN, ENGINE_AUDIO_SND_POW_MAX,
                              CON_FLAG_CLAMP, con_cb_snd_pow, NULL);
    (void)Console_AddVariable("snd_wav16", 1.0f, 0.0f, 1.0f, CON_FLAG_CLAMP,
                              con_cb_snd_wav16, NULL);
    cv_forwardspeed = Console_AddVariable("cl_forwardspeed", 200.0f, 0.0f,
                                          2000.0f, CON_FLAG_CLAMP,
                                          con_cb_forward, NULL);
    cv_sidespeed = Console_AddVariable("cl_sidespeed", 200.0f, 0.0f, 2000.0f,
                                       CON_FLAG_CLAMP, con_cb_side, NULL);
    /* Retail menu skill: the skill item's command string is "RULE_SKILL n"
     * (menu-ui.md:250); the START transition stuffs exactly that. */
    (void)Console_AddVariable("RULE_SKILL", 2.0f, 0.0f, 3.0f,
                              CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    (void)Console_AddVariable("RULE_HANDICAP", 0.0f, 0.0f, 100.0f,
                              CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    /* The port's own: engine_rules.h */
    (void)Console_AddVariable("remastered_rules", 0.0f, 0.0f, 1.0f,
                              CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    /* SV_RegisterPlayerCmdVars 0x44d5d0: the player_ai script's command block. */
    (void)Console_AddVariable("p_CmdForward",     0.0f, -2000.0f, 2000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdSideways",    0.0f, -2000.0f, 2000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdVertical",    0.0f, -2000.0f, 2000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdEast",        0.0f, -2000.0f, 2000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdNorth",       0.0f, -2000.0f, 2000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdYawDelta",    0.0f, -1000.0f, 1000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdPitchDelta",  0.0f, -1000.0f, 1000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdAngleDelta",  0.0f, -1000.0f, 1000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdPlayerAngle", 0.0f, -1000.0f, 1000.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdFlags",       0.0f, 0.0f, 65535.0f, 0, NULL, NULL);
    (void)Console_AddVariable("p_CmdImpulse",     0.0f, 0.0f, 255.0f, 0, NULL, NULL);
    /* Menu-owned option cvars (menu-ui.md §2.5). Toggles are 0/1. All ten sliders
     * are pinned to retail's [0,1] clamp and defaults (raw float bytes read from
     * tnp_decompiled.c). Video: GAMMA default 0.8 (DAT_006bc5ec = 0x3f4ccccd,
     * :113262) clamped [0,1] (CON_ClampVariable 0,0x3f800000 at :113273);
     * BRIGHTNESS default 0.5 (0x3f000000, :113275) clamped [0,1] (:113276);
     * CONTRAST default 0.5 (:113278) clamped [0,1] (:113279). Controls:
     * MouseSensitivityX/Y and JoySensitivityX/Y all default 0.5 (0x3f000000,
     * :49857-49860) clamped [0,1] (0x3f800000, :49862-49865). Audio: midi_volume
     * default 1.0 (0x3f800000, :140692) clamped [0,1] (:140693); cd_volume
     * default 0.2 (0x3e4ccccd, :132935) clamped [0,1] (:132936); snd_volume
     * default 0.5 (0x3f000000, :135671) clamped [0,1] (:135672). */
    (void)Console_AddVariable("JOYSTICK",   0.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, con_cb_input, NULL);
    /* Retail registers both with "is there one" (109351). The port takes the mouse as
     * present; the pad stays off until asked for, because on the 3DS its stick and
     * buttons already arrive as keys. */
    (void)Console_AddVariable("MOUSE",      1.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE,
                              con_cb_input, NULL);
    for (i = 0; i < sizeof in / sizeof in[0]; i++)      /* 0x43b880 */
        (void)Console_AddVariable(in[i].name, in[i].def, -1e4f, 1e4f, CON_FLAG_ARCHIVE,
                                  con_cb_input, NULL);
    /* PORT DECISION: retail defaults midi_active 0 / cd_active 1 (music came off the
     * disc). Most players have no disc, so the MIDI score is on by default; it goes to
     * retail's 0 when CD tracks are found (engine_players.c, PD-EP5; cd_found is its note). */
    (void)Console_AddVariable("MIDI_ACTIVE",1.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    (void)Console_AddVariable("CD_ACTIVE",  1.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL); /* retail cd_active default 0x3f800000 (decomp 132941) */
    /* The menu's SFX item command string is "SND_ACTIVE"; the console name
     * lookup is case-insensitive and resolves to the existing snd_active audio
     * gate (registration of a second SND_ACTIVE would be rejected). */
    (void)Console_AddVariable("JoySensitivityX",   0.5f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, con_cb_input, NULL);
    (void)Console_AddVariable("JoySensitivityY",   0.5f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, con_cb_input, NULL);
    (void)Console_AddVariable("MouseSensitivityX", 0.5f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, con_cb_input, NULL);
    (void)Console_AddVariable("MouseSensitivityY", 0.5f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, con_cb_input, NULL);
    (void)Console_AddVariable("MIDI_VOLUME", 1.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    (void)Console_AddVariable("cd_found",    0.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    (void)Console_AddVariable("cd_repeat",   1.0f, 0.0f, 1.0f, CON_FLAG_CLAMP, NULL, NULL); /* 0x6992c0 */
    (void)Console_AddVariable("CD_VOLUME",   0.2f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    (void)Console_AddVariable("SND_VOLUME",  0.5f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE,
                              con_cb_snd_volume, NULL);
    con_cb_snd_volume(Console_FindVariable("SND_VOLUME"), NULL);
    (void)Console_AddVariable("GAMMA",       0.8f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    (void)Console_AddVariable("BRIGHTNESS",  0.5f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    (void)Console_AddVariable("CONTRAST",    0.5f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    /* The port's own, see Engine_FollowRenderer */
    (void)Console_AddVariable("gpu_renderer", CHIP_START, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE,
                              con_cb_renderer, NULL);
    (void)Console_AddVariable("gpu_shadows",  SHADOWS_START, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE,
                              con_cb_renderer, g_given);
    (void)Console_AddVariable("gpu_textures", 1.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, con_cb_textures, NULL);
    (void)Console_AddVariable("gpu_light",    (float)GPU_LIGHT_START, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    /* and those of a screen with depth, as in N2O's port: deep or classic, 0 to 10 */
    (void)Console_AddVariable("stereo_style", 1.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    (void)Console_AddVariable("stereo_depth", 10.0f, 0.0f, 10.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    /* and the 3DS's 800 dots across while its slider is down */
    (void)Console_AddVariable("wide_800", 0.0f, 0.0f, 1.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE, NULL, NULL);
    /* PORT DECISION: retail keeps neither Video choice, they are plain globals (0x6bc5d4,
     * 0x444f20). The menu sets the renderer; settings_save copies the choice here. */
    (void)Console_AddVariable("vid_screensize", 6.0f, 0.0f, 6.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE,
                              con_cb_screen_size, NULL);
    (void)Console_AddVariable("vid_blitoverlays", 0.0f, 0.0f, 2.0f, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE,
                              con_cb_blit_overlays, NULL);
    (void)Console_AddStringVariable("teamname", "Muties", 0, NULL, NULL);
    EngineNet_Variables();
    (void)Console_AddVariable("team", 0.0f, 0.0f, 31.0f, 0, NULL, NULL);
    (void)Console_AddVariable("teamcolor", 0.0f, 0.0f, 31.0f, 0, NULL, NULL);
    PcodePrims_SetHandicapProvider(engine_handicap, NULL);
    con_apply_speeds();
    con_cb_input(NULL, NULL);
    if (cv_snd_active != NULL)
        con_cb_snd_active(cv_snd_active, NULL);
    return ENGINE_OK;
}
void CON_Shutdown(void)
{
    Input_SetGrab(0);
    Input_Shutdown();
    PcodePrims_SetHandicapProvider(NULL, NULL);
    Console_SetExecReader(NULL, NULL);
    ConsoleUI_Shutdown();
    Console_Shutdown();
}

static void CON_Update(void)
{
    static int menu;

    /* Run `wait`-deferred commands in the safe phase after the world tick. */
    Console_RunFrameCommands();
    if (menu && !Menu_IsOpen() && g_userdef)
        (void)settings_save();
    menu = Menu_IsOpen();
}

/* ---- 12. Menu / UI (MNU_Init 0x440ba0) ----------------------------------- */
static int no_chip(void) { return g_noChip; }
static int wide_screen(void) { pal_gpu_info info; return PAL_Gpu_Info(&info) && info.wide; }
static int pad_is_keys(void) { return PAL_Input_Gamepad(0, NULL, NULL) == 2; }

static void menu_text(const char *cvar, char *out, size_t cap)
{ snprintf(out, cap, "%s", Console_GetString(cvar, "")); }

static int menu_net_playing(void) { return EngineLevel_NetGame() != 0 && EngineLevel_InGame(); }

static int menu_net_map(int game, int i, const char **name, const char **title)
{
    int n;

    *name = EnginePlayers_Arena(game, i);
    n = World_LevelForName(*name);
    *title = n > 0 ? World_LevelTitle(n) : *name;
    return *name != NULL;
}

int MNU_Init(void)
{
    static const MenuHost host = { EngineLevel_InGame, menu_slot_text, menu_level_title,
                                   Engine_MenuValue, keys_of, Bind_Get, menu_rebind,
                                   menu_rebind_defaults, EnginePlayers_CdPresent,
                                   pad_is_keys, no_chip, PAL_Gpu_Only, hd_present,
                                   menu_text, menu_net_playing, menu_net_map, EngineNet_GameText, EngineNet_GameWhere,
                                   EngineNet_LookWorks, PAL_Input_Keyboard, wide_screen };

    Menu_SetHost(&host);
    Menu_Init();
    Hud_Text_SetFont(Menu_Font(), -1);      /* 0x4211f0 prints with fonts\scifnt.sfd too */
    if (Config_Get()->start_menu)
        Menu_Open();
    return ENGINE_OK;
}
void MNU_Shutdown(void)
{
    Hud_Text_SetFont(NULL, -1);
    Hud_PddFree();
    Menu_Shutdown();
}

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
    { "audio",     AUD_Init, AUD_Shutdown, EngineAudio_Update },  /* §2.2 #10 */
    { "console",   CON_Init, CON_Shutdown, CON_Update },  /* §2.2 #11 */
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
    if (Config_Get()->user_settings) {  /* every variable exists by now, 0x4812e0 */
        Userdef_Load();
        Save_MoveOld();
        (void)settings_save();          /* the folder and the file are there from the first start on */
        g_userdef = 1;
    }
    g_given[0] = Config_Get()->gpu;     /* after the settings: from here on a write is the player's */
    g_given[1] = Config_Get()->look;
    g_givenTextures = Config_Get()->textures;
    g_noChip = 0;
    Engine_FollowRenderer();
    return ENGINE_OK;
}

void Engine_ShutdownSubsystems(void)
{
    int i;

    if (g_userdef)
        (void)settings_save();          /* 0x481be0: first of all */
    g_userdef = 0;
    Engine_SecondFree();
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
