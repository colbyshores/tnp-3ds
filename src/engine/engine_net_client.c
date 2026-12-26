/*
 * engine_net_client.c — a machine that has joined a network game: it simulates nothing but its own player's steps, and
 * shows the states the host sends (net_state.c), a moment late and evenly, the way a recording is shown (engine_demo.c).
 *
 * HIS OWN PLAYER moves at once. His movement is a script of the game (PlayerControl and its like, called through member
 * +0x5c by PlayerThink) and the same mover as everybody's. Both need nothing but the actor's own members, the command
 * and the map, so the client keeps a copy of that actor, N.own.e, gives it to them once a frame, and keeps what they
 * make of it. The rest of PlayerThink - weapons, picking up, using - happens at the host alone.
 *   The host tells every frame where he has the player after which command (OWN). The client remembers where its own one
 * was after that command: the difference is a correction. A small one is taken in bit by bit, and what is drawn follows
 * smoothly; a large one, a teleport or a push, at once. Other members that change at the host come in BODY.
 *   Not moved ahead: the dead, whoever drives or rides something, swims through nothing known, or is held by a script.
 * They are shown as the host has them.
 *
 * THE CAMERA is the host's own camera actor for this player, out of the states: its script needs the actors around. While
 * the player here is ahead of the states, it is moved and turned by as much, so turning and walking are felt at once and only
 * its height and its look ahead come late.
 *
 * Nothing the host sends runs a command, writes a file or changes a setting (ND-7): events are the kinds of NETEV_*, each
 * with a fixed effect, and everything in them is checked where it is read.
 *
 * Provenance: original.
 */
#include "engine_net_local.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio/audio.h"
#include "audio/engine_audio.h"
#include "clactors/clactors_entity.h"
#include "console/console.h"
#include "engine_bots.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "hud/hud_statbar.h"
#include "input/input.h"
#include "menu/menu.h"
#include "net/entity_delta.h"
#include "net/sizebuf.h"
#include "net/stat.h"
#include "pal.h"
#include "pcode/object.h"
#include "pcode/prims.h"
#include "render/particle.h"
#include "render/render.h"
#include "world/world.h"
#include "world/world_effects.h"
#include "world/world_msg.h"
#include "world/world_players.h"

#define KEPT        128                 /* frames of his own movement that can still be compared */
#define WAITING     (48 * 1024)         /* bytes of events whose picture is still to come */
#define FAR         160.0f              /* units: more than this is no error but another place */
#define PUSHED      350.0f              /* units a second of another speed: somebody has pushed him */
#define DEG         57.29577951308232f
#define TWO_PI      6.28318530717958648f
#define O_CONTROL   0x5c                /* the routine that moves him */

typedef struct { uint32_t number; float at[3], speed[3]; } Kept;

static struct Client {
    NetStateClient state;
    EntityPool     pool;                /* the actors as they are drawn, at their places in an actor (net/entity_delta.h) */
    int            welcome, place;      /* his place in the table of players */
    int            level;               /* 1 = playing in one */
    int            named;               /* the host has named a level that is to be loaded */
    NetMsgLevel    next;
    uint32_t       input;               /* number of the last command */
    NetCommand     sent[NETMSG_COMMANDS];
    EngineCommand  command;             /* of this frame */
    int            read;                /* EngineNet_ReadInput was called */
    float          speeds[4];           /* the host's: his own settings stay as they are */

    int            slot, camera, follows;       /* his actor, his camera, and whether that goes with him */
    int            part[NETYOU_PARTS], parts;   /* actors that are fixed to him */
    int            alive, running;
    NetStatState   stat;
    uint8_t        was[ENTITY_MAX_SLOTS];       /* there is something in the engine's pool */
    int16_t        brush[ENTITY_MAX_SLOTS];     /* the brush it is, -1 = none */
    uint16_t       again[NETYOU_PARTS + 1];
    int            agains;     /* slots where the engine's pool has been moved ahead of the states */

    struct {
        int       known, valid;         /* a whole BODY has come; it is moved here */
        unsigned  body;
        Entity    e;
        Kept      kept[KEPT];
        uint32_t  compared;             /* the last command that was */
        NetMsgOwn host;                 /* the newest word */
        uint32_t  hostAt;               /* this machine's clock when it came */
        int       fresh;                /* it has not been looked at */
        float     smooth[3];            /* what is drawn - where he is */
    } own;

    float          view[6];             /* origin, yaw, pitch, roll in degrees */
    int            seen;
    uint32_t       shown;               /* host time of the picture */
    unsigned       nonsense;
    int            waiting;             /* bytes in `later` */
    uint8_t        later[WAITING];      /* u32 time, u16 size, bytes; the oldest first */
} *N;

/* ---- being there --------------------------------------------------------------------------- */

int NetClient_Open(void)
{
    N = (struct Client *)PAL_Mem_Alloc(sizeof *N);
    if (N == NULL)
        return 0;
    N->slot = N->camera = -1;
    return 1;
}

static void actors_clear(void)
{
    int i;

    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        NetEntityDelta_Defaults(&N->pool.slots[i]);
        N->brush[i] = -1;
    }
    memset(N->was, 0, sizeof N->was);
    N->agains = 0;
    Engine_SetPlayerSlot(-1);
}

static void table_clear(void)
{
    World_PlayersInit(EnginePlayers_Table());
    EnginePlayers_SetLocal(0);
}

void NetClient_Close(void)
{
    const int played = N != NULL && N->level;
    int       v;

    PAL_Mem_Free(N);
    N = NULL;
    if (!played)
        return;
    /* What was shown goes, as after a recording; the map stays until the next game loads its own. */
    table_clear();
    Engine_SetPlayerSlot(-1);
    for (v = 0; v <= AUDIO_MAX_VOICES; v++)
        Audio_Stop(v);
    EnginePlayers_PlaySong(0);
    if (Engine_EntityPool() != NULL) {
        EntityPool_Init(Engine_EntityPool());
        Clactors_Init(Engine_Clactors());
    }
    if (Engine_Particles() != NULL)
        Ren_ParticleInit(Engine_Particles());
    Hud_Effects_Reset();
    Hud_Icons_SetStat(NULL);
    EngineLevel_FollowNoMore();
}

