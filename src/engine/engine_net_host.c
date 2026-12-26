/*
 * engine_net_host.c — the machine that runs a network game: who joins, what they do, and what they are sent.
 *
 * A guest is a peer of the link (number g) and, once he is let in, a player of the table (place g->player). The simulation
 * knows nothing of the network: his commands go in as EnginePlayers_SetCommand, and what the scripts do comes out through
 * hooks that only take note.
 *
 * THE COMMANDS. A guest repeats his last ones in every datagram. The newest is held until another comes; what was only
 * tapped in one that was skipped is added to it. However many arrive, his player gets one turn in each frame of the host:
 * nobody becomes faster by sending more. Without a word for QUIET seconds he stands still.
 *
 * HIS OWN PLAYER is told to a guest twice: as an actor in the states, which he sees a moment late, and at once in OWN and
 * BODY, from which his machine moves the player ahead of the host (engine_net_client.c). A BODY that is whole is a new
 * beginning: his yaw counts only after he knows of it (NETFLAG_BODY_SHIFT), else the first command after a return to
 * life would turn him to where he looked before.
 *
 * Provenance: original. Who hears a sound: 0x476190; loops that play are told to who comes later, which retail does not.
 */
#include "engine_net_local.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio/engine_audio.h"
#include "console/console.h"
#include "engine_bots.h"
#include "engine_camera.h"
#include "engine_frame.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "input/input.h"
#include "net/net_effects.h"
#include "net/sizebuf.h"
#include "net/stat_live.h"
#include "net/stat_write.h"
#include "pal.h"
#include "pcode/prims.h"
#include "pcode/prims_player.h"
#include "world/world.h"
#include "world/world_collide.h"
#include "world/world_effects.h"
#include "world/world_msg.h"

#define QUIET       0.4                 /* s without a command: he lets go of everything */
#define HELLO_MOST  6.0                 /* s from meeting to HELLO */
#define READY_MOST  45.0                /* s to load a level; the link gives up a silent one before */
#define ROOM_MOST   20.0                /* s he waits for a level that is just beginning */
#define AGAIN       15.0                /* s after the end the next game begins (ND-10) */
#define BODY_EVERY  0.1                 /* s between changes that can wait */
#define IMPULSES    4
#define LOOPS       64
#define TWO_PI      6.28318530717958648f
#define CAMERA_BITS (INPUT_CAMERA_LOOK | INPUT_CAMERA_RAISE | INPUT_CAMERA_MID | INPUT_CAMERA_LOWER)
#define TAPPED      (INPUT_CMD_USE | INPUT_CMD_JUMP | INPUT_CMD_ATTACK | INPUT_CMD_ATTACKUP)

typedef struct Guest {
    int           there, hello, player, ready;          /* player: -1 = not in the game yet */
    double        since, heard, named;  /* named: when he was told of the level */
    NetMsgHello   who;
    uint32_t      input;                /* number of his newest command */
    EngineCommand held;
    unsigned      taps, camera;
    int           unused, aim, impulse[IMPULSES], impulses;
    float         turn, angle;          /* angle: 0 = none that counts */

    int           body, bodySlot, whole, alive;         /* number of the last whole BODY; one is due */
    double        bodyAt;
    uint32_t      told[NETBODY_WORDS];
    NetStatState  stat;
    uint8_t       you[32];
    int           youSize;
    uint8_t       ev[2][NETMSG_EVENT_BYTES];            /* [0] at once, [1] with the picture */
    int           evSize[2];
} Guest;

static struct Host {
    NetStateHost state;
    Guest        g[NET_LINK_PEERS];
    uint32_t     ms;                    /* the clock the states and events go by: also while the level stands still */
    float        part;
    unsigned     serial;                /* Engine_MapSerial of the level the others know of */
    uint8_t      epoch;
    uint32_t     map;
    uint8_t      list[NETMSG_EVENT_BYTES], game[16];    /* the last NETEV_PLAYERS and NETEV_GAME */
    int          listSize, gameSize;
    struct { int slot, sound; } loop[LOOPS];            /* sound 0 = none here */
    NetSaid      said[ENGINE_PLAYERS_MAX];
} *H;

/* ---- what is to be told ----------------------------------------------------------------- */

static void events_send(Guest *g, int with)
{
    NetMsgEvents m;
    uint8_t      out[NET_STATE_BYTES];

    if (g->evSize[with] == 0)
        return;
    m.epoch = H->epoch;
    m.time = with ? H->ms : NETEV_AT_ONCE;
    m.size = g->evSize[with];
    m.bytes = g->ev[with];
    (void)EngineNet_Send((int)(g - H->g), out, NetMsg_WriteEvents(out, &m), 1);
    g->evSize[with] = 0;
}

static void tell(Guest *g, int with, const SizeBuf *b)
{
    if (!g->ready || b->overflow || b->len > NETMSG_EVENT_BYTES)
        return;
    if (g->evSize[with] + b->len > NETMSG_EVENT_BYTES)
        events_send(g, with);
    memcpy(g->ev[with] + g->evSize[with], b->base, (size_t)b->len);
    g->evSize[with] += b->len;
}

