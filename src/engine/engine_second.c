/*
 * engine_second.c - see engine_second.h.
 *
 * What is dear is done seldom: the map is drawn ten times a second at most, the gauges are compared with what is on the
 * screen, the pages wait until their data differ. Only rows that changed are given to the screen, and the second processor
 * turns those into its colours. The picture itself (S.fb) is written here only, while that processor stands still.
 *
 * Provenance: original.
 */
#include "engine_second.h"

#include <stdint.h>
#include <string.h>

#include "engine_camera.h"
#include "engine_chat.h"
#include "engine_demo.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_net.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "engine_update.h"
#include "entity/entity.h"
#include "hud/automap.h"
#include "hud/hud_effects.h"
#include "hud/hud_glyphs.h"
#include "hud/hud_lower.h"
#include "hud/hud_pdd.h"
#include "hud/hud_scores.h"
#include "hud/hud_statbar.h"
#include "input/input.h"
#include "input/inventory.h"
#include "menu/menu.h"
#include "pal.h"
#include "render/video_sink.h"
#include "text/text.h"
#include "world/world_players.h"

enum {
    TURN = 3,                             /* pictures from one map to the next; the gauges in between */
    MENU_TURN = 2,
    MENU_TOP = 20,                        /* the menu has 200 rows, as on its own screen */
    UPDATE_TOP = MENU_TOP + 201,          /* below it */
    PDD_ROW = LOWER_TOP, KEYS_ROW = PDD_ROW + HUD_PDD_H,
    GAUGE_W = 67, GAUGE_X = 260           /* the weapon's corner, the item's corner */
};
#define DATA_EVERY  2.0                   /* seconds; looked at, and drawn if it differs */
#define DATA_AT_EXIT 0.25                 /* the markers blink there */
#define DATA_AT_TALK 0.25                 /* somebody may say something */
#define DEGREES     57.295780f
#define QUARTER     1.5707963f
#define MARKER_LIT  0.5f                  /* a time at which the area maps show the lit marker */

/* What the picture is of. Another one: everything is drawn again. */
typedef struct { int menu, page, section, choosing, far, first, game, chat; uint32_t level, list; } View;

static struct {
    int      state;                       /* 0 not asked, 1 there, -1 none */
    uint8_t *fb;
    View     view, was;
    const char *place;                    /* the level's title */
    int      before, section;             /* the page before an exit was reached, and the PDD's */
    int      dark;                        /* for a movie */
    int      ended;                       /* a game with others is over */
    NetStatState list;                    /* what the fields on the screen were made of */
    int      drawn;                       /* `was` is on the screen */
    int      finger, taken;               /* it is down; it has pressed something */
    long     frame;                       /* the last one here */
    struct { float at[2], yaw, up; } me, map;     /* the player and what is up in the view; as the map has them */
    int      mapNew;
    uint32_t gauges, page;                /* what was drawn, as numbers */
    double   next;
    int      from, to;                    /* rows for the screen */
} S;

/* ---- helpers ---------------------------------------------------------------------- */

int Engine_HasSecondScreen(void)
{
    int w = 0, h = 0;

    if (S.state == 0) {
        S.state = PAL_Video_SecondScreen(&w, &h) && w == LOWER_W && h == LOWER_H ? 1 : -1;
        if (S.state > 0 && (S.fb = (uint8_t *) PAL_Mem_Alloc((size_t) LOWER_W * LOWER_H)) == NULL)
            S.state = -1;
        S.view.page = LOWER_MAP;
        S.view.section = PDD_MAP;
    }
    return S.state > 0;
}

void Engine_SecondFree(void)
{
    PAL_Video_SecondWait();
    PAL_Mem_Free(S.fb);
    memset(&S, 0, sizeof S);
    Automap_Forget();
}

static uint32_t hash(uint32_t h, const void *data, size_t size)
{
    const uint8_t *p = (const uint8_t *) data;

    while (size-- > 0u)
        h = (h ^ *p++) * 16777619u;
    return h;
}

/* The player's numbers: all of them are whole words. */
static uint32_t stat_hash(uint32_t h, const NetStatState *s)
{
    uint32_t w[sizeof *s / 4u];
    size_t   i;

    if (s == NULL)
        return h;
    memcpy(w, s, sizeof w);
    for (i = 0; i < sizeof w / sizeof w[0]; i++)
        h = (h ^ w[i]) * 16777619u;
    return h;
}

