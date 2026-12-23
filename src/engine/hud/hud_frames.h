/*
 * hud_frames.h — resolve a HUD inventory key to a real `.sfd` icon FRAME by
 * running the retail pcode Translate* services and mapping the returned SEQ
 * animation state through the SEQ registry. Phase 3 C11, HUD lane.
 *
 * WHAT THIS CLOSES. hud_icons.c reproduces the icon SELECTION (which inventory bit
 * the statbar picks) and exposes Hud_DrawIcon, which blits a caller-supplied
 * `.sfd` frame or a disclosed placeholder. The frame itself was the open hop:
 * retail resolves each icon frame through the pcode VM
 * (TranslateWeaponToInvAnim / TranslateItemToInvAnim / TranslateArmorToPDDAnim)
 * into a SEQ animation handle and blits the SEQ model
 * (`tnp_decompiled.c:25433` weapon, `25531` weapon list, `25591` item,
 * `27703` armor — each a `FUN_00459280(0,"Translate...")` service dispatch).
 * There is no static `.sfd` atlas; the frame is data produced by those services.
 *
 * THE SERVICES ARE PURE LOOKUP TABLES (traced in SCRIPTS.RPC, read-only):
 *   TranslateWeaponToInvAnim  codeAddr 0x34ff7  (SCRIPTS.RPC)
 *   TranslateItemToInvAnim    codeAddr 0x34e60
 *   TranslateArmorToPDDAnim   codeAddr 0x34bd7
 * Each reads its inventory key from the natural `AMsg` (N[0]) with `I_EXNI`,
 * switches on it with a single `I_JTAB`, deposits a SEQ animation STATE INDEX
 * into a local, and writes that index back to `AMsg` (`I_DPNI N[0] AMsg`) before
 * `I_END`. They call NO prims and touch no self/entity/member scope — only
 * I_PSHI*, I_JTAB, I_DPLI/I_EXLI, I_DPNI/I_EXNI, I_ADD, I_JMP, I_NOP, I_END, all
 * of which the port's interpreter (vm.c) implements. The native caller reads the
 * result off the x87 return (`FUN_0043e510` = ROUND(ST0)); the port reads it back
 * from the `AMsg` natural the service wrote, which is the same value.
 *
 * THE SEQ HOP. The state index is a SEQ animation state (the retail chain is
 * state -> `FUN_00475ab0` = animHdr[state].startFrame -> SEQ_ModelFromHandle ->
 * frame record -> `.sfd` + frame index). The port's SEQ lane already answers
 * exactly that: Seq_FrameForState(state) -> SeqFrame{sfdNameIndex, sfdFrameIndex}
 * -> Seq_SfdName / Seq_SfdPath. This module runs the service to get the state and
 * hands the state to the SEQ lane; it does NOT invent a frame index or an atlas.
 *
 * DEPENDENCIES. This unit is NOT platform-free (unlike hud.c / hud_icons.c): it
 * links the pcode object loader + interpreter and the SEQ reader. It takes the
 * loaded SCRIPTS.RPC as a BORROWED `PcodeObject` (the engine loads it through
 * Resource + Object_Load and passes it in) and uses the process-wide SEQ registry
 * (Seq_Init). It resolves a frame DESCRIPTOR (`.sfd` name + frame index), not
 * pixels: turning that into a `Hud_Glyph` is the sprite lane's job
 * (Sprite_LoadSFD + Sprite_GetFrame), reached through the injected
 * Hud_IconGlyphProvider so this file never links the renderer.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing here
 * is copied from the binary.
 */
#ifndef TNP_HUD_FRAMES_H
#define TNP_HUD_FRAMES_H

#include <stdint.h>

#include "hud.h"        /* Hud_Glyph, Hud_State */
#include "net/stat.h"   /* NetStatState (struct only — no net function is called) */

