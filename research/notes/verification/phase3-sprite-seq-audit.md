# Phase 3 — Sprite / .SEQ Adversarial Audit

Reviewer: `litellm/deepseek-v4.1-flash` (independent; model per session header).
Scope: `src/engine/render/sprite/sprite.c`, `sprite.h`, `src/engine/seq/seq.c`, `seq.h` only.
No decompile, tests, or other notes consulted.

Verdict legend: **P** = pass as written, **U** = unsupported / unverifiable in scope, **R** = reject / defect.

| # | Item | Verdict |
|---|------|---------|
| 1 | `.SFD` container parse (offsets/widths, RLE) | **U** (raw layout P; RLE absent) |
| 2 | `Sprite_DrawQuad` (colormap/Z/clip/orientations) | **P** (partial on orientations) |
| 3 | `seq.c` tables + state/frame/sfd lookup | **P**, arithmetic bounds **R** |
| 4 | Oracle non-hardcoding | **P** (code); values **U** |
| 5 | Buffer/offset bugs | **R** |

---

## 1. `.SFD` container parse — U (raw P, RLE unsupported)

- Frame count read as LE32 at blob+0 (`sprite.c:91`); offset table entry `i` at `blob + 4 + 4*i` (`sprite.c:100,119,223`). Matches pinned `{int32 count; int32 off[count]; frames}`.
- Per-frame record `w,h,ox,oy` read as signed LE16 at `off+0,2,4,6`, pixels at `off+8` (`sprite.c:109-110,226-232`). Widths/offsets correct for the pinned raw layout.
- First-offset invariant `off[0] == 4+4*count` (`sprite.c:100-104`) and contiguous tiling `off[i+1] == off[i] + 8 + w*h` (`sprite.c:116-124`) match the pinned rules.
- No magic/version field exists in the stated `.SFD` layout, so nothing is skipped/ignored there.
- **Defect:** the facts state *"some sheets are RLE-compressed on disk."* There is **no RLE flag, detection, or decoder anywhere** in the loader or sampler. `spr_validate` assumes stored bytes == `w*h` (`sprite.c:112-116`) and `Sprite_GetFrame` hands the caller a raw `pixels` pointer (`sprite.c:232`), which `spr_draw_span` indexes directly (`sprite.c:428`). Any RLE frame will therefore either fail tiling/EOF validation (`sprite.c:121,127`) or be sampled as garbage. This is unsupported, not merely unverified.

## 2. `Sprite_DrawQuad` — P (orientations partial)

- Per-pixel colormap: `color = cm[(size_t)row * 256 + texel]` (`sprite.c:432`), with `row` clamped to 63 when a table is installed (`sprite.c:595-597`). Correct.
- Strict Z: `if (!(z < ds->zbuf[...])) continue;` (`sprite.c:435-437`); writes Z only where a pixel is written (`sprite.c:441-442`). Correct strict rule.
- Transparent index 0 skips colour and Z (`sprite.c:429-430`). Correct.
- Clip safety: world near clip (`sprite.c:622`), four screen half-space clips at `[clipX0, clipX1+1]×[clipY0, clipY1+1]` (`sprite.c:671-678`), then integer clamps before every span (`sprite.c:466-467,508-509`). Within the quad, pixel indices are always inside the clip rect, so no OOB from the quad itself. Caveat: the code never validates that `ds->clipX1/clipY1` lie inside the framebuffer; a bad caller clip rect would OOB. That is a caller contract, not self-inflicted.
  - Minor: casts of interpolated texel coords `tu=(int)u; tv=(int)vv` (`sprite.c:421-422`) are done *before* clamping; a wildly out-of-range finite `u/v` is undefined behaviour on cast. Vertex finiteness is checked (`sprite.c:658-661`) but the per-pixel division `au/r` is not bounded before the cast.
- **Orientations are not all implemented:**
  - `SPRITE_TYPE_CAMERA` (4): real (`sprite.c:559-560`).
  - `SPRITE_TYPE_VERTICAL` (1): real cylinder billboard (`sprite.c:532-545`).
  - `SPRITE_TYPE_FLOOR` (2): implemented but **guessed** world-axis orientation (`sprite.c:547-552`), flagged as a port choice.
  - `SPRITE_TYPE_FULL` (0) and `SPRITE_TYPE_VECTOR` (3): **stubbed to camera-facing** (`sprite.c:553-561`). These need actor angles the API does not carry; documented, but not the original cases 0/3.

## 3. `seq.c` — P for lookups; arithmetic bounds R

- `Seq_StateFromName` linear-scans `g_animNames` with ASCII case-insensitive `seq_stricmp` (`seq.c:233-242`, `67-77`). Correct.
- `Seq_FrameForState` returns `g_animStart[state]` via `seq_read_frame` (`seq.c:256-262`); `Seq_FrameAt` bounds-checks against `g_frameCount` (`seq.c:264-270`). Correct.
- `Seq_SfdName` maps `sfdNameIndex < 0` to `"default"` and bounds-checks otherwise (`seq.c:272-281`). `-1 => default.sfd` satisfied (any negative also maps to default — acceptable).
- Frame record at stride 24: `sfdNameIndex +0`, `sfdFrameIndex +4`, `soundIndex +8`, `next +12`, `duration(float) +16`, `flags` low16 / `sprType` high16 (`seq.c:244-254`). Matches the stated field order/semantics.
- **Arithmetic defects (see item 5):** header offsets are only lower-bounded by `SEQ_HEADER_SIZE` and never upper-bounded by `size`; the frame table is never checked as `frameOff + frameCount*24 <= size`. Also, despite `seq.h:105-106` claiming "four-table arithmetic closure … at EOF", the walk never asserts `p == sfdOff` after sounds (`seq.c:150-161`), `p == frameOff` after SFD names (`seq.c:167-177`), or `p == size` after animations (`seq.c:192-211`). Only the animation start-frame indices are range-checked. The claimed closure is not implemented.