static void changed(int from, int to)
{
    S.from = from < S.from ? from : S.from;
    S.to = to > S.to ? to : S.to;
}

static const NetStatState *stat_now(void)
{
    return EngineDemo_Stat() != NULL ? EngineDemo_Stat() : Engine_StatState();
}

static LowerInput lower_input(void)
{
    LowerInput in;

    in.stat = stat_now();
    in.scripts = Engine_Scripts();
    in.provide = Hud_DefaultGlyphProvider;
    in.user = NULL;
    in.place = S.place;
    in.first = S.view.first;
    in.game = S.view.game;
    in.left = EngineLevel_ChoiceLeft();
    in.chat = S.view.chat;
    return in;
}

/* ---- touch ------------------------------------------------------------------------- */

/* The finger comes before the picture is drawn: in the first one after a movie nobody has looked at it here yet. */
void Engine_SecondMouse(int dx, int dy, int buttons)
{
    if (!S.taken && (S.state <= 0 || Engine_FrameCount() - S.frame <= 1))
        Input_HandleMouse(dx, dy, buttons);
}

/* The one that was under the finger; an item that is in hand already is used. */
static void take(int weapon, int i)
{
    const int      slot = Engine_FindPlayerSlot();
    const uint32_t kind = (uint32_t) (weapon ? S.list.weaponList[i] : S.list.itemList[i]);
    const int      use = !weapon && i == S.list.currentItemIndex;

    if (Engine_StatState() == NULL || slot < 0)
        return;
    if (EngineNet_Joined())
        EngineNet_Choose(weapon, kind, use);
    else if (EnginePlayers_Choose(slot, weapon, kind) == 1 && use)
        (void) Inventory_Key(Engine_World(), slot, INVENTORY_USE_ITEM);
}

static int press_menu(int x, int y)
{
    float     lo, hi, step;
    const int i = Menu_ItemAt(200, y - MENU_TOP);

    if (y >= UPDATE_TOP) {
        EngineUpdate_Touch();
        return 1;
    }
    if (y < MENU_TOP + 24 && x < 90) {
        Input_QueueMenuAction(INPUT_MENU_BACK);
    } else if (Menu_Capturing() || (Menu_Typing() && i != Menu_Selected())) {
        return 1;                         /* it waits for a key */
    } else if (i < 0) {                   /* the credits, or beside the items */
        Input_QueueMenuAction(Menu_ItemCount() > 0 ? INPUT_MENU_NONE : y < 130 ? INPUT_MENU_UP : INPUT_MENU_DOWN);
    } else {
        Menu_Select(i);
        Input_QueueMenuAction(!Menu_ItemValueSet(i, &lo, &hi, &step) ? INPUT_MENU_ACTIVATE :
                              x < LOWER_W / 2 ? INPUT_MENU_LEFT : INPUT_MENU_RIGHT);
    }
    return 1;
}

/* The PDD's tabs, and the keys below it. */
static int press_data(int x, int y)
{
    static const InputMenuAction k_exit[LOWER_KEYS] = { INPUT_MENU_LEFT, INPUT_MENU_RIGHT, INPUT_MENU_ACTIVATE, INPUT_MENU_BACK };
    static const Hud_PddKey      k_page[3] = { PDD_KEY_LEFT, PDD_KEY_RIGHT, PDD_KEY_ENTER };
    EnginePdd                   *pdd = EnginePlayers_Pdd();
    const int                    row = (y - PDD_ROW - 44) / 20, key = Lower_KeyAt(x, y, KEYS_ROW);

    if (y >= PDD_ROW + 44 && row < PDD_SECTIONS / 2 && (x < 64 || x >= HUD_PDD_W - 58)) {
        S.view.section = row + (x < 64 ? 0 : PDD_SECTIONS / 2);
        return 1;
    }
    if (key < 0)
        return 0;
    if (S.view.choosing > 0) {
        Input_QueueMenuAction(k_exit[key]);
    } else if (S.view.section == PDD_TALK) {
        if (key != 0 || !S.view.chat)
            return 0;
        EngineChat_Open();
    } else if (key >= (S.view.section == PDD_LINK ? 3 : 2)) {
        return 0;                         /* there is none */
    } else {
        const int open = pdd->openSection;

        pdd->openSection = S.view.section;
        (void) Hud_PddInputKey(pdd, stat_now(), k_page[key]);
        pdd->openSection = open;
        S.next = 0.0;
        S.page = 0u;
    }
    return 1;
}

