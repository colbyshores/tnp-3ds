# Phase 3 C11 — HUD prototype adversarial audit

**Reviewer model:** `litellm/deepseek-v4.1-flash` (per session header).
**Scope:** `src/engine/hud/hud.c`, `src/engine/hud/hud.h`, `src/engine/hud/README.md` only.
No decompile, no other notes, no tests, no git. Nothing outside these three files was read or searched.

**Method limitation (must be read with the verdict).** Every "pinned" claim in the README/hdr rests on
`tnp_decompiled.c` line numbers, addresses, `formats/sfd.md`, `textures.md`, and a reference PNG. None of
those are in scope, so I can verify **internal consistency and code behaviour only** — not that the
decompile actually says what the lane says. The "pinned" table is therefore *uncorroborated by this
review*, not confirmed. The lane's correction of `FUN_0048bd30` is likewise asserted, not checkable here.

---

## Verdict summary

| # | Question | Verdict |
|---|---|---|
| 1 | Clear separation of PINNED vs PLACEHOLDER? | **P** — mostly disciplined; two leaks. |
| 2 | Anything presented as pinned that the README contradicts (or a real impl hidden as placeholder)? | **P** — two concrete contradictions (armor, advance). If a binary gate is required, the armor row is **R**. |
| 3 | Containment in `[0,w)×[0,h)`, NULL, w/h edges, `%03d` extremes | **P** — correct for sane buffers; int-index overflow defeats the unconditional promise. |
| 4 | `.sfd` parser bounds correctness / 10-frames-at-`char-'0'` assumption | **P** — safe on LP64; 32-bit `size_t` overflow and a wrong advance rule. |

**Main point — is the placeholder/pinned labelling honest?** Directionally yes, but **not clean enough to
pass as-is**. The placeholders that are most likely to be mistaken for recovered data (3×5 font, rectangle
panels, field positions, ink indices) are *candidly* labelled PORT DECISION with reasons. That is the good
part. The failures are narrower but material: the armor field is drawn as a native `%03d` number and
described that way in `hud.h`, while the README explicitly says the original armor is a pcode
`TranslateArmorToPDDAnim` icon and **not** a native numeric; and "advance = frame width" is asserted as
pinned but the code advances by the **maximum** width across all ten glyphs.

---

## Item 1 — Pinned vs placeholder separation

**Verdict: P.**

Cleanly separated:

- Built-in 3×5 font is branded a placeholder everywhere it is defined: `hud.c:18-24` ("legible
  placeholder, NOT the game's font"), `hud.h:155-159`, README §2 (`PORT DECISION placeholder`).
- Panel rectangles are branded placeholder with the reason: `hud.c:182-186`, `hud.c:225`, README §2.
- Field positions and inks are branded `PORT DECISION` with the exact reason (static-table values absent;
  colours baked into `.sfd`): `hud.h:76-115`, README §2/§3.
- `%03d`, index-0 transparency, and the `.sfd` container are implemented and labelled pinned:
  `hud.c:88-123`, `hud.c:125-176`, `hud.c:261-311`, README §1/§2.

Leaks:

1. **Armor is a numeric `%03d` field in the code but not in the README's model of the original.**
   `hud.c:240-241` draws `st->armor` through `Hud_DrawDigits(..., 3, ...)`; `hud.h:131` comments it
   `/* drawn "%03d" (green) */`; `hud.h:30-31` calls the lane "the three numeric fields (health / ammo /
   armor)". The README says the opposite about the original: `README.md:69-76` ("armor ... is **not** a
   native `%03d` numeric field") and `README.md:93` ("Armor field — placeholder / OPEN"). The README is
   honest that the *lane's* armor is a placeholder, but `hud.h`'s unqualified "drawn `%03d`" reads as a
   recovered fact. That is the one place a guess is dressed as fact.
2. **Advance rule.** `hud.h:146-149` promises a "per-digit horizontal advance" and says the real advance
   is "the glyph frame width"; README.md:59/86 repeats "advance = frame width". The parser instead sets a
   single font-wide `advance = max(width over digits 0..9)` (`hud.c:304-309`) and the drawer uses that one
   value for every glyph (`hud.c:159,165,173`). For the monospaced 6×7 `hlthfnt` this happens to coincide,
   so no visible defect on the one pinned sheet — but the API/README claim is stronger than the code.

No case found of a real recovered implementation being hidden behind a "placeholder" label. The
`%03d`/blit/parser code is real and correctly labelled implemented; the placeholder surface is declared.

---

## Item 2 — Contradictions between "pinned" and the README / code

**Verdict: P (two confirmed contradictions; armor is the decisive one).**

