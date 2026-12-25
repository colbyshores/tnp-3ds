/*
 * config.c — argv -> TnpConfig (see config.h for the contract and the citations).
 *
 * Hand-rolled string handling, for the same reason engine_frame.c hand-rolls its
 * stat line and resource.c hand-rolls its log lines: the engine objects must not
 * reference libc, so `make boundary` sees PAL_* and the shared codec and nothing
 * else. Every helper here is bounded and NUL-terminates; none of them reads past
 * a caller-supplied capacity.
 *
 * The parse is deliberately dumb — a flat scan, last flag wins, unknown
 * arguments ignored — because it mirrors what it replaces: Sys_InitCommandLine
 * 0x4812c0, the original's command-line entry (research/notes/names/console.csv),
 * which likewise collected argv before VP_Init 0x4812e0 brought the subsystems up.
 * There is no config file here: Phase 2 found the retail configs to be literal
 * disk files read by the console layer (`exec` -> DISK_AllocLoad, userdef.cfg raw
 * fopen) and that belongs to CON_*, subsystem #11, not to boot (docs/
 * PHASE2-FINDINGS.md §4 "Console config").
 *
 * Provenance: original.
 */
#include "config.h"

#include "resource/resource.h" /* RES_MAX_PACKS, tied to CONFIG_MAX_PACKS below */

#include "pal.h"

/* The config list and the mount table have to agree on the ceiling or a list
 * that parses would fail to mount. Mechanical, not documentation: */
_Static_assert(CONFIG_MAX_PACKS == RES_MAX_PACKS,
               "CONFIG_MAX_PACKS must equal RES_MAX_PACKS");

/* --zone-mb counts mebibytes, so bytes = N << CONFIG_ZONE_SHIFT. */
#define CONFIG_ZONE_SHIFT 20u

#define CONFIG_ZONE_DEFAULT_BYTES \
    ((size_t)CONFIG_DEFAULT_ZONE_MB << CONFIG_ZONE_SHIFT)

typedef struct {
    TnpConfig pub;                    /* what Config_Get hands out            */
    char      paths[CONFIG_MAX_PACKS][CONFIG_PATH_CAP];
                                      /* storage pub.vpk_paths points into    */
    char      map[CONFIG_PATH_CAP];   /* storage pub.map_name points into     */
} config_state_t;

/*
 * Static storage, so `pub.vpk_paths[]` can be plain `const char *` into buffers
 * that outlive every reader (the mount copies each one again into its own
 * state). Initialised to the defaults so Config_Get() is meaningful before
 * Config_Load().
 */
static config_state_t cfg = {
    { .gpu = -1, .look = -1, .textures = -1, .zone_bytes = CONFIG_ZONE_DEFAULT_BYTES },
    { { 0 } },
    { 0 }
};

/* --- bounded string helpers ------------------------------------------------- */

