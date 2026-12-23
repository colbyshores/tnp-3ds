"""Decoder for retail `.DEM` recordings and for the port's `--demo-state` files.

Written from the retail client handlers (CL_HandleMsgs 0x419f80, CL_ReadEntityDelta
0x41b8d0, CL_StatInfo 0x41b220) and independent of the C decoder in src/engine/net, so the
two can be checked against each other. Format: research/notes/formats/dem.md.

Provenance: original, written from dem.md and netcode.md.
"""
from __future__ import annotations

import math
import struct
from collections import namedtuple

SLOTS = 512
ANGLE = 0.024639944          # 2*pi/255, the constant in MSG_RA
HEADER = 0x44
LONGEST = 0x7FF              # a longer record is retail's fatal error (0x4772a0)
MAX_PLAYERS = 33             # NET_DISPATCH_MAX_PLAYERS: the size of retail's player table

EMPTY = dict(x=0.0, y=0.0, z=0.0, yaw=0.0, pitch=0.0, roll=0.0, model=0, flags=0,
             radius=2.0, height=2.0, e4=0.5, hscale=1.0, vscale=1.0, kind=0, tint=0,
             c14c=0, v150=0, f0=0.0, f1=0.0, f2=0.0, f3=0.0, f4=0.0, v18c=0, v1b8=-1)

Message = namedtuple("Message", "time cls type value")


class DemoError(Exception):
    pass


class Reader:
    def __init__(self, data: bytes):
        self.data, self.pos = data, 0

    def raw(self, n):
        if self.pos + n > len(self.data):
            raise DemoError("short read")
        v = self.data[self.pos:self.pos + n]
        self.pos += n
        return v

    def u8(self): return self.raw(1)[0]
    def s16(self): return struct.unpack("<h", self.raw(2))[0]
    def s32(self): return struct.unpack("<i", self.raw(4))[0]
    def u32(self): return struct.unpack("<I", self.raw(4))[0]
    def f32(self): return struct.unpack("<f", self.raw(4))[0]
    def frac(self): return self.u8() / 255.0
    def fix(self): return self.u8() + self.u8() / 256.0
    def angle(self): return self.u8() * ANGLE - math.pi
    def angle16(self): return self.fix() * ANGLE - math.pi

    def text(self):
        end = self.data.find(b"\0", self.pos)
        if end < 0:
            raise DemoError("string without an end")
        v = self.data[self.pos:end].decode("latin1")
        self.pos = end + 1
        return v

    @property
    def left(self): return len(self.data) - self.pos


def read_delta(r: Reader, slots):
    """One entity record. Returns (slot, mask, changed fields)."""
    m, i = r.u32(), r.s16()
    if not 0 <= i < SLOTS:
        raise DemoError(f"slot {i}")
    if m & 1:
        slots[i] = dict(EMPTY)
        return i, m, {}
    e, c = slots[i], {}
    for k in range(4):
        if m & (0x01000000 << k):
            e["flags"] = c["flags"] = (e["flags"] & ~(0xFF << 8 * k)) | r.u8() << 8 * k
    for k, f in enumerate("xyz"):
        if m & (2 << k):
            c[f] = r.f32()
    if m & 0x10:
        c["velocity"] = (r.s16(), r.s16(), r.s16())
    angle = r.angle16 if m & 0x80000000 else r.angle
    for bit, f in ((0x20, "roll"), (0x40, "pitch"), (0x80, "yaw")):
        if m & bit:
            c[f] = angle()
    if m & 0x100:
        c["model"] = r.s16()
    if m & 0x400:
        wide = m & 0x400000
        c["radius"] = r.f32() if wide else float(r.u8())
        c["height"] = r.f32() if wide else float(r.u8())
    if m & 0x800:
        c["e4"] = r.f32() if m & 0x800000 else r.frac()
    if m & 0x1000:
        c["hscale"], c["vscale"] = r.fix(), r.fix()
    if m & 0x2000:
        b = r.u8()
        c["kind"], c["tint"] = b & 7, b >> 3
    if m & 0x4000:
        c["c14c"] = r.u8() * 16
    if m & 0x200000:
        c["v150"] = r.s32()
    for k in range(5):
        if m & (0x10000 << k):
            c[f"f{k}"] = r.f32()
    if m & 0x40000000:
        c["v18c"] = r.s16()
    if m & 0x8000:
        r.s32()
    if m & 0x20000000:
        c["v1b8"] = r.s16()
    e.update(c)
    return i, m, c


