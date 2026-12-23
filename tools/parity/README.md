# `tools/parity` — differential parity harness

Proves parity by replay against the original, per `docs/PROJECT-SPEC.md` §3.2 item 3.
Design and honest coverage statement: **`DESIGN.md`**.

Language: **Python 3 (3.10+, developed on 3.13.2), stdlib only.** Rationale in
`DESIGN.md` §0. No game assets are bundled — every check reads a path you supply.

---

## Layout

```
tools/parity/
  DESIGN.md                 trace format, comparator policy, determinism controls,
                            and what parity can/cannot be proven
  README.md                 this file
  Makefile                  entry points for every check
  parity/
    __init__.py
    __main__.py             python3 -m parity
    cli.py                  subcommands
    report.py               Result/Report objects; every check reports a population
    sources.py              discovers loose files and .VPK archives under --assets
    vpk.py                  VPK reader + CCompressor RLE decoder
    asset_checks.py         the executable validation suite
    trace_format.py         .tnptrace reader/writer (format spec in DESIGN.md §3)
    comparator.py           tick-by-tick diff + tolerance policy (DESIGN.md §4)
```

---

## Commands

All from `tools/parity/`. `make` targets are the short form of the same commands.

### 1. Asset-load validation — runs today

Against the retail archives (needs `TC/TNP.VPK`, `TC/MAPS.VPK`, `TC/DEMO*.DEM`):

```
make assets ASSETS=/path/to/TC
```

or directly:

```
python3 -m parity assets --assets /mnt/nas/Development/Take_No_Prisoners/TC
```

Against a loose, uncompressed tree (the demo ISO's `data32/tnp`) — no VPK, no RLE:

```
python3 -m parity assets --assets /path/to/tnp_demo_iso/data32/tnp
```

Useful flags:

| flag | effect |
|---|---|
| `--check NAME` | run one check only (repeatable). Names: `vpk rle tex seq rpc sfd vbm dem` |
| `--no-vpk` | index loose files only, skip `.VPK` archives |
| `--verbose` | list passing rows with their detail |
| `--json` | machine-readable output |

Exit status is `1` if any check FAILs, `0` otherwise. WARNs never fail the run —
they mark a gap in what is pinned, not a defect in the data.

### Retail recordings against the port

```
python3 demo_parity.py --engine ../../src/engine/tnp_engine --assets /path/to/TC --work OUT
```

Decodes `DEMO1..3.DEM`, runs the port along them and prints one table per recording. `--verify`
checks the C decoder against `parity/demo_stream.py`, `--reuse` prints the tables again from
existing runs. Results and limits: `research/notes/PARITY-REPORT.md`.

### 2. Trace format + comparator selftest — runs today, needs no game data

```
make selftest
```

```
python3 -m parity trace-selftest
```

Synthesises traces and asserts the comparator separates identical / sub-ULP-tolerable
/ position-divergent / RNG-divergent / script-divergent, and that the writer and
reader round-trip. This tests the policy; it says nothing about the engine.

### 3. Inspect and diff golden traces — designed, needs an instrumented build

```
python3 -m parity trace-info  golden.tnptrace
python3 -m parity trace-diff  golden.tnptrace candidate.tnptrace
```

`trace-diff` exits `1` on any mismatch beyond policy and tags the first mismatch with
a divergence class (`RNG_SEQUENCE`, `FRAMETIME`, `GRID_ORDER`, `X87_ROUNDING`,
`SCRIPT_LOGIC`, `WIRE_FRAMING`). No `.tnptrace` files exist yet — producing them needs
the in-engine dumper described in `DESIGN.md` §7.

### 4. Everything

```
make check ASSETS=/path/to/TC      # selftest + asset suite
make clean
```

---

## What runs today vs what is designed-only

| | status |
|---|---|
| `.VPK` header + 64 B index parse and closure | **runs** — 2169 + 23 entries |
| `CCompressor` RLE decode of every compressed blob | **runs** — 1184 blobs |
| `.TEX` `rmiptex_t` 4-mip tiling | **runs** — 1033/1033 retail, 247/247 demo |
| `.SFD` frame-offset tiling | **runs** — 605 retail, 379 demo |
| `.SEQ` four-table closure + animation partition (visitation) + runtime loop/one-shot split | **runs** — 397/464/999/3922, 206 loops / 793 one-shots |
| `.RPC` magic, version gate, full six-sub-table + tail walk to EOF | **runs** — both images land on EOF (delta 0) |
| `.VBM` header, self-declared size, collision offset | **runs** — 23/23 (header only) |
| `.DEM` header | **runs** — body framing unpinned |
| `.tnptrace` reader/writer + tolerance policy | **runs** on synthetic data |
| Gameplay replay parity vs the original | **designed only** — needs the in-engine dumper (`DESIGN.md` §7) |
| `.DEM` replay | **designed only** — body framing not yet pinned |

---

## Reading a result

Every check reports a **population**, e.g. `1033/1033 .TEX tile exactly`, never a bare
pass. A check that scanned zero files reports `SKIP`, not `PASS` — a wrong `--assets`
path must not look like success.

A WARN means the harness could not pin something, not that the data is wrong. The
two you will see on shipped data are: `.DEM` body framing unpinned, and `DEFAULT.RPC`
minor 1 (the engine warns too). The `.RPC` info-table tail is now fully parsed to EOF,
so a short walk is a FAIL, not a WARN.
