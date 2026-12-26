/*
 * engine_net.c — see engine_net.h: beginning and ending a network game, what goes over the link, the options and the log.
 *
 * Provenance: original.
 */
#include "engine_net_local.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "console/console.h"
#include "engine_bots.h"
#include "engine_chat.h"
#include "engine_frame.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "map/map.h"
#include "menu/menu.h"
#include "pal.h"
#include "pcode/object.h"
#include "save/save.h"

NetGame NetG;

/* ---- options, kept until the engine is up -------------------------------------------- */

static struct {
    char    host[16];
    int     join, type, players;
    int     port;                       /* --port; NetG.port is that of the game that is on */
    uint8_t ip[4];
    float   score, minutes;
    int     loss, delay, vary;          /* --net-bad */
} O;

static int address(const char *s, uint8_t ip[4])
{
    int i, k;

    for (i = 0; i < 4; i++) {
        int v = 0;

        for (k = 0; *s >= '0' && *s <= '9' && k < 3; k++)
            v = v * 10 + (*s++ - '0');
        if (k == 0 || v > 255 || *s != (i < 3 ? '.' : '\0'))
            return 0;
        s++;
        ip[i] = (uint8_t)v;
    }
    return 1;
}

static int whole(const char *s, int most)
{
    int v = 0;

    if (*s == '\0')
        return -1;
    for (; *s >= '0' && *s <= '9' && v <= most; s++)
        v = v * 10 + (*s - '0');
    return *s == '\0' && v <= most ? v : -1;
}

static void set_name(const char *name)
{
    ConsoleCvar *v = Console_FindVariable("name");
    char         plain[NETMSG_NAME];
    size_t       n = 0;

    for (; *name != '\0' && n + 1u < 16u; name++)       /* 15 letters fit beside a score */
        if (*name >= ' ' && *name <= '~' && *name != '"')
            plain[n++] = *name;
    plain[n] = '\0';
    if (v != NULL && n > 0u)
        (void)Console_SetString(v, plain);
}
static char g_name[24];                 /* --name comes before there is a console */

int EngineNet_Option(int argc, char **argv, int *i)
{
    static const struct { const char *flag; int values; } k[] = {
        { "--host", 1 }, { "--join", 1 }, { "--game", 1 }, { "--players", 1 }, { "--score", 1 }, { "--minutes", 1 },
        { "--name", 1 }, { "--port", 1 }, { "--local", 0 }, { "--bot", 0 }, { "--net-bad", 3 }, { "--net-trace", 0 }
    };
    const char *v;
    int         n, which, ok = 1;

    for (which = 0; which < (int)(sizeof k / sizeof k[0]) && strcmp(argv[*i], k[which].flag) != 0; which++) ;
    if (which == (int)(sizeof k / sizeof k[0]))
        return 0;
    if (*i + k[which].values >= argc)
        return -1;
    v = k[which].values > 0 ? argv[*i + 1] : "";
    n = whole(v, 65535);
    switch (which) {
    case 0: snprintf(O.host, sizeof O.host, "%s", v); break;
    case 1: ok = O.join = address(v, O.ip); break;
    case 2: ok = n >= 1 && n <= 6; O.type = n; break;
    case 3: ok = n >= 1 && n <= ENGINE_PLAYERS_MAX; O.players = n; break;
    case 4: ok = n >= 0 && n < 10000; O.score = (float)n; break;
    case 5: O.minutes = strtof(v, NULL); ok = O.minutes >= 0.0f && O.minutes < 10000.0f; break;
    case 6: snprintf(g_name, sizeof g_name, "%s", v); break;
    case 7: ok = n > 0; O.port = n; break;
    case 8: NetG.local = 1; break;
    case 9: NetG.bot = 1; break;
    case 10:
        O.loss = n; O.delay = whole(argv[*i + 2], 2000); O.vary = whole(argv[*i + 3], 2000);
        ok = O.loss >= 0 && O.loss <= 90 && O.delay >= 0 && O.vary >= 0;
        break;
    default: NetG.trace = 1; break;
    }
    *i += k[which].values;
    return ok ? 1 : -1;
}