# STATINFO: (mask bit, name, layout) in wire order, 0x41b220
STAT = [(0x1, "health", "h"), (0x2, "pools", "hhhh"), (0x4, "flags", "i"),
        *[(0x80 << k, f"stat{8 + k}", "i") for k in range(8)], (0x8000, "stat16", "h"),
        (0x8000000, "items", "i"), (0x20000000, "item", "B"), (0x10000000, "item_count", "Bh"),
        (0x1000000, "weapons", "i"), (0x4000000, "weapon", "B"), (0x2000000, "weapon_ammo", "Bh"),
        (0x20, "stat6", "i"), (0x40, "armor", "i")]


def particle_extra(kind):          # 0x487860
    return "hhh" if kind in (0, 0xF, 0x11, 0x31) else \
           "" if kind in (1, 2, 4, 6, 8, 9, 0x2E) else "fff"


def _fields(r, layout):
    get = dict(h=r.s16, i=r.s32, B=r.u8, f=r.f32)
    v = [get[c]() for c in layout]
    return v[0] if len(v) == 1 else tuple(v)


def _count(n, most, what):
    """The limits of src/engine/net/dispatch.c."""
    if not 0 <= n <= most:
        raise DemoError(f"{n} {what}")
    return n


def _small_count(r, what):
    """A count retail reads as a signed char: a negative one means none."""
    n = r.u8()
    return _count(0 if n > 127 else n, MAX_PLAYERS, what)


def _players(r, n):
    return [(*_fields(r, "iiii"), r.text()) for _ in range(n)]


def read_message(r: Reader, kind: int, slots):
    if kind == 0x01: return (*_fields(r, "ii"), r.text())
    if kind in (0x02, 0x21, 0x25, 0x2F): return r.text()
    if kind == 0x22:
        r.s32()
        return _players(r, _count(r.s32(), MAX_PLAYERS, "players"))
    if kind == 0x24: return r.text(), r.s32()
    if kind == 0x26:
        effect, color = r.u8(), r.u8()
        return dict(effect=effect, color=color, pos=_fields(r, "hhh"), value=r.f32(),
                    vector=_fields(r, particle_extra(effect)) if particle_extra(effect) else None)
    if kind == 0x27:
        m = r.u32()
        return {name: _fields(r, layout) for bit, name, layout in STAT if m & bit}
    if kind == 0x28: return dict(sound=r.s16(), actor=r.s16(), pos=_fields(r, "hhh"))
    if kind == 0x29: return dict(sound=r.s16(), actor=r.s16())
    if kind in (0x23, 0x2A, 0x34): return r.s32()
    if kind in (0x2B, 0x2C): return _fields(r, "ii")
    if kind == 0x2D:
        head, n, frac = r.u8(), r.s16(), r.frac()
        _count(n, SLOTS, "actor records")
        return dict(clock=(head >> 2) + frac, records=[read_delta(r, slots) for _ in range(n)])
    if kind == 0x2E: return dict(seconds=r.f32(), color=r.u8(), channel=r.s32(), text=r.text())
    if kind == 0x30: return (*_fields(r, "iii"), r.text())
    if kind == 0x31:
        players = _players(r, _small_count(r, "players"))
        return players, [(r.u8(), r.s32(), r.text()) for _ in range(_small_count(r, "teams"))]
    if kind == 0x32: return r.s32(), [r.u8() for _ in range(_small_count(r, "destinations"))]
    if kind == 0x33: return r.u8()
    if kind in (0x35, 0x43): return None
    if kind == 0x36:
        bits = r.raw(0x48)
        live = {k for k in range(SLOTS) if bits[k >> 3] >> (k & 7) & 1}
        for k in range(SLOTS):
            if k not in live:
                slots[k] = dict(EMPTY)
        return live
    raise DemoError(f"message type {kind:#x}")


