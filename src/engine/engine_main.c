/*
 * engine_main.c — Engine_Main: PAL_Init -> init -> bounded frame loop ->
 * shutdown -> PAL_Shutdown. Mirrors WinMain FUN_0047f7a0:
 *
 *   original                                        this file
 *   ----------------------------------------------  --------------------------------
 *   PE entry 0x4B0920 = WinMainCRTStartup          main()
 *   WinMain FUN_0047f7a0                           Engine_Main()
 *   Sys_InitCommandLine 0x4812c0                   Config_Load (--vpk/--zone-mb)
 *                                                  + the --frames N parse here
 *   VP_Init 0x4812e0 (zone -> CON_Init -> 19       Engine_InitSubsystems()
 *     subsystem inits -> banner Sys_Log ->
 *     "exec tnp.cfg" -> userdef.cfg -> +cmd)
 *   timed main loop calling VP_Frame 0x480a10     bounded loop calling Engine_Frame()
 *   Sys_Shutdown 0x481be0 (write config, close    Engine_ShutdownSubsystems()
 *     echo, release sound/zone,
 *     Sys_ShutdownSubsystems)
 *
 * The original loop is infinite and paced by the framerate cvar; this slice
 * runs a bounded number of no-op frames (--frames N, default 1) so the
 * binary is runnable headless and exits 0 — the slice's proof that the PAL
 * boundary is sufficient for lifecycle + timing + present.
 *
 * Platform surface: pal.h ONLY. No libc header is included here (argv/argc
 * are the C runtime entry, not a platform API); even output goes through
 * PAL_Log. That is what makes the reviewer grep trivially satisfiable. The
 * config header pulls <stddef.h> for size_t, which is freestanding and adds no
 * link-time symbol — the same footing resource.h and zone.h already have, and
 * `make boundary` is the mechanical form of that claim.
 */
#include "engine.h"

#include "engine_frame.h"
#include "engine_subsystems.h"

#include "config/config.h"

#include "pal.h"

/* Frame pacing target. The original paced the WinMain loop to the framerate
 * cvar; the skeleton holds ~60 fps via PAL_Time_Sleep and does no work, so a
 * bounded run costs milliseconds. */
#define ENGINE_TARGET_FRAME_SEC (1.0 / 60.0)

static int eng_streq(const char *a, const char *b)
{
    while (*a && *b) {
        if (*a != *b)
            return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static int eng_parse_long(const char *s, long *out)
{
    long v = 0;
    int seen = 0;
    if (!s || !*s)
        return 0;
    while (*s) {
        if (*s < '0' || *s > '9')
            return 0;
        v = v * 10 + (long)(*s - '0');
        seen = 1;
        s++;
    }
    if (!seen)
        return 0;
    *out = v;
    return 1;
}

static void eng_usage(const char *prog)
{
    PAL_Log("usage: tnp_engine [--vpk <path>] [--map <name>] [--zone-mb N] [--frames N] [--help]");
    PAL_Log("  --vpk <path> mount a .VPK (repeatable, searched in order; omit to disable resources)");
    PAL_Log("  --map <name> load this .VBM after resources+zone come up");
    PAL_Log("  --zone-mb N  main zone size in whole MiB, 1..4095 (default 16)");
    PAL_Log("  --frames N   run N no-op frames through the PAL and exit (default 1)");
    (void)prog;
}

int Engine_Main(int argc, char **argv)
{
    long frames = 1;
    long f;
    int i;

    /* Sys_InitCommandLine 0x4812c0 analogue: hand the command line to the
     * engine. The two inputs the subsystems need (--vpk, --zone-mb) are parsed
     * by the config layer, which must therefore run before any subsystem Init;
     * this loop keeps the frame-count flag the skeleton was built with and steps
     * over the values of the flags Config_Load has already consumed. */
    if (Config_Load(argc, argv) != CONFIG_OK) {
        eng_usage(argv[0]);
        return 2;
    }

    for (i = 1; i < argc; i++) {
        if (eng_streq(argv[i], "--frames")) {
            if (i + 1 >= argc || !eng_parse_long(argv[i + 1], &frames) || frames < 0) {
                eng_usage(argv[0]);
                return 2;
            }
            i++;
        } else if (eng_streq(argv[i], "--vpk") || eng_streq(argv[i], "--zone-mb") ||
                   eng_streq(argv[i], "--map")) {
            i++;
        } else if (eng_streq(argv[i], "-h") || eng_streq(argv[i], "--help")) {
            eng_usage(argv[0]);
            return 0;
        } else {
            eng_usage(argv[0]);
            return 2;
        }
    }

    /* pal.h §0: PAL_Init replaces the scattered Win32 entry-point init the
     * original did in WinMain; must precede every other PAL call. */
    if (PAL_Init() != PAL_OK) {
        PAL_Log("engine: PAL_Init failed");
        return 1;
    }

    /* VP_Init 0x4812e0 logs the build stamp via Sys_Log ("16:22:21 Sep 17
     * 1997", console.csv). Ours, through PAL_Log: */
    PAL_Log("tnp engine skeleton, built " __DATE__ " " __TIME__);

    if (Engine_InitSubsystems() != ENGINE_OK) {
        PAL_Log("engine: subsystem init failed");
        PAL_Shutdown();
        return 1;
    }

    /* Timed main loop (WinMain body) -> VP_Frame 0x480a10, bounded. */
    for (f = 0; f < frames; f++) {
        double start = PAL_Time_Seconds();
        Engine_Frame();
        {
            long ms = (long)((ENGINE_TARGET_FRAME_SEC - (PAL_Time_Seconds() - start)) * 1000.0);
            if (ms > 0)
                PAL_Time_Sleep((unsigned int)ms);
        }
    }

    /* Sys_Shutdown 0x481be0 analogue: reverse-order teardown, then the PAL's
     * own teardown (pal.h §0 PAL_Shutdown). */
    Engine_ShutdownSubsystems();
    PAL_Shutdown();
    return 0;
}

int main(int argc, char **argv) { return Engine_Main(argc, argv); }