static uint8_t g_event[NETMSG_EVENT_BYTES];
static SizeBuf event(int kind)
{
    SizeBuf b;

    Msg_Init(&b, g_event, (int)sizeof g_event);
    Msg_WriteByte(&b, kind);
    return b;
}

static void tell_all(int with, const SizeBuf *b)
{
    int i;

    for (i = 0; i < NET_LINK_PEERS; i++)
        tell(&H->g[i], with, b);
}

static Guest *guest_of(int player)
{
    int i;

    for (i = 0; H != NULL && i < NET_LINK_PEERS; i++)
        if (H->g[i].there && H->g[i].player == player)
            return &H->g[i];
    return NULL;
}

static void tell_player(int player, const SizeBuf *b)
{
    Guest *g = player != PRIMS_PLAYER_ALL ? guest_of(player) : NULL;

    if (player == PRIMS_PLAYER_ALL)
        tell_all(0, b);
    else if (g != NULL)
        tell(g, 0, b);
}

static const Entity *actor_of(const Guest *g)
{
    const EntityPool *pool = Engine_EntityPool();
    const int         slot = g->player >= 0 ? EnginePlayers_Table()->p[g->player].entity : -1;

    return Entity_IsLive(pool, slot) ? Entity_ConstAt(pool, slot) : NULL;
}

static int16_t near_short(float v) { return (int16_t)(v > -32767.0f ? v < 32767.0f ? (int)lrintf(v) : 32767 : -32767); }

/* ---- hooks: what the scripts do for the others ---------------------------------------------- */

static void on_text(void *user, int player, float time, int flags, int channel, const char *text)
{
    SizeBuf b = event(NETEV_TEXT);
    char    line[200];

    (void)user;
    snprintf(line, sizeof line, "%s", text != NULL ? text : "");
    Msg_WriteFloat(&b, time > 0.0f && time < 60.0f ? time : 3.0f);
    Msg_WriteByte(&b, flags);
    Msg_WriteByte(&b, channel);
    Msg_WriteString(&b, line);
    tell_player(player, &b);
}

static void on_page(void *user, int section, int page)
{
    SizeBuf b = event(NETEV_PAGE);

    (void)user;
    Msg_WriteByte(&b, section);
    Msg_WriteShort(&b, page);
    tell_all(0, &b);
}

static void on_pdd(void *user, int player, int section)
{
    SizeBuf b = event(NETEV_PDD);

    (void)user;
    Msg_WriteByte(&b, section);
    tell_player(player, &b);
}

static void on_music(void *user, int song)
{
    SizeBuf b = event(NETEV_MUSIC);

    (void)user;
    Msg_WriteShort(&b, song);
    tell_all(0, &b);
}

static void on_particle(int type, int sub, const float pos[3], float f, int kind, const float vec[3])
{
    SizeBuf b = event(NETEV_PARTICLE);
    int     i;

    if (H == NULL)
        return;
    Msg_WriteByte(&b, type);
    Msg_WriteByte(&b, sub);
    for (i = 0; i < 3; i++) Msg_WriteShort(&b, near_short(pos[i]));
    Msg_WriteFloat(&b, f);
    Msg_WriteByte(&b, kind);
    for (i = 0; kind != 0 && i < 3; i++) Msg_WriteFloat(&b, vec[i]);
    tell_all(1, &b);
}

static void sound_event(SizeBuf *b, int slot, int sound, int mode, const float at[3])
{
    int i;

    Msg_WriteByte(b, mode);
    Msg_WriteShort(b, sound);
    Msg_WriteShort(b, slot);
    for (i = 0; i < 3; i++) Msg_WriteShort(b, near_short(at[i]));
}

static void loop_note(int slot, int sound, int mode)
{
    int i, unused = -1;

    for (i = 0; i < LOOPS; i++) {
        if (H->loop[i].sound != 0 && !Entity_IsLive(Engine_EntityPool(), H->loop[i].slot))
            H->loop[i].sound = 0;
        if (H->loop[i].sound != 0 && H->loop[i].slot == slot && (sound == -1 || H->loop[i].sound == sound))
            H->loop[i].sound = 0;
        if (H->loop[i].sound == 0 && unused < 0)
            unused = i;
    }
    if (mode != PCODE_PRIM_SOUND_STOP && unused >= 0 && EngineAudio_SoundLoops(sound)) {
        H->loop[unused].slot = slot;
        H->loop[unused].sound = sound;
    }
}

void NetHost_Sound(int slot, int sound, int mode)
{
    const EntityPool *pool = Engine_EntityPool();
    float             at[3] = { 0.0f, 0.0f, 0.0f }, ear[3];
    int               i;
    SizeBuf           b;

    if (H == NULL || slot < 0 || slot >= ENTITY_MAX_SLOTS || sound < -32767 || sound > 32767)
        return;
    if (Entity_IsLive(pool, slot))
        Entity_GetOrigin(Entity_ConstAt(pool, slot), at);
    loop_note(slot, sound < -1 ? -sound : sound, mode);
    b = event(NETEV_SOUND);
    sound_event(&b, slot, sound, mode, at);
    for (i = 0; i < NET_LINK_PEERS; i++) {
        Guest        *g = &H->g[i];
        const Entity *e = g->ready ? actor_of(g) : NULL;

        if (!g->ready)
            continue;
        if (e != NULL && mode != PCODE_PRIM_SOUND_STOP) {
            Entity_GetOrigin(e, ear);
            if (!EngineAudio_Reaches(sound < 0 ? -sound : sound, at, ear))
                continue;
        }
        tell(g, g->player < 0 || EnginePlayers_Table()->p[g->player].entity != slot, &b);     /* his own at once */
    }
}

