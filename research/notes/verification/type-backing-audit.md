# Type-Library Backing Audit — Independent Adversarial Verification

**Verifier:** `litellm/deepseek-v4.1-flash`.
**Provenance:** dispatched under the project verifier policy, which prefers
`litellm/glm-5.3-flash-nvidia`. That model **timed out / returned no usable result** on this
task (it has failed 3 of 4 attempts across the project), so this pass was produced by the
documented fallback, `litellm/deepseek-v4.1-flash`. This is an independent model from the
`qwen` drafter, which buys independence, **not** superiority. Do not describe this result as
"validated by a stronger model".
**Date:** 2026-11-30. **Target:** `research/notes/types/backing-audit.md` draft.
**Method:** read-only. Evidence limited to the supplied pack
`/tmp/kilo/verify_types_context.md` (the six cited function bodies, truncated), plus
`types/backing-audit.md`, `types/engine-types.h`, `analysis/actor-entity.md`,
`analysis/netcode.md`, `AGENTS.md`. The 6 MB decompile was not opened; no Ghidra workspace
was touched. Line references below are **pack line numbers** unless a decompile line is
quoted from the audit itself.

---

## 0. Bottom line

**Criterion ruling: tick-with-caveat.** The criterion passes only in the weak
"every struct has at least one named loader/writer anchor" reading. It does **not** pass in
the field-level reading the same document sets up in §0, and the artifact's own tally is
arithmetically wrong, so even the headline numbers cannot be quoted as written.

Material defects found (details in §1–§5):

1. **Tally is wrong and does not sum to 40.** Counting the status column of the §2 table:
   **FULL = 16** (15 distinct + 1 alias), **PARTIAL = 22** (21 + `Entity`/NO-STATIC),
   **SIZE-ONLY = 2**. The draft says FULL = 12, PARTIAL = 24, SIZE-ONLY = 2 — and
   12 + 24 + 2 = **38**, not 40.
2. **The `Entity` transform proof is mis-cited and mis-described.** The pack confirms three
   entity floats at `+0x68/+0x6c/+0x70` are paired with baseline floats 0–2, but it does
   **not** contain the delta/compare (truncated at pack L77). The draft's
   "deltas each against a cached baseline (`pfVar12[0x1c..0x1e]`)" names the **last-sent
   origin** record, not the comparison baseline (`baseline[0..2]`). Origin is still
   supportable — from `actor-entity.md` grid arithmetic and `netcode.md` §6.3 — but not from
   the single citation the draft presents.
3. **`VbmFace` bbox is over-claimed.** The pack's `BuildFaceCellGrid` reads **no** face bbox
   floats. `Grid_InsertFace` reads only `+0x08/+0x0c/+0x14/+0x18` as x/y min/max.
   `+0x10` and `+0x1c` (the claimed z pair, read in `BuildFaceCellGrid` per the draft) are
   **not read anywhere in the pack**. 4 of 6 floats are backed; the 24-byte block is not
   "resolved".
4. **`Entity` velocity backed by the "delta writer" is false.** `netcode.md` §6.2/§6.4 says
   the velocity row (mask `0x10`) is **reader-only**: no writer in the image emits it, and
   the reader stores it into `baseline[6..8]`, not into entity `+0x74/78/7c`.
5. **`rface_t +0x78` type is right, attribution is not.** `int32` is correct for a counter.
   But the pack's `MungeTexture` (`0x4a05e0`) never touches `+0x78`; the compare is in a
   different function. "Compared by MungeTexture" is unsupported.
6. **Comment edits are comment-only** (verified by `git diff a6a37b2 adc42a8`): every change
   to `engine-types.h` is inside a `/* ... */`; types and offsets are unchanged. Two comment
   facts are still wrong/unsupported (§3).

---

## 1. Field proofs against the pack

Rule applied: a reader/writer proves a field's **semantics** only if the read value is used
for that meaning. A bulk copy, `fread`, `memcpy`, zero-fill, or "stored at offset" proves
**layout/presence only** and is rejected as semantic proof. A consumer that uses the value in
an operation whose meaning is unambiguous (grid-cell arithmetic, cone test, angle wrap) does
prove semantics; a raw delta/compare proves only "a value that changes".

