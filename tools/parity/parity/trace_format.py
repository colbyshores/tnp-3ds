"""`.tnptrace` golden-trace reader/writer.

Format authority: DESIGN.md §3 of this directory. This module is the only place
that knows the byte layout; the comparator and any future Wine dumper go through it.

Design constraints that shaped the layout:

* Velocity is captured even though it is **not on the wire** (netcode.md §6.4:
  mask bit 0x10 has a reader and no writer). It can therefore only be checked
  against captured engine state, never against a `.DEM` recording.
* Every determinism input that Phase 2 found to be a divergence source is in the
  header or the per-tick meta record: `frametime`, RNG seed and per-tick call
  count, the x87 FPU control word, and the collision-grid cell size.
* The header is fixed-size and versioned so a reader can reject a mismatched trace
  before it misinterprets a field, rather than silently reading garbage.

Provenance: original.
"""

from __future__ import annotations

import json
import os
import struct
import zlib
from dataclasses import dataclass, field

TRACE_MAGIC = b"TNPTRACE"
FORMAT_MAJOR = 1
FORMAT_MINOR = 0
HEADER_SIZE = 160
RECORD_HEADER = "<BBHI"          # kind, flags, tick, payload length
RECORD_HEADER_SIZE = 8
# Fixed 160-byte trace header, field by field (no repeat counts):
#   magic 8s | major H | minor H | build sha256 hex 64s | map 32s
#   frametime f | rng seed I | fpu control word i | entity stride i | grid cell f
#   tick count I | record count I | meta json length I | reserved I | reserved I
#   reserved 12s
HEADER_FMT = "<8sHH64s32sfIiifIIIII12s"

REC_META = 0x01
REC_ENTITY = 0x02
REC_DAMAGE = 0x03
REC_SCRIPT = 0x04
REC_GRID = 0x05
REC_WIRE = 0x06

REC_NAMES = {
    REC_META: "META",
    REC_ENTITY: "ENTITY",
    REC_DAMAGE: "DAMAGE",
    REC_SCRIPT: "SCRIPT",
    REC_GRID: "GRID",
    REC_WIRE: "WIRE",
}

# Entity flag bits carried in EntityRecord.flags.
FLAG_SNAP = 0x0001        # client snapped position and zeroed velocity (netcode.md §6.5)
FLAG_TELEPORT = 0x0002
FLAG_POLYOBJ = 0x0004     # actor flag 0x8000: angles travel in the 16-bit form
FLAG_NEW = 0x0008         # flag word bit31 clear on arrival -> "new or teleported"

# x87 control-word decode. The trace stores the **raw** 16-bit control word, not an
# MSVC `_control87` abstract constant. Precision is bits 8-9 and rounding is bits
# 10-11 of that raw word, so the label must be decoded from the word, never asserted
# from a fixed value. (The abstract `_MCW_PC`/`_MCW_RC` masks are a different number
# space and must not be applied to `fldcw`.)
FPU_PC_LABELS = {0b00: "24-bit", 0b01: "reserved", 0b10: "53-bit", 0b11: "64-bit"}
FPU_RC_LABELS = {0b00: "round-to-nearest", 0b01: "round-down",
                 0b10: "round-up", 0b11: "chop"}


def decode_fpu_cw(cw: int) -> tuple[str, str]:
    """Return (precision, rounding) labels decoded from a raw x87 control word.

    Precision is bits 8-9, rounding is bits 10-11. `0x037F` -> 64-bit/nearest,
    `0x027F` -> 53-bit/nearest, `0x0C7F` -> 24-bit/chop.
    """
    pc = (cw >> 8) & 0x3
    rc = (cw >> 10) & 0x3
    return FPU_PC_LABELS.get(pc, f"pc={pc}"), FPU_RC_LABELS.get(rc, f"rc={rc}")


def fpu_cw_label(cw: int) -> str:
    pc, rc = decode_fpu_cw(cw)
    return f"{cw:#06x} ({pc}, {rc})"


# Record payload layouts. Written out field-by-field with no repeat counts: a
# repeat count in a struct format is exactly the kind of shorthand that invites an
# off-by-one when the layout is being cross-checked against a C struct, and the
# byte offsets below are the specification.
#
#   ENTITY: ent(i32) model(u16) health(i32) flags(u32) frame(i32)
#           x y z vx vy vz yaw pitch roll scale_x scale_y (11 x f32)
#   Orientation is {yaw=+0xa4, pitch=+0xa8, roll=+0xac} per analysis/entity-axis.md.
ENTITY_FMT = "<iHiIifffffffffff"   # 62 B payload after the 8 B record header
META_FMT = "<ifiii"               # 20 B: rng_calls, time, rng_value, collisions, pad
DAMAGE_FMT = "<ihhhHHf"           # 18 B: attacker, victim, dtype, result, source, pad, amount
SCRIPT_FMT = "<iifhhhh"           # 20 B: entity, result_int, result_float, opcode, service, pad
GRID_FMT = "<ihhhii"              # 18 B: cx, cy, grid, ordinal, pad, pad
WIRE_FMT = "<HHH"                 # 6 B fixed part, then raw bytes