int NetClient_InLevel(void) { return N != NULL && N->level; }

void NetClient_Tell(const char *what, const char *of)
{
    char line[96];

    if (N == NULL || N->level)
        return;
    if (of != NULL)
        snprintf(line, sizeof line, "%s\n%s", what, of);
    else
        snprintf(line, sizeof line, "%s\n%d.%d.%d.%d", what, NetG.ip[0], NetG.ip[1], NetG.ip[2], NetG.ip[3]);
    Menu_Tell(line, 1, 0);
}

void NetClient_Met(void)
{
    NetMsgHello m;
    uint8_t     out[NET_STATE_BYTES];

    memset(&m, 0, sizeof m);
    m.protocol = NET_LINK_PROTOCOL;
    m.scripts = EngineNet_ScriptsSum();
    snprintf(m.name, sizeof m.name, "%.15s", Console_GetString("name", "Player"));
    (void)EngineNet_Send(0, out, NetMsg_WriteHello(out, &m), 1);
    NetClient_Tell("The host answers", "Waiting to come in");
    PAL_Log("NET: the host answers");
}

/* Between two frames: it takes seconds on a 3DS. The link stands still meanwhile, and the host bears it. */
void NetClient_Load(void)
{
    const NetMsgLevel m = N->next;
    NetMsgReady       r;
    uint8_t           out[NET_STATE_BYTES];
    char              line[64];
    int               v;

    if (!N->named || !N->welcome)
        return;
    if (!N->level && N->named < 3) {    /* a picture that says so, on both screens, before it takes a while */
        const int i = World_LevelForName(m.name);

        if (N->named++ == 1)
            NetClient_Tell("Loading", i > 0 ? World_LevelTitle(i) : m.name);
        return;
    }
    N->named = 0;
    N->level = 1;                       /* also when it cannot be loaded: then all of it is cleared away */
    for (v = 0; v <= AUDIO_MAX_VOICES; v++)
        Audio_Stop(v);
    EnginePlayers_PlaySong(0);
    if (!EngineLevel_Follow(m.name, m.rule[NETRULE_TYPE] >= 1.0f && m.rule[NETRULE_TYPE] <= 6.0f ? (int)m.rule[NETRULE_TYPE] : 1)) {
        EngineNet_Over("The level cannot be loaded");
        return;
    }
    r.epoch = m.epoch;
    r.map = EngineNet_MapSum();
    if (r.map != m.map) {
        EngineNet_Over(EngineNet_Reason(NETGONE_MAP));
        return;
    }
    N->running = 1;
    N->slot = N->camera = -1;
    N->follows = N->alive = N->seen = N->parts = 0;
    N->input = 0u;
    N->shown = 0u;
    N->waiting = 0;
    memset(N->sent, 0, sizeof N->sent);
    memset(&N->own, 0, sizeof N->own);
    memcpy(N->speeds, &m.rule[NETRULE_FORWARD], sizeof N->speeds);
    NetStat_Init(&N->stat);
    actors_clear();
    table_clear();
    EnginePlayers_SetLocal(N->place);
    EnginePlayers_Table()->teamplay = m.rule[NETRULE_TEAMS] != 0.0f;
    Hud_Effects_SetTeamplay(m.rule[NETRULE_TEAMS] != 0.0f);
    if (Engine_Particles() != NULL)
        Ren_ParticleInit(Engine_Particles());
    NetStateClient_Level(&N->state, m.epoch);
    Engine_ReadyNaturals();             /* gravity, the greatest speed and the like, for the scripts that move him */
    (void)EngineNet_Send(0, out, NetMsg_WriteReady(out, &r), 1);
    snprintf(line, sizeof line, "NET: in the level %s, as player %d", m.name, N->place);
    PAL_Log(line);
}

/* ---- events ----------------------------------------------------------------------------------- */

static int slot_ok(int slot) { return slot >= 0 && slot < ENTITY_MAX_SLOTS; }
static int number_ok(float f) { return isfinite(f) && fabsf(f) < 1e6f; }

static void ev_sound(SizeBuf *b)
{
    const int mode = Msg_ReadByte(b), sound = Msg_ReadShort(b), slot = Msg_ReadShort(b);
    float     at[3];
    int       i;

    for (i = 0; i < 3; i++) at[i] = (float)Msg_ReadShort(b);
    if (b->underread || !slot_ok(slot) || mode < PCODE_PRIM_SOUND_PLAY || mode > PCODE_PRIM_SOUND_STOP) {
        b->underread = 1;
        return;
    }
    /* Whoever made it may be gone in the picture, as a shot that has struck: then it is heard at its place, once. */
    if (mode != PCODE_PRIM_SOUND_STOP && !Entity_IsLive(Engine_EntityPool(), slot) && N->slot >= 0 &&
        !EngineAudio_SoundLoops(sound < 0 ? -sound : sound))
        (void)EngineAudio_PlaySoundAt(N->slot, sound, mode, at);
    else
        (void)EngineAudio_PlaySoundAt(slot, sound, mode, at);
}

static void ev_particle(SizeBuf *b)
{
    float     pos[3], vec[3] = { 0.0f, 0.0f, 0.0f }, f;
    const int type = Msg_ReadByte(b), sub = Msg_ReadByte(b);
    int       i, kind, ok;

    for (i = 0; i < 3; i++) pos[i] = (float)Msg_ReadShort(b);
    f = Msg_ReadFloat(b);
    kind = Msg_ReadByte(b);
    for (i = 0; kind != 0 && i < 3; i++) vec[i] = Msg_ReadFloat(b);
    ok = !b->underread && kind == Ren_ParticleClassify(type) && number_ok(f) && number_ok(vec[0]) && number_ok(vec[1]) && number_ok(vec[2]);
    if (!ok)
        b->underread = 1;
    else if (Engine_Particles() != NULL)
        (void)Ren_ParticleSpawn(Engine_Particles(), type, sub, pos, f, kind, vec);
}

