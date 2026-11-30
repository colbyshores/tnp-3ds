# Foundation pass — Phase 2 (types, coverage, name application)

**Workspace:** `~/tools/ws/tnp_analysis` (Ghidra 12.1.4, retrokit 0.2.1).
**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Date:** 2026-11-30. Single-writer pass; snapshot `~/tools/ws/tnp_snapshot_v1` refreshed at the end.
**Confidence per PROJECT-SPEC §0.4.**

## Environment (every command)

```bash
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64
export GHIDRA_INSTALL_DIR=$HOME/tools/ghidra-12.1.4
export PATH=$HOME/tools/retrokit/.venv/bin:$PATH
```

## 1. Coverage — close the gaps

### Before
- `decomp/functions.csv`: **4012** functions, **448** non-`FUN_` names.
- recomp code-start map (`fixup_interpret_as_code.sci`, 1294 unique starts) vs 4012: **1214 exact / 4 inside / 76 uncovered**. (coverage.md recorded 105 uncovered against the older 3981-function set; the intervening names-pipeline entry pass had already absorbed 29 of them.)
- `retrokit entries` residual: **32** addresses (`notes/entries_auto.txt`).

### What was run
1. `retrokit entries . -o notes/entries_auto.txt` → 32 uncovered `.text` addresses.
2. Regenerated the recomp-uncovered list against the live `functions.csv` (script below) → `notes/recomp_uncovered.txt` (76).
3. Built a combined seed `notes/seed_combined.txt` = entries ∪ recomp-uncovered, deduped → **106** addresses.
4. `retrokit reexport . --entries notes/seed_combined.txt` → Ghidra created functions at the seeds and cascaded new call targets across 3 entry passes.
5. `retrokit names .` (see §2) ran a further entry pass.
6. Final `retrokit reexport .`.

### After
- `decomp/functions.csv`: **4104** functions (**+92** over the 4012 baseline).
- recomp map vs 4104: **1289 exact / 4 inside / 1 uncovered** (99.6 % exact). The single remaining uncovered recomp start is **`0x4a8408`**.
- `retrokit entries` residual: **35** addresses (`notes/entries_residual.txt`) — pointer-table targets and padding-preceded stubs Ghidra still cannot attribute to a body (vtable/RTTI-covered; low value).

### Residual gap
- **1** recomp code-start uncovered (`0x4a8408`).
- **35** `retrokit entries` addresses uncovered (mostly vtable/pointer-table targets already named via RTTI).

Regenerate the recomp-uncovered list with:
```bash
python3 - <<'PY'
import re,bisect
recomp="/mnt/nas/Development/Take_No_Prisoners/research/sources/take_no_prisoners-recomp/game/recomp/Game-main/default/llasm/fixup_interpret_as_code.sci"
uniq=sorted(set(int(m.group(1),16) for l in open(recomp) if (m:=re.match(r'loc_([0-9A-Fa-f]+)',l.strip()))))
funcs=[]
for line in open("decomp/functions.csv").readlines()[1:]:
    p=line.split(","); funcs.append((int(p[0],16),int(p[2])))
funcs.sort(); a=[x for x,_ in funcs]; s=[z for _,z in funcs]; fs=set(a)
def inside(x):
    i=bisect.bisect_right(a,x)-1; return i>=0 and a[i]<=x<a[i]+s[i]
unc=[x for x in uniq if x not in fs and not inside(x)]
print(len(unc)); open("notes/recomp_uncovered.txt","w").write("".join("%08x\n"%x for x in unc))
PY
```

## 2. Name proposals applied

`retrokit names .` applied all three proposal CSVs in `notes/`:
- `names_seeds.csv` (52), `names_loaders.csv` (14), `names_audio.csv` (12) = **78 rows, 0 invalid, 78 renamed** (`ApplyNames.java> 78 rows from 3 files … 78 functions renamed`).
- Verified all 78 proposal addresses carry their proposed name in `decomp/functions.csv` (0 mismatches). Spot-checks: `00414e90 CAM_Init`, `00433660 DISK_Load`, `00440140 MM_MallocFromZone`, `00493f00 ParseVBMFile`, `0042b6e0 MSG_WA`, `004a19a0 CD_Init`.
- The reexport pipeline also re-applied the 232 MSVC RTTI virtual-method names from `decomp/classes.txt`.

**Total non-`FUN_` names after applying: 453** (448 baseline + RTTI cascade on the 92 new functions; the 78 proposals were already present in the baseline set from the prior session and were re-confirmed).

## 3. Data types — headless application: SUCCEEDED

All 16 runtime structs were created in the program's Data Type Manager headlessly (no GUI).