| Contradiction | Where |
|---|---|
| Armor drawn and documented as a native `%03d` field | code/`hud.h`: `hud.c:240-241`, `hud.h:30-31`, `hud.h:131` vs README `README.md:69-76,93,113-115` |
| "advance = frame width" pinned vs code advances by max width | README `README.md:59,86`; `hud.h:146-149` vs `hud.c:304-309`, used at `hud.c:159,165,173` |
| `%03d` emulation does not match C `%03d` for negatives | `hud.c:137-139` clamps to 0 → "(none)000"; C prints `-05`. Disclosed at `README.md:149` and `hud.h:202-203`, so this is an over-broad table label, not a hidden defect. |

Everything else checked is internally consistent: the "nine overlays" arithmetic in README §0 is
correct (3 pdd + 2 weapcur + 1 weaplist + 2 itemcur + 1 itemlist = 9); health/ammo as native `%03d` is
stated consistently in hdr and README; positions/inks/panel are consistently called PORT DECISION. The
correction of `FUN_0048bd30` is consistently stated in `hud.h:22-27` and `README.md:36-47` — I cannot
confirm the decompiled body, only that the lane does not use that name in code.

---

## Item 3 — Containment and `%03d` extremes

**Verdict: P.**

Safe by construction for normal buffers:

- `Hud_Draw` rejects `fb == NULL`, `w <= 0`, `h <= 0`, `st == NULL` (`hud.c:220-222`).
- `Hud_DrawDigits` independently rejects the same framebuffer preconditions (`hud.c:134-136`).
- `hud_blit_glyph` clips every pixel: `py`/`px` edge checks at `hud.c:105` and `hud.c:111`; the write at
  `hud.c:118` can only execute for in-range coordinates.
- `hud_draw_panel` clips identically at `hud.c:194` and `hud.c:200`; zero/negative dimensions simply skip.
- `value < 0` is clamped **before** any negation (`hud.c:137-139`), so `INT_MIN` cannot overflow.
- The decimal loop uses `tmp[16]`/`buf[16]` with a bound `t < (int)sizeof(tmp)` (`hud.c:148-157`). An
  `int` needs at most 10 digits, so any value including >999 is safe; >999 simply emits more glyphs
  (4+ digits), and the per-pixel clip keeps them in-bounds. **Digit magnitude cannot overflow a caller
  buffer.**

Weaknesses that stop an unconditional "never outside [0,w)×[0,h)":

1. **Signed-int index overflow.** `fb[py * w + px]` (`hud.c:118`, `hud.c:203`) multiplies `int * int`.
   If `w*h > INT_MAX` (large framebuffer), `py*w+px` overflows (UB) and can address outside the buffer
   even though `py< h` and `px< w` hold. The guarantee is true only while `w*h` fits `int`.
2. **`long` is not 64-bit on LLP64/Windows.** `hud_sx`/`hud_sy` use `(long)v * w`
   (`hud.c:213-214`); on a Windows target `long` is 32-bit and large `w`/`h` can overflow the map
   (negative coordinates then clip, so this is a mapping bug, not directly an OOB write).
3. **`minDigits` is unbounded.** `pad = minDigits - n` and the loop `hud.c:162-166` run
   `minDigits` iterations and repeatedly `px += adv`; a caller passing a huge `minDigits` causes a
   near-hang and eventual signed overflow of `px` (UB). No framebuffer overflow, but not robust.
4. **Caller-supplied `Hud_Glyph` has no pixel length.** If `width`/`height` disagree with the `pixels`
   allocation, `g->pixels[r * g->width + c]` (`hud.c:114`) reads OOB. The parser always builds a
   consistent glyph; the public `Hud_DrawDigits` accepts arbitrary fonts, so this is a trust-boundary
   gap, not a parser bug.

---

## Item 4 — `Hud_DigitFontFromSFD` parser

**Verdict: P.**

Correct / well-bounded on LP64:

- Rejects NULL, `size < 8`, `count < 1`, `count > 4096` (`hud.c:267-273`).
- Verifies the offset table fits: `4 + 4*count <= size` (`hud.c:274-277`).
- Requires an index for `'9'`: `count > 0x39 - firstChar` (`hud.c:278-281`), and re-checks each computed
  `idx` against `count` (`hud.c:286-288`) — so a `firstChar > '0'` correctly fails (that sheet cannot
  contain `'0'` at a non-negative index).
- Every frame offset is checked `off >= 0` and `off + 8 <= size` (`hud.c:289-292`); the pixel region is
  checked `off + 8 + gw*gh <= size` (`hud.c:298-300`). On 64-bit `size_t` these are sound.
