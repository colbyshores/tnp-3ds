# HUD weapon list + glyph anchor — adversarial verification

Verifier: **deepseek-v4.1-flash high**

Method: read-only source/disassembly review. No Ghidra session was opened; retail facts
come from the canonical PE (`objdump -d`, direct `.data` reads) plus the checked-in
decompilation (`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`). No audited source was
modified. Only this note was written.

Canonical binary: `research/bin/tnp_z_extract/tnp.exe`
sha256 `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b` (recomputed).

## Verdict

**Not ready.** The glyph-anchor work and the recovered layout tables are correct and
well-evidenced, but the weapon-list **scroll-pin is off by one in both directions**, its
**tests assert the wrong retail values in five of six cases**, and the "highlight fill is
not pinned" seam claim is **false** — the fill colour and box size are literal immediates
in the canonical PE. The HUD code is also not wired into the engine yet (all HUD callers are
tests), so none of this is live.

## Verified correct (evidence)

**V1 — weapon-list tables.** Read from `.data` in the PE at VMA `0x4eb000` / file `0xe9e00`:

| table | VMA / file | six rows |
|---|---|---|
| icon `DAT_004ee700` | `0x4ee700` / `0xed500` | (30,8) (30,26) (30,44) (30,62) (30,80) (30,98) |
| text `DAT_004ef088` | `0x4ef088` / `0xede88` | (48,11) (48,29) (48,47) (48,65) (48,83) (48,101) |
| hl `DAT_004ef1f0` | `0x4ef1f0` / `0xedff0` | (0,0) (0,18) (0,36) (0,54) (0,72) (0,90) |

These match `src/engine/hud/hud_icons.c:52-62` exactly.

**V2 — row count / pitch / format.** The draw loop at `0x41d113-0x41d278` walks
`ebp = 0,8,…,0x28` (`cmp ebp,0x28; jle`), i.e. **6 rows**, x constant, y pitch 18, matching
`HUD_WEAPON_VISIBLE`. The ammo format is the literal `"%03d"` at `0x4ef9d8` (confirmed in the
PE); the anim string `"TranslateWeaponToInvAnim"` is at `0x4ef9e0`.

**V3 — glyph anchor convention.** `Hud_Glyph` gained signed `originX/originY`
(`src/engine/hud/hud.h:197-201`). The SFD reader stores the signed `int16` at frame `+4/+6`
(`src/engine/render/sprite/sprite.c:230-231`), and `Hud_GlyphFromSprite` carries them through
(`src/engine/hud/hud_glyphs.c:83-84`). `Hud_DrawGlyph` blits at
`x - originX, y - originY` (`src/engine/hud/hud.c:211`). This matches retail:
`DR_DrawResource` (`0x434a10`) `movsx`-loads `[sprite+4]`/`[sprite+6]` and `fsub`-subtracts
them from the scaled draw coordinate (`0x434a2a`, `0x434a57`, `0x434a8d`), the same convention
`sfd.md` pins for `DR_Blit` (`drawX − p[2]`). The digit path deliberately stays un-anchored:
`Hud_DrawDigits` uses the pen and `Hud_DigitFontFromSFD` forces origin 0
(`src/engine/hud/hud.c:389-398`), preserving the pinned digit layout.

**V4 — placeholder seam** (`Hud_DrawIcon` → `Hud_DrawIconPlaceholder`) is clearly disclosed
and the clipping path is guard-clean in tests.

**V5 — suite/build/boundary/headless all green** (details below).

## Findings

### F1 (High) — scroll-pin is off by one vs retail, and the tests encode the error

Retail (`FUN_0041d090` `0x41d0bb-0x41d0f5`; identical in `tnp_decompiled.c:25871-25887`):

- pull, entered when `current-1 < top`, decrements until it stops → **`top = current - 1`**
- push, entered when `current+1 >= top+6`, increments until it stops → **`top = current - 4`**
- net effect: the current row is kept at **row 1** (pull) or **row 4** (push) of the six-row
  window — one row of context is always left above and below. `top` may legitimately become
  **−1** (current 0 with top>0), and the draw loop simply skips the negative row.