static void turn_to(int page)
{
    S.view.page = page;
    S.view.first = 0;
}

/* 1 = there was something under it. */
static int press(int x, int y)
{
    LowerInput in = lower_input();
    const int  button = Lower_ButtonAt(&in, x, y);
    int        field;

    in.stat = &S.list;                    /* what they see, which may be a few pictures old */
    if (S.view.menu)
        return press_menu(x, y);
    if (button >= 0) {
        if (S.view.choosing == 0)
            turn_to(button);
        return 1;
    }
    if (S.view.choosing == 0 && y < LOWER_TOP && (x < GAUGE_W || x >= GAUGE_X)) {
        turn_to(x < GAUGE_W ? LOWER_WEAPONS : LOWER_ITEMS);
        return 1;
    }
    switch (S.view.page) {
    case LOWER_MAP:
        if (Lower_ChatAt(&in, x, y)) {
            EngineChat_Open();
            return 1;
        }
        if (!Lower_ZoomAt(x, y))
            return 0;
        S.view.far = !S.view.far;
        return 1;
    case LOWER_DATA:
        return press_data(x, y);
    case LOWER_SCORES:
        if (!Lower_ChatAt(&in, x, y))
            return 0;
        EngineChat_Open();
        return 1;
    default:
        field = Lower_FieldAt(&in, (LowerPage) S.view.page, x, y);
        if (field == LOWER_MORE)
            S.view.first = Lower_More(&in, (LowerPage) S.view.page);
        else if (field >= 0 && EngineLevel_State() == ENGINE_LEVEL_RUNNING)
            take(S.view.page == LOWER_WEAPONS, field);
        return field >= 0;
    }
}

static void touch(void)
{
    const long frame = Engine_FrameCount();
    int        x, y;

    if (!PAL_Input_Touch(&x, &y)) {
        S.finger = S.taken = 0;
    } else {
        /* Not here for a while (a movie): the finger has been down for longer than this, perhaps to end the movie, and
         * presses nothing. */
        if (frame - S.frame > 1)
            S.finger = S.taken = 1;
        if (!S.finger && S.view.menu && S.view.list != S.was.list) {
            S.frame = frame;              /* the rows have changed under it: once they see them, with the next picture */
            return;
        }
        if (!S.finger)
            S.taken = press(x, y);
        S.finger = 1;
    }
    S.frame = frame;
}

/* ---- drawing ------------------------------------------------------------------------ */

static void draw_gauges(void)
{
    static uint8_t   top[LOWER_W * 200];  /* what draws there thinks of a screen of its own, and uses the uppermost rows */
    const LowerInput in = lower_input();
    const int        lines = Hud_Effects_CenterprintCount(), pitch = lines > 4 ? 7 : 8;
    uint32_t         h = stat_hash(2166136261u ^ (uint32_t) (lines * 2 + Hud_MessageLamp()), in.stat);
    const int       *levels = NULL;
    int              i, chosen = 0;
    const int        choices = EngineLevel_Choices(&levels, &chosen);

    for (i = 0; i < lines; i++) {
        const Hud_CenterprintLine *l = Hud_Effects_CenterprintLine(i);

        h = l != NULL ? hash(h, l->text, strlen(l->text) + 1u) : h;
    }
    if (choices > 0)
        h = hash(hash(hash(h, levels, (size_t) choices * sizeof *levels), &chosen, sizeof chosen), &in.left, sizeof in.left);
    if (h == S.gauges && S.drawn)
        return;
    S.gauges = h;
    memset(top, 0, (size_t) LOWER_W * 48);
    Lower_DrawGauges(top, &in, lines > 0 || choices > 0);
    if (choices > 0)
        Lower_DrawChoice(top, &in, levels, choices, chosen);
    for (i = 0; choices == 0 && i < lines && Menu_Font() != NULL; i++) {      /* as Hud_DrawCenterprint, but in the middle of the strip */
        const Hud_CenterprintLine *l = Hud_Effects_CenterprintLine(i);

        if (l != NULL)
            (void) Text_Draw(top, LOWER_W, 48, 75, (LOWER_TOP - lines * pitch) / 2 + (lines < 5) + i * pitch, l->text, Menu_Font(), -1);
    }
    memcpy(S.fb, top, (size_t) LOWER_W * LOWER_TOP);
    changed(0, LOWER_TOP);
}

