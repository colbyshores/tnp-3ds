# Phase 3 post-fix audit — renderer overflow/stride/clamp and trace_format hdr_flags/DECODERS

**Reviewer model:** `litellm/deepseek-v4.1-flash`. This is the model that produced this file; no other
model reviewed it. Adversarial pass: assume wrong until reproduced.

**Subject (post-audit coordinator changes only):**
`src/engine/render/span.c`, `span.h`, `README.md`, `src/engine/render/tests/render_selftest.c`;
`tools/parity/parity/trace_format.py`.

**Evidence run:** `make -C src/engine/render/tests check` → **34 checks, 0 failures**. A Python
`TraceWriter`/`TraceReader` round-trip for `EntityRecord(flags=0x01000000)`, `DamageRecord`, and
`MetaRecord(hdr_flags=0x7)`, plus a raw-byte inspection of the written entity payload.

Legend: **P** = holds; **R** = refuted/defect; **U** = under-evidenced/partial.

---

## Verdict summary

| # | Item | Verdict | Complete? |
|---|---|---|---|
| A1 | Accumulators genuinely 64-bit everywhere | **U** | Partial — `u/v`/step/clamp fixed; two int-arithmetic paths remain |
| A2 | `stride < width` reject correct/sufficient; height/buffer validated | **P** for stride, **U** for buffer | Partial |
| A3 | `uClampMax<=0 -> uLast` holds; normal path unchanged | **P** | Complete for this fix, but does **not** fix the mip-clamp defeat |
| A4 | Two new renderer tests non-circular and correct | **P** | Complete |
| A5 | New defects from renderer edits | **U** | Stale README count; no new memory-safety defect |
| B1 | Entity `flags=0x01000000` writes and parses | **R** (round-trip) | Partial — write/parse OK, value lost |
| B2 | `hdr_flags` default keeps header byte 0; no behaviour change | **P** for byte, **R** for behaviour | Partial |
| B3 | `DECODERS` aligned to each `*_FMT` | **R** (DAMAGE) | Partial — META/ENTITY/SCRIPT/GRID OK |
| B4 | Round-trip / field-mapping regression | **R** | Two reproduced regressions |

---

## Part A — renderer fixes

### A1. 64-bit accumulators — **U (partial)**

Fixed where it matters:
- `u`, `v`, `uMax`, `vMax`, `uLast`, `vLast` are `int64_t` (`span.c:103-104`).
- Clip advance is cast before multiplication (`span.c:129-130`).
- Per-pixel step and the clamp comparisons are 64-bit (`span.c:135-138,148-149`).
- `su = (int32_t)(u >> 16)` / `sv` (`span.c:140-141`) is **safe**: after the in-place clamp
  `0 <= u <= uMax <= uLast`, and `uLast >> 16 == width-1 <= INT_MAX-1`, so the cast cannot
  overflow. (This is the one `int32_t` path the task asked about that is genuinely fixed.)

Remaining 32-bit paths:
1. **`Ren_TextureInit` still has signed-overflow UB** (`span.c:20-23`):
   `(int32_t)(width - 1) * REN_FIXED_ONE + (REN_FIXED_ONE - 1)`. `REN_FIXED_ONE` is a plain `int`,
   so the multiply/add are `int` arithmetic; for `width >= 32769` (or `height >= 32769`) this
   overflows `int` (UB before the store). The `int32_t` clamp field also cannot represent a full
   32769+-texel extent even in principle.
2. **Clip difference is computed in `int` before the cast** (`span.c:129-130`):
   `(int64_t)(x0 - origX0)`. `x0`/`origX0` are `int`; a pathological caller value (e.g.
   `origX0 == INT_MIN`, clipped to `x0 == 0`) overflows the subtraction. Cast the operands:
   `((int64_t)x0 - (int64_t)origX0)`.

Verdict: the overflow fix is correct for the span loop but **incomplete**; the init-time clamp
computation is still UB.

### A2. `stride >= width` reject — **P for stride, U for buffer**

The reject at `span.c:110-112` (`tex->stride < tex->width`) is correct and necessary; `width>0`,
`height>0`, `pixels != NULL` are all checked too. The malformed `stride < width` case can no longer
index past the row.

Not sufficient for memory safety:
- **No buffer-length parameter exists**, so the allocation size cannot be validated. The index is
  `sv*stride + su` with `sv <= height-1`; if a caller overstates `height` (or under-allocates),
  the read is out of bounds even with `stride >= width`.
- The index (`span.c:145`) multiplies `(size_t)sv * (size_t)stride`. On a 32-bit `size_t` build a
  large valid `height*stride` can wrap the `size_t` product and still read OOB.
- `Ren_TextureInit` still accepts `stride < width` (it only defaults `stride<=0` to `width`,
  `span.c:18`). That is safe today only because the sampler rejects it; the constructor should
  reject or assert too, so an invalid `Ren_Texture` is never built.

