#!/usr/bin/env python3
"""prims_called.py — enumerate the pcode PRIMS that shipped scripts actually call.

Phase 3, C11 prims lane. This is a read-only enumeration helper: it parses a
shipped `.RPC` object (SCRIPTS.RPC / DEFAULT.RPC), walks the bytecode reachable
from every Service and Routine entry point, and counts every `I_CALLD` whose
4-byte code-pointer operand is NEGATIVE — a negative code value is a prim call
(`rcc-pcode.md`: "I_CALLD negative = prim identity 0xffff-i"; `scripting.md`
section 2.2: the interpreter maps a negative code value `v` to prim index
`-1 - v`). Each such target is mapped back to a prim NAME through the object's
Prims table (record `i` carries nativeId `0xffff - i`, so prim index `i = -1 - v`
is exactly `prims[i]`), and a frequency table is produced.

Why a linear sweep from entry points (not a raw byte scan): the byte 0x7b
(I_CALLD) also appears as operand bytes and inside routine entry headers, so a
naive scan over-counts. We disassemble forward from each entry point following
the pinned per-opcode operand widths (the same table `tools/pcode/pcode_extract.py`
and `src/engine/pcode/opcodes.c` use), stop at a routine terminator
(I_END/I_RET/I_ABORT), never decode a routine entry header as an opcode, and
dedupe by address so shared tails are counted once.

Stdlib only. No git. Read-only against the .RPC blobs.

Usage:
  prims_called.py RPC [RPC...]            # combined + per-file frequency table
  prims_called.py --csv OUT.csv RPC...    # also write a machine-readable CSV
  prims_called.py --top N RPC...          # show top N (default 30)
  prims_called.py --impl LIST RPC...      # mark which names are already implemented

Provenance: original tool.
"""

import argparse
import collections
import struct
import sys

# ---------------------------------------------------------------------------
# Object format (object.h / scripting.md section 2). All little-endian.
# ---------------------------------------------------------------------------

MAGIC = b"RCC-OBJ\x00"
HEADER_SIZE = 0x14


class Prim:
    __slots__ = ("name", "native_id", "arity")

    def __init__(self, name, native_id, arity):
        self.name = name
        self.native_id = native_id
        self.arity = arity


class RpcObject:
    def __init__(self, path):
        with open(path, "rb") as fh:
            self.blob = fh.read()
        self.path = path
        self.major = self.minor = self.info_offset = 0
        self.services = []          # list[(name, code_addr)]
        self.routines = []          # list[(name, code_addr)]
        self.prims = []             # list[Prim]
        self.code_start = HEADER_SIZE
        self.code_end = len(self.blob)
        self._parse()

    def _u32(self, off):
        return struct.unpack_from("<I", self.blob, off)[0]

    def _u16(self, off):
        return struct.unpack_from("<H", self.blob, off)[0]

    def _cstr(self, off):
        end = self.blob.index(b"\x00", off)
        return self.blob[off:end].decode("latin1"), end + 1

    def _parse(self):
        b = self.blob
        if len(b) < HEADER_SIZE or b[:8] != MAGIC:
            raise ValueError("%s: not an RCC-OBJ image" % self.path)
        self.major = self._u32(0x08)
        self.minor = self._u32(0x0c)
        self.info_offset = self._u32(0x10)
        p = self.info_offset

        def read_table(kind):
            nonlocal p
            count = self._u32(p)
            p += 4
            rows = []
            for _ in range(count):
                name, p = self._cstr(p)
                if kind == "sr":
                    code_addr = self._u32(p)
                    p += 6  # u32 addr + u16 source-file index
                    rows.append((name, code_addr))
                elif kind == "prim":
                    native_id = self._u16(p)
                    arity = b[p + 2]
                    p += 3  # u16 nativeId + u8 arity
                    rows.append(Prim(name, native_id, arity))
                elif kind == "nat":
                    p += 1  # u8 type
                    rows.append(name)
                else:
                    raise ValueError("bad table kind")
            return rows

        self.services = read_table("sr")
        self.routines = read_table("sr")
        self.prims = read_table("prim")
        read_table("nat")
        # u32 entitySize, u32 globalCount, u32 stringCount, then string offsets.
        p += 8
        string_count = self._u32(p)
        p += 4
        # The code region ends where the string heap begins = the first string
        # offset (strings are strictly increasing and tiled, object.h).
        if string_count > 0:
            self.code_end = self._u32(p)
        else:
            self.code_end = self.info_offset

    def prim_index_for_codevalue(self, code_value):
        """Map a negative I_CALLD operand (signed) to a Prims-table index, or None."""
        if code_value >= 0:
            return None
        idx = -1 - code_value          # scripting.md section 2.2
        if 0 <= idx < len(self.prims):
            return idx
        return None


# ---------------------------------------------------------------------------
# Pcode opcode operand widths (rccobj.h RCCInstruction_t; matches
# tools/pcode/pcode_extract.py and src/engine/pcode/opcodes.c).
#   imm = inline operand bytes; -1 => a jump-table record stream follows.
# ---------------------------------------------------------------------------

