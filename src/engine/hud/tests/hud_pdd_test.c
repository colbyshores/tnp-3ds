/* hud_pdd_test.c — PDD layout, text wrapping and keys, with stubbed art and text.
 *
 * cc -std=c11 -Wall -Wextra -I.. -I../.. -I../../resource -I../../zone -I../../map -I../../../pal hud_pdd_test.c \
 *    ../hud_pdd.c ../../world/world_players.c -lm -o hud_pdd_test
 *
 * Every sheet frame is one pixel that names it, so a pixel's value says which art was put
 * there. A guard band behind the buffer catches writes outside it.
 *
 * Provenance: original.
 */
#include "hud_pdd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hud_effects.h"
#include "pal.h"
#include "render/sprite/sprite.h"
#include "resource/resource.h"

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    failures += !ok;
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
}

/* ---- stubs ---- */
static Hud_ChatLine g_chat;
static int g_scroll;
int Hud_Effects_ChatWindowCount(void) { return 1; }
const Hud_ChatLine *Hud_Effects_ChatWindowLine(int i) { (void)i; return &g_chat; }
static int g_talk;                      /* so many lines have been said; the next one goes behind them */
int Hud_Effects_AltWindowCount(void) { return HUD_ALT_DISPLAY_SLOTS; }
int Hud_Effects_AltWindowNext(void) { return g_talk; }
int Hud_Effects_AltWindowLine(int i, char *out, int n) { snprintf(out, (size_t)n, "%s", i <= g_talk ? "abcdefghijklmnopqrstuvwxyzabcde" : ""); return 1; }
int Hud_Effects_ChatScroll(int vk) { g_scroll = vk; return 1; }
void *PAL_Mem_Alloc(size_t n) { return calloc(1, n); }
void  PAL_Mem_Free(void *p) { free(p); }
void  Resource_Free(void *p) { free(p); }
resource_result Resource_LoadFile(const char *path, void **out, size_t *n)
{
    const char *t = strstr(path, "PDDLINK") ? "; comment 5 \"no\"\n1\t\"alpha beta\"\r\n2 \"two\"\n"
                                              "101 \"First\"\n102 \"Second\"\n999 \"no\"\n7 \"cut"
                                            : "1 \"A\"\n5 \"Map\"\n";
    *n = strlen(t);
    *out = malloc(*n);
    memcpy(*out, t, *n);
    return RESOURCE_OK;
}
int Hud_ResolveIconFrame(const struct PcodeObject *s, const char *service, int key, Hud_IconFrame *out)
{
    (void)s; (void)service;
    memset(out, 0, sizeof *out);
    out->valid = 1;
    out->sfdFrameIndex = key;
    return 1;
}
static uint8_t g_px[256];
static int provide(void *user, const Hud_IconFrame *f, Hud_Glyph *out)
{
    int s = f->sheet - (SPRITE_SHEET_EXTRA + 16), v;

    (void)user;
    if (s >= 8 && f->sfdFrameIndex > 0)     /* most maps have a single frame */
        return 1;
    if (f->sheet == 0)                      /* a dossier picture */
        v = 0xf0;
    else if (s >= 5 && s < 8)               /* a letter: its font */
        v = 0x50 + s;
    else
        v = s * 8 + f->sfdFrameIndex + 1;
    memset(out, 0, sizeof *out);
    g_px[v & 255] = (uint8_t)v;
    out->pixels = &g_px[v & 255];
    out->width = out->height = 1;
    return 0;
}

enum { RED = 0x55, GREEN, DULL, MAP0 = 8 * 8 + 1 };
#define GUARD 4096
static uint8_t g_buf[640 * 480 + GUARD];
static int g_w;
static int at(int x, int y) { return g_buf[y * g_w + x]; }

static int draw(int w, int h, int rows, const Hud_PddInput *in)
{
    size_t i;
    int    n;

    g_w = w;
    memset(g_buf, 0, sizeof g_buf);
    n = Hud_PddDraw(g_buf, w, h, rows, in);
    for (i = (size_t)w * (size_t)h; i < sizeof g_buf; i++)
        if (g_buf[i] != 0)
            return -1;
    for (i = (size_t)w * (size_t)rows; rows < h && i < (size_t)w * (size_t)h; i++)
        if (g_buf[i] != 0)
            return -2;
    return n;
}

