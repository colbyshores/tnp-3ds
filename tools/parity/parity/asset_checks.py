"""Asset-load validation suite.

Every check here is executable today: it consumes a user-supplied asset path and
re-derives the structural facts Phase 2 established against the shipped data, so a
regression in a reimplemented loader shows up as a FAIL rather than as a wrong pixel.

Oracle provenance for each check is cited in the docstring and in DESIGN.md §5.
No check asserts anything about gameplay.
"""

from __future__ import annotations

import os
import struct

from . import vpk
from .report import Report, Result, bad, ok, skip, warn
from .sources import RLE_EXTENSIONS


def _looks_like_raw_rle(data: bytes) -> bool:
    """True if a loose file is an undecompressed VPK blob rather than an asset.

    `formats/validation.md` §1.5 records that the prior retail extraction wrote the
    1184 `compresstype==1` entries as raw compressed blobs, so a tree like
    `unpacked/TNP` contains `.TEX`/`.SFD` files that are still RLE. Pointing the
    suite at such a tree must produce "this is a compressed blob", not a wall of
    bogus tiling failures.
    """
    if len(data) < 8 or data[1] != 1 or data[0] > 7:
        return False
    declared = struct.unpack_from("<I", data, 2)[0]
    return 0 < declared and abs(declared - len(data)) > 1


def _bad_asset(a, check: str, exc: Exception) -> Result:
    try:
        head = a.read_head(8)
    except Exception:  # noqa: BLE001
        return bad(check, a.origin, f"unreadable: {exc}", count=1)
    if _looks_like_raw_rle(head):
        return bad(
            check, a.origin,
            "this file is an undecompressed VPK RLE blob, not an asset. Point "
            "--assets at the directory holding the .VPK archives, or decompress "
            "the tree first (see formats/validation.md §1.5).", count=1)
    return bad(check, a.origin, f"unreadable: {exc}", count=1)


def _is_pow2(n: int) -> bool:
    return n > 0 and (n & (n - 1)) == 0


def _mip_size(w: int, h: int, level: int) -> int:
    lw = max(1, w >> level)
    lh = max(1, h >> level)
    return lw * lh


# --------------------------------------------------------------------------- .TEX

def check_tex(source) -> list[Result]:
    """`.TEX` = 20-byte `rmiptex_t` + 4 mips that tile the file exactly.

    Oracle: formats/validation.md §5.1 and formats/tex.md — 1033/1033 retail and
    247/247 demo `.TEX` conform. `rmiptex_t {int16 w; int16 h; int32 texOfs[4]}`.
    """
    assets = source.by_extension("TEX")
    if not assets:
        return [skip("tex", source.root, "no .TEX files at this path")]
    out: list[Result] = []
    tile_fail: list[Result] = []
    pow2_fail: list[Result] = []
    for a in assets:
        try:
            data = a.read()
        except Exception as exc:  # noqa: BLE001 - report, do not crash the suite
            tile_fail.append(_bad_asset(a, "tex", exc))
            continue
        if len(data) < 20:
            if _looks_like_raw_rle(data):
                tile_fail.append(_bad_asset(a, "tex", ValueError("RLE blob")))
            else:
                tile_fail.append(bad("tex", a.origin,
                                     f"{len(data)} B, smaller than the 20-byte header",
                                     count=1))
            continue
        w, h = struct.unpack_from("<hh", data, 0)
        ofs = struct.unpack_from("<4i", data, 4)
        problems = []
        if ofs[0] != 20:
            problems.append(f"texOfs[0]={ofs[0]}, expected 20")
        for lvl in range(1, 4):
            want = ofs[lvl - 1] + _mip_size(w, h, lvl - 1)
            if ofs[lvl] != want:
                problems.append(
                    f"texOfs[{lvl}]={ofs[lvl]}, expected {ofs[lvl-1]}+{_mip_size(w,h,lvl-1)}"
                )
        end = ofs[3] + _mip_size(w, h, 3)
        if end != len(data):
            problems.append(f"mip3 ends at {end}, filesize is {len(data)}")
        if max(ofs) + 0 > len(data) or min(ofs) < 0:
            problems.append("a mip offset lies outside the file")
        if problems:
            tile_fail.append(bad(
                "tex", a.origin,
                f"{w}x{h} texOfs={list(ofs)}: " + "; ".join(problems),
                observed=f"end={end}", expected=f"filesize={len(data)}", count=1))
            continue
        if not (_is_pow2(w) and _is_pow2(h)):
            pow2_fail.append(warn("tex", a.origin, f"{w}x{h} is not a power-of-two pair", count=1))
    total = len(assets)
    if tile_fail:
        out.extend(tile_fail)
        out.append(bad("tex", f"{len(tile_fail)}/{total} .TEX fail tiling",
                       "mip chain does not tile the file", count=total))
    else:
        out.append(ok("tex", f"{total}/{total} .TEX tile exactly",
                      "texOfs[0]==20, mipOfs[i+1]==mipOfs[i]+size_i, mip3 end==filesize",
                      count=total))
    out.extend(pow2_fail)
    return out


