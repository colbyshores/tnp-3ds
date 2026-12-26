/*
 * engine_players.c — see engine_players.h.
 *
 * PORT DECISIONS
 *   PD-EP1 The player at this machine has record 0 and net id 1 where the game is run. Text and
 *          PDD requests for any other record go to EnginePlayersRemote, never to this screen.
 *   PD-EP2 A song starts when the script asks for it. Retail records the number and
 *          starts it when the client enters the level (0x47c400).
 *   PD-EP4 With no start spot the `startSpot` prim fails and the player stays where he is.
 *          Retail (0x497fb0) sends him to the origin, inside solid space (see PD-EL8).
 *   PD-EP3 The synth is opened the first time MIDI_ACTIVE is on, not at boot, so a
 *          silent configuration never touches the audio device.
 *   PD-EP5 Retail starts with cd_active 1 and midi_active 0. Without CD tracks that would be
 *          silence, so the port starts with MIDI_ACTIVE 1. The first time tracks are there it
 *          is set to 0, as in retail, and back when they are gone. cd_found (archived)
 *          remembers which, so that a later choice of the player stands.
 *
 * Provenance: spec-derived (GPL v2 posture), see engine_players.h.
 */
#include "engine_players.h"
#include "hud/hud_statbar.h"

#include <stdio.h>
#include <string.h>

#include "console/console.h"
#include "engine_bots.h"
#include "engine_camera.h"
#include "engine_flic.h"
#include "engine_level.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "input/inventory.h"
#include "net/stat.h"
#include "net/stat_live.h"
#include "input/input.h"
#include "pal.h"
#include "pcode/prims.h"
#include "pcode/prims_player.h"
#include "resource/resource.h"
#include "world/world.h"
#include "world/world_level.h"

#define LOCAL_NET_ID 1

static WorldPlayers g_players;
static int          g_up;
static int          g_camera_target = -1;
static EnginePdd    g_pdd;
static int          g_local;                /* the player at this machine */
static EnginePlayersRemote g_remote;
static struct { EngineCommand cmd; int handicap, away; } g_seat[ENGINE_PLAYERS_MAX];


/* ---- music ---------------------------------------------------------------- */

static struct {
    int   song;             /* requested */
    int   started;          /* the song handed to the synth, 0 = none */
    int   opened;           /* 1 synth open, -1 unavailable */
    float volume;
    int   paused;
    struct {
        int   opened;       /* 1 tracks found, -1 none */
        int   song;         /* the song whose track was started, 0 = none */
        int   track;        /* to repeat or to follow when it ends, 0 = stopped */
        int   paused;       /* cd_pause */
        float volume;
    } cd;
} g_music;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* TEXT\MUSIC.TXT: `<song> <cd track> "<midi file>"` per line, ';' comments. */
static int song_file(int song, char *out, size_t cap, int *track)
{
    void       *buf = NULL;
    size_t      len = 0, i = 0;
    const char *t;
    int         found = 0;

    if (Resource_LoadFile("TEXT\\MUSIC.TXT", &buf, &len) != RESOURCE_OK || buf == NULL)
        return 0;
    t = (const char *)buf;
    while (i < len && !found) {
        int    id = 0, digits = 0;
        size_t n = 0;

        while (i < len && (t[i] == ' ' || t[i] == '\t'))
            i++;
        for (; i < len && t[i] >= '0' && t[i] <= '9' && digits < 6; i++, digits++)
            id = id * 10 + (t[i] - '0');
        if (digits > 0 && id == song) {
            for (id = 0; i < len && t[i] != '"' && t[i] != '\n'; i++)
                if (t[i] >= '0' && t[i] <= '9' && id < 1000)
                    id = id * 10 + (t[i] - '0');
            *track = id;
            for (i++; i < len && t[i] != '"' && t[i] != '\n' && n + 1 < cap; i++)
                out[n++] = t[i];
            out[n] = '\0';
            found = n > 0;
            /* MUSIC.TXT says "transit"; the pack's file is TRANSITM.MDS (retail never
             * noticed: it played the CD track). PORT: use the file that exists. */
            if (found && EngineLevel_SameName(out, "transit") && cap > 8)
                strncpy(out, "TRANSITM", cap);
        }
        while (i < len && t[i] != '\n')
            i++;
        i++;
    }
    Resource_Free(buf);
    return found;
}

static void music_start(void)
{
    char     path[64] = "MUSIC\\", name[32];
    void    *mds = NULL;
    size_t   len = 0;
    int      track;
    pal_result r;

    g_music.started = g_music.song;     /* one attempt per request */
    if (!song_file(g_music.song, name, sizeof name, &track)) {
        PAL_Log("MUSIC: song number not in TEXT\\MUSIC.TXT");
        return;
    }
    strncat(path, name, sizeof path - strlen(path) - 1u);
    strncat(path, ".MDS", sizeof path - strlen(path) - 1u);
    if (Resource_LoadFile(path, &mds, &len) != RESOURCE_OK || mds == NULL) {
        PAL_Log("MUSIC: song file missing");
        return;
    }
    /* The PAL plays the game's own .MDS container and keeps its own copy. */
    r = PAL_MIDI_Play((const uint8_t *)mds, len);
    Resource_Free(mds);
    if (r != PAL_OK) {
        PAL_Log("MUSIC: the synth did not accept the song");
        return;
    }
    PAL_MIDI_SetVolume(g_music.volume);
}