### 1.1 Field-proof table

| # | Claim | Draft citation | What the pack actually shows | Semantics proven? | Verdict |
|---|---|---|---|---|---|
| F1 | `Entity +0x68/+0x6c/+0x70` = origin xyz | `SV_WriteEntityDelta`, "lines 111152-111174", baseline `pfVar12[0x1c..0x1e]` | Pack L70-76: `fVar1=*(float*)(uVar11+0x68)`, `fVar2=*pfVar12`; `+0x6c`↔`pfVar12[1]`; `+0x70`↔`pfVar12[2]`; then truncation. **No compare/delta/store of these locals appears.** | Layout yes. Delta: only implied by pairing, not shown. "Origin" **not** from this function. | **ACCEPT field, REJECT citation.** Origin from `actor-entity.md` + `netcode.md` §6.3 (see 1.2). |
| F2 | `Entity +0x11c` flag word; bit31 in-use; bit27 one-shot | `piVar1[0x47] & 0x8000` (actor-entity) | Pack L38: reject if `(*(uint*)(param_2+0x11c) & 0x80000000)==0`. L64-66: clear `0xf7ffffff` (bit 27) after sending. L44-48: test `0x20000000` + spawner index `+0x24`. | Yes — flag word and bits 31/27 proven by control flow. | **ACCEPT (strongest in-pack proof).** Positive control that the pack is usable. |
| F3 | `VbmFace +0x08..+0x1c` = 6 bbox floats `mins[3]/maxs[3]` | `BuildFaceCellGrid`, "line 128245 reads `face+0x10`, `+0x1c` as mins.z/maxs.z" | Pack L210-224 (`BuildFaceCellGrid`): allocates/zeroes grids, walks `DAT_006b5d78` lists. **No `+0x08/+0x10/+0x1c` face reads.** Pack L248-262 (`Grid_InsertFace`) reads `+0x08`, `+0x14` (x pair) and `+0x0c`, `+0x18` (y pair) into the same `/256` cell math. `+0x10`, `+0x1c` never read. | 4 floats proven as world x/y bounds (grid insert). `+0x10/+0x1c` = z is symmetry inference. Loader zero-fill is layout-only. | **PARTIAL: 4/6 backed. REJECT the "6 bbox floats / resolved" claim and the wrong-function citation.** |
| F4 | `rface_t +0x78` = int32 light-generation stamp | writer `piVar7[0x1e]=DAT_006bc5d0` (L119182); reader 134562-134566 | Pack `MungeTexture` L329-373 touches `+0x04` flags, `width`, `height`, `mipCache[shift]`, `lightmap`, `dimCount`. **No `+0x78` access at all.** No compare against `DAT_006bc5d0` in this body. | Type (`int32`, counter not pointer) is consistent with the writer/reader cited from the decompile, but not visible in the pack. "Compared by MungeTexture" false. | **ACCEPT `int32` stamp; REJECT the MungeTexture attribution.** The compare belongs to a different (unnamed) loop. |
| F5 | `Entity +0x74/+0x78/+0x7c` = velocity, backed by delta writer | "delta writer @ 0x47abb0 + actor-entity.md" | Pack does not show `+0x74/78/7c` in the writer. `netcode.md` §6.2 row 6-8: velocity is int16, mask `0x10`, **"reader only"**; §6.4: no writer ever sets it, reader stores `baseline[6..8]`, not entity. | Not by the delta writer. `actor-entity.md` §3 supplies semantics from `moveToward`/`elasticCollision`/`jump`. | **REJECT "delta writer" backing. ACCEPT velocity semantics from actor-entity prims only.** |
| F6 | `Entity +0x174` = animation-speed multiplier | `SEQ_SetNextState` scales duration by `ent[0x5d]` | Not in pack. `actor-entity.md` §3 line 104 states the consumer and the scaling. | Yes, reader-with-known-semantic **on note evidence**; not independently re-read here. | **ACCEPT on cited consumer (not independently re-read).** |
| F7 | `Entity +0xa4/+0xa8/+0xac` = three angle floats | delta writer "reads all three via `MSG_WA`/`MSG_WA16`" | Pack truncates before the angle block; no angle offsets appear. | No. Axis assignment disputed (see §4b). | **UNVERIFIED from pack; "three angle floats" plausible, axis names unresolved.** |