static void ev_text(SizeBuf *b)
{
    char        text[204];
    const float time = Msg_ReadFloat(b);
    const int   flags = Msg_ReadByte(b), channel = Msg_ReadByte(b);
    int         i;

    if (!Msg_ReadString(b, text, (int)sizeof text) || b->underread || !(time > 0.0f && time <= 60.0f)) {
        b->underread = 1;
        return;
    }
    for (i = 0; text[i] != '\0'; i++)
        if ((text[i] < ' ' || text[i] > '~') && text[i] != '\n')
            text[i] = ' ';
    Hud_Effects_RouteText(channel, text, time, flags);
    if (channel == NET_TEXT_CHANNEL_CENTER_ALT) {       /* somebody has said it (NetHost_Say): how much, not what */
        char line[40];

        snprintf(line, sizeof line, "CHAT: heard %d letters", (int)strlen(text));
        PAL_Log(line);
    }
}

static void ev_players(SizeBuf *b)
{
    WorldPlayers *wp = EnginePlayers_Table();
    WorldPlayer   p[ENGINE_PLAYERS_MAX];
    int           alive[ENGINE_PLAYERS_MAX] = { 0 }, n = Msg_ReadByte(b), i, k;

    memset(p, 0, sizeof p);
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        p[i].entity = p[i].cameraEntity = -1;
    for (k = 0; k < n && !b->underread; k++) {
        const int at = Msg_ReadByte(b);
        int       team, live, slot, score;
        char      name[WORLD_PLAYER_NAME_CAP];

        team = Msg_ReadByte(b);
        live = Msg_ReadByte(b);
        slot = Msg_ReadShort(b);
        score = (int)Msg_ReadLong(b);
        if (!Msg_ReadString(b, name, (int)sizeof name) || at < 0 || at >= ENGINE_PLAYERS_MAX || team > 3 || p[at].active)
            b->underread = 1;
        if (b->underread)
            return;
        for (i = 0; name[i] != '\0'; i++)
            if (name[i] < ' ' || name[i] > '~')
                name[i] = '?';
        p[at].allocated = p[at].active = 1;
        p[at].netId = at + 1;
        p[at].team = team;
        p[at].score = score;
        p[at].entity = slot_ok(slot) ? slot : -1;
        memcpy(p[at].name, name, sizeof p[at].name);
        alive[at] = live;
    }
    if (b->underread)
        return;
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++) {
        p[i].powers = wp->p[i].powers;
        if (p[i].active) {
            (void)Hud_Effects_SetScore(p[i].netId, p[i].score);
            (void)Hud_Effects_SetPlayerTeam(p[i].netId, p[i].team);
            p[i].flags = alive[i] ? 1u : 0u;            /* here only this: the scripts of a client do not look at it */
        } else if (wp->p[i].active) {
            (void)Hud_Effects_SetScore(wp->p[i].netId, 0);
        }
        wp->p[i] = p[i];
    }
}

static void ev_you(SizeBuf *b)
{
    const int      slot = Msg_ReadShort(b), camera = Msg_ReadShort(b), follows = Msg_ReadByte(b);
    const uint32_t powers = (uint32_t)Msg_ReadLong(b);
    const int      n = Msg_ReadByte(b);
    int            i, part[NETYOU_PARTS];

    if (b->underread || n > NETYOU_PARTS) {
        b->underread = 1;
        return;
    }
    for (i = 0; i < n; i++) {
        part[i] = Msg_ReadShort(b);
        b->underread |= !slot_ok(part[i]);
    }
    if (b->underread)
        return;
    memcpy(N->part, part, sizeof part);
    N->parts = n;
    if (slot != N->slot)
        N->own.known = N->own.valid = 0;                /* its BODY comes behind this */
    N->slot = slot_ok(slot) ? slot : -1;
    N->camera = slot_ok(camera) ? camera : -1;
    N->follows = follows != 0;
    EnginePlayers_Table()->p[N->place].powers = powers;
}

static void ev_stat(SizeBuf *b)
{
    const int    size = Msg_ReadShort(b);
    SizeBuf      s = *b;
    NetStatState next = N->stat;

    if (b->underread || size <= 0 || size > b->len - b->readPos) {
        b->underread = 1;
        return;
    }
    s.len = b->readPos + size;
    if (NetStat_Read(&s, &next) != 1 || s.readPos != s.len) {
        b->underread = 1;
        return;
    }
    N->stat = next;
    N->alive = next.health > 0;
    b->readPos += size;
}

static void word_in(int i, uint32_t v, uint32_t mask)
{
    uint32_t now;

    memcpy(&now, N->own.e.bytes + i * 4, 4);
    now = (now & ~mask) | (v & mask);
    memcpy(N->own.e.bytes + i * 4, &now, 4);
}

/* Whether the movement can count with these: what it reads as a number is one, sizes are those of an actor. Members that
 * it does not read hold other things in a player (0x110, a brush's middle, counts up from -4 there). */
static int body_ok(const Entity *e)
{
    static const uint16_t number[] = {
        ENTITY_O_ANIM_END, ENTITY_O_SPEED, 0x14, 0x18, ENTITY_O_NEXT_THINK,
        ENTITY_O_ORIGIN_X, ENTITY_O_ORIGIN_Y, ENTITY_O_ORIGIN_Z, ENTITY_O_VELOCITY_X, ENTITY_O_VELOCITY_Y, ENTITY_O_VELOCITY_Z,
        0x80, 0x84, 0x88, 0x8c, 0x90, 0x94, ENTITY_O_YAW, ENTITY_O_PITCH, ENTITY_O_ROLL,
        ENTITY_O_RADIUS, ENTITY_O_HEIGHT, ENTITY_O_E4, ENTITY_O_MASS, ENTITY_O_HSCALE, ENTITY_O_VSCALE, 0x16c, ENTITY_O_ANIM_SPEED
    };
    const float r = Entity_GetFloat(e, ENTITY_O_RADIUS / 4u), h = Entity_GetFloat(e, ENTITY_O_HEIGHT / 4u);
    size_t      i;

    for (i = 0; i < sizeof number / sizeof number[0]; i++)
        if (!number_ok(Entity_GetFloat(e, number[i] / 4u)))
            return 0;
    return r >= 0.0f && r <= 4096.0f && h >= 0.0f && h <= 4096.0f &&
           fabsf(Entity_GetFloat(e, ENTITY_O_YAW / 4u)) < 1000.0f && fabsf(Entity_GetFloat(e, ENTITY_O_PITCH / 4u)) < 1000.0f &&
           fabsf(Entity_GetFloat(e, ENTITY_O_ROLL / 4u)) < 1000.0f;
}