ENTITY_FIELDS = ("ent", "model", "health", "flags", "frame",
                 "x", "y", "z", "vx", "vy", "vz", "yaw", "pitch", "roll",
                 "scale_x", "scale_y")
META_FIELDS = ("tick", "time", "rng_calls", "rng_value", "collisions")
DAMAGE_FIELDS = ("tick", "attacker", "victim", "dtype", "source", "result", "amount")
SCRIPT_FIELDS = ("tick", "entity", "result_int", "result_float", "opcode", "service")
GRID_FIELDS = ("tick", "cx", "cy", "grid", "ordinal")


class TraceError(Exception):
    pass


def _pad(s: str, n: int) -> bytes:
    raw = s.encode("utf-8", "replace")[:n]
    return raw + b"\x00" * (n - len(raw))


@dataclass
class TraceHeader:
    oracle_build_sha256: str = ""
    map_name: str = ""
    frametime: float = 0.0
    rng_seed: int = 0
    # Raw x87 control word the run was captured under. 0x037F = 64-bit mantissa,
    # round-to-nearest — the mode the original restores outside the 24-bit/chop
    # render bracket (0x0C7F). Decode PC/RC from bits 8-11; do not assume a label.
    fpu_cw: int = 0x037F
    entity_stride: int = 444
    grid_cell: float = 256.0
    tick_count: int = 0
    record_count: int = 0
    meta: dict = field(default_factory=dict)


@dataclass
class Record:
    # All base fields carry defaults so subclasses can append their own fields
    # without tripping dataclass's "non-default follows default" rule.
    kind: int = 0
    tick: int = 0
    flags: int = 0       # payload flag word (EntityRecord) / snap bit (comparator)
    hdr_flags: int = 0   # u8 record-header flags byte; separate from the payload word

    def payload(self) -> bytes:
        raise NotImplementedError

    def fields(self) -> dict:
        raise NotImplementedError


@dataclass
class MetaRecord(Record):
    time: float = 0.0
    rng_calls: int = 0
    rng_value: int = 0
    collisions: int = 0

    kind: int = field(default=REC_META, init=False)

    def payload(self) -> bytes:
        return struct.pack(META_FMT, self.rng_calls, self.time,
                           self.rng_value, self.collisions, 0)

    def fields(self) -> dict:
        return dict(zip(META_FIELDS,
                        (self.tick, self.time, self.rng_calls, self.rng_value,
                         self.collisions)))


@dataclass
class EntityRecord(Record):
    ent: int = 0
    model: int = 0
    health: int = 0
    frame: int = 0
    x: float = 0.0
    y: float = 0.0
    z: float = 0.0
    vx: float = 0.0
    vy: float = 0.0
    vz: float = 0.0
    yaw: float = 0.0
    pitch: float = 0.0
    roll: float = 0.0
    scale_x: float = 1.0
    scale_y: float = 1.0

    kind: int = field(default=REC_ENTITY, init=False)

    def payload(self) -> bytes:
        return struct.pack(ENTITY_FMT, self.ent, self.model, self.health,
                           self.flags, self.frame, self.x, self.y, self.z,
                           self.vx, self.vy, self.vz, self.yaw, self.pitch,
                           self.roll, self.scale_x, self.scale_y)

    def fields(self) -> dict:
        return dict(zip(ENTITY_FIELDS,
                        (self.ent, self.model, self.health, self.flags, self.frame,
                         self.x, self.y, self.z, self.vx, self.vy, self.vz,
                         self.yaw, self.pitch, self.roll,
                         self.scale_x, self.scale_y)))


@dataclass
class DamageRecord(Record):
    attacker: int = -1
    victim: int = -1
    dtype: int = 0
    result: int = 0
    amount: float = 0.0
    source: int = 0

    kind: int = field(default=REC_DAMAGE, init=False)

    def payload(self) -> bytes:
        return struct.pack(DAMAGE_FMT, self.attacker, self.victim, self.dtype,
                           self.result, self.source, 0, self.amount)

    def fields(self) -> dict:
        return dict(zip(DAMAGE_FIELDS,
                        (self.tick, self.attacker, self.victim, self.dtype,
                         self.source, self.result, self.amount)))


