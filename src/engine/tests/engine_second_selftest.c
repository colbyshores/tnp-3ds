/*
 * engine_second_selftest.c — a machine with a second, touched screen and a pad that arrives
 * as keys (the 3DS), played on the desktop: nothing lies over the game, the pages and their
 * buttons, choosing from what is carried, the PDD's tabs, the menu by touch, when something is
 * drawn again and which rows, what a movie leaves behind, the joystick, and a settings file
 * that does not fit.
 *
 * Link with -Wl,--wrap= PAL_Video_SecondScreen, PAL_Video_PresentSecond, PAL_Input_Touch,
 * PAL_Input_Gamepad, PAL_Input_SetMouseHandler, PAL_Time_Seconds, PAL_FS_Flush,
 * Engine_FlicFrame, EngineLevel_State, PAL_Input_KeyboardOpen, PAL_Input_KeyboardDone,
 * PAL_Video_Away, PAL_Video_Update, PAL_Video_GetFramebuffer.
 * Usage: engine_second_selftest TNP.VPK MAPS.VPK (absolute paths), in an empty directory.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config/config.h"
#include "config/userdef.h"
#include "console/console.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_net_local.h"
#include "engine_players.h"
#include "engine_second.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/automap.h"
#include "hud/hud_effects.h"
#include "hud/hud_lower.h"
#include "hud/hud_pdd.h"
#include "input/input.h"
#include "input/inventory.h"
#include "menu/menu.h"
#include "render/video_sink.h"
#include "scene/scene.h"
#include "world/world.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

#define W 320
#define H 240
static uint8_t g_picture[W * H];
static int     g_presents, g_rows, g_touch, g_x, g_y, g_asked, g_full, g_height = H;
static double  g_now = 100.0;

/* The console's own keyboard: while it is up nothing may be drawn. */
static int  g_away, g_opened, g_written, g_unseen, g_asks;      /* g_written: what Done says next */
static char g_board[80];
int  __wrap_PAL_Input_KeyboardOpen(const char *hint, size_t most) { CHECK(!g_away && hint[0] != '\0' && most == 64u); g_opened++; g_away = 1; return 1; }
int  __wrap_PAL_Input_KeyboardDone(char *text, size_t cap)
{
    const int k = g_written;

    if (!g_away || k == 0) return 0;
    if (k > 0) snprintf(text, cap, "%s", g_board);
    g_away = g_written = 0;
    return k;
}
int  __wrap_PAL_Video_Away(void) { return g_away; }
void __real_PAL_Video_Update(void);
void __wrap_PAL_Video_Update(void) { g_unseen += g_away; __real_PAL_Video_Update(); }
pal_result __real_PAL_Video_GetFramebuffer(uint8_t **p, int *stride, int *h);
pal_result __wrap_PAL_Video_GetFramebuffer(uint8_t **p, int *stride, int *h) { g_asks += g_away; return __real_PAL_Video_GetFramebuffer(p, stride, h); }

pal_result __real_PAL_FS_Flush(pal_file f);
int        __wrap_PAL_Video_SecondScreen(int *w, int *h) { g_asked++; *w = W; *h = g_height; return 1; }
/* The screen: it gets the rows it is told of, and the others must be as it has them. */
pal_result __wrap_PAL_Video_PresentSecond(const uint8_t *p, int w, int h, int from, int to)
{
    CHECK(w == W && h == H && from >= 0 && from < to && to <= H && !g_away);
    memcpy(g_picture + from * W, p + from * W, (size_t)(to - from) * W);
    CHECK(memcmp(g_picture, p, sizeof g_picture) == 0);
    g_presents++;
    g_rows += to - from;
    return PAL_OK;
}
int        __wrap_PAL_Input_Touch(int *x, int *y) { if (g_touch) { *x = g_x; *y = g_y; } return g_touch; }
int        __wrap_PAL_Input_Gamepad(int i, float a[6], unsigned *b)
{ if (i != 0) return 0; if (a != NULL) { memset(a, 0, 6 * sizeof *a); a[0] = 1.0f; } if (b != NULL) *b = 0; return 2; }
double     __wrap_PAL_Time_Seconds(void) { return g_now; }
pal_result __wrap_PAL_FS_Flush(pal_file f) { return g_full ? PAL_ERROR : __real_PAL_FS_Flush(f); }

static int g_ended;
EngineLevelState __real_EngineLevel_State(void);
EngineLevelState __wrap_EngineLevel_State(void) { return g_ended ? ENGINE_LEVEL_ENDED : __real_EngineLevel_State(); }

