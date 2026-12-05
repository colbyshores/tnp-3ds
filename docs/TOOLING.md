# Tooling — Take No Prisoners

Two toolchains. Do not confuse them:

- **Reverse engineering** — `retrokit` driving **Ghidra**, producing the decompilation the whole project is
  built from.
- **Port** — the asset/parity/engine code under `src/` and `tools/` that we *write* for the reconstruction.

---

## 1. Reverse-engineering toolchain

| What | Path |
|---|---|
| retrokit (the tool) | `/home/coleshores/tools/retrokit` (Python package; `retrokit/cli.py`) |
| Ghidra (decompiler underneath) | `/home/coleshores/tools/ghidra-12.1.4` |
| Target binary | `/mnt/nas/Development/Take_No_Prisoners/research/bin/tnp_z_extract/tnp.exe` |
| **Live** workspace (single writer) | `/home/coleshores/tools/ws/tnp_analysis` |
| Read-only decomp snapshots | `/home/coleshores/tools/ws/tnp_snapshot_v1`, `…/tnp_snapshot_v2` |
| Pre-apply backup | `/home/coleshores/tools/ws/tnp_analysis_backup_preapply_20261130_062456` |
| Demo-binary workspace | `/home/coleshores/tools/ws/tnp_demo_analysis` |
| Scratch workspace | `/home/coleshores/tools/ws/tnp_retail_scratch` |

A workspace holds `ghidra_project/`, `decomp/`, `logs/`, and `retrokit.json`. `retrokit.json` pins the exe,
compiler (`Microsoft Visual C++`), format (`PE`), Ghidra path, entry passes and options.

Generated evidence in `<workspace>/decomp/`:

| File | Contents |
|---|---|
| `tnp_decompiled.c` | full pseudo-C decompilation (~6 MB) |
| `functions.csv` | address, name, size, callers, callees |
| `calls.txt` | call edges (`srcaddr srcname -> dstaddr dstname`) |
| `strings.txt`, `fixups.txt`, `data_symbols.txt`, `imports.txt`, `classes.txt`, `memory_blocks.txt` | supporting evidence |

### Invocation

retrokit is **not** an installed console script (it is not on `PATH`). Run it as a module:

```sh
PYTHONPATH=/home/coleshores/tools/retrokit \
python3 -c "from retrokit.cli import main; import sys; sys.exit(main())" <COMMAND> ...
```

(There is no `if __name__ == "__main__"` guard, so `python3 -m retrokit.cli` silently does nothing — invoke
`main()` explicitly as above.)

### Commands used in this project

| Command | Purpose |
|---|---|
| `analyze <exe\|workspace> [-o out]` | import + auto-analysis into a workspace (PE, 3 entry passes, fuzzy sigs, prototypes) |
| `reexport <workspace>` | re-run fix-up passes and export again **without re-importing** (fast) |
| `names <workspace> <csv\|dir>` | apply `names_*.csv` proposals and re-export — **this is the serial name-apply step** |
| `show <workspace> <fn...>` | print decompiled functions |
| `info <exe>` | identify format/extender/compiler |
| `modules`, `classes`, `tables`, `entries` | module map, MSVC RTTI classes, pointer tables, uncovered code |
| `libs`, `sigs` | library evidence and signature matching |
| `doctor` | environment check |
| `convert` | game audio/video → MIDI/WAV/MP4 |
| `mcp <workspace>` | MCP server over workspaces (stdio) |

### Working discipline (enforced by `AGENTS.md`)

1. **Evidence is read-only.** Analysts read `~/tools/ws/tnp_snapshot_v2/decomp/`, never the live project.
2. **Only the coordinator writes names, serially,** to `~/tools/ws/tnp_analysis` via `retrokit names`, after
   snapshotting the workspace. Verifiers are strictly read-only.
3. Long Ghidra runs (`analyze`, `names`, `reexport`) are background processes and are watched; they can take
   minutes and must not be interrupted mid-import.

---

## 2. Port toolchain (built during Phase 3 — not RE)

| Tool | Path | Purpose |
|---|---|---|
| Asset tool | `tools/assets/` → `vpktool` | VPK list/extract/validate/repack; `.TEX`/`.SFD`/`.VBM`/`.SEQ`/`.RPC` validators; byte-exact repack |
| Shared asset lib | `src/asset/` → `libasset.a` | I/O-agnostic VPK/RLE codec used by both the tool and the engine |
| Parity harness | `tools/parity/` → `python3 -m parity …` | `.tnptrace` format + comparator; `assets`/`selftest`/`trace-info` subcommands; independent asset oracle |
| Engine | `src/engine/` | PAL-backed subsystems: resource, zone, map, tex, render, config, trace; `make` / `make boundary` |
| Platform layer | `src/pal/` → `libpal.a` | the only platform surface the engine may call |

Useful checks:

```sh
make -C src/engine && make -C src/engine boundary
./src/engine/tnp_engine --vpk TC/TNP.VPK --map 'MAPS\COMPANY.VBM' --frames 3
make -C src/engine/render/tests check
make -C src/engine/zone test
make -C tools/assets test
cd tools/parity && python3 -m parity selftest
```

## 3. Provenance and naming

- `docs/LIFT-MAP.md` is the crosswalk from retail anchors (`FUN_<VA>` / recovered names) to port
  functions, behavior, evidence, and residual status. Update it with every lifted slice.
- `DECOMPILER-RUNBOOK.md` is the methodology for turning the read-only decomp into testable
  evidence; `docs/LIFT-MAP.md` is the resulting index.
- Code comments carry a short provenance header (anchor, behavior, map pointer). The long
  explanation lives in the map/audit so it cannot drift across several files.
- Ledger renames remain evidence-gated: caller/anchor evidence, the `DEDUP.md` three-rule
  validation, a workspace snapshot, and a serial apply. `FUN_*` stays where no name is defensible.