void NetHost_Born(int slot) { if (H != NULL) NetStateHost_Born(&H->state, slot); }

/* ---- who is there ------------------------------------------------------------------------------ */

int NetHost_Open(void)
{
    EnginePlayersRemote r;

    H = (struct Host *)PAL_Mem_Alloc(sizeof *H);
    if (H == NULL)
        return 0;
    memset(&r, 0, sizeof r);
    r.text = on_text;
    r.download = on_page;
    r.openPdd = on_pdd;
    r.music = on_music;
    EnginePlayers_SetRemote(&r);
    WorldEffects_SetTap(on_particle);
    H->serial = Engine_MapSerial() - 1u;                /* the level that runs already is a new one for whoever joins */
    NetHost_NewLevel();
    return 1;
}

void NetHost_Close(void)
{
    int i;

    EnginePlayers_SetRemote(NULL);
    WorldEffects_SetTap(NULL);
    if (H == NULL)
        return;
    for (i = 0; i < NET_LINK_PEERS; i++)
        if (H->g[i].there && H->g[i].player >= 0)
            EnginePlayers_Leave(H->g[i].player);
    PAL_Mem_Free(H);
    H = NULL;
}

int NetHost_People(void)
{
    int i, n = 0;

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        n += EnginePlayers_Table()->p[i].active && !EngineBots_Is(i);
    return n;
}

void NetHost_Met(int peer)
{
    Guest *g = &H->g[peer];

    memset(g, 0, sizeof *g);
    g->there = 1;
    g->player = -1;
    g->bodySlot = -1;
    g->since = PAL_Time_Seconds();
}

static void say(const char *name, const char *what)
{
    char line[96];

    snprintf(line, sizeof line, "%.23s %s", name, what);
    EnginePlayers_Tell(3.0f, 0xfe, 1, line);
    PAL_Log(line);
}

void NetHost_Gone(int peer, uint32_t reason)
{
    Guest *g = &H->g[peer];

    if (g->there && g->player >= 0) {
        g->ready = 0;
        say(g->who.name, reason == NET_LINK_SILENT ? "lost the connection" : "left the game");
        EnginePlayers_Leave(g->player);
    }
    NetStateHost_Leave(&H->state, peer);
    memset(g, 0, sizeof *g);
    g->player = -1;
}

static void throw_out(Guest *g, uint32_t reason)
{
    const int peer = (int)(g - H->g);

    NetLink_Drop(&NetG.link, peer, reason);
    NetHost_Gone(peer, reason);
}

/* ---- the level ------------------------------------------------------------------------------------- */

static void level_send(Guest *g)
{
    const EngineNetRules *r = EngineLevel_NetRules();
    NetMsgLevel           m;
    uint8_t               out[NET_STATE_BYTES];

    memset(&m, 0, sizeof m);
    m.epoch = H->epoch;
    m.map = H->map;
    m.rules = NETRULE_COUNT;
    m.rule[NETRULE_TYPE] = (float)r->type;
    m.rule[NETRULE_TEAMS] = (float)r->teams;
    m.rule[NETRULE_SCORE] = r->scoreLimit;
    m.rule[NETRULE_MINUTES] = r->timeLimit;
    m.rule[NETRULE_FORWARD] = Console_GetFloat("in_ForwardSpeed", 100.0f);
    m.rule[NETRULE_SIDE] = Console_GetFloat("in_SideSpeed", 100.0f);
    m.rule[NETRULE_RUN] = Console_GetFloat("in_SpeedModifier", 3.0f);
    m.rule[NETRULE_VERTICAL] = Console_GetFloat("in_VerticalSpeed", 80.0f);
    snprintf(m.name, sizeof m.name, "%.15s", Engine_LevelName());
    g->ready = 0;
    g->named = PAL_Time_Seconds();
    g->evSize[0] = g->evSize[1] = 0;
    EnginePlayers_SetReady(g->player, 0);
    NetStateHost_Leave(&H->state, (int)(g - H->g));
    (void)EngineNet_Send((int)(g - H->g), out, NetMsg_WriteLevel(out, &m), 1);
}

void NetHost_NewLevel(void)
{
    int i;

    if (H->serial == Engine_MapSerial() || !EngineLevel_InGame() || EngineLevel_NetGame() == 0)
        return;
    H->serial = Engine_MapSerial();
    H->epoch = (uint8_t)(H->epoch == 255u ? 1u : H->epoch + 1u);
    H->map = EngineNet_MapSum();
    H->ms = 0u;
    H->part = 0.0f;
    H->listSize = H->gameSize = 0;
    memset(H->loop, 0, sizeof H->loop);
    NetStateHost_Level(&H->state, H->epoch);
    for (i = 0; i < NET_LINK_PEERS; i++) {
        Guest *g = &H->g[i];

        if (!g->there || g->player < 0)
            continue;
        if (!EnginePlayers_Table()->p[g->player].active)
            throw_out(g, NETGONE_ACTORS);       /* there was no room for him */
        else
            level_send(g);
    }
}

