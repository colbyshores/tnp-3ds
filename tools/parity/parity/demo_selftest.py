"""Recordings made here that `demo_stream` must decode or refuse. The limits are those of
src/engine/net/demo.c and dispatch.c, whose test is src/engine/net/tests/demo_test.c.

Provenance: original.
"""

from __future__ import annotations

import struct

from .demo_stream import DemoError, parse_demo

HEAD = b"VAMPDEMO" + bytes(4) + struct.pack("<fif", 0.5, 0x43, 40.0) + bytes(0x44 - 0x18)
MUSIC = b"\0\x2a" + struct.pack("<i", 5)


def record(body: bytes, time=1.0) -> bytes:
    return struct.pack("<fI", time, len(body)) + body


def text(n: int) -> bytes:
    """A class 0 TEXT record of n bytes."""
    return b"\0\x2e" + struct.pack("<fBi", 1.0, 0, 0) + b"x" * (n - 12) + b"\0"


def entity(count: int, records: int) -> bytes:
    return b"\0\x2d\0" + struct.pack("<h", count) + b"\0" + struct.pack("<Ih", 1, 7) * records


def players(count: int, teams: int) -> bytes:
    return (b"\0\x31" + bytes([count]) + (bytes(16) + b"p\0") * (count if count < 128 else 0) +
            bytes([teams]) + (bytes(5) + b"t\0") * (teams if teams < 128 else 0))


CASES = [  # what, body, how many messages (None: refused)
    ("class 0", MUSIC, 1),
    ("class 1, a reliable frame", b"\1" + struct.pack("<IH", 9, 6) + MUSIC, None),
    ("class 2", b"\2" + MUSIC[1:], None),
    ("class 3, an acknowledgement", b"\3" + struct.pack("<I", 9), None),
    ("0x7ff bytes", text(0x7FF), 1),
    ("0x800 bytes", text(0x800), None),
    ("a class byte alone", b"\0", None),
    ("a byte left over", MUSIC + b"\0", None),
    ("a cut message", MUSIC[:-1], None),
    ("JOINREQ, which no client gets", b"\0\x42", None),
    ("3 actor records", entity(3, 3), 1),
    ("fewer actor records than announced", entity(3, 2), None),
    ("-1 actor records", entity(-1, 0), None),
    ("513 actor records", entity(513, 0), None),
    ("welcome with 33 players", b"\0\x22" + struct.pack("<ii", 1, 33) + (bytes(16) + b"p\0") * 33, 1),
    ("welcome with -1 players", b"\0\x22" + struct.pack("<ii", 1, -1), None),
    ("33 players, 4 teams", players(33, 4), 1),
    ("34 players", players(34, 0), None),
    ("-1 players and teams mean none", players(255, 255), 1),
    ("34 destinations", b"\0\x32" + bytes(4) + bytes([34]) + bytes(34), None),
    ("-2 destinations mean none", b"\0\x32" + bytes(4) + bytes([254]), 1),
]


def main() -> int:
    failures = 0
    for what, body, want in CASES:
        try:
            got = len(list(parse_demo(HEAD + record(body))))
        except DemoError:
            got = None
        failures += got != want
        if got != want:
            print(f"FAIL {what}: {got}, expected {want}")
    for what, data in (("cut header", HEAD[:20]), ("other protocol", HEAD[:16] + b"\x42" + HEAD[17:]),
                       ("cut record", HEAD + record(MUSIC)[:-1])):
        try:
            list(parse_demo(data))
            failures += 1
            print(f"FAIL {what}: accepted")
        except DemoError:
            pass
    print(f"demo-selftest: {len(CASES) + 3} checks, {failures} failures")
    return failures != 0