int EngineNet_Begin(void)
{
    if (g_name[0] != '\0')
        set_name(g_name);
    if (O.join || O.host[0] != '\0' || NetG.local)
        Engine_SetFixedStep(0.0);       /* a --script plays in the time all machines have */
    if (O.join) {
        if (!EngineNet_Join(O.ip, O.port))
            Engine_RequestQuit();
        return 1;
    }
    if (O.host[0] != '\0') {
        EngineNetRules r;

        EngineLevel_NetDefaults(&r, O.type != 0 ? O.type : 1);
        if (O.players != 0)
            r.maxPlayers = O.players;
        r.scoreLimit = O.score;
        r.timeLimit = O.minutes;
        if (!EngineNet_Host(O.host, &r, O.port))
            Engine_RequestQuit();
        return 1;
    }
    return 0;
}

/* ---- small things both sides need ------------------------------------------------------ */

uint32_t EngineNet_Ms(void) { return (uint32_t)(int64_t)(PAL_Time_Seconds() * 1000.0) + 1000u; }

uint32_t EngineNet_ScriptsSum(void)
{
    static const PcodeObject *of;
    static uint32_t           sum;
    const PcodeObject        *o = Engine_Scripts();

    if (o != of) {                      /* it does not change while the program runs */
        of = o;
        sum = o != NULL ? Save_Crc32(0u, o->blob, o->blobSize) : 0u;
    }
    return sum;
}

/* What the movement and the actors depend on: the corners as loaded and what the map says about its actors. */
uint32_t EngineNet_MapSum(void)
{
    const Map *m = Engine_Map();
    uint32_t   sum;

    if (m == NULL)
        return 0u;
    sum = Save_Crc32(0u, &m->faceCount, sizeof m->faceCount);
    if (m->kvpairs != NULL)
        sum = Save_Crc32(sum, m->kvpairs, (size_t)m->kvCount * sizeof m->kvpairs[0]);
    return Save_Crc32(sum, m->vertices, (size_t)m->vertexCount * sizeof m->vertices[0]);
}

/* Members the movement writes in every frame, at either machine: a client has his own of them. By offset. */
int EngineNet_BodyWord(int word)
{
    static const uint16_t own[] = {
        ENTITY_O_ANIM_END, ENTITY_O_SPEED, 0x14, 0x18, ENTITY_O_NEXT_THINK, ENTITY_O_ORIGIN_X, ENTITY_O_ORIGIN_Y,
        ENTITY_O_ORIGIN_Z, ENTITY_O_VELOCITY_X, ENTITY_O_VELOCITY_Y, ENTITY_O_VELOCITY_Z, 0x80, 0x84, 0x88, 0x8c, 0x90, 0x94,
        ENTITY_O_YAW, 0xd8, 0x154, 0x158, 0x15c, ENTITY_O_GRID_PREV, ENTITY_O_GRID_NEXT, 0x1ac, ENTITY_O_PCSAV, ENTITY_O_1B4
    };
    size_t i;

    for (i = 0; i < sizeof own / sizeof own[0]; i++)
        if (own[i] == word * 4)
            return 0;
    return word >= 0 && word < NETBODY_WORDS;
}

uint32_t EngineNet_BodyMask(int word)
{
    return word * 4 == (int)ENTITY_O_FLAGS ? ~0x08004800u               /* jumped, in the grid, on the ground */
         : word * 4 == (int)ENTITY_O_PCSAV_FLAG ? ~0x230b0000u          /* what it stands on, and how */
         : 0xffffffffu;
}

