#!/usr/bin/env python3
"""provenance_check.py - does every source file say where it comes from? (PROJECT-SPEC 3.4)

    python3 tools/provenance_check.py [--list]

Looks at every source file under src/ and tools/ (tracked, or new and not ignored) and
exits 1 when the comment at its top has no provenance statement. A statement is a line

    Provenance: <class> ...

with one of these classes; the first one named counts.

    original        written for this port, no counterpart in the game
    spec-derived    behaviour or format taken from the project's notes on the game, from the
                    decompiled program or from recovered sources read as documentation;
                    the code is written here
    GPL-derived     adapted from, or named after, a source released under the GPL
    source-derived  ported from a recovered source that states no licence. Not GPL. Such a
                    file is an open licensing question (PROJECT-SPEC 3.1) and is always
                    listed; it does not fail the check.

The older block "Licensing posture ... GPL v2 derivative ... specification only" counts as
spec-derived, "Original code" at the start of a sentence as original.

--list prints the class of every file.
The check reads what a file claims. It cannot know whether the claim is true.

Provenance: original.
"""
import argparse
import collections
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SUFFIXES = {".c", ".h", ".inc", ".s", ".S", ".py", ".sh", ".rsf", ".mk"}
CLASSES = ("original", "spec-derived", "GPL-derived", "source-derived")

STATED = re.compile(r"\bProvenance(?: \([^)]*\))?:\s*(.{0,300})", re.I | re.S)
CLASS = re.compile("|".join(CLASSES), re.I)
POSTURE = re.compile(r"\bLicensing(?: posture)?\b.{0,80}?GPL v2.{0,300}?specification only", re.I | re.S)
ORIGINAL = re.compile(r"(?:^|[.\n])\s*Original code\b")


def is_source(path):
    return path.suffix in SUFFIXES or path.name.startswith("Makefile")


def source_files():
    out = subprocess.run(
        ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard", "src", "tools"],
        cwd=ROOT, check=True, stdout=subprocess.PIPE).stdout.decode()
    files = {ROOT / name for name in out.split("\0") if name}
    return sorted(f for f in files if is_source(f) and f.is_file())


def header(text, path):
    """The comments before the first line of code; preprocessor lines may stand between."""
    if path.suffix == ".py":
        found = re.match(r'(?:\s*#[^\n]*\n|\s*\n)*(?:[rRuU]?("""|\'\'\')(.*?)\1)?', text, re.S)
        return found.group(0)
    if path.suffix in {".sh", ".rsf", ".mk"} or path.name.startswith("Makefile"):
        return re.match(r"(?:[ \t]*#[^\n]*(?:\n|$)|[ \t]*\n)*", text).group(0)
    parts, at = [], 0
    token = re.compile(r"\s+|/\*.*?\*/|//[^\n]*|#(?:[^\n\\]|\\.)*", re.S)
    while (found := token.match(text, at)) and found.end() > at:
        at = found.end()
        if found.group(0).startswith("/"):
            parts.append(found.group(0))
    return "\n".join(parts)


def classify(text, path):
    """The class of one file, or None."""
    top = re.sub(r"^[ \t]*(?:/\*+|\*(?!/)|//|#)[ \t]?", "", header(text, path), flags=re.M)
    for said in STATED.finditer(top):
        named = CLASS.search(said.group(1))
        if named:
            return next(c for c in CLASSES if c.lower() == named.group(0).lower())
    if POSTURE.search(top):
        return "spec-derived"
    if ORIGINAL.search(top):
        return "original"
    return None


def main():
    ap = argparse.ArgumentParser(description="Check the provenance statements under src/ and tools/.")
    ap.add_argument("--list", action="store_true", help="print the class of every file")
    args = ap.parse_args()

    files = source_files()
    if not files:
        print("provenance: no source files found", file=sys.stderr)
        return 2
    found = {f: classify(f.read_text(encoding="utf-8", errors="replace"), f) for f in files}
    if args.list:
        for f, kind in found.items():
            print(f"{kind or 'MISSING':15} {f.relative_to(ROOT)}")
    count = collections.Counter(found.values())
    print(f"provenance: {len(files)} files: "
          + ", ".join(f"{count[c]} {c}" for c in CLASSES) + f", {count[None]} without a statement")
    for f, kind in found.items():
        if kind == "source-derived":
            print(f"  open licence question: {f.relative_to(ROOT)}")
    missing = [f for f, kind in found.items() if kind is None]
    if missing and not args.list:
        for f in missing:
            print(f"  no statement: {f.relative_to(ROOT)}")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