/* ---- CD tracks ---- */

static void cd_find(void)
{
    static const char *const dirs[] = { "Music", "MUSIC", "music" };
    char                     root[512], dir[600];
    ConsoleCvar             *midi = Console_FindVariable("MIDI_ACTIVE");
    ConsoleCvar             *was = Console_FindVariable("cd_found");
    size_t                   d;
    int                      n;

    g_music.cd.opened = -1;
    g_music.cd.volume = Console_GetFloat("CD_VOLUME", 0.2f);
    for (n = 0; g_music.cd.opened < 0 && Engine_MediaRoot(n, root, sizeof root); n++)
        for (d = 0; g_music.cd.opened < 0 && d < sizeof dirs / sizeof dirs[0]; d++) {
            snprintf(dir, sizeof dir, "%s/%s", root, dirs[d]);
            PAL_CD_SetSource(dir);
            if (PAL_CD_Init() == PAL_OK)
                g_music.cd.opened = 1;
        }
    if (g_music.cd.opened > 0) {
        char line[660];
        snprintf(line, sizeof line, "MUSIC: CD tracks up to %d in %s", PAL_CD_TrackCount(), dir);
        PAL_Log(line);
        PAL_CD_SetVolume(g_music.cd.volume);
    }
    if (midi == NULL || was == NULL || (Console_CvarValue(was) != 0.0f) == (g_music.cd.opened > 0))
        return;                                 /* PD-EP5 */
    (void)Console_SetFloat(was, g_music.cd.opened > 0 ? 1.0f : 0.0f);
    (void)Console_SetFloat(midi, g_music.cd.opened > 0 ? 0.0f : Console_GetFloat("CD_ACTIVE", 1.0f));
}

/* One attempt; a track that cannot be played is not tried again and again. */
static void cd_play(int track)
{
    g_music.cd.paused = 0;
    g_music.cd.track = PAL_CD_Play(track) == PAL_OK ? PAL_CD_Track() : 0;
    if (g_music.cd.track == 0)
        PAL_Log("MUSIC: cannot play the CD track");
}

static void cd_update(void)
{
    const int   active = Console_GetFloat("CD_ACTIVE", 0.0f) != 0.0f;
    const float volume = Console_GetFloat("CD_VOLUME", 0.2f);
    char        name[32];
    int         track = 2;                      /* of a number that is not in the list */

    if (g_music.cd.opened == 0)
        cd_find();
    if (g_music.cd.opened < 0)
        return;
    if (volume != g_music.cd.volume) {
        g_music.cd.volume = volume;
        PAL_CD_SetVolume(volume);
    }
    if (!active) {
        if (g_music.cd.song != 0 || g_music.cd.track != 0)
            PAL_CD_Stop();
        g_music.cd.song = g_music.cd.track = 0;
    } else if (g_music.song != 0 && g_music.cd.song != g_music.song) {
        g_music.cd.song = g_music.song;
        (void)song_file(g_music.song, name, sizeof name, &track);
        cd_play(track);
    } else if (g_music.cd.track != 0 && !g_music.cd.paused && !PAL_CD_IsPlaying()) {
        /* 0x4a2380: over; again, or the next one and the first after the last */
        track = g_music.cd.track;
        if (Console_GetFloat("cd_repeat", 1.0f) == 0.0f)
            track = track < PAL_CD_TrackCount() ? track + 1 : 1;
        cd_play(track);
    }
}

static int cd_ready(void)
{
    return g_music.cd.opened > 0 && Console_GetFloat("CD_ACTIVE", 0.0f) != 0.0f;
}
static void cmd_cd_play(int argc, char **argv)          /* 0x4a30a0 */
{
    int         track = 0;
    const char *c;

    for (c = argc > 1 ? argv[1] : ""; *c >= '0' && *c <= '9' && track < 100; c++)
        track = track * 10 + (*c - '0');
    if (argc < 2)
        PAL_Log("usage:  CD_PLAY <track>");
    else if (*c != '\0' || track < 1 || track > PAL_CD_TrackCount())
        PAL_Log("Invalid track");
    else if (cd_ready())
        cd_play(track);
}
static void cmd_cd_stop(int argc, char **argv)          /* 0x4a3380 */
{
    (void)argc; (void)argv;
    PAL_CD_Stop();
    g_music.cd.track = 0;
}
static void cmd_cd_next(int argc, char **argv)          /* 0x4a3490 */
{
    (void)argc; (void)argv;
    if (cd_ready() && g_music.cd.track != 0)
        cd_play(g_music.cd.track < PAL_CD_TrackCount() ? g_music.cd.track + 1 : 1);
}
static void cmd_cd_pause(int argc, char **argv)         /* 0x4a3a90, on and off */
{
    (void)argc; (void)argv;
    if (cd_ready() && g_music.cd.track != 0)
        PAL_CD_Pause(g_music.cd.paused = !g_music.cd.paused);
}