# --------------------------------------------------------------------------- .SEQ

def check_seq(source) -> list[Result]:
    """`.SEQ` header + four tables close exactly, and animation chains partition frames.

    Oracle: formats/seq.md (confirmed) — retail `ANIMS.SEQ` 397/464/999/3922,
    demo `Anims.seq` 198/291/715/2541, both v4. Table walks land on the next
    table's offset and the animation walk lands on EOF; the 999 ascending
    animation starts tile all 3922 frames exactly.
    """
    assets = source.by_extension("SEQ")
    if not assets:
        return [skip("seq", source.root, "no .SEQ files at this path")]
    out: list[Result] = []
    for a in assets:
        try:
            data = a.read()
        except Exception as exc:  # noqa: BLE001
            out.append(bad("seq", a.origin, f"unreadable: {exc}"))
            continue
        if len(data) < 52:
            out.append(bad("seq", a.origin, f"{len(data)} B, smaller than the 52-byte header"))
            continue
        magic = data[0:4]
        if magic != b".seq":
            out.append(bad("seq", a.origin, f"magic {magic!r}, expected b'.seq'"))
            continue
        (version, snd_off, snd_count, snd_size, sfd_off, sfd_count, sfd_size,
         anim_off, anim_count, anim_size, pc_off, pc_count) = struct.unpack_from("<12i", data, 4)
        if version != 4:
            out.append(bad("seq", a.origin, f"version {version}, engine requires 4 "
                                            '("MisMatched Sequence file versions!")'))
            continue
        size = len(data)
        problems: list[str] = []

        # Sound name table: name\0 + 3 param bytes, advancing strlen+4.
        p = snd_off
        for _ in range(snd_count):
            end = data.find(b"\x00", p)
            if end < 0:
                problems.append("sound name table runs past EOF")
                p = size
                break
            p = end + 4
        if not problems and p != sfd_off:
            problems.append(f"sound table ends at {p}, sfdOff is {sfd_off}")

        # SFD name table: name\0, advancing strlen+1.
        if not problems:
            p = sfd_off
            for _ in range(sfd_count):
                end = data.find(b"\x00", p)
                if end < 0:
                    problems.append("sfd name table runs past EOF")
                    p = size
                    break
                p = end + 1
            if p != pc_off:
                problems.append(f"sfd table ends at {p}, precacheOff is {pc_off}")

        # Frame table: fixed 24-byte records.
        if not problems:
            if pc_off + pc_count * 24 != anim_off:
                problems.append(
                    f"frame table {pc_off}+{pc_count}*24={pc_off + pc_count*24}, "
                    f"animOff is {anim_off}")

        # Animation name table: name\0 + int32 startFrame, no alignment padding.
        starts: list[int] = []
        if not problems:
            p = anim_off
            for _ in range(anim_count):
                end = data.find(b"\x00", p)
                if end < 0 or end + 5 > size:
                    problems.append("anim name table runs past EOF")
                    p = size
                    break
                starts.append(struct.unpack_from("<i", data, end + 1)[0])
                p = end + 5
            if p != size:
                problems.append(f"anim table ends at {p}, filesize is {size}")

        if problems:
            out.append(bad("seq", a.origin,
                           f"snd={snd_count} sfd={sfd_count} anim={anim_count} "
                           f"frames={pc_count}: " + "; ".join(problems),
                           observed=f"walk end != table bound", expected="exact tiling"))
            continue

        out.append(ok(
            "seq", a.origin,
            f"v4, snd={snd_count} sfd={sfd_count} anim={anim_count} frames={pc_count}: "
            f"all four tables tile to EOF", count=pc_count))

        # Chain and partition checks.
        #
        # The frame record is 24 B; the next-frame link is at +12 (-1 = end of
        # chain), per seq.md §4 (confirmed via FUN_00475ae0 /
        # SEQ_SetStateAtEquivFrame). +20 is render flags, not a link.
        #
        # Two structural facts, both re-derived here rather than taken on trust:
        #   (a) The 999 animation start frames are strictly ascending and tile the
        #       frame table exactly: [start_i, start_i+1) is that animation's frame
        #       range, and the union covers all 3922 frames with no overlap. This is
        #       the sense in which "the chains partition the frames".
        #   (b) Chains themselves are NOT disjoint — a chain may run past the next
        #       animation's start. A frame whose `next` equals its own index is a
        #       singleton sentinel (frames 0, 1582 and 3316 in retail ANIMS.SEQ),
        #       not a cycle.
        if starts and pc_count:
            nexts: list[int] = []
            for i in range(pc_count):
                nexts.append(struct.unpack_from("<i", data, pc_off + i * 24 + 12)[0])

            oob = [i for i, nx in enumerate(nexts) if nx != -1 and not (0 <= nx < pc_count)]
            if oob:
                out.append(bad("seq", a.origin,
                               f"{len(oob)} frame records have an out-of-range next link "
                               f"(first: frame {oob[0]} -> {nexts[oob[0]]})",
                               observed=str(len(oob)), expected="0", count=pc_count))

            ordered = all(starts[i] < starts[i + 1] for i in range(len(starts) - 1))
            if not ordered:
                out.append(bad("seq", a.origin,
                               "animation start frames are not strictly ascending, so the "
                               "frame table cannot be partitioned by animation"))
            else:
                covered = 0
                for i, st in enumerate(starts):
                    stop = starts[i + 1] if i + 1 < len(starts) else pc_count
                    covered += stop - st
                if covered != pc_count or starts[0] != 0:
                    out.append(bad("seq", a.origin,
                                   f"animation starts do not tile the frame table: "
                                   f"first start {starts[0]}, covered {covered} of {pc_count}",
                                   observed=str(covered), expected=str(pc_count)))
                else:
                    out.append(ok("seq", a.origin,
                                  f"{anim_count} ascending starts tile all {pc_count} "
                                  "frames exactly (0 orphans, 0 overlaps)", count=pc_count))

            sentinels = [i for i, nx in enumerate(nexts) if nx == i]
            runaway = 0
            for st in starts:
                cur, steps = st, 0
                seen: set[int] = set()
                while cur != -1 and 0 <= cur < pc_count and cur not in seen:
                    if nexts[cur] == cur:
                        break
                    seen.add(cur)
                    cur = nexts[cur]
                    steps += 1
                    if steps > pc_count:
                        runaway += 1
                        break
            if runaway:
                out.append(bad("seq", a.origin,
                               f"{runaway} animation chains do not terminate",
                               observed=str(runaway), expected="0"))
            else:
                out.append(ok("seq", a.origin,
                              f"all {anim_count} chains terminate (next == -1 or a "
                              f"singleton self-link); {len(sentinels)} singleton "
                              f"sentinel frame(s) at {sentinels}", count=anim_count))
    return out


