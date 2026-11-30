# Netcode audit (subsystem 9) — independent verification of `analysis/netcode.md`

**Verifier:** independent, read-only. **Target:** `research/bin/tnp_z_extract/tnp.exe`
(sha256 `1b67aba5…b04af92b`, 1,310,208 B), image base `0x400000`.
**Evidence:** read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/`; raw PE bytes and
`objdump` disassembly for anything the decompiler could misrender; **the Huffman coder was
executed** against the real `.text` under Unicorn 2.1.4 (`/tmp/kilo/huff.py`, `tree.py`, `cmp3.py`).
**Rule applied:** a claim is *upheld* only if the evidence supports it as written; a wrong
mechanism is *refuted* even when the conclusion happens to hold.

## 0. Verdict table

| # | Claim (as filed) | Evidence | Verdict |
|--:|---|---|---|
| 1 | `0x445d90`/`0x445f80`/`0x445ee0` = tree-build / encode / decode, one coder | executed all three; 256-entry table at `0x528888` (code `+0`, nbits `+4`) round-trips | **upheld** |
| 2 | `float freq[256]` at `0x513ee0`, real frequencies, built once per process | 256 floats sum **0.99999995**, 247 distinct, min 7.77e-4 / max 0.3460; `NETDP_Init` does `if (DAT_005290ec==0) NET_HuffBuild(&DAT_00513ee0)` (`0x4460e0`) | **upheld** |
| 3 | load-bearing merge tie-break `<=` vs `<` | `fcom/fnstsw` chain at `0x445e0b–0x445e35` is `if (w>=min){if(w<second)…}else{…}`; switching the second test to `<=` changes **12 of 256 codewords** | **upheld in effect; the note's *description* of the rule is wrong** (see §1.4) |
| 4 | step 3: "merged node replaces the **second-smallest's** slot; the **smallest's** slot is zeroed" | `0x445e6e: mov [edx],esi` where `edx=&live[min]`; `0x445e75: mov [eax],0` where `eax=&live[second]` | **refuted (inverted)**; harmless for this table (§1.4) |
| 5 | header byte `0xFF` = stored, else padding-bit count | encoder `0x445f80`, decoder `0x445ee0`; reproduced byte-for-byte | **upheld** |
| 6 | `out[0] = ((outLen+31) & ~7) - bitpos` | disassembly is `((char)outLen + 0x1f) * 8 - bitpos` (`imul`, not `and`) | **refuted (formula); semantics (pad count) upheld** |
| 7 | mask table at `DAT_004efd78` is **MSB-first** `{80,40,…,01}` | 8 bytes at VA `0x4efd78` = `01 02 04 08 10 20 40 80`; no `80 40 20 10 08 04 02 01` sequence exists anywhere in the image; `mov dl,[eax+0x4efd78]` is byte-indexed | **refuted** |
| 8 | "code bits emitted LSB-of-code first, bytes filled MSB-first" = the wire order | net effect is codeword **MSB-first into stream order, packed LSB-first per byte**; the note's model bit-reverses every byte | **refuted** |
| 9 | bit primitives are used *exclusively* by the entropy coder; "the game never uses [a bitstream]" | `NET_BitSet` callers = `NET_Encode` **and `SV_SendEntityUpdates 0x47a0c0`** (512-bit active-entity bitmap); `NET_BitTest` callers = decoder, inlined decode, **and `CL_ActivePulse 0x41b6b0`** | **refuted** |
| 10 | `NET_Decode` is the decoder | correct code, but **0 callers**; the live copy is inlined at `0x446dc0` (identical bit walk, verified) | **upheld, dead-code caveat** |
| 11 | max payload `clamp(protoMax,256,1024)` | `0x446cb0: ClampInt(DAT_005290bc,0x100,0x400)` | **upheld** |
| 12 | `-10` reserve in `NET_SendMsg` | `0x449190: if (max-10U < len) { err; return; }` (unsigned) | **upheld** (actual frame header is **7** B, so 10 is slack, not the header) |
| 13 | size overflow is `Sys_Error`, and every overflow path is fatal | ceiling breach → `FUN_0047f190` = `MessageBoxA("Fatal Error...Shutting down")` → `FUN_004ad930(1)` → `ExitProcess` — **fatal, but not `Sys_Error`**; `FUN_0047f210` (the note's "Sys_Error") only *prints* | **partly upheld** |
| 14 | "every reader guards and calls Sys_Error … fatal, not recoverable" | `MSG_RC 0x42bd30` → `FUN_0042f020` (console print), returns 0 with `cursize=0`; `MSG_WB 0x42b7f0` → `FUN_0047f210` (print), byte silently dropped | **refuted** |
| 15 | 18-slot vtable | `0x5142e0` slots 0–17 then the string `"DirectX 3 required…"`; `0x515030` slots 0–17 then `"demo session"`; every slot offset `+0x00..+0x44` called | **upheld** |
| 16 | slot map (18 names) for DP and VCR | every slot body read; all 18 match | **upheld** |
| 17 | three drivers: DirectPlay, demo/VCR, and a **null** driver | third table is `0x514e98`, followed by `"LOOPBACK"`; `0x449d10` prints `"Loopback\n"`; `FUN_0044aad0` registers it as enumeration entry `"LOOPBACK"` | **refuted — it is a loopback driver**, fully implemented (2×`0x1fa0` queues, events) |
| 18 | IPX exists only as an enumerated DirectPlay provider; no IPX code path | the only `IPX` bytes in the image are a DP provider display name at `0x514380`, selected by GUID `{685BC400-2C9D-CF11-…}` in `0x4464d0`; `DPSPGUID_IPX` | **upheld** (see §3.3) |
| 19 | reliable record `{class, u32 seq, u16 len, payload}` | `0x449190`: `MSG_WB(1)`, `MSG_WL(seq)`, `MSG_WS(len)`, `MSG_WBUF(payload)` | **upheld** |
| 20 | `MM_Malloc("timeoutmes")` resend queue | tag confirmed; but the **drain/retransmit lives in `FUN_004493d0`**, 25-retry cap, drop-player on exhaustion — the note never mentions it | **upheld, materially incomplete** |
| 21 | per-`(from,to)` counters in a 33×33 matrix | `(&DAT_00529110)[(from+to*0x21)*2]`; row = 33×8 B; `FUN_004486a0` zeroes 33 entries per slot; player-table cursor `0x6d4c20..0x6d7350` in `0x130` steps = 33 | **upheld** (33 is real) |
| 22 | entity delta = 32-bit mask + **21** conditional fields | 20 scalar/vector payload sites + 1 four-byte flag group = 21 writer conditionals; the note's own §6.3 table lists **27** mask bits | **upheld with an internal inconsistency** |
| 23 | `0x80000000` precision flag | `| 0x80000020`, `| 0x80000040`, `| 0x80000080`; reader branches on it for all three angles | **upheld** |
| 24 | `0x400000` / `0x800000` narrow-form overflow bits | `| 0x400400` (>255 ⇒ 2×`MSG_WF`), `| 0x800800` (outside [0,1] ⇒ `MSG_WF`) | **upheld** |
| 25 | mask `0x10` and `0x8000` are read but never written | reader consumes them (`0x10` → 3×`MSG_RS` into `baseline[6..8]`; `0x8000` → `MSG_RL` discarded); full writer scan sets 30 distinct bits and never these two; `SV_WriteEntityDelta` is the only producer (1 caller) | **upheld — genuinely dead wire slots** |
| 26 | `0x200` decodes as bit pattern `0x00000001` | reader stores `5.60519e-45` = **`0x00000004`**, and the roll test is `pfVar10[7] & 4` | **refuted** |
| 27 | client→server `0x40–0x4d`, server→client `0x01/0x02/0x21–0x36` | jump tables resolved: SV byte table `0x47ce94` (1..0x4d), CL byte table `0x41accc` (1..0x43) | **upheld** |
| 28 | `0x43` in the CL switch is the `default:` arm | CL table entry for `0x43` → selector 25 → `0x41a06d`, a **distinct empty case**; `default` → `0x41a060` (`MSG_Clear`); `0x42` → `0x41a052` (log, then `MSG_Clear`) | **refuted** |
| 29 | DP system msg `0x3` = data, `0x21` = player added | `0x446dc0`: `0x3` → `SV_RegisterPlayer` (create player); `0x21` falls through doing nothing; `0x5` → player-remove purge; `0x103` → rename | **refuted (0x3 and 0x21 swapped)** |
| 30 | 28 `MSG_*` primitives named, widths correct | all 28 named; widths verified (WB 1, WS 2, WL 4, WF 4, WA 1, WA16 2, WI8 1, WFrac8 1, WRatio8 1, WF16 2, WSTR var, WBUF var; readers inverse) | **upheld** |
| 31 | names CSV: 117 rows, 91 `V` | 117 / 91 / 26 confirmed | **count right, 14 `V` not decisive** (§7) |

**Counts: 18 upheld, 10 refuted, 3 partly upheld** (one verdict per numbered row).

---

## 1. The Huffman coder

### 1.1 Method — the binary was executed, not simulated

A Unicorn i386 instance maps the PE at `0x400000`, stubs the single allocator
`FUN_004ae680(0x10)` with a bump allocator, and calls the real entry points:

* `NET_HuffBuild 0x445d90` with `arg = 0x513ee0`;
* `NET_Encode 0x445f80` / `NET_Decode 0x445ee0` on payloads.

The 256-entry encode table it produced (`0x528888`, 1024 B) was reproduced **exactly** (0/256
mismatches) by an independent Python implementation of the tie-break rule in `/tmp/kilo/tree.py`.
That is the strongest available confirmation short of two live peers.

### 1.2 The frequency table at `0x513ee0` — real, normalised frequencies

File offset `0x112ce0`. `sum = 0.9999999547`, **247 distinct** values (9 duplicated pairs,
all at ≈1e-3), min `0.000776540` (byte 81), max `0.3460314` (byte 0). **Not all-equal** — the
coding is a genuine variable-length code (2…10 bits). Top bytes: 0 (.346, 2 bits), 2 (.046, 4),
45 (.0374, 5), 67 (.0339, 5), 1 (.0328, 5), 14 (.0250, 5), 16 (.0230, 5), 3 (.0218, 5),
68 (.0204, 5), 4 (.0169, 6).

Full dump (byte index → 8 values per row):

| b | f[b] … f[b+7] |
|--:|---|
|   0 | 0.346031 | 0.032846 | 0.046024 | 0.021759 | 0.016903 | 0.005375 | 0.002586 | 0.001310 |
|   8 | 0.002091 | 0.002284 | 0.001584 | 0.001239 | 0.001261 | 0.001146 | 0.024985 | 0.004776 |
|  16 | 0.023024 | 0.001580 | 0.001051 | 0.002867 | 0.001261 | 0.001474 | 0.002599 | 0.001029 |
|  24 | 0.001573 | 0.001079 | 0.001074 | 0.001000 | 0.001002 | 0.001093 | 0.001035 | 0.001497 |
|  32 | 0.006848 | 0.002206 | 0.000980 | 0.000985 | 0.001054 | 0.001187 | 0.001283 | 0.002700 |
|  40 | 0.002634 | 0.011845 | 0.000937 | 0.000980 | 0.000984 | 0.037361 | 0.000979 | 0.000950 |
|  48 | 0.000973 | 0.000980 | 0.001084 | 0.001055 | 0.000945 | 0.000915 | 0.012998 | 0.001451 |
|  56 | 0.001992 | 0.001730 | 0.008740 | 0.001343 | 0.001178 | 0.001253 | 0.001235 | 0.001761 |
|  64 | 0.005097 | 0.007666 | 0.011988 | 0.033896 | 0.020417 | 0.001446 | 0.002964 | 0.000901 |
|  72 | 0.000908 | 0.001187 | 0.000924 | 0.000917 | 0.001180 | 0.000853 | 0.001442 | 0.000850 |
|  80 | 0.001196 | 0.000777 | 0.000827 | 0.000859 | 0.000823 | 0.000815 | 0.000874 | 0.001023 |
|  88 | 0.002652 | 0.000953 | 0.000943 | 0.000810 | 0.000848 | 0.000839 | 0.000818 | 0.000795 |
|  96 | 0.000895 | 0.000821 | 0.000824 | 0.000961 | 0.001032 | 0.000912 | 0.000821 | 0.000809 |
| 104 | 0.000853 | 0.000883 | 0.000826 | 0.000866 | 0.000950 | 0.000835 | 0.000887 | 0.000924 |
| 112 | 0.000901 | 0.000974 | 0.000880 | 0.001011 | 0.000862 | 0.001037 | 0.000888 | 0.000929 |
| 120 | 0.000919 | 0.000894 | 0.000839 | 0.000907 | 0.000877 | 0.001634 | 0.000892 | 0.001440 |
| 128 | 0.007198 | 0.001768 | 0.004795 | 0.001130 | 0.002157 | 0.000893 | 0.000999 | 0.000942 |
| 136 | 0.001159 | 0.000883 | 0.000951 | 0.000989 | 0.001057 | 0.000982 | 0.006573 | 0.001579 |
| 144 | 0.001430 | 0.001049 | 0.001043 | 0.000896 | 0.000965 | 0.000966 | 0.000925 | 0.000907 |
| 152 | 0.000942 | 0.000981 | 0.000938 | 0.000904 | 0.001001 | 0.001109 | 0.001001 | 0.000931 |
| 160 | 0.001184 | 0.000876 | 0.000898 | 0.000928 | 0.000918 | 0.000902 | 0.000956 | 0.001169 |
| 168 | 0.001103 | 0.000869 | 0.000906 | 0.000856 | 0.000993 | 0.000931 | 0.000913 | 0.000894 |
| 176 | 0.002944 | 0.000884 | 0.001070 | 0.000947 | 0.001137 | 0.000914 | 0.000932 | 0.000866 |
| 184 | 0.000913 | 0.000879 | 0.000869 | 0.000841 | 0.000886 | 0.001016 | 0.001283 | 0.001010 |
| 192 | 0.001509 | 0.001831 | 0.006121 | 0.015380 | 0.006354 | 0.000859 | 0.000844 | 0.000902 |
| 200 | 0.004371 | 0.001077 | 0.000966 | 0.001026 | 0.003226 | 0.001087 | 0.001026 | 0.001116 |
| 208 | 0.001008 | 0.000930 | 0.000954 | 0.000991 | 0.001254 | 0.001405 | 0.001032 | 0.000953 |
| 216 | 0.000946 | 0.000926 | 0.000924 | 0.000871 | 0.000948 | 0.001300 | 0.000969 | 0.001064 |
| 224 | 0.001715 | 0.001026 | 0.001139 | 0.001044 | 0.001089 | 0.001069 | 0.001184 | 0.001148 |
| 232 | 0.001113 | 0.001002 | 0.001109 | 0.001077 | 0.002220 | 0.001035 | 0.000992 | 0.000921 |
| 240 | 0.001053 | 0.000988 | 0.001057 | 0.001007 | 0.000969 | 0.001312 | 0.001070 | 0.000980 |
| 248 | 0.001174 | 0.001059 | 0.002269 | 0.001740 | 0.002619 | 0.002230 | 0.002532 | 0.003702 |

### 1.3 The tree

Built by the binary, walked out of memory: 256 leaves, max depth 10, **Kraft sum exactly 1.0**
(complete prefix code). Length histogram: 2×1, 4×1, 5×7, 6×5, 7×11, 8×13, 9×42, 10×176.
Lengths are monotone in frequency, as they must be. Code lengths per byte:

| b | nbits[b] … nbits[b+7] |
|--:|---|
|   0 | 2 | 5 | 4 | 5 | 6 | 7 | 8 | 9 |
|   8 | 9 | 9 | 9 | 9 | 9 | 10 | 5 | 7 |
|  16 | 5 | 9 | 10 | 8 | 9 | 9 | 8 | 10 |
|  24 | 9 | 10 | 10 | 10 | 10 | 10 | 10 | 9 |
|  32 | 7 | 9 | 10 | 10 | 10 | 10 | 9 | 8 |
|  40 | 8 | 6 | 10 | 10 | 10 | 5 | 10 | 10 |
|  48 | 10 | 10 | 10 | 10 | 10 | 10 | 6 | 9 |
|  56 | 9 | 9 | 7 | 9 | 10 | 9 | 9 | 9 |
|  64 | 7 | 7 | 6 | 5 | 5 | 9 | 8 | 10 |
|  72 | 10 | 9 | 10 | 10 | 10 | 10 | 9 | 10 |
|  80 | 9 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
|  88 | 8 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
|  96 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 104 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 112 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 120 | 10 | 10 | 10 | 10 | 10 | 9 | 10 | 9 |
| 128 | 7 | 9 | 7 | 10 | 9 | 10 | 10 | 10 |
| 136 | 10 | 10 | 10 | 10 | 10 | 10 | 7 | 9 |
| 144 | 9 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 152 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 160 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 168 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 176 | 8 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 184 | 10 | 10 | 10 | 10 | 10 | 10 | 9 | 10 |
| 192 | 9 | 9 | 7 | 6 | 7 | 10 | 10 | 10 |
| 200 | 8 | 10 | 10 | 10 | 8 | 10 | 10 | 10 |
| 208 | 10 | 10 | 10 | 10 | 9 | 9 | 10 | 10 |
| 216 | 10 | 10 | 10 | 10 | 10 | 9 | 10 | 10 |
| 224 | 9 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 232 | 10 | 10 | 10 | 10 | 9 | 10 | 10 | 10 |
| 240 | 10 | 10 | 10 | 10 | 10 | 9 | 10 | 10 |
| 248 | 10 | 10 | 9 | 9 | 8 | 9 | 8 | 8 |

Codewords (`code`/`nbits`), first 64 entries:

| b | code/nbits |
|--:|---|
|   0 | 0x00000/2 | 0x0000d/5 | 0x0000c/4 | 0x0001b/5 | 0x00018/6 | 0x00071/7 | 0x000eb/8 | 0x001d2/9 |
|   8 | 0x000af/9 | 0x00095/9 | 0x0014c/9 | 0x001f4/9 | 0x001f0/9 | 0x00129/10 | 0x00015/5 | 0x0007f/7 |
|  16 | 0x0001a/5 | 0x0014d/9 | 0x0015c/10 | 0x000e0/8 | 0x001f1/9 | 0x00167/9 | 0x000ea/8 | 0x00197/10 |
|  24 | 0x0014f/9 | 0x0014e/10 | 0x00151/10 | 0x001c5/10 | 0x001c1/10 | 0x00148/10 | 0x00194/10 | 0x00166/9 |
|  32 | 0x0004b/7 | 0x0009d/9 | 0x001d3/10 | 0x001ce/10 | 0x0015a/10 | 0x00120/10 | 0x001d8/9 | 0x000e4/8 |
|  40 | 0x000e7/8 | 0x0002e/6 | 0x00206/10 | 0x001d2/10 | 0x001cf/10 | 0x00008/5 | 0x001d6/10 | 0x001fd/10 |
|  48 | 0x001d8/10 | 0x001d5/10 | 0x0014b/10 | 0x00159/10 | 0x00201/10 | 0x0021c/10 | 0x00028/6 | 0x0017c/9 |
|  56 | 0x000e4/9 | 0x00127/9 | 0x00028/7 | 0x001ca/9 | 0x00124/10 | 0x001f3/9 | 0x001f5/9 | 0x00121/9 |

### 1.4 Tie-break: load-bearing, but the note describes it wrongly

Disassembly `0x445de6–0x445e43`, per live node, with `min`/`second` weights and indices:

```
fcom  [edx+0xc]            ; compare min_weight with w
test  ah,0x41 ; jne  …     ; C0|C3 set  ⇒  min_weight <= w   (i.e. w >= min)
  ; w >= min:  fcomp [second]; test ah,0x1; je skip
  ;             if (w < second) { second = w; second_idx = i; }
  ; w <  min:  second_idx = min_idx; second = min; min_idx = i; min = w;
