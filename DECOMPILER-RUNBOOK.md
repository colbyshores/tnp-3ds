# Decompiler-first native recovery — runbook

Status: active · 2026-12-05 · applies to Take No Prisoners and reusable on stripped native targets.
Companion to `docs/TOOLING.md`, the Obsidian runbook `reverse-engineering-any-project-with-rea`,
and `research/notes/analysis/loader-validation.md`.

## 1. What this is for

This is the workflow for a target where a large decompiled C dump already exists (Ghidra
pseudocode, a decomp snapshot, or a recompilation-derived export) and the job is to recover
**behavior and byte layouts** that can be ported and tested. It is not a guide to "decompile
everything"; it is a guide to turning pseudocode into defensible evidence.

The core rule: **decompiler output is a hypothesis, not a source of truth.**

## 2. Artifacts and ground rules

| Artifact | Path | Use |
|---|---|---|
| Read-only decomp snapshot | `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c` | Grep/index/cite; safe for parallel readers |
| Live analysis workspace | `/home/coleshores/tools/ws/tnp_analysis` | Coordinator-only, serialized mutations |
| Ghidra | `/home/coleshores/tools/ghidra-12.1.4` | Headless/scripts when the snapshot is insufficient |
| retrokit | `/home/coleshores/tools/retrokit` | Export/names/diff helpers |
| Name/function exports | `research/notes/names/*.csv`, `functions.csv` | Address → name → caller counts |
| Format/VM notes | `research/notes/formats/`, `research/sources/rtsource/` | Loader/writer authority, RCC opcodes |

Rules:

1. Treat the decomp snapshot as immutable. Regenerate a new snapshot rather than editing it.
2. Never run concurrent mutating operations against one Ghidra project. Verifiers are read-only.
3. Snapshot `tnp_analysis` before a name/ledger apply; apply serially.
4. Record the artifact hash/version and the exact address (and decomp line range) with every claim.
5. If a claim changes measured behavior, it needs an independent verifier and a test, not just a
   plausible function body.

## 3. Evidence hierarchy

Prefer the higher rung; a lower rung can suggest, but cannot settle, a claim.

1. **Raw bytes / instruction encodings** — operand sizes, constants, jump targets, field widths.
2. **A writer/reader pair that agree** — especially wire formats and serialized layouts.
3. **A deterministic test** — synthetic packet, mutation test, numeric oracle, round-trip.
4. **Loader or format source** — `rccobj.h`, VBM/VPK readers, struct constructors.
5. **Decompiler pseudocode** — control-flow shape and anchors.
6. **A name or comment** — the weakest signal; names can be wrong or stale.

The decompiler is excellent at rungs 5–6 and at pointing you toward rungs 1–4. Do not promote
rung 5 to rung 1 by repetition.

## 4. Workflow

### 4.1 Freeze and index

- Pin the artifact hash and the decomp/version you are citing.
- Build an address ↔ name ↔ callers index from the CSVs; use `grep -n` on the decomp for
  function headers, string literals, cvar/command names, and error text.
- Do not start from "read the whole function". Start from an anchor: a unique string, an imported
  name, a console command, a cvar default, or a caller of a known routine.

### 4.2 State one falsifiable question

Bad: "How does the HUD work?"
Good: "Which actor field feeds stat[0], and in what wire order does STATINFO serialize it?"

### 4.3 Narrow the slice

- Read the anchor's callers/callees and nearby error paths.
- Note every constant twice: as hex and as the decoded value. For floats, decode the IEEE-754
  bytes explicitly (see §8).
- Follow **destination pointers**, not symbol names. A write to `DAT_005253cc + n*0xb0 + 0x28`
  tells you more than a variable called `renderFlags`.

### 4.4 Cross-check before believing

- Field order: read the **writer's emission order**, then confirm the reader matches. If they
  disagree, the writer wins and one side is a bug.
- Field width: confirm with the instruction/operand size, not the decompiler's type.
- Constants: decode the raw hex; do not trust a pretty-printed `300.0` or `-1`.
- Control flow: verify branch polarity with a disassembly/jump target, not the indentation of an
  `if`.
- State effects: apply the record to a real object in a test and assert that unsent fields survive.

### 4.5 Handle the VM separately

If the behavior lives in pcode/bytecode (scripts, camera follow, menus), the native decompiler
cannot recover it. Extract the object, parse its info tables, and use a small opcode disassembler
built from the VM header (`rccobj.h`). Record object version, service address, and the instruction
range. See `research/notes/analysis/camera-pcode.md` for the pattern.

### 4.6 Verify adversarially

For every major slice:

- Give the verifier a **small** scope and the exact claims to falsify.
- Require an audit file at `research/notes/verification/<subject>.md`; an empty return is not a pass.
- Prefer an independent model/session; do not let the drafter grade itself.
- Ask for mutation tests: remove an integration, swap a field, change a constant, and confirm the
  test fails.
- Fix findings, re-run, and record the re-verification in the same audit.