The port (`src/engine/hud/hud_icons.c:101-113`) matches the *conditions* but assigns the
wrong targets: `top = current` (pull) and `top = current - 5` (push), then clamps `top >= 0`.
That pins the selection to row 0 / row 5 instead of retail's rows 1 / 4 and cannot represent
the negative-top peek. The header doc (`src/engine/hud/hud_icons.h:152-157`) is doubly wrong
(it uses strict `<` / `>` and says push makes current "last").

Retail vs port vs test (`src/engine/hud/tests/hud_icons_test.c:299-315`; frames test
`src/engine/hud/tests/hud_frames_test.c:377-384`):

| case | retail top | port top | test asserts |
|---|---|---|---|
| current 2, top 0 | 0 | 0 | 0 ✅ |
| current 5, top 0 | **1** | 0 | 0 ❌ |
| current 6, top 0 | **2** | 1 | 1 ❌ |
| current 7, top 0 | **3** | 2 | 2 ❌ |
| current 0, top 3 | **−1** | 0 | 0 ❌ |
| current 2, top 4 | **1** | 2 | 2 ❌ |

So five of six assertions are wrong, and the frames test's premise "drawn rows are 2..7"
(`hud_frames_test.c:377`) is wrong: retail draws `3..7` (five valid rows). The tests therefore
*lock in* the bug rather than catch it. Fix: implement `current-1`/`current-4`, let the window
start at a negative top and skip row 0, and rewrite the assertions (including current 7 →
top 3).

### F2 (Medium) — "highlight fill not pinned" is false; the highlight is omitted

At `0x41d131-0x41d152` the current-row highlight is a filled rectangle:

```
mov ecx,[ebp+0x4ef1f4]   ; hl[i].y
mov eax,[ebp+0x4ef1f0]   ; hl[i].x
push 0xe9                ; palette index  ← literal
lea edx,[ecx+edi+0x11]   ; y1 = hl.y+ovY+0x11
lea edx,[eax+ebx+0x3c]   ; x1 = hl.x+ovX+0x3c
push …                   ; call 0x437f70 (scaled fill) with (x0,y0,x1,y1,0xe9)
```

`0x437f70` fills the clamped box with `arg5 & 0xff`. The fill colour (`0xe9`) and the box
size (`60×17`) are recovered, contrary to `src/engine/hud/hud_icons.h:135-137` and
`src/engine/hud/hud_frames.h:156-157`. `Hud_DrawWeaponList` also never reads `hlX/hlY`
(`src/engine/hud/hud_frames.c:263-305`). Either paint the pinned box (gated on
`rows[i].listIndex == stat->currentWeaponIndex`) or correct the seam claim; the current
wording overstates what is unknown.

### F3 (Low) — doc/logic contradictions around the pin

`hud_icons.h:154-155` documents `<` / `>` and "push so current is last", contradicting both the
code (`<=` / `>=`) and retail (`current-1` / `current-4`). `hud_icons.c:99-100` comment says
"pull top down to current", describing the buggy action.

### F4 (Low, test integrity) — uninitialized `Hud_Glyph` origin in a test

`src/engine/hud/tests/hud_icons_test.c:244` builds `Hud_Glyph g` with `width/height/pixels`
only; the new `originX/originY` are left uninitialized and `Hud_DrawIcon` → `Hud_DrawGlyph`
reads them. It passes only because the stack happens to be zero — undefined behaviour, and a
reminder that every aggregate `Hud_Glyph` initializer now needs the two new fields. Zero-init
the struct.

### F5 (Low, docs) — README is stale

`src/engine/hud/README.md:325` still says the six-row weapon list "is **not** drawn" and
`:334` says the `originX/originY` anchor "is not applied — `Hud_Glyph` carries no anchor
field." Both are now false. (`README:334` also attributes the anchor to `DR_Blit`; the icon
path actually uses `DR_DrawResource` — same subtraction, imprecise citation.)

### F6 (Informational) — not integrated

Every caller of `Hud_DrawWeaponList` / `Hud_WeaponListScrollPin` / `Hud_Icons_Connect` is in
tests; the engine diff in this worktree is particle-only (`engine_frame.c`,
`engine_subsystems.c`), and the headless run reports "SCRIPTS.RPC unavailable". Runtime HUD
output is unchanged. If the intent was to make the list live, the wiring is still missing; if
not, that should be stated.

