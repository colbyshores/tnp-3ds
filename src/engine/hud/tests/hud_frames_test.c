/*
 * hud_frames_test.c — the pcode/SEQ HUD icon frame resolver.
 *
 * Two tiers, matching the repo's asset-optional convention (pcode `make rpc`):
 *
 *   Guard tier (always, no game data): the resolver's unavailable paths — NULL
 *   object, missing service, SEQ not loaded — and the draw bridge's placeholder
 *   fallback and clipping. These need no SCRIPTS.RPC / ANIMS.SEQ.
 *
 *   Real tier (when the harness is given a SCRIPTS.RPC path and a directory
 *   containing ANIMS.SEQ): run the actual retail Translate* services and assert
 *   the resolved `.sfd` + frame index for weapon / item / armor keys, the missing
 *   -animation path, and the glyph-provider blit. These are the frames the retail
 *   engine draws; they are read from the shipped data, never invented here.
 *
 * Provenance: original.
 */
#include "hud_frames.h"

#include "hud_icons.h"      /* HUD_ICON_PLACEHOLDER_INK */
#include "pcode/object.h"
#include "seq/seq.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *g_frames_data_dir;   /* frames_stubs.c */

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

#define FB_W 320
#define FB_H 200
#define FB_N (FB_W * FB_H)
#define GUARD 64
static uint8_t *fb_alloc(void)
{
    uint8_t *p = (uint8_t *)malloc(FB_N + GUARD);
    memset(p, 0, FB_N + GUARD);
    return p;
}
static int guard_clean(const uint8_t *raw)
{
    size_t i;
    for (i = FB_N; i < FB_N + GUARD; i++) if (raw[i] != 0) return 0;
    return 1;
}

/* ---- glyph provider used by the draw-bridge tests ---------------------- */
static uint8_t g_glyph_px[4 * 4];
static int g_provider_calls;
static int provide_glyph(void *user, const Hud_IconFrame *frame, Hud_Glyph *out)
{
    int i;
    (void)user; (void)frame;
    g_provider_calls++;
    for (i = 0; i < 16; i++) g_glyph_px[i] = 7;   /* all opaque, index 7 */
    out->pixels = g_glyph_px;
    out->width = 4;
    out->height = 4;
    out->originX = 0;
    out->originY = 0;
    return 0;
}
static int provide_fail(void *user, const Hud_IconFrame *frame, Hud_Glyph *out)
{
    (void)user; (void)frame; (void)out;
    return 1;   /* compositor could not load the .sfd frame */
}

/* ---- icon drawer (Hud_DrawIcons) over the placeholder/position paths ---- */
/*
 * With no scripts connected, Hud_DrawIcons resolves nothing, so every selected
 * icon falls to the disclosed placeholder box at its pinned overlay origin. This
 * exercises selection (weapon/armor present vs absent), the pinned positions,
 * clipping, and the connect/disconnect of the drawer seam — none of which need
 * game data.
 */
static uint8_t px(const uint8_t *fb, int x, int y) { return fb[y * FB_W + x]; }