static int g_movie;
int __real_Engine_FlicFrame(double step);
int __wrap_Engine_FlicFrame(double step) { return g_movie ? 1 : __real_Engine_FlicFrame(step); }

static pal_mouse_fn g_mouse;
void __real_PAL_Input_SetMouseHandler(pal_mouse_fn fn);
void __wrap_PAL_Input_SetMouseHandler(pal_mouse_fn fn) { g_mouse = fn; __real_PAL_Input_SetMouseHandler(fn); }

/* One frame, as the console does it: the pump reports a drag, then the frame draws. */
static void frame(void) { g_now += 0.05; Engine_Frame(); }
static void press(int x, int y) { g_touch = 1; g_x = x; g_y = y; frame(); }
static void drag(int dx) { g_x += dx; g_mouse(dx, 0, 0); frame(); }
static void lift(void) { g_touch = 0; frame(); }
static float yaw(void)
{ return Entity_GetFloat(Entity_At(Engine_EntityPool(), Engine_FindPlayerSlot()), ENTITY_O_YAW / 4u); }
static uint32_t rows(int from, int to)
{
    uint32_t h = 2166136261u;
    size_t   i;
    for (i = (size_t)from * W; i < (size_t)to * W; i++) h = (h ^ g_picture[i]) * 16777619u;
    return h;
}
static uint32_t page(void) { return rows(LOWER_TOP, LOWER_BOTTOM - 2); }
static void still(int n) { while (n-- > 0) frame(); }
static void touch(int x, int y) { press(x, y); lift(); still(3); }
static int  lit(int button) { return g_picture[(LOWER_BAR + 9) * W + button * 80 + 20] == 232; }

enum { B_MAP = 40, B_WEAPONS = 120, B_ITEMS = 200, B_DATA = 280, B_ROW = 225, TAB_L = 20, TAB_R = 300 };
#define TAB(i) (LOWER_TOP + 44 + 20 * (i) + 10)

/* The first screen has the game alone, also under the menu and with something to say. */
static void test_top(void)
{
    static uint8_t a[W * 200];
    uint8_t       *fb;
    int            stride, h, i, n;

    still(2);
    CHECK(PAL_Video_GetFramebuffer(&fb, &stride, &h) == PAL_OK && stride == W && h == 200);
    memcpy(a, fb, sizeof a);
    EnginePlayers_Pdd()->openSection = PDD_WEAPON;
    CHECK(Engine_DrawPdd(a, W, 200, 135, 0.0f) > 0);
    EnginePlayers_Pdd()->openSection = -1;
    for (i = n = 0; i < W * 135; i++) n += a[i] != fb[i];
    CHECK(n > W * 135 / 4);
    for (i = n = 0; i < 38; i++)                        /* where the gauges are on one screen */
        n += memcmp(fb + i * W, g_picture + i * W, 60) == 0;
    CHECK(n < 4);

    still(400);                                         /* everybody stands */
    CHECK(PAL_Video_GetFramebuffer(&fb, &stride, &h) == PAL_OK);
    Menu_Open(); still(2);
    CHECK(PAL_Video_GetFramebuffer(&fb, &stride, &h) == PAL_OK);
    memcpy(a, fb, sizeof a);
    for (i = n = 0; i < W * 200; i++) n += fb[i] != 0;
    CHECK(n > W * 150);                                 /* the world stays behind the menu, here without a chip */
    touch(160, 20 + 54 + 4 * 20 + 8);
    CHECK(strcmp(Menu_Title(), "OPTIONS") == 0);
    Hud_Effects_PushCenterprint("One", 9.0f, 0xfe);
    still(2);
    CHECK(PAL_Video_GetFramebuffer(&fb, &stride, &h) == PAL_OK && memcmp(a, fb, sizeof a) == 0);
    Menu_Close();
    still(400);
}