int EnginePlayers_CdPresent(void) { return g_music.cd.opened > 0; }

/* ---- both ---- */

static void music_update(void)
{
    int   active;
    float volume = Console_GetFloat("MIDI_VOLUME", 1.0f);

    if (g_music.paused || Engine_FlicBusy())
        return;                         /* 0x41b010: remembered in 0x6e95a8, played later */
    cd_update();
    active = Console_GetFloat("MIDI_ACTIVE", 0.0f) != 0.0f;     /* PD-EP5 may have set it */
    if (active && g_music.opened == 0) {
        g_music.opened = PAL_MIDI_Init() == PAL_OK ? 1 : -1;
        if (g_music.opened < 0)
            PAL_Log("MUSIC: no MIDI device");
    }
    if (g_music.opened <= 0)
        return;
    if (volume != g_music.volume) {
        g_music.volume = volume;
        PAL_MIDI_SetVolume(volume);
    }
    if (!active) {
        if (g_music.started != 0)
            PAL_MIDI_Stop();
        g_music.started = 0;
    } else if (g_music.song != 0 && g_music.started != g_music.song) {
        music_start();
    }
}

void EnginePlayers_MusicPause(int on)
{
    if (g_music.paused == (on != 0))
        return;
    g_music.paused = on != 0;
    /* 0x4a25d0 goes on where the track was. A track that a new song replaces is not even
     * let go of, so that it stays quiet. */
    if (g_music.cd.opened > 0 && !g_music.cd.paused && (on || g_music.cd.song == g_music.song))
        PAL_CD_Pause(on);
    if (!on)
        music_update();
    if (g_music.opened > 0)
        PAL_MIDI_Pause(on);
}

int EnginePlayers_Song(void) { return g_music.song; }

/* ---- level availability ---------------------------------------------------- */

/* 0x4973b0: 0x80 playable, 0x40 single player, low bits from the map's NETGAME
 * key-values. 0 when the map is missing. The file is read once per map. */
static unsigned level_flags(const char *mapName)
{
    static struct { char name[16]; unsigned flags; } seen[WORLD_LEVEL_COUNT + 8];
    static const struct { const char *mode; unsigned bit; } modes[] = {
        { "DEATHMATCH", 1 }, { "COOPERATIVE", 2 }, { "COOP", 2 }, { "ASSASSIN", 4 },
        { "YAHTZEE", 8 }, { "CTC", 0x10 }, { "BBALL", 0x20 }
    };
    char     path[48] = "MAPS\\";
    void    *buf = NULL;
    size_t   len = 0, i, k;
    unsigned flags = 0;

    if (mapName == NULL || mapName[0] == '\0' || strlen(mapName) >= sizeof seen[0].name)
        return 0;
    for (i = 0; i < sizeof seen / sizeof seen[0] && seen[i].name[0] != '\0'; i++)
        if (EngineLevel_SameName(seen[i].name, mapName))
            return seen[i].flags;

    strncat(path, mapName, sizeof path - strlen(path) - 1u);
    strncat(path, ".VBM", sizeof path - strlen(path) - 1u);
    if (Resource_Exists(path) && Resource_LoadFile(path, &buf, &len) == RESOURCE_OK &&
        buf != NULL) {
        const uint8_t *b = (const uint8_t *)buf;

        if (len >= 0x68u && strncmp((const char *)b, "VBM ", 4) == 0 && b[4] == 10 && b[5] == 0) {
            uint32_t n = rd32(b + 0x14), at = rd32(b + 0x18);

            flags = 0xc0u;
            for (; n > 0 && at <= len && len - at >= 64u; n--, at += 64u) {
                char key[33], value[33];

                memcpy(key, b + at, 32);        key[32] = '\0';
                memcpy(value, b + at + 32, 32); value[32] = '\0';
                if (!EngineLevel_SameName(key, "NETGAME"))
                    continue;
                for (k = 0; k < sizeof modes / sizeof modes[0]; k++)
                    if (EngineLevel_SameName(value, modes[k].mode))
                        flags |= modes[k].bit;
            }
        }
    }
    Resource_Free(buf);
    if (i < sizeof seen / sizeof seen[0]) {
        memcpy(seen[i].name, mapName, strlen(mapName) + 1u);
        seen[i].flags = flags;
    }
    return flags;
}

static const unsigned k_mode_bit[7] = { 0x40, 1, 2, 4, 8, 0x10, 0x20 };

/* What the original's maps say (level_flags); reading all of them, 45 MB, only for the menu would take too long on a 3DS.
 * The three that were made for it first. engine_level_selftest.c compares this with the maps. */