static void draw_icons_tests(void)
{
    Hud_State st;
    uint8_t *raw;
    int n;

    printf("hud_frames: icon drawer (positions / selection / clipping)\n");

    /* Connect installs Hud_DrawIcons as Hud_Draw's drawer; disconnect clears it. */
    Hud_Icons_Connect(NULL, NULL, NULL, NULL);
    check(Hud_GetIconDrawer() == Hud_DrawIcons, "Hud_Icons_Connect installs the drawer");
    Hud_Icons_Disconnect();
    check(Hud_GetIconDrawer() == NULL, "Hud_Icons_Disconnect removes the drawer");

    /* Weapon present (weaponIndex = a bit) -> placeholder at the weapon origin (0,0). */
    memset(&st, 0, sizeof st);
    st.weaponIndex = 1; st.armorMask = 0;
    raw = fb_alloc();
    n = Hud_DrawIcons(raw, FB_W, FB_H, &st);
    check(n > 0 && px(raw, 0, 0) == HUD_ICON_PLACEHOLDER_INK,
          "weapon selected -> placeholder at weapon origin (0,0)");
    check(px(raw, HUD_ICON_ARMOR_X, HUD_ICON_ARMOR_Y) == 0,
          "no armor -> nothing at armor origin");
    check(guard_clean(raw), "weapon-only draw stays in bounds");
    free(raw);

    /* No weapon, armor owned -> placeholder at the armor origin (64,0). */
    memset(&st, 0, sizeof st);
    st.weaponIndex = -1; st.armorMask = 0x02;   /* bit 1 owned */
    raw = fb_alloc();
    Hud_DrawIcons(raw, FB_W, FB_H, &st);
    check(px(raw, 0, 0) == 0, "no weapon -> nothing at weapon origin");
    check(px(raw, HUD_ICON_ARMOR_X, HUD_ICON_ARMOR_Y) == HUD_ICON_PLACEHOLDER_INK,
          "armor owned -> placeholder at armor origin (64,0)");
    free(raw);

    /* Nothing selected -> the drawer writes nothing. */
    memset(&st, 0, sizeof st);
    st.weaponIndex = -1; st.armorMask = 0;
    raw = fb_alloc();
    n = Hud_DrawIcons(raw, FB_W, FB_H, &st);
    check(n == 0 && guard_clean(raw), "no weapon/armor/item -> drawer writes nothing");
    free(raw);

    /* NULL args are safe. */
    raw = fb_alloc();
    check(Hud_DrawIcons(NULL, FB_W, FB_H, &st) == 0, "NULL fb -> 0");
    check(Hud_DrawIcons(raw, FB_W, FB_H, NULL) == 0, "NULL state -> 0");
    check(guard_clean(raw), "NULL-arg calls write nothing");
    free(raw);

    /* Clipping: a tiny buffer forces the 16x16 placeholder past the edge. */
    {
        uint8_t small[8 * 8 + 32];
        memset(small, 0, sizeof small);
        memset(&st, 0, sizeof st);
        st.weaponIndex = 1; st.armorMask = 0;
        n = Hud_DrawIcons(small, 8, 8, &st);
        (void)n;
        {   /* guard region after the 8x8 buffer must be untouched */
            int i, clean = 1;
            for (i = 64; i < (int)sizeof small; i++) if (small[i] != 0) clean = 0;
            check(clean, "placeholder on an 8x8 buffer clips, guard clean");
        }
    }
}

/* ---- guard tier (no game data) ----------------------------------------- */
static void guard_tests(void)
{
    Hud_IconFrame fr;
    uint8_t *raw;
    int n;

    printf("hud_frames: guard tier (no game data)\n");

    check(Hud_ResolveIconFrame(NULL, HUD_ICON_SVC_WEAPON, 1, &fr) == 0 && !fr.valid,
          "NULL scripts -> unresolved");
    check(Hud_ResolveWeaponFrame(NULL, 1, &fr) == 0 && fr.state == -1,
          "weapon NULL scripts -> state -1");
    check(Hud_ResolveItemFrame(NULL, 1, NULL) == 0, "item NULL out -> 0 (no crash)");
    check(Hud_ResolveArmorFrame(NULL, 1, &fr) == 0 && fr.sfd[0] == '\0',
          "armor NULL scripts -> empty sfd");

    /* Draw bridge with no scripts: resolve fails -> placeholder box, in bounds. */
    raw = fb_alloc();
    n = Hud_DrawResolvedIcon(raw, FB_W, FB_H, 40, 40, NULL, HUD_ICON_SVC_WEAPON, 1,
                             NULL, NULL, 9);
    check(n > 0 && guard_clean(raw), "no-scripts draw writes placeholder, guard clean");
    free(raw);

    /* Provider set but resolve fails -> provider must NOT be called, placeholder. */
    g_provider_calls = 0;
    raw = fb_alloc();
    n = Hud_DrawResolvedIcon(raw, FB_W, FB_H, 40, 40, NULL, HUD_ICON_SVC_WEAPON, 1,
                             provide_glyph, NULL, 9);
    check(g_provider_calls == 0 && n > 0 && guard_clean(raw),
          "no-scripts + provider: provider skipped, placeholder drawn");
    free(raw);

    /* Clipping: placeholder near the edges must not touch the guard. */
    raw = fb_alloc();
    n = Hud_DrawResolvedIcon(raw, FB_W, FB_H, -8, -8, NULL, HUD_ICON_SVC_WEAPON, 1,
                             NULL, NULL, 9);
    check(guard_clean(raw), "placeholder at (-8,-8) clips, guard clean");
    free(raw);
    raw = fb_alloc();
    n = Hud_DrawResolvedIcon(raw, FB_W, FB_H, FB_W - 4, FB_H - 4, NULL, HUD_ICON_SVC_WEAPON, 1,
                             NULL, NULL, 9);
    check(guard_clean(raw), "placeholder at bottom-right clips, guard clean");
    free(raw);
}