static void ev_body(SizeBuf *b)
{
    const int kind = Msg_ReadByte(b), n = Msg_ReadByte(b);
    int       i;

    if (kind & 0x80) {
        uint32_t w[NETBODY_WORDS];

        for (i = 0; i < NETBODY_WORDS; i++) w[i] = (uint32_t)Msg_ReadLong(b);
        if (b->underread || n != NETBODY_WORDS) {
            b->underread = 1;
            return;
        }
        memcpy(N->own.e.bytes, w, sizeof w);
        Entity_SetRaw(&N->own.e, 0x1acu / 4u, 0u);      /* messages and a suspended script: places in the host's lists */
        Entity_SetRaw(&N->own.e, ENTITY_O_PCSAV / 4u, 0u);
        N->own.known = body_ok(&N->own.e) && Entity_IsPresent(&N->own.e);
        b->underread |= !N->own.known;
        N->own.body = (unsigned)kind & 15u;
        N->own.valid = 0;               /* the next OWN says where he is */
        memset(N->own.smooth, 0, sizeof N->own.smooth);
        return;
    }
    for (i = 0; i < n; i++) {
        const int      at = Msg_ReadByte(b);
        const uint32_t v = (uint32_t)Msg_ReadLong(b);

        if (b->underread || !EngineNet_BodyWord(at)) {
            b->underread = 1;
            return;
        }
        if (N->own.known)
            word_in(at, v, EngineNet_BodyMask(at));
    }
    if (N->own.known && !(body_ok(&N->own.e) && Entity_IsPresent(&N->own.e))) {
        N->own.known = N->own.valid = 0;        /* he is shown as the host has him, until there is a whole one again */
        b->underread = 1;
    }
}

static void ev_game(SizeBuf *b)
{
    const int state = Msg_ReadByte(b), chooser = Msg_ReadByte(b), n = Msg_ReadByte(b);
    int       levels[8] = { 0 }, i;

    for (i = 0; i < n && i < 8; i++) levels[i] = Msg_ReadByte(b);
    if (b->underread || n > 8 || state < ENGINE_LEVEL_RUNNING || state > ENGINE_LEVEL_ENDED || state == ENGINE_LEVEL_GOTO) {
        b->underread = 1;
        return;
    }
    N->running = state == ENGINE_LEVEL_RUNNING;
    EngineLevel_FollowState((EngineLevelState)state, chooser, levels, n);
}

static void ev_page(SizeBuf *b)
{
    EnginePdd        *pdd = EnginePlayers_Pdd();
    const int         section = Msg_ReadByte(b), page = Msg_ReadShort(b);
    EnginePddSection *s = section == ENGINE_PDD_MAPS ? &pdd->maps : &pdd->notes;
    int               i;

    if (b->underread || page < 0)
        return;
    for (i = 0; i < s->count && s->page[i] != page; i++) ;
    if (i == ENGINE_PDD_PAGES_MAX)
        return;
    if (i == s->count)
        s->page[s->count++] = page;
    s->current = i;
}

static void events(const uint8_t *bytes, int size)
{
    SizeBuf b;

    memset(&b, 0, sizeof b);
    b.base = (uint8_t *)(uintptr_t)bytes;               /* only read */
    b.cap = b.len = size;
    while (N->level && !b.underread && b.readPos < b.len)
        switch (Msg_ReadByte(&b)) {
        case NETEV_SOUND:    ev_sound(&b); break;
        case NETEV_PARTICLE: ev_particle(&b); break;
        case NETEV_TEXT:     ev_text(&b); break;
        case NETEV_PLAYERS:  ev_players(&b); break;
        case NETEV_YOU:      ev_you(&b); break;
        case NETEV_STAT:     ev_stat(&b); break;
        case NETEV_BODY:     ev_body(&b); break;
        case NETEV_GAME:     ev_game(&b); break;
        case NETEV_PAGE:     ev_page(&b); break;
        case NETEV_PDD: {
            const int section = Msg_ReadByte(&b);

            if (!b.underread && section < 16)
                EnginePlayers_Pdd()->openSection = section;
            break;
        }
        case NETEV_MUSIC: {
            const int song = Msg_ReadShort(&b);

            if (!b.underread && song >= 0)
                EnginePlayers_PlaySong(song);
            break;
        }
        default: b.underread = 1; break;
        }
    N->nonsense += b.underread != 0;    /* the rest of it cannot be read either */
}

static void later(const NetMsgEvents *m)
{
    uint8_t *at;

    if (N->waiting + m->size + 6 > WAITING) {           /* he has not seen a picture for long: what is oldest is of no use */
        N->waiting = 0;
        N->nonsense++;
    }
    at = N->later + N->waiting;
    memcpy(at, &m->time, 4);
    at[4] = (uint8_t)m->size;
    at[5] = (uint8_t)(m->size >> 8);
    memcpy(at + 6, m->bytes, (size_t)m->size);
    N->waiting += m->size + 6;
}

static void due(void)
{
    int at = 0;

    while (at < N->waiting) {
        const int size = N->later[at + 4] | N->later[at + 5] << 8;
        uint32_t  time;

        memcpy(&time, N->later + at, 4);
        if (time > N->shown)
            break;
        events(N->later + at + 6, size);
        if (!N->level)
            return;
        at += size + 6;
    }
    if (at > 0)
        memmove(N->later, N->later + at, (size_t)(N->waiting - at));
    N->waiting -= at;
}

/* ---- what arrives ----------------------------------------------------------------------------------- */