OPCODE_IMM = [
    0, 1, 2, 4, 4, 2, 4, 0, 0, 0,      # 0..9   NOP PSHIB PSHIW PSHID PUSHF PUSHS PUSHC SELF ADD SUB
    0, 0, 0, 0, 0, 0, 0, 0, 2, 2,      # 10..19 MUL DIV MOD TEQ TNE TLT TGT TLE TGE JEQ
    2, 2, 2, 2, 2, 0, 0, 0, 0, 0,      # 20..29 JNE JLT JGT JLE JGE BAND LAND BOR BXOR BNOT
    0, 0, 0, 0, 1, 1, 1, 1, 1, 1,      # 30..39 LNOT NEG SHL SHR EXNI EXNF EXNS EXNC EXNE EXGI
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,      # 40..49 EXGF EXGS EXGC EXGE EXLI EXLF EXLS EXLC EXLE EXMI
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,      # 50..59 EXMF EXMS EXMC EXME EXSI EXSF EXSS EXSC EXSE DPNI
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,      # 60..69 DPNF DPNS DPNC DPNE DPGI DPGF DPGS DPGC DPGE DPLI
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,      # 70..79 DPLF DPLS DPLC DPLE DPMI DPMF DPMS DPMC DPME DPSI
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,      # 80..89 DPSF DPSS DPSC DPSE ALTNA ALTGA ALTLA ALTNS ALTGS
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,      # 90..99 ALTLS ALTNM ALTGM ALTLM ALTND ALTGD ALTLD INCN INCG
    1, 1, 1, 1, 0, 0, 0, 0, 0, 0,      # 100..109 INCL DECN DECL POP1 POP2 POP3 POP4 POP5 POP6 POP7
    0, 0, 1, 0, 0, 0, 2, 2, 2, 3,      # 110..119 POP8 POP POPD CVIF CVFI DUP XCHG JMP JZ JNZ DJNZ
    -1, 0, 4, 1, 0, 0, 0, 0, 0, 2,     # 120..129 DJNZ? no: 120=DJNZ(3) -> see note; 121 JTAB 122 CALL 123 CALLD 124 RET 125 SUS 126 END 127 DLY 128 DUPX 129 ABORT
    2, 2, 2, 2, 0, 0, 0, 0, 4,         # 130..138 JGTZ JGEZ JLTZ JLEZ PUSHZ RAND PUSHN1 CALLAS CALLDAS
]
# NOTE: index 120 is I_DJNZ (3 operand bytes: v_1 + a_2). The row above places
# DJNZ at 119; correct the table explicitly below so the widths are unambiguous.
OPCODE_IMM[119] = 2   # I_JNZ
OPCODE_IMM[120] = 3   # I_DJNZ (v_1 + a_2)
OPCODE_IMM[121] = -1  # I_JTAB
OPCODE_IMM[122] = 0   # I_CALL
OPCODE_IMM[123] = 4   # I_CALLD
OPCODE_IMM[124] = 1   # I_RET
OPCODE_IMM[125] = 0   # I_SUS
OPCODE_IMM[126] = 0   # I_END
OPCODE_IMM[127] = 0   # I_DLY
OPCODE_IMM[128] = 0   # I_DUPX
OPCODE_IMM[129] = 0   # I_ABORT

I_CALLD = 123
I_CALLDAS = 138
I_JTAB = 121
TERMINATORS = {124, 126, 129}  # I_RET, I_END, I_ABORT

# Jump-table record framing (rccobj.h RCCJumpTabCommand_t) for I_JTAB advance.
JT_IMM = {0: None, 1: 1, 2: 2, 3: 4, 4: 4, 5: 4, 6: 4, 7: 4, 8: 4, 9: 8,
          10: None, 11: 0}


def jtab_length(blob, off):
    """Bytes consumed by an I_JTAB record stream starting at `off`, or None if
    the framing is not decodable here (JT_TABLE / JT_END-with-no-target edge)."""
    cur = off
    while True:
        if cur >= len(blob):
            return None
        cmd = blob[cur]
        if cmd >= len(JT_IMM):
            return None
        if cmd == 0:            # JT_END
            return cur - off + 1
        imm = JT_IMM[cmd]
        if imm is None:         # JT_TABLE / unknown framing
            return None
        # each record: cmd byte + imm operand bytes + i16 relative target
        cur += 1 + imm + 2