static void test_pages(void)
{
    uint32_t map, weapons, items, far;
    int      i;

    still(60);                                          /* the map is made meanwhile */
    CHECK(g_asked == 1 && lit(0) && !lit(1) && !lit(2) && !lit(3));
    map = page();
    touch(B_WEAPONS, B_ROW); weapons = page(); CHECK(lit(1) && !lit(0) && weapons != map);
    touch(B_ITEMS, B_ROW);   items = page();   CHECK(lit(2) && items != weapons);
    touch(B_MAP, B_ROW);     CHECK(lit(0) && page() == map);
    touch(20, 20);           CHECK(lit(1) && page() == weapons);        /* the weapon's corner */
    touch(300, 20);          CHECK(lit(2) && page() == items);
    touch(B_MAP, B_ROW);
    touch(295, 185); far = page(); CHECK(far != map);   /* the map's key: farther, nearer */
    touch(295, 185); CHECK(page() == map);
    Console_StuffCmd("sb_toggle1", 0); still(4); CHECK(lit(1));
    Console_StuffCmd("sb_toggle1", 0); still(4); CHECK(lit(0));
    Console_StuffCmd("sb_toggle2", 0); still(4); CHECK(lit(2));
    touch(B_MAP, B_ROW);
    /* The message goes, then nothing is given to the screen while nothing happens. */
    still(400);
    g_presents = 0;
    for (i = 0; i < 100; i++) frame();
    CHECK(g_presents == 0);
}

static int in_hand(int weapon)
{ const NetStatState *s = Engine_StatState(); return weapon ? s->currentWeaponIndex : s->currentItemIndex; }

static void test_carried(void)
{
    const NetStatState *s = Engine_StatState();
    Entity             *me = Entity_At(Engine_EntityPool(), Engine_FindPlayerSlot());
    const int           guns = s->weaponCount;
    uint32_t            gauges;
    float               before = yaw();
    int                 i, health;

    CHECK(guns >= 2);
    touch(B_WEAPONS, B_ROW);
    for (i = guns - 1; i >= 0; i--) {
        const int was = in_hand(1);

        gauges = rows(0, LOWER_TOP);
        press(20 + i % 3 * 100, 50 + i / 3 * 40);
        drag(30);                                       /* a finger on a field turns nobody */
        lift(); still(3);
        CHECK(in_hand(1) == i);
        CHECK(was == i || rows(0, LOWER_TOP) != gauges);
    }
    touch(250, 170);                                    /* an empty place */
    CHECK(in_hand(1) == 0 && yaw() == before);
    /* The medkit: it is in hand already, so a touch uses it. */
    touch(B_ITEMS, B_ROW);
    CHECK(s->itemCount_used >= 1 && in_hand(0) == 0);
    health = Entity_Health(me) - 200;
    Entity_SetHealth(me, health);
    still(2);
    i = s->itemListCount[0];
    touch(20, 50); still(20);
    CHECK((s->itemListCount[0] < i || s->itemCount_used == 0) && Entity_Health(me) > health);
    touch(B_MAP, B_ROW);
}

/* More kinds than fields: the last field leads on, and round. */
static void test_more(void)
{
    static uint8_t fb[W * H];
    NetStatState   s;
    LowerInput     in;
    int            i, x, y, seen = 0;

    memset(&in, 0, sizeof in);
    NetStat_Init(&s);
    in.stat = &s;
    s.itemMask = 0xfffu;
    NetStat_Rebuild(&s);
    CHECK(Lower_FieldAt(&in, LOWER_ITEMS, 250, 170) == 11 && Lower_More(&in, LOWER_ITEMS) == 0);
    s.itemMask = 0x3ffffffu;                            /* 26 */
    NetStat_Rebuild(&s);
    for (i = 0; i < 3; i++) {
        CHECK(in.first == i * 11);
        for (y = LOWER_TOP + 4; y < LOWER_BOTTOM; y += 40)
            for (x = 20; x < W; x += 100) {
                const int f = Lower_FieldAt(&in, LOWER_ITEMS, x, y);
                if (f != LOWER_MORE && f >= 0) CHECK(f == seen++);
            }
        CHECK(Lower_FieldAt(&in, LOWER_ITEMS, 250, 170) == LOWER_MORE);
        in.first = Lower_More(&in, LOWER_ITEMS);
    }
    CHECK(seen == 26 && in.first == 0);
    Lower_DrawPage(fb, &in, LOWER_ITEMS);               /* without art: frames alone, no crash */
    in.stat = NULL;
    CHECK(Lower_FieldAt(&in, LOWER_WEAPONS, 20, 50) == -1);
    Lower_DrawPage(fb, &in, LOWER_WEAPONS);
    Lower_DrawGauges(fb, &in, 0);
    Lower_DrawCase(fb, &in, LOWER_MAP);
    for (i = -30; i < 360; i += 7) Lower_DrawArrow(fb, i, i, (float)i);
}

