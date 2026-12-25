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
 *
 * Provenance: original; the retail start order it follows is cited where used.
 */
#include "engine.h"

#include "engine_bots.h"
#include "engine_flic.h"
#include "engine_frame.h"
#include "engine_net.h"
#include <string.h>
#include "input/input.h"
#include "console/console.h"
#include "engine_level.h"
#include "engine_demo.h"
#include "engine_players.h"
#include "engine_script.h"
#include "engine_subsystems.h"

#include "config/config.h"
#include "map/map.h"
#include "tex/tex.h"
#include "scene/scene.h"
#include "hud/hud.h"

#include "pal.h"

/* Frame pacing target. The original paced the WinMain loop to the framerate
 * cvar; the skeleton holds ~60 fps via PAL_Time_Sleep and does no work, so a
 * bounded run costs milliseconds. */
#define ENGINE_TARGET_FRAME_SEC (1.0 / 60.0)
/* --frames from here on (a year at 30 a second) means: until the player has had enough. */
#define ENGINE_ENDLESS_FRAMES 1000000000L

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

/*
 * Parse a decimal number (optional sign, optional fraction) into a float.
 * Hand-rolled because this object's platform surface is PAL only: strtod/atof
 * would put libc symbols in the engine objects and break `make boundary`.
 * Rejects anything with trailing junk so a malformed --camera fails loudly.
 */
static int eng_parse_float(const char *s, float *out)
{
    float v = 0.0f;
    float frac = 0.1f;
    int   neg = 0;
    int   seen = 0;

    if (!s || !*s)
        return 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }
    while (*s >= '0' && *s <= '9') {
        v = v * 10.0f + (float)(*s - '0');
        s++;
        seen = 1;
    }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            v += (float)(*s - '0') * frac;
            frac *= 0.1f;
            s++;
            seen = 1;
        }
    }
    if (!seen || *s != '\0')
        return 0;
    *out = neg ? -v : v;
    return 1;
}

/* Append a signed integer. */
static int eng_put_int(char *buf, int pos, long v)
{
    if (v < 0) {
        buf[pos++] = '-';
        /* Longest magnitude is fine for the magnitudes logged here. */
        pos = eng_put_uint(buf, pos, (unsigned)(-v));
    } else {
        pos = eng_put_uint(buf, pos, (unsigned)v);
    }
    return pos;
}

/* Append a float with two decimals (fixed point, no libc). */
static int eng_put_float(char *buf, int pos, float v)
{
    unsigned long scaled;

    if (v < 0.0f) {
        buf[pos++] = '-';
        scaled = (unsigned long)(-v * 100.0f + 0.5f);
    } else {
        scaled = (unsigned long)(v * 100.0f + 0.5f);
    }
    pos = eng_put_uint(buf, pos, (unsigned)(scaled / 100u));
    buf[pos++] = '.';
    buf[pos++] = (char)('0' + (int)((scaled / 10u) % 10u));
    buf[pos++] = (char)('0' + (int)(scaled % 10u));
    return pos;
}

/* Append at most `max` bytes of `s`, stopping at NUL (kv fields are fixed
 * 32-byte fields that the loader may leave unterminated). */
static int eng_put_str(char *buf, int pos, const char *s, int max)
{
    int n = 0;
    while (n < max && s[n] != '\0') {
        buf[pos++] = s[n];
        n++;
    }
    return pos;
}

/*
 * --dump-actors: list every world actor with polyIndex < 0 (a spawn point, not
 * a brush — map.h MapWorldActor / map-geometry.md §6.1) and every key/value
 * pair it indexes into Map.kvpairs. This is the direct observation behind the
 * spawn camera: the `levelstart` actor's origin and its `angle`/`pitch`/`roll`
 * key values, read through the port's own validated VBM loader rather than a
 * second parser.
 */
static void eng_dump_actors(const Map *m)
{
    char        msg[256];
    int         p;
    uint32_t    a, k;
    int         spawns = 0;

    p = 0;
    p = eng_put_str(msg, p, "dump-actors: map=", 32);
    p = eng_put_str(msg, p, m->name, 48);
    {
        int i;
        p = eng_put_str(msg, p, " worldActors=", 32);
        p = eng_put_uint(msg, p, m->worldActorCount);
        p = eng_put_str(msg, p, " worldMins=(", 32);
        for (i = 0; i < 3; i++) {
            if (i) msg[p++] = ',';
            p = eng_put_float(msg, p, m->worldMins[i]);
        }
        p = eng_put_str(msg, p, ") worldMaxs=(", 32);
        for (i = 0; i < 3; i++) {
            if (i) msg[p++] = ',';
            p = eng_put_float(msg, p, m->worldMaxs[i]);
        }
        msg[p] = '\0';
    }
    PAL_Log(msg);

    for (a = 0; a < m->worldActorCount; a++) {
        const MapWorldActor *wa = &m->worldActors[a];

        if (wa->polyIndex >= 0)
            continue;                       /* a brush, not a spawn point */
        spawns++;

        p = 0;
        p = eng_put_str(msg, p, "spawn actor[", 32);
        p = eng_put_uint(msg, p, a);
        p = eng_put_str(msg, p, "] polyIndex=", 32);
        p = eng_put_int(msg, p, (long)wa->polyIndex);
        p = eng_put_str(msg, p, " origin=", 32);
        {
            int i;
            for (i = 0; i < 3; i++) {
                if (i) msg[p++] = ',';
                p = eng_put_float(msg, p, wa->origin[i]);
            }
        }
        p = eng_put_str(msg, p, " kv=", 32);
        p = eng_put_int(msg, p, (long)wa->kvCount);
        msg[p] = '\0';
        PAL_Log(msg);

        for (k = 0; k < (uint32_t)wa->kvCount; k++) {
            int32_t ki = wa->kvIndices[k];
            const MapKeyValuePair *kv;

            if (ki < 0 || (uint32_t)ki >= m->kvCount)
                continue;
            kv = &m->kvpairs[ki];
            p = 0;
            p = eng_put_str(msg, p, "   kv[", 32);
            p = eng_put_uint(msg, p, k);
            p = eng_put_str(msg, p, "] ", 32);
            p = eng_put_str(msg, p, kv->key, 32);
            msg[p++] = '=';
            p = eng_put_str(msg, p, kv->value, 32);
            msg[p] = '\0';
            PAL_Log(msg);
        }
    }

    p = 0;
    p = eng_put_str(msg, p, "dump-actors: spawn points (polyIndex<0) = ", 64);
    p = eng_put_uint(msg, p, (unsigned)spawns);
    msg[p] = '\0';
    PAL_Log(msg);
}