static const struct { const char *name; unsigned modes; } k_arena[] = {
    { "KAW1", 0x3d }, { "KAW2", 0x3d }, { "KAW3", 0x3f }, { "COMPANY", 0x1f }, { "PRISON", 0x3b }, { "DOWNTOWN", 0x0b },
    { "TRANSIT", 0x3f }, { "SEWER", 0x3f }, { "ZOO", 0x3f }, { "NUCLEAR", 0x3f }, { "MDEPOT", 0x3f }, { "BAMC", 0x0f },
    { "MCC", 0x3f }, { "CAMPUS", 0x0f }, { "RIVER", 0x0b }, { "MALL", 0x3f }, { "MISSION", 0x3f }, { "CATHEDRA", 0x3f },
    { "ILABS", 0x3f }, { "PROVING", 0x1b }, { "COLOSSUS", 0x0f }, { "DOME", 0x0f }, { "GENERATE", 0x0b }
};

const char *EnginePlayers_Arena(int game, int i)
{
    static signed char there[sizeof k_arena / sizeof k_arena[0]];       /* 0 = not looked yet */
    size_t             k;

    for (k = 0; game >= 1 && game <= 6 && k < sizeof k_arena / sizeof k_arena[0]; k++) {
        if ((k_arena[k].modes & k_mode_bit[game]) == 0u)
            continue;
        if (there[k] == 0) {
            char path[32];

            snprintf(path, sizeof path, "MAPS\\%s.VBM", k_arena[k].name);
            there[k] = Resource_Exists(path) ? 1 : -1;
        }
        if (there[k] > 0 && i-- == 0)
            return k_arena[k].name;
    }
    return NULL;
}

int EnginePlayers_LevelAvailable(const char *mapName)
{
    unsigned f = level_flags(mapName);
    int      mode = Console_GetInt("rule_netgame", 0);

    return (f & 0x80u) != 0u && (f & (mode >= 0 && mode < 7 ? k_mode_bit[mode] : 1u)) != 0u;
}

/* ---- provider -------------------------------------------------------------- */

static float cb_clock(void *user)
{
    (void)user;
    return World_Time(Engine_World());
}

static int is_local(int slot) { return slot == g_local || slot == PRIMS_PLAYER_ALL; }
static int is_remote(int slot) { return slot != g_local; }      /* PRIMS_PLAYER_ALL is both */

static void cb_text(void *user, int slot, float time, int flags, int channel,
                    const char *text)
{
    (void)user;
    if (is_local(slot))
        Hud_Effects_RouteText(channel, text, time, flags);
    if (is_remote(slot) && g_remote.text != NULL)
        g_remote.text(g_remote.user, slot, time, flags, channel, text);
}

void EnginePlayers_Tell(float time, int flags, int channel, const char *text)
{ cb_text(NULL, PRIMS_PLAYER_ALL, time, flags, channel, text); }

void EnginePlayers_TellOne(int player, float time, int flags, int channel, const char *text)
{ cb_text(NULL, player, time, flags, channel, text); }

static void cb_stuff(void *user, const char *cmds)
{
    (void)user;
    Console_StuffCmd(cmds, 0);
}

static void cb_literal(void *user, const char *cmds)
{
    cb_stuff(user, cmds);
    if (g_remote.literal != NULL)
        g_remote.literal(g_remote.user, cmds);
}

static void cb_string_var(void *user, const char *name, const char *value)
{
    ConsoleCvar *v = Console_FindVariable(name);

    (void)user;
    if (v == NULL)
        v = Console_AddStringVariable(name, "", 0, NULL, NULL);
    if (v != NULL && Console_CvarIsString(v))
        (void)Console_SetString(v, value);
}

static void cb_score(void *user, int slot, int netId, int score)
{
    (void)user;
    (void)Hud_Effects_SetScore(netId, score);
    if (g_remote.score != NULL)
        g_remote.score(g_remote.user, slot, score);
}

/* 0x420ef0. A page already present becomes current again. */
static void cb_download(void *user, int func, int file)
{
    EnginePddSection *s = func == ENGINE_PDD_MAPS ? &g_pdd.maps
                        : (func == ENGINE_PDD_NOTES || func == 8) ? &g_pdd.notes : NULL;
    int i;

    (void)user;
    if (g_remote.download != NULL)
        g_remote.download(g_remote.user, func, file);
    if (s == NULL) {
        PAL_Log("PDD: download to a section that holds no pages");
        return;
    }
    for (i = 0; i < s->count && s->page[i] != file; i++)
        ;
    if (i == s->count) {
        if (s->count == ENGINE_PDD_PAGES_MAX) {
            PAL_Log("PDD: Max pdd files exceeded");
            return;
        }
        s->page[s->count++] = file;
    }
    s->current = i;
    Hud_SetMessageLamp(1, World_Time(Engine_World()));   /* 0x420ef0: a page arrived */
}

static void cb_open_pdd(void *user, int slot, int func)
{
    (void)user;
    if (is_local(slot))
    {
        g_pdd.openSection = func;
        Hud_SetMessageLamp(0, World_Time(Engine_World()));
    }
    if (is_remote(slot) && g_remote.openPdd != NULL)
        g_remote.openPdd(g_remote.user, slot, func);
}