void NetClient_Data(const uint8_t *data, int size)
{
    if (size < 1)
        return;
    if (data[0] == NETMSG_WELCOME && !N->welcome) {
        NetMsgWelcome m;

        if (NetMsg_ReadWelcome(data, size, &m) && m.client < ENGINE_PLAYERS_MAX) {
            if (m.protocol != NET_LINK_PROTOCOL || m.scripts != EngineNet_ScriptsSum()) {
                EngineNet_Over(EngineNet_Reason(m.protocol != NET_LINK_PROTOCOL ? NET_LINK_VERSION : NETGONE_SCRIPTS));
                return;
            }
            N->welcome = 1;
            N->place = m.client;
        }
    } else if (data[0] == NETMSG_LEVEL && N->welcome) {
        if (NetMsg_ReadLevel(data, size, &N->next) && N->next.rules == NETRULE_COUNT)
            N->named = 1;
    } else if (N->level && !N->named && data[0] == NETMSG_STATE) {
        const uint32_t before = N->state.bits;
        const int      heard = N->state.heard;

        if (NetStateClient_Read(&N->state, data, size, EngineNet_Ms())) {
            NetG.all.statesIn++;
            NetG.second.statesIn++;
            /* What falls out of the last 32 without having come is lost. */
            if (heard > 32 && (before >> 31 & 1u) == 0u) {
                NetG.all.lost++;
                NetG.second.lost++;
            }
        }
    } else if (N->level && !N->named && data[0] == NETMSG_EVENTS) {
        NetMsgEvents m;

        if (!NetMsg_ReadEvents(data, size, &m) || m.epoch != N->state.epoch)
            return;
        if (m.time == NETEV_AT_ONCE)
            events(m.bytes, m.size);
        else
            later(&m);
    } else if (N->level && !N->named && data[0] == NETMSG_OWN) {
        NetMsgOwn m;

        if (NetMsg_ReadOwn(data, size, &m) && m.epoch == N->state.epoch && m.time > N->own.host.time) {
            N->own.host = m;
            N->own.hostAt = EngineNet_Ms();
            N->own.fresh = 1;
        }
    }
}

/* ---- his own player ------------------------------------------------------------------------------------ */

/* The routine that moves him now, if it is one that needs nothing but him and the map; else 0. */
static uint32_t control(void)
{
    static const char *const known[] = { "PlayerControl", "CrouchControl", "PlayerNoGravControl", "PlayerFloatControl",
                                         "PlayerSwimControl" };
    static const PcodeObject *of;       /* the last answer: the routines are hundreds, and it hardly changes */
    static uint32_t           asked, answer;
    const PcodeObject        *o = Engine_Scripts();
    const uint32_t            addr = Entity_GetRaw(&N->own.e, O_CONTROL / 4u);
    const ObjectEntry        *r;
    size_t                    i;

    if (o == of && addr == asked)
        return answer;
    of = o;
    asked = addr;
    answer = 0u;
    r = o != NULL ? Object_FindRoutineByAddr(o, addr) : NULL;
    for (i = 0; r != NULL && i < sizeof known / sizeof known[0]; i++)
        if (strcmp(r->name, known[i]) == 0)
            answer = addr;
    return answer;
}

/* The host has had the player there after command host.input; where was he here? */
static void compare(void)
{
    const NetMsgOwn *h = &N->own.host;
    const Kept      *k = &N->own.kept[h->input % KEPT];
    float            off[3], other[3], far = 0.0f, push = 0.0f, part;
    int              i, n;

    N->own.fresh = 0;
    if (!N->own.valid) {                /* he begins where the host has him */
        Entity_SetOrigin(&N->own.e, h->at[0], h->at[1], h->at[2]);
        Entity_SetVelocity(&N->own.e, h->speed[0], h->speed[1], h->speed[2]);
        N->own.valid = 1;
        N->own.compared = h->input;
        memset(N->own.kept, 0, sizeof N->own.kept);
        return;
    }
    if (h->input <= N->own.compared || h->input == 0u || k->number != h->input)
        return;                         /* the first state after a command: later ones have gone on with it */
    N->own.compared = h->input;
    for (i = 0; i < 3; i++) {
        off[i] = h->at[i] - k->at[i];
        other[i] = h->speed[i] - k->speed[i];
        far += off[i] * off[i];
        push += other[i] * other[i];
    }
    far = sqrtf(far);
    push = sqrtf(push);
    if (NetG.trace) {
        char line[160];

        snprintf(line, sizeof line, "NETOFF n=%u by %.1f %.1f %.1f speed %.0f %.0f %.0f, here %.0f %.0f %.0f", (unsigned)h->input, (double)off[0],
                 (double)off[1], (double)off[2], (double)h->speed[0], (double)h->speed[1], (double)h->speed[2], (double)k->speed[0],
                 (double)k->speed[1], (double)k->speed[2]);
        PAL_Log(line);
    }
    if (far <= 3.0f * FAR) {            /* else he came back to life elsewhere, and the word of it is still on its way */
        NetG.all.off += (double)far;
        NetG.second.off += (double)far;
        NetG.all.offs++;
        NetG.second.offs++;
        if ((double)far > NetG.all.offMost) NetG.all.offMost = (double)far;
        if ((double)far > NetG.second.offMost) NetG.second.offMost = (double)far;
    }
    /* The host uses a command a part of a frame earlier or later than it was made here: up to 15 units at full run mean
     * nothing. What lasts, and what is more, is taken in, faster the more it is. */
    part = far > FAR ? 1.0f : far > 48.0f ? 0.5f : far > 16.0f ? 0.2f : 0.08f;
    if (part > 0.1f) {
        NetG.all.corrections++;
        NetG.second.corrections++;
    }
    if (part == 1.0f) {
        NetG.all.snaps++;
        NetG.second.snaps++;
    }
    for (i = 0; i < 3; i++) {
        const float by = off[i] * part;
        float       v[3];

        Entity_GetVelocity(&N->own.e, v);
        if (push > PUSHED)
            v[i] += other[i];
        Entity_SetVelocity(&N->own.e, v[0], v[1], v[2]);
        Entity_SetFloat(&N->own.e, ENTITY_O_ORIGIN_X / 4u + (unsigned)i, Entity_GetFloat(&N->own.e, ENTITY_O_ORIGIN_X / 4u + (unsigned)i) + by);
        N->own.smooth[i] = far > 3.0f * FAR ? 0.0f : N->own.smooth[i] - by;
        for (n = 0; n < KEPT; n++) {
            N->own.kept[n].at[i] += by;
            if (push > PUSHED)
                N->own.kept[n].speed[i] += other[i];
        }
    }
}