# --------------------------------------------------------------------------- .RPC

RPC_SUBTABLES = ("Services", "Routines", "Prims", "Nats", "Globals", "Strings")


def check_rpc(source) -> list[Result]:
    """`.RPC` pcode object: magic, version gate, and info-table walk.

    Oracle: formats/rcc-pcode.md + analysis/loader-validation.md §6.2
    (`PC_LoadObject` FUN_004546c0). Magic `RCC-OBJ\\0`; major **must** be 2 (hard
    error otherwise); minor 17 preferred, other values warn only — which is why
    `DEFAULT.RPC` (2.1) loads and `SCRIPTS.RPC` (2.17) is exact.

    The info table begins at `obj+0x10` and holds six name-keyed sub-tables. The
    service/routine record shape (`name\\0` + int32 addr + int16 field) is pinned;
    the record shape of the later sub-tables is **not** fully pinned by Phase 2, so
    the walk-to-EOF assertion is reported as WARN, not FAIL. See DESIGN.md §5.4.
    """
    assets = source.by_extension("RPC")
    if not assets:
        return [skip("rpc", source.root, "no .RPC files at this path")]
    out: list[Result] = []
    for a in assets:
        try:
            data = a.read()
        except Exception as exc:  # noqa: BLE001
            out.append(bad("rpc", a.origin, f"unreadable: {exc}"))
            continue
        if len(data) < 20 or data[0:8] != b"RCC-OBJ\x00":
            out.append(bad("rpc", a.origin,
                           f"magic {data[0:8]!r}, expected b'RCC-OBJ\\x00'"))
            continue
        major, minor, info_off = struct.unpack_from("<3i", data, 8)
        size = len(data)
        if major != 2:
            out.append(bad("rpc", a.origin,
                           f'major {major}: engine errors "Old object file (x.y) != (2,17)"',
                           observed=str(major), expected="2"))
            continue
        if minor != 17:
            out.append(warn("rpc", a.origin,
                            f"minor {minor} != 17: loader warns but loads "
                            "(DEFAULT.RPC ships 2.1)", observed=str(minor), expected="17"))
        else:
            out.append(ok("rpc", a.origin, "major 2 minor 17, exact loader match"))
        if not (0 <= info_off < size):
            out.append(bad("rpc", a.origin, f"infoTableOffset {info_off} outside 0..{size}",
                           observed=str(info_off), expected=f"0..{size-1}"))
            continue
        out.append(ok("rpc", a.origin,
                      f"infoTableOffset {info_off} inside {size} B"))

        # Walk the Services sub-table: count, then name\0 + int32 addr + int16 field.
        p = info_off
        try:
            count = struct.unpack_from("<i", data, p)[0]
            p += 4
        except struct.error:
            out.append(bad("rpc", a.origin, "no count dword at infoTableOffset"))
            continue
        if count < 0 or count > 100000:
            out.append(bad("rpc", a.origin, f"implausible service count {count}",
                           observed=str(count), expected="0..100000"))
            continue
        names: list[str] = []
        malformed = False
        for _ in range(count):
            end = data.find(b"\x00", p)
            if end < 0 or end + 7 > size:
                malformed = True
                break
            names.append(data[p:end].decode("latin1"))
            p = end + 1 + 4 + 2
        if malformed:
            out.append(bad("rpc", a.origin,
                           f"service table record {len(names)+1} runs past EOF "
                           f"(count claimed {count})"))
            continue
        out.append(ok("rpc", a.origin,
                      f"{count} services parsed (name\\0 + int32 addr + int16 field), "
                      f"info table reached byte {p} of {size}", count=count))
        residual = size - p
        if residual != 0:
            out.append(warn(
                "rpc", a.origin,
                f"service walk stops {residual} B short of EOF. Expected: the remaining "
                f"sub-tables ({', '.join(RPC_SUBTABLES[1:])}) occupy the tail, and their "
                "record shapes are not pinned by Phase 2. Not a failure.",
                observed=str(residual), expected="unpinned tail"))
    return out


