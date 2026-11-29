# Coverage — tnp.exe function-discovery pass

**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`, EP `0x4B0920`).
**Workspace:** `~/tools/ws/tnp_analysis` (Ghidra 12.1.4, retrokit 0.2.1).
**Date:** 2026-11-29. Confidence per PROJECT-SPEC §0.4.

## 1. Function counts before / after

| Stage | Functions | Δ | Evidence |
|---|---|---|---|
| Initial `retrokit analyze` (entry-passes=3) | **3720** | — | `decomp/functions.csv` (pre-pass), `memory_blocks.txt` (.text = 3720) |
| `retrokit entries` → uncovered code addresses | 95 addresses | — | `notes/missing.txt` (pointer-table targets + starts after padding) |
| `retrokit reexport --entries notes/missing.txt` | **3957** | +237 | `decomp/functions.csv`; entry passes cascade (new functions reveal further call targets) |
| `retrokit names` pipeline (extra entry pass) | **3981** | +24 | final `decomp/functions.csv` |

`retrokit entries` re-run after the first reexport reported **40** remaining uncovered addresses (down from 95); after the names pipeline the residual is smaller still. The remaining gaps are pointer-table targets and padding-preceded stubs that Ghidra still cannot attribute to a body.

## 2. Cross-check vs recomp's 1295 code-start map

`recomp/.../llasm/fixup_interpret_as_code.sci` = 1295 lines → **1294 unique** code-region starts (one duplicate). Normalised to 8-hex-digit VAs and compared against the final 3981-function set:

| Category | Count | % of 1294 |
|---|---|---|
| Function at the **exact** recomp start address | **1185** | **91.6 %** |
| Start falls **inside** an existing function (different start) | 4 | 0.3 % |
| **Uncovered** by any function | **105** | 8.1 % |

Before the reexport pass the exact-match rate was 1129/1294 (87.2 %); the entries pass raised it to 91.6 %. The 105 still-uncovered recomp starts are the highest-value remaining function-creation targets (small leaf routines / thunks Ghidra could not reach). List: `/tmp/kilo/recomp_uncovered_final.txt` (regenerate with the script in this note).

**Confidence:** confirmed — counts are direct set arithmetic over `functions.csv` and the recomp file.

## 3. Open questions / next coverage work
- The 105 uncovered recomp starts: feed to `retrokit reexport --entries` as a second seed file (they are known-good code starts with leading bytes recorded in the recomp file).
- 40 residual `retrokit entries` addresses: mostly vtable/pointer-table targets already covered by RTTI method naming; low priority.