/* It lies as the game's picture does: what is up there is up here, and there is more of it ahead than behind. */
static void draw_map(void)
{
    AutomapView v = { 9, LOWER_TOP, LOWER_W - 9, LOWER_BOTTOM - 2, LOWER_W / 2, 136, { 0.0f, 0.0f }, 0.0f, 0 };

    if (S.drawn && !S.mapNew && memcmp(&S.me, &S.map, sizeof S.me) == 0)
        return;
    S.mapNew = 0;
    S.map = S.me;
    v.at[0] = S.me.at[0];
    v.at[1] = S.me.at[1];
    v.up = S.me.up;
    v.far = S.view.far;
    Automap_Draw(S.fb, LOWER_W, &v);
    if (stat_now() != NULL)
        Lower_DrawArrow(S.fb, v.x, v.y, S.me.yaw - S.me.up + QUARTER);
    Lower_DrawZoom(S.fb, S.view.far);
    { const LowerInput in = lower_input(); Lower_DrawChat(S.fb, &in); }
    changed(v.y0, v.y1);
}

/* What the PDD's page shows, as a number. The area map uses none of the player's state. */
static uint32_t data_signature(void)
{
    const int   lines = S.view.section == PDD_NOTES ? Hud_Effects_ChatWindowCount() : 0;
    uint32_t    h = hash(2166136261u, EnginePlayers_Pdd(), sizeof *EnginePlayers_Pdd());
    int         i;

    if (S.view.section != PDD_MAP && stat_now() != NULL)
        h = stat_hash(h, stat_now());
    for (i = 0; i < lines; i++) {
        const Hud_ChatLine *l = Hud_Effects_ChatWindowLine(i);

        h = l != NULL ? hash(h, l->text, strlen(l->text) + 1u) : h * 31u;
    }
    for (i = 0; S.view.section == PDD_TALK && i < Hud_Effects_AltWindowCount(); i++) {
        char line[HUD_ALT_CHUNK + 1];

        if (Hud_Effects_AltWindowLine(i, line, (int) sizeof line))
            h = hash(h, line, strlen(line) + 1u);
    }
    return h;
}

static void draw_data(void)
{
    static const char *const k_exit[LOWER_KEYS] = { "Previous", "Next", "Travel", "Stay" };
    static const char *const k_only[LOWER_KEYS] = { NULL, NULL, "Travel", "Stay" };
    static const char *const k_page[LOWER_KEYS] = { "Previous", "Next", NULL, NULL };
    static const char *const k_link[LOWER_KEYS] = { "Previous", "Next", "Open", NULL };
    static const char *const k_talk[LOWER_KEYS] = { "Write", NULL, NULL, NULL };
    static const char *const k_none[LOWER_KEYS] = { NULL, NULL, NULL, NULL };
    const LowerInput in = lower_input();
    const double     now = PAL_Time_Seconds();
    EnginePdd       *pdd = EnginePlayers_Pdd();
    const int        open = pdd->openSection;
    uint32_t         h;

    if (S.drawn && now < S.next)
        return;
    S.next = now + (S.view.choosing > 0 ? DATA_AT_EXIT : S.view.section == PDD_TALK ? DATA_AT_TALK : DATA_EVERY);
    h = data_signature();
    if (S.drawn && S.view.choosing == 0 && h == S.page)
        return;
    S.page = h;
    pdd->openSection = S.view.section;
    memset(S.fb + PDD_ROW * LOWER_W, 0, (size_t) LOWER_W * (LOWER_BOTTOM - 2 - PDD_ROW));
    (void) Engine_DrawPdd(S.fb + PDD_ROW * LOWER_W, LOWER_W, LOWER_H - PDD_ROW, HUD_PDD_H,
                          S.view.choosing > 0 ? (float) Engine_TotalTime() : MARKER_LIT);
    pdd->openSection = open;
    Lower_DrawKeys(S.fb, &in, S.view.choosing > 1 ? k_exit : S.view.choosing > 0 ? k_only : S.view.section == PDD_LINK ? k_link :
                   S.view.section != PDD_TALK ? k_page : S.view.chat ? k_talk : k_none, KEYS_ROW);
    changed(PDD_ROW, LOWER_BOTTOM - 2);
}

