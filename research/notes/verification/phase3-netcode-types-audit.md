# Phase 3 netcode type-library — adversarial verification

**Reviewer provenance:** `litellm/deepseek-v4.1-flash` (independent adversarial pass; not the drafter).
Date 2026-12-01. Scope: ONLY `research/notes/types/netcode-types.h`,
`research/notes/types/netcode-types-audit.md`, and the pre-extracted slice
`/tmp/kilo/nc_evidence.md` (= `netcode.md` §6.2–6.4). No Ghidra, no `git`, no writes outside this
file. `netcode.md` and `verification/netcode-audit.md` were **not** opened; every claim that rests on
them is marked "out-of-slice, citation required" rather than assumed true.

**Deliverable verdict: USABLE-WITH-FIXES.** The sizes and the 176-byte baseline are right; there are
several real defects that must be corrected before a port relies on the mask/offset semantics (notably
a **yaw↔roll name swap**, the **`0x8000` mask-vs-polyobj-flag conflation**, a **wrong reliable-frame
offset**, the **30-vs-29 writer-bit count**, and an **incomplete baseline index map** that omits the
in-record `+0x2d` and `+0x62` byte fields).

---

## 1. Baseline size — ruling: 176 B (0xb0) is CORRECT; the 52-byte open tail is real

**Ruling: the per-client baseline record is genuinely 176 bytes, and the `open_7c[52]` region is
correct in size and belongs to this record.** The 124-byte reading is *not* the record size.

Exact evidence (`/tmp/kilo/nc_evidence.md`):

> `367: The server keeps a **per-client, per-entity baseline** (`float[31]`, 0xb0 = 176 bytes) that mirrors the`
> `368: client's view; the delta is `actor` vs `baseline`. The client keeps the same layout at`
> `369: `DAT_005253cc + entityIndex * 0xb0`, plus a second per-entity record at `DAT_005253d0 + entityIndex * 0x5c``
> `370: (92 bytes) holding local prediction state.`

This is decisive on three points:

