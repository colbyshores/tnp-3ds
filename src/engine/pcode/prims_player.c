/*
 * prims_player.c — the PLAYER prim family. Provider contract: prims_player.h.
 *
 * Provenance: spec-derived (GPL v2 posture). Each prim cites the retail body it
 * was specified from as `address, decomp line`; the code is original.
 *
 * PORT DECISIONS
 *   PD-PL1 An entity index outside the pool is ignored (void prims) or yields the
 *          prim's "none" value. Retail forms a wild pointer from it.
 *   PD-PL2 Composed text is truncated to 255 characters; retail overruns its
 *          256-byte stack buffer.
 *   PD-PL3 getRandomPlayer draws once over the eligible slots. Retail redraws a
 *          slot 0..15 until it hits one (same distribution) and hangs forever when
 *          there is none; the port returns -1.
 *   PD-PL4 cameraTarget: the port's camera has no entity, so the provider is told
 *          even when the record has none. Retail does nothing in that case.
 *   PD-PL5 transition by a non-player is dropped; retail reads past the table for
 *          the network id. The shipped script tests the player flag first.
 *   PD-PL6 gString1/2: retail writes a console string variable, which the object's
 *          natural is bound to. The port writes the VM natural (so the next
 *          instruction sees it) and mirrors it through setStringVar.
 *   PD-PL7 A level number outside the 21-entry table is unavailable; retail reads
 *          whatever follows the table.
 */
#include "prims_player.h"

#include <stdio.h>

#include "object.h"
#include "pal.h"
#include "prims_internal.h"
#include "../world/world_msg.h"

#define O_TARGET     0x20u          /* a camera entity's followed entity index */
#define O_ORIGIN     0x68u
#define O_YAW        0xa4u
#define O_HEALTH     0xecu
#define O_FLAGS2     0x120u
#define FL_PLAYER    0x04000000u
#define FL_TELEPORT  0x08000000u    /* position changed discontinuously */
#define FL2_BIT17    0x00020000u    /* cleared by every FUN_00401560 teleport */
#define TEXT_CAP     256

static PcodePlayerProvider g_pv;

void PcodePrimsPlayer_SetProvider(const PcodePlayerProvider *p)
{
    if (p != NULL)
        g_pv = *p;
    else
        memset(&g_pv, 0, sizeof g_pv);
}

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

/* Log a dropped request once per kind. */
static void dropped(const char *what)
{
    static const char *seen[16];
    char msg[96];
    int  i;

    for (i = 0; i < 16 && seen[i] != NULL; i++)
        if (strcmp(seen[i], what) == 0)
            return;
    if (i < 16)
        seen[i] = what;
    snprintf(msg, sizeof msg, "PRIM: no provider for %s, request dropped", what);
    PAL_Log(msg);
}

static int slot_for(const PcodeValue *entityArg)
{
    return World_PlayerForEntity(g_pv.players, primi_int(entityArg));
}

/* Player at table position i as the enumerating prims see it, or NULL. */
static const WorldPlayer *eligible(int i)
{
    const WorldPlayer *p;

    if (g_pv.players == NULL)
        return NULL;
    p = &g_pv.players->p[i];
    return (p->active && p->state == 0) ? p : NULL;
}

/* Text of a string argument: resolved by the VM, or still a table index. */
static const char *arg_text(PcodeVm *vm, const PcodeValue *a)
{
    const char *s = NULL;

    if (a->tag == (uint8_t)PCV_STRING)
        s = a->v.s;
    else if (vm != NULL && vm->object != NULL)
        s = Object_String(vm->object, primi_int(a));
    return s != NULL ? s : "";
}

/* The original compiler runtime's _gcvt(v, 14): 14 significant digits, trailing
 * zeros dropped but the point kept ("5."), three-digit exponent outside the fixed
 * range. FUN_004dd1f0, 201205. */