int main(void)
{
    static EnginePdd     pdd;
    static NetStatState  st;
    static const int     offer[2] = { 2, 3 };
    static const int     sizes[][3] = { { 320, 200, 135 }, { 320, 240, 240 }, { 400, 240, 162 },
                                        { 160, 100, 67 }, { 1, 1, 1 }, { 640, 480, 480 } };
    Hud_PddInput in;
    int          i, s, ok;

    memset(&in, 0, sizeof in);
    in.pdd = &pdd; in.stat = &st; in.provide = provide; in.level = "COMPANY";
    pdd.maps.count = 1;
    pdd.openSection = -1;
    st.currentWeaponIndex = st.currentItemIndex = -1;

    check(draw(320, 200, 135, &in) == 0, "closed: nothing drawn");
    check(strcmp(Hud_PddText(6, 1), "alpha beta") == 0 && strcmp(Hud_PddText(6, 5), "") == 0 &&
          strcmp(Hud_PddText(6, 7), "") == 0 && strcmp(Hud_PddText(9, 1), "") == 0,
          "text table: ids, comments, a cut line, a bad table");

    check(!Hud_PddInputKey(&pdd, &st, PDD_KEY_LEFT) && !Hud_PddInputKey(&pdd, &st, PDD_KEY_BACK) &&
          !Hud_PddInputKey(&pdd, &st, PDD_KEY_NEXT), "closed: the game keeps its keys");
    check(Hud_PddInputKey(&pdd, &st, PDD_KEY_TOGGLE) && pdd.openSection == PDD_MAP, "opens on the map");
    check(draw(320, 200, 135, &in) > 0, "map drawn");
    check(at(64, 0) == MAP0, "map at the middle panel's corner (0x420480)");
    check(at(64 + 182, 17) == 4 * 8 + 4, "marker on this level's place (0x518408)");
    check(at(262 + 14, 52) == GREEN && at(262 - 2, 52) == 3 * 8 + 5, "active tab green, with its marker");
    check(at(15, 52) == DULL, "other tab dull (0x41fb60)");

    in.time = 1.5f;
    (void)draw(320, 200, 135, &in);
    check(at(64, 0) == MAP0, "a map without a second frame does not blink away");

    in.choices = offer; in.choiceCount = 2; in.choice = 1;
    in.time = 0.5f;
    (void)draw(320, 200, 135, &in);
    check(at(64 + 156, 50) == 4 * 8 + 4 && at(64 + 95, 67) == 4 * 8 + 1, "exits marked, the selected one lit");
    in.choiceCount = 0;

    Hud_PddInputKey(&pdd, &st, PDD_KEY_NEXT);
    check(pdd.openSection == PDD_LINK && draw(320, 200, 135, &in) > 0 && at(64 + 10, 5) == 0, "no links yet");
    pdd.notes.count = 2; pdd.notes.page[0] = 1; pdd.notes.page[1] = 2;
    (void)draw(320, 200, 135, &in);
    check(at(74, 5) == RED && at(80, 5) == RED && at(80, 11) == RED, "two unread titles, 6 apart");
    Hud_PddInputKey(&pdd, &st, PDD_KEY_ENTER);
    check(pdd.notes.seen[0] && !pdd.notes.seen[1], "Enter reads the note");
    (void)draw(320, 200, 135, &in);
    check(at(74, 5) == RED && at(74 + 5 * 6, 5) == 0 && at(74 + 6 * 6, 5) == RED && at(74, 11) == 0,
          "its text on one line");
    Hud_PddInputKey(&pdd, &st, PDD_KEY_BACK);
    check(pdd.openSection == PDD_LINK, "Back returns to the list");
    Hud_PddInputKey(&pdd, &st, PDD_KEY_DOWN); Hud_PddInputKey(&pdd, &st, PDD_KEY_DOWN);
    check(pdd.notes.current == 1, "selection stops at the last");
    Hud_PddInputKey(&pdd, &st, PDD_KEY_BACK);
    check(pdd.openSection == -1, "Back closes");
    Hud_PddInputKey(&pdd, &st, PDD_KEY_TOGGLE);
    check(pdd.openSection == PDD_LINK, "reopens where it was");

    st.weaponCount = 2; st.weaponList[0] = 1; st.weaponList[1] = 8; st.currentWeaponIndex = 0;
    st.stat7 = 4; st.stat6 = 0x2 | 0x80;
    pdd.openSection = PDD_WEAPON;
    (void)draw(320, 200, 135, &in);
    check(at(64, 0) == 0xf0 && at(74, 0) == RED, "weapon picture and text (0x41fd80)");
    pdd.openSection = PDD_ENEMY;
    (void)draw(320, 200, 135, &in);
    check(at(64, 0) == 0xf0, "known enemy shown");

    /* 0x420c30: what is said, and in the row behind it what is being written. */
    pdd.openSection = PDD_TALK; g_talk = 2;
    (void)draw(320, 200, 135, &in);
    check(at(69, 10) == 0 && at(69, 16) == 0, "nobody to talk to: no lines");
    in.chat = 1;
    (void)draw(320, 200, 135, &in);
    check(at(69, 10) == GREEN && at(69 + 30 * 6, 16) == GREEN && at(69, 22) == 0 && at(69, 28) == 0, "two lines, 31 letters each, from 5, 10");
    in.writing = "ab"; in.time = 0.2f;
    (void)draw(320, 200, 135, &in);
    check(at(69, 22) == RED && at(75, 22) == RED && at(81, 22) == 0, "the line that is written comes behind them");
    in.time = 0.8f;
    (void)draw(320, 200, 135, &in);
    check(at(81, 22) == RED, "its mark blinks");
    in.writing = " bcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz ";
    (void)draw(320, 200, 135, &in);
    check(at(69, 22) == RED && at(69 + 28 * 6, 22) == RED && at(69 + 29 * 6, 22) == 0 && at(69 + 30 * 6, 22) == RED && at(69 + 31 * 6, 22) == 0,
          "a long one shows its end");
    g_talk = 18;

    /* Every section, every buffer shape: nothing outside the rows given. */
    pdd.notes.count = ENGINE_PDD_PAGES_MAX; pdd.notes.current = ENGINE_PDD_PAGES_MAX - 1;
    pdd.maps.page[0] = 99999;
    for (i = 0; i < ENGINE_PDD_PAGES_MAX; i++) pdd.notes.page[i] = i * 7 - 50;
    memset(g_chat.text, 'x', sizeof g_chat.text - 1u);
    for (s = 0, ok = 1; s < PDD_SECTIONS; s++)
        for (i = 0; i < (int)(sizeof sizes / sizeof sizes[0]); i++) {
            int k;
            pdd.openSection = s;
            ok &= draw(sizes[i][0], sizes[i][1], sizes[i][2], &in) >= 0;
            for (k = 0; k <= PDD_KEY_BACK; k++) {
                pdd.openSection = s;
                (void)Hud_PddInputKey(&pdd, &st, (Hud_PddKey)k);
                ok &= draw(sizes[i][0], sizes[i][1], sizes[i][2], &in) >= 0;
            }
            st.currentWeaponIndex = -1; st.stat6 = st.stat7 = 0;
        }
    check(ok, "all sections and keys at six buffer sizes stay inside");
    in.level = ""; in.stat = NULL; in.pdd = &pdd; pdd.openSection = PDD_MAP;
    check(draw(320, 200, 135, &in) > 0, "no level, no player: still a panel");
    in.level = "COMPANY"; pdd.openSection = PDD_LINK;
    pdd.notes.count = 1; pdd.notes.current = 0; pdd.notes.page[0] = 2147483647;
    check(draw(320, 200, 135, &in) > 0, "a page number at the end of int");
    check(draw(1, 1, 40000, &in) == 0 && Hud_PddDraw(g_buf, 40000, 1, 1, &in) == 0,
          "sizes that would overflow are refused");
    Hud_PddInputKey(&pdd, &st, PDD_KEY_ENTER);
    Hud_PddInputKey(&pdd, &st, PDD_KEY_BACK); Hud_PddInputKey(&pdd, &st, PDD_KEY_ENTER);
    Hud_PddReset();                         /* another game: no note open, map first */
    pdd.notes.count = 2; pdd.notes.page[0] = 1; pdd.notes.page[1] = 2;
    (void)draw(320, 200, 135, &in);
    check(at(74, 11) == RED || at(80, 11) == RED, "reset leaves the open note");
    pdd.openSection = -1;
    Hud_PddInputKey(&pdd, &st, PDD_KEY_TOGGLE);
    check(pdd.openSection == PDD_MAP, "and the section it was on");
    Hud_PddFree();
    printf("hud_pdd: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
