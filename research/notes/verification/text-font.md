# Text / `.sfd` font lane — adversarial verification

| | |
|---|---|
| Date | 2026-12-04 |
| Verifier model | `litellm/deepseek-v4.1-flash` (adversarial pass) |
| Scope | `src/engine/text/text.c`, `src/engine/text/text.h`, `src/engine/text/tests/text_selftest.c`, `src/engine/text/tests/Makefile`; authority `research/notes/formats/sfd.md` §1/§3/§5 and `Hud_DigitFontFromSFD` (`src/engine/hud/hud.c:261`); consumer `src/engine/menu/menu.c:48-183` |
| Authority | `sfd.md` §1 (layout), §1.3 (signed origins), §1.4 (transparent 0), §3 (`DR_DrawFont` advance = frame width); `Hud_DigitFontFromSFD` bounds model |
| Report file | `research/notes/verification/text-font.md` (only file written; no git, vault, or Ghidra touched) |

## Verdict

**CONDITIONAL FAIL.** The parser and drawer are functionally sound: the synthetic blob is a faithful little-endian SFD, all bounds checks that matter are present, draw clipping / transparent-0 / ink override / advance behave as documented, and both real sheets load and draw. But two integration/contract problems are real and one gate is currently red: `make -C src/engine boundary` **fails** because the allowlist was not extended for `Text_*` and `strncat`; `Text_FontFree` cannot distinguish a caller-owned `Text_FontFromSFD` blob from an owned `Text_FontLoad` blob and will free caller memory; and a parse failure leaves `out->blob` dangling (a double-free hazard for a caller that frees after a failed load).

Counts: **0 High, 3 Medium, 5 Low, 2 Info.**

## Findings

| ID | Sev | Finding | Evidence | Authority |
|---|---|---|---|---|
| T1 | **Medium** | `make -C src/engine boundary` is red. It reports `Text_Draw`, `Text_FontFree`, `Text_FontLoad`, and `strncat` as platform violations because the allowlist regex was not widened. The new lane is therefore outside the standing boundary gate, and a future genuine violation would be masked by this known failure. | `src/engine/Makefile:59-65`; `nm -u menu/menu.o` → `U strncat`, `U Text_Draw`, `U Text_FontFree`, `U Text_FontLoad`; consumers at `menu/menu.c:48,54,173,180,183`, `strncat` at `menu/menu.c:178-179`. | engine Makefile header ("fails if any is not …"), §boundary policy |
| T2 | **Medium** | Ownership is not discriminated. `Text_FontFree` frees `font->blob` whenever it is non-NULL, but `Text_FontFromSFD` sets `out->blob = blob` (caller-owned, `text.c:33`) with no marker. The documented "caller-owned must not be freed" contract is therefore unenforceable — calling `Text_FontFree` on a `FromSFD` font frees caller memory. | `text.c:33` (set unconditionally), `text.c:84-93` (free on any non-NULL `blob`), `text.h:39` / `text.h:47-50`. | task C; `text.h` ownership comment |
| T3 | **Medium** | Double-free hazard on parse failure. `Text_FontFromSFD` sets `out->blob = blob` at `text.c:33` before walking frames. If a frame is malformed, it returns 0 with `out->blob` still set; `Text_FontLoad` then calls `Resource_Free(buf)` (`text.c:76-79`) but leaves `out->blob` pointing at the freed buffer. A caller that frees `out` after a failed load double-frees. (Current `Menu_Shutdown` is guarded by `g_font_ok`, so it is latent, not live.) | `text.c:33,43-52,76-79,84-90`; `menu/menu.c:48,51-56`; `resource.h:157-159` (NULL no-op, non-NULL freed). | task C; `resource.h` ownership |
| T4 | Low | `originX`/`originY` are parsed as unsigned. `text_le16` returns `0..65535` and is assigned straight to `int`, but `sfd.md` §1.3 says origins are **signed** `int16` (1,955/6,730 real frames have negative origins). Latent today because `Text_Draw` ignores origins, but any caller that aligns by origin gets `65535` instead of `-1`. | `text.c:8-11` (`text_le16` zero-extends), `text.c:47-48,56-57`; `text.h:35-36`. | `sfd.md` §1.3 |
| T5 | Low | The `gw < 0 || gh < 0` checks are dead code: `text_le16` returns an `int` derived from `uint16_t`, so it can never be negative. Harmless (oversized values are still caught by the `off+8+w*h > size` check), but misleading; either narrow to `int16_t` or drop the checks. Same pattern in `Hud_DigitFontFromSFD`, so this is a shared latent issue, not a regression. | `text.c:8-11,45-50`; `hud/hud.c:293-295`. | adversarial review of §A |
| T6 | Low | Silent truncation contradicts "parse a whole sheet". `count` is accepted up to 4096 (`text.c:28`), only the first `TEXT_MAX_GLYPHS` (256) are parsed (`text.c:39`), and `out->count` is clamped (`text.c:61`). Offsets beyond 256 are never validated, and the header/comment never states the 256-glyph cap. Fine for the shipped 94-glyph fonts; wrong for a general SFD parser. | `text.h:28`, `text.h:47-48`, `text.c:28,39,61`. | `sfd.md` §1 (no 256 cap) |
| T7 | Low | The standing `test` target never passes the VPK, so the real-font checks are skipped by default. `make … test` runs only 7 checks; the advertised 10-check run requires a manual argument. CI/the Makefile therefore never exercises `Text_FontLoad` or real sheets. | `tests/Makefile:16-17` (runs `./text_selftest` with no argv); `text_selftest.c:69` (`if (argc >= 2)`). | task D |
| T8 | Info | Real-font assertions are weak and one line is dead. `load scifnt.sfd` only checks `count>0 && lineHeight>0`; `draw a real string` only checks `n>0`; `console.sfd` checks `count>0`. None verify advance == frame width, measure/draw agreement, glyph identity, or origins on real data. `memset(fb,…)` at `text_selftest.c:76` is unused (the draw uses `big`). | `text_selftest.c:74-92`. | task D |
| T9 | Info | Mis-citation and a conditional guarantee. `text.h:7-8` cites §1/§5 for "container rules", but §5 is the census; the layout rule is §1 and advance is §3. `Text_Draw`'s "Never writes outside [0,w) x [0,h)" holds only while `y+gy`, `x+gx`, and `py*w` do not overflow `int` — true at 320×200, not a hard invariant for arbitrary sizes. | `text.h:7-8,60-63`; `text.c:140,145,148`. | `sfd.md` §1/§3 |
| T10 | Info | Theoretical integer-edge cases only: `py = y + gy` and `y += lineHeight` can overflow for extreme `y`; `(size_t)off + 8 + (size_t)gw*(size_t)gh` can wrap on a 32-bit `size_t` (max product 65535² = 4,294,836,225, plus `off+8`). Not reachable on the 64-bit build or framebuffers used here. | `text.c:51,140,130`. | architecture note |