const char *EngineNet_Reason(uint32_t reason)
{
    switch (reason) {
    case NET_LINK_LEFT:     return "The game is over";
    case NET_LINK_FULL:
    case NETGONE_FULL:      return "The game is full";
    case NET_LINK_VERSION:  return "Another version";
    case NET_LINK_SILENT:   return "Connection lost";
    case NETGONE_SCRIPTS:   return "Different TNP.VPK";
    case NETGONE_MAP:       return "Different MAPS.VPK";
    case NETGONE_ENDED:     return "The host has left";
    case NETGONE_OTHER:     return "The host plays alone now";
    case NETGONE_ACTORS:    return "No room in the level";
    case NETGONE_SLOW:      return "The level took too long to load";
    default:                return "Thrown out";
    }
}

/* ---- a bad line, for tests: what has arrived waits, or is forgotten ---------------------- */

#define LATE 512
typedef struct { uint32_t due, order; int peer, size; uint8_t *data; } Late;
static struct { Late m[LATE]; uint32_t order, last[NET_LINK_PEERS], random; } W;

static uint32_t chance(uint32_t n)
{
    W.random = W.random * 1664525u + 1013904223u;
    return n > 0u ? (W.random >> 8) % n : 0u;
}

static int bad(void) { return O.loss > 0 || O.delay > 0 || O.vary > 0; }

static void bad_clear(void)
{
    int i;

    for (i = 0; i < LATE; i++)
        PAL_Mem_Free(W.m[i].data);
    memset(&W, 0, sizeof W);
    W.random = 12345u;
}

static void deliver(int peer, const uint8_t *data, int size)
{
    if (NetG.role == NETROLE_HOST)
        NetHost_Data(peer, data, size);
    else if (NetG.role == NETROLE_CLIENT)
        NetClient_Data(data, size);
}

static void bad_take(int peer, const uint8_t *data, int size)
{
    const int quick = data[0] == NETMSG_STATE || data[0] == NETMSG_INPUT || data[0] == NETMSG_OWN;
    uint32_t  due = EngineNet_Ms() + (uint32_t)O.delay + chance((uint32_t)O.vary + 1u);
    int       i;

    if ((int)chance(100u) < O.loss) {
        if (quick)
            return;
        due += 100u + 2u * (uint32_t)O.delay;           /* the link sends it again */
    }
    if (!quick) {
        if ((int32_t)(due - W.last[peer]) < 0)
            due = W.last[peer];
        W.last[peer] = due;
    }
    for (i = 0; i < LATE && W.m[i].data != NULL; i++) ;
    if (i == LATE || (W.m[i].data = (uint8_t *)PAL_Mem_Alloc((size_t)size)) == NULL)
        return;
    memcpy(W.m[i].data, data, (size_t)size);
    W.m[i].size = size;
    W.m[i].peer = peer;
    W.m[i].due = due;
    W.m[i].order = ++W.order;
}

static void bad_deliver(void)
{
    const uint32_t now = EngineNet_Ms();

    for (;;) {
        Late m, *best = NULL;
        int  i;

        for (i = 0; i < LATE; i++)
            if (W.m[i].data != NULL && (int32_t)(now - W.m[i].due) >= 0 &&
                (best == NULL || (int32_t)(W.m[i].due - best->due) < 0 || (W.m[i].due == best->due && W.m[i].order < best->order)))
                best = &W.m[i];
        if (best == NULL)
            return;
        m = *best;
        best->data = NULL;
        deliver(m.peer, m.data, m.size);
        PAL_Mem_Free(m.data);
    }
}

/* ---- the link ------------------------------------------------------------------------------ */

int EngineNet_Send(int peer, const uint8_t *data, int size, int reliable)
{ return NetG.open && size > 0 && NetLink_Send(&NetG.link, peer, data, size, reliable); }