static void test_data(void)
{
    uint32_t map, weapon, link, again;
    float    before;
    int      i;

    EnginePlayers_Pdd()->openSection = PDD_WEAPON;      /* a script opens a page at once */
    still(4);
    CHECK(lit(3) && EnginePlayers_Pdd()->openSection == -1);
    weapon = page();
    touch(TAB_L, TAB(0)); CHECK(page() == weapon);      /* its own tab: nothing new */
    touch(TAB_R, TAB(0)); map = page();  CHECK(map != weapon);
    touch(TAB_R, TAB(1)); link = page(); CHECK(link != map && link != weapon);
    touch(40, 185);  CHECK(page() != link);             /* "Previous": another line is lit */
    touch(120, 185); CHECK(page() == link);
    for (i = 0; i < 7; i++) {
        touch(TAB_L, TAB(0)); CHECK(page() == weapon);
        touch(TAB_R, TAB(0)); CHECK(page() == map);
    }

    /* Every area map has a sheet of its own, and none is one of the buttons' (they share the store of sheets). */
    {
        EnginePddSection *maps = &EnginePlayers_Pdd()->maps;
        const EnginePddSection was = *maps;
        uint32_t       seen[23], buttons = rows(LOWER_BAR, H);
        int            k;

        for (i = 0; i < 23; i++) {
            maps->count = 1;
            maps->current = 0;
            maps->page[0] = i;
            still(45);
            seen[i] = page();
            for (k = 0; k < i; k++) CHECK(seen[k] != seen[i]);
            touch(TAB_L, TAB(0)); touch(TAB_R, TAB(0));
            CHECK(rows(LOWER_BAR, H) == buttons);
        }
        *maps = was;
        still(45);
        CHECK(page() == map);
    }
    /* Beside the two keys there is nothing to press: it turns. */
    before = yaw();
    press(290, 185); drag(9); lift();
    CHECK(yaw() != before);

    /* A drag that began on a tab turns nobody, one from the middle does, also over the tabs. */
    before = yaw();
    press(TAB_L, TAB(0));
    drag(9); drag(40); drag(60);
    CHECK(yaw() == before);
    lift();
    press(160, 100);
    drag(7);
    CHECK(yaw() != before);
    drag(130);
    before = yaw();
    drag(5);
    CHECK(yaw() != before);
    lift();
    touch(TAB_R, TAB(0));

    /* A finger that ends a movie presses nothing when the game is back. */
    g_touch = 1; g_x = TAB_L; g_y = TAB(0);
    g_movie = 1;
    still(3);
    for (i = 0; i < W * H; i++) if (g_picture[i] != 0) break;
    CHECK(i == W * H);                                  /* and it is dark meanwhile */
    g_movie = 0;
    before = yaw();
    drag(9);                                            /* already in the first frame */
    CHECK(yaw() == before);
    frame(); drag(5);
    CHECK(page() == map && yaw() == before);
    lift();
    touch(TAB_L, TAB(0));
    CHECK(page() == weapon);                            /* the next press does */

    /* The message log is a page like the others: a new line shows up in two seconds. */
    touch(TAB_R, TAB(2));
    again = page();
    Hud_Effects_PushChat("a line of the log", 0);
    still(45);
    CHECK(page() != again);
    touch(B_MAP, B_ROW);
}

#define ITEM(i) (20 + 54 + 20 * (i) + 8)
static void test_menu(void)
{
    const uint32_t before = page();
    float          volume, turned = yaw();

    Menu_Open(); still(3);
    CHECK(page() != before && Menu_OnMain());
    touch(160, ITEM(4)); CHECK(strcmp(Menu_Title(), "OPTIONS") == 0);
    touch(160, ITEM(1)); CHECK(strcmp(Menu_Title(), "AUDIO") == 0);
    volume = Menu_ItemValue(1);
    touch(60, ITEM(1));  CHECK(Menu_Selected() == 1 && Menu_ItemValue(1) < volume);     /* the left half: less */
    touch(260, ITEM(1)); CHECK(Menu_ItemValue(1) == volume);
    touch(20, 10); CHECK(strcmp(Menu_Title(), "OPTIONS") == 0);
    touch(20, 10); CHECK(Menu_OnMain());
    touch(20, 10); CHECK(!Menu_IsOpen());               /* back to the game */
    still(6);
    CHECK(page() == before && yaw() == turned && lit(0));
    Menu_Open(); Menu_Select(5); Menu_Activate(); still(3);     /* the credits have no items */
    touch(160, 200); touch(160, 60); CHECK(strcmp(Menu_Title(), "CREDITS") == 0);
    CHECK(Menu_ItemAt(200, 100) == -1);
    touch(20, 10); CHECK(Menu_OnMain());
    CHECK(Menu_ItemAt(200, 189) == 6 && Menu_ItemAt(200, 190) == -1 && Menu_ItemAt(200, 53) == -1);    /* not "Quit" below it */
    Menu_Close();
}