### 4.7 Preserve the evidence

A useful finding record contains: address, decomp line range, raw constant bytes, the writer/reader
pair, the test/mutation that settles it, confidence, and the residual unknown. Update the project
tracker in the same change; do not leave a known gap only in a chat message.

## 5. Decompiler artifact field guide

| Symptom | What it usually means | Check |
|---|---|---|
| A flag word typed as `float` | Ghidra chose a float because a nearby field is float | Reinterpret as `uint32_t`; convert constants to hex |
| `undefined4`, `puVar`, `pfVar` aliases | Lost struct/array types | Recover the struct from loader/writer and offsets |
| Pointer arithmetic on `int` | Array/stride flattened into byte math | Divide by the element size; confirm stride |
| A branch that looks impossible | Sign/zero-extension or inlined helper | Read the instructions and the calling convention |
| A constant printed as a clean decimal | Could be a float or a bit pattern | Decode the raw bytes as both |
| Function body much larger/smaller than expected | Inlining, tail merge, shared epilogue | Use callers/callees and jump targets |
| A struct member appears at two offsets | Union/overlap or decompiler split | Check the loader and the writers |
| `MSG_*` calls look reordered | Decompiler reordered pure-looking calls | Trust the source order of the writer; verify with bytes |

## 6. Red flags that force a cross-check

- A wire format whose "confirmed" layout was read only from the client reader.
- A behavior claimed from a function name or a comment.
- A branch map derived from indentation.
- A "default" that is not visible as a raw constant or a cvar registration.
- A field that survives only because a test copied the whole struct.
- A pcode/script behavior inferred from native code alone.

## 7. Command recipes

```sh
DECOMP=/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c

# function body and callers
grep -n "FUN_0047b850" "$DECOMP"

# unique anchor
grep -n "a_momentummax\|0x43960000" "$DECOMP"

# address/name/caller set
grep -i "StatInfo" research/notes/names/*.csv

# decode hex floats (little-endian bytes as stored in the PE)
python3 - <<'PY'
import struct
for h in ("00009643", "cdcc4c3f", "0000803f"):
    print(h, struct.unpack("<f", bytes.fromhex(h))[0])
PY
```

When the snapshot is insufficient, use Ghidra/retrokit headless on a **copy**, export only the
needed function/bytes, and keep the original workspace untouched.

## 8. Case studies (TNP, 2026-12)

- **HUD/STATINFO.** `FUN_0047b850` + `CL_StatInfo` gave the actor→stat mapping and clamps. The first
  reader draft ordered stat6/stat7 and the item/weapon blocks incorrectly; the writer's emission
  order settled it. Lesson: writer order is the oracle; the decompiler's branch order is not.
- **CLACTORS cap6.** `CL_ReadEntityDelta` writes flag bytes into `CLACTORS[idx*0xb0+0x28]`; the
  frame's source is actor `+0x11c`. Following the destination pointer unblocked the 6-channel audio
  path; a symbol-name reading would not have.
- **PD-P1 support.** `PH_FaceTraceSetup` computes
  `sqrt((nx*r)^2 + (ny*r)^2 + (nz*h/2)^2)`. The formula was easy to see and easy to mistype; two
  diagonal numeric tests proved the old AABB corner blocked a direction the ellipsoid clears.
- **Camera pcode.** The native decomp gave the rig, the bridge (`FUN_0046f1b0`), and the call order,
  but not the follow math. The offset/height/pitch lived in `SCRIPTS.RPC`; a custom bytecode
  disassembler recovered it. Lesson: budget for a VM tool when the logic is scripted.
- **Flag-byte mask shift.** `M_FLAG_BYTE << (8*i)` vs `<< i` looked plausible in C; only a
  multi-byte round-trip test caught it.
- **Scratch-copy delta.** The dispatcher applied an entity delta to a scratch copy, losing unsent
  fields. The end-to-end "unsent fields survive" assertion caught the design error.

## 9. Note template

```md
## <subject>
Question:
Artifact/hash/decomp:
Addresses / line ranges:
Observed (raw bytes/instructions):
Interpretation:
Confidence: V/G/port-decision; assumptions:
Validation (test/mutation/writer-reader):
Residual unknown:
```

## 10. Anti-patterns

- "The decompiler says so" as the only evidence.
- Reading the reader but not the writer.
- Trusting a function name or a variable name over a destination offset.
- Assuming a pointer type from a `void *` parameter.
- Treating a plausible branch tree as the compiler's branch tree.
- Writing a handler that parses correctly but applies to the wrong object.
- Declaring a slice done without a mutation test and an independent audit.

## 11. Provenance map

Keep `docs/LIFT-MAP.md` as the crosswalk between retail anchors and port functions. A `FUN_*`
comment in code should have a map row; a lifted function should name its anchor, behavior, and
audit. Put the long explanation in the map, and keep the code header to 2–4 stable lines so it
does not rot. Renaming retail symbols remains a separate, evidence-gated ledger apply.