static void draw_carried(void)
{
    LowerInput       in = lower_input();
    const uint32_t   h = stat_hash(2166136261u, in.stat);

    if (S.drawn && h == S.page)
        return;
    S.page = h;
    if (Lower_FieldAt(&in, (LowerPage) S.view.page, 12, LOWER_TOP + 4) < 0)
        in.first = S.view.first = 0;      /* so many are not there any more */
    if (in.stat != NULL)
        S.list = *in.stat;
    else
        NetStat_Init(&S.list);
    Lower_DrawPage(S.fb, &in, (LowerPage) S.view.page);
    changed(LOWER_TOP, LOWER_BOTTOM - 2);
}

static void draw_scores(void)
{
    const LowerInput    in = lower_input();
    const WorldPlayers *wp = EnginePlayers_Table();
    const uint32_t      h = Hud_Scores_Signature(wp, in.game, EnginePlayers_Local());

    if (S.drawn && h == S.page)
        return;
    S.page = h;
    Lower_DrawScores(S.fb, &in, wp, EnginePlayers_Local());
    Lower_DrawChat(S.fb, &in);
    changed(LOWER_TOP, LOWER_BOTTOM - 2);
}

/* A newer version of the game, below the menu. */
static void draw_update(void)
{
    const TextFont *f = Menu_Font();
    const char     *line[2];
    int             i, y;

    EngineUpdate_Words(line);
    if (f == NULL)
        return;
    for (i = 0, y = line[1][0] != '\0' ? UPDATE_TOP : UPDATE_TOP + 5; i < 2; i++, y += 9)
        if (line[i][0] != '\0')
            (void) Text_Draw(S.fb, LOWER_W, LOWER_H, (LOWER_W - Text_Measure(line[i], f)) / 2, y, line[i], f, -1);
}

static void draw_menu(void)
{
    const LowerInput in = lower_input();

    memset(S.fb, 0, (size_t) LOWER_W * LOWER_H);
    (void) Menu_Draw(S.fb + MENU_TOP * LOWER_W, LOWER_W, 200, Menu_Font(), 15);
    if (!Menu_OnMain() || EngineLevel_InGame())
        Lower_DrawText(S.fb, &in, Menu_OnMain() ? "< Game" : "< Back", 28, 8);
    draw_update();
    changed(0, LOWER_H);
}

/* The player's place; the map learns from it with every picture, on whatever page. */
static void follow_player(void)
{
    struct EntityPool *pool = Engine_EntityPool();
    const int          slot = EngineDemo_Stat() != NULL ? EngineDemo_Player() : Engine_FindPlayerSlot();
    float              o[3], a[3], eye[3], yaw, pitch, roll;

    if (Engine_Map() == NULL || pool == NULL || slot < 0 || !Entity_IsLive(pool, slot))
        return;
    Entity_GetOrigin(Entity_ConstAt(pool, slot), o);
    Entity_GetAngles(Entity_ConstAt(pool, slot), a);
    S.me.at[0] = o[0];
    S.me.at[1] = o[1];
    S.me.yaw = S.me.up = a[0];
    if (EngineDemo_Stat() == NULL && EngineCamera_View(eye, &yaw, &pitch, &roll))
        S.me.up = yaw / DEGREES;
    S.mapNew |= Automap_Step(Engine_Map(), Engine_MapSerial(), o);
}

int Engine_SecondList(int items)
{
    int page;

    if (!Engine_HasSecondScreen())
        return 0;
    if (S.view.menu || S.view.choosing > 0)
        return 1;
    page = items ? LOWER_ITEMS : LOWER_WEAPONS;
    turn_to(S.view.page != page ? page : LOWER_MAP);
    return 1;
}

int Engine_SecondScores(void)
{
    if (!Engine_HasSecondScreen())
        return 0;
    if (!S.view.menu && S.view.choosing == 0 && S.view.game != 0)
        turn_to(S.view.page != LOWER_SCORES ? LOWER_SCORES : LOWER_MAP);
    return 1;
}

