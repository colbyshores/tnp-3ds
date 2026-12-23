#!/usr/bin/env python3
"""pcode_extract.py -- raw-PE pcode extractor / disassembler for Take No Prisoners.

Reads the canonical retail image (research/bin/tnp_z_extract/tnp.exe, image base
0x400000), maps a virtual address to a file offset through the PE section table,
and disassembles RCC pcode (the 139-opcode RCCInstruction_t enum from
research/sources/rtsource/rcc-freeze/rccobj.h).

This is a RAW-IMAGE tool: it reads the on-disk PE, not the Ghidra decompile
export, so it can reach engine-resident pcode that lives in .data (e.g. the
message-dispatch stub at VA 0x005154f8) which the decompiler never emits.

Stdlib only. No git. Read-only against the binary.

Subcommands
  va2off 0x5154f8            map VA -> file offset (and section)
  dump   0x5154f8 0x40       hexdump N bytes at a VA
  dis    0x5154f8 8          disassemble N pcode instructions at a VA
  stub                         decode the message-dispatch stub at 0x5154f8

Operand sizes are taken from the rccobj.h operand legend (i/u/f/s/c/e/a/v/m/d)
and cross-checked against PC_Interpret (FUN_00455a40) case bodies for the
opcodes the dispatch stub uses (I_CALLD=0x7b, I_END=0x7e) and the sampled head.

Provenance: original tool; opcode names and operand sizes are read from the recovered
rccobj.h (no licence stated).
"""

import argparse
import struct
import sys

DEFAULT_EXE = "research/bin/tnp_z_extract/tnp.exe"

# ---------------------------------------------------------------------------
# PE parsing
# ---------------------------------------------------------------------------

class Section:
    def __init__(self, name, vaddr, vsize, rawptr, rawsize, imagebase):
        self.name = name
        self.rva = vaddr
        self.va = imagebase + vaddr
        self.vsize = vsize
        self.rawptr = rawptr
        self.rawsize = rawsize

    def contains_va(self, va):
        rva = va - self._imagebase
        return self.rva <= rva < self.rva + max(self.vsize, self.rawsize)

    def va_to_off(self, va):
        return self.rawptr + (va - self.va)


