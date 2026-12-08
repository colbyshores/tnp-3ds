# Verification — HUD glyph/icon implementation (default SFD provider + icon drawer)

- **Subject:** uncommitted HUD glyph/icon lane: `hud_glyphs.{c,h}` (default
  `.sfd` glyph provider), `hud_frames.{c,h}` (pcode service → SEQ → frame
  resolution + `Hud_DrawIcons`), the `Hud_Draw` drawer seam, `hud_icons.h`
  selection-guard note, and the lane's tests/README.
- **Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`) — adversarial pass.
  Different model from the drafter; independence, not superiority.
- **Date:** 2026-12-08
- **Retail oracle (read-only):** `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`
  (text file read with `sed`/`grep` only — no Ghidra, no workspace mutation).
- **Scope:** `src/engine/hud/{hud.c,hud.h,hud_frames.c,hud_frames.h,hud_glyphs.c,
  hud_glyphs.h,hud_icons.h,README.md}` and `tests/{Makefile,hud_selftest.c,
  hud_frames_test.c,hud_glyphs_test.c,glyphs_stubs.c}`. The working tree also holds
  unrelated `particle_color`/`render` changes — **out of scope**, not audited.
- **Verdict:** **PASS WITH FINDINGS.** All behaviours and tests verified; one
  low-severity wrong derived constant (**F1**, item-icon origin `262` should be
  `260`) and one doc typo (**F2**). No file other than this report was written.

---

## What was verified

| Claim | Result | Evidence |
|---|---|---|
| Weapon overlay origin `(0,0)` | PASS | `OVL_SetPos(DAT_005257b8,0,0)` first line of `SB_LayoutOverlays` (decomp 25554); `weapcur` is `DAT_005257b8` |
| Armor overlay origin `(64,0)` all modes | PASS | modes 0–3 `x = DAT_00525438` = pddleft `+0x08` = `0x40`; modes 4–7 `(0x140−0xc6)−0x3a = 320−198−58 = 64` (25566–25588) |
| Item overlay origin `(262,0)` = `0x140−0x3a` | **FAIL (F1)** | layout uses `DAT_00525768` = overlay `+0x08` = **`0x3c`** (`OVL_SetWidth(&DAT_00525760,0x3c)`, 25447; `OVL_SetWidth` writes `+0x08`, 70509) → `0x140−0x3c = 0x104 = 260`, not `0x3a`/262 |
| Callbacks receive the overlay `(x,y)` | PASS | `OVL_DrawList` blits the graphic then calls `cb(*overlay, overlay[1], overlay)` (70245–70248) |
| Weapon selection guard `+0x79 != -1` | PASS | `TranslateWeaponToInvAnim` (`FUN_0041ce50`): `if (puVar6[0x79] != -1)`, key `puVar6[puVar6[0x79]*2+0x7a]`, ammo `+0x7b` (~25768) |
| Item selection guard `+0xdc != -1` | PASS | `TranslateItemToInvAnim` (`FUN_0041d290`): `if (*(int*)(DAT_005258c0+0xdc) != -1)`, key `+0xe0+idx*8`, count `+0xe4+idx*8` (~25945) |
| Provider path `"sprites\\<name>.sfd"` matches the SEQ lane | PASS | retail loader `FUN_004ae2d0(local_40,"sprites\\%s.sfd",name)` (106907); port `Seq_SfdPath`/`glyph_cache_get` build the same string; `Sprite_LoadSFD` passes the name through to `Resource_LoadFile` |
| Frame→glyph mapping (dims/pointer, index-0 transparent) | PASS | `Hud_GlyphFromSprite` → `Sprite_GetFrame`; `hud_blit_glyph` skips `v==0` and clips per pixel (hud.c:117–130) |
| Bounded glyph cache, borrow-safe lifetime | PASS | 32 slots, freed only by `Hud_Glyphs_Reset`, refuses (→placeholder) when full instead of evicting live pixels (hud_glyphs.c) |
| `Hud_Draw` order panels→icons→digits→text; NULL drawer no-op | PASS | hud.c:283–310; matches OVL_DrawList "graphic then callback"; drawer called only when installed |
| `Hud_DrawIcons` selection + fallback | PASS | weapon from `weaponIndex>=0`; armor via stat rotation or `armorMask&0x3f`; item only when a stat is connected; each → `Hud_DrawResolvedIcon` → service → provider → `Hud_DrawIcon` (glyph else placeholder) |
| `Hud_Icons_Connect` seam | PASS | installs `Hud_DrawIcons`, resets armor rotation; `Disconnect` clears all. No engine caller yet (inert seam, as documented) |
| Service resolution bounds/typing | PASS | fresh VM per call, seeds `AMsg` int, reads INT/FLOAT result, `Seq_FrameForState`/`Seq_SfdName`, "-1/-no-frame ⇒ unresolved" |

## Tests (all run, all green)

- `make -C src/engine/hud/tests check`: `hud_selftest` **65** (incl +10 drawer
  seam), `hud_frames` **20** guard + **39** real, `hud_glyphs` **11**, plus
  `hud_icons` 34, `hud_text` 75, `hud_effects` 144, `hud_player` 16 — 0 failures.
- `make -C src/engine boundary` → `PAL boundary OK`.
- `make -C src/engine` → up to date; `hud_glyphs.o`/`hud_frames.o` present.
- `./tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM'
  --frames 3` → frame 3, 5266 textured faces, exit 0.
- **Discrimination gap:** the frames test exercises only weapon/armor placeholder
  origins (both correct). The **item origin is never tested** (it needs a connected
  `NetStatState`; the test passes `NULL`), so F1 is neither covered nor caught.

## Findings

### F1 — item-icon origin is 260, not 262 (LOW; inert but wrong)
`SB_LayoutOverlays` positions the item overlay with
`OVL_SetPos(DAT_00525760, 0x140 - DAT_00525768, 0)` (25560), where `DAT_00525768`
is the overlay's `+0x08` **width** field, set by `OVL_SetWidth(&DAT_00525760,0x3c)`
(25447). The layout therefore uses `0x3c` (60) → `x = 320 − 60 = 260`. The port
derives `262` from the `OVL_SetContentSize` *content* width `0x3a` (58), which
`OVL_SetContentSize` writes to `+0x10` (70632) — a different field the layout does
not read. The other itemcur (`DAT_00525868`) is likewise `0x140 − 0x3c = 260`.

- Impact: `HUD_ICON_ITEM_X` (hud.h:139), the derivation comment (hud.h:123) and
  README:316 are off by 2 px; a wired item icon would draw 2 px right of retail.
- Reachability: **inert today** — `Hud_Icons_Connect`/`Hud_DefaultGlyphProvider`/
  `Hud_Glyphs_Reset` have no engine caller, and the item path also requires a
  connected `NetStatState`. Fix is `HUD_ICON_ITEM_X 260` and the "content width"
  wording (it is the `+0x08` width, not the content size). The armor comment has
  the same wording imprecision but its value (`0x40` = content and width) is correct.

### F2 — doc typo in `hud_frames.h` (INFO)
The provider-contract comment says "index-8, 0 transparent"; it should read
"index-0, 0 transparent" (as `hud_glyphs.h` correctly states, and the code skips
`v==0`). Cosmetic.

---

## 2026-12-08 — re-verification: wiring + F1/F2 follow-up

**Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`), adversarial.
**Subject delta since the audit above:** the engine now installs the drawer, and
the item-origin value + typo were changed. Re-checked against the same read-only
decomp (`~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`). Only this file was
written.