/* Two players of one name are told apart. */
static void name_him(Guest *g)
{
    char plain[NETMSG_NAME];
    int  i, n;

    snprintf(plain, sizeof plain, "%.15s", g->who.name[0] != '\0' ? g->who.name : "Player");
    snprintf(g->who.name, sizeof g->who.name, "%s", plain);
    for (n = 2, i = 0; i < ENGINE_PLAYERS_MAX && n < 10; i++)
        if (EnginePlayers_Table()->p[i].active && strcmp(EnginePlayers_Table()->p[i].name, g->who.name) == 0) {
            snprintf(g->who.name, sizeof g->who.name, "%.13s-%c", plain, '0' + n++);
            i = -1;
        }
}

static void let_in(Guest *g)
{
    NetMsgWelcome m;
    uint8_t       out[NET_STATE_BYTES];
    const char   *why = "";

    if (EngineLevel_State() != ENGINE_LEVEL_RUNNING) {
        if (PAL_Time_Seconds() > g->since + ROOM_MOST)
            throw_out(g, NETGONE_ENDED);
        return;
    }
    name_him(g);
    g->player = EnginePlayers_Join(g->who.name, g->who.team, 0, &why);
    if (g->player < 0 && strncmp(why, "In transition", 13) != 0 && EngineBots_MakeRoom())
        g->player = EnginePlayers_Join(g->who.name, g->who.team, 0, &why);
    if (g->player < 0) {
        PAL_Log(why);
        if (strncmp(why, "In transition", 13) != 0)
            throw_out(g, strcmp(why, "No free actors") == 0 ? NETGONE_ACTORS : NETGONE_FULL);
        else if (PAL_Time_Seconds() > g->since + ROOM_MOST)
            throw_out(g, NETGONE_ENDED);
        return;
    }
    memset(&H->said[g->player], 0, sizeof H->said[g->player]);
    m.protocol = NET_LINK_PROTOCOL;
    m.scripts = EngineNet_ScriptsSum();
    m.client = (uint8_t)g->player;
    (void)EngineNet_Send((int)(g - H->g), out, NetMsg_WriteWelcome(out, &m), 1);
    level_send(g);
    say(g->who.name, "joins the game");
}

/* He has the level: everything he cannot see from the states. */
static void ready(Guest *g)
{
    const EnginePdd *pdd = EnginePlayers_Pdd();
    SizeBuf          b;
    int              i;

    EnginePlayers_SetReady(g->player, 1);
    NetStateHost_Join(&H->state, (int)(g - H->g));
    g->ready = 1;
    g->input = 0u;
    g->heard = PAL_Time_Seconds();
    memset(&g->held, 0, sizeof g->held);
    g->taps = g->camera = 0u;
    g->impulses = g->aim = 0;
    g->turn = g->angle = 0.0f;
    g->whole = 1;
    g->alive = 0;
    g->youSize = 0;
    NetStat_Init(&g->stat);
    if (H->listSize > 0) {
        Msg_Init(&b, H->list, H->listSize); b.len = H->listSize;
        tell(g, 0, &b);
    }
    if (H->gameSize > 0) {
        Msg_Init(&b, H->game, H->gameSize); b.len = H->gameSize;
        tell(g, 0, &b);
    }
    b = event(NETEV_MUSIC);
    Msg_WriteShort(&b, EnginePlayers_Song());
    tell(g, 0, &b);
    for (i = 0; i < pdd->notes.count; i++) {
        b = event(NETEV_PAGE);
        Msg_WriteByte(&b, ENGINE_PDD_NOTES);
        Msg_WriteShort(&b, pdd->notes.page[i]);
        tell(g, 0, &b);
    }
    for (i = 0; i < LOOPS; i++)
        if (H->loop[i].sound != 0 && Entity_IsLive(Engine_EntityPool(), H->loop[i].slot)) {
            float at[3];

            Entity_GetOrigin(Entity_ConstAt(Engine_EntityPool(), H->loop[i].slot), at);
            b = event(NETEV_SOUND);
            sound_event(&b, H->loop[i].slot, H->loop[i].sound, PCODE_PRIM_SOUND_PLAY, at);
            tell(g, 1, &b);
        }
}

/* ---- what he does ------------------------------------------------------------------------------------ */

