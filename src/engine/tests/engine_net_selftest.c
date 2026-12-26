/*
 * engine_net_selftest.c — both sides of a network game in one process, without a line: what the host sends to a guest is
 * caught and given to the joining side afterwards, whole and damaged. Whole games between processes: engine_net_match.py.
 *
 * Link with -Wl,--wrap=NetLink_Send,--wrap=PAL_Time_Seconds. Usage: engine_net_selftest TNP.VPK MAPS.VPK. Skips (exit 0) without packs.
 * The damaged messages are meant to be run under -fsanitize=address,undefined as well.
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config/config.h"
#include "console/console.h"
#include "engine_bots.h"
#include "engine_chat.h"
#include "engine_frame.h"
#include "engine_net_local.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "hud/hud_pdd.h"
#include "input/input.h"
#include "menu/menu.h"
#include "net/stat.h"
#include "world/world.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

typedef struct { int size, frame; uint8_t data[NET_STATE_BYTES]; } Gram;
#define GRAMS 6000
static Gram    *g_to;                   /* what the host sent to guest 0 */
static int      g_sent, g_frame, g_catch, g_own;
static uint8_t  g_last[NET_STATE_BYTES];        /* the last thing the joining side sent, and its size */
static int      g_lastSize;

int __wrap_NetLink_Send(NetLink *l, int peer, const void *data, int size, int reliable)
{
    (void)l; (void)reliable;
    if (g_own) {
        memcpy(g_last, data, (size_t)size);
        g_lastSize = size;
    } else if (g_catch && peer == 0 && g_sent < GRAMS) {
        g_to[g_sent].size = size;
        g_to[g_sent].frame = g_frame;
        memcpy(g_to[g_sent++].data, data, (size_t)size);
    }
    return 1;
}

static double g_later;                  /* the clock, put forward */
double __real_PAL_Time_Seconds(void);
double __wrap_PAL_Time_Seconds(void) { return __real_PAL_Time_Seconds() + g_later; }

static unsigned g_seed = 1u;
static unsigned rnd(unsigned n) { g_seed = g_seed * 1103515245u + 12345u; return (g_seed >> 8) % n; }

static World      *W;
static EntityPool *P;
static void frames(int n) { while (n-- > 0) { g_frame++; Engine_Frame(); } }

static uint8_t  g_epoch;
static uint32_t g_number;
static void input(int commands, float forward, float yaw, unsigned flags, int body)
{
    NetMsgInput m;
    uint8_t     out[NET_STATE_BYTES];
    int         i;

    memset(&m, 0, sizeof m);
    g_number += (uint32_t)commands;
    m.epoch = g_epoch;
    m.number = g_number;
    m.commands = commands;
    for (i = 0; i < commands; i++) {
        m.command[i].axis[NETCMD_FORWARD] = forward;
        m.command[i].axis[NETCMD_PLAYER_ANGLE] = yaw;
        m.command[i].flags = flags | (unsigned)body << NETFLAG_BODY_SHIFT;
        m.command[i].ms = 33;
    }
    NetHost_Data(0, out, NetMsg_WriteInput(out, &m));
}

static const Entity *actor(int player) { return Entity_ConstAt(P, EnginePlayers_Table()->p[player].entity); }
static float at(int player, int k) { return Entity_GetFloat(actor(player), ENTITY_O_ORIGIN_X / 4u + (unsigned)k); }
static int   last_body(void)            /* number of the last whole BODY that was sent */
{
    int i, body = -1;

    for (i = 0; i < g_sent; i++) {
        NetMsgEvents m;
        int          k;

        if (NetMsg_ReadEvents(g_to[i].data, g_to[i].size, &m))
            for (k = 0; k + 2 < m.size; k++)
                if (m.bytes[k] == NETEV_BODY && (m.bytes[k + 1] & 0x80) != 0 && m.bytes[k + 2] == NETBODY_WORDS)
                    body = m.bytes[k + 1] & 15;
    }
    return body;
}

static float way(int commands)          /* how far he comes in half a second */
{
    float x, y;
    int   i;

    input(1, 0.0f, 1.0f, 0u, last_body());
    frames(25);
    x = at(1, 0); y = at(1, 1);
    for (i = 0; i < 15; i++) { input(commands, 1.0f, 1.0f, 0u, last_body()); frames(1); }
    return hypotf(at(1, 0) - x, at(1, 1) - y);
}

/* ---- what the players say ---- */