/* One frame of his movement, as SV_RunServerThink and the actor's motion do it at the host. */
static void step(const EngineCommand *c, uint32_t routine, float dt)
{
    World *w = Engine_World();
    Entity *e = Entity_At(Engine_EntityPool(), N->slot);
    float   v[3];

    *e = N->own.e;
    w->playersThink = NULL;
    w->playerSlot = -1;
    World_BeginFrame(w, dt);            /* only the scripts' clock */
    EnginePlayers_LoadCommand(w, c, e, N->speeds);
    (void)World_RunRoutine(w, N->slot, routine);
    if (!Entity_IsLive(Engine_EntityPool(), N->slot)) {
        N->own.known = N->own.valid = 0;
        return;
    }
    Entity_GetVelocity(e, v);
    Entity_SetFloat(e, ENTITY_O_SPEED / 4u, sqrtf(v[0] * v[0] + v[1] * v[1]));      /* the end of PlayerThink */
    if (w->motionFn != NULL)
        w->motionFn(w, e, N->slot, dt);
    World_ClearMessages(w, N->slot);    /* what they would tell his other routine: that is the host's */
    N->own.e = *e;
    Entity_GetOrigin(e, v);
    if (!number_ok(v[0]) || !number_ok(v[1]) || !number_ok(v[2]))
        N->own.known = N->own.valid = 0;
}

static float turned(float a)
{
    a = fmodf(a, TWO_PI);
    return a > 0.5f * TWO_PI ? a - TWO_PI : a < -0.5f * TWO_PI ? a + TWO_PI : a;
}

/* ---- the command ------------------------------------------------------------------------------------------ */

void EngineNet_ReadInput(void)
{
    EngineCommand *c;

    if (N == NULL)
        return;
    c = &N->command;
    memset(c, 0, sizeof *c);
    Input_GetMoveIntent(&c->forward, &c->side, &c->turn);
    c->vertical = Input_Vertical();
    c->flags = Input_CommandFlags();
    c->camera = Input_CameraBits();
    c->impulse = Input_TakeImpulse();
    c->aim = Input_TakeAim();
    N->read = 1;
}

static uint8_t ms_of(float dt) { return (uint8_t)(dt < 0.002f ? 1 : dt > 0.25f ? 250 : (int)(dt * 1000.0f)); }

static void command_send(const EngineCommand *c, float dt, int ahead)
{
    NetMsgInput m;
    NetCommand *n;
    uint8_t     out[NET_STATE_BYTES];
    int         i;

    memmove(N->sent + 1, N->sent, sizeof N->sent - sizeof N->sent[0]);
    n = &N->sent[0];
    memset(n, 0, sizeof *n);
    n->axis[NETCMD_FORWARD] = c->forward;
    n->axis[NETCMD_SIDEWAYS] = c->side;
    n->axis[NETCMD_VERTICAL] = c->vertical;
    if (ahead) {
        const float yaw = turned(Entity_GetFloat(&N->own.e, ENTITY_O_YAW / 4u));

        n->axis[NETCMD_PLAYER_ANGLE] = yaw == 0.0f ? TWO_PI : yaw;      /* 0 is none */
    } else {
        n->axis[NETCMD_ANGLE_DELTA] = c->turn;
    }
    for (i = 0; i < NETCMD_AXES; i++)
        if (!isfinite(n->axis[i]))
            n->axis[i] = 0.0f;
    n->flags = (c->flags & 0xffu) | (c->camera & (INPUT_CAMERA_LOOK | INPUT_CAMERA_RAISE | INPUT_CAMERA_MID | INPUT_CAMERA_LOWER)) |
               N->own.body << NETFLAG_BODY_SHIFT | ((unsigned)c->aim & 3u) << NETFLAG_AIM_SHIFT;
    n->impulse = (uint8_t)(c->impulse > 0 && c->impulse < 256 ? c->impulse : 0);
    n->ms = ms_of(dt);
    memset(&m, 0, sizeof m);
    m.epoch = N->state.epoch;
    m.have = N->state.newest;
    m.bits = N->state.bits;
    m.heard = N->state.heard != 0;
    m.number = N->input;
    m.commands = N->input < 4u ? (int)N->input : 4;
    memcpy(m.command, N->sent, (size_t)m.commands * sizeof m.command[0]);
    if (EngineNet_Send(0, out, NetMsg_WriteInput(out, &m), 0)) {
        NetG.all.statesOut++;
        NetG.second.statesOut++;
    }
}

/* ---- the picture --------------------------------------------------------------------------------------------- */

/* The states' actors into the engine's pool, in the form the drawing, the sounds and the mover read (engine_demo.c does
 * the same with a recording's). Only those that have changed, and those that were moved ahead of the states for the last
 * picture: on a 3DS every actor that is touched costs forty misses of its cache. */
static int actor_show(int slot)         /* 1 = another brush than before, or one no more */
{
    const Entity *from = &N->pool.slots[slot];
    Entity       *to = &Engine_EntityPool()->slots[slot];
    const int     there = Entity_IsPresent(from);
    const int16_t brush = there && Entity_HasFlag(from, ENTITY_FLAG_POLYOBJ) ? (int16_t)Entity_GetInt(from, ENTITY_O_UNION_08 / 4u) : -1;
    const int     other = brush != N->brush[slot];

    if (!there && !N->was[slot])
        return 0;
    Engine_EntityPool()->liveCount += (uint32_t)there - N->was[slot];
    N->was[slot] = (uint8_t)there;
    N->brush[slot] = brush;
    Clactors_FromWire(Engine_Clactors(), slot, from);
    Clactors_ToEntity(Engine_Clactors(), slot, to);
    Clactors_SyncEntity(Engine_Clactors(), to, slot);
    return other;
}