static void format_gcvt(double v, char *out, size_t cap)
{
    char   num[48], *exp;
    size_t n;
    int    e10 = 0, neg = 0;

    snprintf(num, sizeof num, "%.13e", v);
    exp = strchr(num, 'e');
    if (exp == NULL) {                       /* inf / nan */
        snprintf(out, cap, "%s", num);
        return;
    }
    neg = exp[1] == '-';
    for (n = 2; exp[n] != '\0'; n++)
        e10 = e10 * 10 + (exp[n] - '0');
    if (neg)
        e10 = -e10;
    if (e10 < -1 || e10 > 13)
        *exp = '\0';
    else
        snprintf(num, sizeof num, "%.*f", 13 - e10, v);
    if (strchr(num, '.') != NULL) {
        n = strlen(num);
        while (n > 0 && num[n - 1] == '0')
            num[--n] = '\0';
    }
    if (e10 < -1 || e10 > 13)
        snprintf(out, cap, "%se%c%03d", num, neg ? '-' : '+', neg ? -e10 : e10);
    else
        snprintf(out, cap, "%s", num);
}

/* Join args into out: numbers are followed by one space, strings are not, and any
 * other tag contributes nothing. stuffCmd prints floats "%.3f", the text prims
 * with _gcvt. */
static void compose(PcodeVm *vm, const PcodeValue *a, int n, int stuff, char *out)
{
    size_t len = 0;
    int    i;

    out[0] = '\0';
    for (i = 0; i < n; i++) {
        char        num[56];
        const char *s = num;

        switch (a[i].tag) {
        case PCV_INT:
        case PCV_CODE:
        case PCV_ENTITY:
            snprintf(num, sizeof num, "%d ", (int)a[i].v.i);
            break;
        case PCV_FLOAT:
            if (stuff)
                snprintf(num, sizeof num, "%.3f ", (double)a[i].v.f);
            else {
                format_gcvt((double)a[i].v.f, num, sizeof num - 1u);
                memcpy(num + strlen(num), " ", 2u);
            }
            break;
        case PCV_STRING:
        case PCV_STRING_INDEX:
            s = arg_text(vm, &a[i]);
            break;
        default:
            continue;
        }
        snprintf(out + len, TEXT_CAP - len, "%s", s);
        len += strlen(out + len);
    }
}

static int same_name(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a;
        int cb = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;

        if (ca != cb)
            return 0;
        if (ca == 0)
            return 1;
    }
}

/* FUN_0042fc70, 40448, for a variable the object declares as a natural. */
static void set_string_natural(PcodeVm *vm, const char *name, const char *text)
{
    uint32_t i;

    if (vm != NULL && vm->object != NULL) {
        for (i = 0; i < vm->object->natCount && i < PC_NATS_MAX; i++) {
            if (same_name(vm->object->nats[i].name, name)) {
                vm->nats[i].value.tag = (uint8_t)PCV_STRING;
                vm->nats[i].value.v.s = text;
                break;
            }
        }
    }
    if (g_pv.setStringVar != NULL)
        g_pv.setStringVar(g_pv.user, name, text);
}

/* ------------------------------------------------------------------ */
/* Queries                                                             */
/* ------------------------------------------------------------------ */

/* findPlayer(entity) — 0x452660, 73655. Nearest living player to the entity, as an
 * INT index (not entity-tagged), or -1. The first of equals wins. */
static int prim_find_player(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    const uint8_t *from;
    float          best = 3.4028235e38f;
    int            i, found = -1;

    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    from = primi_ent(vm, primi_int(&a[0]));
    for (i = 0; from != NULL && i < WORLD_PLAYERS_MAX; i++) {
        const WorldPlayer *p = eligible(i);
        const uint8_t     *e = (p != NULL) ? primi_ent(vm, p->entity) : NULL;
        float              dx, dy, dz, d;

        if (e == NULL || primi_geti(e, O_HEALTH) <= 0)
            continue;
        dx = primi_getf(e, O_ORIGIN)      - primi_getf(from, O_ORIGIN);
        dy = primi_getf(e, O_ORIGIN + 4u) - primi_getf(from, O_ORIGIN + 4u);
        dz = primi_getf(e, O_ORIGIN + 8u) - primi_getf(from, O_ORIGIN + 8u);
        d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (d < best) {
            best = d;
            found = p->entity;
        }
    }
    primi_ret_int(ret, found);
    return PCODE_PRIM_OK;
}

/* Push each player's entity index then the count, all INT. */
static int push_players(PcodeVm *vm, int livingOnly)
{
    int i, n = 0;

    for (i = 0; i < WORLD_PLAYERS_MAX; i++) {
        const WorldPlayer *p = eligible(i);
        const uint8_t     *e = (p != NULL) ? primi_ent(vm, p->entity) : NULL;

        if (e == NULL || (livingOnly && primi_geti(e, O_HEALTH) <= 0))
            continue;
        if (primi_push(vm, (uint8_t)PCV_INT, p->entity) != 0)
            return PCODE_PRIM_ERR_STATE;
        n++;
    }
    return primi_push(vm, (uint8_t)PCV_INT, n) != 0 ? PCODE_PRIM_ERR_STATE
                                                    : PCODE_PRIM_OK;
}