static int cfg_streq(const char *a, const char *b)
{
    while (*a && *b) {
        if (*a != *b)
            return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static void cfg_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;

    if (cap == 0)
        return;
    while (src[i] != '\0' && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/* Decimal only, no sign, no leading space, no overflow past unsigned long. */
static int cfg_parse_ulong(const char *s, unsigned long *out)
{
    unsigned long v = 0;
    int seen = 0;

    if (s == NULL || *s == '\0')
        return 0;
    while (*s != '\0') {
        if (*s < '0' || *s > '9')
            return 0;
        if (v > (0xFFFFFFFFUL - 9UL) / 10UL)
            return 0;
        v = v * 10UL + (unsigned long)(*s - '0');
        seen = 1;
        s++;
    }
    if (!seen)
        return 0;
    *out = v;
    return 1;
}

static void cfg_append(char *dst, size_t cap, size_t *pos, const char *src)
{
    size_t i = 0;

    while (src[i] != '\0' && *pos + 1 < cap)
        dst[(*pos)++] = src[i++];
    dst[*pos] = '\0';
}

static void cfg_append_ulong(char *dst, size_t cap, size_t *pos, unsigned long v)
{
    char tmp[24];
    int n = 0;

    if (v == 0)
        tmp[n++] = '0';
    while (v > 0) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0 && *pos + 1 < cap)
        dst[(*pos)++] = tmp[--n];
    dst[*pos] = '\0';
}

/* One log line, "CONFIG: <what> <detail>". */
static void cfg_log(const char *what, const char *detail)
{
    char line[CONFIG_PATH_CAP + 96];
    size_t p = 0;

    cfg_append(line, sizeof(line), &p, "CONFIG: ");
    cfg_append(line, sizeof(line), &p, what);
    if (detail != NULL) {
        cfg_append(line, sizeof(line), &p, " ");
        cfg_append(line, sizeof(line), &p, detail);
    }
    PAL_Log(line);
}

/*
 * One pack line. With a single --vpk this reads exactly as it always did
 * ("CONFIG: vpk <path>"); only a multi-pack run gains the [n] search-order
 * index, so the single-pack boot log is unchanged.
 */
static void cfg_log_pack(int index, const char *path, int indexed)
{
    char line[CONFIG_PATH_CAP + 96];
    size_t p = 0;

    cfg_append(line, sizeof(line), &p, "CONFIG: vpk");
    if (indexed) {
        cfg_append(line, sizeof(line), &p, "[");
        cfg_append_ulong(line, sizeof(line), &p, (unsigned long)index);
        cfg_append(line, sizeof(line), &p, "]");
    }
    cfg_append(line, sizeof(line), &p, " ");
    cfg_append(line, sizeof(line), &p, path);
    PAL_Log(line);
}

static void cfg_log_zone(const char *what, unsigned long value, const char *unit)
{
    char line[128];
    size_t p = 0;

    cfg_append(line, sizeof(line), &p, "CONFIG: ");
    cfg_append(line, sizeof(line), &p, what);
    cfg_append_ulong(line, sizeof(line), &p, value);
    cfg_append(line, sizeof(line), &p, unit);
    PAL_Log(line);
}

/* --- public ---------------------------------------------------------------- */

config_result Config_Load(int argc, char **argv)
{
    int scripted = 0;
    int i;

    cfg.pub.vpk_count = 0;
    for (i = 0; i < CONFIG_MAX_PACKS; i++)
        cfg.pub.vpk_paths[i] = NULL;
    cfg.pub.map_name = NULL;
    cfg.pub.show_window = 0;
    cfg.pub.gpu = -1;
    cfg.pub.look = cfg.pub.textures = -1;
    cfg.pub.light = 0;
    cfg.pub.texel_gamma = 0;
    cfg.pub.start_menu = 0;
    cfg.pub.zone_bytes = CONFIG_ZONE_DEFAULT_BYTES;
    for (i = 0; i < CONFIG_MAX_PACKS; i++)
        cfg.paths[i][0] = '\0';
    cfg.map[0] = '\0';

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];

        if (arg == NULL)
            continue;

        if (cfg_streq(arg, "--vpk")) {
            const char *value = (i + 1 < argc) ? argv[i + 1] : NULL;
            int slot;

            if (value == NULL || value[0] == '\0') {
                cfg_log("--vpk needs a path", "(nothing supplied)");
                return CONFIG_ERROR;
            }
            /* Strict, not truncating: a pack that is silently dropped makes
             * every name only it holds resolve to nothing, far from here. */
            if (cfg.pub.vpk_count >= CONFIG_MAX_PACKS) {
                char why[CONFIG_PATH_CAP + 96];
                size_t w = 0;

                cfg_append(why, sizeof(why), &w, "--vpk was given more than ");
                cfg_append_ulong(why, sizeof(why), &w, (unsigned long)CONFIG_MAX_PACKS);
                cfg_append(why, sizeof(why), &w, " times; this one is refused:");
                cfg_append(why, sizeof(why), &w, " ");
                cfg_append(why, sizeof(why), &w, value);
                cfg_log(why, NULL);
                return CONFIG_ERROR;
            }
            slot = cfg.pub.vpk_count;
            cfg_copy(cfg.paths[slot], sizeof(cfg.paths[slot]), value);
            cfg.pub.vpk_paths[slot] = cfg.paths[slot];
            cfg.pub.vpk_count++;
            i++;
        } else if (cfg_streq(arg, "--map")) {
            const char *value = (i + 1 < argc) ? argv[i + 1] : NULL;

            if (value == NULL || value[0] == '\0') {
                cfg_log("--map needs a name", "(nothing supplied)");
                return CONFIG_ERROR;
            }
            cfg_copy(cfg.map, sizeof(cfg.map), value);
            cfg.pub.map_name = cfg.map;
            i++;
        } else if (cfg_streq(arg, "--window")) {
            cfg.pub.show_window = 1;
        } else if (cfg_streq(arg, "--renderer") && i + 1 < argc) {
            cfg.pub.gpu = cfg_streq(argv[++i], "gpu");
        } else if (cfg_streq(arg, "--textures") && i + 1 < argc) {
            i++;
            cfg.pub.textures = cfg_streq(argv[i], "hd");
        } else if (cfg_streq(arg, "--look") && i + 1 < argc) {
            i++;
            cfg.pub.look = cfg_streq(argv[i], "combined");
        } else if (cfg_streq(arg, "--light") && i + 1 < argc) {
            unsigned long percent = 0;

            if (!cfg_parse_ulong(argv[++i], &percent) || percent < 10 || percent > 800) {
                PAL_Log("CFG: --light takes a number from 10 to 800");
                return CONFIG_ERROR;
            }
            cfg.pub.light = (int)percent;
        } else if (cfg_streq(arg, "--texel-gamma")) {
            cfg.pub.texel_gamma = 1;
        } else if (cfg_streq(arg, "--menu")) {
            cfg.pub.start_menu = 1;
        } else if (cfg_streq(arg, "--script") || cfg_streq(arg, "--demo-follow")) {
            scripted = 1;
        } else if (cfg_streq(arg, "--zone-mb")) {
            const char *value = (i + 1 < argc) ? argv[i + 1] : NULL;
            unsigned long mb = 0;

            if (!cfg_parse_ulong(value, &mb) || mb < 1UL || mb > CONFIG_MAX_ZONE_MB) {
                char why[96];
                size_t w = 0;

                cfg_append(why, sizeof(why), &w,
                           "--zone-mb needs a whole number of MiB from 1 to ");
                cfg_append_ulong(why, sizeof(why), &w, (unsigned long)CONFIG_MAX_ZONE_MB);
                cfg_append(why, sizeof(why), &w, " (inclusive)");
                cfg_log(why, NULL);
                return CONFIG_ERROR;
            }
            cfg.pub.zone_bytes = (size_t)mb << CONFIG_ZONE_SHIFT;
            i++;
        }
        /* Every other argument belongs to someone else — --frames N and --help
         * are Engine_Main's — and is deliberately left alone here. */
    }

    cfg.pub.user_settings = !scripted && (cfg.pub.show_window || cfg.pub.start_menu);

    /* Positive heartbeat, not silence: an unmounted pack and a pack mounted
     * empty must never look the same on the log (see config.h, pattern note).
     * The order the packs are logged in IS the resource search order, so say so
     * when there is more than one. */
    if (cfg.pub.vpk_count > 0) {
        int indexed = cfg.pub.vpk_count > 1;
        for (i = 0; i < cfg.pub.vpk_count; i++)
            cfg_log_pack(i, cfg.pub.vpk_paths[i], indexed);
        if (indexed) {
            char why[64];
            size_t w = 0;

            cfg_append_ulong(why, sizeof(why), &w, (unsigned long)cfg.pub.vpk_count);
            cfg_append(why, sizeof(why), &w, " packs, searched in this order");
            cfg_log(why, NULL);
        }
    } else {
        cfg_log("no --vpk supplied: resource subsystem will be disabled", NULL);
    }
    if (cfg.pub.map_name != NULL)
        cfg_log("map", cfg.pub.map_name);
    cfg_log_zone("main zone ",
                 (unsigned long)(cfg.pub.zone_bytes >> CONFIG_ZONE_SHIFT), " MiB");

    return CONFIG_OK;
}

const TnpConfig *Config_Get(void)
{
    return &cfg.pub;
}