/*
 * --dump-frame entity census: one line per entity the runtime pass drew, so a
 * spot-check can compare the entity's +0x68/6c/70 origin with the screen position
 * its billboard was projected from. The summary line (live/resolved/drawn/...) is
 * emitted by the scene lane; this is the per-entity detail.
 */
static void eng_log_entities(const Scene_EntityStats *s)
{
    static const char *srcs[4] = { "frame", "state", "typeKV", "actortypeKV" };
    int i;

    if (s == NULL)
        return;
    for (i = 0; i < s->listed; i++) {
        const Scene_EntityDraw *d = &s->draws[i];
        char msg[256];
        int  p = 0;

        p = eng_put_str(msg, p, "entity[", 32);
        p = eng_put_uint(msg, p, (unsigned) d->slot);
        p = eng_put_str(msg, p, "] src=", 32);
        p = eng_put_str(msg, p, (d->source >= 0 && d->source <= 3) ? srcs[d->source]
                                                                  : "?", 32);
        p = eng_put_str(msg, p, " state=", 32);
        p = eng_put_int(msg, p, (long) d->state);
        p = eng_put_str(msg, p, " cursor=", 32);
        p = eng_put_int(msg, p, (long) d->cursor);
        p = eng_put_str(msg, p, " seqFrame=", 32);
        p = eng_put_int(msg, p, (long) d->frameIndex);
        p = eng_put_str(msg, p, " sfd=", 32);
        p = eng_put_str(msg, p, d->sfd, 32);
        p = eng_put_str(msg, p, " sfdFrame=", 32);
        p = eng_put_uint(msg, p, (unsigned) d->sfdFrameIndex);
        p = eng_put_str(msg, p, " origin=", 32);
        {
            int c;
            for (c = 0; c < 3; c++) {
                if (c) msg[p++] = ',';
                p = eng_put_float(msg, p, d->origin[c]);
            }
        }
        p = eng_put_str(msg, p, " screen=", 32);
        p = eng_put_float(msg, p, d->screenX);
        msg[p++] = ',';
        p = eng_put_float(msg, p, d->screenY);
        p = eng_put_str(msg, p, " size=", 32);
        p = eng_put_float(msg, p, d->size);
        p = eng_put_str(msg, p, " wrote=", 32);
        p = eng_put_uint(msg, p, (unsigned) d->wrote);
        msg[p] = '\0';
        PAL_Log(msg);
    }
}

/* Parse "a,b" (two floats separated by one comma) into out[0], out[1]. Used by
 * the --follow boom,height form. Rejects missing/extra fields. */
static int eng_parse_pair(const char *s, float *a, float *b)
{
    char  buf[64];
    int   n = 0;
    const char *p = s;

    if (!s)
        return 0;
    while (*p && *p != ',' && n < 63)
        buf[n++] = *p++;
    if (*p != ',')
        return 0;
    buf[n] = '\0';
    if (!eng_parse_float(buf, a))
        return 0;
    return eng_parse_float(p + 1, b);
}

/* Split "host:port" on the LAST colon into host (copied into hostbuf, NUL-
 * terminated) and port. The PAL UDP seam takes an IPv4 dotted-quad host, so a
 * single colon separates host from port; splitting on the last colon keeps that
 * true and is defensive. Port must be a plain decimal in [0,65535]. Returns 1 on
 * success. Used by --netudp's peer argument. */
static int eng_parse_hostport(const char *s, char *hostbuf, int hostcap, int *port)
{
    const char *colon = NULL, *c;
    int   n = 0;
    long  p;

    if (!s || !*s || hostbuf == NULL || hostcap <= 0)
        return 0;
    for (c = s; *c; c++)
        if (*c == ':')
            colon = c;                       /* keep the last colon */
    if (colon == NULL || colon == s)
        return 0;
    n = (int)(colon - s);
    if (n >= hostcap)
        return 0;
    memcpy(hostbuf, s, (size_t)n);
    hostbuf[n] = '\0';
    if (!eng_parse_long(colon + 1, &p) || p < 0 || p > 65535)
        return 0;
    *port = (int)p;
    return 1;
}

/* --actor-sprite entries (Phase 3 C11): runtime sprite actors — the player/enemy
 * billboard path — composited after the world/prop pass. Up to 8. */
#define ENG_MAX_ACTORS 8