class PE:
    def __init__(self, path):
        with open(path, "rb") as fh:
            self.data = fh.read()
        d = self.data
        e_lfanew = struct.unpack_from("<I", d, 0x3c)[0]
        if d[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
            raise ValueError("not a PE file")
        machine, nsec, _ts, _psym, _nsym, optsz, _ch = struct.unpack_from(
            "<HHIIIHH", d, e_lfanew + 4)
        optoff = e_lfanew + 24
        magic = struct.unpack_from("<H", d, optoff)[0]
        if magic != 0x10b:
            raise ValueError("expected PE32 (magic 0x10b), got 0x%x" % magic)
        self.imagebase = struct.unpack_from("<I", d, optoff + 28)[0]
        self.machine = machine
        self.sections = []
        sect = optoff + optsz
        for i in range(nsec):
            o = sect + i * 40
            name = d[o:o + 8].rstrip(b"\x00").decode("latin1")
            vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", d, o + 8)
            s = Section(name, vaddr, vsize, rawptr, rawsize, self.imagebase)
            s._imagebase = self.imagebase
            self.sections.append(s)

    def section_for_va(self, va):
        for s in self.sections:
            if s.contains_va(va):
                return s
        return None

    def va_to_off(self, va):
        s = self.section_for_va(va)
        if s is None:
            raise ValueError("VA 0x%08x is not inside any section" % va)
        off = s.va_to_off(va)
        if off < 0 or off >= len(self.data):
            raise ValueError(
                "VA 0x%08x maps to file offset 0x%x outside the file "
                "(uninitialised BSS region of %s)" % (va, off, s.name))
        return s, off

    def read(self, va, n):
        s, off = self.va_to_off(va)
        return self.data[off:off + n]


# ---------------------------------------------------------------------------
# RCC pcode opcode table (RCCInstruction_t, rccobj.h:15-186)
#   imm = immediate operand width in bytes (0 = no inline operand)
#   imm = -1 => a jump-table record stream follows (I_JTAB)
#   kind marks operands worth decoding specially
# ---------------------------------------------------------------------------

OP_NOP, OP_CALLD, OP_JTAB, OP_PUSHC, OP_RET = "call", "code", "jtab", "code", "ret"

# (name, imm_bytes, kind)
OPCODES = [
    ("I_NOP", 0, None),        # 0
    ("I_PSHIB", 1, None),      # 1
    ("I_PSHIW", 2, None),      # 2
    ("I_PSHID", 4, None),      # 3
    ("I_PUSHF", 4, None),      # 4
    ("I_PUSHS", 2, None),      # 5
    ("I_PUSHC", 4, OP_PUSHC),  # 6
    ("I_SELF", 0, None),       # 7
    ("I_ADD", 0, None),        # 8
    ("I_SUB", 0, None),        # 9
    ("I_MUL", 0, None),        # 10
    ("I_DIV", 0, None),        # 11
    ("I_MOD", 0, None),        # 12
    ("I_TEQ", 0, None),        # 13
    ("I_TNE", 0, None),        # 14
    ("I_TLT", 0, None),        # 15
    ("I_TGT", 0, None),        # 16
    ("I_TLE", 0, None),        # 17
    ("I_TGE", 0, None),        # 18
    ("I_JEQ", 2, None),        # 19
    ("I_JNE", 2, None),        # 20
    ("I_JLT", 2, None),        # 21
    ("I_JGT", 2, None),        # 22
    ("I_JLE", 2, None),        # 23
    ("I_JGE", 2, None),        # 24
    ("I_BAND", 0, None),       # 25
    ("I_LAND", 0, None),       # 26
    ("I_BOR", 0, None),        # 27
    ("I_LOR", 0, None),        # 28
    ("I_BXOR", 0, None),       # 29
    ("I_BNOT", 0, None),       # 30
    ("I_LNOT", 0, None),       # 31
    ("I_NEG", 0, None),        # 32
    ("I_SHL", 0, None),        # 33
    ("I_SHR", 0, None),        # 34
    ("I_EXNI", 1, None),       # 35
    ("I_EXNF", 1, None),       # 36
    ("I_EXNS", 1, None),       # 37
    ("I_EXNC", 1, None),       # 38
    ("I_EXNE", 1, None),       # 39
    ("I_EXGI", 1, None),       # 40
    ("I_EXGF", 1, None),       # 41
    ("I_EXGS", 1, None),       # 42
    ("I_EXGC", 1, None),       # 43
    ("I_EXGE", 1, None),       # 44
    ("I_EXLI", 1, None),       # 45
    ("I_EXLF", 1, None),       # 46
    ("I_EXLS", 1, None),       # 47
    ("I_EXLC", 1, None),       # 48
    ("I_EXLE", 1, None),       # 49
    ("I_EXMI", 1, None),       # 50
    ("I_EXMF", 1, None),       # 51
    ("I_EXMS", 1, None),       # 52
    ("I_EXMC", 1, None),       # 53
    ("I_EXME", 1, None),       # 54
    ("I_EXSI", 1, None),       # 55
    ("I_EXSF", 1, None),       # 56
    ("I_EXSS", 1, None),       # 57
    ("I_EXSC", 1, None),       # 58
    ("I_EXSE", 1, None),       # 59
    ("I_DPNI", 1, None),       # 60
    ("I_DPNF", 1, None),       # 61
    ("I_DPNS", 1, None),       # 62
    ("I_DPNC", 1, None),       # 63
    ("I_DPNE", 1, None),       # 64
    ("I_DPGI", 1, None),       # 65
    ("I_DPGF", 1, None),       # 66
    ("I_DPGS", 1, None),       # 67
    ("I_DPGC", 1, None),       # 68
    ("I_DPGE", 1, None),       # 69
    ("I_DPLI", 1, None),       # 70
    ("I_DPLF", 1, None),       # 71
    ("I_DPLS", 1, None),       # 72
    ("I_DPLC", 1, None),       # 73
    ("I_DPLE", 1, None),       # 74
    ("I_DPMI", 1, None),       # 75
    ("I_DPMF", 1, None),       # 76
    ("I_DPMS", 1, None),       # 77
    ("I_DPMC", 1, None),       # 78
    ("I_DPME", 1, None),       # 79
    ("I_DPSI", 1, None),       # 80
    ("I_DPSF", 1, None),       # 81
    ("I_DPSS", 1, None),       # 82
    ("I_DPSC", 1, None),       # 83
    ("I_DPSE", 1, None),       # 84
    ("I_ALTNA", 1, None),      # 85
    ("I_ALTGA", 1, None),      # 86
    ("I_ALTLA", 1, None),      # 87
    ("I_ALTNS", 1, None),      # 88
    ("I_ALTGS", 1, None),      # 89
    ("I_ALTLS", 1, None),      # 90
    ("I_ALTNM", 1, None),      # 91
    ("I_ALTGM", 1, None),      # 92
    ("I_ALTLM", 1, None),      # 93
    ("I_ALTND", 1, None),      # 94
    ("I_ALTGD", 1, None),      # 95
    ("I_ALTLD", 1, None),      # 96
    ("I_INCN", 1, None),       # 97
    ("I_INCG", 1, None),       # 98
    ("I_INCL", 1, None),       # 99
    ("I_DECN", 1, None),       # 100
    ("I_DECG", 1, None),       # 101
    ("I_DECL", 1, None),       # 102
    ("I_POP1", 0, None),       # 103
    ("I_POP2", 0, None),       # 104
    ("I_POP3", 0, None),       # 105
    ("I_POP4", 0, None),       # 106
    ("I_POP5", 0, None),       # 107
    ("I_POP6", 0, None),       # 108
    ("I_POP7", 0, None),       # 109
    ("I_POP8", 0, None),       # 110
    ("I_POP", 0, None),        # 111
    ("I_POPD", 1, None),       # 112
    ("I_CVIF", 0, None),       # 113
    ("I_CVFI", 0, None),       # 114
    ("I_DUP", 0, None),        # 115
    ("I_XCHG", 0, None),       # 116
    ("I_JMP", 2, None),        # 117
    ("I_JZ", 2, None),         # 118
    ("I_JNZ", 2, None),        # 119
    ("I_DJNZ", 3, None),       # 120
    ("I_JTAB", -1, OP_JTAB),   # 121
    ("I_CALL", 0, None),       # 122
    ("I_CALLD", 4, OP_CALLD),  # 123
    ("I_RET", 1, OP_RET),      # 124
    ("I_SUS", 0, None),        # 125
    ("I_END", 0, None),        # 126
    ("I_DLY", 0, None),        # 127
    ("I_DUPX", 0, None),       # 128
    ("I_ABORT", 0, None),      # 129
    ("I_JGTZ", 2, None),       # 130
    ("I_JGEZ", 2, None),       # 131
    ("I_JLTZ", 2, None),       # 132
    ("I_JLEZ", 2, None),       # 133
    ("I_PUSHZ", 0, None),      # 134
    ("I_RAND", 0, None),       # 135
    ("I_PUSHN1", 0, None),     # 136
    ("I_CALLAS", 0, None),     # 137
    ("I_CALLDAS", 4, OP_CALLD),# 138 (not implemented by PC_Interpret)
]

# Jump-table record commands (RCCJumpTabCommand_t, rccobj.h:188-204).
# imm = operand bytes between the cmd byte and the i16 relative target.
# JT_END has no target; JT_TABLE's framing is more complex and is NOT decoded
# here (marked, not guessed).
JT_NAMES = ["JT_END", "JT_EQB", "JT_EQW", "JT_EQD", "JT_NE", "JT_LT", "JT_GT",
            "JT_LE", "JT_GE", "JT_RANGE", "JT_TABLE", "JT_DEFAULT"]
JT_IMM = {0: None, 1: 1, 2: 2, 3: 4, 4: 4, 5: 4, 6: 4, 7: 4, 8: 4,
          9: 8, 10: None, 11: 0}


def decode_codeptr(val):
    """Describe an I_CALLD/I_PUSHC code-pointer value (object-relative)."""
    sv = struct.unpack("<i", struct.pack("<I", val & 0xffffffff))[0]
    if sv < 0:
        return "primary index %d (native, table DAT_0052e5d8)" % (-1 - sv)
    return "routine @ obj+0x%x (object-relative)" % sv


def disassemble(pe, va, count, base_va=None):
    """Disassemble up to `count` pcode instructions starting at VA `va`.

    Returns a list of (va, raw_hex, text) tuples. Stops on I_END/I_ABORT or when
    the VA leaves the mapped image.
    """
    out = []
    cur = va
    for _ in range(count):
        try:
            op = pe.read(cur, 1)[0]
        except ValueError:
            out.append((cur, "", "<unmapped>"))
            break
        if op >= len(OPCODES):
            out.append((cur, "%02x" % op, "DB 0x%02x (opcode >= 139, undefined)" % op))
            break
        name, imm, kind = OPCODES[op]
        if kind == OP_JTAB:
            text, consumed = _decode_jtab(pe, cur + 1)
            raw = pe.read(cur, 1 + consumed).hex(" ")
            out.append((cur, raw, "I_JTAB  ; " + text))
            cur += 1 + consumed
            continue
        operand_bytes = pe.read(cur + 1, imm) if imm > 0 else b""
        raw = (bytes([op]) + operand_bytes).hex(" ")
        note = ""
        if imm == 1:
            note = " imm=0x%02x (%d)" % (operand_bytes[0], operand_bytes[0])
        elif imm == 2:
            v = struct.unpack_from("<H", operand_bytes)[0]
            note = " imm=0x%04x (%d)" % (v, struct.unpack("<h", struct.pack("<H", v))[0])
        elif imm == 4:
            v = struct.unpack_from("<I", operand_bytes)[0]
            if kind == OP_CALLD:
                note = " -> %s" % decode_codeptr(v)
            else:
                note = " imm=0x%08x" % v
        elif imm == 3:  # I_DJNZ: v_1 then a_2
            v = operand_bytes[0]
            a = struct.unpack_from("<h", operand_bytes, 1)[0]
            note = " var=0x%02x target=%+d" % (v, a)
        out.append((cur, raw, "%-9s%s" % (name, note)))
        cur += 1 + imm
        if name in ("I_END", "I_ABORT"):
            break
    return out


def _decode_jtab(pe, va):
    """Decode a jump-table record stream. Returns (text, bytes_consumed)."""
    cur = va
    parts = []
    while True:
        cmd = pe.read(cur, 1)[0]
        if cmd >= len(JT_NAMES):
            parts.append("?cmd%d?" % cmd)
            return " | ".join(parts), cur - va + 1
        cname = JT_NAMES[cmd]
        imm = JT_IMM[cmd]
        if cmd == 0:  # JT_END
            parts.append("JT_END")
            return " | ".join(parts), cur - va + 1
        if cmd == 10:  # JT_TABLE -- framing not decoded here
            parts.append("JT_TABLE(<undecoded>)")
            return " | ".join(parts), cur - va + 1
        if imm is None:
            parts.append(cname + "(<undecoded>)")
            return " | ".join(parts), cur - va + 1
        val = pe.read(cur + 1, imm)
        tgt = struct.unpack_from("<h", pe.read(cur + 1 + imm, 2))[0]
        parts.append("%s val=%s target=%+d" % (cname, val.hex(), tgt))
        cur += 1 + imm + 2


def hexdump(va, buf):
    lines = []
    for i in range(0, len(buf), 16):
        chunk = buf[i:i + 16]
        hexs = " ".join("%02x" % b for b in chunk)
        asc = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        lines.append("0x%08x  %-47s |%s|" % (va + i, hexs, asc))
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# subcommands
# ---------------------------------------------------------------------------

def cmd_va2off(pe, args):
    s, off = pe.va_to_off(args.va)
    print("VA 0x%08x -> section %s, file offset 0x%x (0x%X)"
          % (args.va, s.name, off, off))
    print("  section %s: VA 0x%08x..0x%08x  RawPtr 0x%x  RawSize 0x%x  VSize 0x%x"
          % (s.name, s.va, s.va + s.vsize, s.rawptr, s.rawsize, s.vsize))


def cmd_dump(pe, args):
    buf = pe.read(args.va, args.length)
    print(hexdump(args.va, buf))


def cmd_dis(pe, args):
    for va, raw, text in disassemble(pe, args.va, args.count):
        print("0x%08x  %-20s %s" % (va, raw, text))


def cmd_stub(pe, args):
    STUB_VA = 0x005154f8
    s, off = pe.va_to_off(STUB_VA)
    print("=== message-dispatch stub @ VA 0x%08x (file offset 0x%x, section %s) ==="
          % (STUB_VA, off, s.name))
    buf = pe.read(STUB_VA, 8)
    print(hexdump(STUB_VA, buf))
    print()
    print("disassembly:")
    for va, raw, text in disassemble(pe, STUB_VA, 4):
        print("  0x%08x  %-16s %s" % (va, raw, text))
    print()
    patch_off = pe.va_to_off(0x5154f9)[1]
    static_operand = struct.unpack_from("<I", pe.read(0x5154f9, 4))[0]
    print("The pump (PC_RunEntityMessages, decomp:82361) writes entity+0x60 into the")
    print("I_CALLD operand dword at VA 0x5154f9 (file offset 0x%x) before each" % patch_off)
    print("PC_Interpret(&DAT_005154f8, 0). Statically that dword is 0x%08x (placeholder)."
          % static_operand)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=DEFAULT_EXE, help="path to tnp.exe")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("va2off"); p.add_argument("va", type=lambda x: int(x, 0)); p.set_defaults(fn=cmd_va2off)
    p = sub.add_parser("dump");   p.add_argument("va", type=lambda x: int(x, 0)); p.add_argument("length", type=lambda x: int(x, 0)); p.set_defaults(fn=cmd_dump)
    p = sub.add_parser("dis");    p.add_argument("va", type=lambda x: int(x, 0)); p.add_argument("count", type=int); p.set_defaults(fn=cmd_dis)
    p = sub.add_parser("stub");   p.set_defaults(fn=cmd_stub)

    args = ap.parse_args(argv)
    pe = PE(args.exe)
    args.fn(pe, args)


if __name__ == "__main__":
    main()