- It **does** assume digit `d` lives at index `(0x30 + d) - firstChar` (`hud.c:283-284`) — i.e. the
  10-frames-at-`char-'0'` convention for `firstChar == '0'`. That is documented (`hud.h:214-219`), and
  extra frames beyond the ten digits are tolerated. Fine.

Defects / limits:

1. **32-bit `size_t` overflow.** On a 32-bit build, `(size_t)gw*(size_t)gh` plus `(size_t)off + 8` can
   wrap (`hud.c:298`), letting a malformed frame pass the size test; `hud_blit_glyph` would then read
   past the blob. On LP64 this cannot wrap. A 64-bit intermediate would close it.
2. **Dead validation.** `if (gw < 0 || gh < 0)` (`hud.c:295`) is unreachable: the values come from
   `uint16_t` casts to non-negative `int`. It signals intended range checking that is not happening
   (e.g. a sane `1..4096` width/height cap is absent).
3. **Advance is max-width, not per-frame.** Same defect as Item 1: `out->advance = maxw`
   (`hud.c:308-309`) is a font-wide value; the README says per-frame width. Correct only for a monospaced
   sheet. The struct (`hud.h:150-153`) cannot express per-digit advances, so the "per-digit" comment at
   `hud.h:146` is false.
4. **`firstChar` edge.** `0x39 - firstChar` (`hud.c:279`) is signed and can overflow for `INT_MIN`
   `firstChar`. Caller-controlled; low severity, but an explicit range check is cheap.
5. **No aliasing/overlap validation.** An `off` that lands inside the offset table or a frame header
   that overlaps another is accepted (still in-blob, so no OOB — logical trust only).

---

## Numbered corrections (priority order)

1. **Fix the armor labelling (honesty, highest).** `hud.h:131` and `hud.c:240-241`: either stop drawing
   armor as a numeric `%03d` field, or mark it at the point of use as
   `/* PLACEHOLDER — original is TranslateArmorToPDDAnim icon, not a native number */` and delete the
   unqualified "three numeric fields (health/ammo/armor)" framing at `hud.h:30-31`. Make `hud.h` agree with
   `README.md:69-76,93`.
2. **Reconcile the advance rule.** Either add `int advance[10]` to `Hud_DigitFont` and use
   `f->advance[d]` in `Hud_DrawDigits`, or downgrade the claim: `README.md:59,86` and `hud.h:146-149`
   should say "advance = **max** frame width on the monospaced 6×7 sheet", and `hud.c:308-309` should be
   commented as a deliberate monospace assumption. Do not leave "per-digit" in the header while the struct
   has one `advance`.
3. **Qualify the `%03d` label** (`README.md:85`, `hud.h:201-203`): state that this emulates `%03d` for
   non-negative values and *clamps* negatives (C would print `-05`), so the table does not overclaim exact
   CRT semantics.
4. **Harden framebuffer indexing**: use `size_t` for `py * (size_t)w + px` at `hud.c:118` and
   `hud.c:203`, and guard `w*h` (or document the `w*h <= INT_MAX` precondition).
5. **Use a 64-bit intermediate in `hud_sx`/`hud_sy`** (`hud.c:213-214`) instead of `long`, for LLP64
   targets.
6. **Bound `minDigits`** (e.g. clamp to the number of glyphs that fit in `w`, or reject `> some cap`) and
   avoid unchecked `px += adv` overflow at `hud.c:165,173`.
7. **Overflow-check the frame region in the parser**: compute `off + 8 + gw*gh` in `uint64_t`/checked
   `size_t` (`hud.c:298`); replace the dead `gw<0||gh<0` check (`hud.c:295`) with real caps
   (e.g. `1..4096`), or explicitly document that zero-size frames are accepted; add a `firstChar` range
   check before `0x39 - firstChar` (`hud.c:279`).
8. **Document glyph/pixel ownership** for `Hud_DrawDigits` (`hud.h:139-143`) and the font pointer stored by
   `Hud_SetStyle` (`hud.h:176-177`): the struct is copied but the font and `pixels` are borrowed
   (zero-copy), so the caller must keep them alive; a `pixels` length field would let the blitter reject a
   malformed hand-built glyph.
9. **State the review limitation in the lane docs**: the decompile addresses/line cites and `formats/sfd.md`
   claims in `README.md` §1 were not independently verified in this audit; the README should not imply they
   were.

**Unverifiable in this review (recorded, not scored):** README's 39-check result, the `371`/`544` byte
file-size claim, the `.bar`-absence search, the reference-PNG reading, and every `tnp_decompiled.c`
address/line citation.