void EnginePlayers_PlaySong(int song)
{
    g_music.song = song;
    if (song == 0) {
        if (g_music.started != 0)
            PAL_MIDI_Stop();
        if (g_music.cd.track != 0)
            PAL_CD_Stop();
        g_music.cd.track = 0;
    }
    g_music.started = g_music.cd.song = 0;      /* also the song that plays starts over (0x41b010) */
    music_update();
}

static void cb_music(void *user, int song)
{
    (void)user;
    EnginePlayers_PlaySong(song);
    if (g_remote.music != NULL)
        g_remote.music(g_remote.user, song);
}

static int cb_startspot(void *user, float out[4])
{
    WorldStartSpot s;
    int            n = World_PickStartSpot(&s);

    (void)user;
    out[0] = s.x; out[1] = s.y; out[2] = s.z; out[3] = s.yaw;
    return n > 0;
}

/* The actor grid belongs to whoever serves linkActor / unlinkActor. */
static void cb_grid_link(void *user, int entity, int link)
{
    PcodePrim *p = PcodePrims_FindByName(link ? "linkActor" : "unlinkActor");
    World     *w = Engine_World();
    PcodeValue a, ret;

    (void)user;
    if (p == NULL || w == NULL)
        return;
    memset(&a, 0, sizeof a);
    a.tag = (uint8_t)PCV_ENTITY;
    a.v.i = entity;
    (void)PcodePrim_Call(p, &w->vm, &a, 1, &ret);
}

static void cb_camera_target(void *user, int slot, int target)
{
    (void)user;
    if (slot == g_local)
        g_camera_target = target == g_players.p[slot].entity ? -1 : target;
}

static int cb_level_available(void *user, const char *mapName)
{
    (void)user;
    return EnginePlayers_LevelAvailable(mapName);
}

static void cb_offer_levels(void *user, int slot, const int *levels, int count)
{
    (void)user;
    EngineLevel_OfferTo(slot, levels, count);
    if (is_remote(slot) && g_remote.offerLevels != NULL)
        g_remote.offerLevels(g_remote.user, slot, levels, count);
}

static void cb_goto_level(void *user, const char *mapName)
{
    (void)user;
    EngineLevel_OfferGoto(mapName);
}

/* ---- lifecycle ------------------------------------------------------------- */

void EnginePlayers_PddReset(void)
{
    memset(&g_pdd, 0, sizeof g_pdd);
    g_pdd.maps.count = 1;                   /* page 0, the area map */
    g_pdd.openSection = -1;
}

void EnginePlayers_Init(void)
{
    static const struct { const char *name; ConsoleCmdFn fn; } cmds[] = {
        { "cd_play", cmd_cd_play }, { "cd_stop", cmd_cd_stop },
        { "cd_next", cmd_cd_next }, { "cd_pause", cmd_cd_pause }
    };
    PcodePlayerProvider p;
    size_t              i;

    for (i = 0; i < sizeof cmds / sizeof cmds[0]; i++)
        if (Console_FindCommand(cmds[i].name) < 0)
            (void)Console_AddCommand(cmds[i].name, cmds[i].fn, 0);

    World_PlayersInit(&g_players);
    g_camera_target = -1;
    g_local = 0;
    memset(g_seat, 0, sizeof g_seat);
    memset(&g_remote, 0, sizeof g_remote);
    EngineCamera_Reset();
    EngineBots_Reset();
    EnginePlayers_PddReset();
    PcodePrimsPlayer_Init();

    memset(&p, 0, sizeof p);
    p.world          = Engine_World();
    p.players        = &g_players;
    p.clock          = cb_clock;
    p.text           = cb_text;
    p.stuffCmd       = cb_stuff;
    p.sendLiteral    = cb_literal;
    p.setStringVar   = cb_string_var;
    p.score          = cb_score;
    p.download       = cb_download;
    p.openPdd        = cb_open_pdd;
    p.music          = cb_music;
    p.startspot      = cb_startspot;
    p.gridLink       = cb_grid_link;
    p.cameraTarget   = cb_camera_target;
    p.levelAvailable = cb_level_available;
    p.offerLevels    = cb_offer_levels;
    p.gotoLevel      = cb_goto_level;
    PcodePrimsPlayer_SetProvider(&p);
    g_music.volume = Console_GetFloat("MIDI_VOLUME", 1.0f);
    g_up = 1;
}

void EnginePlayers_Shutdown(void)
{
    if (!g_up)
        return;
    PcodePrimsPlayer_SetProvider(NULL);
    if (g_music.opened > 0) {
        PAL_MIDI_Stop();
        PAL_MIDI_Shutdown();
    }
    if (g_music.cd.opened > 0)
        PAL_CD_Shutdown();
    memset(&g_music, 0, sizeof g_music);
    World_PlayersInit(&g_players);
    EnginePlayers_PddReset();
    g_up = 0;
}

void EnginePlayers_OnLevelReset(void)
{
    int i;

    World_PlayersLevelReset(&g_players);
    EngineCamera_Reset();
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)        /* what was pressed in the old level is not meant for this one */
        memset(&g_seat[i].cmd, 0, sizeof g_seat[i].cmd);
    g_camera_target = -1;
}