## Verified (exact command results)

- `make -C src/engine/text/tests test` → **`7 checks, 0 failures`** (no VPK argument; the `argc >= 2` real-font branch is skipped — see T7).
- `make -C src/engine` → compiles `menu/menu.c` and links `tnp_engine`; **exit 0**.
- `make -C src/engine boundary` → **`VIOLATION: platform symbols in engine objects: strncat / Text_Draw / Text_FontFree / Text_FontLoad`**, `make: *** [Makefile:65: boundary] Error 1` (T1).
- `./src/engine/text/tests/text_selftest TC/TNP.VPK` → `INFO: RES: mounted TC/TNP.VPK (2169 entries, 31272814 bytes)`, then **`10 checks, 0 failures`** (7 synthetic + `load scifnt.sfd` + `draw a real string from scifnt.sfd` + `load console.sfd`).
- Code review confirms, for §A/§B: `count==0` rejected (`text.c:28`); negative and oversized offsets rejected (`text.c:43`); table fit checked (`text.c:30`); `off+8+w*h` checked with `w*h` in `size_t` (`text.c:51`); truncation to 256 is memory-safe (`text.c:39,61`); draw clips positive/negative (`text.c:141,146`), skips transparent 0, applies ink override, advances by frame width (`text.c:148,152`), resets on `\n`, advances unknown glyph by 1 (`text.c:134-137`); `Text_Measure` tracks the longest line with the same advance (`text.c:108-112`); `fb==NULL`, zero/negative `w`/`h` write nothing (`text.c:122,141,146`); `Text_FontLoad` frees the buffer on failure (`text.c:76-79`).
- Synthetic blob is a faithful parser input: `count=3`, offsets `16/28/40`, each frame `8 + 2*2` bytes tiling to the 52-byte blob, diagonal pixels `[1,0;0,1]`; the 7 synthetic checks would fail on an offset, stride, diagonal, clipping, ink, or advance bug.

## Not verified / out of scope

- **Malformed-resource behaviour** is reasoned, not executed: no corrupt `.sfd` was fed to `Text_FontLoad`, so T3 is a code-path finding, not an observed crash.
- **Real-sheet origins** were not decoded; T4's impact on `scifnt.sfd` / `console.sfd` (likely all-zero origins, hence latent) is unmeasured.
- **Large-framebuffer overflow** (T10) is not exercised; only the 320×200 / 8×6 paths were run.
- **ASan/UBSan** was not run; T2/T3 double-free behaviour is inferred from ownership rules, not instrumented.
- `Hud_DigitFontFromSFD` was compared, not re-audited; the shared dead `gw<0` check (T5) is noted, not re-verified.

## Overstated / stale claims

