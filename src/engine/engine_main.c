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
#include "map/map.h"
#include "tex/tex.h"
#include "scene/scene.h"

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

/* Append the decimal digits of `v` to buf at `pos`; return the new length. */
static int eng_put_uint(char *buf, int pos, unsigned v)
{
    char tmp[16];
    int  n = 0;

    if (v == 0)
        tmp[n++] = '0';
    while (v > 0) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0)
        buf[pos++] = tmp[--n];
    return pos;
}

/* Resolve palette index `i` to an RGB triple. `pal` is the 768-byte VAMPIRE.PAL
 * or NULL, in which case a grey ramp (i,i,i) is used. */
static void eng_index_rgb(const uint8_t *pal, int i, uint8_t *r, uint8_t *g, uint8_t *b)
{
    if (pal) {
        *r = pal[3 * i];
        *g = pal[3 * i + 1];
        *b = pal[3 * i + 2];
    } else {
        *r = (uint8_t)i;
        *g = (uint8_t)i;
        *b = (uint8_t)i;
    }
}

/* Number of distinct RGB values present in an INDEX8 buffer, mapped through the
 * palette (or grey ramp). At most 256 distinct indices, so a linear dedup over
 * the used indices is enough. */
static int eng_count_distinct_colors(const uint8_t *fb, int w, int h, const uint8_t *pal)
{
    uint8_t used[256];
    uint8_t seen[256][3];
    int     nseen = 0;
    int     total = w * h;
    int     i, j;

    for (i = 0; i < 256; i++)
        used[i] = 0;
    for (i = 0; i < total; i++)
        used[fb[i]] = 1;

    for (i = 0; i < 256; i++) {
        uint8_t r, g, b;
        int     dup = 0;

        if (!used[i])
            continue;
        eng_index_rgb(pal, i, &r, &g, &b);
        for (j = 0; j < nseen; j++) {
            if (seen[j][0] == r && seen[j][1] == g && seen[j][2] == b) {
                dup = 1;
                break;
            }
        }
        if (!dup) {
            seen[nseen][0] = r;
            seen[nseen][1] = g;
            seen[nseen][2] = b;
            nseen++;
        }
    }
    return nseen;
}

/* Write a binary P6 PPM (RGB24) of the INDEX8 buffer. Returns 0 on success. */
static int eng_write_ppm(const char *path, const uint8_t *fb, int w, int h, const uint8_t *pal)
{
    pal_file f;
    size_t   sz = 0;
    uint8_t *rgb;
    char     hdr[64];
    int      hn = 0;
    int      total = w * h;
    int      i;
    size_t   wrote;

    hdr[hn++] = 'P';
    hdr[hn++] = '6';
    hdr[hn++] = '\n';
    hn = eng_put_uint(hdr, hn, (unsigned)w);
    hdr[hn++] = ' ';
    hn = eng_put_uint(hdr, hn, (unsigned)h);
    hdr[hn++] = '\n';
    hdr[hn++] = '2';
    hdr[hn++] = '5';
    hdr[hn++] = '5';
    hdr[hn++] = '\n';

    rgb = (uint8_t *) PAL_Mem_Alloc((size_t)total * 3u);
    if (rgb == NULL)
        return -1;
    for (i = 0; i < total; i++) {
        uint8_t r, g, b;
        eng_index_rgb(pal, fb[i], &r, &g, &b);
        rgb[3 * i]     = r;
        rgb[3 * i + 1] = g;
        rgb[3 * i + 2] = b;
    }

    if (PAL_FS_OpenMode(path, &f, &sz, PAL_FS_WRITE) != PAL_OK) {
        PAL_Mem_Free(rgb);
        return -1;
    }
    wrote = PAL_FS_Write(f, hdr, (size_t)hn);
    (void)wrote;
    wrote = PAL_FS_Write(f, rgb, (size_t)total * 3u);
    PAL_FS_Close(f);
    PAL_Mem_Free(rgb);
    return (wrote == (size_t)total * 3u) ? 0 : -1;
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
    PAL_Log("usage: tnp_engine [--vpk <path>] [--map <name>] [--zone-mb N] [--frames N] [--dump-frame <out.ppm>] [--help]");
    PAL_Log("  --vpk <path> mount a .VPK (repeatable, searched in order; omit to disable resources)");
    PAL_Log("  --map <name> load this .VBM after resources+zone come up");
    PAL_Log("  --zone-mb N  main zone size in whole MiB, 1..4095 (default 16)");
    PAL_Log("  --frames N   run N no-op frames through the PAL and exit (default 1)");
    PAL_Log("  --dump-frame <out.ppm> render one 320x200 world view of --map to a PPM and exit (needs --vpk + --map)");
    (void)prog;
}