void EnginePlayers_OnPlayerSpawned(int entitySlot)
{
    if (!g_players.p[g_local].allocated) {
        const int i = World_PlayerJoin(&g_players, LOCAL_NET_ID + g_local, Console_GetString("name", "Player"), 0);

        if (i >= 0 && i != g_local) {               /* it takes the first free place; ours is another */
            g_players.p[g_local] = g_players.p[i];
            World_PlayerLeave(&g_players, i);
        }
    }
    EnginePlayers_OnSpawned(g_local, entitySlot);
}

void EnginePlayers_OnSpawned(int player, int entitySlot)
{
    (void)World_PlayerSpawned(&g_players, player, entitySlot, World_Time(Engine_World()));
    if (player == g_local)
        g_camera_target = -1;
}

void EnginePlayers_Frame(float dt)
{
    if (!(dt > 0.001f)) dt = 0.001f;
    if (dt > 0.1f)      dt = 0.1f;
    Hud_Effects_TickCenterprint(dt);
    music_update();
}

/* ---- several players ------------------------------------------------------------ */

int  EnginePlayers_Local(void) { return g_local; }
void EnginePlayers_SetLocal(int player) { g_local = player >= 0 && player < ENGINE_PLAYERS_MAX ? player : 0; }
void EnginePlayers_SetRemote(const EnginePlayersRemote *r)
{
    if (r != NULL)
        g_remote = *r;
    else
        memset(&g_remote, 0, sizeof g_remote);
}

void EnginePlayers_TellGameOver(void)
{
    if (g_remote.gameOver != NULL)
        g_remote.gameOver(g_remote.user);
}

static int plays(int i) { return i >= 0 && i < ENGINE_PLAYERS_MAX && g_players.p[i].allocated && g_players.p[i].active; }

int EnginePlayers_Others(void)
{
    int i;

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        if (i != g_local && plays(i))
            return 1;
    return 0;
}

int EnginePlayers_Handicap(int player)
{
    return player == g_local ? (int)Console_GetFloat("RULE_HANDICAP", 0.0f) : plays(player) ? g_seat[player].handicap : 0;
}

/* 0x44d790 for somebody at another machine. */
static int spawn(int i)
{
    WorldStartSpot spot;
    World         *w = Engine_World();
    int            slot;

    if (World_PickStartSpot(&spot) == 0)
        PAL_Log("PLAYER: map has no usable start spot: using the origin");
    slot = Engine_SpawnPlayerActor(&spot, i);
    if (slot < 0)
        return -1;
    (void)World_QueryService(w, "netgame_welcome", (float)slot, 0.0f, 0.0f, 0.0f);     /* 0x42 JOINREQ, after the spawn */
    return slot;
}

void EnginePlayers_SpawnOthers(void)
{
    int i;

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        if (i != g_local && plays(i) && !Entity_IsLive(Engine_EntityPool(), g_players.p[i].entity) && spawn(i) < 0)
            EnginePlayers_Leave(i);         /* no room in this level */
}

int EnginePlayers_Join(const char *name, int team, int handicap, const char **why)
{
    const char *none = "";
    World      *w = Engine_World();
    float       mode = Console_GetFloat("rule_netgame", 0.0f);
    int         i, n = 0, most = (int)Console_GetFloat("rule_maxplayers", 8.0f), rule;

    if (why == NULL)
        why = &none;
    if (w == NULL || w->msg.running || !EngineLevel_InGame() || EngineLevel_State() != ENGINE_LEVEL_RUNNING) {
        *why = "In transition, try again";          /* retail's words, 0x47c510 */
        return -1;
    }
    Engine_ShareNaturals();
    if (World_QueryService(w, "netgame_isMultiplayer", mode, 0.0f, 0.0f, 0.0f) == 0) {
        *why = "Can't join single play";
        return -1;
    }
    rule = World_QueryService(w, "netgame_maxPlayers", mode, 0.0f, 0.0f, 0.0f);
    most = most < rule ? most : rule;
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        n += plays(i);
    if (n >= most || n >= ENGINE_PLAYERS_MAX) {
        *why = "Player limit reached";
        return -1;
    }
    team = World_QueryService(w, "netgame_clampteam", (float)(team < 0 || team > 3 ? 0 : team), mode, 0.0f, 0.0f);
    i = World_PlayerJoin(&g_players, 0, name != NULL && name[0] != '\0' ? name : "Player", team);
    if (i < 0 || i >= ENGINE_PLAYERS_MAX) {
        World_PlayerLeave(&g_players, i);
        *why = "Player limit reached";
        return -1;
    }
    g_players.p[i].netId = LOCAL_NET_ID + i;
    memset(&g_seat[i], 0, sizeof g_seat[i]);
    g_seat[i].handicap = handicap < 0 ? 0 : handicap > 3 ? 3 : handicap;
    (void)Hud_Effects_SetScore(g_players.p[i].netId, 0);        /* not what the last one in this place had */
    (void)Hud_Effects_SetPlayerTeam(g_players.p[i].netId, team);
    if (spawn(i) < 0) {
        World_PlayerLeave(&g_players, i);
        *why = "No free actors";
        return -1;
    }
    return i;
}

