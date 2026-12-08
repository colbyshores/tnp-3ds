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
 */
#include "hud_frames.h"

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
    return 0;
}
static int provide_fail(void *user, const Hud_IconFrame *frame, Hud_Glyph *out)
{
    (void)user; (void)frame; (void)out;
    return 1;   /* compositor could not load the .sfd frame */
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

    Seq_Shutdown();
    Object_Free(obj);
    free(blob);
}

int main(int argc, char **argv)
{
    guard_tests();
    if (argc >= 3) {
        real_tests(argv[1], argv[2]);
    } else {
        printf("  (real tier skipped: pass <SCRIPTS.RPC> <dir-with-ANIMS.SEQ>)\n");
    }
    printf("\nhud_frames: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