def read_demo(path):
    """Yield (Message, slots). `slots` is live and changes with the next message."""
    with open(path, "rb") as f:
        yield from parse_demo(f.read(), path)


def parse_demo(data, path="recording"):
    if len(data) < HEADER or data[:9] != b"VAMPDEMO\0" or struct.unpack("<fi", data[12:20]) != (0.5, 0x43):
        raise DemoError(f"{path}: not a version 0.5 / protocol 0x43 recording")
    pos, slots = HEADER, [dict(EMPTY) for _ in range(SLOTS)]
    while pos < len(data):
        if pos + 8 > len(data):
            raise DemoError("cut record header")
        t, n = struct.unpack("<fI", data[pos:pos + 8])
        if not 2 <= n <= LONGEST:
            raise DemoError(f"record of {n} bytes")
        body = data[pos + 8:pos + 8 + n]
        if len(body) < n:
            raise DemoError("cut record")
        pos += 8 + n
        r = Reader(body)
        cls = r.u8()
        if cls & 3:
            # 1 frames a reliable message, 2 acknowledges one. The recorder runs after both are
            # taken off (0x477120 in 0x419f80), so no recording has them; the C reader unwraps
            # the frame, here it means that the file is not what we take it for.
            raise DemoError(f"record of class {cls}: a transport frame, not a message")
        kind = r.u8()
        value = read_message(r, kind, slots)
        if r.left:
            raise DemoError(f"type {kind:#x} leaves {r.left} bytes")
        yield Message(t, cls, kind, value), slots


# ---- the port's --demo-state file (FIELDS in src/engine/engine_demo.c) ---------------

STATE_FIELDS = ["x", "y", "z", "yaw", "pitch", "roll", "model", "flags", "radius", "height",
                "e4", "hscale", "vscale", "kind", "tint", "c14c", "v150", "f0", "f1", "f2", "f3",
                "f4", "v18c", "v1b8", "state", "health", "kv", "routine"]
_FLOAT = {"x", "y", "z", "yaw", "pitch", "roll", "radius", "height", "e4", "hscale", "vscale",
          "f0", "f1", "f2", "f3", "f4", "v18c"}


def read_state(path):
    """Yield (time, {slot: fields}, changed slots) for every frame."""
    data = open(path, "rb").read()
    size, = struct.unpack("<I", data[8:12])
    if data[:8] != b"TNPSTAT1" or size != 4 + 4 * len(STATE_FIELDS):
        raise DemoError(f"{path}: not a state file of this version")
    layout = struct.Struct("<HH" + "".join("f" if f in _FLOAT else "i" for f in STATE_FIELDS))
    pos, slots = 12, {}
    while pos + 8 <= len(data):
        t, n = struct.unpack("<fI", data[pos:pos + 8])
        pos += 8
        if pos + n * size > len(data):
            break                                    # the run was cut off
        changed = {}
        for _ in range(n):
            v = layout.unpack_from(data, pos)
            pos += size
            if not v[1]:
                slots.pop(v[0], None)
                changed[v[0]] = None
                continue
            e = dict(zip(STATE_FIELDS, v[2:]))
            e["flags"] &= 0xFFFFFFFF
            e["kind"] &= 0xFF
            e["tint"] &= 0x1F
            e["v1b8"] = struct.unpack("<h", struct.pack("<I", e["v1b8"] & 0xFFFFFFFF)[:2])[0]
            slots[v[0]] = changed[v[0]] = e
        yield t, slots, changed
