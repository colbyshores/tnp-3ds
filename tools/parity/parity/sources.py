"""Asset sources: a user-supplied directory of loose files, raw `.VPK` archives, or both.

Nothing here bundles game content. Every path is supplied by the caller.

Provenance: original.
"""

from __future__ import annotations

import os
from dataclasses import dataclass, field

from . import vpk


@dataclass
class Asset:
    """One addressable asset blob, from either source."""

    name: str          # upper-cased basename, e.g. "DEFAULT.TEX" — the engine's
                       # resource lookup is a case-insensitive flat name match
    origin: str        # human-readable location, used as the report subject
    source: str        # "loose" or "vpk"
    path: str          # containing directory or .VPK path
    compresstype: int = 0
    filename: str = ""  # the real on-disk filename, which may be mixed case
    _dir: str | None = None
    _entry: vpk.Entry | None = None
    _size: int | None = None
    _pack: object | None = None

    @property
    def extension(self) -> str:
        if "." not in self.name:
            return ""
        return self.name.rsplit(".", 1)[1].upper()

    @property
    def size(self) -> int:
        if self._size is not None:
            return self._size
        return os.path.getsize(self._disk_path())

    def _disk_path(self) -> str:
        # `name` is upper-cased for lookup parity with the engine; the filesystem
        # is case-sensitive, so open the real filename instead.
        return os.path.join(self._dir, self.filename or self.name)

    def read(self) -> bytes:
        """Bytes as the engine sees them: RLE-decompressed when the pack says so.

        Not cached: a full retail tree is ~79 MB and several checks only need the
        header, so holding every blob would cost more than re-reading it.
        """
        if self._entry is not None:
            if self._pack is None:
                raise OSError(f"{self.origin}: pack descriptor not attached")
            return vpk.load_payload(self.path, self._pack, self._entry)[0]
        with open(self._disk_path(), "rb") as fh:
            return fh.read()

    def read_head(self, n: int = 108) -> bytes:
        """First `n` decompressed bytes, for header-only checks on large assets."""
        if self._entry is not None and self._entry.compresstype:
            # A compressed blob must be decoded whole; the size is bounded by oSize.
            return self.read()[:n]
        if self._entry is not None:
            return vpk.read_blob(self.path, self._entry)[:n]
        with open(self._disk_path(), "rb") as fh:
            return fh.read(n)


@dataclass
class Source:
    """Everything discovered under one user-supplied path."""

    root: str
    assets: list[Asset] = field(default_factory=list)
    packs: list[str] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)

    def by_extension(self, ext: str) -> list[Asset]:
        ext = ext.upper().lstrip(".")
        return [a for a in self.assets if a.extension == ext]

    def named(self, name: str) -> list[Asset]:
        name = name.upper()
        return [a for a in self.assets if a.name == name]


# Extensions the VPK RLE scheme is applied to, per formats/validation.md §1.3.
RLE_EXTENSIONS = {"SFD", "TEX"}


def discover(root: str, scan_vpks: bool = True) -> Source:
    """Walk `root` for loose assets and `.VPK` archives.

    Loose files are indexed by basename (upper-cased) to mirror the engine's
    resource lookup, which is a flat name match with a `DEFAULT.` fallback.
    Collisions are recorded, not silently dropped.
    """
    src = Source(root=os.path.abspath(root))
    if not os.path.isdir(root):
        src.notes.append(f"{root} is not a directory")
        return src

    seen: dict[str, Asset] = {}
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for fn in sorted(filenames):
            full = os.path.join(dirpath, fn)
            up = fn.upper()
            if up.endswith(".VPK") and scan_vpks:
                src.packs.append(full)
                continue
            asset = Asset(
                name=up, origin=os.path.relpath(full, root),
                source="loose", path=dirpath, filename=fn, _dir=dirpath,
            )
            if up in seen:
                src.notes.append(
                    f"basename collision: {up} at {seen[up].origin} and {asset.origin}"
                )
                continue
            seen[up] = asset
            src.assets.append(asset)

    for pack_path in sorted(src.packs):
        try:
            pack = vpk.load(pack_path)
        except vpk.VpkError as exc:
            src.notes.append(f"{os.path.basename(pack_path)}: unreadable index ({exc})")
            continue
        for entry in pack.entries:
            base = entry.name.rsplit("\\", 1)[-1].upper()
            if not base:
                continue
            asset = Asset(
                name=base, origin=f"{os.path.basename(pack_path)}:{entry.name}",
                source="vpk", path=pack_path, compresstype=entry.compresstype,
                _entry=entry, _size=entry.filelen,
            )
            asset._pack = pack
            if base in seen:
                # Loose copy wins: it is already decompressed ground truth.
                continue
            seen[base] = asset
            src.assets.append(asset)
    return src