@dataclass
class ScriptRecord(Record):
    entity: int = 0
    result_int: int = 0
    result_float: float = 0.0
    opcode: int = 0
    service: int = 0

    kind: int = field(default=REC_SCRIPT, init=False)

    def payload(self) -> bytes:
        return struct.pack(SCRIPT_FMT, self.entity, self.result_int,
                           self.result_float, self.opcode, self.service, 0, 0)

    def fields(self) -> dict:
        return dict(zip(SCRIPT_FIELDS,
                        (self.tick, self.entity, self.result_int, self.result_float,
                         self.opcode, self.service)))


@dataclass
class GridRecord(Record):
    cx: int = 0
    cy: int = 0
    grid: int = 0
    ordinal: int = 0

    kind: int = field(default=REC_GRID, init=False)

    def payload(self) -> bytes:
        return struct.pack(GRID_FMT, self.cx, self.cy, self.grid, self.ordinal, 0, 0)

    def fields(self) -> dict:
        return dict(zip(GRID_FIELDS,
                        (self.tick, self.cx, self.cy, self.grid, self.ordinal)))


@dataclass
class WireRecord(Record):
    msg_type: int = 0
    entity: int = 0
    mask: int = 0
    raw: bytes = b""

    kind: int = field(default=REC_WIRE, init=False)

    def payload(self) -> bytes:
        return struct.pack(WIRE_FMT, self.msg_type, self.entity, self.mask) + self.raw

    def fields(self) -> dict:
        return {"tick": self.tick, "msg_type": self.msg_type, "entity": self.entity,
                "mask": self.mask, "bytes": len(self.raw)}


DECODERS = {
    REC_META: (META_FMT, MetaRecord, ("rng_calls", "time", "rng_value", "collisions")),
    REC_ENTITY: (ENTITY_FMT, EntityRecord, ENTITY_FIELDS),
    REC_DAMAGE: (DAMAGE_FMT, DamageRecord,
                 ("attacker", "victim", "dtype", "result", "source", "pad", "amount")),
    REC_SCRIPT: (SCRIPT_FMT, ScriptRecord,
                 ("entity", "result_int", "result_float", "opcode", "service")),
    REC_GRID: (GRID_FMT, GridRecord, ("cx", "cy", "grid", "ordinal")),
}


class TraceWriter:
    """Writes a `.tnptrace`. Records are buffered and sorted by tick on finalize."""

    def __init__(self, path: str, header: TraceHeader):
        self.path = path
        self.header = header
        self._records: list[Record] = []
        self._closed = False

    def __enter__(self) -> "TraceWriter":
        return self

    def __exit__(self, *exc) -> None:
        if not self._closed:
            self.finalize()

    def add(self, record: Record) -> None:
        self._records.append(record)

    def finalize(self) -> None:
        if self._closed:
            return
        self._closed = True
        recs = sorted(self._records, key=lambda r: (r.tick, r.kind))
        meta = json.dumps(self.header.meta, sort_keys=True, separators=(",", ":")).encode()
        body = bytearray()
        for r in recs:
            payload = r.payload()
            body += struct.pack(RECORD_HEADER, r.kind, getattr(r, "hdr_flags", 0), r.tick, len(payload))
            body += payload
        ticks = {r.tick for r in recs}
        self.header.record_count = len(recs)
        self.header.tick_count = len(ticks)
        hdr = struct.pack(
            HEADER_FMT,
            TRACE_MAGIC, FORMAT_MAJOR, FORMAT_MINOR,
            _pad(self.header.oracle_build_sha256, 64),
            _pad(self.header.map_name, 32),
            self.header.frametime, self.header.rng_seed & 0xFFFFFFFF,
            self.header.fpu_cw, self.header.entity_stride, self.header.grid_cell,
            self.header.tick_count, self.header.record_count, len(meta), 0, 0, b"",
        )
        assert len(hdr) == HEADER_SIZE, f"header is {len(hdr)} B, expected {HEADER_SIZE}"
        blob = hdr + meta + bytes(body)
        with open(self.path, "wb") as fh:
            fh.write(struct.pack("<I", zlib.crc32(blob) & 0xFFFFFFFF))
            fh.write(blob)