### 1.2 Does F1 prove *origin* specifically?

No — not on its own. The writer encodes `+0x68/+0x6c/+0x70` as three floats that are
compared with the previous values. Position, velocity, and angles are all "three floats that
get delta-encoded"; the encoding does not distinguish them. What distinguishes origin:

- **`actor-entity.md` §1** (`Actor_GridLink`): `cx=(int)((entity[0x68]-originX)/256)`,
  `cy=(int)((entity[0x6c]-originY)/256)`. Feeding a value through a world→grid-cell
  transform with a map origin is a **position** operation, not velocity or angle. This is the
  decisive consumer for x/y.
- **`netcode.md` §6.3**: origin uses full-float `MSG_WF` with an epsilon threshold
  (`abs(actor-baseline) > DAT_006c19cc`), and any origin change stamps `baseline[0x19]` and
  refreshes `baseline[0x1c..0x1e]` (last-sent origin). Velocity is the legacy int16
  reader-only row (§6.4), so the float row with a movement epsilon cannot be velocity.
- **z** (`+0x70`) is not covered by the grid math (x/y only). It rests on the collider
  (`+0xdc/+0xe0`), the 44 prim refs, and the origin.z mask `0x8`.

So the field claim survives, but the draft's proof sentence is wrong in two ways:
(a) it attributes semantic proof to the delta writer, which proves only predictability;
(b) `pfVar12[0x1c..0x1e]` is the **last-sent** record (netcode §6.2), while the actual
comparison pairs are `pfVar12[0]/[1]/[2]` (pack L71/73/75). The draft conflated the two.

### 1.3 What the pack cannot carry

The pack truncates every function at roughly 70 lines. For F1 and F7 the decisive lines (the
compare, the angle block) are **past the cut**. A verification that says "confirmed from the
pack" for those two is overstating what the pack contains. The correct statement is
"layout confirmed from the pack; behaviour cited from `netcode.md` §6, not re-read here".

---

## 2. Is "struct level" gaming the criterion?

### 2.1 The case for tick

The criterion as written quantifies over **structs**, not fields:
*"Every runtime struct in the type library is backed by a loader or writer, not by inference
alone."* "Backed by a loader or writer" is existential — one proven loader/writer per struct
satisfies it. All 40 rows name at least one:
`ParseVBMFile`, `VP_BuildTextureCache`, `FUN_00470c00`, `MM_TagMallocCore`, `FUN_004754d0`,
`SV_WriteEntityDelta`, `PC_LoadObject`, `MID_LoadMDS`, … Even the two SIZE-ONLY rows cite
the allocator/loader that proves their stride. Under that reading it is met, and the draft's
"at struct level" caveat is honest about the scope.

### 2.2 The case for do-not-tick (and why it is strong)

1. **Two structs have no proven field name at all.** `VbmPolyObj` (0xec) and
   `DAT_006b8384` (0x50) are graded SIZE-ONLY; their "layout" is an admitted placeholder
   (`int data[59]` / a 72-byte open tail). The audit's own §0 proof kind 3 says allocator
   arithmetic *"proves size/stride only, never a field name."* For these two, the struct is
   backed as **an allocation**, not as **a layout** — i.e. the type-library entry for them
   is inference/placeholder.
