"""Command line entry point: `python3 -m parity <subcommand>`.

Subcommands
  assets      Run the asset-load validation suite against a user-supplied path.
  trace-info  Dump the header and record census of a `.tnptrace` golden trace.
  trace-diff  Compare a candidate trace against a golden trace.
  trace-selftest  Round-trip the trace reader/writer and exercise the comparator.
  demo-selftest  Recordings the decoder must take and must refuse (no game data).

Provenance: original.
"""

from __future__ import annotations

import argparse
import json
import sys

from . import asset_checks, trace_format
from .comparator import Comparator, ComparatorPolicy
from .report import Report, Status


def _cmd_assets(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(
        prog="parity assets",
        description="Validate that shipped asset formats parse. Reads a user-supplied "
                    "path; bundles no game content.",
    )
    ap.add_argument("--assets", required=True,
                    help="Directory to scan. Loose trees, raw .VPK archives, or both.")
    ap.add_argument("--check", action="append", default=None,
                    help=f"Run only these checks (repeatable). One of {', '.join(asset_checks.ALL)}.")
    ap.add_argument("--no-vpk", action="store_true",
                    help="Do not index .VPK archives (loose files only).")
    ap.add_argument("--json", action="store_true", help="Emit machine-readable results.")
    ap.add_argument("--verbose", action="store_true", help="List passing rows too.")
    args = ap.parse_args(argv)

    from .sources import discover
    src = discover(args.assets, scan_vpks=not args.no_vpk)
    selected = tuple(args.check) if args.check else asset_checks.ALL
    unknown = [c for c in selected if c not in asset_checks.CHECKS]
    if unknown:
        print(f"unknown check(s): {', '.join(unknown)}", file=sys.stderr)
        return 2
    if not src.assets and not src.packs:
        print(f"parity assets: no assets found under {src.root}", file=sys.stderr)
        print("Pass --assets pointing at a loose game tree (e.g. the demo ISO's "
              "data32/tnp) or a directory containing TNP.VPK / MAPS.VPK.", file=sys.stderr)
        return 2

    report = asset_checks.run(src, selected)
    if args.json:
        payload = src.__dict__.copy()
        print(json.dumps({"root": src.root, "notes": src.notes, **report.json()}, indent=2))
    else:
        print(f"assets: {src.root}")
        print(f"  {len(src.assets)} assets indexed, {len(src.packs)} .VPK archive(s)")
        for note in src.notes[:10]:
            print(f"  note: {note}")
        if len(src.notes) > 10:
            print(f"  (+{len(src.notes)-10} more notes)")
        print()
        print(report.text(verbose=args.verbose))
    return 1 if report.failed else 0


def _cmd_trace_info(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(prog="parity trace-info")
    ap.add_argument("trace")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)
    try:
        reader = trace_format.TraceReader(args.trace)
    except trace_format.TraceError as exc:
        print(f"parity trace-info: {exc}", file=sys.stderr)
        return 2
    with reader:
        info = reader.info()
        census = reader.census()
    if args.json:
        print(json.dumps({"header": info, "census": census}, indent=2))
    else:
        for k, v in info.items():
            print(f"{k:<22} {v}")
        print()
        for kind, n in sorted(census.items()):
            print(f"{kind:<28} {n}")
    return 0


def _cmd_trace_diff(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(prog="parity trace-diff")
    ap.add_argument("golden")
    ap.add_argument("candidate")
    ap.add_argument("--max-mismatches", type=int, default=50)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)
    try:
        golden = trace_format.TraceReader(args.golden)
        candidate = trace_format.TraceReader(args.candidate)
    except trace_format.TraceError as exc:
        print(f"parity trace-diff: {exc}", file=sys.stderr)
        return 2
    report = Report()
    with golden, candidate:
        policy = ComparatorPolicy()
        Comparator(golden, candidate, policy).run(report)
    if args.json:
        print(json.dumps(report.json(), indent=2))
    else:
        print(report.text())
    return 1 if report.failed else 0


def _cmd_trace_selftest(argv: list[str]) -> int:
    """Prove the trace reader/writer round-trips and the comparator catches divergence.

    This is the only check that runs with no game data at all: it synthesises two
    traces and asserts the comparator separates identical / tolerable / divergent.
    """
    import os
    import tempfile

    from .comparator import classify_float
    from .trace_format import (
        TraceReader, TraceWriter, TraceHeader,
        EntityRecord, MetaRecord, ScriptRecord,
    )

    ap = argparse.ArgumentParser(prog="parity trace-selftest")
    ap.add_argument("--keep", action="store_true", help="Do not delete the scratch traces.")
    args = ap.parse_args(argv)
    report = Report()
    tmp = tempfile.mkdtemp(prefix="parity-selftest-")
    gpath = os.path.join(tmp, "golden.tnptrace")
    cpath = os.path.join(tmp, "candidate.tnptrace")

    def write(path: str, dx: float, hp: int, rng: int, script: int) -> None:
        w = TraceWriter(path, TraceHeader(
            oracle_build_sha256="0" * 64, map_name="SELFTEST",
            frametime=0.05, rng_seed=0, fpu_cw=0x037F,
            entity_stride=444, grid_cell=256.0,
            meta={"selftest": "1"},
        ))
        with w:
            for tick in range(10):
                w.add(MetaRecord(tick=tick, time=tick * 0.05, rng_calls=rng,
                                 rng_value=rng, collisions=0))
                w.add(EntityRecord(tick=tick, ent=1, model=1, health=hp, frame=1,
                                   x=10.0 + tick + dx, y=2.0, z=3.0,
                                   vx=0.5, vy=0.5, vz=0.5, scale_x=1.0, scale_y=1.0))
                w.add(ScriptRecord(tick=tick, entity=7, result_int=script,
                                   opcode=1, result_float=1.0))
            w.finalize()

    # Case 1: identical traces must produce zero mismatches.
    write(gpath, 0.0, 100, 1234, 5)
    write(cpath, 0.0, 100, 1234, 5)
    with TraceReader(gpath) as g, TraceReader(cpath) as c:
        r = Report()
        Comparator(g, c, ComparatorPolicy()).run(r)
        if any(x.status is Status.FAIL for x in r.results):
            report.add(trace_selftest_fail("identical traces reported a mismatch", r))
        else:
            report.add(trace_selftest_ok("identical traces compare clean"))

    # Case 2: one-ULP float wobble must be tolerated, not flagged.
    write(cpath, 1e-7, 100, 1234, 5)
    with TraceReader(gpath) as g, TraceReader(cpath) as c:
        r = Report()
        Comparator(g, c, ComparatorPolicy()).run(r)
        fails = [x for x in r.results if x.status is Status.FAIL]
        if fails:
            report.add(trace_selftest_fail(f"sub-ULP wobble flagged: {fails[0].detail}", r))
        else:
            report.add(trace_selftest_ok("sub-ULP x87/SSE wobble tolerated"))

    # Case 3: a real position divergence must be caught.
    write(cpath, 0.5, 100, 1234, 5)
    with TraceReader(gpath) as g, TraceReader(cpath) as c:
        r = Report()
        Comparator(g, c, ComparatorPolicy()).run(r)
        if not any(x.status is Status.FAIL for x in r.results):
            report.add(trace_selftest_fail("0.5-unit position divergence NOT caught", r))
        else:
            report.add(trace_selftest_ok("0.5-unit position divergence caught"))

    # Case 4: an RNG sequence divergence must be caught at the first divergent tick.
    write(cpath, 0.0, 100, 9999, 5)
    with TraceReader(gpath) as g, TraceReader(cpath) as c:
        r = Report()
        Comparator(g, c, ComparatorPolicy()).run(r)
        if not any(x.status is Status.FAIL for x in r.results):
            report.add(trace_selftest_fail("RNG divergence NOT caught", r))
        else:
            report.add(trace_selftest_ok("RNG sequence divergence caught"))

    # Case 5: a script-result divergence must be caught.
    write(cpath, 0.0, 100, 1234, 6)
    with TraceReader(gpath) as g, TraceReader(cpath) as c:
        r = Report()
        Comparator(g, c, ComparatorPolicy()).run(r)
        if not any(x.status is Status.FAIL for x in r.results):
            report.add(trace_selftest_fail("script result divergence NOT caught", r))
        else:
            report.add(trace_selftest_ok("script result divergence caught"))

    # Case 6: the reader must round-trip what the writer produced.
    write(cpath, 0.0, 100, 1234, 5)
    with TraceReader(cpath) as c:
        recs = list(c.records())
    if len(recs) != 30:
        report.add(trace_selftest_fail(f"round-trip lost records: {len(recs)} != 30"))
    else:
        report.add(trace_selftest_ok("writer/reader round-trip preserved 30 records"))

    # Case 7: classify_float must distinguish ULP tiers.
    tiers = {
        "exact": classify_float(1.0, 1.0, 4).name,
        "ulp1": classify_float(1.0, 1.0 + 2 ** -23, 4).name,
        "far": classify_float(1.0, 1.5, 4).name,
    }
    if tiers["exact"] != "EXACT" or tiers["ulp1"] not in ("TOLERABLE", "EXACT") \
            or tiers["far"] != "MISMATCH":
        report.add(trace_selftest_fail(f"classify_float tiers wrong: {tiers}"))
    else:
        report.add(trace_selftest_ok(f"classify_float tiers correct {tiers}"))

    if not args.keep:
        import shutil
        shutil.rmtree(tmp, ignore_errors=True)
    else:
        print(f"scratch traces in {tmp}")

    print(report.text(verbose=True))
    return 1 if report.failed else 0


def trace_selftest_ok(detail: str):
    from .report import ok
    return ok("selftest", detail)


def trace_selftest_fail(detail: str, report: Report | None = None):
    from .report import bad
    extra = ""
    if report:
        first = [x for x in report.results if x.status is Status.FAIL]
        if first:
            extra = first[0].detail
    return bad("selftest", detail, extra)


def _cmd_demo_selftest(argv: list[str]) -> int:
    from . import demo_selftest
    return demo_selftest.main()


COMMANDS = {
    "demo-selftest": _cmd_demo_selftest,
    "assets": _cmd_assets,
    "trace-info": _cmd_trace_info,
    "trace-diff": _cmd_trace_diff,
    "trace-selftest": _cmd_trace_selftest,
}


def main(argv: list[str] | None = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__ or "")
        print("subcommands: " + ", ".join(COMMANDS))
        return 0
    cmd = COMMANDS.get(argv[0])
    if cmd is None:
        print(f"unknown subcommand: {argv[0]}", file=sys.stderr)
        print("subcommands: " + ", ".join(COMMANDS), file=sys.stderr)
        return 2
    return cmd(argv[1:])


if __name__ == "__main__":
    raise SystemExit(main())