#ifdef __cplusplus
extern "C" {
#endif

/* The loaded SCRIPTS.RPC object (pcode/object.h). Forward-declared so this header
 * stays includable without the pcode include path; the .c includes the real type. */
struct PcodeObject;

/* The natural the retail Translate* services use as both input and output. */
#define HUD_ICON_AMSG_NAT "AMsg"

/* The three pinned service names (exact, case-sensitive as stored in the RPC). */
#define HUD_ICON_SVC_WEAPON "TranslateWeaponToInvAnim"
#define HUD_ICON_SVC_ITEM   "TranslateItemToInvAnim"
#define HUD_ICON_SVC_ARMOR  "TranslateArmorToPDDAnim"

/* One resolved icon frame: which `.sfd` and which frame inside it. Pixels are
 * NOT here — the compositor resolves them through the sprite lane. */
typedef struct Hud_IconFrame {
    int  valid;           /* 1 when a frame was resolved */
    int  state;           /* the SEQ animation state index the service returned */
    int  sfdFrameIndex;   /* frame index within the `.sfd` (-1 unresolved) */
    int  sheet;           /* sheet cache key (sprite.h): the .SEQ name index */
    char sfd[32];         /* `.sfd` base name, e.g. "Weapon1" ("" unresolved) */
} Hud_IconFrame;

/*
 * Run `service` in `scripts` with AMsg = `key` (the inventory bit, 1<<i) and map
 * the returned SEQ state to a frame. Returns 1 on success (out filled, valid=1),
 * or 0 with out->valid=0 when: scripts/service is NULL, the service is absent,
 * the `AMsg` natural is missing, the VM faults, the SEQ registry is not loaded, or
 * the state resolves to no frame (out of range / no `.sfd`). `out` may be NULL.
 */
int Hud_ResolveIconFrame(const struct PcodeObject *scripts, const char *service,
                         int key, Hud_IconFrame *out);

/* Convenience wrappers over the three pinned services. */
int Hud_ResolveWeaponFrame(const struct PcodeObject *scripts, int weapon_bit, Hud_IconFrame *out);
int Hud_ResolveItemFrame(const struct PcodeObject *scripts, int item_bit, Hud_IconFrame *out);
int Hud_ResolveArmorFrame(const struct PcodeObject *scripts, int armor_bit, Hud_IconFrame *out);

/*
 * Turn a resolved frame into drawable pixels. The compositor implements this with
 * Sprite_LoadSFD(frame->sfd) + Sprite_GetFrame(sprite, frame->sfdFrameIndex, ...)
 * and fills out->pixels/width/height (index-0, 0 transparent; the pixels are
 * borrowed and must outlive the draw). Return 0 on success, nonzero if the frame
 * cannot be produced (then the caller falls back to the placeholder).
 */
typedef int (*Hud_IconGlyphProvider)(void *user, const Hud_IconFrame *frame,
                                     Hud_Glyph *out);

/*
 * Resolve `service`/`key`, obtain a glyph through `provide`, and blit it with
 * Hud_DrawIcon. When the frame does not resolve, `provide` is NULL, or `provide`
 * fails, Hud_DrawIcon draws the disclosed placeholder box in `placeholderInk`.
 * Returns pixels written; never writes outside [0,w) x [0,h).
 */
int Hud_DrawResolvedIcon(uint8_t *fb, int w, int h, int x, int y,
                         const struct PcodeObject *scripts, const char *service,
                         int key, Hud_IconGlyphProvider provide, void *user,
                         uint8_t placeholderInk);

/*
 * The icon drawer installed into Hud_Draw (hud.h "Icon-drawer seam"). Draws the
 * current weapon / item / armor at the pinned overlay origins (HUD_ICON_*_X/Y in
 * hud.h), each resolved through its Translate* service and blitted via the
 * connected glyph provider, falling back to the disclosed placeholder box where a
 * frame cannot be produced. An icon is drawn only when its selection is valid
 * (a current weapon / an owned armor bit / a current item); retail draws nothing
 * for an absent selection, and the six-row weapon list (FUN_0041d090) is not
 * reproduced here (its per-row positions come from the unpinned DAT_004ef088
 * table). Returns pixels written; never writes outside [0,w) x [0,h).
 */
int Hud_DrawIcons(uint8_t *fb, int w, int h, const Hud_State *st);

/*
 * The six-row scrolling weapon list (FUN_0041d090 / TranslateWeaponToInvAnim2),
 * drawn at the recovered row positions. This is the `weaplist` overlay's draw
 * callback reproduced: it pins the scroll window to the current weapon
 * (Hud_WeaponListScrollPin), fills up to six rows (Hud_VisibleWeaponWindow), and
 * for each row blits the weapon icon (resolved through TranslateWeaponToInvAnim +
 * the SEQ lane via `provide`) at the row's icon anchor and draws its "%03d" ammo
 * at the row's text origin. The per-row origins come from the recovered tables
 * (Hud_WeaponListRowLayout, hud_icons.h) and are offsets from the `weaplist`
 * overlay origin (overlay_x, overlay_y) in the 320x200 virtual space, mapped to
 * (w,h) the same way Hud_DrawIcons maps the single-icon origins.
 *
 *   fb,w,h   the INDEX8 target; never written outside [0,w) x [0,h).
 *   overlay_x,overlay_y  the weaplist overlay origin in virtual coords (retail
 *            passes the overlay's screen position to its draw callback; the
 *            compositor owns the final placement).
 *   stat     the live NetStatState (weapon list + current index). NULL -> nothing.
 *   scripts  the loaded SCRIPTS.RPC (borrowed) for the Translate service; NULL ->
 *            icons fall to the disclosed placeholder box.
 *   provide  turns a resolved frame into pixels (e.g. Hud_DefaultGlyphProvider);
 *            NULL -> placeholder.
 *   scrollTop  the persistent scroll cursor (retail DAT_005258d4); read, pinned to
 *            keep the current weapon visible, and written back. NULL -> fixed at 0.
 *   ammoFont,ammoInk  the digit font + ink for the "%03d" ammo (retail wepnfnt2).
 *
 * Returns pixels written. The current-row highlight is a pinned 60x17 box at
 * palette index 0xe9. Visibility is pinned to the console `sb_toggle1`
 * (FUN_0041d9b0); the port drives this through the Hud_WeaplistDrawer seam
 * (hud.h), installed by Hud_Icons_Connect and called by Hud_Draw when the
 * Hud_WeaplistVisible flag is set.
 */
int Hud_DrawWeaponList(uint8_t *fb, int w, int h,
                       int overlay_x, int overlay_y,
                       const NetStatState *stat,
                       const struct PcodeObject *scripts,
                       Hud_IconGlyphProvider provide, void *user,
                       int *scrollTop,
                       const Hud_DigitFont *ammoFont, int ammoInk);

/*
 * Wire the icon drawer. `scripts` is the loaded SCRIPTS.RPC (borrowed), `provider`
 * turns a resolved frame into pixels (e.g. Hud_DefaultGlyphProvider), `user` is
 * passed through, and `stat` is the live NetStatState (borrowed) used for the item
 * selection and the pinned armor rotation — pass NULL to select armor from
 * Hud_State.armorMask and skip the item icon. Installs Hud_DrawIcons as Hud_Draw's
 * icon drawer and resets the armor rotation cursor. The engine calls this once at
 * HUD init; the HUD lane never loads the scripts/SEQ/sprite itself.
 */
/* Refresh the stat pointer without reinstalling the scripts/provider. The
 * engine calls this once the live NetStatState becomes populated (the drawer
 * is installed at SCRIPTS.RPC bind, before a player exists). */
void Hud_Icons_SetStat(const NetStatState *stat);

void Hud_Icons_Connect(const struct PcodeObject *scripts,
                       Hud_IconGlyphProvider provider, void *user,
                       const NetStatState *stat);

/* Remove the icon drawer and clear the connected context. */
void Hud_Icons_Disconnect(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_FRAMES_H */