| Follow-up claim | Result | Evidence |
|---|---|---|
| `HUD_ICON_ITEM_X` fixed to **260** | PASS (value) | decomp: layout uses overlay `+0x08`, set to `0x3c` by `FUN_0044d4a0(&DAT_00525760,0x3c)` (25108); `OVL_SetPos` is `0x140 − DAT_00525768` = `320 − 60 = 260` (25209); `0x3a` at 25084 is the *content* size (a different field) |
| F1 derivation prose fixed | **FAIL (residual F1)** | `hud.h:123` still reads “width = 0x3a -> (262, 0)” and `README.md:316,320` still say `(262,0)`/`0x3a`. The value is right, the derivation text is still wrong (contradicts `hud.h:139`). |
| F2 typo fixed | PASS | `hud_frames.h:100` now says “index-0, 0 transparent” |
| `Hud_Icons_Connect` wired after `SCRIPTS.RPC` bind | PASS | `engine_subsystems.c:704–705`, after `World_SetObject` (700–701), with `Hud_DefaultGlyphProvider` + `Engine_StatState()`; signatures match (`hud_glyphs.h:31`, `engine_subsystems.h:150`) |
| **“cleared on shutdown”** | **FAIL (F3)** | see below |

### F3 — drawer is never disconnected on shutdown (MEDIUM)
The claim/README say the seam is “cleared on shutdown”, but `PC_Shutdown`
(`engine_subsystems.c:714–729`) does **not** call `Hud_Icons_Disconnect`. It frees
`g_scripts_rpc` via `Object_Free` (722) while the still-installed drawer keeps
`g_icon_scripts` pointing at that freed object (and `g_icon_stat` at the borrowed
stat snapshot). `Hud_Icons_Disconnect` is defined (`hud_frames.c:271`) and tested
(`hud_frames_test.c:95,311`) but has **no engine caller** — the grep finds it only
in tests and the binary. A HUD draw after `PC_Shutdown` would use a freed
`PcodeObject` (use-after-free). Fix: call `Hud_Icons_Disconnect()` in `PC_Shutdown`
before `Object_Free`, and correct the “cleared on shutdown” wording/README.

### Doc — README contradicts the new wiring (INFO)
`README.md:336` still says “The engine does not yet install the drawer … the
coordinator drops that call in once at HUD init.” That call is now present
(704–705), so this SEAM paragraph is stale; it should describe the installed
drawer and the (missing, F3) teardown.

### Tests
`make -C src/engine/hud/tests check` exit 0: `hud_glyphs` **11/0**,
`hud_frames` **39/0**, `hud_selftest` 65, `hud_icons` 34, `hud_text` 75,
`hud_effects` 144, `hud_player` 16. **Discrimination gap persists:** the item
origin (now 260) is still untested — the item path needs a connected
`NetStatState` and the test passes `NULL` — so F1's value is uncaught by tests,
and shutdown/teardown ordering (F3) is untested.