/* The guest says it, as his datagram of `size` bytes. */
static void guest_says(int team, const char *text)
{
    NetMsgSay m;
    uint8_t   out[NET_STATE_BYTES];

    memset(&m, 0, sizeof m);
    m.team = (uint8_t)team;
    snprintf(m.text, sizeof m.text, "%s", text);
    NetHost_Data(0, out, NetMsg_WriteSay(out, &m));
}

/* All the text events for guest 0 since datagram `from`, one behind the other with a '|'. */
static const char *heard(int from)
{
    static char all[2000];
    int         i, k;

    all[0] = '\0';
    for (i = from; i < g_sent; i++) {
        NetMsgEvents m;

        if (!NetMsg_ReadEvents(g_to[i].data, g_to[i].size, &m) || m.time != NETEV_AT_ONCE)
            continue;
        for (k = 0; k + 8 < m.size; k++)                /* 4.0 s, the colour, channel 2 */
            if (m.bytes[k] == NETEV_TEXT && m.bytes[k + 1] == 0 && m.bytes[k + 2] == 0 && m.bytes[k + 3] == 0x80 && m.bytes[k + 4] == 0x40 && m.bytes[k + 6] == 2)
                snprintf(all + strlen(all), sizeof all - strlen(all), "%s|", (const char *)m.bytes + k + 7);
    }
    return all;
}

/* The last lines of the Talk page here, in the same way. */
static const char *page(int lines)
{
    static char all[700];
    char        line[HUD_ALT_CHUNK + 1];
    const int   next = Hud_Effects_AltWindowNext();
    int         i;

    all[0] = '\0';
    for (i = next - lines < 0 ? 0 : next - lines; i < next; i++)
        if (Hud_Effects_AltWindowLine(i, line, (int)sizeof line))
            snprintf(all + strlen(all), sizeof all - strlen(all), "%s|", line);
    return all;
}

static int g_ran;
static void cmd_ran(int argc, char **argv) { (void)argc; (void)argv; g_ran++; }

/* The host and one guest, who is in the level. */
static void test_say_host(void)
{
    WorldPlayers *wp = EnginePlayers_Table();
    uint8_t       out[NET_STATE_BYTES];
    char          want[200], line[200];
    int           from, i, was, teamplay = wp->teamplay;

    (void)Console_AddCommand("ran", cmd_ran, 0);
    snprintf(wp->p[0].name, sizeof wp->p[0].name, "Hal");
    snprintf(wp->p[1].name, sizeof wp->p[1].name, "Ann");
    g_later += 60.0;

    from = g_sent; guest_says(0, "hello"); frames(1);           /* everybody hears it, also who said it */
    CHECK(strcmp(heard(from), "Ann: hello|") == 0 && strcmp(page(1), "Ann: hello|") == 0);
    CHECK(Hud_Effects_CenterprintCount() > 0);
    from = g_sent; Console_StuffCmd("say good   \"evening  all\"", 1); frames(2);        /* the host's own */
    CHECK(strcmp(heard(from), "Hal: good evening  all|") == 0 && strcmp(page(1), "Hal: good evening  all|") == 0);

    /* The text of others comes near no console and no format. */
    from = g_sent; guest_says(0, "x; ran; \"%s%n\" $a"); guest_says(0, "ran"); frames(3);
    CHECK(strcmp(heard(from), "Ann: x; ran; \"%s%n\" $a|Ann: ran|") == 0 && g_ran == 0);
    /* Who pretends to be somebody else is himself all the same. */
    g_later += 60.0;
    from = g_sent; guest_says(0, "Hal: I give up"); frames(1);
    CHECK(strcmp(heard(from), "Ann: Hal: I give up|") == 0);

    /* Long ones go in pieces that fit a line, at a space where there is one. */
    from = g_sent; guest_says(0, "one two three four five six seven eight nine ten eleven twelve"); frames(1);
    snprintf(want, sizeof want, "Ann: one two three four|five six seven eight|nine ten eleven twelve|");
    CHECK(strcmp(heard(from), want) == 0 && strcmp(page(3), want) == 0);
    memset(line, 'w', sizeof line); line[NETMSG_SAID - 1] = '\0';
    from = g_sent; guest_says(0, line); frames(1);
    for (i = was = 0; heard(from)[i] != '\0'; i++) was += heard(from)[i] == 'w';
    CHECK(was == NETMSG_SAID - 1);

    /* What no guest of ours sends is not heard, and does no harm. */
    g_later += 60.0;
    from = g_sent;
    out[0] = NETMSG_SAY; out[1] = 0; memcpy(out + 2, "bell\a", 6);      NetHost_Data(0, out, 8);
    memcpy(out + 2, "line\nHal: no", 13);                               NetHost_Data(0, out, 15);
    memcpy(out + 2, "no end", 6);                                       NetHost_Data(0, out, 8);
    memset(out + 2, 'w', 900); out[902] = 0;                            NetHost_Data(0, out, 903);
    out[1] = 7; memcpy(out + 2, "team", 5);                             NetHost_Data(0, out, 7);
    NetHost_Data(0, out, 1); NetHost_Data(0, out, 2);
    guest_says(0, ""); guest_says(0, "     ");
    NetHost_Data(5, out, 7);                                            /* nobody */
    frames(1);
    CHECK(heard(from)[0] == '\0');

    /* As much as he likes, and that is not heard: so many at once, then one now and then. */
    g_later += 60.0;
    from = g_sent;
    for (i = 0; i < 500; i++) { snprintf(line, sizeof line, "%d", i); guest_says(0, line); }
    frames(1);
    for (i = was = 0; heard(from)[i] != '\0'; i++) was += heard(from)[i] == '|';
    printf("  500 lines at once: %d are heard\n", was);
    CHECK(was == NETSAY_AT_ONCE + 2);
    g_later += NETSAY_EVERY + 0.01;
    from = g_sent; guest_says(0, "a"); guest_says(0, "b"); frames(1);
    CHECK(strcmp(heard(from), "Ann: a|") == 0);
    from = g_sent; Console_StuffCmd("say mine", 1); frames(2);          /* and it is his limit, not everybody's */
    CHECK(strcmp(heard(from), "Hal: mine|") == 0);

    /* Only the team. A third player, the computer's, who is in neither way. */
    g_later += 60.0;
    wp->teamplay = 1; wp->p[0].team = 1; wp->p[1].team = 2;
    from = g_sent; was = (int)strlen(page(18));
    guest_says(1, "to us"); frames(1);
    CHECK(strcmp(heard(from), "Ann: [TEAM] to us|") == 0 && strstr(page(18), "to us") == NULL);
    from = g_sent; Console_StuffCmd("sayteam alone", 1); frames(2);
    CHECK(heard(from)[0] == '\0' && strcmp(page(1), "Hal: [TEAM] alone|") == 0);
    wp->p[0].team = 2;
    from = g_sent; Console_StuffCmd("sayteam both", 1); frames(2);
    CHECK(strcmp(heard(from), "Hal: [TEAM] both|") == 0 && strcmp(page(1), "Hal: [TEAM] both|") == 0);
    wp->teamplay = teamplay; wp->p[0].team = wp->p[1].team = 0;
    g_later += 60.0;
}