static void use(Guest *g, const NetCommand *c)
{
    const unsigned body = c->flags >> NETFLAG_BODY_SHIFT & 15u, aim = c->flags >> NETFLAG_AIM_SHIFT & 3u;

    if (g->unused)                      /* the one before was skipped: what was only tapped in it counts all the same */
        g->taps |= g->held.flags & TAPPED;
    g->taps |= c->flags & INPUT_CMD_ATTACKUP;
    g->unused = 1;
    g->held.forward = c->axis[NETCMD_FORWARD];
    g->held.side = c->axis[NETCMD_SIDEWAYS];
    g->held.vertical = c->axis[NETCMD_VERTICAL];
    g->held.flags = c->flags & (INPUT_CMD_RUN | INPUT_CMD_USE | INPUT_CMD_JUMP | INPUT_CMD_ATTACK);
    g->camera |= c->flags & CAMERA_BITS & ~INPUT_CAMERA_LOOK;
    g->held.camera = c->flags & INPUT_CAMERA_LOOK;
    if (body == ((unsigned)g->body & 15u) && !g->whole)
        g->angle = c->axis[NETCMD_PLAYER_ANGLE];
    if (g->angle == 0.0f)
        g->turn += c->axis[NETCMD_ANGLE_DELTA];
    if (aim != INPUT_AIM_NONE)
        g->aim = (int)aim;
    if (c->impulse != 0u && g->impulses < IMPULSES)
        g->impulse[g->impulses++] = c->impulse;
}

static void input(Guest *g, const uint8_t *data, int size)
{
    NetMsgInput m;
    int         i;

    if (!g->ready)
        return;
    if (!NetMsg_ReadInput(data, size, &m)) {
        NetG.all.lost++;
        return;
    }
    if (m.epoch != H->epoch)
        return;
    if (m.heard)
        NetStateHost_Confirm(&H->state, (int)(g - H->g), m.epoch, m.have, m.bits, H->ms);
    for (i = m.commands - 1; i >= 0; i--) {
        const uint32_t number = m.number - (uint32_t)i;

        if (number <= g->input)
            continue;
        if (g->input != 0u) {
            NetG.all.lost += number - g->input - 1u;
            NetG.second.lost += number - g->input - 1u;
        }
        g->input = number;
        g->heard = PAL_Time_Seconds();
        NetG.all.statesIn++;
        NetG.second.statesIn++;
        use(g, &m.command[i]);
    }
}

static void ask(Guest *g, const uint8_t *data, int size)
{
    NetMsgAsk m;
    int       slot;

    if (!g->ready || !NetMsg_ReadAsk(data, size, &m) || actor_of(g) == NULL)
        return;
    slot = EnginePlayers_Table()->p[g->player].entity;
    if (m.what == NETASK_ANSWER) {
        EngineLevel_Answer(g->player, m.value);
        return;
    }
    if (EngineLevel_IsFrozen() || Entity_Health(actor_of(g)) <= 0)
        return;
    if (m.what == NETASK_KEY) {
        if ((m.value >= INVENTORY_PREV_ITEM && m.value <= INVENTORY_USE_ITEM) ||
            (m.value >= INVENTORY_PREV_WEAPON && m.value <= INVENTORY_DROP_WEAPON))
            (void)Inventory_Key(Engine_World(), slot, (InventoryKey)m.value);
    } else if (m.value >= 0 && m.value < 32) {
        const int had = EnginePlayers_Choose(slot, m.what == NETASK_WEAPON, 1u << m.value);

        if (m.what == NETASK_USE && had == 1)
            (void)Inventory_Key(Engine_World(), slot, INVENTORY_USE_ITEM);
    }
}

/*
 * SV_HandleMsgs 0x47c510, MESSAGE and MESSAGETO: "name: text" for four seconds in the colour of his team, cut at a space so that
 * each piece has room in a line of the screen, and into the lines of the PDD's Talk page (channel 2). SayTeam 0x417a80 puts
 * "[TEAM] " in front and sends it to everybody with his team's number, himself among them.
 * PORT DECISIONS: a word that is longer than a line is cut; retail drops it and what comes after. Who says it is the host's
 * knowledge and not the message's, and he can say only so much. (The original believes any number of lines.) No command is ever
 * made of it: it is text from here to the screens. The log has who and how much, not what.
 */
#define PIECE HUD_CENTERPRINT_CAP
void NetHost_Say(int player, const NetMsgSay *m)
{
    const WorldPlayers *wp = EnginePlayers_Table();
    const int           team = wp->p[player].team, color = wp->teamplay && team >= 0 && team < WORLD_TEAMS_MAX ? wp->team[team].color & 0xff : 0xff;
    char                line[NETMSG_NAME + 16 + NETMSG_SAID], piece[PIECE + 1];
    const char         *at = line;
    int                 i, n, next;

    if (H == NULL || player < 0 || player >= ENGINE_PLAYERS_MAX || !wp->p[player].active ||
        !EngineNet_MaySay(&H->said[player], NETSAY_AT_ONCE + 2, PAL_Time_Seconds()))
        return;
    snprintf(line, sizeof line, "%.23s: %s%s", wp->p[player].name, m->team ? "[TEAM] " : "", m->text);
    while (*at != '\0') {
        n = next = (int)strlen(at);
        if (n > PIECE) {
            for (n = PIECE; n > 0 && at[n] != ' '; n--) ;
            next = n > 0 ? n + 1 : PIECE;
            n = n > 0 ? n : PIECE;
        }
        snprintf(piece, sizeof piece, "%.*s", n, at);
        at += next;
        if (!m->team)
            EnginePlayers_Tell(4.0f, color, NET_TEXT_CHANNEL_CENTER_ALT, piece);
        for (i = 0; m->team && i < ENGINE_PLAYERS_MAX; i++)
            if (wp->p[i].active && wp->p[i].team == team)
                EnginePlayers_TellOne(i, 4.0f, color, NET_TEXT_CHANNEL_CENTER_ALT, piece);
    }
    snprintf(line, sizeof line, "CHAT: player %d to %s, %d letters", player, m->team ? "his team" : "all", (int)strlen(m->text));
    PAL_Log(line);
}