int Engine_Main(int argc, char **argv)
{
    long frames = 1;
    long f;
    int  i;
    const char *dump_path = NULL;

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
        } else if (eng_streq(argv[i], "--dump-frame")) {
            if (i + 1 >= argc) {
                eng_usage(argv[0]);
                return 2;
            }
            dump_path = argv[i + 1];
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

    /* --dump-frame: render one world view of --map to a PPM and exit. This is
     * the only path that draws a frame; the interactive loop below is untouched.
     * The map is loaded here (the subsystem table keeps its own copy private and
     * exposes no accessor), rendered flat-shaded into a 320x200 INDEX8 buffer,
     * and written as a binary P6 PPM using VAMPIRE.PAL (or a grey ramp when the
     * colour tables are not resident). */
    if (dump_path != NULL) {
        const TnpConfig *cfg = Config_Get();
        const int        DW = 320, DH = 200;
        Map             *m;
        uint8_t         *fb;
        const uint8_t   *pal;
        int              facesDrawn = 0;
        int              distinct;
        int              rc;

        if (cfg->vpk_count == 0 || cfg->map_name == NULL) {
            PAL_Log("dump-frame: requires --vpk and --map");
            Engine_ShutdownSubsystems();
            PAL_Shutdown();
            return 2;
        }

        m = Map_Load(cfg->map_name);
        if (m == NULL) {
            PAL_Log("dump-frame: Map_Load failed");
            Engine_ShutdownSubsystems();
            PAL_Shutdown();
            return 1;
        }

        fb = (uint8_t *) PAL_Mem_Alloc((size_t)DW * (size_t)DH);
        if (fb == NULL) {
            PAL_Log("dump-frame: framebuffer allocation failed");
            Map_Free(m);
            Engine_ShutdownSubsystems();
            PAL_Shutdown();
            return 1;
        }

        rc = Scene_RenderMapToIndex8(m, DW, DH, fb, &facesDrawn);
        pal = Tex_Palette();                 /* 768 B VAMPIRE.PAL, or NULL */
        distinct = eng_count_distinct_colors(fb, DW, DH, pal);
        if (rc >= 0 && eng_write_ppm(dump_path, fb, DW, DH, pal) != 0) {
            PAL_Log("dump-frame: failed to write PPM");
            rc = -1;
        }

        {
            char        msg[160];
            int         p = 0;
            const char *s;
            s = "dump-frame: facesDrawn=";
            while (*s) msg[p++] = *s++;
            p = eng_put_uint(msg, p, (unsigned)(facesDrawn < 0 ? 0 : facesDrawn));
            s = " distinctColors=";
            while (*s) msg[p++] = *s++;
            p = eng_put_uint(msg, p, (unsigned)(distinct < 0 ? 0 : distinct));
            s = " palette=";
            while (*s) msg[p++] = *s++;
            s = pal ? "VAMPIRE.PAL" : "grey-ramp";
            while (*s) msg[p++] = *s++;
            msg[p] = '\0';
            PAL_Log(msg);
        }

        PAL_Mem_Free(fb);
        Map_Free(m);
        Engine_ShutdownSubsystems();
        PAL_Shutdown();
        return (rc >= 0) ? 0 : 1;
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