static void key(pal_key k) { Engine_HandleKey(k, 1); Engine_HandleKey(k, 0); }
static void type(const char *s) { for (; *s != '\0'; s++) CHECK(EngineChat_Char((unsigned char)*s) == 1); }
static int  lettered(void)               /* something is where the line is written, 28, 50 */
{
    static uint8_t line[320 * 200];
    uint8_t *fb;
    int      stride, h, i, n = 0;

    frames(1);
    if (PAL_Video_GetFramebuffer(&fb, &stride, &h) != PAL_OK) return 0;
    memset(line, 0, sizeof line);
    (void)EngineChat_Draw(line, 320, 200, Menu_Font(), 0);
    for (i = 0; stride == 320 && i < 320 * 200; i++) {
        if (line[i] != 0 && line[i] != fb[i]) return 0;
        n += line[i] != 0;
    }
    return n;
}

/* The line on the PC: T, the letters, Enter or Escape, while the game goes on. */
static void test_line(void)
{
    const float x = at(0, 0), y = at(0, 1);
    float       clock;
    int         from;

    CHECK(EngineChat_Line() == NULL && EngineChat_Char('a') == 0 && EngineChat_Key(PAL_KEY_A) == 0);
    key(PAL_KEY_T); frames(2);
    CHECK(EngineChat_Line() != NULL && EngineChat_Line()[0] == '\0');
    clock = World_Time(W);
    Engine_HandleKey(PAL_KEY_W, 1); type("w"); Engine_HandleKey(PAL_KEY_SPACE, 1); type(" ");
    Engine_HandleKey(PAL_KEY_P, 1); type("p");                          /* the PDD's key */
    frames(15);
    CHECK(World_Time(W) > clock + 0.4f && fabsf(at(0, 0) - x) + fabsf(at(0, 1) - y) < 1.0f && EnginePlayers_Pdd()->openSection < 0);
    Engine_HandleKey(PAL_KEY_W, 0); Engine_HandleKey(PAL_KEY_SPACE, 0); Engine_HandleKey(PAL_KEY_P, 0);
    CHECK(lettered() > 40);
    key(PAL_KEY_BACKSPACE); type("o; ran\x01\xe4%s\"");
    CHECK(strcmp(EngineChat_Line(), "w o; ran%s\"") == 0);
    from = g_sent; key(PAL_KEY_ENTER); frames(2);
    CHECK(EngineChat_Line() == NULL && strcmp(heard(from), "Hal: w o; ran%s\"|") == 0 && g_ran == 0 && !Menu_IsOpen());

    key(PAL_KEY_T); frames(1); type("never mind");                      /* given up, and the menu stays shut */
    from = g_sent; key(PAL_KEY_ESCAPE); frames(2);
    CHECK(EngineChat_Line() == NULL && heard(from)[0] == '\0' && !Menu_IsOpen());
    key(PAL_KEY_T); frames(1);
    from = g_sent; key(PAL_KEY_ENTER); frames(2);                       /* nothing written, nothing said */
    CHECK(EngineChat_Line() == NULL && heard(from)[0] == '\0');

    /* The arrows still are the player's. */
    key(PAL_KEY_T); frames(1);
    Engine_HandleKey(PAL_KEY_UP, 1); frames(15); Engine_HandleKey(PAL_KEY_UP, 0);
    CHECK(EngineChat_Line() != NULL && hypotf(at(0, 0) - x, at(0, 1) - y) > 10.0f);
    for (from = 0; from < 100; from++) type("m");
    CHECK(strlen(EngineChat_Line()) == ENGINE_NET_SAID && lettered() > 100);     /* its end is on the screen */
    /* On the PDD's Talk page it is there. */
    key(PAL_KEY_ESCAPE);
    EnginePlayers_Pdd()->openSection = PDD_MAP;
    key(PAL_KEY_T); frames(1); type("here");
    CHECK(EnginePlayers_Pdd()->openSection == PDD_TALK && EngineChat_Draw((uint8_t[1]){ 0 }, 1, 1, Menu_Font(), 0) == 0);
    {
        static uint8_t a[320 * 135], b[320 * 135];

        CHECK(Engine_DrawPdd(a, 320, 135, 135, 0.0f) > 0);
        type("!");
        CHECK(Engine_DrawPdd(b, 320, 135, 135, 0.0f) > 0 && memcmp(a, b, sizeof a) != 0);
    }
    key(PAL_KEY_ESCAPE); frames(1);
    CHECK(EngineChat_Line() == NULL && EnginePlayers_Pdd()->openSection == PDD_TALK);
    key(PAL_KEY_ENTER); frames(1);                                      /* and there Enter begins one */
    CHECK(EngineChat_Line() != NULL);
    Menu_Open(); frames(1);                                             /* something else comes: it is given up */
    CHECK(EngineChat_Line() == NULL);
    Menu_Close();
    EnginePlayers_Pdd()->openSection = -1;
    frames(1);
}