void EngineNet_Pump(void)
{
    NetLinkHappening h;
    int              peer, n;

    for (n = 0; NetG.open && n < 400 && (h = NetLink_Next(&NetG.link, &peer)) != NET_LINK_NOTHING; n++) {
        if (h == NET_LINK_DATA) {
            if (bad())
                bad_take(peer, NetG.link.data, NetG.link.size);
            else
                deliver(peer, NetG.link.data, NetG.link.size);
        } else if (NetG.role == NETROLE_HOST) {
            if (h == NET_LINK_MET)
                NetHost_Met(peer);
            else
                NetHost_Gone(peer, NetG.link.reason);
        } else if (h == NET_LINK_MET) {
            NetG.met = 1;
            NetClient_Met();
        } else if (!NetG.met && NetG.link.reason == NET_LINK_SILENT) {
            EngineNet_Over("Nobody answers there");
        } else {
            EngineNet_Over(EngineNet_Reason(NetG.link.reason));
        }
    }
    if (NetG.open && bad())
        bad_deliver();
}

static void counts_line(int last)
{
    char      line[480], more[200];
    uint32_t  t[4] = { 0u, 0u, 0u, 0u };
    NetCounts c = last ? NetG.all : NetG.second;

    if (NetG.open)
        (void)NetLink_Totals(&NetG.link, t);
    more[0] = '\0';
    if (NetG.role == NETROLE_HOST)
        NetHost_Line(more, (int)sizeof more);
    else if (NetG.role == NETROLE_CLIENT)
        NetClient_Line(more, (int)sizeof more);
    snprintf(line, sizeof line, "NET%s: role=%s t=%.1f frames=%u states_out=%u states_in=%u lost=%u bytes_out=%u bytes_in=%u "
             "corrections=%u snaps=%u off=%.2f/%.1f net_ms=%.2f/%.1f %s", last ? " END" : "",
             NetG.role == NETROLE_HOST ? "host" : "client", PAL_Time_Seconds() - NetG.begun, c.frames, c.statesOut, c.statesIn, c.lost,
             (unsigned)t[0], (unsigned)t[1], c.corrections, c.snaps, c.offs > 0u ? c.off / c.offs : 0.0, c.offMost,
             c.frames > 0u ? c.cost * 1000.0 / c.frames : 0.0, c.worst * 1000.0, more);
    PAL_Log(line);
    memset(&NetG.second, 0, sizeof NetG.second);
}

/* ---- beginning and ending ------------------------------------------------------------------- */

static int g_look = -1;                 /* the ear for other machines' games */
static int g_lookNet;                   /* it has the network started */
static int g_shout = -1;
static double g_shouted, g_lined;

static int begin(NetRole role)
{
    int up;

    EngineNet_Stop();
    up = PAL_NetStart();                /* before the ear is closed: starting it again takes a 3DS a moment */
    if (up)
        g_lookNet = 0;
    EngineNet_Look(0);
    if (!up) {
        PAL_Log("NET: there is no network");
        Menu_Tell("There is no network", 0, role == NETROLE_HOST);
        return 0;
    }
    NetG.met = 0;
    memset(&NetG.said, 0, sizeof NetG.said);
    bad_clear();
    memset(&NetG.all, 0, sizeof NetG.all);
    memset(&NetG.second, 0, sizeof NetG.second);
    NetG.role = role;
    NetG.open = 0;
    NetG.begun = g_lined = PAL_Time_Seconds();
    return 1;
}

int EngineNet_Host(const char *mapName, const EngineNetRules *r, int port)
{
    if (!begin(NETROLE_HOST))
        return 0;
    NetG.port = port;
    if (EngineLevel_HostGame(mapName, r))
        return 1;                       /* EngineNet_Before opens the link once it stands */
    PAL_Log("NET: not a map for this type of game");
    NetG.role = NETROLE_NONE;
    PAL_NetStop();
    return 0;
}