class TraceReader:
    """Reads a `.tnptrace`. Validates magic, version and CRC before exposing records."""

    def __init__(self, path: str):
        self.path = path
        with open(path, "rb") as fh:
            blob = fh.read()
        if len(blob) < HEADER_SIZE + 4:
            raise TraceError(f"{path}: {len(blob)} B, too small for a trace")
        (crc,) = struct.unpack_from("<I", blob, 0)
        payload = blob[4:]
        if crc != (zlib.crc32(payload) & 0xFFFFFFFF):
            raise TraceError(f"{path}: CRC mismatch, trace is truncated or corrupt")
        magic, major, minor = struct.unpack_from("<8sHH", payload, 0)
        if magic != TRACE_MAGIC:
            raise TraceError(f"{path}: magic {magic!r}, expected {TRACE_MAGIC!r}")
        if major != FORMAT_MAJOR:
            raise TraceError(
                f"{path}: format {major}.{minor}, reader implements {FORMAT_MAJOR}."
                f"{FORMAT_MINOR} — refusing to guess field layout")
        self.format_version = (major, minor)
        # Field-by-field slicing rather than one big struct format: the byte
        # offsets in DESIGN.md §3.1 are the specification, and a reader that
        # re-derives them from a format string cannot catch a layout drift.
        build = payload[12:76].split(b"\x00")[0].decode("latin1")
        map_name = payload[76:108].split(b"\x00")[0].decode("latin1")
        (frametime, rng_seed, fpu_cw, entity_stride, grid_cell,
         tick_count, record_count, meta_len, _r1, _r2) = struct.unpack_from(
            "<fIiifIIIII", payload, 108)
        meta_raw = payload[HEADER_SIZE: HEADER_SIZE + meta_len]
        self.header = TraceHeader(
            oracle_build_sha256=build, map_name=map_name, frametime=frametime,
            rng_seed=rng_seed, fpu_cw=fpu_cw, entity_stride=entity_stride,
            grid_cell=grid_cell, tick_count=tick_count, record_count=record_count,
            meta=json.loads(meta_raw.decode() or "{}"),
        )
        self._body = payload[HEADER_SIZE + meta_len:]
        self._records: list[Record] | None = None

    def __enter__(self) -> "TraceReader":
        return self

    def __exit__(self, *exc) -> None:
        self._records = None

    def info(self) -> dict:
        h = self.header
        return {
            "path": self.path,
            "format_version": f"{self.format_version[0]}.{self.format_version[1]}",
            "oracle_build_sha256": h.oracle_build_sha256,
            "map": h.map_name,
            "frametime": h.frametime,
            "rng_seed": h.rng_seed,
            "fpu_cw": fpu_cw_label(h.fpu_cw),
            "entity_stride": h.entity_stride,
            "grid_cell": h.grid_cell,
            "tick_count": h.tick_count,
            "record_count": h.record_count,
            "meta": h.meta,
        }

    def records(self):
        if self._records is None:
            self._records = list(self._iter())
        return self._records

    def _iter(self):
        buf = self._body
        n = len(buf)
        off = 0
        seen = 0
        while off + RECORD_HEADER_SIZE <= n:
            kind, flags, tick, plen = struct.unpack_from(RECORD_HEADER, buf, off)
            off += RECORD_HEADER_SIZE
            payload = buf[off: off + plen]
            if len(payload) != plen:
                raise TraceError(f"{self.path}: record {seen} truncated at byte {off}")
            off += plen
            seen += 1
            if kind == REC_WIRE:
                msg_type, entity, mask = struct.unpack_from(WIRE_FMT, payload, 0)
                yield WireRecord(tick=tick, hdr_flags=flags, msg_type=msg_type,
                                 entity=entity, mask=mask, raw=payload[6:])
                continue
            entry = DECODERS.get(kind)
            if entry is None:
                raise TraceError(f"{self.path}: unknown record kind {kind:#04x} at tick {tick}")
            fmt, cls, names = entry
            values = struct.unpack_from(fmt, payload, 0)
            kwargs = dict(zip(names, values))
            kwargs.pop("pad", None)   # mid/trailing pad columns are not record fields
            kwargs["tick"] = tick
            kwargs["hdr_flags"] = flags  # header byte, NOT the payload flag word
            yield cls(**kwargs)
        if seen != self.header.record_count:
            raise TraceError(
                f"{self.path}: header claims {self.header.record_count} records, "
                f"found {seen}")

    def census(self) -> dict[str, int]:
        out: dict[str, int] = {}
        for r in self.records():
            name = REC_NAMES.get(r.kind, f"UNKNOWN_{r.kind:#04x}")
            out[name] = out.get(name, 0) + 1
        return out

    def by_tick(self) -> dict[int, list[Record]]:
        out: dict[int, list[Record]] = {}
        for r in self.records():
            out.setdefault(r.tick, []).append(r)
        return out