def enumerate_prims(obj):
    """Return (Counter name->count, stats dict) for one object."""
    counts = collections.Counter()
    arity_by_name = {}
    stats = {
        "entries": 0, "visited": 0, "calld": 0, "calld_neg": 0,
        "calld_pos": 0, "calldas_neg": 0, "jtab": 0, "jtab_undecoded": 0,
        "bad_opcode": 0, "unmapped_prim": 0, "desync_stops": 0,
    }
    code = obj.blob
    code_end = obj.code_end

    # Entry points: every service/routine with real code, body starts at addr+2
    # (the 2-byte routine entry header [reserve, argc], pcode-calling.md section 1).
    entry_addrs = set()
    header_addrs = set()
    for _, addr in obj.services + obj.routines:
        if addr == 0xffffffff:
            continue
        header_addrs.add(addr)
        if obj.code_start <= addr < code_end:
            entry_addrs.add(addr + 2)

    visited = set()
    for start in sorted(entry_addrs):
        stats["entries"] += 1
        pc = start
        while obj.code_start <= pc < code_end and pc not in visited:
            # Never decode a routine entry header as an opcode (fall-through guard).
            if pc in header_addrs and pc != start:
                break
            visited.add(pc)
            stats["visited"] += 1
            op = code[pc]
            if op >= len(OPCODE_IMM):
                stats["bad_opcode"] += 1
                stats["desync_stops"] += 1
                break
            imm = OPCODE_IMM[op]
            if imm == -1:  # I_JTAB
                stats["jtab"] += 1
                n = jtab_length(code, pc + 1)
                if n is None:
                    stats["jtab_undecoded"] += 1
                    stats["desync_stops"] += 1
                    break
                pc += 1 + n
                continue
            if op in (I_CALLD, I_CALLDAS) and pc + 1 + 4 <= code_end:
                val = struct.unpack_from("<i", code, pc + 1)[0]
                stats["calld"] += 1
                if val < 0:
                    if op == I_CALLD:
                        stats["calld_neg"] += 1
                    else:
                        stats["calldas_neg"] += 1
                    idx = obj.prim_index_for_codevalue(val)
                    if idx is None:
                        stats["unmapped_prim"] += 1
                    else:
                        pr = obj.prims[idx]
                        counts[pr.name] += 1
                        arity_by_name[pr.name] = pr.arity
                else:
                    stats["calld_pos"] += 1
            if op in TERMINATORS:
                break
            pc += 1 + imm

    stats["distinct_prims_called"] = len(counts)
    return counts, arity_by_name, stats


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("rpc", nargs="+", help="path(s) to .RPC object(s)")
    ap.add_argument("--top", type=int, default=30, help="show top N (default 30)")
    ap.add_argument("--csv", help="write a machine-readable frequency CSV here")
    ap.add_argument("--impl", default="",
                    help="comma-separated list of already-implemented prim names to mark")
    args = ap.parse_args(argv)

    implemented = set(x for x in args.impl.split(",") if x)

    combined = collections.Counter()
    arities = {}
    per_file = []
    for path in args.rpc:
        obj = RpcObject(path)
        counts, arity_by_name, stats = enumerate_prims(obj)
        combined.update(counts)
        for k, v in arity_by_name.items():
            arities.setdefault(k, v)
        per_file.append((path, obj, counts, stats))

    print("=== prims_called: shipped-script prim frequency ===")
    for path, obj, counts, stats in per_file:
        print("\n--- %s  (v%u.%u, %d services, %d routines, %d prims) ---"
              % (path, obj.major, obj.minor, len(obj.services),
                 len(obj.routines), len(obj.prims)))
        print("    swept %d entry points, %d instructions; I_CALLD total=%d "
              "(neg=%d pos=%d), I_CALLDAS neg=%d, JTAB=%d (undecoded=%d), "
              "bad-opcode stops=%d, unmapped prim targets=%d"
              % (stats["entries"], stats["visited"], stats["calld"],
                 stats["calld_neg"], stats["calld_pos"], stats["calldas_neg"],
                 stats["jtab"], stats["jtab_undecoded"], stats["bad_opcode"],
                 stats["unmapped_prim"]))
        print("    distinct prims called: %d" % stats["distinct_prims_called"])

    print("\n=== COMBINED frequency table (top %d) ===" % args.top)
    print("  %-32s %6s %5s  %s" % ("prim", "calls", "arity", "status"))
    for name, cnt in combined.most_common(args.top):
        ar = arities.get(name, "?")
        status = "IMPLEMENTED" if name in implemented else "missing"
        print("  %-32s %6d %5s  %s" % (name, cnt, ar, status))

    total_calls = sum(combined.values())
    impl_calls = sum(c for n, c in combined.items() if n in implemented)
    print("\n  total prim calls (all objects): %d across %d distinct prims"
          % (total_calls, len(combined)))
    print("  calls to already-implemented prims: %d (%.1f%%)"
          % (impl_calls, 100.0 * impl_calls / total_calls if total_calls else 0.0))

    if args.csv:
        with open(args.csv, "w") as fh:
            fh.write("prim,calls,arity,implemented\n")
            for name, cnt in combined.most_common():
                fh.write("%s,%d,%s,%d\n"
                         % (name, cnt, arities.get(name, ""),
                            1 if name in implemented else 0))
        print("\n  wrote CSV: %s" % args.csv)

    return 0


if __name__ == "__main__":
    sys.exit(main())
