/*
 * config.h — the engine's boot configuration: which .VPKs to mount and how big
 * the main zone is.
 *
 * Phase 3 slice 4 (docs/PHASE3-TRACKER.md "Not yet wired": `Resource_Init(path)`
 * and `Zone_Create(size)` need a config layer, so the subsystem table still
 * called honest stubs). This is that layer: it turns argv into the values those
 * calls need, and nothing else. Slice 6 added the repeatable `--vpk`: the shipped
 * assets are split across TNP.VPK (data + colour tables) and MAPS.VPK (the 23
 * maps), so one path is not enough to boot a map and its textures together.
 *
 * Why it exists as its own directory rather than more parsing in engine_main.c:
 * PROJECT-SPEC §0.3 makes the engine asset-less by construction — no asset path
 * may be compiled in, so the VPK paths have to arrive from outside and some module
 * has to own them. `engine_subsystems.c` needs to read them during init without
 * reaching back into `Engine_Main`'s locals, so the values live here behind one
 * accessor.
 *
 * This follows the reusable pattern in the shared knowledge base
 * (`30-architecture/patterns/hardcoded-per-title-asset-names-break-engine-reuse.md`,
 * NOLF 1 on LithTech Jupiter Ex), whose three-part recipe is adopted verbatim:
 *   1. parameterise every per-title asset input (here: `--vpk`, repeatable);
 *   2. log what was mounted positively, including the entry count — silence
 *      reads identically to success;
 *   3. make an explicitly requested input strict, while an absent one stays
 *      lenient. So: no `--vpk` means "resources disabled" and boots fine, while
 *      a `--vpk` that cannot be mounted is a hard init failure — and a `--vpk`
 *      list longer than the mount table is refused at parse time rather than
 *      silently truncated, because a pack that is not mounted makes every name
 *      only it holds resolve to nothing.
 *
 * Platform surface: none. argv is the C runtime entry, not a platform API (same
 * reading as `engine_main.c`), and the only PAL call here is `PAL_Log` for the
 * summary line. No stdio, no malloc, no libc header beyond <stddef.h>, so
 * `make boundary` sees no new external symbol class from this object.
 *
 * Portable C11. Licensing: GPL v2 derivative posture (PROJECT-SPEC §3.1.1).
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_CONFIG_H
#define TNP_ENGINE_CONFIG_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Longest accepted --vpk path. Matches resource.c's RES_PATH_CAP, which is
 * where the string is actually consumed; longer input is truncated there, so
 * truncating here at the same size cannot lose anything the mount would have
 * used. */
#define CONFIG_PATH_CAP 512

/*
 * How many `--vpk` values are accepted, in the order given. This is the RES
 * mount table's ceiling: config.c has a _Static_assert tying it to
 * RES_MAX_PACKS so the two cannot drift, and a list longer than this is a usage
 * error instead of a silently ignored pack.
 */
#define CONFIG_MAX_PACKS 8

/* Main zone size when --zone-mb is not given. 16 MiB, the default the slice
 * brief asks for and the same order as the retail main zone. */
#define CONFIG_DEFAULT_ZONE_MB 16u

/* Upper bound for --zone-mb. zone.c keeps a zone's total size in a uint32_t and
 * rejects anything whose block arithmetic would not fit under 2^32
 * (zone.c zone_size_fits), so 4095 MiB is the largest whole-MiB value a zone
 * can actually take. Rejecting above it here turns "exit 1 with a zone error"
 * into a usage error that says which flag was wrong. */
#define CONFIG_MAX_ZONE_MB 4095u

/* Engine-local result, same convention as engine_result / resource_result:
 * 0 is success, negative is failure. CONFIG_ERROR means the command line was
 * malformed (a flag with no value, a non-numeric or out-of-range --zone-mb);
 * the caller reports usage. */
typedef enum config_result {
    CONFIG_OK    =  0,
    CONFIG_ERROR = -1
} config_result;

/*
 * The resolved boot configuration. All fields are read by the subsystem table
 * (engine_subsystems.c): RES_Init mounts `vpk_paths[0..vpk_count-1]` in that
 * order, MM_Init creates the main zone with `zone_bytes`, MAP_Init loads
 * `map_name`.
 */
typedef struct TnpConfig {
    /*
     * Packs to mount, in search order, or an empty list when no --vpk was
     * supplied. An empty list is not an error: the engine boots headless with
     * the resource subsystem disabled (PROJECT-SPEC §0.3 — there is no built-in
     * default pack to fall back on). The pointers are owned by this module and
     * stay valid for the process; each one points into storage of its own, so
     * vpk_paths[0] and vpk_paths[1] are never aliases.
     */
    const char *vpk_paths[CONFIG_MAX_PACKS];

    /* How many of `vpk_paths` are set, 0 .. CONFIG_MAX_PACKS. */
    int vpk_count;

    /* Map to load after RES+MM come up (--map), or NULL to skip map loading.
     * Owned by this module, valid for the process. */
    const char *map_name;

    /* 1 when --window was given: make the renderer's SDL window visible. The
     * default is off so headless/CI runs (and the dump-frame tools) never pop a
     * window; the offscreen framebuffer still exists either way. */
    int show_window;

    /* --renderer gpu|software: who draws (docs/GPU-RENDERER.md). --look N: the chip's static light, GPU_LOOK_*.
     * Both for this run only, until the menu says otherwise; -1 = not given. For tests: --light N, all light in percent, 100 = as the
     * original's 3D mode, 0 = not given; --texel-gamma, the textures go through GAMMA too, as in software. */
    int gpu, look, light, texel_gamma;
    int  textures;          /* --textures original|hd for this run; -1 = as the menu says */

    /* 1 when --menu was given: open the main menu over the loaded world (the
     * menu owns input/render until it closes). Off by default so the frame/dump
     * tools start in-level. */
    int start_menu;

    /* 1 when the player's settings are read and kept (config/userdef.h): a run with a
     * window or the menu, unless it is driven by --script or --demo-follow. */
    int user_settings;

    /* Main zone size in bytes, always >= 1 byte and always < 2^32. */
    size_t zone_bytes;
} TnpConfig;

/*
 * Config_Load — parse argv. Recognises four flags (--vpk, --map, --zone-mb,
 * --window) and ignores every other argument (the frame count, for instance,
 * belongs to Engine_Main):
 *
 *   --vpk <path>    mount this .VPK at boot; repeatable, mounts stay in the
 *                   order given and that order is the resource search order
 *   --map <name>    load this .VBM after RES+MM come up
 *   --zone-mb <N>   main zone size in whole MiB, 1 .. CONFIG_MAX_ZONE_MB
 *   --window        show the renderer's SDL window (default: hidden/offscreen)
 *   --menu          boot with the main menu open over the loaded world; the
 *                   menu owns input/render until it closes
 *
 * `--map` keeps last-one-wins behaviour: one map is loaded per run.
 *
 * Returns CONFIG_ERROR on a malformed value so the caller can print usage —
 * including a `--vpk` list longer than CONFIG_MAX_PACKS, which would otherwise
 * drop a pack silently. A missing --vpk is NOT an error. Calling this again
 * resets to the defaults and re-parses.
 */
config_result Config_Load(int argc, char **argv);

/*
 * Config_Get — the current configuration. Never NULL. Before Config_Load has
 * run it returns the defaults (no pack, CONFIG_DEFAULT_ZONE_MB), so a subsystem
 * that inits before the parse cannot dereference garbage.
 */
const TnpConfig *Config_Get(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_ENGINE_CONFIG_H */