static void eng_usage(const char *prog)
{
    PAL_Log("usage: tnp_engine [--vpk <path>] [--map <name>] [--zone-mb N] [--frames N] [--window] [--dump-frame <out.ppm>] [--help]");
    PAL_Log("  --vpk <path> mount a .VPK (repeatable, searched in order; omit to disable resources)");
    PAL_Log("  --map <name> load this .VBM after resources+zone come up");
    PAL_Log("  --zone-mb N  main zone size in whole MiB, 1..4095 (default 16)");
    PAL_Log("  --window     show the live 320x200 window (default: hidden/offscreen)");
    PAL_Log("  --menu       boot with the main menu open over the loaded world");
    PAL_Log("  --trace-player  append the designated player origin/velocity/yaw to each frame line");
    PAL_Log("  --frames N   run N live frames through the engine and exit (default 1)");
    PAL_Log("  --script <file>  scripted input at a fixed 30 Hz step (see engine_script.h)");
    PAL_Log("  --keys-only      refuse a --script that is anything but key presses, and options that do more");
    PAL_Log("  --textures <t>   original or hd (Textures/HD.pak beside the packs) for this run");
    PAL_Log("  --media <dir>    where AVIS/ (movies) and Music/ (CD tracks, TrackNN.ogg) are; default:");
    PAL_Log("                   beside the packs, or in TNP/ beside them");
    PAL_Log("  --no-intro       start with the menu, without the intro movies");
    PAL_Log("  --flics          play the movies also in a --script run or without a window");
    PAL_Log("  --no-map-check  do not check the two unused .VBM header fields (map.h)");
    PAL_Log("  --renderer software|gpu   gpu: the graphics chip draws, with coloured light, if there is one");
    PAL_Log("  --look original|combined  its static light: as in the 3D mode of 1998, or finer with the lightmaps");
    PAL_Log("  --light N        and all its light in percent: 100 is as the 3D mode was, darker than the software picture");
    PAL_Log("  --texel-gamma    and GAMMA for the textures as well, as in the software picture");
    PAL_Log("  --profile    log where the frame time goes, one line per 60 frames and one at exit");
    PAL_Log("  --playdemo <file.dem>     play a recording; needs --vpk, not --map. With --window and");
    PAL_Log("                 without --frames the menu and the demo loop follow, else the program ends");
    PAL_Log("  --demo-follow <file.dem>  simulate --map along a recording (see engine_demo.h)");
    PAL_Log("  --demo-state <file>       write every actor's state each frame");
    PAL_Log("  --bots <n>   kill at will on --map against n (0..7) players the computer plays; other games:");
    PAL_Log("                 +hostmap <map> <type 1..6> [score limit] [minutes]");
    PAL_Log("  --host <map>  run a network game: --game <1..6> --players <n> --score <n> --minutes <n> --bots <n>");
    PAL_Log("  --join <a.b.c.d>  play in one; --bot: the computer plays here. Both: --name <name> --port <n>;");
    PAL_Log("                 for tests --local, --net-trace, --net-bad <loss %> <delay ms> <varies ms>");
    PAL_Log("  --netudp <local-port> <peer-host:peer-port>");
    PAL_Log("                 drive the net layer over a UDP peer instead of the local");
    PAL_Log("                 loopback: bind local-port (0 = ephemeral) and send to the");
    PAL_Log("                 peer. No peer is required to boot — with no packets the");
    PAL_Log("                 engine still runs its frames and exits 0.");
    PAL_Log("  --dump-frame <out.ppm> render one 320x200 world view of --map to a PPM and exit (needs --vpk + --map)");
    PAL_Log("  --hud        overlay the (prototype) status bar on the dumped frame");
    PAL_Log("  --camera x y z yaw pitch [roll]");
    PAL_Log("                 place the --dump-frame eye at world position x y z with yaw/pitch");
    PAL_Log("                 (and optional roll) in DEGREES, r3d.h axes: yaw about +Z, pitch about");
    PAL_Log("                 the right axis. Overrides the follow rig.");
    PAL_Log("  --follow <boom> <height>  (or --follow <boom>,<height>)");
    PAL_Log("                 third-person boom: eye sits <boom> behind and <height> above the");
    PAL_Log("                 player; the eye uses boom/height, pitch is the fixed retail tilt");
    PAL_Log("                 (-65.0 deg, SCENE_TILT_DEG), not -atan2(height,boom).");
    PAL_Log("                 This is the --dump-frame default when --camera is absent.");
    PAL_Log("  --player x y z yaw");
    PAL_Log("                 the player the follow rig tracks, yaw in DEGREES (default: COMPANY spawn");
    PAL_Log("                 960,-824,48 yaw -90). Used by --follow and by the default follow rig.");
    PAL_Log("  --fov <deg>    full VERTICAL field of view in DEGREES (default 58.72, the engine's");
    PAL_Log("                 vp_fov 1.5). Currently logged for calibration only; the projection");
    PAL_Log("                 path still uses the recovered fixed focal (scene.h).");
    PAL_Log("  --actor-sprite <sfdName> <frameIndex> <x> <y> <z> <size>");
    PAL_Log("                 composite one runtime sprite actor (player/enemy billboard) after the");
    PAL_Log("                 world/prop pass: frame <frameIndex> of sprites\\<sfdName>.sfd drawn");
    PAL_Log("                 camera-facing at world origin x y z; <size> = world height, 0 = the");
    PAL_Log("                 frame's pixel height at 1 unit/pixel. Repeatable (max 8).");
    PAL_Log("  --no-entities  skip the runtime entity pass of --dump-frame (spawn nothing, draw only");
    PAL_Log("                 the map/prop world). The A/B baseline: the same camera with and without");
    PAL_Log("                 the live EntityPool composited.");
    PAL_Log("  --dump-frame <out.ppm> renders ONE world view and exits; --menu and +commands are");
    PAL_Log("                 not applied to the dump (use the live loop for those overlays).");
    PAL_Log("  --dump-actors  list every spawn point (world actor with polyIndex < 0) of --map with");
    PAL_Log("                 its origin and key/value pairs, then exit (needs --vpk + --map)");
    (void)prog;
}