/* Which section the PDD shows: its right column of tabs, which does not blink. */
static uint32_t tabs(void)
{
    uint32_t h = 0u;
    int      x, y;
    for (y = LOWER_TOP + 44; y < LOWER_TOP + 124; y++)
        for (x = 268; x < W; x++) h = h * 31u + g_picture[y * W + x];
    return h;
}

/* The row between the gauges that is lit from end to end, or -1; none of its letters reaches the gauges. */
static int lit_row(void)
{
    int x, y, n;

    for (y = 0; y < LOWER_TOP; y++) {
        for (x = 68, n = 0; x < 258; x++) n += g_picture[y * W + x] == 232;
        if (n == 190)
            return y;
    }
    return -1;
}

/* Five places, one of them with the longest name: 31 letters, of which the game's own lines hold 21. */
static void test_names(void)
{
    static const int offer[5] = { 2, 3, 13, 12, 8 };
    const int       *levels;
    int              i, x, y, selected, top = -1, right = 0;

    EngineLevel_OfferChoice(offer, 5);
    for (i = 0; i < 5; i++) {                           /* all of them, whichever is chosen at first */
        int row;

        still(6);
        row = lit_row();
        CHECK(EngineLevel_Choices(&levels, &selected) == 5 && row >= 0 && row + 7 <= LOWER_TOP - 2);
        top = i == 0 ? row - selected * 7 : top;
        CHECK(row == top + selected * 7);
        if (levels[selected] == 8)
            for (y = row; y < row + 7; y++)
                for (x = 68; x < 258; x++)
                    if (g_picture[y * W + x] != 232 && x > right) right = x;
        touch(40, 185);                                 /* "Previous" */
    }
    CHECK(right >= 163 + 31 * 3 - 6 && right < 258);    /* its last letter is there */
    EngineLevel_Cancel();
    still(6);
    CHECK(lit_row() == -1);
}

static void test_exit(void)
{
    static const int offer[2] = { 2, 3 };
    const int       *levels;
    int              selected = -1, first, n;
    uint32_t         a, t;

    EngineLevel_OfferChoice(offer, 2);
    still(3);
    CHECK(EngineLevel_Choices(&levels, &first) == 2 && lit(3));
    Console_StuffCmd("sb_toggle1", 0); still(4); CHECK(lit(3));
    a = page();
    touch(B_MAP, B_ROW); CHECK(lit(3));                 /* one has to choose */
    t = tabs();
    EnginePlayers_Pdd()->openSection = PDD_LINK; still(6);       /* and no script takes the choice away */
    CHECK(tabs() == t && EnginePlayers_Pdd()->openSection == -1);
    touch(120, 185); still(6);
    CHECK(EngineLevel_Choices(&levels, &selected) == 2 && selected != first && page() != a);
    touch(290, 185); still(3);                          /* "Stay" */
    CHECK(EngineLevel_Choices(&levels, &selected) == 0);
    EngineLevel_OfferGoto("PRISON"); still(6);          /* one way out: the same page, "Travel" and "Stay" */
    CHECK(EngineLevel_Choices(&levels, &selected) == 1 && lit(3));
    {                                                   /* on the first screen, too, and there it blinks */
        static uint8_t a[W * 200];
        uint8_t       *fb;
        int            stride, h, i, y, same = 0, other = 0;

        CHECK(PAL_Video_GetFramebuffer(&fb, &stride, &h) == PAL_OK);
        memcpy(a, fb, sizeof a);
        for (i = 0; i < 70; i++) {
            still(1);
            CHECK(PAL_Video_GetFramebuffer(&fb, &stride, &h) == PAL_OK);
            for (y = 180; y < 190 && memcmp(a + y * W, fb + y * W, W) == 0; y++) {}
            *(y == 190 ? &same : &other) += 1;
        }
        CHECK(same > 10 && other > 10);
    }
    for (n = 0; n < 600 && EngineLevel_AskedFor() < 0.6; n++) still(1);
    Engine_HandleKey(PAL_KEY_SPACE, 1); Engine_HandleKey(PAL_KEY_SPACE, 0);
    CHECK(Input_TakeMenuAction() == INPUT_MENU_BACK);   /* the console's B, A and START */
    Engine_HandleKey(PAL_KEY_LCTRL, 1); Engine_HandleKey(PAL_KEY_LCTRL, 0);
    CHECK(Input_TakeMenuAction() == INPUT_MENU_ACTIVATE);
    Engine_HandleKey(PAL_KEY_ESCAPE, 1); Engine_HandleKey(PAL_KEY_ESCAPE, 0);
    CHECK(Input_TakeMenuAction() == INPUT_MENU_ACTIVATE);
    touch(290, 185); still(3);
    CHECK(!EngineLevel_Choosing());
    test_names();
    CHECK(lit(0));                                      /* and the page from before is back */
}

