"""VPK container reader and the `CCompressor` RLE decoder.

Layout authority: research/notes/formats/vpk.md (confirmed against the retail
reader `VPK_LookupFile` FUN_00470370 and `CCompressor_Decompress` FUN_0046fcb0).

The 64-byte on-disk index record is NOT the 76-byte in-memory record the engine
builds at mount time; only the on-disk form appears in a file.

Provenance: original, written from vpk.md.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass

HEADER_SIZE = 48
INDEX_SIZE = 64
MAGIC_MARKER = b"VPK"
ONEAHEX = 0x1A
VERSION_MAJOR = 1
RLE_TERMINATOR = 0x97


class VpkError(Exception):
    pass


@dataclass
class Entry:
    name: str
    compresstype: int
    filepos: int
    filelen: int

    @property
    def extension(self) -> str:
        base = self.name.rsplit("\\", 1)[-1]
        if "." not in base:
            return ""
        return base.rsplit(".", 1)[1].upper()


@dataclass
class Pack:
    path: str
    size: int
    title: str
    marker: str
    version_major: int
    compression: int
    dir_pos: int
    dir_len: int
    entries: list[Entry]

    @property
    def closes(self) -> bool:
        return self.dir_pos + self.dir_len == self.size


def read_header(data: bytes) -> tuple[str, str, int, int, int, int]:
    """Return (title, marker, versionMajor, compression, packDirPos, packDirLen)."""
    if len(data) < HEADER_SIZE:
        raise VpkError(f"file smaller than 48-byte header ({len(data)} B)")
    title = data[0:34].split(b"\x00")[0].decode("latin1")
    oneahex = data[34]
    marker = data[35:38]
    version_major = data[38]
    compression = data[39]
    dir_pos, dir_len = struct.unpack_from("<II", data, 40)
    if oneahex != ONEAHEX:
        raise VpkError(f"byte 34 is {oneahex:#04x}, expected {ONEAHEX:#04x}")
    if marker != MAGIC_MARKER:
        raise VpkError(f"marker at +35 is {marker!r}, expected {MAGIC_MARKER!r}")
    return title, marker.decode("latin1"), version_major, compression, dir_pos, dir_len


def parse_index(data: bytes, dir_pos: int, dir_len: int) -> list[Entry]:
    if dir_len % INDEX_SIZE:
        raise VpkError(f"packDirLen {dir_len} is not a multiple of {INDEX_SIZE}")
    if dir_pos + dir_len > len(data):
        raise VpkError(
            f"packDirPos {dir_pos} + packDirLen {dir_len} = {dir_pos + dir_len} "
            f"exceeds filesize {len(data)}"
        )
    entries: list[Entry] = []
    for i in range(0, dir_len, INDEX_SIZE):
        rec = data[dir_pos + i: dir_pos + i + INDEX_SIZE]
        name = rec[0:55].split(b"\x00")[0].decode("latin1")
        compresstype = rec[55]
        filepos, filelen = struct.unpack_from("<II", rec, 56)
        entries.append(Entry(name, compresstype, filepos, filelen))
    return entries


def load(path: str) -> Pack:
    with open(path, "rb") as fh:
        data = fh.read()
    title, marker, major, compression, dir_pos, dir_len = read_header(data)
    entries = parse_index(data, dir_pos, dir_len)
    return Pack(
        path=path, size=len(data), title=title, marker=marker,
        version_major=major, compression=compression,
        dir_pos=dir_pos, dir_len=dir_len, entries=entries,
    )


def read_blob(pack_path: str, entry: Entry) -> bytes:
    """Raw stored bytes for an index entry (no decompression)."""
    with open(pack_path, "rb") as fh:
        fh.seek(entry.filepos)
        blob = fh.read(entry.filelen)
    if len(blob) != entry.filelen:
        raise VpkError(
            f"{entry.name}: index claims {entry.filelen} B at {entry.filepos}, "
            f"read {len(blob)} B"
        )
    return blob


def decompress(blob: bytes) -> bytes:
    """`CCompressor_Decompress` (vpack.cpp:865-912, FUN_0046fcb0).

    Stream: [0] sentinel 0..7, [1] marker 1, [2..5] dword uncompressed size,
    [6..] runs, then terminator 0x97. A run is (sentinel<<5)|count followed by
    the value; any other byte is a literal.

    The loop is driven by the **output** cursor, not the input cursor: the engine
    stops as soon as `oSize` bytes exist and then requires the next input byte to
    be the terminator. Driving it from the input side decodes past the terminator
    into whatever follows and silently produces the wrong length.
    """
    if len(blob) < 6:
        raise VpkError(f"compressed blob too short ({len(blob)} B)")
    sentinel = blob[0]
    if sentinel > 7:
        raise VpkError(f"sentinel {sentinel} > 7")
    if blob[1] != 1:
        raise VpkError(f"marker byte is {blob[1]}, expected 1")
    osize = struct.unpack_from("<I", blob, 2)[0]
    run_prefix = sentinel << 5
    out = bytearray()
    cursor = 6
    n = len(blob)
    while len(out) < osize:
        if cursor >= n:
            raise VpkError(f"stream ended after {len(out)} of {osize} bytes")
        b = blob[cursor]
        if (b & 0xE0) == run_prefix:
            if cursor + 1 >= n:
                raise VpkError("run value byte missing")
            out.extend(bytes([blob[cursor + 1]]) * (b & 0x1F))
            cursor += 2
        else:
            out.append(b)
            cursor += 1
    if len(out) != osize:
        raise VpkError(f"produced {len(out)} bytes, header declared {osize}")
    if cursor >= n or blob[cursor] != RLE_TERMINATOR:
        got = "EOF" if cursor >= n else f"{blob[cursor]:#04x}"
        raise VpkError(f"terminator is {got}, expected {RLE_TERMINATOR:#04x}")
    return bytes(out)


def load_payload(pack_path: str, pack: Pack, entry: Entry) -> tuple[bytes, bool]:
    """Return (bytes, was_decompressed). Applies RLE when compresstype != 0."""
    blob = read_blob(pack_path, entry)
    if entry.compresstype:
        return decompress(blob), True
    return blob, False