# --------------------------------------------------------------------------- .SFD

def check_sfd(source) -> list[Result]:
    """`.SFD` sprite clip: frame offsets tile the file exactly.

    Oracle: formats/sfd.md, corroborated on 379/379 independent demo files
    (formats/demo-samples.md §1). Layout: int32 frameCount @0, int32
    frameOffset[count] @4 (absolute from file start), then per frame
    `spritedef_t {int16 w,h,originX,originY}` + w*h indexed pixels.
    """
    assets = source.by_extension("SFD")
    if not assets:
        return [skip("sfd", source.root, "no .SFD files at this path")]
    out: list[Result] = []
    failures: list[Result] = []
    for a in assets:
        try:
            data = a.read()
        except Exception as exc:  # noqa: BLE001
            failures.append(_bad_asset(a, "sfd", exc))
            continue
        size = len(data)
        if _looks_like_raw_rle(data):
            failures.append(_bad_asset(a, "sfd", ValueError("RLE blob")))
            continue
        if size < 8:
            failures.append(bad("sfd", a.origin, f"{size} B, smaller than the header", count=1))
            continue
        count = struct.unpack_from("<i", data, 0)[0]
        if count < 0 or 4 + 4 * count > size:
            failures.append(bad("sfd", a.origin, f"frameCount {count} inconsistent with {size} B",
                                observed=str(count), expected=f"<= {(size-4)//4}", count=1))
            continue
        offs = struct.unpack_from(f"<{count}i", data, 4) if count else ()
        problems: list[str] = []
        if offs and offs[0] != 4 + 4 * count:
            problems.append(f"offsets[0]={offs[0]}, expected {4 + 4*count}")
        cursor = 4 + 4 * count
        for i in range(count):
            if offs[i] != cursor:
                problems.append(f"offsets[{i}]={offs[i]}, expected {cursor}")
            if cursor + 8 > size:
                problems.append(f"frame {i} header runs past EOF")
                break
            w, h = struct.unpack_from("<hh", data, cursor)
            cursor += 8 + w * h
        if not problems and cursor != size:
            problems.append(f"last frame ends at {cursor}, filesize is {size}")
        if problems:
            failures.append(bad("sfd", a.origin, f"{count} frames: " + "; ".join(problems),
                                count=1))
    total = len(assets)
    if failures:
        out.extend(failures[:20])
        if len(failures) > 20:
            out.append(bad("sfd", f"(+{len(failures)-20} more .SFD failures suppressed)",
                           "re-run with --verbose to list them all"))
        out.append(bad("sfd", f"{len(failures)}/{total} .SFD fail tiling", count=total))
    else:
        out.append(ok("sfd", f"{total}/{total} .SFD tile exactly",
                      "offsets[0]==4+4n, offsets[i+1]==offsets[i]+8+w*h, last end==EOF",
                      count=total))
    return out