void EnginePlayers_SetReady(int player, int ready)
{
    EntityPool *pool = Engine_EntityPool();
    Entity     *e = plays(player) && Entity_IsLive(pool, g_players.p[player].entity)
                        ? Entity_At(pool, g_players.p[player].entity) : NULL;
    uint32_t    flags, flags2;

    if (plays(player)) {
        g_seat[player].away = !ready;       /* his commands do not count until he is there */
        memset(&g_seat[player].cmd, 0, sizeof g_seat[player].cmd);
    }
    if (e == NULL)
        return;
    flags = Entity_GetRaw(e, ENTITY_O_FLAGS / 4u);
    flags2 = Entity_GetRaw(e, ENTITY_O_PCSAV_FLAG / 4u);
    Entity_SetRaw(e, ENTITY_O_FLAGS / 4u, ready ? (flags & ~0xa0u) | 4u : (flags & ~4u) | 0xa0u);
    Entity_SetRaw(e, ENTITY_O_PCSAV_FLAG / 4u, ready ? flags2 & ~0x4000u : flags2 | 0x4000u);
}

void EnginePlayers_Leave(int player)
{
    World      *w = Engine_World();
    EntityPool *pool = Engine_EntityPool();
    int         slot;

    if (player == g_local || !plays(player))
        return;
    EngineLevel_PlayerGone(player);
    slot = g_players.p[player].entity;
    EngineCamera_Remove(player);
    if (pool != NULL && Entity_IsLive(pool, slot)) {
        /* In Strike Force this never ends by itself (DistributeCoopItems, for what may not be dropped); the original
         * gives a routine up after so many instructions (0x455a40). */
        w->vm.maxSteps = PCVM_RETAIL_STEPS;
        (void)World_RunService(w, slot, "player_leave");
        w->vm.maxSteps = 0;
        EngineLevel_DestroyTree(slot);
    }
    (void)Hud_Effects_SetScore(g_players.p[player].netId, 0);
    World_PlayerLeave(&g_players, player);
    memset(&g_seat[player], 0, sizeof g_seat[player]);
    EngineBots_Gone(player);
}

void EnginePlayers_LeaveAll(void)
{
    int i;

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        EnginePlayers_Leave(i);
}

/* A number from another machine, within what a hand can do. */
static float within(float v, float most) { return !(v > -most) ? (v <= -most ? -most : 0.0f) : v > most ? most : v; }

void EnginePlayers_SetCommand(int player, const EngineCommand *c)
{
    EngineCommand *to;

    if (player == g_local || !plays(player) || c == NULL || g_seat[player].away)
        return;
    to = &g_seat[player].cmd;
    to->forward = within(c->forward, 1.0f);
    to->side = within(c->side, 1.0f);
    to->vertical = within(c->vertical, 1.0f);
    to->turn = within(to->turn + within(c->turn, 6.2831855f), 6.2831855f);
    to->angle = within(c->angle, 6.2831855f);
    to->flags = c->flags & (INPUT_CMD_RUN | INPUT_CMD_JUMP | INPUT_CMD_ATTACK | INPUT_CMD_ATTACKUP | INPUT_CMD_USE);
    to->camera = (to->camera & ~(unsigned)INPUT_CAMERA_LOOK) |
                 (c->camera & (INPUT_CAMERA_LOOK | INPUT_CAMERA_RAISE | INPUT_CAMERA_MID | INPUT_CAMERA_LOWER));
    if (c->impulse > 0 && c->impulse <= 255)
        to->impulse = c->impulse;
    if (c->aim == INPUT_AIM_UP || c->aim == INPUT_AIM_CENTER || c->aim == INPUT_AIM_DOWN)
        to->aim = c->aim;
}

unsigned EnginePlayers_TakeCameraBits(int player)
{
    unsigned b;

    if (!plays(player))
        return 0u;
    b = g_seat[player].cmd.camera;
    g_seat[player].cmd.camera = b & INPUT_CAMERA_LOOK;
    return b;
}

/* The scripts' p_Cmd* in the order of k_cmd. */
enum { CMD_FORWARD, CMD_SIDE, CMD_ANGLE, CMD_VERTICAL, CMD_FLAGS, CMD_IMPULSE, CMD_YAW, CMD_COUNT = 11 };
static const char *const k_cmd[CMD_COUNT] = {
    "p_CmdForward", "p_CmdSideways", "p_CmdAngleDelta", "p_CmdVertical", "p_CmdFlags", "p_CmdImpulse", "p_CmdPlayerAngle",
    "p_CmdYawDelta", "p_CmdPitchDelta", "p_CmdEast", "p_CmdNorth"
};