1. The `0xb0 = 176` stride is explicitly attached to **the baseline record itself** ("the client keeps
   the same layout at `DAT_005253cc + entityIndex * 0xb0`") — not to an adjacent/different record.
2. The adjacent prediction record is separately named and a **different** size/stride
   (`DAT_005253d0 + entityIndex * 0x5c`, 92 B). So the 0xb0 does **not** belong to
   `net_entity_pred_t`, and the baseline cannot be 124 B while indexing at `idx*0xb0`.
3. Only 31 float *indices* are enumerated; that is an incomplete index map, not the record extent.
   31 floats = 124 = 0x7c, and 0xb0 − 0x7c = 0x34 = 52 B. The coordinator's `float f[31]` +
   `unsigned char open_7c[52]` = 176 B is the correct way to model a record known to be 176 B with
   only indices 0..0x1e mapped.

The open tail is moreover **substantively occupied**, not padding: evidence line 395 names
`0x1a, 0x1b, 0x1f..0x24` as "client-side interpolation state", and indices 0x1f..0x24 (bytes
0x7c..0x93) fall inside the 52-byte tail. So the tail is part of the same record.

**Caveats on the baseline (do not change the 176 ruling, but the model is under-specified):**

- The record is **not a pure `float[31]`**. Evidence gives byte-level in-record fields:
  line 384 `| +0x2d byte | +0x170 | frame sub-index | 0x2000` and line 392 `| +0x62 | +0x1b8 | int16 | 0x20000000`.
  Both are **baseline byte offsets within 0x7c** (0x2d = 45, 0x62 = 98), i.e. sub-float fields. The
  `.h` index map omits them, and worse, the `.h`/audit read `+0x2d` as an *actor* offset and push the
  "frame sub-index" into `net_entity_pred_t` as unpinned — that is a misread of the evidence. The
  frame sub-index is a proven in-record byte at baseline `+0x2d`, mask `0x2000`.
- The `.h` comment "Either there are 44 floats (indices `0x1e..0x2b`)" is an arithmetic typo:
  0x7c..0xaf is 13 more floats (0x1f..0x2b), i.e. 31 + 13 = 44 total, not "0x1e..0x2b".

**Conclusion:** 176 B stands; `open_7c[52]` is the right *size* and the right *ownership*, but the
52 B should not be labelled "unresolved": at least `+0x2d` (sub-index) and `+0x62` (+0x1b8 int16) are
provable from this very slice and must be pinned into the map.

---

## 2. Spot-check of "proven" rows (8 rows) against `/tmp/kilo/nc_evidence.md`

Legend: ✔ = corroborated by the slice at a known offset; ◐ = partially/indirectly corroborated;
✘ = contradicted or unsupported by the slice; — = out of slice.

| # | Row (claimed) | Slice evidence | Verdict |
|--:|---------------|----------------|---------|
| 1 | `net_reliable_frame_t` 7-B header `{u8 class@0, u32 seq@?, u16 len@?}` | **Not in slice** (slice is §6.2–6.4). Internal check: `sizeof==12`, C offsets class=0/seq=4/len=8; a 7-B wire requires 0/1/5. `.h` comments say `seq +0x04`, `len +0x06` → self-contradictory (8 B, not 7). | ✘ (comments wrong; proof out-of-slice) |
| 2 | `net_entity_delta_block_t` mask@0 `MSG_WL`, entityIndex `MSG_RS`, then `MSG_WBUF` | lines 358–360: `MSG_WL(mask)`, `MSG_RS/SB(entityIndex)`, `MSG_WBUF(payload)`; reader `MSG_RL, MSG_RS` line 363 | ✔ |
| 3 | `net_entity_update_hdr_t` `frac` = `MSG_WFrac8` before the entity loop | line 356 `MSG_WFrac8(sb, frac)` then `for each entity:` | ◐ (`frac` role ✔; class/type/`0x2d`/secFlags/entityCount offsets come from §6.1, outside slice) |
| 4 | delta `0x2` origin.x = `MSG_WF` (4 B) | lines 406–408 origin.x/y/z `MSG_WF` | ✔ |
| 5 | delta `0x400` radius+height = 2×`MSG_WI8`, or 2×`MSG_WF` when `0x400000` (2 B vs 8 B) | line 413 + line 385: "2 × MSG_WI8 … uses 2 × MSG_WF if either exceeds 255.0" | ✔ |
| 6 | delta `0x800` +0xe4 = `MSG_WFrac8`, or `MSG_WF` when `0x800000` (1 B vs 4 B) | line 414 + line 387: "MSG_WFrac8 … uses MSG_WF if outside [0,1]" | ✔ |
| 7 | delta `0x2000` frame+sub-index = 1 B `(sub<<3)|(frame&7)` | line 416 + line 384 | ✔ (but the frame-source cvar `DAT_006c18cc==0 ? actor[+0x130] : realtime` is omitted — see §3) |
| 8 | precision flag `0x80000000` set by writer, reader branches on it for all 3 angles | lines 409–411: "sets 0x80000000 when the 16-bit form is used"; trigger is actor flag `0x8000` (polyobj) | ◐ (behaviour ✔; the writer's trigger — actor polyobj flag `0x8000` — is missing from the `.h`, and that omission collides with defect #3 below) |
| 9 | `net_transport_vtbl_t` 18 slots / 72 B | **Not in slice**; `sizeof==72` correct under `-m32`. Slot semantics unverifiable here. | — (size ✔, semantics out-of-slice) |

**Defects that fall straight out of the spot-check (not in the 8 rows above, but decisive):**

- **D1 — yaw/roll names are swapped.** Slice: line 377 `idx 3 | +0xa4 | **yaw** | 0x80`; line 379
  `idx 5 | +0xac | **roll** | 0x20`; §6.3 line 409 `0x20 | **roll**`, line 411 `0x80 | **yaw**`.
  The `.h` instead writes `0x20 yaw +0xac` and `0x80 roll +0xa4` (and repeats it in the baseline map
  and the "wire order" comment `yaw → pitch → roll`). The **offset↔mask pairing is right; the
  yaw/roll *names* are inverted**, and the stated wire order should be **roll(0x20) → pitch(0x40) →
  yaw(0x80)**, not yaw→pitch→roll. This is exactly the "backwards name assignment" the AGENTS gate
  exists to stop.
- **D2 — `0x8000` is conflated.** The `.h`/audit invent a *mask* bit `0x00008000` = "READER-ONLY
  `MSG_RL` then discarded". The slice has **no mask bit 0x8000 at all**; its only `0x8000` is the
  **actor polyobj flag** that selects the 16-bit angle form (lines 409–411: "or `MSG_WA16` if flag
  `0x8000` (polyobj)"). The "reader-only MSG_RL 0x8000" claim is unsourced in this slice and is most
  likely a conflation of the polyobj flag with a mask bit. At minimum it must cite
  `netcode-audit.md` (out of my permitted evidence) and be re-derived; it should not stay "proven/-1
  of the 3 reader-only rows" until it is.
- **D3 — writer-bit count.** `.h` lines 218–220/234 say "30 writer-settable + 2 reader-only (+1
  unused)". Counting the `.h`'s own legend (bits `0x1,0x2,0x4,0x8,0x20,0x40,0x80,0x100,0x200,0x400,
  0x800,0x1000,0x2000,0x4000,0x10000,0x20000,0x40000,0x80000,0x100000,0x200000,0x400000,0x800000,
  0x1000000,0x2000000,0x4000000,0x8000000,0x20000000,0x40000000,0x80000000`) gives **29**, not 30.
  The audit's own §2.10 count-note already admits "29 writer + 2 reader-only + 1 unused = 32". The
  `.h` must say **29**, matching its own table.

---

## 3. Sizes / padding — measured under `gcc -m32`

Command: `gcc -m32 -I research/notes/types -Wall` on a temp `.c` that `#include`s the header (no repo
file created). Results:

| struct | sizeof | expected | OK |
|--------|-------:|---------:|---|
| `sizebuf_t` | 16 | 16 | ✔ |
| `net_huff_frame_t` | 1 | 1 | ✔ |
| `huff_node_t` | 16 | 16 | ✔ |
| `huff_enc_t` | 8 | 8 | ✔ |
| `net_reliable_frame_t` | **12** | 12 (7-B wire) | ✔ size, **✘ offsets in comments** |
| `net_seq_cell_t` | 8 | 8 | ✔ |
| `net_resend_rec_t` | 32 | 32 | ✔ |
| `net_transport_vtbl_t` | 72 | 72 | ✔ |
| `net_player_t` | **304** | 304 | ✔ |
| `net_entity_delta_t` | 4 | mask only | ✔ (wire; conditional fields follow) |
| `net_entity_delta_block_t` | 8 | 6-B wire | ✔ size, padding expected |
| `net_entity_update_hdr_t` | 8 | 6-B wire | ✔ size, padding expected |
| `entity_baseline_t` | **176** | 176 | ✔ |
| `net_entity_pred_t` | **92** | 92 | ✔ |

Offset facts from `offsetof`: `net_player_t.ctx120=288 (0x120)`, `pad124=292`; `entity_baseline_t.open_7c=124 (0x7c)`;
`net_reliable_frame_t` class=0, seq=4, **len=8** (not +0x06); `net_entity_update_hdr_t` class=0,type=1,secFlags=2,
**entityCount=4** (C), frac=6 — the header's `+0x03`/`+0x05` are *wire* offsets and are correct as wire offsets,
but `net_reliable_frame_t`'s `+0x04`/`+0x06` are **neither** the C offsets (4/8) **nor** the wire offsets (1/5).

**Padding warning:** present at the top of the header (§"WIRE vs MEMORY", lines 16–28) and correct for the
general case. It specifically calls out `sizeof(net_reliable_frame_t)==12 for a 7-byte wire header`, which is
true. It does **not** call out that `net_entity_update_hdr_t` and `net_entity_delta_block_t` also pad (8 B
each vs 6-B wire); recommend naming those two as well, since a naive `memcpy(sizeof)` would over-read.

**Summary-count error:** audit §6 says "8 memory, 6 wire". Actual: **9 memory + 5 wire = 14**
(wire: `net_huff_frame_t`, `net_reliable_frame_t`, `net_entity_delta_t`, `net_entity_delta_block_t`,
`net_entity_update_hdr_t`). The §1 table is correct; only the prose summary is wrong.

---

## 4. Interop-must list (13 items) — verdict

Only items touching §6.2–6.4 are checkable from the slice; the rest reference `netcode.md §1–§5` /
`netcode-audit.md`, which are outside my permitted evidence. That is acceptable for scope, but the
list must not imply slice-proof for them.

| # | Item | Verdict |
|--:|------|---------|
| 1 | Huffman tie-break | — out-of-slice (cite audit 1.4) |
| 2 | LSB-first packing | — out-of-slice (cite audit 1.5) |
| 3 | Huffman framing byte / stored fallback | — out-of-slice (cite audit 1.6/1.7) |
| 4 | Reader-only velocity `0x10` + `0x8000` | ◐/✘ — `0x10` velocity reader-only **supported** (line 380); **`0x8000` is NOT a mask bit in the slice** (see D2) — remove or re-source |
| 5 | Precision flag `0x80000000` consistency | ◐ supported (lines 409–411) but missing the writer trigger (polyobj flag `0x8000`) |
| 6 | Narrow-form overflow `0x400000`/`0x800000` | ✔ (lines 413–414, 385–387) |
| 7 | `0x2d` header is a timestamp `(sec<<2)|flags` | — out-of-slice (slice begins at line 356, after those bytes) |
| 8 | `0x200` ownership stores `0x00000004` | ◐ — slice line 422 confirms the *condition* (own actor / `+0x24` owner), **not** the stored value `0x04` (out-of-slice, audit 26) |
| 9 | Reliable framing 7 B, `-10` = 3-B margin, `len & 0xffff` | ✘/— out-of-slice **and** the `.h` offset comments are wrong (D1-row 1) |
| 10 | 33-player limit, stride `0x21`, 25-retry drop | — out-of-slice |
| 11 | Round-to-nearest (`fistp`) | — out-of-slice (audit 7) |
| 12 | IEEE-754 float punning of baseline flags | — out-of-slice; slice names baseline idx `10` = "+0x11c entity flag word" (line 382) but does **not** state float-punning, so `proven` status for the pun is inferred |
| 13 | Fatal vs truncating guards | — out-of-slice (audit 13/14) |

**Wrong / missing items that belong on the list:**

- **Wrong:** item 4's `0x8000` "reader-only mask bit" (D2).
- **Missing — frame source is a cvar.** Line 416: "Frame is `DAT_006c18cc == 0 ? actor[+0x130] :
  (int)realtime` — a cvar selects animation-frame vs wall-clock." A port that always uses the wall
  clock (or always the actor frame) emits different low-3 bits. This is interop-load-bearing and absent
  from the `.h` mask legend.
- **Missing — remove/reset defaults.** Line 401: on `0x1`, the client zeroes the record and applies
  defaults "scale `2,2`, `+0x10=0.5`, `+0xe=+0xf=1`, `+0x62 = -1`". The `.h` says only "zeroes the
  0xb0 record + defaults" — the actual defaults are omitted and are observable.
- **Missing — origin update threshold semantics.** Lines 406–408: origin bit is set iff
  `abs(a−baseline) > DAT_006c19cc` **or** `abs(a−lastSent) > DAT_006c19cc` (two independent
  thresholds). The last-sent half (baseline `[0x1c..0x1e]`) is what makes "last-sent origin" real;
  the list never states it.
- **Missing — flag-byte-3 one-shot.** Line 405: after sending byte 3 (`0x08000000`) the writer
  **clears bit 27 in both actor and baseline** (one-shot "spawned"). The `.h` mentions it in a comment
  but the interop list omits it.
- **Missing — baseline in-record byte fields.** `+0x2d` sub-index and `+0x62` (+0x1b8 int16) are
  wire-visible baseline bytes (lines 384, 392) and are not in the index map.

---

## 5. Honest openness — are the open/reader-only rows really open?

**Reader-only (3 claimed) → really 2 solid + 1 dubious.**
- `0x10` velocity (mask row) — genuinely reader-only: line 380 says "`0x10` (reader only)". ✔
- baseline `[6..8]` velocity storage — reader-only by the same arm. ✔
- `0x8000` `MSG_RL` discarded — **not supported by the slice** (D2). Downgrade to "unverified / cite
  audit 25 and disambiguate from the polyobj flag" until re-derived.

**Open (17 claimed) — mostly fair, but some are actually provable from this slice, and some "proven"
rows are really inferred.**

Provable-from-slice that the audit wrongly leaves open / mis-places:
- The **frame sub-index** is *not* an out-of-range index or a `net_entity_pred_t` field: it is baseline
  byte `+0x2d`, mask `0x2000` (line 384). The audit's "OPEN … frame sub-index at `actor +0x2d`" is a
  misread — the slice's `+0x2d` is the **baseline** offset and `+0x170` is the **actor** offset.
- The **`+0x1b8` int16** is baseline byte `+0x62` (line 392), in-record and provable; it is entirely
  absent from the `.h` baseline map.
- `0x1a..0x1b` are explicitly named "client-side interpolation state" (line 395), so they are
  "meaning-named, not writer-pinned" — not pure open.

"Proven" rows that this slice does **not** support (inferred, or out-of-slice citation needed):
- baseline `[0x19]` "last origin-change stamp (DAT_006bc64c)" — line 393 gives **no actor offset, no
  mask, no writer**; status `proven` is not backed by the slice (cite audit 5.2 or downgrade).
- baseline `[0x1c..0x1e]` "last-sent origin" — line 394 names it but shows no writer/reader at +0x70;
  it is used by the origin threshold (lines 406–408), so a read plausibly exists, but the slice does
  not show it. `proven` is inferred here.
- baseline `[0x0a]` "float-pun" — line 382 gives the flag-word meaning but never says float-punning;
  the pun is out-of-slice.
- `net_entity_update_hdr_t` `class/type/secFlags/entityCount` at `+0x00..+0x05` — the slice starts at
  `frac`; these four offsets are from §6.1 and are unverifiable here.

Genuinely open and correctly so: `huff_node_t.pad09`; `net_seq_cell_t.unused04`; the two
`net_resend_rec_t` tail dwords; the ten `net_player_t` observation offsets; `0x10000000` (note: the
slice's mask table does not list `0x10000000`, so "neither writer nor reader" is a negative claim not
proven from this slice either); `net_entity_pred_t` layout.

---

## 6. Numbered correction list (blocking unless marked minor)

1. **Fix yaw/roll:** `0x20` = **roll** at actor `+0xac`; `0x80` = **yaw** at actor `+0xa4`; wire order
   is **roll → pitch → yaw**. Correct the mask legend, the baseline index map, and the "wire order"
   prose comment. (Slice lines 377–379, 409–411.) **Blocking.**
2. **Remove/re-source the `0x8000` reader-only mask row.** The slice's only `0x8000` is the actor
   *polyobj flag* that selects the 16-bit angle form. If a reader-only `MSG_RL 0x8000` mask truly
   exists, cite `netcode-audit.md §…` explicitly and distinguish it from the polyobj flag; otherwise
   delete it and change the reader-only count to 2. **Blocking.**
3. **Correct the writer-bit count to 29** everywhere in the `.h` (lines ~218–220, ~235); the audit's
   own §2.10 note already says 29 (+2 reader-only +1 unused = 32). **Blocking (arithmetic).**
4. **Fix `net_reliable_frame_t` offsets.** Wire offsets are class `+0x00`, seq `+0x01`, len `+0x05`
   (total 7); the `.h` says `seq +0x04`, `len +0x06`. Also state that in C the fields land at 0/4/8 and
   `sizeof==12`. **Blocking for any port that serialises from this struct.**
5. **Complete the baseline index map:** add `+0x2d` byte = frame sub-index (mask `0x2000`) and `+0x62`
   int16 = `+0x1b8` (mask `0x20000000`); both are in-record (within 0x7c) per slice lines 384/392.
   Remove the false claim that the sub-index is an actor `+0x2d` / belongs to `net_entity_pred_t`. **Blocking.**
6. **Re-grade baseline `[0x19]` and `[0x1c..0x1e]`** from `proven` to "named, need writer/reader
   citation" until `netcode-audit.md §5.2` (outside this slice) is quoted, since the slice shows no
   offset/writer for them. **Blocking for the tally's honesty.**
7. **Fix the "8 memory, 6 wire" summary** to **9 memory, 5 wire** (audit §6). Minor.
8. **Fix the "indices `0x1e..0x2b`" typo** in `entity_baseline_t` (should be 0x1f..0x2b = 13 further
   floats → 44 total). Minor.
9. **Add the missing interop items:** frame-source cvar (`DAT_006c18cc ? realtime : actor[+0x130]`),
   remove/reset defaults (scale 2,2; `+0x10=0.5`; `+0xe=+0xf=1`; `+0x62=-1`), origin two-threshold
   semantics, and the flag-byte-3 one-shot clear of bit 27. Minor-to-blocking for full interop.
10. **Name the padding for `net_entity_update_hdr_t` and `net_entity_delta_block_t`** (8 B each vs 6-B
    wire) in the WIRE/MEMORY warning. Minor.

---

## 7. Verdict

**USABLE-WITH-FIXES.** Sizes are exact and the load-bearing baseline ruling is settled: **176 B is
correct, the 52-byte open tail is real and in-record** (evidence lines 367–370). But the header is not
safe to port from as-is: corrections **1–6** change observable semantics (yaw/roll names, a fabricated
`0x8000` mask row, the reliable-frame offsets, the incomplete baseline map, and three overstated
`proven` rows). Apply 1–6 before any port work; 7–10 are bookkeeping/interop completeness.

---

## Appendix A — raw sizeof evidence (reproducible)

`gcc -m32 -I research/notes/types -Wall -o /tmp/kilo/nc_size_test <temp .c>` then run. Selected:
```
sizebuf_t=16  net_huff_frame_t=1  huff_node_t=16  huff_enc_t=8
net_reliable_frame_t=12  net_seq_cell_t=8  net_resend_rec_t=32
net_transport_vtbl_t=72  net_player_t=304  net_entity_delta_t=4
net_entity_delta_block_t=8  net_entity_update_hdr_t=8
entity_baseline_t=176  net_entity_pred_t=92
offsetof net_player_t.ctx120=288 (0x120)  pad124=292
offsetof net_reliable_frame_t: class=0 seq=4 len=8
offsetof net_entity_update_hdr_t: class=0 type=1 secFlags=2 entityCount=4 frac=6
offsetof net_entity_delta_block_t: mask=0 entityIndex=4
offsetof entity_baseline_t.open_7c=124 (0x7c)
```
No repo file other than this audit was created; temp `.c` lived in `/tmp/kilo`.