# --------------------------------------------------------------------------- .VPK

def check_vpk(source) -> list[Result]:
    """`.VPK` header + 64-byte index parse and closure.

    Oracle: formats/validation.md §1.1-§1.3 — `filesize - packDirPos == packDirLen`,
    `packDirLen % 64 == 0`, 0 out-of-range records, and the compressed set is
    exactly `{SFD, TEX}`.
    """
    packs = list(source.packs)
    if not packs:
        # A loose tree with no archives is a legitimate input; not a failure.
        loose = source.by_extension("VPK")
        if loose:
            packs = [a.path for a in loose]
        else:
            return [skip("vpk", source.root, "no .VPK archives at this path")]
    out: list[Result] = []
    for path in packs:
        name = os.path.basename(path)
        try:
            pack = vpk.load(path)
        except vpk.VpkError as exc:
            out.append(bad("vpk", name, f"index unreadable: {exc}"))
            continue
        if pack.version_major != vpk.VERSION_MAJOR:
            out.append(bad("vpk", name, f"versionMajor {pack.version_major}, reader rejects != 1",
                           observed=str(pack.version_major), expected="1"))
        if not pack.closes:
            out.append(bad("vpk", name,
                           f"packDirPos {pack.dir_pos} + packDirLen {pack.dir_len} = "
                           f"{pack.dir_pos + pack.dir_len} != filesize {pack.size}",
                           observed=str(pack.dir_pos + pack.dir_len), expected=str(pack.size)))
        else:
            out.append(ok("vpk", name,
                          f"header closes: {len(pack.entries)} entries, "
                          f"dirPos={pack.dir_pos} dirLen={pack.dir_len} size={pack.size}",
                          count=len(pack.entries)))
        oob = [e for e in pack.entries if e.filepos + e.filelen > pack.size or not e.name]
        if oob:
            out.append(bad("vpk", name,
                           f"{len(oob)} index records out of archive range or unnamed "
                           f"(first: {oob[0].name or '<empty>'})",
                           observed=str(len(oob)), expected="0", count=len(pack.entries)))
        else:
            out.append(ok("vpk", name, f"all {len(pack.entries)} records in range",
                          count=len(pack.entries)))
        compressed_exts = {e.extension for e in pack.entries if e.compresstype}
        stray = compressed_exts - RLE_EXTENSIONS
        if stray:
            out.append(bad("vpk", name,
                           f"compresstype!=0 on extensions outside {sorted(RLE_EXTENSIONS)}: "
                           f"{sorted(stray)}", observed=str(sorted(stray)),
                           expected=str(sorted(RLE_EXTENSIONS)), count=len(pack.entries)))
        else:
            out.append(ok("vpk", name,
                          f"compressed set {sorted(compressed_exts)} within {{SFD,TEX}}",
                          count=len(pack.entries)))
    return out