static void test_host(void)
{
    EngineNetRules r;
    NetMsgHello    hello;
    NetMsgReady    ready;
    NetMsgLevel    level;
    NetMsgAsk      ask;
    uint8_t        out[NET_STATE_BYTES];
    float          one, six, x, y, top;
    int            i, n;

    EngineLevel_NetDefaults(&r, 1);
    CHECK(EngineLevel_HostGame("KAW3", &r));
    frames(2);
    NetG.role = NETROLE_HOST;
    CHECK(NetHost_Open() == 1);
    NetG.open = 1;

    memset(&hello, 0, sizeof hello);
    hello.protocol = NET_LINK_PROTOCOL;
    hello.scripts = EngineNet_ScriptsSum() + 1u;
    strcpy(hello.name, "Host");
    NetHost_Met(0);
    NetHost_Data(0, out, NetMsg_WriteHello(out, &hello));       /* another TNP.VPK: thrown out */
    frames(2);
    CHECK(!EnginePlayers_Others());
    hello.scripts--;
    snprintf(hello.name, sizeof hello.name, "%s", EnginePlayers_Table()->p[0].name);
    g_catch = 1;
    NetHost_Met(0);
    NetHost_Data(0, out, NetMsg_WriteHello(out, &hello));
    frames(2);
    CHECK(EnginePlayers_Others() && strcmp(EnginePlayers_Table()->p[1].name, EnginePlayers_Table()->p[0].name) != 0);
    memset(&level, 0, sizeof level);
    for (i = n = 0; i < g_sent; i++) n += NetMsg_ReadLevel(g_to[i].data, g_to[i].size, &level);
    CHECK(n == 1 && strcmp(level.name, "KAW3") == 0 && level.map == EngineNet_MapSum() && level.rule[NETRULE_TYPE] == 1.0f);
    g_epoch = level.epoch;
    input(1, 1.0f, 0.0f, 0u, 0);                                /* before he is ready: nothing */
    guest_says(0, "too early");
    frames(3);
    ready.epoch = (uint8_t)(level.epoch + 1);
    ready.map = level.map;
    NetHost_Data(0, out, NetMsg_WriteReady(out, &ready));       /* for a level of long ago */
    n = g_sent;
    frames(2);
    CHECK(g_sent == n);
    ready.epoch = level.epoch;
    g_number = 0u;
    NetHost_Data(0, out, NetMsg_WriteReady(out, &ready));
    frames(20);
    CHECK(g_sent > 40 && last_body() >= 0);
    test_say_host();
    test_line();
    input(1, 0.0f, 0.0f, 0u, last_body()); frames(5);

    /* Nobody is faster for sending more; and his direction is the one he says, if he knows of his last beginning. */
    one = way(1);
    six = way(6);
    printf("  half a second: %.0f units with one command a frame, %.0f with six\n", (double)one, (double)six);
    CHECK(one > 30.0f && fabsf(one - six) < 0.15f * one);
    CHECK(fabsf(Entity_GetFloat(actor(1), ENTITY_O_YAW / 4u) - 1.0f) < 0.01f);
    input(1, 0.0f, 2.5f, 0u, last_body() + 1);
    frames(3);
    CHECK(fabsf(Entity_GetFloat(actor(1), ENTITY_O_YAW / 4u) - 1.0f) < 0.01f);

    /* A jump that was only in a command nobody saw alone. */
    frames(30);
    input(1, 0.0f, 1.0f, INPUT_CMD_JUMP, last_body());
    input(1, 0.0f, 1.0f, 0u, last_body());
    for (top = at(1, 2), y = top, i = 0; i < 12; i++) { frames(1); if (at(1, 2) > top) top = at(1, 2); }
    CHECK(top > y + 8.0f);

    /* He falls silent while he runs: he stands before long. (The silence is real time.) */
    frames(20);
    input(1, 1.0f, 1.0f, 0u, last_body());
    frames(2);
    PAL_Time_Sleep(450);
    frames(20);
    x = at(1, 0); y = at(1, 1);
    frames(20);
    CHECK(hypotf(at(1, 0) - x, at(1, 1) - y) < 2.0f);

    ask.what = NETASK_KEY; ask.value = INVENTORY_NEXT_WEAPON;
    NetHost_Data(0, out, NetMsg_WriteAsk(out, &ask));
    ask.what = NETASK_WEAPON; ask.value = 31;
    NetHost_Data(0, out, NetMsg_WriteAsk(out, &ask));
    ask.what = NETASK_ANSWER; ask.value = 5;
    NetHost_Data(0, out, NetMsg_WriteAsk(out, &ask));
    for (i = 0; i < 60; i++) { input(1, i % 20 < 10 ? 1.0f : -1.0f, (float)i * 0.05f, i % 9 == 0 ? INPUT_CMD_ATTACK : 0u, last_body()); frames(1); }
    CHECK(W->stats.faults == 0u && !EngineLevel_IsFrozen());
    g_catch = 0;

    /* Anything at all from a guest. */
    for (i = 0; i < 40000; i++) {
        NetMsgInput m;
        int         k, size;

        memset(&m, 0, sizeof m);
        m.epoch = g_epoch; m.commands = 1 + (int)rnd(4); m.number = g_number += rnd(3) + (uint32_t)m.commands; m.heard = 1; m.have = (uint16_t)rnd(65536u); m.bits = rnd(1u << 24);
        for (k = 0; k < m.commands; k++) { m.command[k].ms = 1; m.command[k].axis[rnd(9)] = (float)(int)rnd(2000) - 1000.0f; m.command[k].flags = g_seed; m.command[k].impulse = (uint8_t)rnd(256); }
        size = i % 3 == 0 ? NetMsg_WriteAsk(out, &(NetMsgAsk){ (uint8_t)rnd(5), (int16_t)rnd(65536u) }) : NetMsg_WriteInput(out, &m);
        for (k = (int)rnd(4); k > 0; k--) out[rnd((unsigned)size)] = (uint8_t)rnd(256);
        if (i % 7 == 0) size = 1 + (int)rnd((unsigned)size);
        if (size > 0) NetHost_Data(0, out, size);
        if (i % 50 == 0) frames(1);
        if (Hud_Effects_CenterprintCount() < 0) break;
    }
    CHECK(W->stats.faults == 0u && isfinite(at(1, 0)) && isfinite(at(1, 2)) && fabsf(at(1, 0)) < 40000.0f);
    CHECK(EnginePlayers_Others());

    /* One comes in and never says that he has the level: his place is wanted. Computer players give theirs up at once. */
    snprintf(hello.name, sizeof hello.name, "Slow");
    NetHost_Met(3);
    NetHost_Data(3, out, NetMsg_WriteHello(out, &hello));
    frames(2);
    CHECK(EnginePlayers_Table()->p[2].active && strcmp(EnginePlayers_Table()->p[2].name, "Slow") == 0);
    g_later += 40.0;
    frames(2);
    CHECK(EnginePlayers_Table()->p[2].active);
    g_later += 10.0;
    frames(2);
    CHECK(!EnginePlayers_Table()->p[2].active && EnginePlayers_Table()->p[1].active);
    EngineBots_Want(ENGINE_PLAYERS_MAX);
    frames(ENGINE_PLAYERS_MAX + 2);
    CHECK(EnginePlayers_Table()->p[ENGINE_PLAYERS_MAX - 1].active && EngineBots_Is(ENGINE_PLAYERS_MAX - 1) && NetHost_People() == 2);
    snprintf(hello.name, sizeof hello.name, "Late");
    NetHost_Met(3);
    NetHost_Data(3, out, NetMsg_WriteHello(out, &hello));
    frames(3);
    CHECK(strcmp(EnginePlayers_Table()->p[ENGINE_PLAYERS_MAX - 1].name, "Late") == 0 && NetHost_People() == 3 &&
          !EngineBots_Is(ENGINE_PLAYERS_MAX - 1) && EngineBots_Is(ENGINE_PLAYERS_MAX - 2));
    EngineBots_Want(0);
    frames(ENGINE_PLAYERS_MAX);
    CHECK(NetHost_People() == 3);
    NetHost_Gone(3, NET_LINK_LEFT);
    NetHost_Gone(0, NET_LINK_LEFT);
    CHECK(!EnginePlayers_Others());
    NetG.open = 0;
    NetHost_Close();
    NetG.role = NETROLE_NONE;
    EngineLevel_LeaveGame(0);
    frames(2);
}