## Checks run

| command | result |
|---|---|
| `make -C src/engine/hud/tests check` | exit 0 — selftest 72/72, player 16, effects 144, icons 52, text 75, frames guard 36, frames real 55, glyphs 13; 0 failures |
| `make -C src/engine run` (`./tnp_engine --frames 3`) | exit 0 — headless, 3 frames, no fault |
| `make -C src/engine boundary` | exit 0 — "PAL boundary OK" |
| `sh src/asset/tests/check_engine_boundary.sh` | exit 0 — "BOUNDARY OK" |

## Notes / not re-derived

- The "1955/6730 frames with negative origin" claim in `hud.h` is sourced from
  `research/notes/formats/sfd.md` and was not independently re-counted; it is not load-bearing
  for the anchor-subtraction result (which is pinned by `DR_DrawResource`).
- Tests exercise the anchor at the glyph level (`hud_selftest` origin (3,4) and (−2,−2)) and
  the SFD parse (`hud_glyphs_test` origin (1,2)), but no end-to-end icon test uses a real
  nonzero-origin frame; the real-tier glyphs are not asserted to have nonzero origins.

## Required changes before this is trusted

1. Fix `Hud_WeaponListScrollPin` to `top = current-1` / `top = current-4`; make the window
   model accept a negative `top` and skip the out-of-range row; rewrite the pin tests to the
   retail values (5/6 cases above, and current 7 → top 3).
2. Draw the pinned highlight (`0xe9`, box `(hl+overlay)` to `+60,+17`, current row only) or
   correct the "fill not pinned" claim in both headers.
3. Reconcile `hud_icons.h`/`hud_icons.c` comments with the corrected algorithm.
4. Zero-init the `Hud_Glyph` in `hud_icons_test.c:244`.
5. Update `src/engine/hud/README.md` (list is drawn; anchor is applied).

---

## Re-check 2026-12-08 — HUD F1/F2

Verifier: **deepseek-v4.1-flash high**. Read-only; no Ghidra; only this note appended.
Tree: uncommitted working-tree changes (`git diff --name-only`).

**F1 (scroll-pin) — RESOLVED in code + tests.**
- `hud_icons.c:101-106`: pull `top = current-1`; push `top = current-4`
  (`HUD_WEAPON_VISIBLE-2`); conditions `current<=top` / `current>=top+5`; no `>=0`
  clamp, so a negative top is representable.
- `Hud_VisibleWeaponWindow` (`hud_icons.c:42-53`): six fixed slots, per-slot `valid`,
  `listIndex = top+i`, no compaction; a negative top leaves leading slots invalid.
- Tests: `hud_icons_test.c:303-318` asserts current2→0, current5→**1**, current6→2,
  current7→**3**, current0(top3)→**-1**, current2(top4)→1; window top=-4 → only rows
  4/5 valid (list 0/1). `hud_frames_test.c:349-387` asserts top=-1 (current0 at row1
  `(30,26)`) and current7→top3.

**F2 (highlight) — RESOLVED in code + test.**
- `hud_frames.c:293-305` paints a 60×17 box, palette `0xe9`, at
  `overlay+(hlX,hlY)` for the row whose `listIndex == currentWeaponIndex`.
- `hud_frames_test.c:364` asserts `px(1,19)==0xe9` (row1 hl origin `(0,18)`).

**Hud_Glyph origin zero-init — done.** `hud_frames.c:153-157` resets all five fields
before/after `provide`; `hud_icons_test.c:247`, `hud_selftest.c:321` + anchor test
`428-471`, `hud_glyphs_test.c` origin asserts all initialise the new fields.

**Carry-over finding (docs, not code) — stale prose contradicts the fixed code:**
- `hud_icons.h:109-117` still says the window `scrollTop` is "clamped to >= 0" — false.
- `hud_icons.h:135-137` still says the highlight fill "is NOT pinned … does not paint a
  coloured box" — false (0xe9/60×17 now painted).
- `hud_icons.h:151-159` still documents the OLD pin (`top=current`,
  `top=current-5`, "push so current is last", strict `<`/`>`).