/* findPlayers() — 0x4528a0, 73764. Living players only. */
static int prim_find_players(PcodeVm *vm, const PcodeValue *a, int argc)
{
    (void)a;
    return argc != 0 ? PCODE_PRIM_ERR_ARG : push_players(vm, 1);
}

/* getPlayers() — 0x452cb0, 73926. Dead players included. */
static int prim_get_players(PcodeVm *vm, const PcodeValue *a, int argc)
{
    (void)a;
    return argc != 0 ? PCODE_PRIM_ERR_ARG : push_players(vm, 0);
}

/* countPlayers() — 0x45cc80, 83289. Counts records, with or without an entity. */
static int prim_count_players(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int i, n = 0;

    (void)vm; (void)a;
    if (argc != 0)
        return PCODE_PRIM_ERR_ARG;
    for (i = 0; i < WORLD_PLAYERS_MAX; i++)
        n += eligible(i) != NULL;
    primi_ret_int(ret, n);
    return PCODE_PRIM_OK;
}

/* getRandomPlayer() — 0x45cd20, 83344. Only the first 16 slots can be drawn. */
static int prim_get_random_player(PcodeVm *vm, const PcodeValue *a, int argc,
                                  PcodeValue *ret)
{
    int i, n = 0, pick[16];

    (void)vm; (void)a;
    if (argc != 0)
        return PCODE_PRIM_ERR_ARG;
    for (i = 0; i < 16; i++)
        if (eligible(i) != NULL)
            pick[n++] = i;
    primi_ret_int(ret, n > 0 ? g_pv.players->p[pick[PAL_Rand() % n]].entity : -1);
    return PCODE_PRIM_OK;
}

static int player_name(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret,
                       const char *var)
{
    int slot;

    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    slot = slot_for(&a[0]);
    set_string_natural(vm, var, slot >= 0 ? g_pv.players->p[slot].name : "unknown");
    return PCODE_PRIM_OK;
}

/* getPlayerName(entity) — 0x45ca10, 83100. Returns nothing: writes gString1. */
static int prim_get_player_name(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    return player_name(vm, a, argc, ret, "gString1");
}

/* getPlayerName2(entity) — 0x45caa0, 83136. The same into gString2. */
static int prim_get_player_name2(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    return player_name(vm, a, argc, ret, "gString2");
}

/* getPlayerTeam(entity) — 0x45cb30, 83172. 0 for a non-player. */
static int prim_get_player_team(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int slot;

    (void)vm;
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    slot = slot_for(&a[0]);
    primi_ret_int(ret, slot >= 0 ? g_pv.players->p[slot].team : 0);
    return PCODE_PRIM_OK;
}

static int players_on_team(int team)
{
    int i, n = 0;

    for (i = 0; i < WORLD_PLAYERS_MAX; i++) {
        const WorldPlayer *p = eligible(i);
        n += p != NULL && p->team == team;
    }
    return n;
}

/* playersOnTeam(team) — 0x45cc30, 83258. */
static int prim_players_on_team(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    (void)vm;
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    primi_ret_int(ret, players_on_team(primi_int(&a[0])));
    return PCODE_PRIM_OK;
}

/* getTeamScore(team) — 0x45bb60, 82102. 0 when nobody is on the team. */
static int prim_get_team_score(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int t;

    (void)vm;
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    t = primi_int(&a[0]);
    primi_ret_int(ret, t >= 0 && t < WORLD_TEAMS_MAX && players_on_team(t) > 0
                           ? g_pv.players->team[t].score : 0);
    return PCODE_PRIM_OK;
}

/* getTeamColor(team) — 0x45cbf0, 83233. One unsigned byte. */
static int prim_get_team_color(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int t;

    (void)vm;
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    t = primi_int(&a[0]);
    primi_ret_int(ret, g_pv.players != NULL && t >= 0 && t < WORLD_TEAMS_MAX
                           ? g_pv.players->team[t].color & 0xff : 0);
    return PCODE_PRIM_OK;
}