- Header: **`research/notes/types/engine-types.h`** (single C header, Ghidra-parseable — no preprocessor directives).
- Script: `~/tools/ws/tnp_analysis/ghidra_scripts_tnp/ApplyEngineTypes.java`.
- Command:
  ```bash
  $GHIDRA_INSTALL_DIR/support/analyzeHeadless \
    ~/tools/ws/tnp_analysis/ghidra_project Game \
    -process tnp.exe -noanalysis \
    -scriptPath ~/tools/ws/tnp_analysis/ghidra_scripts_tnp \
    -postScript ApplyEngineTypes.java \
    /mnt/nas/Development/Take_No_Prisoners/research/notes/types/engine-types.h
  ```
- Result: `dtypes 5318 -> 5349`, **16/16 structs present**, sizes verified against loader-validation.md §1.5/§2.2/§5.2:

  | struct | size | struct | size |
  |---|--:|---|--:|
  | `vbm_header_t` | 104 | `vpk_packdesc_t` | 64 |
  | `rplane_t` | 24 | `vpk_indexrec_t` | 76 |
  | `texture_system_t` | 28 | `res_idrec_t` | 80 |
  | `rface_t` | 136 | `zone_block_t` | 40 |
  | `bsp_node_t` | 92 | `rmiptex_t` | 20 |
  | `actor_t` | 28 | `texture_runtime_t` | 120 (partial) |
  | `polyentity_t` | 236 | `sfd_frame_t` | 8 |
  | `dimmer_t` | 48 | `seq_frame_t` | 24 |

- Program saved (`Save succeeded for processed file: /tnp.exe`).

### API notes (what blocked the first attempts)
- `ghidra.app.util.cparser.C.CParserSource` **does not exist** in Ghidra 12.1.4 — use `CParserUtils.parseHeaderFiles(DataTypeManager[], String[] names, String[] contents, DataTypeManager, TaskMonitor)`.
- `parseHeaderFiles` runs the C preprocessor, which resolves the header **by path**, so the header-name array element must be the **absolute file path** (a bare `"engine-types.h"` fails with `PreProcessor: File … not found`).
- The raw `new CParser(dtm).parse(InputStream)` form parses without error but registers **0** typedefs — do not use it for DTM population.
- Ghidra's C parser does **not** run the preprocessor on `#define`; the `#define ZONEID 0x1d4a11` had to be removed (value kept in a comment).
- `DataTypeManager` iteration is `getAllDataTypes()` (not `getDataTypeIterator`); lookup is the 2-arg `getDataType(CategoryPath, String)`.

### Not done (deferred, GUI or follow-up script)
The structs exist in the type program but are **not yet applied to function locals/params** (e.g. typing `ParseVBMFile`'s stack buffer as `vbm_header_t`, or `MungeTexture`'s `param_1` as `texture_runtime_t`). That is a per-address `applyDataType` pass, out of scope for the foundation pass. Next agent can extend `ApplyEngineTypes.java` with `getFunction(...).setParam(...)` / `createData(...)` calls, or apply them in the GUI against `ghidra_project/Game`.

## 4. Snapshot refresh

`cp -f decomp/* ~/tools/ws/tnp_snapshot_v1/decomp/` — snapshot now matches the workspace:
- **4104** functions, **453** non-`FUN_` names.
- Files refreshed: `functions.csv`, `tnp_decompiled.c` (5,931,712 B), `calls.txt`, `strings.txt`, `imports.txt`, `data_symbols.txt`, `fixups.txt`, `classes.txt`, `memory_blocks.txt`.

## Exact next commands

```bash
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64
export GHIDRA_INSTALL_DIR=$HOME/tools/ghidra-12.1.4
export PATH=$HOME/tools/retrokit/.venv/bin:$PATH
cd ~/tools/ws/tnp_analysis

# re-run coverage discovery any time
retrokit entries . -o notes/entries_auto.txt

# apply a subsystem's name proposals (each worker writes research/notes/names/<subsystem>.csv)
retrokit names . notes/names_<subsystem>.csv

# re-export after names/types
retrokit reexport .

# re-apply the type library after any workspace rebuild
$GHIDRA_INSTALL_DIR/support/analyzeHeadless ~/tools/ws/tnp_analysis/ghidra_project Game \
  -process tnp.exe -noanalysis \
  -scriptPath ~/tools/ws/tnp_analysis/ghidra_scripts_tnp \
  -postScript ApplyEngineTypes.java \
  /mnt/nas/Development/Take_No_Prisoners/research/notes/types/engine-types.h

# refresh the read-only snapshot for concurrent readers
cp -f decomp/* ~/tools/ws/tnp_snapshot_v1/decomp/
```