void NetHost_Data(int peer, const uint8_t *data, int size)
{
    Guest *g = &H->g[peer];

    if (!g->there || size < 1)
        return;
    if (data[0] == NETMSG_INPUT) {
        input(g, data, size);
    } else if (data[0] == NETMSG_ASK) {
        ask(g, data, size);
    } else if (data[0] == NETMSG_SAY) {
        NetMsgSay m;

        if (g->ready && NetMsg_ReadSay(data, size, &m))
            NetHost_Say(g->player, &m);
    } else if (data[0] == NETMSG_HELLO && !g->hello) {
        if (!NetMsg_ReadHello(data, size, &g->who) || g->who.protocol != NET_LINK_PROTOCOL)
            throw_out(g, NETGONE_NONSENSE);
        else if (g->who.scripts != EngineNet_ScriptsSum())
            throw_out(g, NETGONE_SCRIPTS);
        else
            g->hello = 1;
    } else if (data[0] == NETMSG_READY && g->player >= 0 && !g->ready) {
        NetMsgReady m;

        if (!NetMsg_ReadReady(data, size, &m))
            throw_out(g, NETGONE_NONSENSE);
        else if (m.epoch == H->epoch && m.map != H->map)
            throw_out(g, NETGONE_MAP);
        else if (m.epoch == H->epoch)
            ready(g);
    }
}

/* Before the world runs: one command for each guest, whatever has come. */
void NetHost_Commands(double now)
{
    int i;

    for (i = 0; i < NET_LINK_PEERS; i++) {
        Guest        *g = &H->g[i];
        EngineCommand c;

        if (!g->there)
            continue;
        if (g->player < 0) {
            if (g->hello)
                let_in(g);
            else if (now > g->since + HELLO_MOST)
                throw_out(g, NETGONE_NONSENSE);
            continue;
        }
        if (!g->ready) {                /* he keeps a place from somebody else */
            if (now > g->named + (NetG.local ? READY_MOST / 3.0 : READY_MOST))
                throw_out(g, NETGONE_SLOW);
            continue;
        }
        if (now > g->heard + QUIET) {
            g->held.forward = g->held.side = g->held.vertical = 0.0f;
            g->held.flags = 0u;
        }
        c = g->held;
        c.flags |= g->taps;
        c.camera |= g->camera;
        c.angle = g->angle;
        c.turn = g->angle == 0.0f ? g->turn : 0.0f;
        c.aim = g->aim;
        c.impulse = g->impulses > 0 ? g->impulse[0] : 0;
        if (g->impulses > 0)
            memmove(g->impulse, g->impulse + 1, sizeof g->impulse - sizeof g->impulse[0]), g->impulses--;
        g->taps = g->camera = 0u;
        g->unused = 0;
        g->aim = INPUT_AIM_NONE;
        g->turn = 0.0f;
        if (!EngineLevel_IsFrozen())
            EnginePlayers_SetCommand(g->player, &c);
    }
    if (EngineLevel_State() == ENGINE_LEVEL_ENDED && EnginePlayers_Others() && Engine_TotalTime() > EngineLevel_EndedAt() + AGAIN) {
        const EngineNetRules again = *EngineLevel_NetRules();

        (void)EngineLevel_HostGame(Engine_LevelName(), &again);
    }
}

/* ---- what he is told in every frame --------------------------------------------------------------------- */

static float turned(float a)
{
    a = fmodf(a, TWO_PI);
    return a > 0.5f * TWO_PI ? a - TWO_PI : a < -0.5f * TWO_PI ? a + TWO_PI : a;
}