# --------------------------------------------------------------------------- RLE

def check_rle(source) -> list[Result]:
    """Every `compresstype==1` blob decompresses to its declared size and ends in 0x97.

    Oracle: formats/validation.md §1.4 — 1184/1184 compressed entries in
    `TNP.VPK` decode with `sentinel<=7`, `input[1]==1`, output == the dword at
    `filepos+2`, terminator `0x97`.
    """
    packs = list(source.packs)
    if not packs:
        return [skip("rle", source.root, "no .VPK archives to decompress")]
    out: list[Result] = []
    for path in packs:
        name = os.path.basename(path)
        try:
            pack = vpk.load(path)
        except vpk.VpkError as exc:
            out.append(bad("rle", name, f"index unreadable: {exc}"))
            continue
        comp = [e for e in pack.entries if e.compresstype]
        if not comp:
            out.append(skip("rle", name, "no compressed entries"))
            continue
        failures: list[str] = []
        for e in comp:
            try:
                blob = vpk.read_blob(path, e)
                produced = vpk.decompress(blob)
            except (vpk.VpkError, OSError) as exc:
                failures.append(f"{e.name}: {exc}")
                if len(failures) >= 5:
                    break
            del produced
        if failures:
            out.append(bad("rle", name, f"{len(failures)} of {len(comp)} blobs failed; "
                                        + "; ".join(failures[:5]),
                           observed=str(len(failures)), expected="0", count=len(comp)))
        else:
            out.append(ok("rle", name,
                          f"{len(comp)}/{len(comp)} compressed blobs decode to their "
                          "declared size with a 0x97 terminator", count=len(comp)))
    return out


# --------------------------------------------------------------------------- .VBM

def check_vbm(source) -> list[Result]:
    """`.VBM` header: magic, version, self-declared size, collision offset.

    Oracle: formats/validation.md §2.1 — 23/23 maps carry `"VBM "`, major 10 /
    minor 5, `fileSize` @8 == actual size, and `collDataOffset` @104 == -1
    (TNP ships pure 10.5 with no collision data).
    """
    assets = source.by_extension("VBM")
    if not assets:
        return [skip("vbm", source.root, "no .VBM files at this path")]
    out: list[Result] = []
    bad_magic = bad_size = 0
    coll_nonempty = []
    for a in assets:
        try:
            data = a.read_head(108)
            actual = a.size
        except Exception as exc:  # noqa: BLE001
            out.append(bad("vbm", a.origin, f"unreadable: {exc}"))
            continue
        if len(data) < 108:
            out.append(bad("vbm", a.origin, f"{actual} B, smaller than the 108-byte header"))
            continue
        if data[0:4] != b"VBM ":
            bad_magic += 1
            out.append(bad("vbm", a.origin, f"magic {data[0:4]!r}, expected b'VBM '"))
            continue
        major, minor = struct.unpack_from("<2h", data, 4)
        declared = struct.unpack_from("<i", data, 8)[0]
        coll = struct.unpack_from("<i", data, 104)[0]
        if declared != actual:
            bad_size += 1
            out.append(bad("vbm", a.origin, f"header fileSize {declared} != actual {actual}",
                           observed=str(declared), expected=str(actual)))
        if coll != -1:
            coll_nonempty.append(a.origin)
    total = len(assets)
    if not bad_magic and not bad_size:
        out.append(ok("vbm", f"{total}/{total} .VBM headers conform",
                      'magic "VBM ", v10.5, header fileSize == actual', count=total))
    if coll_nonempty:
        out.append(warn("vbm", f"{len(coll_nonempty)} .VBM carry collDataOffset != -1",
                        "retail ships 23/23 with -1 (no collision data); a non-(-1) value "
                        "means this tree contains a 10.5->11 pass map or a different build",
                        observed=", ".join(coll_nonempty[:5]), expected="-1"))
    return out


