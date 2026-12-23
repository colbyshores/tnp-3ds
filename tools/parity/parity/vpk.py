"""VPK container reader and a decoder for its run-length compressed entries.

Layout authority: research/notes/formats/vpk.md (confirmed against the retail
reader `VPK_LookupFile` FUN_00470370). The decoder follows
research/notes/formats/rle-codec.md and shares no code with src/asset/vpk.c, so that
the two can check each other.

The 64-byte on-disk index record is NOT the 76-byte in-memory record the engine
builds at mount time; only the on-disk form appears in a file.

Provenance: original, written from vpk.md and rle-codec.md.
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
RLE_PREFIX = struct.Struct("<BBI")  # escape group, 1, size of the decoded data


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
    """Decode one run-length stream (research/notes/formats/rle-codec.md).

    The end is found by counting output, because 0x97 is also a valid literal and
    a valid run token. Bytes after the end mark are ignored. Raises VpkError for
    everything section 4 of the note calls rejected.
    """
    if len(blob) < RLE_PREFIX.size:
        raise VpkError(f"RLE stream of {len(blob)} B has no complete prefix")
    group, kind, size = RLE_PREFIX.unpack_from(blob)
    if group > 7 or kind != 1:
        raise VpkError(f"not an RLE stream: starts with {group:#04x} {kind:#04x}")

    # The 32 byte values of the escape group are run tokens with 0..31 copies.
    copies_of = {group * 32 + copies: copies for copies in range(32)}
    data = bytearray()
    pos = RLE_PREFIX.size
    while len(data) < size:
        if pos >= len(blob):
            raise VpkError(f"RLE stream ends after {len(data)} of {size} B")
        copies = copies_of.get(blob[pos])
        if copies is None:
            data.append(blob[pos])
            pos += 1
            continue
        value = blob[pos + 1:pos + 2]
        if not value:
            raise VpkError(f"RLE stream ends inside the run at {pos}")
        if copies > size - len(data):
            raise VpkError(f"run of {copies} at {pos} passes the declared {size} B")
        data += value * copies
        pos += 2

    if blob[pos:pos + 1] != bytes([RLE_TERMINATOR]):
        raise VpkError(f"no RLE end mark at {pos}")
    return bytes(data)


def load_payload(pack_path: str, pack: Pack, entry: Entry) -> tuple[bytes, bool]:
    """Return (bytes, was_decompressed). Applies RLE when compresstype != 0."""
    blob = read_blob(pack_path, entry)
    if entry.compresstype:
        return decompress(blob), True
    return blob, False