/* getPlayersScores() — 0x45bb20, 82074. Every score then the count, all INT. */
static int prim_get_players_scores(PcodeVm *vm, const PcodeValue *a, int argc)
{
    int i, n = 0;

    (void)a;
    if (argc != 0)
        return PCODE_PRIM_ERR_ARG;
    for (i = 0; i < WORLD_PLAYERS_MAX; i++) {
        const WorldPlayer *p = eligible(i);

        if (p == NULL)
            continue;
        if (primi_push(vm, (uint8_t)PCV_INT, p->score) != 0)
            return PCODE_PRIM_ERR_STATE;
        n++;
    }
    return primi_push(vm, (uint8_t)PCV_INT, n) != 0 ? PCODE_PRIM_ERR_STATE
                                                    : PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Player state                                                        */
/* ------------------------------------------------------------------ */

/* scorePoints(entity, points) — 0x45b990, 81945. Team total first (teamplay only),
 * then the player, then a score update to every client. */
static int prim_score_points(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    WorldPlayer *p;
    int          slot, points;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    slot = slot_for(&a[0]);
    if (slot < 0)
        return PCODE_PRIM_OK;
    points = primi_int(&a[1]);
    p = &g_pv.players->p[slot];
    if (g_pv.players->teamplay && p->team >= 0 && p->team < WORLD_TEAMS_MAX)
        g_pv.players->team[p->team].score += points;
    p->score += points;
    if (g_pv.score != NULL)
        g_pv.score(g_pv.user, slot, p->netId, p->score);
    else
        dropped("scorePoints");
    return PCODE_PRIM_OK;
}

/* setPlayerFlags(entity, bits) — 0x452d60, 73960. */
static int prim_set_player_flags(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int slot;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    if ((slot = slot_for(&a[0])) >= 0)
        g_pv.players->p[slot].flags |= (uint32_t)primi_int(&a[1]);
    return PCODE_PRIM_OK;
}

/* unSetPlayerFlags(entity, bits) — 0x452de0, 74003. */
static int prim_unset_player_flags(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int slot;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    if ((slot = slot_for(&a[0])) >= 0)
        g_pv.players->p[slot].flags &= ~(uint32_t)primi_int(&a[1]);
    return PCODE_PRIM_OK;
}

/* The record setPower / unSetPower may change: also requires more than one second
 * since the player entered. Both report failure with the same words. */
static WorldPlayer *power_target(const PcodeValue *entityArg)
{
    int   slot = slot_for(entityArg);
    float now = g_pv.clock != NULL ? g_pv.clock(g_pv.user) : 0.0f;

    if (slot >= 0 && now > g_pv.players->p[slot].enterTime + 1.0f)
        return &g_pv.players->p[slot];
    PAL_Log("SetPower: Actor not a player!");
    return NULL;
}

/* setPower(entity, bits) — 0x45a4f0, 80964. */
static int prim_set_power(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    WorldPlayer *p;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    if ((p = power_target(&a[0])) != NULL)
        p->powers |= (uint32_t)primi_int(&a[1]);
    return PCODE_PRIM_OK;
}

/* unSetPower(entity, bits) — 0x45a590, 81009. */
static int prim_unset_power(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    WorldPlayer *p;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    if ((p = power_target(&a[0])) != NULL)
        p->powers &= ~(uint32_t)primi_int(&a[1]);
    return PCODE_PRIM_OK;
}

/* respawnPlayer(entity) — 0x46aa00, 94421: pick a startspot, teleport the entity
 * there with FUN_00401560 (254), face it the spot's way. It does not touch health
 * or run any service; the script does that itself. */
static int prim_respawn_player(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    float    spot[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    uint8_t *e;
    uint32_t flags;
    unsigned i;
    int      index;

    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    index = primi_int(&a[0]);
    e = primi_ent(vm, index);
    if (e == NULL)
        return PCODE_PRIM_OK;
    if (g_pv.startspot == NULL) {
        dropped("respawnPlayer");
        return PCODE_PRIM_OK;
    }
    if (!g_pv.startspot(g_pv.user, spot)) {
        PAL_Log("Map has no startspots: using default");
        memset(spot, 0, sizeof spot);
    }
    if (g_pv.gridLink == NULL)
        dropped("respawnPlayer grid link");
    else if (primi_live(e))
        g_pv.gridLink(g_pv.user, index, 0);

    for (i = 0; i < 3u; i++)
        primi_setf(e, O_ORIGIN + 4u * i, spot[i]);
    flags = (uint32_t)primi_geti(e, PRIMI_O_FLAGS);
    primi_seti(e, PRIMI_O_FLAGS, (int32_t)(flags | FL_TELEPORT));
    if ((flags & FL_PLAYER) != 0u) {
        int      slot = World_PlayerForEntity(g_pv.players, index);
        uint8_t *cam = slot >= 0
                           ? primi_ent(vm, g_pv.players->p[slot].cameraEntity) : NULL;

        /* The camera jumps too, 256 units above the spot, if it follows us. */
        if (cam != NULL && primi_geti(cam, O_TARGET) == index) {
            primi_seti(cam, PRIMI_O_FLAGS,
                       (int32_t)((uint32_t)primi_geti(cam, PRIMI_O_FLAGS) | FL_TELEPORT));
            primi_setf(cam, O_ORIGIN, spot[0]);
            primi_setf(cam, O_ORIGIN + 4u, spot[1]);
            primi_setf(cam, O_ORIGIN + 8u, spot[2] + 256.0f);
        }
    }
    primi_seti(e, O_FLAGS2,
               (int32_t)((uint32_t)primi_geti(e, O_FLAGS2) & ~FL2_BIT17));
    if (g_pv.gridLink != NULL)
        g_pv.gridLink(g_pv.user, index, 1);
    primi_setf(e, O_YAW, spot[3]);
    return PCODE_PRIM_OK;
}

/* cameraTarget(player, target) — 0x45a240, 80799. The player's camera follows
 * another entity, keeping its height above what it followed before. */
static int prim_camera_target(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    uint8_t *cam, *to;
    int      slot, target;

    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    slot = slot_for(&a[0]);
    target = primi_int(&a[1]);
    to = primi_ent(vm, target);
    if (slot < 0 || to == NULL)
        return PCODE_PRIM_OK;
    cam = primi_ent(vm, g_pv.players->p[slot].cameraEntity);
    if (cam != NULL) {
        const uint8_t *old = primi_ent(vm, primi_geti(cam, O_TARGET));
        float rise = old != NULL ? primi_getf(cam, O_ORIGIN + 8u) -
                                   primi_getf(old, O_ORIGIN + 8u) : 0.0f;

        primi_seti(cam, O_TARGET, target);
        primi_seti(cam, PRIMI_O_FLAGS,
                   (int32_t)((uint32_t)primi_geti(cam, PRIMI_O_FLAGS) | FL_TELEPORT));
        primi_setf(cam, O_ORIGIN, primi_getf(to, O_ORIGIN));
        primi_setf(cam, O_ORIGIN + 4u, primi_getf(to, O_ORIGIN + 4u));
        primi_setf(cam, O_ORIGIN + 8u, primi_getf(to, O_ORIGIN + 8u) + rise);
    }
    if (g_pv.cameraTarget != NULL)
        g_pv.cameraTarget(g_pv.user, slot, target);
    else if (cam == NULL)
        dropped("cameraTarget");
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Text                                                                */
/* ------------------------------------------------------------------ */

/* FUN_00478b70, 106003: net message 0x2e. The flags travel as one byte. */
static void send_text(PcodeVm *vm, int slot, const PcodeValue *a, int argc, int channel)
{
    char text[TEXT_CAP];

    if (g_pv.text == NULL) {
        dropped("player text");
        return;
    }
    compose(vm, a + 2, argc - 2, 0, text);
    g_pv.text(g_pv.user, slot, primi_float(&a[0]), primi_int(&a[1]) & 0xff, channel,
              text);
}

/* gamePrint / 2 / 3 (time, flags, text...) — 0x45dd80, 84600. Every client. */
static int prim_game_print(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    primi_ret_void(ret);
    if (argc < 2)
        return PCODE_PRIM_ERR_ARG;
    send_text(vm, PRIMS_PLAYER_ALL, a, argc, PRIMS_TEXT_GAME);
    return PCODE_PRIM_OK;
}

/* gamePrintPlayer / 3 (entity, time, flags, text...) — 0x45def0, 84894. One player,
 * and only through an entity carrying the player flag. */
static int prim_game_print_player(PcodeVm *vm, const PcodeValue *a, int argc,
                                  PcodeValue *ret)
{
    const uint8_t *e;
    int            slot;

    primi_ret_void(ret);
    if (argc < 3)
        return PCODE_PRIM_ERR_ARG;
    e = primi_ent(vm, primi_int(&a[0]));
    if (e == NULL || ((uint32_t)primi_geti(e, PRIMI_O_FLAGS) & FL_PLAYER) == 0u)
        return PCODE_PRIM_OK;
    if ((slot = slot_for(&a[0])) >= 0)
        send_text(vm, slot, a + 1, argc - 1, PRIMS_TEXT_GAME);
    return PCODE_PRIM_OK;
}

/* infoPrintPlayer / 2 / 3 (entity, time, flags, text...) — 0x45e230, 86186. As
 * above on the info channel, without the flag test. */
static int prim_info_print_player(PcodeVm *vm, const PcodeValue *a, int argc,
                                  PcodeValue *ret)
{
    int slot;

    primi_ret_void(ret);
    if (argc < 3)
        return PCODE_PRIM_ERR_ARG;
    if ((slot = slot_for(&a[0])) >= 0)
        send_text(vm, slot, a + 1, argc - 1, PRIMS_TEXT_INFO);
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Actor messages                                                      */
/* ------------------------------------------------------------------ */

/* postMsg(entity, type, p1, p2) — 0x4530c0, 74173, and postMsg4(entity, type, p1,
 * p2, p3, p4) — 0x453150, 74219. Unused parameters are -1. */
static int prim_post_msg(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    (void)vm;
    primi_ret_void(ret);
    if (argc != 4 && argc != 6)
        return PCODE_PRIM_ERR_ARG;
    if (g_pv.world == NULL) {
        dropped("postMsg");
        return PCODE_PRIM_OK;
    }
    (void)World_PostMessage(g_pv.world, primi_int(&a[0]), primi_int(&a[1]),
                            primi_float(&a[2]), primi_float(&a[3]),
                            argc == 6 ? primi_float(&a[4]) : -1.0f,
                            argc == 6 ? primi_float(&a[5]) : -1.0f);
    return PCODE_PRIM_OK;
}

/* clearMessages(entity) — 0x44ec30, 69918. Empties the actor's message queue. */
static int prim_clear_messages(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    (void)vm;
    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    if (g_pv.world != NULL)
        World_DropQueue(g_pv.world, primi_int(&a[0]));
    else
        dropped("clearMessages");
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Console, PDD, audio, flics                                          */
/* ------------------------------------------------------------------ */

static void stuff(const char *cmds)
{
    if (g_pv.stuffCmd != NULL)
        g_pv.stuffCmd(g_pv.user, cmds);
    else
        dropped("stuffCmd");
}

/* stuffCmd(text) — 0x4541a0, 75086. Queue console commands on the server. */
static int prim_stuff_cmd(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    char text[TEXT_CAP];

    primi_ret_void(ret);
    compose(vm, a, argc, 1, text);
    stuff(text);
    return PCODE_PRIM_OK;
}

/* sendLiteral(text) — 0x4545a0, 75767, FUN_00478c40. Net message 0x25: every
 * client stuffs the text into its own console. */
static int prim_send_literal(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    if (g_pv.sendLiteral != NULL)
        g_pv.sendLiteral(g_pv.user, arg_text(vm, &a[0]));
    else
        dropped("sendLiteral");
    return PCODE_PRIM_OK;
}

/* download(entity, func, file) — 0x45b060, 81604, FUN_00479320. Not a file
 * transfer: files page `file` into PDD section `func`. The entity must belong to
 * some player record (its active/state members are not tested), but the message
 * then goes to EVERY client. */
static int prim_download(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int i, entity;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 3)
        return PCODE_PRIM_ERR_ARG;
    entity = primi_int(&a[0]);
    for (i = 0; g_pv.players != NULL && entity >= 0 && i < WORLD_PLAYERS_MAX; i++) {
        if (g_pv.players->p[i].entity != entity)
            continue;
        if (g_pv.download != NULL)
            g_pv.download(g_pv.user, primi_int(&a[1]), primi_int(&a[2]));
        else
            dropped("download");
        break;
    }
    return PCODE_PRIM_OK;
}

static void open_pdd(int slot, int func)
{
    if (g_pv.openPdd != NULL)
        g_pv.openPdd(g_pv.user, slot, func);
    else
        dropped("openPDD");
}

/* openPDD(entity, func) — 0x45b1e0, 81701, FUN_00478cd0. That player only. */
static int prim_open_pdd(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int slot;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 2)
        return PCODE_PRIM_ERR_ARG;
    if ((slot = slot_for(&a[0])) >= 0)
        open_pdd(slot, primi_int(&a[1]));
    return PCODE_PRIM_OK;
}

/* playMusic(song) — 0x452010, 72488, FUN_00479290. Retail stores the number and
 * sends it to each client as message 0x2a. */
static int prim_play_music(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    (void)vm;
    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    if (g_pv.music != NULL)
        g_pv.music(g_pv.user, primi_int(&a[0]));
    else
        dropped("playMusic");
    return PCODE_PRIM_OK;
}

/* FUN_00416290, 20354. One entry per CON_StuffCmd call, in order. */
int PcodePrimsPlayer_StuffFlicSequence(int seq)
{
    static const char *const cmds[7][12] = {
        { "queueclear", "queueflic AVIS\\redorb", "queueflic AVIS\\raven",
          "queueflic AVIS\\tnp", "queueflic AVIS\\intro1_1", "queueflic AVIS\\intro1_2",
          "queueflic AVIS\\intro1_3", "queueflic AVIS\\intro1_4",
          "queueflic AVIS\\intro1_5", "queuecommand queuedemoloop", "queuestart" },
        { "WAIT;disconnect", "WAIT;con_off", "queueclear", "queueflic AVIS\\intro2_1",
          "queueflic AVIS\\intro2_2", "queueflic AVIS\\intro2_3",
          "queueflic AVIS\\intro2_4", "queueflic AVIS\\intro2_5",
          "queuecommand map company", "queuestart" },
        { "queueclear", "queueflic AVIS\\intro3_1", "queueflic AVIS\\intro3_2",
          "queueflic AVIS\\intro3_3", "queuecommand midiunpause",
          "queuecommand queueclear", "queuestart" },
        { "queueclear", "queueflic AVIS\\cutscn1", "queuecommand midiunpause",
          "queuecommand queuedemoloop", "con_off", "queuestart" },
        { "queueclear", "queueflic AVIS\\cutscn2", "queuecommand midiunpause",
          "queuecommand queueclear", "queuestart" },
        { "queueclear", "queueflic AVIS\\end1_1", "queueflic AVIS\\type2mon",
          "queueflic AVIS\\end1_2", "queueflic AVIS\\end1_3", "queueflic AVIS\\end1_4",
          "queueflic AVIS\\end1_5", "queueflic AVIS\\end1_6",
          "queuecommand midiunpause", "queuecommand queuedemoloop", "con_off",
          "queuestart" },
        { "queueclear", "queueflic AVIS\\end2_1", "queueflic AVIS\\type2mon",
          "queueflic AVIS\\end2_2", "queueflic AVIS\\end2_3", "queueflic AVIS\\end2_4",
          "queuecommand midiunpause", "queuecommand queuedemoloop", "con_off",
          "queuestart" }
    };
    int i;

    if (seq < 0 || seq > 6)
        return 0;
    for (i = 0; i < 12 && cmds[seq][i] != NULL; i++)
        stuff(cmds[seq][i]);
    return i;
}

/* playFlicSequence(seq) — 0x45d600, 83869. */
static int prim_play_flic_sequence(PcodeVm *vm, const PcodeValue *a, int argc,
                                   PcodeValue *ret)
{
    (void)vm;
    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    (void)PcodePrimsPlayer_StuffFlicSequence(primi_int(&a[0]));
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Level exits                                                         */
/* ------------------------------------------------------------------ */

/* validLevel(level) — 0x45daa0, 84391. 1 when the level can be offered. */
static int prim_valid_level(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    const char *name;

    (void)vm;
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    name = World_LevelName(primi_int(&a[0]));
    if (g_pv.levelAvailable == NULL)
        dropped("validLevel");
    primi_ret_int(ret, name != NULL && name[0] != '\0' && g_pv.levelAvailable != NULL &&
                           g_pv.levelAvailable(g_pv.user, name) != 0);
    return PCODE_PRIM_OK;
}

/* spawnLevel(level) — 0x45db20, 84430, FUN_00478a40. Leave for that level. */
static int prim_spawn_level(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    const char *name;

    (void)vm;
    primi_ret_void(ret);
    if (argc != 1)
        return PCODE_PRIM_ERR_ARG;
    name = World_LevelName(primi_int(&a[0]));
    if (name == NULL)
        return PCODE_PRIM_OK;
    if (g_pv.gotoLevel != NULL)
        g_pv.gotoLevel(g_pv.user, name);
    else
        dropped("spawnLevel");
    return PCODE_PRIM_OK;
}

/* transition(entity, level1..level5) — 0x45d9a0, 84316, FUN_00478ac0. Offer the
 * player the levels before the first one < 1, then open the map PDD. */
static int prim_transition(PcodeVm *vm, const PcodeValue *a, int argc, PcodeValue *ret)
{
    int slot, n, levels[5];

    (void)vm;
    primi_ret_void(ret);
    if (argc != 6)
        return PCODE_PRIM_ERR_ARG;
    for (n = 0; n < 5; n++) {
        levels[n] = primi_int(&a[n + 1]);
        if (levels[n] < 1)
            break;
    }
    if ((slot = slot_for(&a[0])) < 0)
        return PCODE_PRIM_OK;
    if (g_pv.offerLevels != NULL)
        g_pv.offerLevels(g_pv.user, slot, levels, n);
    else
        dropped("transition");
    open_pdd(slot, 4);
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Registration                                                        */
/* ------------------------------------------------------------------ */

void PcodePrimsPlayer_Init(void)
{
    static const struct { const char *name; int arity; PcodePrimFn fn; } single[] = {
        { "findPlayer",       1, prim_find_player },
        { "countPlayers",     0, prim_count_players },
        { "getRandomPlayer",  0, prim_get_random_player },
        { "getPlayerName",    1, prim_get_player_name },
        { "getPlayerName2",   1, prim_get_player_name2 },
        { "getPlayerTeam",    1, prim_get_player_team },
        { "playersOnTeam",    1, prim_players_on_team },
        { "getTeamScore",     1, prim_get_team_score },
        { "getTeamColor",     1, prim_get_team_color },
        { "scorePoints",      2, prim_score_points },
        { "setPlayerFlags",   2, prim_set_player_flags },
        { "unSetPlayerFlags", 2, prim_unset_player_flags },
        { "setPower",         2, prim_set_power },
        { "unSetPower",       2, prim_unset_power },
        { "respawnPlayer",    1, prim_respawn_player },
        { "cameraTarget",     2, prim_camera_target },
        { "gamePrint",        3, prim_game_print },
        { "gamePrint2",       4, prim_game_print },
        { "gamePrint3",       5, prim_game_print },
        { "gamePrintPlayer",  4, prim_game_print_player },
        { "gamePrintPlayer3", 6, prim_game_print_player },
        { "infoPrintPlayer",  4, prim_info_print_player },
        { "infoPrintPlayer2", 5, prim_info_print_player },
        { "infoPrintPlayer3", 6, prim_info_print_player },
        { "postMsg",          4, prim_post_msg },
        { "postMsg4",         6, prim_post_msg },
        { "clearMessages",    1, prim_clear_messages },
        { "stuffCmd",         1, prim_stuff_cmd },
        { "sendLiteral",      1, prim_send_literal },
        { "download",         3, prim_download },
        { "openPDD",          2, prim_open_pdd },
        { "playMusic",        1, prim_play_music },
        { "playFlicSequence", 1, prim_play_flic_sequence },
        { "validLevel",       1, prim_valid_level },
        { "spawnLevel",       1, prim_spawn_level },
        { "transition",       6, prim_transition }
    };
    static const struct { const char *name; PcodePrimMultiFn fn; } multi[] = {
        { "findPlayers",      prim_find_players },
        { "getPlayers",       prim_get_players },
        { "getPlayersScores", prim_get_players_scores }
    };
    size_t i;

    for (i = 0; i < sizeof single / sizeof single[0]; i++)
        if (PcodePrims_FindByName(single[i].name) == NULL)
            (void)PcodePrims_Register(single[i].name, -1, single[i].arity, single[i].fn);
    for (i = 0; i < sizeof multi / sizeof multi[0]; i++)
        if (PcodePrims_FindByName(multi[i].name) == NULL)
            (void)PcodePrims_RegisterMulti(multi[i].name, -1, 0, multi[i].fn);
}