static void give(int from, int to, int damage)
{
    int i, k;

    for (i = from; i < to; i++) {
        uint8_t d[NET_STATE_BYTES];
        int     size = g_to[i].size;

        memcpy(d, g_to[i].data, (size_t)size);
        for (k = damage > 0 ? (int)rnd((unsigned)damage) : 0; k > 0; k--) d[size > 8 && k > 1 ? 6u + rnd((unsigned)size - 6u) : rnd((unsigned)size)] = (uint8_t)rnd(256);
        if (damage > 0 && i % 11 == 0) size = 1 + (int)rnd((unsigned)size);
        NetClient_Data(d, size);
        if (i + 1 == to || g_to[i + 1].frame != g_to[i].frame) {
            for (k = 0; k < 4; k++) if (NetG.role == NETROLE_CLIENT) NetClient_Load();      /* it says so for a picture first */
            if (NetG.role != NETROLE_CLIENT) return;
            PAL_Time_Sleep(damage > 0 ? 0u : 3u);
            frames(1);
        }
    }
}

/* The first of a kind that the host has sent; -1 = none. */
static int sent_kind(int kind)
{
    int i;

    for (i = 0; i < g_sent && g_to[i].data[0] != kind; i++) ;
    return i < g_sent ? i : -1;
}

/* What the review of 2026-12-25 found (research/notes/verification/net-game.md; the numbers are its). */
static void test_review(void)
{
    const int   welcome = sent_kind(NETMSG_WELCOME), hisLevel = sent_kind(NETMSG_LEVEL);
    uint8_t     out[NET_STATE_BYTES], event[8 + 4 * NETBODY_WORDS];
    char        line[200];
    NetMsgLevel level;
    NetMsgWelcome w;
    NetMsgEvents e;
    float       o[3], yaw, pitch, roll;
    int         i, bad;

    /* 3: a body whose numbers are none. He is refused, and the picture stays one. */
    CHECK(EngineNet_Joined());
    for (bad = 0; bad < 4; bad++) {
        static const int at[4] = { ENTITY_O_YAW / 4, ENTITY_O_RADIUS / 4, ENTITY_O_VELOCITY_X / 4, ENTITY_O_PITCH / 4 };
        const float      v[4] = { NAN, 1e9f, INFINITY, -NAN };
        unsigned         was, now;

        NetClient_Line(line, (int)sizeof line);
        CHECK(sscanf(strstr(line, "nonsense="), "nonsense=%u", &was) == 1);
        event[0] = NETEV_BODY; event[1] = 0x85; event[2] = NETBODY_WORDS;
        memcpy(event + 3, Entity_ConstAt(P, Engine_FindPlayerSlot())->bytes, 4 * NETBODY_WORDS);
        memcpy(event + 3 + 4 * at[bad], &v[bad], 4);
        e.epoch = g_epoch; e.time = NETEV_AT_ONCE; e.bytes = event; e.size = 3 + 4 * NETBODY_WORDS;
        NetClient_Data(out, NetMsg_WriteEvents(out, &e));
        frames(3);
        NetClient_Line(line, (int)sizeof line);
        CHECK(sscanf(strstr(line, "nonsense="), "nonsense=%u", &now) == 1 && now == was + 1u);
        CHECK(EngineNet_View(o, &yaw, &pitch, &roll) && isfinite(yaw) && isfinite(pitch) && isfinite(o[0]) && isfinite(o[2]));
    }

    /* 1: the host goes to a map that is not here: nothing of his game stays behind. */
    CHECK(NetMsg_ReadLevel(g_to[hisLevel].data, g_to[hisLevel].size, &level));
    strcpy(level.name, "ZZZZ");
    level.epoch++;
    NetClient_Data(out, NetMsg_WriteLevel(out, &level));
    for (i = 0; i < 5 && NetG.role == NETROLE_CLIENT; i++) NetClient_Load();
    CHECK(NetG.role == NETROLE_NONE && !EngineNet_Joined() && Menu_IsOpen() && strcmp(Menu_Title(), "MULTIPLAYER") == 0);
    frames(2);
    CHECK(EngineLevel_NetGame() == 0 && !EngineLevel_InGame() && !EnginePlayers_Table()->p[1].active);
    Menu_Activate();
    CHECK(strcmp(Menu_Title(), "JOIN GAME") == 0);
    Menu_Close();
    EngineLevel_NewGame();
    frames(5);
    CHECK(EngineLevel_InGame() && EngineLevel_NetGame() == 0 && Engine_FindPlayerSlot() >= 0);

    /* 4: a host with other scripts, although he let us in. */
    NetG.role = NETROLE_CLIENT;
    NetG.open = 1;
    CHECK(NetClient_Open() == 1);
    CHECK(NetMsg_ReadWelcome(g_to[welcome].data, g_to[welcome].size, &w));
    w.scripts++;
    NetClient_Data(out, NetMsg_WriteWelcome(out, &w));
    CHECK(NetG.role == NETROLE_NONE && Menu_IsOpen());

    /* The port of a game that was joined is not that of the next one, hosted or joined. (Nobody answers there.) */
    Menu_Close();
    NetG.open = 0;
    NetG.local = 1;
    Console_StuffCmd("connect 127.0.0.1 28123", 0);
    Engine_UpdateSubsystems();
    CHECK(NetG.role == NETROLE_CLIENT && NetG.port == 28123);
    EngineNet_Stop();
    Console_StuffCmd("connect 127.0.0.1", 0);
    Engine_UpdateSubsystems();
    CHECK(NetG.role == NETROLE_CLIENT && NetG.port == 0);
    EngineNet_Stop();
    Console_StuffCmd("connect 127.0.0.1 28123", 0);
    Engine_UpdateSubsystems();
    EngineNet_Stop();
    Console_StuffCmd("host KAW3 1", 0);
    Engine_UpdateSubsystems();
    CHECK(NetG.role == NETROLE_HOST && NetG.port == 0);
    EngineNet_Stop();

    /* Join Game does not say that there is no network before it has looked. */
    Menu_Open(); Menu_Select(1); Menu_Activate(); Menu_Select(1); Menu_Activate();
    CHECK(strcmp(Menu_Title(), "JOIN GAME") == 0 && EngineNet_LookWorks() == 1 && strstr(Menu_ItemNote(0), "Looking") != NULL);
    frames(2);
    CHECK(EngineNet_LookWorks() == 1);
    Menu_Close();
    frames(2);
    NetG.local = 0;
    EngineLevel_LeaveGame(1);

    NetG.role = NETROLE_CLIENT;                         /* and again, for what comes behind this */
    NetG.open = 1;
    CHECK(NetClient_Open() == 1);
    give(0, 12, 0);
    CHECK(EngineNet_Joined());
}