### A3. `uClampMax<=0 -> uLast` — **P, but the mip-clamp finding is not fixed**

`span.c:121-122` implements `uMax = tex->uClampMax > 0 ? tex->uClampMax : uLast;` (same for `v`), so
the fallback holds. For the normal `Ren_TextureInit` path with a representable width,
`uClampMax == (width-1)*0x10000 + 0xFFFF == uLast` (`span.c:20-21`), so the fallback is not taken
and behaviour is unchanged.

Caveats:
- If `width >= 32769` the init-time computation overflows (A1); a wrapped/negative `uClampMax` then
  *triggers* the fallback, which masks the UB and silently changes the clamp. So "no behaviour
  change" holds only for representable sizes.
- This does **not** address the prior audit's "silently-defeatable mip clamp". A legitimate
  `Ren_MipClampMax(dim, scale>1)` larger than `uLast` is still capped down at `span.c:123-124`
  whenever `tex->width == dim`; the mip clamp is still defeated. The fix only prevents a
  zero/negative clamp from pinning everything to texel 0.

### A4. New renderer tests — **P**

- `stride < width` reject (`render_selftest.c:382-398`): fills the fb with `0xEE`, binds an 8×4
  target, uses an in-bounds span (`x1..4,y2`), sets `stride=1 < width=2`, and asserts the buffer is
  byte-identical. Non-circular (it would draw without the guard) and correct.
- `uClampMax<=0` default (`render_selftest.c:400-411`): hard-codes `A B B B`. With the old behaviour
  (`uMax` stays 0) the span would be `A A A A`, so the assertion discriminates the fix. Non-circular.
  Minor: it reuses the existing `2×2, du=1` case with only the clamp zeroed; it does not broaden
  coverage (e.g. `vClampMax` alone, or a `width=1` clamp).

Neither test covers `Ren_TextureInit`'s large-width overflow or the mip `scale>1` path.

### A5. New defects from the renderer edits — **U**

- No new memory-safety defect in the sampler; the added guards are correct.
- **Stale documentation:** `README.md:124` and `:141` still say "32 checks"; the suite now reports
  **34** (two new tests were added and the table was not updated). The README test table also omits
  the two new guard cases.
- **Pre-existing, still wrong:** `README.md:138` lists `Ren_MipClampMax(64,2) -> 8257536`; the
  formula/code/test give `8192000` (the value before the `-0x10000`).

---

## Part B — `trace_format.py` fixes

### B1. `EntityRecord(flags=0x01000000)` — **R (round-trip lost)**

Write now succeeds: `TraceWriter.finalize` writes the header byte from `getattr(r,"hdr_flags",0)`
(`trace_format.py:320`) and the payload from `EntityRecord.payload` (`:193-196`). The file is
236 B and parses; raw inspection shows the record header byte is `0` and the payload field 3 is
exactly `0x01000000`.

But the reader destroys it. In `_iter`, the record header is unpacked as
`kind, flags, tick, plen` (`:413`), the payload is zipped with `ENTITY_FIELDS` (so `kwargs["flags"]`
initially holds the payload value), and then `:432` does:

```python
kwargs["flags"] = flags          # record-header u8, which is 0
```

Reproduced: write `flags=0x01000000` → read back `EntityRecord.flags == 0x0`. `hdr_flags` is also
never restored (reader leaves it at its default `0`). So the crash/`struct.error` is fixed, but the
field does not survive a round-trip.

### B2. `hdr_flags` default and header byte — **P for byte, R for "no behaviour change"**

For every record type that does not explicitly set `hdr_flags`, `getattr(r,"hdr_flags",0)` yields
`0`, so the record-header flags byte stays `0` (verified: entity header byte `0`). That part is
correct and removes the `B`-range `struct.error` on `flags=0x01000000`.

The "no behaviour change except the crash fix" claim is **false**: the reader still assigns the
header byte to `Record.flags` (`:432`, and `:422` for `WireRecord`). Previously `.flags` went into
the header and came back; now the header is `hdr_flags` (0) and the reader puts that `0` into
`.flags`, while the real payload `flags` is overwritten. Consequences:
- `EntityRecord.flags` is lost (B1).
- Any non-entity record using `.flags` as the comparator "snap bit" (`Record.flags` comment,
  `:143`) now always reads `0`.
- `hdr_flags` is write-only: a written `hdr_flags=0x7` reads back as `hdr_flags=0` and `.flags=0x7`
  (reproduced). It is mapped to the wrong attribute.

### B3. `DECODERS` vs `*_FMT` payload order — **R (DAMAGE only)**

Checked field-for-field against `payload()` and the pack formats:

| kind | format values | decoder names | aligned? |
|---|---|---|---|
| META | `rng_calls, time, rng_value, collisions, pad` | `rng_calls, time, rng_value, collisions` | **P** (trailing pad dropped by `zip`) |
| ENTITY | 16 values (`ent,model,health,flags,frame` + 11 floats) | `ENTITY_FIELDS` (16 names) | **P** |
| DAMAGE | `attacker,victim,dtype,result,source,pad,amount` | `attacker,victim,dtype,result,amount,source` | **R** |
| SCRIPT | `entity,result_int,result_float,opcode,service,pad,pad` | first 5 names | **P** (trailing pads) |
| GRID | `cx,cy,grid,ordinal,pad,pad` | `cx,cy,grid,ordinal` | **P** (trailing pads) |

DAMAGE is misaligned because its pad is **mid-record**, not trailing. `zip` pairs name index 4
(`"amount"`) with the `source` field and name index 5 (`"source"`) with `pad`, and drops the real
`amount` at index 6. Reproduced: write `source=5, amount=6.25` → read `source=0, amount=5`.

The generic "names shorter than the format, rely on `zip` truncation" pattern is only safe when all
omitted fields are trailing padding. DAMAGE violates that assumption.

### B4. Round-trip / field-mapping regressions — **R**

Two concrete regressions reproduced (above):
1. `EntityRecord.flags` `0x01000000` → `0` (header byte overwrites payload field at `:432`).
2. `DamageRecord` `source`/`amount` corrupted (`amount=source`, `source=0`), and the real `amount`
   is never read (B3).

Plus: `hdr_flags` is not round-tripped at all, and `.flags` is clobbered on every record type.
Latent, not exercised by the tested value: `ENTITY_FMT` uses signed `i` for `flags`, so a genuine
u32 flag word with bit 31 set (`>= 0x80000000`) cannot be packed (and would decode negative); use
`I` if the field is a u32 as documented.

---

## Numbered correction list

1. **Reader must not overwrite payload flags** (`trace_format.py:432`, and `:422` for wire):
   assign the record-header byte to `kwargs["hdr_flags"]`, leave `kwargs["flags"]` from the payload
   untouched. This restores entity flags and the comparator snap bit, and makes `hdr_flags`
   round-trip.
2. **Fix DAMAGE field mapping** (`trace_format.py:284-285`): either unpack explicitly, or use a
   names tuple with a placeholder for the pad and drop `None` keys
   (e.g. `("attacker","victim","dtype","result","source",None,"amount")` filtered). Do not rely on
   `zip` truncation when a pad is mid-record.
3. **Add a round-trip test for every record kind** (especially `EntityRecord` with nonzero
   `flags`/`hdr_flags`, and `DamageRecord` with distinct `source`/`amount`). The current suite has
   no test that would have caught B1/B3.
4. **Eliminate `Ren_TextureInit` int overflow** (`span.c:20-23`): compute
   `((int64_t)(width-1) * REN_FIXED_ONE) + (REN_FIXED_ONE-1)` and saturate to `INT32_MAX` (or
   widen the clamp fields). Document that a 32-bit clamp cannot represent a full extent above
   ~32768 texels.
5. **Cast the clip difference operands** (`span.c:129-130`): `((int64_t)x0 - (int64_t)origX0)`.
6. **Document/close the buffer-length gap** (`span.h` `Ren_Texture`): add a byte-length or
   document the required `(height-1)*stride + width` allocation; note the 32-bit `size_t` product
   hazard at `span.c:145`. Also reject `stride < width` in `Ren_TextureInit`, not only the sampler.
7. **Address the mip-clamp defeat** (`span.c:123-124`): the `uLast` cap still caps a legitimate
   `Ren_MipClampMax(dim, scale>1)` when `tex->width == dim`. Document that `width`/`stride` must be
   the munged dimensions, or split raw vs munged clamp state; add a `scale>1` sampler test.
8. **Use `I` for `EntityRecord.flags`** (and the decode side) if it is a u32, so bit 31 and values
   `>= 0x80000000` are representable.
9. **Update `README.md`**: `32 checks` → `34` (lines 124, 141) and add the two guard tests to the
   table; correct the pre-existing `Ren_MipClampMax(64,2)` worked value `8257536` → `8192000`
   (line 138).
10. **Document the new clamp fallback** in `README.md`/`span.h`: `uClampMax<=0`/`vClampMax<=0`
    means "use full extent" (it is a port decision, and it is what the new test relies on).

---

## Bottom line

The renderer edits are directionally right: the per-pixel/clip arithmetic is now 64-bit, the
`stride < width` reject is correct, and the zero-clamp fallback works and does not disturb the
normal `Ren_TextureInit` path at representable sizes. They are **partial**: `Ren_TextureInit` still
has signed-overflow UB, the clip-difference subtraction is still done in `int`, the mip-clamp
defeat is untouched, and the buffer length remains unvalidated.

The trace_format split fixed the write crash but **broke the round-trip**: the reader still writes
the record-header byte into `Record.flags`, so a nonzero entity `flags` reads back as `0`, and the
DAMAGE decoder maps `amount`/`source` to the wrong payload words. These are regressions, not merely
incomplete fixes, and neither is covered by a test. Accept the renderer changes with corrections;
**do not accept the trace_format change as-is**.