static void values_of(const EngineCommand *c, const Entity *e, const float speeds[4], float v[CMD_COUNT])
{
    const float k = (c->flags & INPUT_CMD_RUN) != 0u ? speeds[2] : 1.0f;

    memset(v, 0, CMD_COUNT * sizeof v[0]);
    v[CMD_FORWARD] = c->forward * (Entity_GetFloat(e, 0x28u / 4u) + speeds[0]) * k;
    v[CMD_SIDE] = c->side * speeds[1] * k;
    v[CMD_ANGLE] = c->turn;
    v[CMD_YAW] = c->angle;
    v[CMD_VERTICAL] = c->vertical * speeds[3];
    v[CMD_FLAGS] = (float)c->flags;
    v[CMD_IMPULSE] = (float)c->impulse;
}

/* 0x43d520, as publish_player_commands (engine_frame.c) and Engine_RunPlayerThink do it for the player here. */
static void block_of(int i, float v[CMD_COUNT])
{
    EngineCommand *c = &g_seat[i].cmd;
    Entity        *e = Entity_At(Engine_EntityPool(), g_players.p[i].entity);
    const float    speeds[4] = { Console_GetFloat("in_ForwardSpeed", 100.0f), Console_GetFloat("in_SideSpeed", 100.0f),
                                 Console_GetFloat("in_SpeedModifier", 3.0f), Console_GetFloat("in_VerticalSpeed", 80.0f) };

    values_of(c, e, speeds, v);
    if (c->aim != INPUT_AIM_NONE)
        Entity_SetFloat(e, 0xa8u / 4u, c->aim == INPUT_AIM_UP ? 0.78539819f : c->aim == INPUT_AIM_DOWN ? -0.78539819f : 0.0f);
    c->turn = 0.0f;
    c->flags &= ~(unsigned)INPUT_CMD_ATTACKUP;      /* the frame it was let go */
    c->impulse = 0;
    c->aim = INPUT_AIM_NONE;
}

/* Where the variables are, as long as the scripts are the same. */
static const int *places(World *w)
{
    static int         at[CMD_COUNT];
    static const void *object;
    int                k;

    if (object != (const void *)w->object) {
        object = (const void *)w->object;
        for (k = 0; k < CMD_COUNT; k++)
            at[k] = World_NaturalAt(w, k_cmd[k]);
    }
    return at;
}

void EnginePlayers_LoadCommand(World *w, const EngineCommand *c, const Entity *actor, const float speeds[4])
{
    const int *at = places(w);
    float      v[CMD_COUNT];
    int        k;

    values_of(c, actor, speeds, v);
    for (k = 0; k < CMD_COUNT; k++)
        (void)World_StoreNatural(w, at[k], v[k]);
}

int EnginePlayers_Choose(int actorSlot, int weapon, uint32_t kind)
{
    NetStatState now;
    int          k, at;

    for (k = 0; k < NET_STAT_BITS; k++) {
        NetStat_Init(&now);
        NetStat_SnapshotFromPlayer(&now, Engine_EntityPool(), actorSlot);
        if (kind == 0u || ((weapon ? now.weaponMask : now.itemMask) & kind) == 0u)
            return 0;                       /* not there any more */
        at = weapon ? now.currentWeaponIndex : now.currentItemIndex;
        if (at >= 0 && (uint32_t)(weapon ? now.weaponList[at] : now.itemList[at]) == kind)
            return k == 0 ? 1 : 2;
        (void)Inventory_Key(Engine_World(), actorSlot, weapon ? INVENTORY_NEXT_WEAPON : INVENTORY_NEXT_ITEM);
    }
    return 0;
}

/* 0x44d930: everybody's PlayerThink in the table's order, each with his own command. */
void EnginePlayers_Think(World *w)
{
    const int *at = places(w);
    float      here[CMD_COUNT], v[CMD_COUNT];
    int        i, k;

    for (k = 0; k < CMD_COUNT; k++)         /* of the player here: Engine_RunPlayerThink has just put it there */
        if (!World_LoadNatural(w, at[k], &here[k]))
            here[k] = 0.0f;
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++) {
        const WorldPlayer *p = &g_players.p[i];

        if (!plays(i) || p->state != 0 || !Entity_IsLive(w->pool, p->entity))
            continue;
        if (i != g_local)
            block_of(i, v);
        for (k = 0; k < CMD_COUNT; k++)
            (void)World_StoreNatural(w, at[k], i == g_local ? here[k] : v[k]);
        (void)World_RunService(w, p->entity, "PlayerThink");
        if (i == g_local)                   /* as his script left them */
            for (k = 0; k < CMD_COUNT; k++)
                (void)World_LoadNatural(w, at[k], &here[k]);
    }
    /* The actors that run next, and the console, are to see the player here, not the last one of the table. */
    for (k = 0; k < CMD_COUNT; k++)
        (void)World_StoreNatural(w, at[k], here[k]);
}

WorldPlayers *EnginePlayers_Table(void) { return &g_players; }
int           EnginePlayers_CameraTarget(void) { return g_camera_target; }
EnginePdd    *EnginePlayers_Pdd(void) { return &g_pdd; }

void EnginePlayers_Resume(int cameraTarget, int song)
{
    g_camera_target = cameraTarget;
    if (song != 0)
        cb_music(NULL, song);
}