2. **`FULL` does not mean semantic.** Several FULL rows are backed by a bulk `fread` of the
   whole record (`VbmKeyValuePair` ×2, `VbmVertex` ×3 floats, `VbmDimRef`, `SeqAnimEntry`).
   Per the task's rule, that proves bytes-at-offset, not meaning. `VbmTextureSystem` is
   graded **7 proven / 0 open but PARTIAL** because six fields are "meaning-open", and
   `SoundRecord` is **6/0 but PARTIAL** because two are meaning-open. This directly violates
   the §2 legend ("FULL = every field backed … no open rows"): by the legend these would be
   FULL; the grader used semantic meaning. The status vocabulary is therefore doing double
   duty and the word "backed" is ambiguous throughout.
3. **The criterion is self-referential.** "Every runtime struct **in the type library**" is
   trivially true if you never add a struct. The netcode structs (§4a) are real runtime
   structs that are deliberately outside the 40; the scoping, not the evidence, is what makes
   "every" true.
4. **The headline proof is the one most over-claimed.** F1's citation and baseline
   description are wrong (1.2), F3 loses 2 of 6 floats, F5 is false. If the strongest new
   evidence is this soft, "met at struct level" is being carried by the weak reading.
5. **The tally itself is wrong** (16/22/2, not 12/24/2), so the numeric basis for "24
   PARTIAL" and "at struct level" has not been checked even arithmetically.

### 2.3 Ruling

**Tick-with-caveat.** Do not re-state as "all runtime structs are backed".

Acceptable wording: *"All 40 structs have at least one named loader/writer/allocator anchor;
16 are FULL at offset/presence level (one is an alias of `VbmFace`), 22 are PARTIAL, 2 are
SIZE-ONLY with no proven field name. Field-level backing is therefore not complete, and the
criterion is met only in the anchor-per-struct reading."* Anything stronger — "every runtime
struct is backed" without "anchor" and without the 2 SIZE-ONLY + 22 PARTIAL qualifier — is
not supported.