/* The map as the game's picture lies: a room's outline is where the world has it, whatever is up. */
static void test_map(void)
{
    static uint8_t a[W * H], b[W * H];
    const float    none[3] = { 0.0f, 0.0f, 0.0f };
    AutomapView    v = { 9, 38, 311, 198, 160, 136, { 100.0f, 50.0f }, 0.0f, 0 };
    Entity        *me = Entity_At(Engine_EntityPool(), Engine_FindPlayerSlot());
    float          o[3];
    int            x, y, n, all, far;

    Entity_GetOrigin(me, o);
    v.at[0] = o[0];
    v.at[1] = o[1];
    for (far = 0; far < 2; far++) {
        v.far = far;
        v.up = 1.5707963f; Automap_Draw(a, W, &v);      /* north up, and east up: turned by a quarter */
        v.up = 0.0f;       Automap_Draw(b, W, &v);
        for (y = -55, n = all = 0; y <= 55; y++)
            for (x = -55; x <= 55; x++) {
                /* (x right, y down) of the first is (y right, -x down) of the second */
                const int p = a[(136 + y) * W + 160 + x], q = b[(136 - x) * W + 160 + y];
                all += p >= 131;
                n += p >= 131 && (q >= 131 || b[(136 - x) * W + 161 + y] >= 131 || b[(135 - x) * W + 160 + y] >= 131 ||
                                  b[(137 - x) * W + 160 + y] >= 131 || b[(136 - x) * W + 159 + y] >= 131);
            }
        CHECK(all > 400 && n > all * 95 / 100);
        CHECK(a[136 * W + 160] >= 131);                 /* the player stands on something */
    }
    v.at[0] = 4.0e6f; Automap_Draw(a, W, &v);           /* put far away: the grid, until there is another sheet */
    for (n = 9, all = 0; n < 311; n++) all += a[100 * W + n] != 1 && a[100 * W + n] != 130;
    CHECK(all == 0);
    v.far = 0;
    Automap_Forget();
    CHECK(Automap_Step(NULL, 0u, none) == 0);
    for (n = 0; n < 40; n++) {                          /* with nothing known the grid, and only in its place */
        v.up = (float)n * 0.37f;
        v.at[0] = (float)(n * 997 % 9000 - 4500) * 9.0f;
        v.at[1] = (float)(n * 577 % 9000 - 4500) * 9.0f;
        memset(a, 77, sizeof a);
        Automap_Draw(a, W, &v);
        for (y = 0, all = 0; y < H; y++)
            for (x = 0; x < W; x++)
                all += (x < 9 || x >= 311 || y < 38 || y >= 198) ? a[y * W + x] != 77 : a[y * W + x] != 1 && a[y * W + x] != 130;
        CHECK(all == 0);
    }
    still(60);                                          /* and the game makes it again */
    CHECK(memchr(g_picture + 100 * W + 9, 135, 302) != NULL);
}