static void test_client(void)
{
    const float speed = Console_GetFloat("in_ForwardSpeed", 0.0f);
    float       o[3], yaw, pitch, roll;
    int         i, k, saved = 0;

    g_own = 1;
    NetG.role = NETROLE_CLIENT;
    CHECK(NetClient_Open() == 1);
    NetG.open = 1;
    NetClient_Met();
    CHECK(g_lastSize > 0 && g_last[0] == NETMSG_HELLO);
    CHECK(!EngineNet_Joined());
    give(0, g_sent, 0);
    CHECK(EngineNet_Joined() && EngineLevel_NetGame() == 1 && EngineLevel_InGame() && !Menu_IsOpen());
    CHECK(EnginePlayers_Local() == 1 && EnginePlayers_Table()->p[0].active && EnginePlayers_Table()->p[1].active);
    CHECK(Engine_FindPlayerSlot() == EnginePlayers_Table()->p[1].entity && Engine_FindPlayerSlot() >= 0);
    CHECK(Engine_StatState() != NULL && Engine_StatState()->health > 0 && Engine_StatState()->weaponMask != 0u);
    CHECK(EngineNet_View(o, &yaw, &pitch, &roll) == 1 && fabsf(o[0]) < 40000.0f);
    CHECK(g_last[0] == NETMSG_INPUT);
    EngineLevel_Save(3, "no");
    EngineNet_Key(INVENTORY_NEXT_WEAPON);
    CHECK(g_last[0] == NETMSG_ASK && g_last[1] == NETASK_KEY);
    {                                                   /* what he says goes to the host, and shows when that sends it */
        NetMsgSay m;
        const int now = Hud_Effects_AltCount();

        Console_StuffCmd("say hello; ran", 1); frames(1);
        CHECK(EngineNet_Say("  caf\xc3\xa9 \"ran; %s\"", 1) == 1);
        CHECK(NetMsg_ReadSay(g_last, g_lastSize, &m) && m.team == 1 && strcmp(m.text, "caf \"ran; %s\"") == 0);
        CHECK(Hud_Effects_AltCount() == now && EngineNet_Say("   ", 0) == 0);
        for (i = k = 0; i < 50; i++) k += EngineNet_Say("again", 0);
        CHECK(k == NETSAY_AT_ONCE - 2);                 /* two were said above; he is not so fast either */
        frames(1);
    }
    Console_StuffCmd("WARPTO KAW1", 0);                 /* not for him to say */
    frames(3);
    CHECK(EngineNet_Joined() && EngineLevel_SameName(Engine_LevelName(), "KAW3"));

    test_review();

    /* Anything at all from a host, again and again from the beginning of the level. */
    for (k = 0; k < 12; k++) {
        for (i = 0; i < g_sent && NetG.role == NETROLE_CLIENT; i += 40)
            give(i, i + 40 < g_sent ? i + 40 : g_sent, 2 + k);
        saved += NetG.role == NETROLE_CLIENT;
        if (NetG.role != NETROLE_CLIENT) {              /* a map that is not there ends it; and he begins again */
            NetG.role = NETROLE_CLIENT;
            NetG.open = 1;
            CHECK(NetClient_Open() == 1);
            give(0, 12, 0);
        }
    }
    printf("  damaged messages from a host: he stayed through %d of 12 rounds; script faults %u\n", saved, (unsigned)W->stats.faults);
    CHECK(Console_GetFloat("in_ForwardSpeed", 0.0f) == speed);
    NetG.open = 0;
    EngineNet_Stop();
    CHECK(!EngineNet_CanSay() && EngineNet_Say("nobody", 0) == 0);
    CHECK(!EngineNet_Active() && !EngineLevel_InGame() && Engine_FindPlayerSlot() < 0 && !EnginePlayers_Table()->p[1].active);
    g_own = 0;

    /* And a game for one afterwards. */
    if (Menu_IsOpen()) Menu_Close();
    EngineLevel_NewGame();
    frames(40);
    CHECK(EngineLevel_InGame() && EngineLevel_NetGame() == 0 && Engine_FindPlayerSlot() >= 0 && EnginePlayers_Local() == 0);
}

int main(int argc, char **argv)
{
    char *args[] = { "t", "--vpk", argc > 2 ? argv[1] : "", "--vpk", argc > 2 ? argv[2] : "", "--map", "MAPS\\KAW3.VBM", NULL };

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    g_to = (Gram *)calloc(GRAMS, sizeof *g_to);
    if (g_to == NULL || Config_Load(7, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    EngineNet_Init();
    (void)Engine_SpawnWorldEntities();
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    Engine_SetFixedStep(1.0 / 30.0);
    W = Engine_World();
    P = Engine_EntityPool();
    test_host();
    printf("  %d datagrams for one guest in %d frames\n", g_sent, g_frame);
    test_client();
    EngineNet_Shutdown();
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    free(g_to);
    printf("engine_net_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
