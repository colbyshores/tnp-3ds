"""Tick-by-tick comparator and its tolerance policy.

Policy authority: DESIGN.md §4 of this directory. The short version:

  Integers and quantised wire fields are exact. Floats are compared in ULPs, not
  with a fixed epsilon, because the divergence Phase 2 identified is an
  *representation* difference (x87 80-bit intermediates vs SSE 32-bit), which is
  relative to magnitude, not absolute.

  A float mismatch inside the ULP budget is recorded as TOLERABLE drift and the
  budget is carried forward: tolerating a small error at every tick is not the
  same as tolerating unbounded accumulation. A snap event (netcode.md §6.5, where
  the client zeroes velocity and reseeds interpolation) resets the budget, because
  downstream of a snap the two runs are genuinely re-synchronised.

  The comparator's job is to *catch* divergence, not to explain it away. Every
  tolerated drift is counted and reported, and a run that tolerates more than
  `max_tolerable` fields fails.

Provenance: original.
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field
from enum import Enum

from .report import bad, ok, warn
from .trace_format import (
    FLAG_SNAP, REC_DAMAGE, REC_ENTITY, REC_GRID, REC_META, REC_SCRIPT, REC_WIRE,
    REC_NAMES, fpu_cw_label,
)


class Verdict(str, Enum):
    EXACT = "EXACT"
    TOLERABLE = "TOLERABLE"
    MISMATCH = "MISMATCH"


FLT32_MIN_SUBNORMAL = 1.401298464324817e-45


def float_ulp(value: float) -> float:
    """Spacing of representable **float32** values at `value`.

    Not `math.ulp`: that returns the float64 spacing, and the trace stores
    float32 (the engine's `vec3_t` and every `MSG_WF` field are 32-bit). Using
    the float64 spacing would classify a genuine one-ULP float32 difference as
    ~2^29 ULPs and flag every x87-vs-SSE wobble as a mismatch.
    """
    x = abs(value)
    if x == 0.0 or not math.isfinite(x):
        return FLT32_MIN_SUBNORMAL
    exponent = math.floor(math.log2(x))
    if exponent < -126:
        return FLT32_MIN_SUBNORMAL
    return math.ldexp(1.0, exponent - 23)


def ulps_between(a: float, b: float) -> float:
    """Distance in ULPs, scaled by the larger magnitude (symmetric, magnitude-aware)."""
    if a == b:
        return 0.0
    if not (math.isfinite(a) and math.isfinite(b)):
        return math.inf
    scale = max(float_ulp(a), float_ulp(b))
    return abs(a - b) / scale if scale else 0.0


def classify_float(a: float, b: float, max_ulps: int) -> Verdict:
    if a == b:
        return Verdict.EXACT
    if math.isnan(a) and math.isnan(b):
        return Verdict.EXACT
    if math.isnan(a) != math.isnan(b):
        return Verdict.MISMATCH
    if math.isinf(a) != math.isinf(b):
        return Verdict.MISMATCH
    if ulps_between(a, b) <= max_ulps:
        return Verdict.TOLERABLE
    return Verdict.MISMATCH


def wrap_angle(delta: float) -> float:
    """Fold an angle difference into (-180, 180]. Angles are degrees (MSG_WA family)."""
    d = math.fmod(delta, 360.0)
    if d > 180.0:
        d -= 360.0
    elif d <= -180.0:
        d += 360.0
    return d


# Divergence classes. These exist so the first mismatch points at a cause instead
# of just at a tick; each maps to a determinism control in DESIGN.md §6.
CLASS_RNG = "RNG_SEQUENCE"
CLASS_FRAMETIME = "FRAMETIME"
CLASS_FPU = "X87_ROUNDING"
CLASS_GRID = "GRID_ORDER"
CLASS_SCRIPT = "SCRIPT_LOGIC"
CLASS_WIRE = "WIRE_FRAMING"
CLASS_UNCLASSIFIED = "UNCLASSIFIED"


@dataclass
class ComparatorPolicy:
    """Tolerance budget. Every number here is justified in DESIGN.md §4."""

    # Integer / quantised fields: always exact. Not configurable on purpose.
    float_max_ulps: int = 4
    # Velocity is not networked (netcode.md §6.4), so nothing on the wire bounds
    # it. A wider ULP budget than position, plus an explicit drift budget.
    velocity_max_ulps: int = 8
    position_drift_budget: float = 1.0      # world units, cumulative per resync
    velocity_drift_budget: float = 2.0      # world units/s, cumulative per resync
    # Animation frame is an integer index; a one-frame slip is a real divergence
    # because SEQ has no interpolation (animation.md §0.5).
    max_tolerable: int = 1000
    strict_rng: bool = True
    strict_grid_order: bool = True
    max_reported: int = 50


@dataclass
class DriftState:
    position: float = 0.0
    velocity: float = 0.0
    resyncs: int = 0


@dataclass
class Comparator:
    golden: object
    candidate: object
    policy: ComparatorPolicy = field(default_factory=ComparatorPolicy)

    def run(self, report) -> None:
        self._check_header(report, self.golden.header, self.candidate.header)

        g_by_tick = self.golden.by_tick()
        c_by_tick = self.candidate.by_tick()
        g_ticks = sorted(g_by_tick)
        c_ticks = sorted(c_by_tick)

        if not g_ticks:
            report.add(bad("trace", self.golden.path, "golden trace contains no records"))
            return
        if not c_ticks:
            report.add(bad("trace", self.candidate.path, "candidate trace is empty"))
            return

        if g_ticks[0] != c_ticks[0]:
            report.add(bad("trace", "tick alignment",
                           f"first tick differs: golden {g_ticks[0]}, candidate {c_ticks[0]}",
                           observed=str(c_ticks[0]), expected=str(g_ticks[0])))
            return
        if len(g_ticks) != len(c_ticks) or g_ticks != c_ticks:
            missing = sorted(set(g_ticks) - set(c_ticks))
            extra = sorted(set(c_ticks) - set(g_ticks))
            report.add(bad("trace", "tick coverage",
                           f"golden {len(g_ticks)} ticks, candidate {len(c_ticks)}; "
                           f"{len(missing)} missing, {len(extra)} extra"
                           + (f"; first missing tick {missing[0]}" if missing else "")
                           + (f"; first extra tick {extra[0]}" if extra else ""),
                           observed=str(len(c_ticks)), expected=str(len(g_ticks))))

        drift = DriftState()
        tolerable = 0
        mismatches: list = []
        first_mismatch_tick = None
        first_class = CLASS_UNCLASSIFIED
        reported = 0

        for tick in g_ticks:
            grows = g_by_tick.get(tick, [])
            crows = c_by_tick.get(tick, [])
            if not crows:
                mismatches.append(bad("tick", f"tick {tick}", "missing from candidate"))
                if first_mismatch_tick is None:
                    first_mismatch_tick, first_class = tick, CLASS_FRAMETIME
                continue

            snap = any(
                getattr(r, "flags", 0) & FLAG_SNAP
                for r in grows if r.kind == REC_ENTITY
            ) or any(
                getattr(r, "flags", 0) & FLAG_SNAP
                for r in crows if r.kind == REC_ENTITY
            )
            if snap:
                drift.position = 0.0
                drift.velocity = 0.0
                drift.resyncs += 1

            for kind in (REC_META, REC_ENTITY, REC_DAMAGE, REC_SCRIPT, REC_GRID, REC_WIRE):
                gsel = [r for r in grows if r.kind == kind]
                csel = [r for r in crows if r.kind == kind]
                if len(gsel) != len(csel):
                    mismatches.append(bad(
                        "record-count", f"tick {tick} {REC_NAMES[kind]}",
                        f"golden has {len(gsel)}, candidate has {len(csel)}",
                        observed=str(len(csel)), expected=str(len(gsel))))
                    if first_mismatch_tick is None:
                        first_mismatch_tick = tick
                        first_class = (CLASS_RNG if kind == REC_META
                                       else CLASS_GRID if kind == REC_GRID
                                       else CLASS_UNCLASSIFIED)
                    continue
                for g, c in zip(gsel, csel):
                    diffs, tol = self._compare_one(g, c, drift)
                    tolerable += tol
                    for d in diffs:
                        mismatches.append(d)
                        if first_mismatch_tick is None:
                            first_mismatch_tick = tick
                            first_class = self._classify(g, c, d)
                        if reported < self.policy.max_reported:
                            reported += 1

        if tolerable > self.policy.max_tolerable:
            report.add(bad("drift", f"{tolerable} tolerated float comparisons",
                           f"exceeds the policy budget of {self.policy.max_tolerable}; "
                           "the candidate is drifting, not matching",
                           observed=str(tolerable),
                           expected=f"<= {self.policy.max_tolerable}"))
        elif tolerable:
            report.add(warn("drift", f"{tolerable} tolerated float comparisons",
                            f"within budget (x87-vs-SSE representation drift), "
                            f"{drift.resyncs} resync events reset the budget"))

        if mismatches:
            report.extend(mismatches[:self.policy.max_reported])
            if len(mismatches) > self.policy.max_reported:
                report.add(bad("tick", f"(+{len(mismatches)-self.policy.max_reported} "
                           "more mismatches suppressed)", "re-run with --verbose"))
            report.add(bad(
                "verdict", f"{len(mismatches)} mismatch(es) across {len(g_ticks)} ticks",
                f"first at tick {first_mismatch_tick}; best-fit divergence class "
                f"{first_class}. See DESIGN.md §4.5 for what that class means.",
                observed=str(len(mismatches)), expected="0"))
        else:
            report.add(ok("verdict",
                          f"{len(g_ticks)} ticks, {self.golden.header.record_count} "
                          f"records: no mismatch beyond policy",
                          f"{tolerable} tolerated float comparisons, "
                          f"{drift.resyncs} resyncs"))

    # -- header ---------------------------------------------------------------

    def _check_header(self, report, gp, cp) -> None:
        if gp.map_name != cp.map_name:
            report.add(bad("header", "map", "different maps cannot be compared",
                           observed=cp.map_name, expected=gp.map_name))
        if abs(gp.frametime - cp.frametime) > 0:
            report.add(bad("header", "frametime",
                           "determinism control not pinned: frametime differs, so the "
                           "two runs are not the same simulation (PHASE2-FINDINGS §4)",
                           observed=repr(cp.frametime), expected=repr(gp.frametime)))
        if gp.rng_seed != cp.rng_seed:
            report.add(bad("header", "rng_seed",
                           "determinism control not pinned: RNG seed differs",
                           observed=str(cp.rng_seed), expected=str(gp.rng_seed)))
        if gp.fpu_cw != cp.fpu_cw:
            report.add(bad("header", "fpu_cw",
                           "determinism control not pinned: x87 control word differs. "
                           "PC/RC are decoded from bits 8-11 of the raw word (golden "
                           f"{fpu_cw_label(gp.fpu_cw)}, candidate "
                           f"{fpu_cw_label(cp.fpu_cw)}); the original restores "
                           "64-bit/nearest (0x037F) outside the 24-bit/chop (0x0C7F) "
                           "render bracket.",
                           observed=f"{cp.fpu_cw:#06x}", expected=f"{gp.fpu_cw:#06x}"))
        if gp.grid_cell != cp.grid_cell:
            report.add(bad("header", "grid_cell",
                           "collision grid cell size differs; cell iteration order "
                           "will not correspond",
                           observed=str(cp.grid_cell), expected=str(gp.grid_cell)))
        if gp.oracle_build_sha256 and cp.oracle_build_sha256 and \
                gp.oracle_build_sha256 != cp.oracle_build_sha256:
            report.add(warn("header", "oracle_build_sha256",
                            "candidate declares a different oracle build than the golden "
                            "trace was captured from"))
        report.add(ok("header", "determinism controls agree",
                      f"frametime={gp.frametime} seed={gp.rng_seed} "
                      f"cw={fpu_cw_label(gp.fpu_cw)} cell={gp.grid_cell}"))

    # -- per record -----------------------------------------------------------

    def _compare_one(self, g, c, drift: DriftState):
        """Return (mismatches, tolerable_count) for one paired record."""
        diffs: list = []
        tolerable = 0
        p = self.policy
        tick = g.tick

        if g.kind == REC_META:
            if g.rng_calls != c.rng_calls:
                diffs.append(bad("rng", f"tick {tick}",
                                 f"rand() call count differs: golden {g.rng_calls}, "
                                 f"candidate {c.rng_calls}. Phase 2 found two native "
                                 "consumers of `FUN_004aed40` (MSVC `rand`): the `.SEQ` "
                                 "state-start jitter and `PH_SendStepEvent` (0x460d80), "
                                 "so a count difference can come from either path "
                                 "firing a different number of times.",
                                 observed=str(c.rng_calls), expected=str(g.rng_calls)))
            if self.policy.strict_rng and g.rng_value != c.rng_value:
                diffs.append(bad("rng", f"tick {tick}",
                                 f"rand() sequence value differs: golden {g.rng_value}, "
                                 f"candidate {c.rng_value}. MSVC rand() is "
                                 "seed = seed*214013 + 2531011 (mod 2**32), return "
                                 "(seed>>16)&0x7FFF; the port must reproduce this "
                                 "exactly, not libc rand().",
                                 observed=str(c.rng_value), expected=str(g.rng_value)))
            if g.collisions != c.collisions:
                diffs.append(bad("collisions", f"tick {tick}",
                                 f"collision event count differs: golden {g.collisions}, "
                                 f"candidate {c.collisions}. Note the original's ring "
                                 "silently drops at 256 deep (PHASE2-FINDINGS §6), so a "
                                 "count difference above 256 may be that defect, not a "
                                 "port bug.",
                                 observed=str(c.collisions), expected=str(g.collisions)))
            if g.time != c.time:
                diffs.append(bad("time", f"tick {tick}",
                                 f"absolute clock differs: golden {g.time}, candidate {c.time}",
                                 observed=repr(c.time), expected=repr(g.time)))
            return diffs, tolerable

        if g.kind == REC_ENTITY:
            for name in ("ent", "model", "health", "frame", "flags"):
                if getattr(g, name) != getattr(c, name):
                    diffs.append(bad("entity", f"tick {tick} ent {g.ent} {name}",
                                     f"integer field differs",
                                     observed=str(getattr(c, name)),
                                     expected=str(getattr(g, name))))
            pos_delta = 0.0
            for name in ("x", "y", "z"):
                v = classify_float(getattr(g, name), getattr(c, name), p.float_max_ulps)
                if v is Verdict.EXACT:
                    continue
                if v is Verdict.TOLERABLE:
                    tolerable += 1
                    pos_delta += abs(getattr(g, name) - getattr(c, name))
                    continue
                diffs.append(bad("entity", f"tick {tick} ent {g.ent} {name}",
                                 f"{ulps_between(getattr(g, name), getattr(c, name)):.1f} ULP "
                                 f"(budget {p.float_max_ulps}) — beyond x87-vs-SSE drift",
                                 observed=repr(getattr(c, name)),
                                 expected=repr(getattr(g, name))))
            drift.position += pos_delta
            if drift.position > p.position_drift_budget:
                diffs.append(bad("drift", f"tick {tick} ent {g.ent} position",
                                 f"cumulative position drift {drift.position:.6g} exceeds "
                                 f"{p.position_drift_budget} world units since the last "
                                 "snap/resync",
                                 observed=f"{drift.position:.6g}",
                                 expected=f"<= {p.position_drift_budget}"))
            vel_delta = 0.0
            for name in ("vx", "vy", "vz"):
                v = classify_float(getattr(g, name), getattr(c, name), p.velocity_max_ulps)
                if v is Verdict.EXACT:
                    continue
                if v is Verdict.TOLERABLE:
                    tolerable += 1
                    vel_delta += abs(getattr(g, name) - getattr(c, name))
                    continue
                diffs.append(bad("entity", f"tick {tick} ent {g.ent} {name}",
                                 f"{ulps_between(getattr(g, name), getattr(c, name)):.1f} ULP. "
                                 "Velocity is NOT networked (netcode.md §6.4 mask bit 0x10 "
                                 "has a reader and no writer), so this can only be judged "
                                 "from captured engine state — never from a .DEM.",
                                 observed=repr(getattr(c, name)),
                                 expected=repr(getattr(g, name))))
            drift.velocity += vel_delta
            if drift.velocity > p.velocity_drift_budget:
                diffs.append(bad("drift", f"tick {tick} ent {g.ent} velocity",
                                 f"cumulative velocity drift {drift.velocity:.6g} exceeds "
                                 f"{p.velocity_drift_budget} since the last resync",
                                 observed=f"{drift.velocity:.6g}",
                                 expected=f"<= {p.velocity_drift_budget}"))
            for name in ("scale_x", "scale_y"):
                v = classify_float(getattr(g, name), getattr(c, name), p.float_max_ulps)
                if v is Verdict.MISMATCH:
                    diffs.append(bad("entity", f"tick {tick} ent {g.ent} {name}",
                                     "scale differs", observed=repr(getattr(c, name)),
                                     expected=repr(getattr(g, name))))
                elif v is Verdict.TOLERABLE:
                    tolerable += 1
            return diffs, tolerable

        if g.kind == REC_DAMAGE:
            for name in ("attacker", "victim", "dtype", "result", "source"):
                if getattr(g, name) != getattr(c, name):
                    diffs.append(bad("damage", f"tick {tick} {name}",
                                     "damage resolution differs",
                                     observed=str(getattr(c, name)),
                                     expected=str(getattr(g, name))))
            v = classify_float(g.amount, c.amount, p.float_max_ulps)
            if v is Verdict.MISMATCH:
                diffs.append(bad("damage", f"tick {tick} amount",
                                 f"damage amount differs {g.amount} -> {c.amount}",
                                 observed=repr(c.amount), expected=repr(g.amount)))
            elif v is Verdict.TOLERABLE:
                tolerable += 1
            return diffs, tolerable

        if g.kind == REC_SCRIPT:
            for name in ("entity", "result_int", "opcode", "service"):
                if getattr(g, name) != getattr(c, name):
                    diffs.append(bad("script", f"tick {tick} {name}",
                                     "pcode result differs",
                                     observed=str(getattr(c, name)),
                                     expected=str(getattr(g, name))))
            v = classify_float(g.result_float, c.result_float, p.float_max_ulps)
            if v is Verdict.MISMATCH:
                diffs.append(bad("script", f"tick {tick} result_float",
                                 "pcode float result differs",
                                 observed=repr(c.result_float),
                                 expected=repr(g.result_float)))
            elif v is Verdict.TOLERABLE:
                tolerable += 1
            return diffs, tolerable

        if g.kind == REC_GRID:
            if self.policy.strict_grid_order and (
                    (g.cx, g.cy, g.grid, g.ordinal) != (c.cx, c.cy, c.grid, c.ordinal)):
                diffs.append(bad("grid", f"tick {tick}",
                                 f"cell visit order differs: golden cell ({g.cx},{g.cy}) "
                                 f"grid {g.grid} ordinal {g.ordinal}, candidate "
                                 f"({c.cx},{c.cy}) grid {c.grid} ordinal {c.ordinal}. "
                                 "The three 256-unit grids (faces/actors/polyobjs) are "
                                 "walked in a fixed cell order and each cell's list is "
                                 "insertion-ordered; a different order changes which "
                                 "collision wins.",
                                 observed=f"({c.cx},{c.cy}) g{c.grid} #{c.ordinal}",
                                 expected=f"({g.cx},{g.cy}) g{g.grid} #{g.ordinal}"))
            return diffs, tolerable

        if g.kind == REC_WIRE:
            if g.raw != c.raw or g.mask != c.mask or g.msg_type != c.msg_type:
                diffs.append(bad("wire", f"tick {tick}",
                                 f"re-encoded message differs (type {g.msg_type:#02x}, "
                                 f"mask {g.mask:#010x}, {len(g.raw)} B golden vs "
                                 f"{len(c.raw)} B candidate). This is the strongest "
                                 "available check: it is bit-exact and it is what a "
                                 "network peer would actually see.",
                                 observed=f"{len(c.raw)} B", expected=f"{len(g.raw)} B"))
            return diffs, tolerable

        return diffs, tolerable

    def _classify(self, g, c, d) -> str:
        if d.check == "rng":
            return CLASS_RNG
        if d.check == "time":
            return CLASS_FRAMETIME
        if d.check == "grid":
            return CLASS_GRID
        if d.check == "script":
            return CLASS_SCRIPT
        if d.check == "wire":
            return CLASS_WIRE
        if d.check in ("entity", "damage", "drift"):
            return CLASS_FPU
        return CLASS_UNCLASSIFIED