static void actors_show(void)
{
    WorldPlayers *wp = EnginePlayers_Table();
    EntityPool   *view = Engine_EntityPool();
    const int     n = NetStateClient_Show(&N->state, &N->pool);
    int           i, all = 0;

    for (i = 0; i < n; i++)
        all |= actor_show(N->state.drawn[i]);
    for (i = 0; i < N->agains; i++)     /* one may have been among those */
        all |= actor_show(N->again[i]);
    WorldEffects_Follow(N->state.drawn, n, all);        /* brushes follow their actors, nothing moves */
    if (!all)
        WorldEffects_Follow(N->again, N->agains, 0);
    N->agains = 0;
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)            /* the states say nothing of health */
        if (wp->p[i].active && slot_ok(wp->p[i].entity) && N->was[wp->p[i].entity])
            Entity_SetHealth(&view->slots[wp->p[i].entity], wp->p[i].flags & 1u ? 100 : 0);
}

static void ahead_of(int slot)          /* it is to be put back before the next picture */
{
    if (N->agains < (int)(sizeof N->again / sizeof N->again[0]))
        N->again[N->agains++] = (uint16_t)slot;
}

/* What is fixed to him, as far as he is ahead of the states and turned by as much. */
static void parts_show(const float ahead[3], float turn)
{
    EntityPool *view = Engine_EntityPool();
    const float s = sinf(turn), c = cosf(turn);
    float       p[3], o[3];
    int         i;

    if (!Entity_IsPresent(&N->pool.slots[N->slot]))
        return;
    Entity_GetOrigin(&N->pool.slots[N->slot], p);
    for (i = 0; i < N->parts; i++) {
        Entity *e = &view->slots[N->part[i]];

        if (N->part[i] == N->slot || N->part[i] == N->camera || !Entity_IsPresent(&N->pool.slots[N->part[i]]))
            continue;
        Entity_GetOrigin(&N->pool.slots[N->part[i]], o);
        o[0] -= p[0];
        o[1] -= p[1];
        ahead_of(N->part[i]);
        Entity_SetOrigin(e, p[0] + ahead[0] + c * o[0] - s * o[1], p[1] + ahead[1] + s * o[0] + c * o[1], o[2] + ahead[2]);
        Entity_SetFloat(e, ENTITY_O_YAW / 4u, Entity_GetFloat(&N->pool.slots[N->part[i]], ENTITY_O_YAW / 4u) + turn);
    }
}

static void camera_show(const float ahead[3], float turn)
{
    float o[3], a[3], p[3], s, c;

    if (N->camera < 0 || !Entity_IsPresent(&N->pool.slots[N->camera]))
        return;                         /* the last view stays */
    Entity_GetOrigin(&N->pool.slots[N->camera], o);
    Entity_GetAngles(&N->pool.slots[N->camera], a);
    if (N->follows && N->slot >= 0 && Entity_IsPresent(&N->pool.slots[N->slot])) {
        Entity_GetOrigin(&N->pool.slots[N->slot], p);
        s = sinf(turn);
        c = cosf(turn);
        o[0] -= p[0];
        o[1] -= p[1];
        N->view[0] = p[0] + ahead[0] + c * o[0] - s * o[1];
        N->view[1] = p[1] + ahead[1] + s * o[0] + c * o[1];
        N->view[2] = o[2] + ahead[2];
        a[0] += turn;
    } else {
        memcpy(N->view, o, sizeof o);
    }
    N->view[3] = a[0] * DEG + 90.0f;    /* the actor's axes to the view's, as engine_camera.c */
    N->view[4] = a[1] * DEG - 90.0f;
    N->view[5] = a[2] * DEG;
    N->seen = 1;
}

/* He as the host has him by the newest word, but where he is here. */
static void own_show(float ahead[3], float *turn, float dt)
{
    EntityPool  *view = Engine_EntityPool();
    const float  fade = expf(-10.0f * dt);
    Entity       wire;
    float        at[3], was[3], v[3];
    int          i;

    NetEntityDelta_Defaults(&wire);
    if (NetStateClient_Newest(&N->state, N->slot, &wire)) {
        Clactors_FromWire(Engine_Clactors(), N->slot, &wire);
        Clactors_ToEntity(Engine_Clactors(), N->slot, &view->slots[N->slot]);
        N->was[N->slot] = 1;
    } else {
        Clactors_ToEntity(Engine_Clactors(), N->slot, &view->slots[N->slot]);
    }
    Entity_GetOrigin(&N->own.e, at);
    for (i = 0; i < 3; i++) {
        N->own.smooth[i] *= fade;
        at[i] += N->own.smooth[i];
    }
    Entity_SetOrigin(&view->slots[N->slot], at[0], at[1], at[2]);
    Entity_GetVelocity(&N->own.e, v);
    Entity_SetVelocity(&view->slots[N->slot], v[0], v[1], v[2]);
    Entity_SetFloat(&view->slots[N->slot], ENTITY_O_YAW / 4u, Entity_GetFloat(&N->own.e, ENTITY_O_YAW / 4u));
    Entity_SetHealth(&view->slots[N->slot], N->stat.health);
    if (Entity_IsPresent(&N->pool.slots[N->slot])) {
        Entity_GetOrigin(&N->pool.slots[N->slot], was);
        for (i = 0; i < 3; i++) ahead[i] = at[i] - was[i];
        *turn = turned(Entity_GetFloat(&N->own.e, ENTITY_O_YAW / 4u) - Entity_GetFloat(&N->pool.slots[N->slot], ENTITY_O_YAW / 4u));
    }
}

