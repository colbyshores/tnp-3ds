/*
 * hud_frames.c — run the retail pcode Translate* services and map the returned
 * SEQ state to a `.sfd` icon frame. See hud_frames.h for the evidence record.
 *
 * This unit links the pcode object loader + interpreter and the SEQ reader; it is
 * deliberately NOT platform-free. It reaches the renderer only through the
 * injected Hud_IconGlyphProvider, so it never links the sprite/render lane.
 *
 * Provenance: spec-derived (GPL v2 posture), see hud_frames.h.
 */
#include "hud_frames.h"

#include "hud_icons.h"        /* Hud_DrawIcon */
#include "hud_statbar.h"
#include "pcode/object.h"     /* PcodeObject, Object_Find*, Object_CodeAt */
#include "pcode/vm.h"         /* PcodeVm, PcodeVm_* */
#include "seq/seq.h"          /* Seq_IsLoaded, Seq_FrameForState, Seq_SfdName */

/* Copy up to cap-1 bytes of src into dst and NUL-terminate. Hand-rolled so this
 * file adds no libc string dependency of its own (matches the lane style). */
static void frame_copy_str(char *dst, int cap, const char *src)
{
    int i = 0;
    if (dst == NULL || cap <= 0)
        return;
    if (src == NULL) { dst[0] = '\0'; return; }
    while (i < cap - 1 && src[i] != '\0') { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void frame_clear(Hud_IconFrame *out)
{
    if (out == NULL) return;
    out->valid = 0;
    out->state = -1;
    out->sfdFrameIndex = -1;
    out->sheet = -1;
    out->sfd[0] = '\0';
}

/*
 * Run one Translate* service and read the SEQ state it leaves in AMsg. Returns 1
 * and writes *stateOut on success, 0 on any unavailable/fault condition.
 */
static int frame_run_service(const PcodeObject *scripts, const char *service,
                             int key, int *stateOut)
{
    const ObjectEntry *svc;
    const uint8_t     *code;
    size_t             avail = 0;
    int                amsg, entry;
    PcodeVm            vm;
    PcodeValue         result;
    int                state;

    if (scripts == NULL || service == NULL || stateOut == NULL)
        return 0;

    /* The retail caller (FUN_00459280) scans the Services table by name; a routine
     * of the same name is an acceptable fallback (the shipped objects carry these
     * as Services, but DEFAULT.RPC also exposes Inv variants). */
    svc = Object_FindService(scripts, service);
    entry = 1;                          /* service header is 1 byte */
    if (svc == NULL) {
        svc = Object_FindRoutine(scripts, service);
        entry = 2;                      /* routine header is 2 bytes (vm.c) */
    }
    if (svc == NULL || svc->codeAddr == OBJECT_CODEADDR_NONE)
        return 0;

    amsg = Object_IndexOfNat(scripts, HUD_ICON_AMSG_NAT);
    if (amsg < 0 || amsg >= PC_NATS_MAX)
        return 0;

    code = Object_CodeAt(scripts, svc->codeAddr, &avail);
    if (code == NULL || avail < 2)
        return 0;

    /* Fresh VM per call: reentrant, no shared interpreter state between icons. */
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, scripts);

    /* The service reads its key from AMsg with I_EXNI (an integer extract), so the
     * natural is seeded as an int — matching the observed retail behaviour. */
    vm.nats[amsg].value.tag = (uint8_t)PCV_INT;
    vm.nats[amsg].value.v.i = key;

    /* entryPc skips the entry header: services 1 byte, routines 2 bytes. */
    if (PcodeVm_Execute(&vm, code, avail, entry) != 0)
        return 0;

    result = vm.nats[amsg].value;
    if (result.tag == (uint8_t)PCV_INT)
        state = result.v.i;
    else if (result.tag == (uint8_t)PCV_FLOAT)
        state = (int)result.v.f;
    else
        return 0;

    *stateOut = state;
    return 1;
}

int Hud_ResolveIconFrame(const struct PcodeObject *scripts, const char *service,
                         int key, Hud_IconFrame *out)
{
    int      state = -1;
    SeqFrame frame;
    const char *name;

    frame_clear(out);
    if (out == NULL)
        return 0;

    if (!frame_run_service((const PcodeObject *)scripts, service, key, &state))
        return 0;
    out->state = state;

    if (!Seq_IsLoaded())
        return 0;
    if (!Seq_FrameForState(state, &frame))   /* bounds: bad state -> no frame */
        return 0;

    name = Seq_SfdName(&frame);
    if (name == NULL || name[0] == '\0')
        return 0;

    frame_copy_str(out->sfd, (int)sizeof out->sfd, name);
    out->sfdFrameIndex = frame.sfdFrameIndex;
    out->sheet = frame.sfdNameIndex;
    out->valid = 1;
    return 1;
}

int Hud_ResolveWeaponFrame(const struct PcodeObject *scripts, int weapon_bit, Hud_IconFrame *out)
{
    return Hud_ResolveIconFrame(scripts, HUD_ICON_SVC_WEAPON, weapon_bit, out);
}

int Hud_ResolveItemFrame(const struct PcodeObject *scripts, int item_bit, Hud_IconFrame *out)
{
    return Hud_ResolveIconFrame(scripts, HUD_ICON_SVC_ITEM, item_bit, out);
}

int Hud_ResolveArmorFrame(const struct PcodeObject *scripts, int armor_bit, Hud_IconFrame *out)
{
    return Hud_ResolveIconFrame(scripts, HUD_ICON_SVC_ARMOR, armor_bit, out);
}

int Hud_DrawResolvedIcon(uint8_t *fb, int w, int h, int x, int y,
                         const struct PcodeObject *scripts, const char *service,
                         int key, Hud_IconGlyphProvider provide, void *user,
                         uint8_t placeholderInk)
{
    Hud_IconFrame frame;
    Hud_Glyph     glyph;

    glyph.pixels = NULL;
    glyph.width = 0;
    glyph.height = 0;
    glyph.originX = 0;
    glyph.originY = 0;

    if (Hud_ResolveIconFrame(scripts, service, key, &frame) && provide != NULL)
        if (provide(user, &frame, &glyph) != 0) {
            glyph.pixels = NULL;
            glyph.width = 0;
            glyph.height = 0;
            glyph.originX = 0;
            glyph.originY = 0;
        }

    /* Hud_DrawIcon blits glyph pixels when present, else the placeholder box. */
    return Hud_DrawIcon(fb, w, h, x, y,
                        (glyph.pixels != NULL && glyph.width > 0 && glyph.height > 0) ? &glyph : NULL,
                        placeholderInk);
}

/* ------------------------------------------------------------------ */
/* Icon composition (the drawer Hud_Draw calls)                        */
/* ------------------------------------------------------------------ */

/*
 * The icon context. The engine wires this once via Hud_Icons_Connect (it owns the
 * loaded SCRIPTS.RPC, the sprite glyph provider, and the live NetStatState); the
 * HUD lane never loads them itself. With no context the drawer still marks the
 * pinned weapon/armor origins with the disclosed placeholder whenever the state
 * shows a weapon / armor, which is the "deterministic placeholder where the draw
 * callback is pinned" branch.
 */
static const PcodeObject     *g_icon_scripts;
static Hud_IconGlyphProvider  g_icon_provider;
static void                  *g_icon_user;
static const NetStatState    *g_icon_stat;
static int                    g_icon_armor_rotation;

/* Persistent weapon-list scroll cursor (retail DAT_005258d4). Read and written
 * back by Hud_DrawWeaponList each frame it draws, so the window keeps the current
 * weapon in view across frames. Reset on connect/disconnect. */
static int                    g_icon_scroll_top;

/*
 * The weapon-list drawer installed into Hud_Draw (hud.h "Weapon-list draw seam").
 * Hud_Draw calls it with the pinned overlay origin (virtual coords) only when the
 * list is visible; it forwards to Hud_DrawWeaponList with the connected context.
 * The ammo digits use the built-in font at the disclosed green ink (retail
 * wepnfnt2); a real digit sheet can be threaded through here once the coordinator
 * supplies it. With no connected stat record Hud_DrawWeaponList draws nothing.
 */
static int weaplist_drawer(uint8_t *fb, int w, int h, int overlay_x, int overlay_y)
{
    return Hud_DrawWeaponList(fb, w, h, overlay_x, overlay_y,
                              g_icon_stat, g_icon_scripts,
                              g_icon_provider, g_icon_user,
                              &g_icon_scroll_top,
                              NULL, HUD_INK_AMMO_PLACEHOLDER);
}

static int statbar_drawer(uint8_t *fb, int w, int h, const Hud_State *st)
{
    (void)st;                       /* the stat record is the richer source */
    return Hud_DrawStatbar(fb, w, h, g_icon_stat, g_icon_scripts, g_icon_provider,
                           g_icon_user);
}

/* Map a virtual statbar coordinate to the framebuffer (identity at 320x200), the
 * same mapping hud.c uses for the digit layout. */
static int icon_map_x(int v, int w) { return (int)((long)v * w / HUD_VIRT_W); }
static int icon_map_y(int v, int h) { return (int)((long)v * h / HUD_VIRT_H); }

int Hud_DrawIcons(uint8_t *fb, int w, int h, const Hud_State *st)
{
    int written = 0;
    int weapon_bit, armor_bit = -1, item_bit = -1;
    int i;

    if (fb == NULL || w <= 0 || h <= 0 || st == NULL)
        return 0;

    /*
     * Current weapon (FUN_0041ce50). Hud_State.weaponIndex carries the current
     * weapon's inventory bit (the TranslateWeaponToInvAnim key); -1 = no weapon,
     * in which case retail draws no icon (the `+0x79 != -1` guard).
     */
    weapon_bit = st->weaponIndex;
    if (weapon_bit >= 0) {
        written += Hud_DrawResolvedIcon(fb, w, h,
                        icon_map_x(HUD_ICON_WEAPON_X, w), icon_map_y(HUD_ICON_WEAPON_Y, h),
                        g_icon_scripts, HUD_ICON_SVC_WEAPON, weapon_bit,
                        g_icon_provider, g_icon_user, HUD_ICON_PLACEHOLDER_INK);
    }

    /*
     * Armor (FUN_0041ff20). With a live NetStatState use the pinned sticky-slot
     * rotation; otherwise model the six DAT_004ee908 entries as the six low bits
     * of the armor mask and take the lowest owned bit (the disclosed assumption in
     * hud_icons.h). No owned bit -> retail draws "No Armor Information" text, not
     * an icon, so nothing is drawn here.
     */
    if (g_icon_stat != NULL) {
        Hud_ArmorIcon a = Hud_SelectArmorIcon(g_icon_stat, &g_icon_armor_rotation);
        if (a.valid)
            armor_bit = a.bit;
    } else {
        int mask = st->armorMask & 0x3f;
        for (i = 0; i < HUD_ARMOR_SLOTS; i++) {
            if (mask & (1 << i)) { armor_bit = 1 << i; break; }
        }
    }
    if (armor_bit >= 0) {
        written += Hud_DrawResolvedIcon(fb, w, h,
                        icon_map_x(HUD_ICON_ARMOR_X, w), icon_map_y(HUD_ICON_ARMOR_Y, h),
                        g_icon_scripts, HUD_ICON_SVC_ARMOR, armor_bit,
                        g_icon_provider, g_icon_user, HUD_ICON_PLACEHOLDER_INK);
    }

    /*
     * Current item (FUN_0041d290). The item bit lives only on the NetStatState
     * (Hud_State carries no item field), so without a connected stat record the
     * item icon cannot be selected and is skipped (not invented).
     */
    if (g_icon_stat != NULL) {
        Hud_ItemIcon it = Hud_SelectCurrentItemIcon(g_icon_stat);
        if (it.valid)
            item_bit = it.bit;
    }
    if (item_bit >= 0) {
        written += Hud_DrawResolvedIcon(fb, w, h,
                        icon_map_x(HUD_ICON_ITEM_X, w), icon_map_y(HUD_ICON_ITEM_Y, h),
                        g_icon_scripts, HUD_ICON_SVC_ITEM, item_bit,
                        g_icon_provider, g_icon_user, HUD_ICON_PLACEHOLDER_INK);
    }

    return written;
}

int Hud_DrawWeaponList(uint8_t *fb, int w, int h,
                       int overlay_x, int overlay_y,
                       const NetStatState *stat,
                       const struct PcodeObject *scripts,
                       Hud_IconGlyphProvider provide, void *user,
                       int *scrollTop,
                       const Hud_DigitFont *ammoFont, int ammoInk)
{
    Hud_WeaponIcon rows[HUD_WEAPON_VISIBLE];
    int written = 0;
    int i, top;

    if (fb == NULL || w <= 0 || h <= 0 || stat == NULL)
        return 0;

    /* Pin the scroll window to the current weapon (retail DAT_005258d4). */
    top = (scrollTop != NULL) ? *scrollTop : 0;
    Hud_WeaponListScrollPin(&top, stat->currentWeaponIndex);
    if (scrollTop != NULL)
        *scrollTop = top;

    (void)Hud_VisibleWeaponWindow(stat, top, rows);

    for (i = 0; i < HUD_WEAPON_VISIBLE; i++) {
        Hud_WeaponRow lay;
        int ix, iy, tx, ty;

        if (!rows[i].valid || !Hud_WeaponListRowLayout(i, &lay))
            continue;

        /* Current-row highlight: pinned 60x17 box at the row's hl origin. */
        if (rows[i].listIndex == stat->currentWeaponIndex) {
            int bx = overlay_x + lay.hlX, by = overlay_y + lay.hlY;
            int xx, yy;
            for (yy = 0; yy < 17; yy++)
                for (xx = 0; xx < 60; xx++) {
                    int px = bx + xx, py = by + yy;
                    if (px >= 0 && px < w && py >= 0 && py < h) {
                        fb[(size_t)py * w + px] = 0xe9;
                        written++;
                    }
                }
        }

        /* Icon anchor: overlay origin + the recovered per-row icon offset, mapped
         * to the framebuffer. Hud_DrawResolvedIcon -> Hud_DrawGlyph applies the
         * frame's own originX/originY anchor (retail DR_Blit subtracts it). */
        ix = icon_map_x(overlay_x + lay.iconX, w);
        iy = icon_map_y(overlay_y + lay.iconY, h);
        written += Hud_DrawResolvedIcon(fb, w, h, ix, iy,
                        scripts, HUD_ICON_SVC_WEAPON, rows[i].bit,
                        provide, user, HUD_ICON_PLACEHOLDER_INK);

        /* Ammo text: overlay origin + the recovered per-row text offset, "%03d". */
        tx = icon_map_x(overlay_x + lay.textX, w);
        ty = icon_map_y(overlay_y + lay.textY, h);
        written += Hud_DrawDigits(fb, w, h, tx, ty, rows[i].ammo, 3, ammoFont, ammoInk);
    }

    return written;
}

void Hud_Icons_SetStat(const NetStatState *stat)
{
    g_icon_stat = stat;
}

void Hud_Icons_Connect(const struct PcodeObject *scripts,
                       Hud_IconGlyphProvider provider, void *user,
                       const NetStatState *stat)
{
    g_icon_scripts = scripts;
    g_icon_provider = provider;
    g_icon_user = user;
    g_icon_stat = stat;
    g_icon_armor_rotation = 0;
    g_icon_scroll_top = 0;
    Hud_InstallIconDrawer(Hud_DrawIcons);
    Hud_InstallWeaplistDrawer(weaplist_drawer);
    Hud_InstallStatbarDrawer(statbar_drawer);
}

void Hud_Icons_Disconnect(void)
{
    Hud_InstallIconDrawer(NULL);
    Hud_InstallWeaplistDrawer(NULL);
    Hud_InstallStatbarDrawer(NULL);
    g_icon_scripts = NULL;
    g_icon_provider = NULL;
    g_icon_user = NULL;
    g_icon_stat = NULL;
    g_icon_armor_rotation = 0;
    g_icon_scroll_top = 0;
}