static void body(Guest *g, const Entity *e, int slot, double now)
{
    static const int soon[] = { 0x5c / 4, 0x60 / 4, ENTITY_O_HEIGHT / 4, ENTITY_O_FLAGS / 4, ENTITY_O_PCSAV_FLAG / 4 };
    const int        alive = Entity_Health(e) > 0;
    uint32_t         word[NETBODY_WORDS];
    SizeBuf          b;
    int              i, n = 0, urgent = 0;

    memcpy(word, e->bytes, sizeof word);
    /* Another actor, back from the dead, or turned by something else than his hand: he begins anew. */
    if (slot != g->bodySlot || (alive && !g->alive) ||
        (g->angle != 0.0f && alive && fabsf(turned(Entity_GetFloat(e, ENTITY_O_YAW / 4u) - g->angle)) > 0.35f))
        g->whole = 1;
    g->alive = alive;
    g->bodySlot = slot;
    if (g->whole) {
        g->whole = 0;
        g->body++;
        g->angle = 0.0f;
        memcpy(g->told, word, sizeof word);
        b = event(NETEV_BODY);
        Msg_WriteByte(&b, 0x80 | (g->body & 15));
        Msg_WriteByte(&b, NETBODY_WORDS);
        for (i = 0; i < NETBODY_WORDS; i++) Msg_WriteLong(&b, (int32_t)word[i]);
        tell(g, 0, &b);
        g->bodyAt = now;
        return;
    }
    for (i = 0; i < NETBODY_WORDS; i++)
        n += EngineNet_BodyWord(i) && ((word[i] ^ g->told[i]) & EngineNet_BodyMask(i)) != 0u;
    for (i = 0; i < (int)(sizeof soon / sizeof soon[0]); i++)
        urgent |= ((word[soon[i]] ^ g->told[soon[i]]) & EngineNet_BodyMask(soon[i])) != 0u;
    if (n == 0 || (!urgent && now < g->bodyAt + BODY_EVERY))
        return;
    g->bodyAt = now;
    b = event(NETEV_BODY);
    Msg_WriteByte(&b, g->body & 15);
    Msg_WriteByte(&b, n);
    for (i = 0; i < NETBODY_WORDS; i++)
        if (EngineNet_BodyWord(i) && ((word[i] ^ g->told[i]) & EngineNet_BodyMask(i)) != 0u) {
            Msg_WriteByte(&b, i);
            Msg_WriteLong(&b, (int32_t)word[i]);
            g->told[i] = word[i];
        }
    tell(g, 0, &b);
}

static void own(Guest *g, const Entity *e)
{
    NetMsgOwn m;
    uint8_t   out[NET_STATE_BYTES];

    m.epoch = H->epoch;
    m.time = H->ms;
    m.input = g->input;
    m.clock = World_Time(Engine_World());
    Entity_GetOrigin(e, m.at);
    Entity_GetVelocity(e, m.speed);
    m.yaw = Entity_GetFloat(e, ENTITY_O_YAW / 4u);
    (void)EngineNet_Send((int)(g - H->g), out, NetMsg_WriteOwn(out, &m), 0);
}

static void you(Guest *g)
{
    const WorldPlayer *p = &EnginePlayers_Table()->p[g->player];
    const int          camera = EngineCamera_SlotOf(g->player);
    const EntityPool  *pool = Engine_EntityPool();
    float              o[3], c[3];
    int                follows = 0, part[NETYOU_PARTS], n = 0, i;
    SizeBuf            b = event(NETEV_YOU);

    /* A camera that hangs over him goes with him at once; one that stands somewhere and looks does not. */
    if (camera >= 0 && actor_of(g) != NULL) {
        Entity_GetOrigin(actor_of(g), o);
        Entity_GetOrigin(Entity_ConstAt(Engine_EntityPool(), camera), c);
        follows = Entity_GetInt(Entity_ConstAt(Engine_EntityPool(), camera), 0x20u / 4u) == p->entity &&
                  fabsf(o[0] - c[0]) + fabsf(o[1] - c[1]) < 600.0f;
    }
    Msg_WriteShort(&b, p->entity);
    Msg_WriteShort(&b, camera);
    Msg_WriteByte(&b, follows);
    Msg_WriteLong(&b, (int32_t)p->powers);
    /* What is fixed to him goes with him, too: the first few. */
    for (i = 0; i < ENTITY_MAX_SLOTS && n < NETYOU_PARTS; i++) {
        const Entity *e = &pool->slots[i];

        if (Entity_HasFlag(e, WC_F_SUBACTOR) && Entity_IsPresent(e) && Entity_GetInt(e, ENTITY_O_SPAWNER / 4u) == p->entity)
            part[n++] = i;
    }
    Msg_WriteByte(&b, n);
    for (i = 0; i < n; i++) Msg_WriteShort(&b, part[i]);
    if (b.len == g->youSize && memcmp(b.base, g->you, (size_t)b.len) == 0)
        return;
    memcpy(g->you, b.base, (size_t)b.len);
    g->youSize = b.len;
    tell(g, 0, &b);
}

static void stat(Guest *g, int slot)
{
    uint8_t      s[400];
    SizeBuf      d, b = event(NETEV_STAT);
    NetStatState next = g->stat;

    Msg_Init(&d, s, (int)sizeof s);
    if (NetStat_WriteDelta(&d, &next, Engine_EntityPool(), slot) <= 1)
        return;
    g->stat = next;
    Msg_WriteShort(&b, d.len - 1);      /* without its type */
    Msg_WriteBuf(&b, s + 1, d.len - 1);
    tell(g, 0, &b);
}

