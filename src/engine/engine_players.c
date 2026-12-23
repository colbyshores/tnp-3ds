/*
 * engine_players.c — see engine_players.h.
 *
 * PORT DECISIONS
 *   PD-EP1 One local player, record 0, net id 1 (NetUdp's default local id). Text and
 *          PDD requests for any other record have no client to go to.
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
#include "engine_flic.h"
#include "engine_level.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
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

int EnginePlayers_LevelAvailable(const char *mapName)
{
    static const unsigned bit[7] = { 0x40, 1, 2, 4, 8, 0x10, 0x20 };
    unsigned f = level_flags(mapName);
    int      mode = Console_GetInt("rule_netgame", 0);

    return (f & 0x80u) != 0u && (f & (mode >= 0 && mode < 7 ? bit[mode] : 1u)) != 0u;
}

/* ---- provider -------------------------------------------------------------- */

static float cb_clock(void *user)
{
    (void)user;
    return World_Time(Engine_World());
}

static int is_local(int slot) { return slot == 0 || slot == PRIMS_PLAYER_ALL; }

static void cb_text(void *user, int slot, float time, int flags, int channel,
                    const char *text)
{
    (void)user;
    if (is_local(slot))
        Hud_Effects_RouteText(channel, text, time, flags);
}

static void cb_stuff(void *user, const char *cmds)
{
    (void)user;
    Console_StuffCmd(cmds, 0);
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
    (void)user; (void)slot;
    (void)Hud_Effects_SetScore(netId, score);
}

/* 0x420ef0. A page already present becomes current again. */
static void cb_download(void *user, int func, int file)
{
    EnginePddSection *s = func == ENGINE_PDD_MAPS ? &g_pdd.maps
                        : (func == ENGINE_PDD_NOTES || func == 8) ? &g_pdd.notes : NULL;
    int i;

    (void)user;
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

static void cb_music(void *user, int song) { (void)user; EnginePlayers_PlaySong(song); }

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
    if (slot == 0)
        g_camera_target = target == g_players.p[0].entity ? -1 : target;
}

static int cb_level_available(void *user, const char *mapName)
{
    (void)user;
    return EnginePlayers_LevelAvailable(mapName);
}

static void cb_offer_levels(void *user, int slot, const int *levels, int count)
{
    (void)user; (void)slot;
    EngineLevel_OfferChoice(levels, count);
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
    EnginePlayers_PddReset();
    PcodePrimsPlayer_Init();

    memset(&p, 0, sizeof p);
    p.world          = Engine_World();
    p.players        = &g_players;
    p.clock          = cb_clock;
    p.text           = cb_text;
    p.stuffCmd       = cb_stuff;
    p.sendLiteral    = cb_stuff;        /* the only client is this console */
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
    World_PlayersLevelReset(&g_players);
    g_camera_target = -1;
}

void EnginePlayers_OnPlayerSpawned(int entitySlot)
{
    if (!g_players.p[0].allocated)
        (void)World_PlayerJoin(&g_players, LOCAL_NET_ID,
                               Console_GetString("name", "Player"), 0);
    (void)World_PlayerSpawned(&g_players, 0, entitySlot, World_Time(Engine_World()));
    g_camera_target = -1;
}

void EnginePlayers_Frame(float dt)
{
    if (!(dt > 0.001f)) dt = 0.001f;
    if (dt > 0.1f)      dt = 0.1f;
    Hud_Effects_TickCenterprint(dt);
    music_update();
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