Do **not** tick if the criterion is meant as a field-layout gate (which is how §0 defines
"backed" and how `AGENTS.md` gate #2 reads). Under that reading it fails on 24 structs plus
the 2 placeholders.

---

## 3. `engine-types.h` comment edits

**Comment-only: confirmed.** `git diff a6a37b2 adc42a8 -- research/notes/types/engine-types.h`
changes only three comment blocks. Field types, names, order, and offsets are byte-identical;
`rface_t` remains 136 (0x88), `unknown_08[6]` remains a 6-int placeholder at `+0x08`, and
`lightStamp` remains `int` at `+0x78`.

| Edit | Factually right? | Note |
|---|---|---|
| `+0x78` = int32 light-generation stamp (not `void*`) | **Type: yes. Name/attribution: partly no.** | `int` at `+0x78` is right for a counter. But the new text says "compared by MungeTexture"; the pack's `MungeTexture` never reads `+0x78` (F4). The compare at 134562-134566 is another function. Also the audit §7 says the comment "cites the writer address" — it does not; the comment names `DAT_006bc5d0` but contains no address. |
| `+0x74` mungePending set by a renderer light-style pass | **Plausible, not in pack.** | Writer `*(ushort*)(face+0x74) \|= …` (line 119181) is outside the pack. Width `short` matches the 16-bit OR. Not contradicted. |
| `+0x08` bbox mins/maxs floats | **Overstated.** | Only `+0x08/+0x0c/+0x14/+0x18` are proven, as x/y bounds (`Grid_InsertFace`). `+0x10/+0x1c` are not read in the pack; "mins[3]/maxs[3]" is symmetry. Saying "read by Grid_InsertFace/BuildFaceCellGrid" is half-right: `BuildFaceCellGrid` reads none of them. |

Additional fact check: `MungeTexture` increments `DAT_006bc60c` (pack L329), while the light
stamp is compared with `DAT_006bc5d0`. These are **different globals** (0x6bc60c vs
0x6bc5d0). Do not let the "munge counter" and the "light stamp" collapse into one story.

No comment contradicts a settled fact outright; two are unsupported and one (`+0x08`) states
an inference as fact.

---

## 4. Two cross-lane gaps

### 4a. Netcode message structs absent from the type library

**How many.** `netcode.md` recovers **at least 6 concrete data structs** that are absent:
`sizebuf_t` (0x10), the per-client entity **baseline record** (`float[31]`, 0xb0), the
client **prediction record** (0x5c), the **player record** (0x130, 33 entries), the
**Huffman node** (0x10), and the **Huffman encoding table** (0x8). Add the **reliable framing
header** (`{class, u32 seq, u16 len}`) and the **entity-delta message header** (class/type/
seq-flags/count/frac) if ephemeral wire headers count, and the **18-slot transport vtable**
if function-pointer tables count. The audit's §6 lists 7 rows, but one of those ("entity-delta
field set") is not a struct, so the table is not a clean count either.

**Do they block a port?**

- **Not the type-library criterion**: the criterion is scoped to the 40-struct library, and
  the netcode structs are outside it (see §2.2 point 3 — that is exactly the scoping
  loophole).
- **Yes for a faithful/multiplayer port**: `netcode.md` §3 calls Huffman the "single most
  port-critical finding, because it sits *under* every message"; §5 shows the send path
  without the tick/resend loop "never resends and never disconnects a dead peer"; the player
  record is a 0x130×33 runtime table, not a wire-only type.
- **Two do block even a single-player client**: the 0xb0 baseline and 0x5c prediction
  records are used by `CL_ReadEntityDelta` / `CL_Interp*` for client-side interpolation
  (§6.5). A port that reproduces entity motion needs those two layouts regardless of whether
  it implements the wire protocol.
- Single-player-only ports can omit the framing headers, vtable, player record, and Huffman
  structures.

**Verdict:** a real representation gap, not a criterion breach. The claim "every runtime
struct" is false under a global reading; it is true only under "every struct we chose to put
in the library".

### 4b. `Entity +0xa4/+0xa8/+0xac` axis assignment

- `actor-entity.md` §3: `+0xa4` **yaw**, `+0xa8` **pitch**, `+0xac` **roll** (probable).
- `netcode.md` §6.2: `+0xa4` **roll**, `+0xa8` **pitch**, `+0xac` **yaw**; masks
  `0x80/0x40/0x20`; §6.3 names `0x20=yaw, 0x40=pitch, 0x80=roll`.
- **Agreement:** `+0xa8 = pitch` in both. **Dispute:** `+0xa4`/`+0xac` swap.

**Can the notes adjudicate?** No, not cleanly.

- `netcode.md` §6.2 is a declared mapping table; it does not show the load-offset ↔ mask
  constant pairing. Its axis *names* are the very thing in dispute, so "mask `0x20` = yaw,
  and `0x20` maps to `+0xac`" asserts the conclusion. It is potentially circular unless the
  writer's `+0xac` load for the `0x20` mask is shown together with an independent reason to
  call `0x20` "yaw".
- `actor-entity.md` has consumer-side semantics, which is better evidence: a *cone* test is
  a yaw-only operation (`findActorsInCone`, `angleToActor`, `swingDirection`); "thrustPitch/
  thrustStrafePitch" implies pitch; floor alignment implies roll. But these are proposed
  prim names, and the actual offset loads are not quoted in the note.
- Note also the internal inconsistency in `actor-entity.md`: §0/§3/§4 say `SEQ_SetNextState`
  **logs and falls through** on `0x8000` (corrected by `animation-audit.md`), while §5 still
  says it **rejects** them and "do not encode either meaning in a port until it is settled".
  That does not touch the angle axes, but it shows the note is not internally final.

**Provisional lean:** `actor-entity.md` (yaw `+0xa4`, roll `+0xac`), because consumer
semantics beat a declared table, and both notes agree on `+0xa8 = pitch`. This is a lean, not
an adjudication.

**What would settle it (exactly):**

1. Disassemble the angle block of `SV_WriteEntityDelta` and record which **entity offset is
   loaded for each mask constant** (`0x20/0x40/0x80`). This fixes offset ↔ wire-slot, not
   axis names.
2. Then read one consumer whose axis is unambiguous and record the offset it touches:
   the cone test (`findActorsInCone`) — if it reads exactly one angle, that offset is yaw;
   or an `atan2(dy,dx)` store — that offset is yaw; or `alignActorSpriteToFloor` — that
   offset is roll. This breaks the tie.
3. Cross-check against the `.OBJ` Nats / entity member names for dword indices
   `0x29/0x2a/0x2b` (`0xa4/4=0x29`, `0xa8/4=0x2a`, `0xac/4=0x2b`) if the nat table carries
   axis names.

Until then the audit's "axis assignment disputed" note is the correct disposition; §8's
"delta writer reads all three via `MSG_WA`/`MSG_WA16`" is unverified (pack truncates before
the angle block).

---

## 5. Summary-vs-artifact check

The drafter's chat summary called "~16 structs fully backed" while its table grades
`VbmFace` PARTIAL. Verification:

- **Count the table, not the prose.** Status-column count: **FULL 16**, **PARTIAL 22**
  (including `Entity` PARTIAL/NO-STATIC), **SIZE-ONLY 2**. Sum = 40.
- The draft's §2 tally says **FULL = 12, PARTIAL = 24, SIZE-ONLY = 2** — wrong twice: the
  split is 16/22/2, and 12+24+2 = 38, not 40.
- §9 says "Structs fully backed … **12**" and then **lists 16 names**
  (`VbmTextureName`, `VbmKeyValuePair`, `VbmVertex`, `VbmDimRef`, `LightmapBlob`, `ResPage`,
  `VpkDirEntry`, `VpkPack`, `ResRecord`, `TextureRecord`, `PcNat`, `DsSlot`, `SongEntry`,
  `SeqSfdEntry`, `SeqAnimEntry`, `texture_runtime_t`). The list is right; the number is
  wrong.
- So the **chat summary's "~16" actually matches the table** better than the artifact's own
  "12". The mismatch the task suspected is not "summary inflates above table"; it is the
  artifact's tally under-counting its own FULL rows by 4. That error propagates to the
  headline "FULL = 12" and to the "24 PARTIAL" framing used in the exit claim.
- **Two reasons 16 overstates even when counted correctly:**
  1. `texture_runtime_t` is explicitly an **alias of `rface_t`** (row 22, and
     `engine-types.h` says "SAME record"). Counting it as a fully-backed struct inflates
     the distinct count by 1 → **15 distinct**.
  2. "FULL" here means every *offset/row* is present, not every *meaning*. Several FULL
     rows are bulk `fread` only (`VbmKeyValuePair` 2 fields, `VbmVertex` 3 floats,
     `VbmDimRef`, `SeqAnimEntry`). Layout, not semantics.
- **Widespread?** The per-row grades are mostly internally consistent; the failure is
  concentrated in the **aggregate numbers** (§2 tally, §9 count) and in the **status
  vocabulary** (PARTIAL used for both "open offsets" and "meaning-open", e.g.
  `VbmTextureSystem` 7/0 PARTIAL, `SoundRecord` 6/0 PARTIAL). Any downstream doc quoting
  "12 FULL / 24 PARTIAL" or "24 PARTIAL" is wrong and must be regenerated from the table.

---

## 6. Numbered corrections required

1. **Replace the tally** with FULL = 16 (15 distinct + 1 alias `texture_runtime_t`),
   PARTIAL = 22 (incl. `Entity`), SIZE-ONLY = 2; state the sum = 40. Delete "12/24/2" and
   the "12" in §9. Generate counts from the table, not prose.
2. **Fix the `Entity +0x68/6c/70` proof text.** The comparator is `baseline[0..2]`
   (pack L71/73/75), not `pfVar12[0x1c..0x1e]`; the latter is the last-sent origin record
   (`netcode.md` §6.2). State that the delta apply is **not** in the supplied pack
   (truncated at pack L77); cite `netcode.md` §6.3 for the mask/threshold mechanism.
3. **Attribute origin semantics correctly.** x/y from `Actor_GridLink` world→cell arithmetic
   (`actor-entity.md` §1); z from collider `+0xdc/+0xe0` + 44 prim refs + netcode origin.z
   mask. Do not say the delta writer alone proves "origin".
4. **Downgrade the `VbmFace` bbox block.** 4/6 floats backed (`+0x08/+0x0c/+0x14/+0x18` =
   x/y min/max via `Grid_InsertFace` 0x496ad0). `+0x10/+0x1c` open; delete "mins.z/maxs.z"
   and the `BuildFaceCellGrid` citation (it reads none of these). Either leave the 24-byte
   block PARTIAL or split it into 4 backed + 2 inferred.
5. **Reword the `engine-types.h +0x08` comment** to "x/y bounds proven by Grid_InsertFace;
   +0x10/+0x1c inferred by symmetry, unverified" — do not state `mins[3]/maxs[3]` as fact.
   This is a comment edit only; layout must not change.
6. **Fix `rface_t +0x78` attribution.** Keep `int32`. Change "compared by MungeTexture" to
   the actual comparing loop; note `MungeTexture` (0x4a05e0) does not touch `+0x78` in the
   pack. Either add the writer address to the comment or drop audit §7's claim that the
   comment "cites the writer address" — currently it does not.
7. **Remove the delta-writer citation from `Entity` velocity (`+0x74/78/7c`).**
   `netcode.md` §6.2/§6.4: mask `0x10` is reader-only; no writer emits it; the reader stores
   `baseline[6..8]`. Back velocity only with the `actor-entity.md` prim semantics.
8. **Do not call the `+0x08` union "confirmed" without reconciling the note.**
   `actor-entity.md` §5 still says `SEQ_SetNextState` rejects `0x8000` entities and "do not
   encode until settled", while §0/§3/§4 say logs-and-falls-through. The two writers to
   `+0x08` are proven; the flag-bit discriminator needs the corrected `animation-audit`
   statement carried into §5.
9. **Count the netcode gap explicitly in §6.** At least 6 concrete structs (sizebuf, baseline
   0xb0, prediction 0x5c, player 0x130, Huffman node, enc-table) + 2 wire headers + 1 vtable
   are absent. State that this does not breach the scoped criterion but falsifies a global
   "every runtime struct" reading, and that the 0xb0/0x5c records are needed even for a
   single-player client.
10. **Resolve `+0xa4/+0xac` only by the §4b evidence kit** (writer offset↔mask pairing, then
    one axis-unambiguous consumer, then Nats cross-check). Until then keep "disputed"; do not
    repeat §8's "writer reads all three via MSG_WA/MSG_WA16" as if the pack showed it.
11. **Define FULL/PARTIAL consistently.** If "meaning-open" makes `VbmTextureSystem` (7/0)
    and `SoundRecord` (6/0) PARTIAL, then the legend "FULL = no open rows" is false. Either
    add a `MEANING-OPEN` grade or redefine FULL as "no offset-open rows"; as written, two
    rows contradict the legend.

---

## 7. Verdict summary

| Task | Verdict |
|---|---|
| 1. Field proofs | **Partly refuted.** F1 citation/baseline wrong (field survives on other evidence); F3 4/6 only and wrong function; F4 type right/attribution wrong; F5 delta-writer backing false; F7 unverified. F2 and F6 stand. |
| 2. "Struct level" | **Tick-with-caveat.** Passes only the anchor-per-struct reading; fails field-level. 2 SIZE-ONLY placeholders have no proven field name. |
| 3. Comment edits | **Comment-only: yes.** Factually: 1 overstated (`+0x08`), 2 unsupported attributions (`+0x78` "compared by MungeTexture"; "cites the writer address"). No layout contradiction. |
| 4a. Netcode gap | **≥6 concrete structs + 2 headers + vtable absent.** Not a scoped-criterion breach; blocks a faithful/multiplayer port; baseline/prediction records needed even for SP. |
| 4b. Axis dispute | **Not adjudicable from the notes.** Both agree `+0xa8=pitch`; `+0xa4/+0xac` lean `actor-entity` (consumer semantics) but remain disputed until the offset↔mask + unambiguous-consumer evidence is produced. |