/* ---- real tier (SCRIPTS.RPC + ANIMS.SEQ) ------------------------------- */
static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    long n; uint8_t *b;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { if (b) free(b); fclose(f); return NULL; }
    fclose(f); *len = (size_t)n; return b;
}

static void expect_frame(const PcodeObject *obj,
                         int (*resolve)(const struct PcodeObject *, int, Hud_IconFrame *),
                         int key, const char *want_sfd, int want_index, const char *label)
{
    Hud_IconFrame fr;
    char msg[160];
    int ok = resolve(obj, key, &fr) && fr.valid &&
             strcmp(fr.sfd, want_sfd) == 0 && fr.sfdFrameIndex == want_index;
    snprintf(msg, sizeof msg, "%s -> %s frame %d", label, want_sfd, want_index);
    check(ok, msg);
}

static void real_tests(const char *rpc_path, const char *seq_dir)
{
    size_t len = 0;
    uint8_t *blob = read_file(rpc_path, &len);
    PcodeObject *obj = NULL;
    Hud_IconFrame fr;
    uint8_t *raw;
    int n;

    printf("hud_frames: real tier (%s + %s)\n", rpc_path, seq_dir);
    if (!blob) { check(0, "read SCRIPTS.RPC"); return; }
    if (Object_Load(blob, len, &obj, NULL) != OBJECT_OK) {
        check(0, "Object_Load SCRIPTS.RPC"); free(blob); return;
    }
    g_frames_data_dir = seq_dir;
    if (Seq_Init() != SEQ_OK) {
        check(0, "Seq_Init ANIMS.SEQ"); Object_Free(obj); free(blob); return;
    }

    /* Weapon keys -> Weapon1.sfd frames (resolved through the real service). */
    expect_frame(obj, Hud_ResolveWeaponFrame, 1,  "Weapon1", 16, "weapon bit 1");
    expect_frame(obj, Hud_ResolveWeaponFrame, 2,  "Weapon1", 1,  "weapon bit 2");
    expect_frame(obj, Hud_ResolveWeaponFrame, 4,  "Weapon1", 0,  "weapon bit 4");
    expect_frame(obj, Hud_ResolveWeaponFrame, 8,  "Weapon1", 4,  "weapon bit 8");

    /* Item keys -> their own sheets. */
    expect_frame(obj, Hud_ResolveItemFrame, 2, "iMedkit", 0, "item bit 2");
    expect_frame(obj, Hud_ResolveItemFrame, 1, "Items2",  1, "item bit 1");

    /* Armor keys -> five armor sheets (mask 0 is no armor). */
    expect_frame(obj, Hud_ResolveArmorFrame, 1,  "Flakjak",  0,  "armor bit 1");
    expect_frame(obj, Hud_ResolveArmorFrame, 2,  "Bodyarm",  0,  "armor bit 2");
    expect_frame(obj, Hud_ResolveArmorFrame, 4,  "Reflctve", 0,  "armor bit 4");
    expect_frame(obj, Hud_ResolveArmorFrame, 8,  "Heatarmr", 0,  "armor bit 8");
    expect_frame(obj, Hud_ResolveArmorFrame, 16, "Nrgyarmr", 15, "armor bit 16");
    /* Key 32 is the six-entry table's mask-0 slot: the service default state
     * (138, Medkit) rather than an armor sheet. */
    check(Hud_ResolveArmorFrame(obj, 32, &fr) && strcmp(fr.sfd, "Medkit") == 0,
          "armor key 32 resolves the table default (Medkit)");

    /* Every resolved frame carries a non-empty sheet and a sane frame index. */
    check(Hud_ResolveWeaponFrame(obj, 1, &fr) && fr.sfd[0] && fr.sfdFrameIndex >= 0,
          "resolved frame has a sheet name and a non-negative index");

    /* Missing animation: a service that is not in the object resolves to nothing. */
    check(Hud_ResolveIconFrame(obj, "NoSuchTranslateService", 1, &fr) == 0 && !fr.valid,
          "missing service -> unresolved");

    /* Missing animation: with the SEQ registry gone the state cannot map to a frame. */
    Seq_Shutdown();
    check(Hud_ResolveWeaponFrame(obj, 1, &fr) == 0 && !fr.valid,
          "SEQ unloaded -> unresolved (state has no frame)");
    Seq_Init();

    /* Draw bridge: a resolved frame + a working provider blits the glyph. */
    g_provider_calls = 0;
    raw = fb_alloc();
    n = Hud_DrawResolvedIcon(raw, FB_W, FB_H, 50, 50, obj, HUD_ICON_SVC_WEAPON, 1,
                             provide_glyph, NULL, 9);
    check(g_provider_calls == 1 && n == 16 && guard_clean(raw),
          "resolved frame + provider blits 4x4 glyph (16 px), guard clean");
    free(raw);

    /* Draw bridge: provider fails -> placeholder fallback, still in bounds. */
    raw = fb_alloc();
    n = Hud_DrawResolvedIcon(raw, FB_W, FB_H, 50, 50, obj, HUD_ICON_SVC_WEAPON, 1,
                             provide_fail, NULL, 9);
    check(n > 0 && guard_clean(raw), "provider failure -> placeholder, guard clean");
    free(raw);

    /* Draw bridge clipping: a resolved glyph at a negative origin clips cleanly. */
    raw = fb_alloc();
    n = Hud_DrawResolvedIcon(raw, FB_W, FB_H, -2, -2, obj, HUD_ICON_SVC_WEAPON, 1,
                             provide_glyph, NULL, 9);
    check(n > 0 && n < 16 && guard_clean(raw), "glyph at (-2,-2) clips, guard clean");
    free(raw);

    /* Hud_DrawIcons over real scripts: a resolved weapon frame + provider blits
     * the glyph at the pinned weapon origin (0,0), not the placeholder. */
    Hud_Icons_Connect(obj, provide_glyph, NULL, NULL);
    g_provider_calls = 0;
    raw = fb_alloc();
    {
        Hud_State st;
        memset(&st, 0, sizeof st);
        st.weaponIndex = 1; st.armorMask = 0;   /* weapon bit 1 -> Weapon1 frame 16 */
        n = Hud_DrawIcons(raw, FB_W, FB_H, &st);
    }
    check(g_provider_calls == 1 && n == 16 && px(raw, 0, 0) == 7 && guard_clean(raw),
          "Hud_DrawIcons: resolved weapon glyph (own value 7) at (0,0)");
    Hud_Icons_Disconnect();
    free(raw);

    Seq_Shutdown();
    Object_Free(obj);
    free(blob);
}