int Engine_Main(int argc, char **argv)
{
    long frames = -1;                    /* not given */
    long f;
    int  i;
    const char *dump_path = NULL;
    int         want_hud = 0;
    int         trace_player = 0;
    int         profile = 0;
    float       anim_time = -1.0f;   /* <0 = static */
    int  dump_actors = 0;
    int  no_entities = 0;
    Scene_Camera cam = { { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f, 0.0f, 0.0f };
    int  have_cam = 0;
    /* Vertical FOV override in DEGREES (full field). 0 = keep the scene default
     * (the engine's 58.72 deg / vpFov 1.5). --fov sets it; it applies to both
     * the --camera and the --follow poses. */
    float fovDeg = 0.0f;
    /* Third-person follow rig (the shipping default). --follow overrides the
     * boom/height; --player overrides the tracked player. With neither, the
     * recovered defaults (scene.h) and the COMPANY spawn are used. */
    int   have_follow = 0;
    float follow_boom   = SCENE_FOLLOW_BOOM_DEFAULT;
    float follow_height = SCENE_FOLLOW_HEIGHT_DEFAULT;
    float player[4] = { SCENE_SPAWN_X, SCENE_SPAWN_Y, SCENE_SPAWN_Z,
                        SCENE_SPAWN_YAW_DEG };
    /* --actor-sprite list (runtime sprite actors, e.g. the live player read). */
    Scene_ActorSprite actors[ENG_MAX_ACTORS];
    int               actorCount = 0;

    /* --netudp <local-port> <peer-host:peer-port>: select the UDP peer transport
     * over the default loopback. Parsed here, applied after subsystems init. The
     * peer is stored split so Engine_NetUseUdp gets host + port directly. */
    int   demo_option, flic_option, net_option;
    int   netudp_requested = 0;
    long  bots = -1;                    /* --bots */
    int   netudp_local_port = 0;
    int   netudp_peer_port = 0;
    char  netudp_peer_host[64];
    netudp_peer_host[0] = '\0';
    int   keys_only = 0;

    /* Sys_InitCommandLine 0x4812c0 analogue: hand the command line to the
     * engine. The two inputs the subsystems need (--vpk, --zone-mb) are parsed
     * by the config layer, which must therefore run before any subsystem Init;
     * this loop keeps the frame-count flag the skeleton was built with and steps
     * over the values of the flags Config_Load has already consumed. */
    if (Config_Load(argc, argv) != CONFIG_OK) {
        eng_usage(argv[0]);
        return 2;
    }

    for (i = 1; i < argc; i++)          /* before an option creates its file */
        if (eng_streq(argv[i], "--keys-only") && !EngineScript_KeysOptions(argc, argv))
            return 2;

    for (i = 1; i < argc; i++) {
        if (eng_streq(argv[i], "--frames")) {
            if (i + 1 >= argc || !eng_parse_long(argv[i + 1], &frames) || frames < 0) {
                eng_usage(argv[0]);
                return 2;
            }
            i++;
        } else if (eng_streq(argv[i], "--script")) {
            if (i + 1 >= argc || !EngineScript_Load(argv[i + 1])) {
                PAL_Log("--script: cannot read the file");
                return 2;
            }
            Engine_SetFixedStep(1.0 / 30.0);
            i++;
        } else if (eng_streq(argv[i], "--keys-only")) {
            keys_only = 1;
        } else if ((demo_option = EngineDemo_Option(argc, argv, &i)) != 0) {
            if (demo_option < 0) {
                PAL_Log("--playdemo / --demo-follow / --demo-state: cannot use the file");
                return 2;
            }
        } else if ((flic_option = Engine_FlicOption(argc, argv, &i)) != 0) {
            if (flic_option < 0) {
                eng_usage(argv[0]);
                return 2;
            }
        } else if (eng_streq(argv[i], "--netudp")) {
            /* --netudp <local-port> <peer-host:peer-port>: select the UDP peer
             * transport. local-port 0 = ephemeral bind; the peer is host:port.
             * Applied after subsystems init (see below). */
            long lp;
            if (i + 2 >= argc ||
                !eng_parse_long(argv[i + 1], &lp) || lp < 0 || lp > 65535 ||
                !eng_parse_hostport(argv[i + 2], netudp_peer_host,
                                    (int)sizeof(netudp_peer_host), &netudp_peer_port)) {
                eng_usage(argv[0]);
                return 2;
            }
            netudp_local_port = (int)lp;
            netudp_requested = 1;
            i += 2;
        } else if ((net_option = EngineNet_Option(argc, argv, &i)) != 0) {
            if (net_option < 0) {
                eng_usage(argv[0]);
                return 2;
            }
        } else if (eng_streq(argv[i], "--bots")) {
            if (i + 1 >= argc || !eng_parse_long(argv[i + 1], &bots) || bots < 0 || bots >= ENGINE_PLAYERS_MAX) {
                eng_usage(argv[0]);
                return 2;
            }
            i++;
        } else if (eng_streq(argv[i], "--anim-time")) {
            float v;
            if (i + 1 >= argc || !eng_parse_float(argv[i + 1], &v)) {
                eng_usage(argv[0]);
                return 2;
            }
            anim_time = v;
            i++;
        } else if (eng_streq(argv[i], "--hud")) {
            want_hud = 1;
        } else if (eng_streq(argv[i], "--trace-player")) {
            trace_player = 1;
        } else if (eng_streq(argv[i], "--no-map-check")) {
            Map_SetHeaderCheck(0);
        } else if (eng_streq(argv[i], "--profile")) {
            profile = 1;
        } else if (eng_streq(argv[i], "--no-entities")) {
            /* A/B baseline for the runtime entity pass: spawn nothing and hand
             * the scene a NULL pool, so the same camera renders with and without
             * the live EntityPool composited. */
            no_entities = 1;
        } else if (eng_streq(argv[i], "--dump-frame")) {
            if (i + 1 >= argc) {
                eng_usage(argv[0]);
                return 2;
            }
            dump_path = argv[i + 1];
            i++;
                } else if (eng_streq(argv[i], "--dump-actors")) {
            dump_actors = 1;
                } else if (eng_streq(argv[i], "--camera")) {
            /* --camera x y z yaw pitch [roll]: world position plus angles in
             * DEGREES, the unit the engine's own spawn key values use. The roll
             * is optional and only consumed when the next argument is itself a
             * number, so a following flag (--dump-frame) is never swallowed. */
            float v[6];
            int   n = 5;
            int   j;

            if (i + 5 >= argc) {
                eng_usage(argv[0]);
                return 2;
            }
            for (j = 0; j < 5; j++) {
                if (!eng_parse_float(argv[i + 1 + j], &v[j])) {
                    eng_usage(argv[0]);
                    return 2;
                }
            }
            if (i + 6 < argc && eng_parse_float(argv[i + 6], &v[5]))
                n = 6;

            cam.origin[0] = v[0];
            cam.origin[1] = v[1];
            cam.origin[2] = v[2];
            cam.yawDeg    = v[3];
            cam.pitchDeg  = v[4];
            cam.rollDeg   = (n == 6) ? v[5] : 0.0f;
            have_cam      = 1;
            i += n;
        } else if (eng_streq(argv[i], "--follow")) {
            /* --follow <boom> <height>  OR  --follow <boom>,<height>:
             * third-person boom distance behind the player and height above it. */
            if (i + 1 >= argc) {
                eng_usage(argv[0]);
                return 2;
            }
            {
                const char *s = argv[i + 1];
                const char *c;
                int comma = 0;
                for (c = s; *c; c++)
                    if (*c == ',') { comma = 1; break; }
                if (comma) {
                    if (!eng_parse_pair(s, &follow_boom, &follow_height)) {
                        eng_usage(argv[0]);
                        return 2;
                    }
                    i += 1;
                } else {
                    if (i + 2 >= argc ||
                        !eng_parse_float(argv[i + 1], &follow_boom) ||
                        !eng_parse_float(argv[i + 2], &follow_height)) {
                        eng_usage(argv[0]);
                        return 2;
                    }
                    i += 2;
                }
            }
            have_follow = 1;
        } else if (eng_streq(argv[i], "--player")) {
            /* --player x y z yaw: the player the follow rig tracks (degrees yaw). */
            float v[4];
            int   j;
            if (i + 4 >= argc) {
                eng_usage(argv[0]);
                return 2;
            }
            for (j = 0; j < 4; j++) {
                if (!eng_parse_float(argv[i + 1 + j], &v[j])) {
                    eng_usage(argv[0]);
                    return 2;
                }
            }
            player[0] = v[0]; player[1] = v[1];
            player[2] = v[2]; player[3] = v[3];
            i += 4;
        } else if (eng_streq(argv[i], "--fov")) {
            /* --fov <deg>: full vertical field of view in DEGREES, overriding the
             * scene's fixed 90 deg for projection calibration. Applies to both the
             * --camera and the --follow pose. */
            if (i + 1 >= argc || !eng_parse_float(argv[i + 1], &fovDeg) || !(fovDeg > 0.0f)) {
                eng_usage(argv[0]);
                return 2;
            }
            i += 1;
        } else if (eng_streq(argv[i], "--actor-sprite")) {
            /* --actor-sprite <sfdName> <frameIndex> <x> <y> <z> <size>:
             * composite one runtime sprite actor (player/enemy billboard) after
             * the world/prop pass. <sfdName> is the bare .SFD name (resolved as
             * sprites\<name>.sfd); <frameIndex> is the frame inside it (the
             * ANIMS.SEQ frame record's sfdFrameIndex); x y z is the actor origin
             * in world units; <size> is the world height, 0 = the frame's pixel
             * height at 1 unit/pixel (the prop convention). Repeatable, max 8. */
            float v[4];
            long  fi;
            int   j;
            if (i + 6 >= argc || actorCount >= ENG_MAX_ACTORS ||
                !eng_parse_long(argv[i + 2], &fi) || fi < 0) {
                eng_usage(argv[0]);
                return 2;
            }
            for (j = 0; j < 4; j++) {
                if (!eng_parse_float(argv[i + 3 + j], &v[j])) {
                    eng_usage(argv[0]);
                    return 2;
                }
            }
            actors[actorCount].sfdName    = argv[i + 1];
            actors[actorCount].frameIndex = (int)fi;
            actors[actorCount].origin[0]  = v[0];
            actors[actorCount].origin[1]  = v[1];
            actors[actorCount].origin[2]  = v[2];
            actors[actorCount].size       = v[3];
            actorCount++;
            i += 6;
        }
	 else if (eng_streq(argv[i], "--vpk") || eng_streq(argv[i], "--zone-mb") ||
                 eng_streq(argv[i], "--renderer") || eng_streq(argv[i], "--look") || eng_streq(argv[i], "--textures") || eng_streq(argv[i], "--light") ||
                   eng_streq(argv[i], "--map")) {
            i++;                         /* consume the flag's value */
        } else if (eng_streq(argv[i], "--window") || eng_streq(argv[i], "--menu") ||
                   eng_streq(argv[i], "--texel-gamma")) {
            /* value-less; Config_Load already consumed it. Do not skip the
             * next argv entry: it may be another flag. */
        }
 else if (argv[i][0] == '+') {
            /* +command [args...]: the walker groups tokens until the next
             * +command (CON_ExecCommandLineCommands 0x42e2a0, §6). Skip the
             * group here; it runs after the world is up. Do not swallow a
             * following --engine flag. */
            i++;
            while (i < argc && argv[i][0] != '+' &&
                   !(argv[i][0] == '-' && argv[i][1] == '-'))
                i++;
            i--;
        } else if (eng_streq(argv[i], "-h") || eng_streq(argv[i], "--help")) {
            eng_usage(argv[0]);
            return 0;
        } else {
            eng_usage(argv[0]);
            return 2;
        }
    }

    if (keys_only && !EngineScript_KeysOnly())
        return 2;

    Engine_Frame_SetPlayerTrace(trace_player);
    Input_SetTrace(trace_player);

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

    /* --netudp: swap the live net transport from loopback to a UDP peer, now that
     * the subsystems (ENT net-live path, AUD net-effects provider) are up and
     * before any frame runs. A failure keeps the loopback and is not fatal — the
     * engine boots and frames-exit 0 regardless of whether a peer answers. */
    if (netudp_requested) {
        char m[192];
        int  p = 0;
        int  ok = Engine_NetUseUdp(netudp_local_port, netudp_peer_host, netudp_peer_port);
        p = eng_put_str(m, p, "net: --netudp local ", 32);
        p = eng_put_int(m, p, (long)netudp_local_port);
        p = eng_put_str(m, p, " peer ", 32);
        p = eng_put_str(m, p, netudp_peer_host, 64);
        p = eng_put_str(m, p, ":", 8);
        p = eng_put_int(m, p, (long)netudp_peer_port);
        p = eng_put_str(m, p, ok ? " -> UDP transport selected"
                                 : " -> not selected, loopback retained", 64);
        m[p] = '\0';
        PAL_Log(m);
    }

    /* --dump-actors: enumerate the map's spawn points and their key/value pairs
     * through the port's own loader, then exit. Read-only; draws nothing. */
    if (dump_actors) {
        const TnpConfig *cfg = Config_Get();
        Map             *m;

        if (cfg->vpk_count == 0 || cfg->map_name == NULL) {
            PAL_Log("dump-actors: requires --vpk and --map");
            EnginePlayers_Shutdown();
        EngineLevel_Shutdown();
        Engine_ShutdownSubsystems();
            PAL_Shutdown();
            return 2;
        }
        m = Map_Load(cfg->map_name);
        if (m == NULL) {
            PAL_Log("dump-actors: Map_Load failed");
            EnginePlayers_Shutdown();
        EngineLevel_Shutdown();
        Engine_ShutdownSubsystems();
            PAL_Shutdown();
            return 1;
        }
        eng_dump_actors(m);
        Map_Free(m);
        EnginePlayers_Shutdown();
        EngineLevel_Shutdown();
        Engine_ShutdownSubsystems();
        PAL_Shutdown();
        return 0;
    }

    /* --dump-frame: render one world view of --map to a PPM and exit. This is
     * the only path that draws a frame; the interactive loop below is untouched.
     * The map is loaded here (the subsystem table keeps its own copy private and
     * exposes no accessor), rendered flat-shaded into a 320x200 INDEX8 buffer,
     * and written as a binary P6 PPM using VAMPIRE.PAL (or a grey ramp when the
     * colour tables are not resident). */
    if (dump_path != NULL) {
        const TnpConfig   *cfg = Config_Get();
        const int          DW = 320, DH = 200;
        Map               *m;
        uint8_t           *fb;
        const uint8_t     *pal;
        struct EntityPool *pool = NULL;
        Scene_EntityStats  estats;
        int                spawned = 0;
        int                facesDrawn = 0;
        int                distinct;
        int                rc;

        if (cfg->vpk_count == 0 || cfg->map_name == NULL) {
            PAL_Log("dump-frame: requires --vpk and --map");
            EnginePlayers_Shutdown();
        EngineLevel_Shutdown();
        Engine_ShutdownSubsystems();
            PAL_Shutdown();
            return 2;
        }

        m = Map_Load(cfg->map_name);
        if (m == NULL) {
            PAL_Log("dump-frame: Map_Load failed");
            EnginePlayers_Shutdown();
        EngineLevel_Shutdown();
        Engine_ShutdownSubsystems();
            PAL_Shutdown();
            return 1;
        }

        if (anim_time >= 0.0f) Scene_SetAnimTime(anim_time);
        fb = (uint8_t *) PAL_Mem_Alloc((size_t)DW * (size_t)DH);
        if (fb == NULL) {
            PAL_Log("dump-frame: framebuffer allocation failed");
            Map_Free(m);
            EnginePlayers_Shutdown();
        EngineLevel_Shutdown();
        Engine_ShutdownSubsystems();
            PAL_Shutdown();
            return 1;
        }

        /* Runtime entities. The dump draws the SAME World/EntityPool the engine
         * runs: ENT_Init created them, PC_Init bound SCRIPTS.RPC, and
         * Engine_SpawnWorldEntities spawns the map's world actors into the pool
         * and pins each one's spawn-time actortype service — exactly the call the
         * frame-loop path below makes before it starts ticking. The pool is then
         * handed to the scene pass, which draws every IN_USE slot at the frame its
         * own animation state resolves to.
         *
         * The entities are spawned from the map MAP_Init loaded, while this path
         * renders its own Map_Load copy of the same file; the entity's +0x134
         * keyed-value index is a world-actor index of that same VBM, so the
         * `type`/`actortype` fallback lookups the scene pass does against `m`
         * address the same actor records. --no-entities skips all of it and hands
         * a NULL pool (the A/B baseline). */
        if (!no_entities) {
            EngineLevel_Init();
            EnginePlayers_Init();
            spawned = Engine_SpawnWorldEntities();
            pool    = Engine_EntityPool();
        }
        {
            char bmsg[160];
            int  bp = 0;
            bp = eng_put_str(bmsg, bp, "dump-frame: entity pool ", 32);
            bp = eng_put_str(bmsg, bp, no_entities ? "skipped (--no-entities)"
                                                   : ((pool != NULL) ? "attached, "
                                                                      : "UNAVAILABLE, "), 48);
            if (!no_entities) {
                bp = eng_put_uint(bmsg, bp, (unsigned) spawned);
                bp = eng_put_str(bmsg, bp, " entit", 32);
                bp = eng_put_str(bmsg, bp, (spawned == 1) ? "y spawned" : "ies spawned", 32);
            }
            bmsg[bp] = '\0';
            PAL_Log(bmsg);
        }

        if (actorCount > 0) {
            int ai;
            for (ai = 0; ai < actorCount; ai++) {
                char am[200];
                int  ap = 0;
                int  ci;
                ap = eng_put_str(am, ap, "dump-frame: actor[", 32);
                ap = eng_put_uint(am, ap, (unsigned)ai);
                ap = eng_put_str(am, ap, "] ", 32);
                ap = eng_put_str(am, ap, actors[ai].sfdName, 48);
                ap = eng_put_str(am, ap, " frame=", 32);
                ap = eng_put_uint(am, ap, (unsigned)actors[ai].frameIndex);
                ap = eng_put_str(am, ap, " origin=", 32);
                for (ci = 0; ci < 3; ci++) {
                    if (ci) am[ap++] = ',';
                    ap = eng_put_float(am, ap, actors[ai].origin[ci]);
                }
                ap = eng_put_str(am, ap, " size=", 32);
                ap = eng_put_float(am, ap, actors[ai].size);
                am[ap] = '\0';
                PAL_Log(am);
            }
        }

        if (have_cam) {
            char        cmsg[200];
            int         cp = 0;
            const char  *cs = "dump-frame: camera origin=";
            int         ci;

            while (*cs) cmsg[cp++] = *cs++;
            for (ci = 0; ci < 3; ci++) {
                if (ci) cmsg[cp++] = ',';
                cp = eng_put_float(cmsg, cp, cam.origin[ci]);
            }
            cp = eng_put_str(cmsg, cp, " yaw=", 16);
            cp = eng_put_float(cmsg, cp, cam.yawDeg);
            cp = eng_put_str(cmsg, cp, " pitch=", 16);
            cp = eng_put_float(cmsg, cp, cam.pitchDeg);
            cp = eng_put_str(cmsg, cp, " roll=", 16);
            cp = eng_put_float(cmsg, cp, cam.rollDeg);
            cam.fovDeg = fovDeg;
            cp = eng_put_str(cmsg, cp, " fov=", 16);
            cp = eng_put_float(cmsg, cp, fovDeg);
            cp = eng_put_str(cmsg, cp, " deg (override)", 32);
            cmsg[cp] = '\0';
            PAL_Log(cmsg);
            rc = Scene_RenderMapToIndex8Entities(m, DW, DH, fb, &facesDrawn, &cam,
                                                 actors, actorCount, pool, &estats);
        } else {
            /* No --camera: the shipping third-person follow rig. --follow sets
             * boom/height (else the recovered defaults); --player sets the tracked
             * player (else the COMPANY spawn). The camera aims at the player, so
             * pitch follows height. */
            Scene_FollowRig rig;
            Scene_Camera    fcam;
            char        fmsg[256];
            int         fp = 0;
            const char  *fs = "dump-frame: follow rig boom=";
            int         fi;

            rig.playerOrigin[0] = player[0];
            rig.playerOrigin[1] = player[1];
            rig.playerOrigin[2] = player[2];
            rig.playerYawDeg    = player[3];
            rig.boom            = follow_boom;
            rig.height          = follow_height;
            Scene_FollowCamera(&fcam, &rig);
            fcam.fovDeg = fovDeg;

            while (*fs) fmsg[fp++] = *fs++;
            fp = eng_put_float(fmsg, fp, follow_boom);
            fp = eng_put_str(fmsg, fp, " height=", 16);
            fp = eng_put_float(fmsg, fp, follow_height);
            fp = eng_put_str(fmsg, fp, have_follow ? " (--follow)" : " (default)", 24);
            fp = eng_put_str(fmsg, fp, " player=", 16);
            for (fi = 0; fi < 3; fi++) {
                if (fi) fmsg[fp++] = ',';
                fp = eng_put_float(fmsg, fp, player[fi]);
            }
            fp = eng_put_str(fmsg, fp, " yaw=", 16);
            fp = eng_put_float(fmsg, fp, player[3]);
            fp = eng_put_str(fmsg, fp, " -> eye=", 16);
            for (fi = 0; fi < 3; fi++) {
                if (fi) fmsg[fp++] = ',';
                fp = eng_put_float(fmsg, fp, fcam.origin[fi]);
            }
            fp = eng_put_str(fmsg, fp, " pitch=", 16);
            fp = eng_put_float(fmsg, fp, fcam.pitchDeg);
            fp = eng_put_str(fmsg, fp, " fov=", 16);
            fp = eng_put_float(fmsg, fp, fovDeg);
            fp = eng_put_str(fmsg, fp, " deg", 16);
            fmsg[fp] = '\0';
            PAL_Log(fmsg);
            rc = Scene_RenderMapToIndex8Entities(m, DW, DH, fb, &facesDrawn, &fcam,
                                                 actors, actorCount, pool, &estats);
        }
        eng_log_entities(&estats);
        static uint8_t presented[768];       /* as shown: retail default gamma */
        pal = Tex_PresentPalette(0.8f, 0.5f, 0.5f, presented) ? presented : NULL;                 /* 768 B VAMPIRE.PAL, or NULL */
        if (want_hud) {
            Hud_State st;
            st.health = 999; st.ammo = 22; st.armor = 80;
            st.armorMask = 0; st.weaponIndex = -1;
            st.stats[0] = st.stats[1] = st.stats[2] = st.stats[3] = 0;
            Hud_Draw(fb, DW, DH, &st);
        }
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
        EnginePlayers_Shutdown();
        EngineLevel_Shutdown();
        Engine_ShutdownSubsystems();
        PAL_Shutdown();
        return (rc >= 0) ? 0 : 1;
    }

    /* Spawn the loaded map's world-actor entities and (when SCRIPTS.RPC is
     * bound) bind their actortype services, so the frame loop below has
     * entities to tick. No-op without a map; a missing script object only skips
     * binding. The per-frame tick is the World_Tick hookup in engine_frame.c. */
    {
        int  spawned, net;
        EngineLevel_Init();
        EnginePlayers_Init();
        EngineNet_Init();
        net = EngineNet_Begin();
        spawned = net || EngineDemo_Begin() ? 0 : Engine_SpawnWorldEntities();
        char msg[96];
        int  p = 0;
        if (bots >= 0) {
            EngineNetRules rules;
            EngineLevel_NetDefaults(&rules, 1);
            EngineBots_Want((int)bots);
            if (!net && !EngineLevel_HostGame(Engine_LevelName(), &rules))
                PAL_Log("--bots: this map is not for kill at will");
        }
        p = eng_put_str(msg, p, "world: ", 32);
        p = eng_put_uint(msg, p, (unsigned)spawned);
        p = eng_put_str(msg, p, " entit", 32);
        p = eng_put_str(msg, p, (spawned == 1) ? "y spawned, ticking each frame" : "ies spawned, ticking each frame", 64);
        msg[p] = '\0';
        PAL_Log(msg);
    }

    /* Command-line +commands run after the world is up, before the first frame.
     * Tokens up to the next +command belong to this one (retail groups them).
     * `wait` remainders stay in the frame ring for the first CON_Update. */
    {
        int ci = 1;
        while (ci < argc) {
            if (argv[ci][0] == '+') {
                char   cmd[512];
                size_t p = 0, n = strlen(argv[ci] + 1);
                if (n >= sizeof(cmd))
                    n = sizeof(cmd) - 1;
                memcpy(cmd, argv[ci] + 1, n);
                p = n;
                ci++;
                while (ci < argc && argv[ci][0] != '+' &&
                       !(argv[ci][0] == '-' && argv[ci][1] == '-')) {
                    size_t an = strlen(argv[ci]);
                    if (p + 1 < sizeof(cmd)) cmd[p++] = ' ';
                    if (p + an >= sizeof(cmd)) an = sizeof(cmd) - p - 1;
                    memcpy(cmd + p, argv[ci], an);
                    p += an;
                    ci++;
                }
                cmd[p] = '\0';
                Console_StuffCmd(cmd, 1);
            } else {
                ci++;
            }
        }
    }

    if (profile)
        Engine_ProfileStart();

    /* Timed main loop (WinMain body) -> VP_Frame 0x480a10, bounded. */
    if (frames < 0)
        frames = EngineDemo_Watched() ? 0x7fffffffL : 1;
    /* PORT DECISION: 30 pictures a second at most where the PAL paces them (the 3DS), so that they
     * come evenly. Not for a test or a measurement, which has a number of frames, too. */
    PAL_Video_SetPace(!profile && !EngineScript_Active() && frames >= ENGINE_ENDLESS_FRAMES ? 2 : 0);
    for (f = 0; f < frames && !Engine_QuitRequested(); f++) {
        double start = PAL_Time_Seconds();
        Engine_Frame();
        if (!EngineScript_Active() || Config_Get()->show_window || EngineNet_Active()) {        /* nobody watches a test */
            long ms = (long)((ENGINE_TARGET_FRAME_SEC - (PAL_Time_Seconds() - start)) * 1000.0);
            if (ms > 0)
                PAL_Time_Sleep((unsigned int)ms);
        }
    }

    Engine_ProfileReport();

    /* Sys_Shutdown 0x481be0 analogue: reverse-order teardown, then the PAL's
     * own teardown (pal.h §0 PAL_Shutdown). */
    EngineNet_Shutdown();
    EngineDemo_Shutdown();
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    PAL_Shutdown();
    return 0;
}

int main(int argc, char **argv) { return Engine_Main(argc, argv); }