void EngineNet_ClientFrame(float dt)
{
    World        *w = Engine_World();
    EngineCommand c;
    uint32_t      routine;
    float         ahead[3] = { 0.0f, 0.0f, 0.0f }, turn = 0.0f;
    const double  began = PAL_Time_Seconds();
    int           moves;

    if (N == NULL || !N->level || w == NULL)
        return;
    N->shown = NetStateClient_Clock(&N->state, EngineNet_Ms());
    actors_show();
    w->time = N->own.host.time != 0u ? N->own.host.clock + (float)(EngineNet_Ms() - N->own.hostAt) * 0.001f : (float)N->shown * 0.001f;
    due();
    if (!N->level)
        return;
    Engine_SetPlayerSlot(N->slot >= 0 && Entity_IsLive(Engine_EntityPool(), N->slot) ? N->slot : -1);

    memset(&c, 0, sizeof c);
    if (NetG.bot) {
        const int *levels;
        int        selected;

        if (EngineLevel_Choices(&levels, &selected) > 0) {      /* a page of exits, and nobody to choose */
            EngineLevel_Cancel();
            EngineBots_TurnAway(N->place);
        }
    }
    if (N->running && N->state.heard != 0) {
        if (NetG.bot)
            (void)EngineBots_Command(N->place, dt, &c);
        else if (N->read)
            c = N->command;
    }
    N->read = 0;
    memset(&N->command, 0, sizeof N->command);

    if (N->own.fresh)
        compare();
    routine = N->own.known && N->own.valid && N->alive && N->running && N->slot >= 0 &&
              (Entity_GetRaw(&N->own.e, ENTITY_O_PCSAV_FLAG / 4u) & 0x4000u) == 0u ? control() : 0u;
    moves = routine != 0u;
    N->input++;
    if (moves) {
        Kept *k = &N->own.kept[N->input % KEPT];

        ahead_of(N->slot);
        step(&c, routine, dt > 0.1f ? 0.1f : dt);
        moves = N->own.known;
        k->number = N->input;
        Entity_GetOrigin(&N->own.e, k->at);
        Entity_GetVelocity(&N->own.e, k->speed);
    } else {
        N->own.valid = 0;               /* he begins again where the host has him */
    }
    if (N->state.heard != 0)
        command_send(&c, dt, moves);
    if (moves) {
        own_show(ahead, &turn, dt);
        parts_show(ahead, turn);
    }
    camera_show(ahead, (c.camera & INPUT_CAMERA_LOOK) != 0u ? turn : 0.0f);     /* else the script holds the view still */
    if (NetG.trace) {
        const WorldPlayers *wp = EnginePlayers_Table();
        char                line[120];
        int                 i;

        for (i = 0; i < ENGINE_PLAYERS_MAX; i++) {
            const int s = wp->p[i].entity;
            float     o[3];

            if (!wp->p[i].active || !slot_ok(s) || !Entity_IsPresent(&N->pool.slots[s]))
                continue;
            Entity_GetOrigin(&N->pool.slots[s], o);
            snprintf(line, sizeof line, "NETAT e=%u ms=%u p=%d slot=%d %.1f %.1f %.1f yaw=%.2f", N->state.epoch, (unsigned)N->shown, i, s,
                     (double)o[0], (double)o[1], (double)o[2], (double)Entity_GetFloat(&N->pool.slots[s], ENTITY_O_YAW / 4u));
            PAL_Log(line);
        }
        if (moves) {
            float o[3];

            Entity_GetOrigin(&N->own.e, o);
            snprintf(line, sizeof line, "NETOWN e=%u n=%u %.1f %.1f %.1f yaw=%.2f view=%.2f follows=%d", N->state.epoch, (unsigned)N->input,
                     (double)o[0], (double)o[1], (double)o[2], (double)Entity_GetFloat(&N->own.e, ENTITY_O_YAW / 4u),
                     (double)turned(N->view[3] / DEG), N->follows);
            PAL_Log(line);
        }
    }
    NetG.all.cost += PAL_Time_Seconds() - began;
    NetG.second.cost += PAL_Time_Seconds() - began;
}

/* ---- for the rest of the engine -------------------------------------------------------------------------------- */

const NetStatState *EngineNet_Stat(void) { return N != NULL && N->level && N->state.heard != 0 ? &N->stat : NULL; }

int EngineNet_View(float origin[3], float *yawDeg, float *pitchDeg, float *rollDeg)
{
    if (N == NULL || !N->seen)
        return 0;
    memcpy(origin, N->view, 3 * sizeof(float));
    *yawDeg = N->view[3];
    *pitchDeg = N->view[4];
    *rollDeg = N->view[5];
    return 1;
}

static void ask(int what, int value)
{
    NetMsgAsk m;
    uint8_t   out[NET_STATE_BYTES];

    m.what = (uint8_t)what;
    m.value = (int16_t)value;
    if (N != NULL && N->level)
        (void)EngineNet_Send(0, out, NetMsg_WriteAsk(out, &m), 1);
}

void EngineNet_Answer(int level) { ask(NETASK_ANSWER, level); }
void EngineNet_Key(InventoryKey key) { ask(NETASK_KEY, (int)key); }

void EngineNet_Choose(int weapon, uint32_t kind, int use)
{
    int bit;

    for (bit = 0; bit < 32 && (kind >> bit & 1u) == 0u; bit++) ;
    if (bit < 32)
        ask(weapon ? NETASK_WEAPON : use ? NETASK_USE : NETASK_ITEM, bit);
}

int NetClient_Say(const NetMsgSay *m)
{
    uint8_t out[NET_STATE_BYTES];

    return N != NULL && N->level && EngineNet_Send(0, out, NetMsg_WriteSay(out, m), 1);
}

void NetClient_Line(char *out, int cap)
{
    const WorldPlayers *wp = EnginePlayers_Table();
    int                 i, at;

    if (N == NULL || !N->level) {
        snprintf(out, (size_t)cap, "waiting trip=%d", NetLink_RoundTrip(&NetG.link, 0));
        return;
    }
    at = snprintf(out, (size_t)cap, "map=%s ms=%u trip=%d delay=%d ahead=%d nonsense=%u players=", Engine_LevelName(), (unsigned)N->shown,
                  NetLink_RoundTrip(&NetG.link, 0), (int)(N->state.time - N->shown), N->own.valid, N->nonsense + N->state.refused);
    for (i = 0; i < ENGINE_PLAYERS_MAX && at < cap - 40; i++)
        if (wp->p[i].active)
            at += snprintf(out + at, (size_t)(cap - at), "%d:%s:%d,", i, wp->p[i].name, wp->p[i].score);
}