/* ---- six-row weapon list draw (guard tier: placeholder icons + digit text) */
/*
 * With no scripts connected the icon resolves to nothing, so each row's icon is the
 * disclosed placeholder box at the recovered icon anchor (overlay + (30, 8+18i)) and
 * each row's "%03d" ammo is drawn at the recovered text origin (overlay + (48,
 * 11+18i)). This exercises the recovered table positions, the scroll-pin, and
 * clipping without any game data.
 */
static void build_stat_weapons(NetStatState *s, int count, int current)
{
    int i;
    memset(s, 0, sizeof *s);
    s->weaponCount = count;
    s->currentWeaponIndex = current;
    for (i = 0; i < count && i < 32; i++) {
        s->weaponList[i] = 1 << i;
        s->weaponListAmmo[i] = 100 + i;   /* distinct "%03d" per row */
    }
}

static void weapon_list_tests(void)
{
    NetStatState s;
    uint8_t *raw;
    int n, top;

    printf("hud_frames: weapon list (recovered positions / scroll-pin / clipping)\n");

    /* Current 0 pins top=-1, so list 0 is row 1 (retail rows 1..4). */
    build_stat_weapons(&s, 6, 0);
    top = 0;
    raw = fb_alloc();
    n = Hud_DrawWeaponList(raw, FB_W, FB_H, 0, 0, &s, NULL, NULL, NULL, &top,
                           &HUD_BUILTIN_DIGITS, 7);
    check(n > 0, "weapon list writes pixels");
    check(px(raw, 30, 26) == HUD_ICON_PLACEHOLDER_INK, "list0 icon at row1 (30,26)");
    /* ammo 100 -> "100": built-in '1' top-left is transparent, the middle '0'
     * (advance 4) inks at (48+4, 11). */
    check(px(raw, 52, 29) == 7, "list0 ammo text at row1 (52,29)");
    check(px(raw, 30, 44) == HUD_ICON_PLACEHOLDER_INK, "list1 icon at row2 (30,44)");
    check(px(raw, 52, 47) == 7, "list1 ammo text at row2 (52,47)");
    check(px(raw, 30, 98) == HUD_ICON_PLACEHOLDER_INK, "row5 icon placeholder at (30,98)");
    check(px(raw, 52, 101) == 7, "row5 ammo text at (52,101)");
    check(px(raw, 1, 19) == 0xe9, "current row highlight box (60x17 palette 0xe9)");
    check(guard_clean(raw), "six-row list stays in bounds");
    free(raw);

    /* Overlay origin offsets every row by (overlay_x, overlay_y). */
    build_stat_weapons(&s, 6, 0);
    top = 0;
    raw = fb_alloc();
    Hud_DrawWeaponList(raw, FB_W, FB_H, 100, 50, &s, NULL, NULL, NULL, &top,
                       &HUD_BUILTIN_DIGITS, 7);
    check(px(raw, 130, 76) == HUD_ICON_PLACEHOLDER_INK, "overlay (100,50): list0 icon at row1 (130,76)");
    check(px(raw, 152, 79) == 7, "overlay (100,50): list0 text at row1 (152,79)");
    free(raw);

    /* Scroll-pin: current 7 of 8 -> top becomes 3, so rows 3..7 occupy rows 0..4;
     * row 0 is list 3 and the current weapon sits at row 4. */
    build_stat_weapons(&s, 8, 7);
    top = 0;
    raw = fb_alloc();
    Hud_DrawWeaponList(raw, FB_W, FB_H, 0, 0, &s, NULL, NULL, NULL, &top,
                       &HUD_BUILTIN_DIGITS, 7);
    check(top == 3, "scroll-pin: current 7 -> top 3");
    check(px(raw, 30, 8) == HUD_ICON_PLACEHOLDER_INK, "pinned window row0 icon at (30,8)");
    free(raw);

    /* Late stat attachment: connect before a stat exists, then SetStat; the
     * weaplist drawer must see the later pointer and draw at the pinned origin. */
    {
        Hud_State hs;
        build_stat_weapons(&s, 6, 0);
        Hud_Icons_Connect(NULL, NULL, NULL, NULL);
        Hud_Icons_SetStat(&s);
        Hud_SetWeaplistVisible(1);
        memset(&hs, 0, sizeof hs);
        hs.weaponIndex = 0; hs.armorMask = 0;
        raw = fb_alloc();
        (void)Hud_Draw(raw, FB_W, FB_H, &hs);
        check(px(raw, 30, HUD_WEAPLIST_Y + 26) == HUD_ICON_PLACEHOLDER_INK,
              "weaplist uses the late-attached stat (row1 icon)");
        free(raw);
        Hud_SetWeaplistVisible(0);
        Hud_Icons_Disconnect();
    }

    /* NULL stat / NULL fb are safe. */
    raw = fb_alloc();
    check(Hud_DrawWeaponList(raw, FB_W, FB_H, 0, 0, NULL, NULL, NULL, NULL, &top,
                             &HUD_BUILTIN_DIGITS, 7) == 0, "NULL stat -> 0");
    check(Hud_DrawWeaponList(NULL, FB_W, FB_H, 0, 0, &s, NULL, NULL, NULL, &top,
                             &HUD_BUILTIN_DIGITS, 7) == 0, "NULL fb -> 0");
    check(guard_clean(raw), "NULL-arg weapon-list calls write nothing");
    free(raw);

    /* Clipping: a small buffer with a large overlay origin keeps the guard clean. */
    {
        uint8_t small[40 * 40 + 32];
        memset(small, 0, sizeof small);
        build_stat_weapons(&s, 6, 0);
        top = 0;
        Hud_DrawWeaponList(small, 40, 40, 0, 0, &s, NULL, NULL, NULL, &top,
                           &HUD_BUILTIN_DIGITS, 7);
        {
            int i, clean = 1;
            for (i = 1600; i < (int)sizeof small; i++) if (small[i] != 0) clean = 0;
            check(clean, "weapon list on a 40x40 buffer clips, guard clean");
        }
    }
}

int main(int argc, char **argv)
{
    guard_tests();
    draw_icons_tests();
    weapon_list_tests();
    if (argc >= 3) {
        real_tests(argv[1], argv[2]);
    } else {
        printf("  (real tier skipped: pass <SCRIPTS.RPC> <dir-with-ANIMS.SEQ>)\n");
    }
    printf("\nhud_frames: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