/* A game with others: hosted by touch, a fifth button for the scores, and the scores at its end. */
static void test_net(void)
{
    const char *why = "";
    uint32_t    map;

    Menu_Open(); still(3);
    touch(160, ITEM(1)); CHECK(strcmp(Menu_Title(), "MULTIPLAYER") == 0);
    touch(160, ITEM(0)); CHECK(strcmp(Menu_Title(), "HOST GAME") == 0);
    touch(260, ITEM(5)); CHECK(Menu_ItemValue(5) == 3.0f && Console_GetFloat("host_bots", 0.0f) == 3.0f);
    touch(60, ITEM(5));  CHECK(Menu_ItemValue(5) == 2.0f);
    touch(260, ITEM(1)); CHECK(Menu_ItemValue(1) == 2.0f && Console_GetFloat("host_game", 0.0f) == 2.0f);
    touch(60, ITEM(1));  CHECK(Menu_ItemValue(1) == 1.0f);
    Menu_Tell("The game is full", 0, 0); still(3);
    touch(160, 170); CHECK(strcmp(Menu_Title(), "JOIN GAME") == 0);
    Menu_Close();

    Console_StuffCmd("hostmap KAW3 1", 0); still(4);
    CHECK(EngineLevel_NetGame() == 1 && EnginePlayers_Join("Ann", 0, 0, &why) == 1);
    touch(20, B_ROW); still(6);
    map = page();
    touch(290, B_ROW); still(3);
    CHECK(page() != map && g_picture[(LOWER_BAR + 9) * W + 4 * 64 + 20] == 232);
    {
        const uint32_t scores = page();

        EnginePlayers_Table()->p[1].score = 5; still(3);
        CHECK(page() != scores);
    }
    Console_StuffCmd("showscore", 0); still(6);         /* the key turns back to the map */
    CHECK(lit(0));
    Console_StuffCmd("rule_timelimit 0.001", 0); still(4);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_ENDED && g_picture[(LOWER_BAR + 9) * W + 4 * 64 + 20] == 232);
    EnginePlayers_LeaveAll();
    EngineLevel_LeaveGame(1);
    EngineLevel_NewGame(); still(8);
    CHECK(EngineLevel_NetGame() == 0 && lit(0));        /* four again, and the scores are gone */
    g_ended = 1; frame();                               /* an end in a game for one turns no page, not for one picture */
    CHECK(lit(0));
    frame(); CHECK(lit(0));
    g_ended = 0; still(3); CHECK(lit(0));
}

/* The key for talking, and a game that goes on while the console's keyboard has the screens. */
static void test_chat(void)
{
    const char    *why = "";
    static uint8_t rest[W * H];
    NetMsgSay      m;
    uint32_t       before, talk;
    float          clock;
    int            i, n, lines;

    touch(30, 180); CHECK(g_opened == 0);               /* alone there is none */
    Console_StuffCmd("hostmap KAW3 1", 0); still(4);
    CHECK(EnginePlayers_Join("Ann", 0, 0, &why) == 1);
    snprintf(EnginePlayers_Table()->p[0].name, sizeof EnginePlayers_Table()->p[0].name, "Hal");
    touch(20, B_ROW); touch(30, 180); CHECK(g_opened == 0);     /* nor before the game is open to others */
    before = page();
    NetG.role = NETROLE_HOST;
    CHECK(NetHost_Open() == 1);
    NetG.open = 1;
    still(4);
    CHECK(page() != before && g_picture[180 * W + 14] == 232);  /* it is there now, and lit */
    memcpy(rest, g_picture, sizeof rest);
    touch(290, B_ROW);
    for (i = n = 0; i < 20; i++) n += memcmp(rest + (172 + i) * W + 10, g_picture + (172 + i) * W + 10, 37) == 0;
    CHECK(n == 20);                                     /* on the scores' page it is the same key in the same place */

    /* It is pressed there. The game goes on, without a picture and without the finger. */
    press(30, 180);
    CHECK(g_opened == 0);                               /* never while a picture is being made */
    lift();
    CHECK(g_opened == 1 && g_away);
    clock = World_Time(Engine_World());
    g_presents = g_unseen = g_asks = 0;
    g_touch = 1; g_x = 200; g_y = B_ROW;
    for (i = 0; i < 50; i++) frame();
    g_touch = 0;
    CHECK(g_presents == 0 && g_unseen == 50 && g_asks == 0 && World_Time(Engine_World()) > clock + 2.0f);
    lines = Hud_Effects_AltCount();
    strcpy(g_board, "see you \xc3\xa4t the ; quit"); g_written = 1;
    frame();
    CHECK(!g_away && Hud_Effects_AltCount() == lines + 2);
    { char line[HUD_ALT_CHUNK + 1]; (void)Hud_Effects_AltWindowLine(Hud_Effects_AltWindowNext() - 2, line, (int)sizeof line); CHECK(strcmp(line, "Hal: see you t the ;") == 0); }
    still(3);
    CHECK(g_presents > 0 && !Engine_QuitRequested() && g_picture[(LOWER_BAR + 9) * W + 4 * 64 + 20] == 232);      /* still the scores: the finger pressed nothing */

    /* Given up: nothing is said. And a movie or the menu that comes meanwhile waits and draws nothing. */
    touch(30, 180); CHECK(g_opened == 2 && g_away);
    g_movie = 1; g_presents = g_asks = 0;
    still(5); CHECK(g_presents == 0 && g_asks == 0);
    g_movie = 0;
    Menu_Open(); still(5); CHECK(g_presents == 0 && g_asks == 0);
    Menu_Close();
    lines = Hud_Effects_AltCount();
    g_written = -1; still(3);
    CHECK(!g_away && Hud_Effects_AltCount() == lines && g_opened == 2);

    /* The Talk page: the lines, and its own key; a new line is there soon. */
    touch(224, B_ROW); touch(TAB_R, TAB(3)); talk = page();
    memset(&m, 0, sizeof m); strcpy(m.text, "over here");
    NetHost_Say(1, &m); still(8);
    CHECK(page() != talk);
    touch(120, 185); CHECK(g_opened == 2);
    touch(40, 185);  CHECK(g_opened == 3 && g_away);
    /* The game is over while he writes: what he has written is for nobody, and the menu is there. */
    NetG.open = 0; NetHost_Close(); NetG.role = NETROLE_NONE;
    EnginePlayers_LeaveAll();
    EngineLevel_LeaveGame(0);
    lines = Hud_Effects_AltCount();
    still(5); CHECK(g_away && Menu_IsOpen());
    g_written = 1; still(3);
    CHECK(!g_away && Hud_Effects_AltCount() == lines);
    Menu_Close();
    EngineLevel_NewGame(); still(8);
    touch(B_DATA, B_ROW); touch(TAB_R, TAB(3)); talk = page();  /* alone: "Chat Not Available", and no key */
    touch(40, 185); CHECK(g_opened == 3 && page() == talk);
    touch(TAB_R, TAB(0)); touch(B_MAP, B_ROW);
}