- `hud_frames.h:156-157` still says "no highlight is painted (disclosed seam)".
- `README.md`: the table row was updated, but line 326 still says the six-row list is
  "**not** drawn" and 334-335 still say the anchor "is not applied — `Hud_Glyph`
  carries no anchor field".

**Engine caller / visibility seam — confirmed.** `Hud_DrawWeaponList` has no non-test
caller; `Hud_Icons_Connect` is wired in `engine_subsystems.c:745` (Hud_DrawIcons), but
the six-row list draw is not. README table discloses this.

**Checks.** `make -C src/engine/hud/tests check` PASS — selftest 0 fail, player 16,
effects 144, icons **52**, text 75, frames guard **37**, frames real **56**, glyphs
**13**; 0 failures. Counts match the claim (37+56 / 52 / 13).

**HUD verdict: PASS WITH FINDINGS** — F1 and F2 are resolved in implementation and
tests; the headers/README still assert the old (now-false) behaviour.

---

## Re-check 2026-12-08 — HUD doc fixes

Verifier: **deepseek-v4.1-flash high**. Read-only apart from this note; no Ghidra.

The four asserted doc facts are accurate in the changed docs and in the code:

- **Scroll pin rows 1..4 / negative top — accurate.** `hud_icons.h:151-158` documents
  `current-1` pull / `current-4` push, "may be negative", no `>=0` clamp; matches
  `hud_icons.c:91-113` and README:220. Tests (`hud_icons_test.c:303-325`): current2→0,
  current5→1, current6→2, current7→3, current0(top3)→−1, current2(top4)→1;
  `hud_frames_test.c` covers top=−1 and current7→3.
- **60x17 palette-0xe9 highlight — accurate.** `hud_icons.h:135-137`,
  `hud_frames.h:157-158`, README:220 state the pinned box; `hud_frames.c:293-305` paints
  60×17 `0xe9` at `overlay+(hlX,hlY)` for the row whose `listIndex==currentWeaponIndex`;
  the frames test asserts the highlight box (`px(1,19)==0xe9`).
- **SFD anchor applied — accurate in the primary docs and code.** `hud.h:189-192`
  documents the signed `originX/originY` subtracted by `Hud_DrawGlyph`; `hud.c:211` does
  `x - originX`, `hud_glyphs.c:83-84` carries the anchor from `sprite.c:230-231`
  (`+4/+6`), and README:335 states it is applied. (But see the stale block below.)
- **No engine caller for weaplist — accurate.** The only non-test caller touching the
  icon lane is `Hud_Icons_Connect` (`engine_subsystems.c:745`, installing
  `Hud_DrawIcons`); `Hud_DrawWeaponList` is called only from tests. README:220,
  `hud_icons.h:138`, `hud_frames.h:160-161` disclose this.

**Finding (docs, Low) — `hud.h` retains stale pre-fix prose that contradicts the above:**
- `hud.h:130-132`: "Hud_Glyph carries no anchor field, so the glyph's top-left is placed
  at the overlay origin and the per-frame anchor offset is a disclosed residual" — false:
  the field exists (`hud.h:201-202`) and is subtracted (`hud.c:211`). Directly contradicts
  "SFD anchor applied".
- `hud.h:133-135`: the six-row list "is NOT drawn here: its per-row positions come from
  the DAT_004ef088 table, whose values are not in the exports, so it stays a seam" — the
  values were recovered (README:326) and the list is drawn by `Hud_DrawWeaponList`; only
  the engine caller is absent.
- `hud.h:43`: field-position tables "DAT_004ef070.. whose values are not in the available
  exports" — now stale for the recovered weapon-list tables.

These lines sit outside the changed `hud.h` hunks (left unedited), so the specific doc
fixes are correct but the file as a whole is internally inconsistent.

**Checks.** `make -C src/engine/hud/tests check` PASS — selftest 0 fail, player 16,
effects 144, icons 52, text 75, frames guard 37, frames real 56, glyphs 13; 0 failures.
Engine up to date; `make -C src/engine boundary` + `check_engine_boundary.sh` OK; headless
`./src/engine/tnp_engine --frames 3` exit 0.

**HUD verdict: PASS WITH FINDINGS** — the four doc facts are accurate in the changed docs
and code; `hud.h:43,130-135` still carry contradictory pre-fix prose.