- `text.h:47-48` "Parse an uncompressed `.sfd` sheet" and `text.h:7` "parses a whole sheet" — false for `count > 256`; the parser silently truncates (T6).
- `text.h:39` "a loaded font owns its blob and frees it in `Text_FontFree`" — true only for `Text_FontLoad`; `Text_FontFree` has no way to know, so the statement reads as a guarantee the struct cannot express (T2).
- `text.h:60-61` "Never writes outside [0,w) x [0,h)" — conditional on no `int` overflow (T9).
- `text.h:7-8` cites `sfd.md §1/§5` for container rules; §5 is the census, not a rule (T9).

## Text fixes re-verification

| | |
|---|---|
| Date | 2026-12-04 (follow-up) |
| Verifier model | `litellm/deepseek-v4.1-flash` (adversarial pass) |
| Scope | `src/engine/text/text.c`, `text.h`, `tests/text_selftest.c`, `tests/Makefile`, `src/engine/Makefile:64-69` |
| Only file written | this file |

**Verdict: PASS.** All eight actionable findings (T1–T8) are resolved and verified; T9/T10 remain Info-only and were not in the fix scope.

| ID | Status | Re-verification |
|---|---|---|
| T1 | **Fixed / verified** | `make -C src/engine boundary` → `PAL boundary OK`. Allowlist diff is only `Text_`, `Menu_`, `strncat` (`Makefile:66-67`); no `SDL_`/`open`/`read`/`write`/`malloc`/`free`/`printf`/`puts` family added. Undefined symbols in the real `$(OBJS)` set contain none of those (`nm -u $(OBJS)` check). The `malloc`/`free`/`printf`/`puts` I first saw came from `hud/tests/hud_selftest.o`, which is **not** in `OBJS` — not a smuggle. |
| T2 | **Fixed / verified** | `TextFont.ownsBlob` (`text.h:48`); `FromSFD` sets `0` (`text.c:39`), `FontLoad` sets `1` (`text.c:84`), `FontFree` frees only when `blob && ownsBlob` (`text.c:92`). Stack font `f` (FromSFD) → `ownsBlob=0`, so a stray `FontFree` would not free the stack blob; the test never frees it. Menu's `g_font` (FontLoad) → `ownsBlob=1`, freed once in `Menu_Shutdown`. |
| T3 | **Fixed / verified** | Failure path frees `buf` then `memset(out, 0, sizeof(*out))` (`text.c:78-81`); `sizeof(*out)` is `sizeof(TextFont)`, so `blob`/`ownsBlob`/`glyphs` all cleared → no dangling blob, no double-free. A direct `FromSFD` mid-loop failure leaves `ownsBlob=0`, so a stray `FontFree` is a safe no-op on the caller buffer. |
| T4 | **Fixed / verified** | `text_le16s` returns `int16_t` (`text.c:9-12`); origins now signed (`text.c:49-50,58-59`), matching `sfd.md` §1.3. (uint16→int16 conversion is implementation-defined in theory but wraps on the target.) |
| T5 | **Fixed / verified** | `gw`/`gh` are signed int16 (`text.c:47-48`); `gw < 0 || gh < 0` now rejects negative dimensions before the `(size_t)gw*(size_t)gh` bound, so the check is meaningful and the size product cannot be fed a wrapped negative. |
| T6 | **Fixed / verified** | `text.h:19-20` documents the 256-glyph exposure cap; `text.h:8` "parses a whole sheet" left as-is but is now scoped by that note. |
| T7 | **Fixed / verified** | `tests/Makefile:11,18` default `VPK ?= ../../../../TC/TNP.VPK` and `test` passes it; `make test` now mounts the pack and runs the real-font branch. |
| T8 | **Fixed / verified (scifnt)** | `count >= 90 && lineHeight > 4` (`text_selftest.c:75`) and `n > 50` (`:81`) both pass on the real sheet. `console.sfd` still only checks `count > 0` (`:88`) — weak but non-blocking. |
| T9 | Open (Info) | `text.h:7-8` still cites §1/§5 for container rules; `Text_Draw` no-OOB guarantee still conditional on no `int` overflow. Not in fix scope. |
| T10 | Open (Info) | Theoretical `int`/32-bit-`size_t` overflow only; unchanged. |

**New-defect checks:** `ownsBlob` on the test stack font and Menu's loaded font are correct (above). `Text_FontFree` is idempotent: it clears `blob`/`ownsBlob` (`text.c:94-95`), so a double `FontFree` is a safe no-op. `memset` size and order are correct. Signed reads are correct for `<0` rejection and origin sign. Residual, not new: a second successful `Text_FontLoad` into an already-owning `TextFont` leaks the previous blob (pre-existing; no caller reuses a font this way).

**Exact command results**

- `make -C src/engine/text/tests test` → `INFO: RES: mounted ../../../../TC/TNP.VPK (2169 entries, 31272814 bytes)`; **`10 checks, 0 failures`**.
- `./src/engine/text/tests/text_selftest TC/TNP.VPK` → **`10 checks, 0 failures`**.
- `make -C src/engine boundary` → `engine-object undefined symbols:` / **`PAL boundary OK`**.