static void test_screen(void)
{
    Engine_SetFixedStep(0.05);
    test_pages();
    test_top();
    test_data();
    test_menu();
    test_carried();
    test_more();
    test_exit();
    test_map();
    test_net();
    test_chat();
    CHECK(g_asked == 1);
    /* Ended and begun again, as with another start of the engine. */
    Engine_SecondFree();
    still(60);
    CHECK(g_asked == 2 && lit(0));
}

/* The stick arrives as keys: JOYSTICK, even from an old settings file, adds nothing to it. */
static void test_pad(void)
{
    int   i;
    float a;

    Console_StuffCmd("JOYSTICK 1", 0);
    for (i = 0; i < 5; i++) frame();
    a = yaw();
    for (i = 0; i < 20; i++) frame();
    CHECK(Console_GetFloat("JOYSTICK", 0.0f) == 1.0f);
    CHECK(yaw() == a);
    Menu_Open();
    Menu_Select(4); Menu_Activate(); Menu_Activate();   /* Options, Controls */
    CHECK(strcmp(Menu_ItemName(1), "Joystick") == 0 && Menu_ItemGreyed(1) && Menu_ItemGreyed(2) &&
          Menu_ItemGreyed(3) && !Menu_ItemGreyed(4) && !Menu_ItemGreyed(0) && !Menu_ItemGreyed(5));
    Menu_Close();
}

static long size_of(const char *name)
{
    FILE *f = fopen(name, "rb");
    long  n = -1;
    if (f != NULL) { fseek(f, 0, SEEK_END); n = ftell(f); fclose(f); }
    return n;
}

/* The card is full, which shows only when the buffer goes out: the old settings stay. */
static void test_full(void)
{
    long n = 0;

    CHECK(Userdef_Save() == 1 && (n = size_of(USERDEF_FILE)) > 0);
    Console_StuffCmd("GAMMA 0.25", 0);
    g_full = 1;
    CHECK(Userdef_Save() == 0 && size_of(USERDEF_FILE) == n && size_of(USERDEF_FOLDER "/settings.tmp") < 0);
    g_full = 0;
    CHECK(Userdef_Save() == 1 && size_of(USERDEF_FILE) == n + 1);    /* 0.8 -> 0.25 */
}

int main(int argc, char **argv)
{
    char *args[] = { "t", "--vpk", argc > 2 ? argv[1] : "", "--vpk", argc > 2 ? argv[2] : "",
                     "--map", "MAPS\\COMPANY.VBM", NULL };

    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    if (argc > 3)
        g_height = 0;                                   /* a screen without a size is none */
    if (Config_Load(7, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    (void)Engine_SpawnWorldEntities();
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    if (g_height > 0) {
        test_screen();
        test_pad();
        test_full();
    } else {
        Engine_SetFixedStep(0.05);
        frame(); frame();
        CHECK(g_asked == 1 && g_presents == 0);
    }
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    (void)remove(USERDEF_FILE);
    printf("engine_second_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