void Engine_SecondScreen(void)
{
    const char *name = Engine_LevelName();
    EnginePdd  *pdd = EnginePlayers_Pdd();
    const int  *levels;
    int         selected, turn, i;

    if (!Engine_HasSecondScreen())
        return;
    turn = (int) (Engine_FrameCount() % TURN);
    S.view.menu = Menu_IsOpen();
    S.view.list = S.view.menu ? Menu_ListSerial() : 0u;
    S.view.choosing = EngineLevel_Choices(&levels, &selected);
    S.view.game = EngineLevel_InGame() ? EngineLevel_NetGame() : 0;
    S.view.chat = EngineNet_CanSay();
    if (S.view.game == 0 && S.view.page == LOWER_SCORES)
        turn_to(LOWER_MAP);
    if (EngineLevel_State() == ENGINE_LEVEL_ENDED && S.view.game != 0 && !S.ended)
        turn_to(LOWER_SCORES);            /* once: they may look at something else */
    else if (EngineLevel_State() != ENGINE_LEVEL_ENDED && S.ended && S.view.page == LOWER_SCORES)
        turn_to(LOWER_MAP);               /* the next game */
    S.ended = EngineLevel_State() == ENGINE_LEVEL_ENDED && S.view.game != 0;
    i = World_LevelForName(name);
    S.place = i > 0 ? World_LevelTitle(i) : name;
    S.view.level = hash(2166136261u, name, strlen(name));
    if (pdd->openSection >= 0 && pdd->openSection < PDD_SECTIONS) {      /* a script opens a page, or an exit does */
        if (S.was.choosing == 0 || S.view.choosing == 0) {             /* but not over the choice */
            S.view.page = LOWER_DATA;
            S.view.section = pdd->openSection;
        }
        pdd->openSection = -1;            /* the keys stay with the game */
    }
    if (S.view.choosing > 0 && S.was.choosing == 0) {                    /* where to is chosen on the area map */
        S.before = S.was.page;
        S.section = S.was.section;
        S.view.page = LOWER_DATA;
        S.view.section = PDD_MAP;
    } else if (S.view.choosing == 0 && S.was.choosing > 0) {
        S.view.page = S.before;
        S.view.section = S.section;
    }
    touch();
    follow_player();
    PAL_Video_SecondWait();
    S.from = LOWER_H;
    S.to = 0;
    if (memcmp(&S.view, &S.was, sizeof S.view) != 0)
        S.drawn = 0;
    if (S.view.menu) {
        if (!S.drawn || Engine_FrameCount() % MENU_TURN == 0)
            draw_menu();
    } else {
        const LowerInput in = lower_input();

        if (!S.drawn)
            memset(S.fb, 0, (size_t) LOWER_W * LOWER_H);
        if (!S.drawn || turn == 1)
            draw_gauges();
        if (S.view.page == LOWER_DATA)
            draw_data();
        else if (S.view.page == LOWER_SCORES)
            draw_scores();
        else if (S.view.page != LOWER_MAP && (!S.drawn || turn == 2))
            draw_carried();
        else if (S.view.page == LOWER_MAP && (!S.drawn || turn == 0))
            draw_map();
        /* the pipes lie over the page's edges */
        if (!S.drawn || (S.view.page != LOWER_MAP && S.to > LOWER_TOP))
            Lower_DrawCase(S.fb, &in, (LowerPage) S.view.page);
        if (!S.drawn)
            changed(0, LOWER_H);
    }
    S.was = S.view;
    S.drawn = 1;
    S.dark = 0;
    if (S.from < S.to)
        (void) PAL_Video_PresentSecond(S.fb, LOWER_W, LOWER_H, S.from, S.to);
}

/* The last page has nothing to say then, and its light disturbs. */
void Engine_SecondDark(void)
{
    if (!Engine_HasSecondScreen() || S.dark)
        return;
    PAL_Video_SecondWait();
    memset(S.fb, 0, (size_t) LOWER_W * LOWER_H);
    S.dark = 1;
    S.drawn = 0;
    (void) PAL_Video_PresentSecond(S.fb, LOWER_W, LOWER_H, 0, LOWER_H);
}