/* Everybody's name, score and actor; and what the game is doing. To all when it changes. */
static void lists(void)
{
    const WorldPlayers *wp = EnginePlayers_Table();
    const EntityPool   *pool = Engine_EntityPool();
    const int          *levels = NULL;
    int                 i, n = 0, asked, count = 0;
    SizeBuf             b = event(NETEV_PLAYERS);

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        n += wp->p[i].active != 0;
    Msg_WriteByte(&b, n);
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++) {
        const WorldPlayer *p = &wp->p[i];
        const int          live = Entity_IsLive(pool, p->entity);

        if (!p->active)
            continue;
        Msg_WriteByte(&b, i);
        Msg_WriteByte(&b, p->team & 3);
        Msg_WriteByte(&b, live && Entity_Health(Entity_ConstAt(pool, p->entity)) > 0);
        Msg_WriteShort(&b, live ? p->entity : -1);
        Msg_WriteLong(&b, p->score);
        Msg_WriteString(&b, p->name);
    }
    if (!b.overflow && (b.len != H->listSize || memcmp(b.base, H->list, (size_t)b.len) != 0)) {
        memcpy(H->list, b.base, (size_t)b.len);
        H->listSize = b.len;
        tell_all(0, &b);
    }
    b = event(NETEV_GAME);
    asked = EngineLevel_Asked(&levels, &count);
    Msg_WriteByte(&b, EngineLevel_State() == ENGINE_LEVEL_GOTO ? ENGINE_LEVEL_RUNNING : (int)EngineLevel_State());
    Msg_WriteByte(&b, asked < 0 ? 255 : asked);
    Msg_WriteByte(&b, asked < 0 ? 0 : count);
    for (i = 0; asked >= 0 && i < count; i++) Msg_WriteByte(&b, levels[i]);
    if (b.len <= (int)sizeof H->game && (b.len != H->gameSize || memcmp(b.base, H->game, (size_t)b.len) != 0)) {
        memcpy(H->game, b.base, (size_t)b.len);
        H->gameSize = b.len;
        tell_all(0, &b);
    }
}

void NetHost_After(float dt)
{
    const double now = PAL_Time_Seconds();
    int          i, any = 0;

    if (H->serial != Engine_MapSerial())
        return;                         /* between two levels */
    for (i = 0; i < NET_LINK_PEERS; i++)
        any |= H->g[i].there;
    H->part += dt * 1000.0f;
    H->ms += (uint32_t)H->part;
    H->part -= floorf(H->part);
    if (!any)
        return;
    NetStateHost_Frame(&H->state, Engine_EntityPool(), H->ms);
    H->ms = H->state.time;              /* every frame has a time of its own */
    lists();
    for (i = 0; i < NET_LINK_PEERS; i++) {
        Guest        *g = &H->g[i];
        const Entity *e = g->ready ? actor_of(g) : NULL;
        uint8_t       out[NET_STATE_BYTES];
        float         near[3] = { 0.0f, 0.0f, 0.0f };
        int           n;

        if (!g->ready)
            continue;
        you(g);
        if (e != NULL) {
            const int slot = EnginePlayers_Table()->p[g->player].entity;

            stat(g, slot);
            body(g, e, slot, now);
            own(g, e);
            Entity_GetOrigin(e, near);
        }
        events_send(g, 0);
        events_send(g, 1);
        NetStateHost_Begin(&H->state, i, near, g->input);
        while ((n = NetStateHost_Write(&H->state, i, out)) > 0) {
            (void)EngineNet_Send(i, out, n, 0);
            NetG.all.statesOut++;
            NetG.second.statesOut++;
        }
    }
}

/* ---- the log --------------------------------------------------------------------------------------------- */

void NetHost_Line(char *out, int cap)
{
    int i, at;

    at = snprintf(out, (size_t)cap, "map=%s ms=%u players=", Engine_LevelName(), H != NULL ? (unsigned)H->ms : 0u);
    for (i = 0; i < ENGINE_PLAYERS_MAX && at < cap - 40; i++)
        if (EnginePlayers_Table()->p[i].active)
            at += snprintf(out + at, (size_t)(cap - at), "%d:%s:%d,", i, EnginePlayers_Table()->p[i].name, EnginePlayers_Table()->p[i].score);
    for (i = 0; H != NULL && i < NET_LINK_PEERS && at < cap - 40; i++)
        if (H->g[i].ready)
            at += snprintf(out + at, (size_t)(cap - at), " trip%d=%d behind%d=%d", i, NetLink_RoundTrip(&NetG.link, i), i,
                           NetStateHost_Behind(&H->state, i));
}

void NetHost_Trace(void)
{
    char line[120];
    int  i;

    if (H == NULL)
        return;
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++) {
        const WorldPlayer *p = &EnginePlayers_Table()->p[i];
        float              o[3], a[3];

        if (!p->active || !Entity_IsLive(Engine_EntityPool(), p->entity))
            continue;
        Entity_GetOrigin(Entity_ConstAt(Engine_EntityPool(), p->entity), o);
        Entity_GetAngles(Entity_ConstAt(Engine_EntityPool(), p->entity), a);
        snprintf(line, sizeof line, "NETAT e=%u ms=%u p=%d slot=%d %.1f %.1f %.1f yaw=%.2f", H->epoch, (unsigned)H->ms, i, p->entity,
                 (double)o[0], (double)o[1], (double)o[2], (double)a[0]);
        PAL_Log(line);
        if (EngineCamera_ViewOf(i, o, &a[0], &a[1], &a[2])) {
            snprintf(line, sizeof line, "NETCAM p=%d %.1f %.1f %.1f yaw=%.0f pitch=%.0f", i, (double)o[0], (double)o[1], (double)o[2], (double)a[0], (double)a[1]);
            PAL_Log(line);
        }
    }
}