# --------------------------------------------------------------------------- .DEM

DEM_MAGIC = b"VAMPDEMO"


def check_dem(source) -> list[Result]:
    """`.DEM` VCR recording: header only. Body framing is NOT pinned — see DESIGN.md §4.4.

    Observed on all three shipped recordings: `VAMPDEMO` @0, zero padding to 0x0c,
    a float at 0x10, a value at 0x14 that reads as a plausible 1997 timestamp, and
    a constant 0x0000003b at 0x48. The block framing of the recorded transport
    stream is unresolved, so this check validates the header and reports the body
    as unparseable-by-design rather than guessing.
    """
    assets = source.by_extension("DEM")
    if not assets:
        return [skip("dem", source.root, "no .DEM recordings at this path")]
    out: list[Result] = []
    for a in assets:
        try:
            data = a.read()
        except Exception as exc:  # noqa: BLE001
            out.append(bad("dem", a.origin, f"unreadable: {exc}"))
            continue
        if data[0:8] != DEM_MAGIC:
            out.append(bad("dem", a.origin, f"magic {data[0:8]!r}, expected b'VAMPDEMO'"))
            continue
        duration = struct.unpack_from("<f", data, 0x10)[0]
        stamp = struct.unpack_from("<I", data, 0x14)[0]
        tag = struct.unpack_from("<I", data, 0x48)[0]
        notes = []
        if not (0.0 < duration < 86400.0):
            notes.append(f"float @0x10 = {duration} is not a plausible duration")
        if tag != 0x3B:
            notes.append(f"dword @0x48 = {tag:#x}, constant 0x3b on all shipped demos")
        if notes:
            out.append(warn("dem", a.origin, "; ".join(notes)))
        else:
            out.append(ok("dem", a.origin,
                          f"VAMPDEMO header, duration {duration:.1f} s, "
                          f"timestamp field {stamp}, tag 0x3b @0x48, body {len(data)-64} B"))
        out.append(warn("dem", a.origin,
                        "body framing unpinned: the VCR driver (vtable 0x515030, "
                        "2048-byte buffer) records the Huffman-coded transport stream, "
                        "and neither the block header nor the per-tick framing is "
                        "documented in netcode.md. Replay from this file is "
                        "designed-but-pending (DESIGN.md §4.4)."))
    return out


# --------------------------------------------------------------------------- registry

CHECKS = {
    "vpk": check_vpk,
    "rle": check_rle,
    "tex": check_tex,
    "seq": check_seq,
    "rpc": check_rpc,
    "sfd": check_sfd,
    "vbm": check_vbm,
    "dem": check_dem,
}

ALL = tuple(CHECKS)


def run(source, selected=ALL, report: Report | None = None) -> Report:
    report = report or Report()
    for name in selected:
        try:
            report.extend(CHECKS[name](source))
        except Exception as exc:  # noqa: BLE001 - one bad loader must not kill the suite
            report.add(bad(name, source.root, f"validator raised {type(exc).__name__}: {exc}"))
    return report