```

So on equal weights the **lower index stays `min` and the later index becomes `second`**.
The note says "the lower index is kept as the *second smallest* and the earlier-seen node
becomes the smallest" — self-contradictory (earlier-seen *is* the lower index), and its step 3
gets the merge slot backwards (see verdict 4). Both errors are **not observable for this table**:
rebuilding with "merged node keeps the second-smallest slot" yields the identical 256-entry table.

What *is* observable: replacing the second test `w < second` with `w <= second` changes **12
codewords** (bytes 89, 100, 107, 149, 169, 183, 186, 201, 202, 214, 215, 235), all with
unchanged lengths. A peer with the wrong tie-break therefore decodes a *different symbol* whenever one of
those 12 codes appears — silent corruption. **The note's §9 hazard 3 is correct in substance.**

### 1.5 Wire bit order — refuted, and this is the port-breaking error

`NET_BitSet 0x42c280` indexes `DAT_004efd78` **byte-wise** (`mov dl,[eax+0x4efd78]`, `eax = bitpos & 7`).
Those 8 bytes are `01 02 04 08 10 20 40 80` — **LSB-first**. There is no MSB-first table in the image.

Encoder `0x445f80` places code bit `i` at bit position `pos + n-1-i` (`i = 0` is the codeword LSB,
`pos+n-1` the highest position). Combined with an LSB-first mask the net effect is:

> each codeword is written **MSB → LSB into ascending stream order**, and stream bit *j* lands in
> bit `(j & 7)` of byte `j >> 3`.

The note's model (MSB-first mask) puts stream bit *j* in bit `7-(j&7)` — i.e. **every byte is
bit-reversed**. A port built from §3.3 as written emits bytes that the original cannot decode.

Verified end-to-end: encoding `01`×100 gives `04 d6 5a 6b ad b5 d6 5a` from the binary, and
my Python implementation (LSB-first packing) gives the same first 8 bytes; over 60 payloads
(14 stored / 46 compressed) there are **zero** non-padding mismatches.

### 1.6 Header byte

`in[0] == 0xFF` ⇒ stored (raw copy of `inLen-1` bytes). Otherwise `in[0]` = number of padding bits
`= ceil(bitpos/8)*8 - bitpos ∈ 0..7`, and `totalBits = inLen*8 - in[0] - 8`. Unambiguous. **Upheld.**

Stored fallback trigger is `(inLen + 1) <= outLen` — i.e. it stores whenever the packed form would
not be strictly shorter. Confirmed by the executed encoder.

### 1.7 The encoder does not clear the padding bits

19 of 60 test packets differ from a canonical encoder **only in the pad bits of the final byte**:
the encoder sets/clears only real code bits, so the tail of the last byte keeps whatever was in the
caller's 2048-byte stack buffer (`local_800`, `0x446cf0`). Decoding is unaffected (pad bits are
excluded arithmetically), but a port must not assume zero padding and must not compare wire bytes
naively.

### 1.8 The live decoder is the inlined copy

`NET_Decode 0x445ee0` has **0 callers**. `NETDP_Receive 0x446dc0` contains a byte-identical inlined
walk (`in[0]!=0xFF`, same `inLen*8 - in[0] - 8`, same `node->left == 0` leaf test). The note implies
the standalone function is live; it is not. A port must reproduce the inlined form (there is nothing
to call).

`NET_Encode`'s only caller is `NETDP_Send 0x446cf0` (2048-byte stack buffer, confirmed).

---

## 2. Message-size ceiling

* **Clamp** `NETDP_GetMaxMessageSize 0x446cb0` = `ClampInt(DAT_005290bc, 0x100, 0x400)`. Bounds
  exact. VCR slot 6 returns `0x800`. **Upheld.**
* **Reserve**: `0x449190` computes the driver max via `(**(code**)(vtbl+0x18))()` then
  `if (max - 10U < len)`. Unsigned, so a driver reporting `<10` silently bypasses the check.
  **Upheld.** Note that the added reliable header is `1+4+2 = 7` bytes, so `-10` is a 3-byte margin,
  not "10 bytes for reliable framing" as §5 implies.
* **Fatality**: the ceiling breach calls `FUN_0047f190`, whose body is
  `MessageBoxA(…,"Fatal Error...Shutting down")` → `FUN_004ad930(1)` → `FUN_004ad990` →
  **`ExitProcess(1)`**. So a too-long message *does* abort the process. **Upheld in effect.**
* **But**: the note calls `FUN_0047f210` "`Sys_Error`". It is not — it formats and writes to
  console/debug/file and returns. There is **no `Sys_Error` string in the image**. Every
  `MSG_W*`/`MSG_R*` buffer guard uses the *non-fatal* sinks (`FUN_0047f210` / `FUN_0042f020`), so
  buffer overflow drops the value and buffer under-read returns 0 — **truncation, not aborting**.
  This inverts the note's §1.1/§9 hazard 1 and the port guidance attached to it.
* **No fragmentation.** Slot 6 is consulted only in `NET_SendMsg`; the per-client entity loop breaks
  on a bandwidth budget (`fVar5*fVar3 <= bytes_sent_so_far`), not on size. A busy frame can and will
  hit the abort. **Upheld.**

---

## 3. Transport

### 3.1 18 slots — confirmed

`0x5142e0` (DP) and `0x515030` (VCR) are each exactly 18 dwords of `.text` pointers, immediately
followed by a string (`"DirectX 3 required for network play\n"` / `"demo session"`). Every slot body
was read; the note's slot map is correct for all 18 on both drivers, including
`+0x68`/`+0x64` `IDirectPlay::Send/Receive`, `CanSend = DAT_005290b8 & 0x40`,
`IsConnected = DAT_00529090 != 0`, max-size clamp, `clamp(cvar,10,5000)+50`, `"demo session"`,
`2048`, `1000`, and `"VCR can't create a server player"`.

### 3.2 The third driver is **loopback**, not null

`0x514e98` — another complete 18-slot table, followed by the string `"LOOPBACK"`.
`FUN_0044aad0` appends it to the protocol enumeration as entry `"LOOPBACK"` with that vtable;
`FUN_00449d10` prints `"Driver: Loopback\n"` when it is active; `FUN_0044ab40` tests for it by
identity. Slot 2 (`0x44ad20`) queues the datagram into one of two `0x1fa0`-byte buffers
(`0x6d7370` / `0x6d7380`) and signals an event; unknown addresses print
`"Unknown loopback address: %u\n"` (non-fatal). This matters for the port: it is not a no-op, it is
the two-local-player path and it is *selectable by name*, so a port that omits it loses local
multiplayer and protocol enumeration index parity.

### 3.3 IPX

Exactly one `IPX` string in the image (`0x514380`), inside the DP provider display-name table
(`Play over MPath / Direct Connect / Modem / TCP/IP / IPX`); it is selected by the well-known
`DPSPGUID_IPX` GUID `{685BC400-2C9D-CF11-A5C8-00AA0064B7B7}` in `FUN_004464d0`
(alongside `DPSPGUID_MODEM`, `DPSPGUID_SERIAL`, `DPSPGUID_MPATH`, `DPSPGUID_TCPIP`). No `AF_IPX`,
no `SPX`, no `NWLink`. **The claim is upheld: a port needs one new vtable, and no IPX code.**

One correction to the note's supporting sentence: the image also imports 13 `WSOCK32` ordinals
(2,3,6,8,9,10,11,20,23,52,57,115,116 — `bind`/`closesocket`/`getsockname`/`htonl`/
`htons`/`inet_addr`/`inet_ntoa`/`listen`/`recv`/`send`/`setsockopt`/`WSAStartup`/`WSACleanup` on the
standard wsock32 ordinal table; no `connect`/`accept`/`socket` is imported). They are used **only** by the
*Red Orb Zone* lobby client (`FUN_0044c640`, `"TNPClass"`/`"Take No Prisoners"`, plus its
`FUN_004abec4`/`FUN_004abff7` helper library) — a separate online-lobby dependency the note does not
mention. It is not an in-game transport and there is no IPX socket code in it.

---

## 4. Reliability layer

* Record layout `{u8 class=1, u32 seq, u16 len, payload}` — confirmed at `0x449190` and again in the
  retransmit path. `len` is truncated with `& 0xffff` before framing.
* **Queue**: `MM_Malloc(len,"timeoutmes")` copy + 8-dword record
  `{float expiry, float pad, int from, int to, int seq, void* copy, uint len, …}` inserted into a
  single **global splay tree** ordered by expiry (`FUN_0044c010` → `FUN_0044c050` → `FUN_0044c1c0`,
  sentinel `DAT_0052b40c`). It is *not* keyed by `(from,to)`; only the sequence counter is.
* **Drain (missing from the note)**: `FUN_004493d0` — which the CSV calls "`NET_FrameMark`, a
  frame/timing marker" — is the network tick. It pumps `Receive` on two event handles
  (server `0x529108`, client `0x52910c`, max 64 messages each), then pops every record with
  `expiry <= now`, retransmits the frame, refreshes `expiry += timeout_seconds` and increments a
  retry count, and re-inserts. At **25 retries** (`uStack_34 < 0x19`) it `MM_Free`s the copy, zeroes
  that player's 33-entry sequence row and **drops the player** (then purges their queued records).
  That is the real disconnect-on-timeout, and a port must reproduce 25 and the purge.
* **33**: `DAT_00529110` matrix, element `(from + to*0x21)*8`; per-slot row = 33 × 8 B cleared by
  `FUN_004486a0`; the player-table scan runs cursor `0x6d4c20` → `0x6d7350` in `0x130` steps
  (`0x2730/0x130`), i.e. records `0x6d4c00 + k*0x130`, k = 0..32 — **33 slots**. Real constant. Note the 8-byte entry: the second dword is cleared but never read anywhere in the image.
* `NET_SendMsg` ordering: the from==to suppression is nested inside `if (DAT_0052b340 != 0)`
  (session open); driver-reliable is tried **only** on the reliable path; the class byte is written
  by the *caller*, and the receive side passes it out of band to the VCR recorder
  (`FUN_00477120` writes `{double time; u8 class; u8 payload[len]}`).
* `NET_Broadcast` skips `+0x04==0 || +0x20!=0` (active and not in-game); `NET_SendToLocal` takes the
  first slot with `+0x00!=0 && +0x20!=0`; `NET_SendGroup` tests `+0x00!=0` (is-local) for every slot.
  All three send to `+0x10` (player id). The note's §5 record map and the CSV descriptions are correct.

---

## 5. Entity delta — field-by-field and the asymmetry ruling

`SV_WriteEntityDelta 0x47abb0` (1977 B, 1 caller) and `CL_ReadEntityDelta 0x41b8d0` (1699 B, 1
caller) confirmed. **Wire order matches** between the two for every live field:
flag bytes → origin → yaw → pitch → roll → model → radius/height → `+0xe4` → scale → frame →
`+0x14c` → `+0x150` → 5 floats → `+0x18c` → `+0x1b8`.

| mask | actor | writer encoding | reader | verdict |
|---|---|---|---|---|
| `0x00000001` | — | none; set on the early-out | zeroes 0xb0 record, defaults (2,2 / 0.5 / 1,1 / `+0x62=-1`) | upheld |
| `0x01000000..0x08000000` | `+0x11c` bytes 0..3 | `MSG_WB` per changed byte | `MSG_RC` | upheld |
| `0x2/0x4/0x8` | `+0x68/6c/70` | `MSG_WF` | `MSG_RF` | upheld |
| `0x10` | — | **never written** | 3 × `MSG_RS` → `baseline[6..8]` | **dead, confirmed** |
| `0x20/0x40/0x80` | `+0xac/a8/a4` | `MSG_WA` or `MSG_WA16` (+`0x80000000`) | `MSG_RA`/`MSG_RA16` | upheld |
| `0x100` | `+0x08` int16 | `MSG_WS` | `MSG_RS` | upheld |
| `0x400` | `+0xdc/+0xe0` | 2 × `MSG_WI8`, or 2 × `MSG_WF` with `0x400000` | inverse | upheld |
| `0x800` | `+0xe4` | `MSG_WFrac8`, or `MSG_WF` with `0x800000` | inverse | upheld |
| `0x1000` | `+0x124/+0x128` | 2 × `MSG_WF16` | `MSG_RF16` | upheld |
| `0x2000` | `+0x130`/`+0x170` | 1 byte `(sub<<3)|(frame&7)` | byte | upheld |
| `0x4000` | `+0x14c` | `MSG_WRatio8(f,16)` | read then **rounded back** into the field | upheld |
| `0x200000` | `+0x150` | `MSG_WL` | `MSG_RL` | upheld |
| `0x10000..0x100000` | `+0x178..+0x188` | 5 × `MSG_WF` | `MSG_RF` | upheld |
| `0x40000000` | `+0x18c` | `MSG_WS((short)round(actor+0x18c))` | `MSG_RS` → int16 | upheld |
| `0x20000000` | `+0x1b8` | `MSG_WS` | `MSG_RS` | upheld |
| `0x200` | — | ownership marker, no payload | stores `0x00000004` bits | **bit value refuted** |
| `0x80000000` | — | precision, no payload | selects RA16 | upheld |
| `0x8000` | — | **never written** | `MSG_RL` discarded | **dead, confirmed** |

### 5.1 Adjudication of the asymmetries (the brief's key question)

Both dead bits are **genuinely dead**, not a search failure:

1. `SV_WriteEntityDelta` is the **only** producer of an entity mask (`*param_5 = uVar17` appears at
   exactly two sites in the whole image; the message builder copies it verbatim with
   `MSG_WL(sb, auStack_60[0])`).
2. A full read of the writer enumerates **30 distinct bits** it can set: `1, 2, 4, 8, 0x20, 0x40,
   0x80, 0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x4000, 0x10000..0x100000, 0x200000,
   0x400000, 0x800000, 0x1000000..0x8000000, 0x20000000, 0x40000000, 0x80000000`. `0x10` and
   `0x8000` are absent.
3. They are not aliased: `0x10` and `0x8000` are tested only by mask on the reader.
4. Therefore a hand-built or foreign peer that sets them desynchronises the stream; a port must
   **keep the reader arms** (they are reachable wire states) but must never emit them.

The reader's `0x80` roll asymmetry is real but the note's condition is inverted: the bytes are
*consumed and discarded* only when `(pfVar10[7]&4) != 0 && _DAT_006e8f8c != 0 &&
_DAT_006e8dcc == 0 && !bVar11`; the player-table write to `player+0x40` happens in the *apply*
branch and is gated on `bVar11 && (flags & 0x4000000) && (pfVar10[7]&4)`.

### 5.2 Other delta corrections

* The `0x2d` header byte is **not a "6-bit sequence"**: it is `(low8(seconds) << 2) | flags`,
  built from `round(FUN_004aeb1a())`, and the reader compares it against a 32-second window with
  `+64` rollover. Flags are actor bits `0x200` (bit 0) and `0x400` (bit 1), not "is my own entity"
  plus a mystery.
* `0x200` payload semantics: `pfVar10[7] = 5.60519e-45` = bits `0x00000004`, not `0x00000001`.
* `0x2000` frame source: `DAT_006c18cc == 0 ? actor[+0x130] : (u8)round(DAT_006c18cc)`. The
  non-zero branch uses **the cvar's own value**, not `realtime` (disassembly `0x47b0fe: fld [0x6c18cc]`).
* `baseline[0x19]` is stamped from `DAT_006bc64c`, not from `realtime`.
* The writer's `param_1` is **not the player record**: it is `*(void**)(player+0x120)`. The
  `+0x90/+0x94/+0x9c` "own entity / roll" fields belong to that per-client context block, not to the
  0x130-byte player slot.
* Buffers: `0x6da430` and `0x6da440` are **two** entity streams (split on the writer's return:
  `0` vs `1` field changed); `0x6da450` is the per-entity delta scratch **and** the retransmit frame
  buffer; `0x6d8c40` is the receive scratch; `0x6d73a0` is `NET_SendMsg`'s frame buffer.
* "21 conditional fields" counts the four flag bytes as one; the note's own §6.3 table has 27 rows.
  State it as 20 payload sites + 1 flag group, or fix the table.

---

## 6. Message taxonomy

Jump tables resolved from the binary (not from Ghidra's labels):

* **Server→client** (`CL_HandleMsgs 0x419f80`): `eax = type-1; cmp eax,0x42; ja default`; byte
  table `0x41accc` (67 entries) → dword table `0x41ac60`. Distinct targets for
  `0x01, 0x02, 0x21..0x36, 0x42, 0x43`; every other value → `0x41a060` (`MSG_Clear` only).
* **Client→server** (`SV_HandleMsgs 0x47c510`): `eax = type-1; cmp eax,0x4c; ja default`; byte
  table `0x47ce94` (77 entries). Distinct targets for `0x01, 0x02, 0x40..0x4d`; all else →
  `0x47cde4` (`"SV: Unknown message type"` + dump + clear).
* **`0x43` is a real case, not `default`.** CL table entry `0x43` → selector 25 → `0x41a06d`,
  which is the instruction *after* `MSG_Clear` — an empty arm that does **not** clear the buffer.
  `0x42` → selector 24 → `0x41a052` (logs `CL: JOINREQ message from %u`) then falls into
  `MSG_Clear`. `default` → selector 26 → `0x41a060`. Three distinct targets; the note's ruling is
  wrong.
* The note's enumeration is otherwise complete: no missed live cases, and the `0x03..0x20`,
  `0x37..0x41` holes really do fall to `default`.
* `0x40` in the SV switch has its own handler (`0x47cdce`) and no log string — the note's §10.2 is
  right.
* The "leaveover bytes" error arm is `FUN_0042f020`, **not** `Sys_Error`.

---

## 7. Names audit — 91 filed `V`, **77 hold**

117 rows / 91 `V` / 26 `G` — counts confirmed. Every row was checked against its body, its callers
and its own string literals.

**Anchor inventory for the `V` rows**

Of the 91 filed `V`:

| anchor class | rows |
|---|--:|
| a literal that **is the engine's own name** for that function (`MSG_WS:` … `MSG_RA:` ×12, `CL: HandleMsgs`, `SV: HandleMsgs`) | 14 |
| a unique literal identifying the specific job but not a symbol name (`"demo session"`, the DPERR table, the `netgame_NoAllow*`/`NO*` cvar names) | 3 |
| decisive structural identity only (executed coder, vtable slot + body, exact inverse pair, unique predicate) | 60 |
| **only** the dispatcher's `"CL:/SV: <NAME> message from %u"` string, which lives in *another* function | 11 |
| role contradicted by the body | 3 |
| **= 91** | |

**Demoted `V` → `G` (14), so honest `V` = 77**

*Role is wrong:*
1. `00416f60 CL_EntityNotVisible` — body is the generic "zero 0x2c floats, set defaults 2/2/0.5/1/1/`+0x62=-1`"
   record reset, byte-identical to the CL `mask&1` branch. **4 callers** (`0x47a0c0`, `0x47abb0`,
   `0x47bee0`, `0x47c030`) — not 1 — including the JOIN path and the active-bitmap sweep. The `CL_`
   prefix is wrong for a server-side call. Propose `SV_ResetEntityBaseline`.
2. `00417e60 CL_EndTransition` — the non-zero path resolves names in a 0x44-stride table
   (`0x518410..0x518c08`), starts a session (`FUN_0044cba0(…,0x3b6)`), sets up handlers and copies
   map identifiers; only the `param==0` branch resembles a transition cancel. Name unsupported.
3. `0047de10 SV_GetNetgameCvar` — **11 callers across renderer, scripting and net**; it stores four
   integer args as floats (`fild`×4) then evaluates a *named* cvar and returns `round()`. Not
   SV-specific. Propose `KV_EvalCvar`.

*Anchor failure (role consistent, but the ONLY evidence is a string owned by the dispatcher):*
4. `0041ad90 CL_PlayerName` · 5. `0047cfe0 SV_PlayerName` · 6. `0041b0f0 CL_Score` — all three share
   one inlined helper string `"node %d not found, adding\n"`, which names none of them.
7. `0041b220 CL_StatInfo` (unique `"blackandwhite 0/1"`, but it does not name the function)
8. `0041b1e0 CL_StatDown` · 9. `0041aef0 CL_StartSound` · 10. `0041afb0 CL_StopSound`
11. `0041ae80 CL_Pause` · 12. `0041b6b0 CL_ActivePulse` · 13. `0047cf50 SV_RemoteCommand`
14. `0041b750 CL_EntityUpdateMsg`

These are *semantically plausible* (the arm each is the sole callee of is named by the string, and
the bodies are consistent) but the identifier rests on a string inside `CL_/SV_HandleMsgs`. Under the
standard applied to the renderer audit they are `G`.

**Kept `V` with a note (not demoted — the role is decisive on its own):**
`SV_WriteEntityDelta`, `CL_ReadEntityDelta`, `SV_SendEntityUpdates`, `CL_InterpReset`,
`CL_InterpUpdate`, `SV_PlayerCount`, `NET_Broadcast`, `NET_SendToLocal`, `NET_SendGroup`,
`NET_ResendInsert`, `SV_RegisterPlayer`, `SV_CheckModeAllowed`, the whole `NETDP_*`/`NETVCR_*`
slot set, `NET_Huff*`, `NET_Encode`, `NET_Decode` (dead but correct), `NET_BitSet/BitTest`,
`ClampInt`, `NET_SelectProtocol*`.

**Already `G`, but the name is refuted (fix the row):**
* `0042c200 MSG_Discard` — it is a **buffer dump printer** (`" %02X"` / `" %c "` over all `cursize`
  bytes). It does not discard; the *caller* clears the buffer.
* `0042c160 MSG_unused_1`, `0042c1a0 MSG_unused_2` — two more dump variants (hex-only /
  hex+ascii), **not message readers**. Both have 0 callers.
* `004493d0 NET_FrameMark` — it is `NET_Frame`/`NET_Update`: receive pump + resend timer +
  disconnect-on-25-timeouts.

**MSG primitives (28 named, widths verified).** Widths all check out against the code:
WB 1, WS 2 (unaligned `u16` store), WL 4, WF 4 (raw bits), WSTR `strlen+1`, WBUF var,
WA 1 (`round((a+π)·40.58451)`, constants `-π` @`0x4e46e8`, `40.58451` @`0x4e46ec`), WA16 2,
WI8 1, WFrac8 1, WRatio8 1, WF16 2, and every reader the exact algebraic inverse
(`MSG_RA` = `b·0.024639944 − π` = `2π/255`). Caveats:
* Only **12 of 27** `V` MSG rows carry their own literal name. Six write-side rows
  (`MSG_WB`, `MSG_WA16`, `MSG_WI8`, `MSG_WFrac8`, `MSG_WRatio8`, `MSG_WF16`) all print
  **`"MSG_WC: Buffer Overflow"`** — the engine's own name for the 1-byte writer is **`MSG_WC`**;
  `MSG_WB` is Quake convention. Six read-side rows (`MSG_RSTR`, `MSG_RA16`, `MSG_RI8`, `MSG_RFrac8`,
  `MSG_RRatio8`, `MSG_RF16`) print `MSG_RC`/`MSG_RS`. Rename `MSG_WB` → `MSG_WC` (keep `MSG_WB` as
  an alias) so the CSV does not contradict the binary.
* **`trunc` is wrong.** Every narrow conversion goes through `FUN_0043e510`, which is a bare
  `fistp qword` (`0x43e510: df 3d 4c 0f 4f 00`) — the x87 round-to-**nearest** mode is in force
  here (the 24-bit/chop bracket is local to `FUN_00486670`). So `MSG_WA`, `MSG_WA16`, `MSG_WI8`,
  `MSG_WFrac8`, `MSG_WRatio8`, `MSG_WF16` and the delta's `0x14c`/`0x18c`/`0x2000` paths all
  **round**, not truncate. Half of all inputs with a fraction ≥ .5 land one unit higher than the
  note's formulas predict.

---

## 8. Prioritised corrections

1. **Fix the wire bit order (§3.3, §3.5.4).** `DAT_004efd78` is `{01,02,04,08,10,20,40,80}`
   (LSB-first). Stream order is codeword MSB-first, packed LSB-first. The note's MSB-first mask
   bit-reverses every byte; a port built on it cannot interoperate. *(P0 — the single most
   port-breaking error in the note.)*
2. **Record the frequency table and the 256-entry code table** (they are in §1.2/§1.3 here) and
   state that the code lengths are 2..10 bits, Kraft = 1, and that the encoder **rounds** and does
   not clear pad bits. *(P0)*
3. **Fix the fatal/non-fatal taxonomy.** `FUN_0047f190` = fatal (`MessageBoxA` + `ExitProcess`);
   `FUN_0047f210` = print-only; `FUN_0042f020` = console print. Consequently the `max-10` ceiling is
   a hard abort, but **all `MSG_W*`/`MSG_R*` buffer guards truncate silently**. Delete the claim that
   "every overflow path is fatal". *(P0)*
4. **Add the retransmit loop and the 25-retry disconnect** (§4). `FUN_004493d0` is the network
   tick, not a "frame mark"; the resend tree is drained there, `expiry += timeout`, and 25 failures
   drop the player and purge its queue. Without this the reliability layer looks unsendable. *(P0)*
5. **Correct the `0x2d` header**: it is a seconds timestamp `(sec&0x3f)<<2 | flags`, not a 6-bit
   sequence; flags are actor bits 0x200/0x400. *(P1)*
6. **Downgrade `0x43`**: it is a distinct empty case in the CL jump table, not the `default` arm
   (which is a third, separate target). *(P1)*
7. **Swap the DP system-message rows**: `0x3` = create-player → `SV_RegisterPlayer`;
   `0x21` = ignored; `0x5` = destroy-player purge; `0x103` = rename. Data messages are identified by
   the data-present path, not by a system id. *(P1)*
8. **Rename the third driver** "loopback" (not null) and document its 18 slots, its `0x1fa0`
   queues and that it is registered as the enumerated provider `"LOOPBACK"`. *(P1)*
9. **Correct the delta table**: `0x200` → bits `0x00000004`; `0x2000` non-zero branch uses the cvar
   value; `baseline[0x19]` = `DAT_006bc64c`; writer `param_1` = `*(void**)(player+0x120)`; two entity
   streams (`0x6da430`/`0x6da440`); 20 payload sites + 1 flag group. *(P1)*
10. **Delete "trunc"** everywhere and say round-to-nearest (see §7). *(P1)*
11. **`MSG_WB` → `MSG_WC`** to match the engine's own diagnostic; note that 6+6 narrow MSG rows carry
    only a shared family string. *(P2)*
12. **`NET_Decode` is dead code**; the live decoder is the inline copy in `0x446dc0`. *(P2)*
13. **`NET_BitSet`/`NET_BitTest` are used outside the coder** (`0x47a0c0` builds a 512-bit active
    bitmap; `0x41b6b0` tests it). Delete "the game never uses a bitstream". *(P2)*
14. **`MSG_Discard` / `MSG_unused_1/2` are dump printers**, not discard/readers. *(P2)*
15. **Names**: apply the 14 demotions in §7 and fix the 4 wrong `G` names. *(P2)*
16. Optional: mention the Red Orb Zone lobby client (13 `WSOCK32` ordinals) as a portability item that
    is not part of the transport abstraction.

---

### Artifacts

`/tmp/kilo/huff.py` (Unicorn harness: builds the tree, dumps the code table, round-trips payloads),
`/tmp/kilo/tree.py` (independent tree builder, three tie-break variants),
`/tmp/kilo/cmp3.py` (byte-exact encoder comparison, padding-normalised),
`/tmp/kilo/binary_tab.json`, `binary_tree.json` (the binary's own 256-entry table and leaf dump).