## 4. Oracle non-hardcoding — P (code), values U

- There is **no hardcoded type→frame/SFD table** in either file. The only literals are `SEQ_DEFAULT_SFD "default"` (`seq.h:70`), `"ANIMS.SEQ"` (`seq.h:74`), and the path pieces `"sprites\\"` / `".sfd"` (`seq.c:286-287`). No occurrence of `b_gurney_pillow`, `p_toilet`, `Sprite2c`, `Sprite1r`, `110`, `166`, `45`, or `53` as a result table.
- The chain is data-driven: `Seq_StateFromName` → `Seq_FrameForState` (start record) → `Seq_SfdName`/`Seq_NextFrame` → `Seq_SfdPath` → `Sprite_LoadSFD` + `Sprite_GetFrame(index)`. So `Sprite2c`@frame 2 and `Sprite1r`@frame 0 (and their 110×166 / 45×53 sizes) can only come from ANIMS.SEQ + the SFD, not the code.
- **U:** the *actual* values (110×166, 45×53) cannot be confirmed from these four source files; they depend on the shipped data. No hardcoding is present, but end-to-end correctness of the numbers is out of scope here.

## 5. Buffer / offset bugs — R

1. **OOB frame-table read (seq.c:141-148, 180, 246).** Validation checks `frameCount*24 <= size` but never `frameOff + frameCount*24 <= size`, and never `frameOff <= size`. A file with `frameOff` near EOF and `frameCount >= 1` passes init, then `seq_read_frame` reads 24 bytes at `g_frameTable + index*24` (`seq.c:246-253`) past the blob.
2. **Unbounded table offsets (seq.c:141-143).** `sndOff/sfdOff/animOff/frameOff` are only rejected when `< SEQ_HEADER_SIZE`; none is required `<= size`. With `sfdOff > size` and `sfdOff < frameOff`, the SFD loop dereferences `base+sfdOff` (`seq.c:172-176`). `base + enormous_offset` is also pointer UB.
3. **Missing adjacency = claimed closure absent (seq.c:150-211).** No `p == ...` termination checks; malformed-but-fitting tables pass.
4. **OOM leak (seq.c:183-191).** If `g_animNames` allocation succeeds and `g_animStart` fails, the successful pointer is set to NULL without `PAL_Mem_Free`; likewise the reverse. Leak on the OOM path.
5. **SFD RLE (sprite.c:112-127, 232, 428)** — as item 1: compressed frames rejected or sampled as garbage.
6. Minor: `sprite.c:421-426` clamps after `(int)` casts (UB for out-of-range finite floats); `sprite.c:466-467,508-509` trust the caller's clip rect to be inside the framebuffer.

---

## Numbered correction list

1. `seq.c:141-148` — add `frameOff <= size`, `sndOff <= size`, `sfdOff <= size`, `animOff <= size`, and `frameOff + (size_t)frameCount*24 <= size` (guard overflow). This stops the OOB in `seq_read_frame` (`seq.c:246`).
2. `seq.c:150-211` — enforce the claimed closure: after the sound walk require `p == base+sfdOff`; after SFD names require `p == base+frameOff` (or the true next-table offset); after anim names require `p == base+size`. Reject otherwise (or delete the header's "closure … at EOF" claim).
3. `seq.c:167` — bound the SFD-name walk by the *actual* next table offset, not unconditionally by `frameOff`, and `anim` by the actual following offset rather than `size`; then the adjacency checks in (2) hold regardless of physical table order.
4. `seq.c:183-191` — free a successfully allocated `g_animNames`/`g_animStart` before NULLing on partial OOM.
5. `sprite.c` loader — add RLE support: detect the compressed-sheet form, decode to a size-checked buffer (or reject compressed sheets with an explicit `Sprite_LastError`), and make `spr_validate`/`Sprite_GetFrame`/`spr_draw_span` agree on stored vs decoded byte counts. As written, RLE sheets are silently incompatible with the `w*h` tiling rule.
6. `sprite.c:553-561` — implement cases 0 (FULL) and 3 (VECTOR) against their required actor angle/vector, or fail/hard-document them as stubs at the API boundary instead of aliasing to camera-facing. Case 2 (FLOOR) is a port guess and should carry the same explicit caveat.
7. `sprite.c:421-426` — clamp `u,v` in float *before* casting to int (or reject non-finite/overflowing values) to avoid UB on the `(int)` conversion.
8. `sprite.c:439,442,466-467,508-509` — assert/guard `clipX0>=0`, `clipY0>=0`, `clipX1<fb->width`, `clipY1<fb->height` once in `Sprite_DrawQuad`, so a bad clip rect cannot OOB the framebuffer or Z buffer.
9. Cross-check `SEQ_OFF_*` / `SEQ_HEADER_SIZE` (`seq.c:13-23`) against `formats/seq.md`: the 12-byte descriptor stride and `0x34` header are assumed and not independently evidenced here; only `snd→sfd` and `sfd→frame` bounds are exercised.