int EngineNet_Join(const uint8_t ip[4], int port)
{
    char line[64];

    if (!begin(NETROLE_CLIENT))
        return 0;
    NetG.port = port;
    if (!NetClient_Open() || !NetLink_Join(&NetG.link, ip, port, NetG.local)) {
        NetClient_Close();
        NetG.role = NETROLE_NONE;
        PAL_NetStop();
        PAL_Log("NET: cannot connect");
        Menu_Tell("Cannot connect", 0, 0);
        return 0;
    }
    if (NetG.local)
        NetG.link.silence = 5000;
    NetG.open = 1;
    memcpy(NetG.ip, ip, sizeof NetG.ip);
    EngineLevel_LeaveGame(0);           /* the menu, until the host's level is there */
    NetClient_Tell("Connecting to", NULL);
    snprintf(line, sizeof line, "NET: connecting to %d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    PAL_Log(line);
    return 1;
}

static uint32_t g_goodbye = NETGONE_ENDED;

void EngineNet_Stop(void)
{
    const NetRole role = NetG.role;

    if (role == NETROLE_NONE)
        return;
    counts_line(1);
    NetG.role = NETROLE_NONE;           /* nothing below comes back here */
    if (NetG.open)
        NetLink_Close(&NetG.link, role == NETROLE_HOST ? g_goodbye : NET_LINK_LEFT);
    NetG.open = 0;
    if (role == NETROLE_HOST)
        NetHost_Close();
    else
        NetClient_Close();
    if (g_shout >= 0)
        NetFind_Close(g_shout);
    g_shout = -1;
    bad_clear();
    PAL_NetStop();
    PAL_Log("NET: stopped");
}

void EngineNet_PlayAlone(void)
{
    if (NetG.role != NETROLE_HOST)
        return;
    g_goodbye = NETGONE_OTHER;
    EngineNet_Stop();
    g_goodbye = NETGONE_ENDED;
}

void EngineNet_Cancel(void)
{
    if (NetG.role == NETROLE_CLIENT && !NetClient_InLevel())
        EngineNet_Stop();
}

void EngineNet_Over(const char *why)
{
    char line[96];

    snprintf(line, sizeof line, "NET: over: %s", why);
    PAL_Log(line);
    EngineNet_Stop();
    EngineLevel_LeaveGame(0);
    Menu_Tell(why, 0, 0);
}

int EngineNet_Active(void) { return NetG.role != NETROLE_NONE; }
int EngineNet_RealTime(void) { return NetG.role != NETROLE_NONE || NetG.local; }
int EngineNet_Joined(void) { return NetG.role == NETROLE_CLIENT && NetClient_InLevel(); }

/* ---- finding games ----------------------------------------------------------------------------- */

static EngineNetGame g_games[ENGINE_NET_GAMES];
static const char    k_word[4] = { 'T', 'N', 'P', 'G' };

/* "TNPG", protocol, type, players, most, port, map, name: all of it plain letters or small numbers. */
static void shout(double now)
{
    uint8_t b[64];

    if (now < g_shouted + 1.0 && now >= g_shouted)
        return;
    if (NetHost_People() >= EngineLevel_NetRules()->maxPlayers)
        return;                         /* no room */
    g_shouted = now;
    if (g_shout < 0 && (g_shout = NetFind_Open(0, 0, NetG.local)) < 0)
        return;
    memset(b, 0, sizeof b);
    memcpy(b, k_word, 4);
    b[4] = NET_LINK_PROTOCOL;
    b[5] = (uint8_t)EngineLevel_NetGame();
    b[6] = (uint8_t)NetHost_People();
    b[7] = (uint8_t)EngineLevel_NetRules()->maxPlayers;
    b[8] = (uint8_t)((NetG.port != 0 ? NetG.port : NET_LINK_PORT) & 0xff);
    b[9] = (uint8_t)((NetG.port != 0 ? NetG.port : NET_LINK_PORT) >> 8);
    snprintf((char *)b + 10, sizeof g_games[0].map, "%.15s", Engine_LevelName());
    snprintf((char *)b + 26, sizeof g_games[0].name, "%.23s", Console_GetString("name", "Player"));
    NetFind_Announce(g_shout, 0, NetG.local, b, 50);
}

void EngineNet_Look(int on)
{
    if (on && g_look < 0 && NetG.role == NETROLE_NONE && PAL_NetStart()) {
        g_lookNet = 1;
        memset(g_games, 0, sizeof g_games);
        g_look = NetFind_Open(1, 0, NetG.local);
    }
    if (!on && g_look >= 0) {
        NetFind_Close(g_look);
        g_look = -1;
    }
    if (g_look < 0 && g_lookNet) {
        g_lookNet = 0;
        if (NetG.role == NETROLE_NONE)
            PAL_NetStop();
    }
}

static int plain(const uint8_t *s, int cap)
{
    int i;

    for (i = 0; i < cap && s[i] != 0u; i++)
        if (s[i] < ' ' || s[i] > '~')
            return 0;
    return i < cap;
}

static void listen_for(double now)
{
    uint8_t b[NET_FIND_MESSAGE], ip[4];
    int     n, i, at;

    while (g_look >= 0 && (n = NetFind_Next(g_look, b, (int)sizeof b, ip)) > 0) {
        const int port = n == 50 ? b[8] | b[9] << 8 : 0;

        if (n != 50 || memcmp(b, k_word, 4) != 0 || b[4] != NET_LINK_PROTOCOL || b[5] < 1 || b[5] > 6 || port == 0 ||
            !plain(b + 10, 16) || !plain(b + 26, 24))
            continue;
        for (at = -1, i = 0; i < ENGINE_NET_GAMES; i++)
            if (memcmp(g_games[i].ip, ip, 4) == 0 && g_games[i].port == port)
                at = i;
        for (i = 0; at < 0 && i < ENGINE_NET_GAMES; i++)
            if (g_games[i].port == 0 || now - g_games[i].heard > 5.0)
                at = i;
        if (at < 0)
            continue;
        memcpy(g_games[at].ip, ip, 4);
        g_games[at].port = port;
        g_games[at].type = b[5];
        g_games[at].players = b[6];
        g_games[at].most = b[7];
        memcpy(g_games[at].map, b + 10, 16);
        memcpy(g_games[at].name, b + 26, 24);
        g_games[at].heard = now;
    }
}

int EngineNet_Games(const EngineNetGame **list)
{
    const double now = PAL_Time_Seconds();
    int          i, n = 0;

    listen_for(now);
    for (i = 0; i < ENGINE_NET_GAMES; i++)
        if (g_games[i].port != 0 && now - g_games[i].heard <= 5.0)
            g_games[n++] = g_games[i];
    for (i = n; i < ENGINE_NET_GAMES; i++)
        g_games[i].port = 0;
    *list = g_games;
    return n;
}

int EngineNet_GameText(int i, char *line, size_t cap, char *more, size_t moreCap)
{
    static const char *const kind[] = { "", "Kill at will", "Strike Force", "Assassin", "Arsenal", "Capture Crystal", "Stockpile" };
    const EngineNetGame *g;
    int                  n;

    if (i < 0 || i >= EngineNet_Games(&g))
        return 0;
    g += i;
    n = World_LevelForName(g->map);
    snprintf(line, cap, "%.15s  %.15s  %d/%d", g->name, g->map, g->players, g->most);
    snprintf(more, moreCap, "%s: %.31s", kind[g->type], n > 0 ? World_LevelTitle(n) : g->map);
    return 1;
}

int EngineNet_GameWhere(int i, char *out, size_t cap)
{
    const EngineNetGame *g;

    if (i < 0 || i >= EngineNet_Games(&g))
        return 0;
    snprintf(out, cap, "%d.%d.%d.%d %d", g[i].ip[0], g[i].ip[1], g[i].ip[2], g[i].ip[3], g[i].port);
    return 1;
}

static int g_lookTried;

int EngineNet_LookWorks(void) { return g_look >= 0 || !g_lookTried; }

/* While Join Game is open it listens. Once for each time that is opened: without a network, trying takes a while. */
static void look_with_menu(void)
{
    const int wanted = Menu_Looking() && NetG.role == NETROLE_NONE;

    if (wanted && !g_lookTried)
        EngineNet_Look(1);
    else if (!wanted && g_lookTried)
        EngineNet_Look(0);
    g_lookTried = wanted;
}

/* ---- what the players say ------------------------------------------------------------------------ */

int EngineNet_MaySay(NetSaid *s, int atOnce, double now)
{
    const double gone = now > s->at ? (now - s->at) / NETSAY_EVERY : 0.0;

    s->at = now;
    s->lines = gone < (double)s->lines ? s->lines - (float)gone : 0.0f;
    if (s->lines > (float)atOnce - 1.0f)
        return 0;
    s->lines += 1.0f;
    return 1;
}

int EngineNet_CanSay(void) { return NetG.open && EngineLevel_InGame() && (NetG.role == NETROLE_HOST || EngineNet_Joined()); }

_Static_assert(ENGINE_NET_SAID == NETMSG_SAID - 1, "one length for a line");

int EngineNet_Say(const char *text, int team)
{
    NetMsgSay m;
    size_t    n = 0;

    memset(&m, 0, sizeof m);
    if (!EngineNet_CanSay())
        return 0;
    for (; *text == ' '; text++) ;
    for (; *text != '\0' && n + 1u < sizeof m.text; text++)
        if (*text >= ' ' && *text <= '~')
            m.text[n++] = *text;
    m.team = team != 0;
    if (n == 0u)
        return 0;
    if (!EngineNet_MaySay(&NetG.said, NETSAY_AT_ONCE, PAL_Time_Seconds())) {
        Hud_Effects_PushCenterprint("Not so fast", 2.0f, 0xff);
        return 0;
    }
    if (NetG.role == NETROLE_CLIENT)
        return NetClient_Say(&m);
    NetHost_Say(EnginePlayers_Local(), &m);
    return 1;
}

/* ---- the frame ------------------------------------------------------------------------------------ */

static double g_cost;

void EngineNet_Before(float dt)
{
    const double now = PAL_Time_Seconds();

    (void)dt;
    g_cost = 0.0;
    look_with_menu();
    if (NetG.role == NETROLE_NONE)
        return;
    if (NetG.role == NETROLE_HOST && !NetG.open) {
        if (EngineLevel_NetGame() == 0 || !EngineLevel_InGame() || Engine_FindPlayerSlot() < 0) {
            if (now > NetG.begun + 60.0)
                EngineNet_Stop();
            return;
        }
        if (!NetHost_Open() || !NetLink_Host(&NetG.link, NetG.port, NetG.local)) {
            PAL_Log("NET: the port is taken, or there is no network: nobody can join");
            Hud_Effects_PushCenterprint("Nobody can join", 4.0f, 0xff);
            EngineNet_Stop();
            return;
        }
        if (NetG.local)
            NetG.link.silence = 5000;   /* a test does not want to wait for 20 s */
        NetG.open = 1;
        PAL_Log("NET: the game is open to others");
    } else if (NetG.role == NETROLE_HOST && (EngineLevel_NetGame() == 0 || !EngineLevel_InGame())) {
        EngineNet_Stop();               /* `disconnect`, or a game for one */
        return;
    } else if (NetG.role == NETROLE_CLIENT && NetClient_InLevel() && !EngineLevel_InGame()) {
        EngineNet_Stop();
        return;
    }
    EngineNet_Pump();
    if (NetG.role == NETROLE_HOST) {
        NetHost_Commands(now);
        shout(now);
    } else if (NetG.role == NETROLE_CLIENT) {
        NetClient_Load();
    }
    if (NetG.open)
        NetLink_Flush(&NetG.link);
    g_cost += PAL_Time_Seconds() - now;
}

void EngineNet_NewLevel(void)
{
    if (NetG.role == NETROLE_HOST && NetG.open)
        NetHost_NewLevel();
}

void EngineNet_After(float dt)
{
    const double now = PAL_Time_Seconds();
    NetCounts   *c[2] = { &NetG.all, &NetG.second };
    int          i;

    if (NetG.role == NETROLE_NONE)
        return;
    if (NetG.role == NETROLE_HOST && NetG.open)
        NetHost_After(dt);
    if (NetG.open)
        NetLink_Flush(&NetG.link);
    g_cost += PAL_Time_Seconds() - now;
    for (i = 0; i < 2; i++) {
        c[i]->frames++;
        c[i]->cost += g_cost;
        if (g_cost > c[i]->worst)
            c[i]->worst = g_cost;
    }
    if (NetG.trace && NetG.role == NETROLE_HOST && NetG.open)
        NetHost_Trace();
    if (now >= g_lined + 1.0) {
        g_lined = now;
        counts_line(0);
    }
}

void EngineNet_Sound(int slot, int sound, int mode)
{
    if (NetG.role == NETROLE_HOST && NetG.open)
        NetHost_Sound(slot, sound, mode);
}

void EngineNet_Born(int slot)
{
    if (NetG.role == NETROLE_HOST && NetG.open)
        NetHost_Born(slot);
}

/* ---- console --------------------------------------------------------------------------------------- */

static void cmd_host(int argc, char **argv)
{
    EngineNetRules r;
    int            type = argc > 2 ? whole(argv[2], 6) : 1;

    if (argc < 2 || type < 1) {
        PAL_Log("usage:  HOST <mapname> [game 1..6] [score limit] [minutes] [computer players]");
        return;
    }
    EngineLevel_NetDefaults(&r, type);
    if (argc > 3) r.scoreLimit = strtof(argv[3], NULL);
    if (argc > 4) r.timeLimit = strtof(argv[4], NULL);
    if (argc > 5) EngineBots_Want(whole(argv[5], ENGINE_PLAYERS_MAX - 1) > 0 ? whole(argv[5], ENGINE_PLAYERS_MAX - 1) : 0);
    (void)EngineNet_Host(argv[1], &r, O.port);
}

static void cmd_connect(int argc, char **argv)
{
    ConsoleCvar *last = Console_FindVariable("net_address");
    uint8_t      ip[4];
    const int    port = argc > 2 ? whole(argv[2], 65535) : 0;

    if (argc < 2 || !address(argv[1], ip) || port < 0) {
        PAL_Log("usage:  CONNECT <a.b.c.d> [port]");
        Menu_Tell("That is no address", 0, 0);
        return;
    }
    if (last != NULL)
        (void)Console_SetString(last, argv[1]);
    (void)EngineNet_Join(ip, port > 0 ? port : O.port);
}

void EngineNet_Variables(void)
{
    static const struct { const char *name; float value, least, most; } number[] = {
        { "host_game", 1.0f, 1.0f, 6.0f }, { "host_score", 20.0f, 0.0f, 9999.0f }, { "host_minutes", 0.0f, 0.0f, 9999.0f },
        { "host_bots", 2.0f, 0.0f, (float)(ENGINE_PLAYERS_MAX - 1) }
    };
    static const char *const words[][2] = { { "name", "Player" }, { "net_address", "" }, { "host_map", "KAW3" } };
    size_t                   i;

    for (i = 0; i < sizeof words / sizeof words[0]; i++)
        if (Console_FindVariable(words[i][0]) == NULL)
            (void)Console_AddStringVariable(words[i][0], words[i][1], CON_FLAG_ARCHIVE, NULL, NULL);
    for (i = 0; i < sizeof number / sizeof number[0]; i++)
        if (Console_FindVariable(number[i].name) == NULL)
            (void)Console_AddVariable(number[i].name, number[i].value, number[i].least, number[i].most, CON_FLAG_CLAMP | CON_FLAG_ARCHIVE,
                                      NULL, NULL);
}

void EngineNet_Init(void)
{
    EngineNet_Variables();
    if (Console_FindCommand("host") < 0)
        (void)Console_AddCommand("host", cmd_host, 0);
    if (Console_FindCommand("connect") < 0)
        (void)Console_AddCommand("connect", cmd_connect, 0);
    EngineChat_Init();
}

void EngineNet_Shutdown(void)
{
    EngineNet_Stop();
    EngineNet_Look(0);
}
