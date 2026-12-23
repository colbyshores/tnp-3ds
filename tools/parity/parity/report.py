"""Uniform result objects for every check, so exit codes and reports are mechanical.

A check never returns a bare bool: every result carries the population it measured
(numerator/denominator) and an evidence string. This exists because Phase 2 found
three lanes reporting rosier numbers than their own tables (PHASE2-FINDINGS.md §8.4).

Provenance: original.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from enum import Enum


class Status(str, Enum):
    PASS = "PASS"
    FAIL = "FAIL"
    WARN = "WARN"
    SKIP = "SKIP"


@dataclass
class Result:
    """One assertion about one population of shipped data."""

    check: str
    subject: str
    status: Status
    detail: str = ""
    observed: str = ""
    expected: str = ""
    # Population actually examined. A check that scanned 0 files must not report
    # success; `count == 0` is how a wrong --assets path looks like a pass.
    count: int = 0

    def as_dict(self) -> dict:
        return {
            "check": self.check,
            "subject": self.subject,
            "status": self.status.value,
            "detail": self.detail,
            "observed": self.observed,
            "expected": self.expected,
            "count": self.count,
        }


def ok(check: str, subject: str, detail: str = "", count: int = 0) -> Result:
    return Result(check, subject, Status.PASS, detail=detail, count=count)


def bad(check: str, subject: str, detail: str = "", observed: str = "",
        expected: str = "", count: int = 0) -> Result:
    return Result(check, subject, Status.FAIL, detail=detail, observed=observed,
                  expected=expected, count=count)


def warn(check: str, subject: str, detail: str = "", observed: str = "",
         expected: str = "", count: int = 0) -> Result:
    return Result(check, subject, Status.WARN, detail=detail, observed=observed,
                  expected=expected, count=count)


def skip(check: str, subject: str, detail: str = "") -> Result:
    return Result(check, subject, Status.SKIP, detail=detail)


@dataclass
class Report:
    """Aggregate of Results for one run."""

    results: list[Result] = field(default_factory=list)

    def add(self, result: Result) -> None:
        self.results.append(result)

    def extend(self, results) -> None:
        self.results.extend(results)

    def tally(self) -> dict[str, int]:
        out = {s.value: 0 for s in Status}
        for r in self.results:
            out[r.status.value] += 1
        return out

    @property
    def failed(self) -> bool:
        return any(r.status is Status.FAIL for r in self.results)

    def text(self, verbose: bool = False) -> str:
        lines: list[str] = []
        by_check: dict[str, list[Result]] = {}
        for r in self.results:
            by_check.setdefault(r.check, []).append(r)
        for check in sorted(by_check):
            rows = by_check[check]
            worst = Status.PASS
            order = [Status.PASS, Status.SKIP, Status.WARN, Status.FAIL]
            for r in rows:
                if order.index(r.status) > order.index(worst):
                    worst = r.status
            counts = {}
            for r in rows:
                counts[r.status.value] = counts.get(r.status.value, 0) + 1
            summary = " ".join(f"{k}={v}" for k, v in sorted(counts.items()))
            lines.append(f"[{worst.value:<4}] {check:<10} {len(rows):>5} result(s)  {summary}")
            for r in rows:
                show = verbose or r.status in (Status.FAIL, Status.WARN)
                if not show and r.check == "":
                    show = True
                if r.status in (Status.FAIL, Status.WARN) or verbose:
                    label = r.subject if r.detail else r.subject
                    lines.append(f"        {r.status.value:<4} {label}")
                    if r.detail:
                        lines.append(f"             {r.detail}")
                    if r.observed or r.expected:
                        lines.append(f"             observed={r.observed!r} expected={r.expected!r}")
        t = self.tally()
        lines.append("")
        lines.append(
            f"TOTAL  PASS={t['PASS']}  FAIL={t['FAIL']}  WARN={t['WARN']}  SKIP={t['SKIP']}"
        )
        return "\n".join(lines)

    def json(self) -> dict:
        return {"tally": self.tally(), "results": [r.as_dict() for r in self.results]}
