# Subsystem 9 — Netcode

> **Angle axis corrected (2026-12-01).** `analysis/entity-axis.md` settles the runtime angle
> triple as `{+0xa4=yaw, +0xa8=pitch, +0xac=roll}` (forward-vector proof in `PC_Prim_thrustPitch`). This note
> previously had yaw and roll transposed; the mask↔offset mapping was unchanged, only the names.


Phase 2, subsystem 9. Evidence base: read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/`
(`tnp_decompiled.c`, `fixups.txt`, `calls.txt`, `functions.csv`, `strings.txt`, `imports.txt`).
Raw disassembly was used only to confirm vtable layout via `fixups.txt`. Cross-references:
`analysis/actor-entity.md` (actor field offsets `+0x08/+0x68/+0xa4/+0xdc/+0x11c/+0x1b8` used by the entity
delta), `analysis/scripting.md`, `analysis/loader-validation.md` (DirectPlay import/registry evidence),
`research/notes/sources.md` (Steam guide: IPX via DirectPlay service providers).

Names in `names/netcode.csv` are **proposals only** and are not applied to the Ghidra program.

---

## 0. Headline results

1. **There is a real bitstream layer — but it is not Quake's.** Quake 1's `sizebuf`/`msg.c` byte writers were
   kept (`MSG_WB/WS/WL/WF/WA/WSTR/WBUF` and their `R*` counterparts, §2), and a **Huffman byte coder** was
   bolted on in front of the whole packet (§3). There is no Quake `pReadbyte`/`bitbuf` read-ahead state
   machine; the only bit-addressable primitives are `NET_BitSet`/`NET_BitTest` (`0x42c280`/`0x42c2f0`),
   used exclusively by the entropy coder.
2. **The Huffman codec is fully recovered, including the tree construction rule and the static frequency
   table address.** Table: `float freq[256]` at **`0x513ee0`** (1024 bytes, immediately followed by the
   DirectPlay transport vtable at `0x5142e0`). Builder: `NET_HuffBuild` @ `0x445d90`. Encoder
   `NET_Encode` @ `0x445f80`, decoder `NET_Decode` @ `0x445ee0`. Wire framing is a **1-byte header**:
   `0xFF` = stored/raw, otherwise the number of *padding bits* appended to the packed stream (§3).
3. **Transport is an 18-slot C++ vtable with three interchangeable drivers** — DirectPlay (`PTR_NETDP_VTBL`
   @ `0x5142e0`), the demo/VCR recorder (`PTR_NETVCR_VTBL` @ `0x515030`), and a **loopback** driver
   (`0x514e98`, string `"LOOPBACK"`, registered in the enumeration, two `0x1fa0` queues) — not a null
   driver, as first drafted. Slot map in
   §4. This is the port seam: a 3DS driver implements the same 18 slots and nothing above it changes.
4. **Max wire payload is `clamp(protocolMax, 256, 1024)` bytes** (`NETDP_GetMaxMessageSize` @ `0x446cb0`),
   i.e. **≤1024 bytes per message after Huffman compression**, before the reliable framing header (§5).
   The VCR driver reports 2048.
5. **Reliability is application-level**: `NET_SendMsg` @ `0x449190` prepends `{u32 seq, u16 len}` plus a
   class byte and queues a copy in a `MM_Malloc("timeoutmes")` resend list keyed by a per-(from,to)
   sequence counter in a **33×33 matrix** at `DAT_00529110`. Timeout = `clamp(cvar,10,5000)+50` ms.
6. **The entity delta is a 32-bit presence mask plus 21 conditionally-present fields** (§6). Writer
   `SV_WriteEntityDelta` @ `0x47abb0`, reader `CL_ReadEntityDelta` @ `0x41b8d0`. Wire order and widths are
   fully recovered and are **asymmetric between writer and reader** — the reader accepts three mask bits
   (`0x10`, `0x8000`) that the writer never emits (§6.4).
7. **Both dispatchers are self-documenting.** Every case logs `"CL: <NAME> message from %u\n"` /
   `"SV: <NAME> message from %u\n"`, which gives decisive names for the whole message taxonomy (§7).
   `0x43` in the client switch is a **real, distinct empty case**, not the default arm.
8. **Game-mode gating is cvar-driven and enforced at join time.** `SV_CheckModeAllowed` @ `0x497ae0` maps
   `netgame_NoAllowDM/Coop/Ass/Yaht/CTC/BBall/Sin` onto actor key/value pairs `NODEATHMATCH`,
   `NOCOOPERATIVE`, `NOASSASSIN`, `NOYAHTZEE`, `NOCTC`, `NOBBALL`, `NOSINGLE`.

---

## 1. Layering

```
  game logic (SV_* / CL_*)
        │
  message taxonomy  SV_HandleMsgs 0x47c510 / CL_HandleMsgs 0x419f80      (§7)
        │
  entity delta      SV_WriteEntityDelta 0x47abb0 / CL_ReadEntityDelta 0x41b8d0  (§6)
        │
  sizebuf + MSG_*   0x42b680..0x42c25f                                   (§2)
        │
  reliable layer    NET_SendMsg 0x449190, resend queue 0x44c010          (§5)
        │
  entropy coder     NET_Encode 0x445f80 / NET_Decode 0x445ee0            (§3)
        │
  transport vtable  18 slots, DAT_0052b34c                               (§4)
        │
  DirectPlay / VCR / null
```

Message buffers are three static `sizebuf`s: `DAT_006da430` (server→client entity stream),
`DAT_006da450` (server→client general / client→server), `DAT_006d8c40` (per-message receive scratch),
`DAT_006d73a0` (reliable framing scratch).

### 1.1 `sizebuf` structure (recovered from accessors, `V`)

Four dwords, from `MSG_Init`/`MSG_Clear`/the writers:

| off | name | meaning |
|----:|------|---------|
| `+0x00` | `base` | allocation base (`MM_Malloc`) |
| `+0x04` | `data` | current data pointer (== `base` after `MSG_Shuffle`) |
| `+0x08` | `maxsize` | capacity in bytes |
| `+0x0c` | `cursize` | write cursor / byte count. On the read side Ghidra models the remaining count here |

**Error taxonomy — corrected by `verification/netcode-audit.md`; the draft had this inverted.** Every
writer guards `cursize + n <= maxsize` and every reader guards against under-read, but **neither calls a
fatal handler**: `FUN_0047f210` only prints, and the buffer guards use the non-fatal sinks — buffer
overflow **drops the byte**, under-read **returns 0**. The only genuinely fatal path in the layer is the
message-size ceiling breach, which goes `FUN_0047f190` → `MessageBoxA("Fatal Error… Shutting down")` →
`ExitProcess(1)`. Sink map: `0x47f190` = fatal exit, `0x47f210` = print, `0x42f020` = console.
**These are fatal errors, not recoverable ones** — a port must preserve that, because the game treats a
malformed packet as a hard abort.

---

## 2. Primitive serialization (`0x42b680`–`0x42c25f`)

All are byte-oriented, little-endian, unaligned-safe (raw `memcpy`-style dword/byte loops). There is no
alignment padding anywhere. `angle` is always radians.

### 2.1 Writers

| addr | name | width | encoding |
|------|------|------:|----------|
| `0x42b680` | `MSG_Init` | — | `MM_Malloc(n)`, sets base/data/maxsize, cursize=0 |
| `0x42b6c0` | `MSG_Clear` | — | `cursize = 0` (71 callers) |
| `0x42b7f0` | `MSG_WB` | 1 | raw byte (55 callers) |
| `0x42b830` | `MSG_WS` | 2 | `int16` LE |
| `0x42b870` | `MSG_WL` | 4 | `int32` LE (33 callers) |
| `0x42b8b0` | `MSG_WF` | 4 | raw IEEE-754 `float` bits (6 callers) |
| `0x42b8f0` | `MSG_WSTR` | var | NUL-terminated string (27 callers) |
| `0x42b970` | `MSG_WBUF` | var | raw byte block (7 callers) |
| `0x42b9c0` | `MSG_WB_dup` | 1 | duplicate byte writer (2 callers) — used by the entity delta for flag bytes and the packed frame byte |
| `0x42b6e0` | `MSG_WA` | 1 | **angle**: `trunc((a + π) · 255/(2π))` → 1 byte |
| `0x42b730` | `MSG_WA16` | 2 | **high-precision angle**: `v = (a + π) · 40.58451`; byte0 = `trunc(v)`, byte1 = `trunc((v − trunc(v)) · 256)` |
| `0x42baa0` | `MSG_WI8` | 1 | `trunc(f)` as signed byte |
| `0x42baf0` | `MSG_WFrac8` | 1 | `trunc(f · 255)` as signed byte |
| `0x42bb40` | `MSG_WRatio8` | 1 | `trunc(f / scale)` as signed byte |
| `0x42ba00` | `MSG_WF16` | 2 | **fixed-point float**: byte0 = `trunc(f)`, byte1 = `trunc((f − trunc(f)) · 256)` |

`40.58451 ≈ 255/(2π)` — `MSG_WA16` is a 16-bit wraparound angle, i.e. ~0.0002 rad resolution.

### 2.2 Readers (exact counterparts)

| addr | name | pairs with |
|------|------|------------|
| `0x42bd30` | `MSG_RC` | `MSG_WB` (6 callers) |
| `0x42bd70` | `MSG_RS` | `MSG_WS` (7 callers) |
| `0x42bdc0` | `MSG_RL` | `MSG_WL` (14 callers) |
| `0x42be10` | `MSG_RF` | `MSG_WF` (4 callers) |
| `0x42be60` | `MSG_RSTR` | `MSG_WSTR` (7 callers) |
| `0x42bee0` | `MSG_RB` | `MSG_WBUF` (4 callers) |
| `0x42bf40` | `MSG_RC_dup` | `MSG_WB_dup` (2 callers) |
| `0x42bc00` | `MSG_RA` | `MSG_WA` — decodes `b · 2π/255 − π` |
| `0x42bc70` | `MSG_RA16` | `MSG_WA16` |
| `0x42c030` | `MSG_RI8` | `MSG_WI8` |
| `0x42c0a0` | `MSG_RFrac8` | `MSG_WFrac8` |
| `0x42c100` | `MSG_RRatio8(sb, scale)` | `MSG_WRatio8` |
| `0x42bf80` | `MSG_RF16` | `MSG_WF16` |
| `0x42bb90` | `MSG_StartRead` | sets read cursor to 0 (5 callers) |
| `0x42bba0` | `MSG_Shuffle` | compacts `data` onto `base` |
| `0x42c160`, `0x42c1a0` | unused | 0 callers — dead code |
| `0x42c200` | `MSG_Discard` | drops remaining bytes (used by the SV unknown-type arm) |

**Confidence:** the writer/reader pairing is `V` — each reader's decode formula is the exact algebraic
inverse of its writer's encode formula, and each pair is used together in the entity delta.

### 2.3 Bit primitives

`NET_BitSet(buf, bitpos, value)` @ `0x42c280` and `NET_BitTest(buf, bitpos)` @ `0x42c2f0`, both indexing a
**Bit order — corrected by `verification/netcode-audit.md`; the original draft was non-interoperable.**
`DAT_004efd78` is an **LSB-first** mask table `{0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80}` — no MSB-first
table exists anywhere in the image. The real wire order is **codeword MSB-first in stream order, packed
LSB-first per byte**. Only 2 + 3 callers,
all inside the entropy coder. **Do not expose these as a general-purpose bitstream** — the game never uses
one.

---

## 3. Entropy coder (Huffman) — the bit-level wire format

This is the single most port-critical finding, because it sits *under* every message.

### 3.1 Static frequency table

`float freq[256]` at **`0x00513ee0`** (0x400 bytes). Loaded once, lazily:
`NETDP_Init` @ `0x4460e0` does `if (DAT_005290ec == 0) NET_HuffBuild(&DAT_00513ee0);` — i.e. **the tree is
built once per process and never rebuilt**, so the code assignment is a compile-time constant of the
executable. The 256 float values must be dumped from the binary during the port; the algorithm below is
fully determined without them.

### 3.2 Tree construction — `NET_HuffBuild` @ `0x445d90` (`V`)

Node = 16 bytes from `MM_Malloc`-family `FUN_004ae680(0x10)`:
`{ int32 left; int32 right; byte value; uint32 pad; float weight; }` — leaves have `left = right = 0` and
`value = byte`; internal nodes have `value = 0xFF` and `weight = w_left + w_right`.

1. Allocate 256 leaves in byte order `0..255`, `weight = freq[b]`, and zero the encode table entry for each.
2. Repeat **exactly 255 times**: scan the live-node array (indices `0..255`, in index order) for the two
   **strictly smallest** weights. The comparison chain is `if (f1 <= node->w) { if (node->w < f2) … } else
   { f2 = node->w; f1 = … }`, which yields a deterministic tie-break: on equal weights the **lower index is
   kept as the "second smallest"** and the earlier-seen node becomes the "smallest". This tie-break must be
   reproduced bit-for-bit or every packet mis-decodes.
3. The merged node replaces the second-smallest's array slot; the smallest's slot is zeroed.
4. After 255 merges the last allocated node is the root → `DAT_005290ec`.
5. `NET_HuffAssign` @ `0x445d30` walks the tree recursively, left = bit `0`, right = bit `1`, **codeword bits emitted MSB-first into the stream** (but packed LSB-first per byte — see the bit-order note above),
   and fills `NET_huffEncTable[b] = { uint32 code; int32 nbits }` at `DAT_00528888` (stride 8: code at
   `+0`, nbits at `+4`).

### 3.3 Encoder — `NET_Encode(in, out, inLen, &outLen)` @ `0x445f80` (`V`)

```
bitpos = 0
for each input byte b:
    code = table[b].code; n = table[b].nbits
    for i in 0..n-1:  NET_BitSet(out+1, bitpos+i, (code >> i) & 1)
    bitpos += n
outLen = (bitpos + 7) / 8 + 1
out[0] = (char)((outLen + 31) & ~7) - (char)bitpos      # = -(bitpos mod 8) mod 8 → padding bit count
if (inLen + 1) <= outLen:                              # compression made it bigger
    out[0] = (char)0xFF                                # stored marker
    memcpy(out+1, in, inLen)
    outLen = inLen + 1
```

Note the code bits are emitted **LSB-of-code first** (`code & 1`, then `code >>= 1`) while each byte is
filled **codeword MSB-first in stream order, packed LSB-first per byte** (`NET_BitSet` mask table is
`{0x01,0x02,…,0x80}`). That combination is the exact wire bit order.

### 3.4 Decoder — `NET_Decode(in, out, inLen, &outLen)` @ `0x445ee0` (`V`)

```
if in[0] == 0xFF: memcpy(out, in+1, inLen-1); outLen = inLen-1; return
totalBits = inLen*8 - in[0] - 8
node = root
for bitpos in 0..totalBits-1:
    node = NET_BitTest(in+1, bitpos) ? node->right : node->left
    if node->left == 0: emit node->value; node = root
```

The same walk is inlined in the DirectPlay receive path (`0x446dc0`) — the two must stay in sync.

### 3.5 Portability note

The tree is built from a **static** table, so both peers always agree without negotiation. A port may
replace the coder with anything faster, but only if it is negotiated or if both peers are recompiled —
**the wire format is not self-describing**. For a 3DS↔PC interop build, keep the Huffman coder verbatim.

---

## 4. Transport abstraction — 18-slot vtable

`DAT_0052b34c` is the live driver's vtable pointer. Selected by `NET_SelectProtocolById` @ `0x4487e0`
(numeric index) or `NET_SelectProtocolByName` @ `0x4488b0` (case-insensitive name match against the
enumerated table). Protocol id **999** selects the built-in VCR/demo driver (only when `DAT_0068e69c` is
set). The game's DirectPlay **application GUID** is assembled at `0x4460e0`:
`{2E388CA0-38AD-11D0-B115-C08EE5C9…}` (dwords `0x2e388ca0`, `0x11d038ad`, `0x15b1`, `0xc9e58ec0` at
`DAT_00529094..0x5290a0`).

Protocol enumeration table: `DAT_006d7940` = count, entries at `DAT_006d7944`, **stride 0x7c**:
`{ char name[0x68]; void **vtable; GUID guid; }`. `FUN_00446310` is the `DirectPlayEnumerate` callback
that fills it; `FUN_004463e0` is `DirectPlayCreate` for a given index.

| slot | off | DirectPlay driver | VCR driver | signature / meaning |
|-----:|----:|------------------|------------|---------------------|
| 0 | `+0x00` | `0x4460e0` | `0x44c930` | `Init()` — tear down previous session, lazily build Huffman tree; VCR allocates a 2048-byte buffer |
| 1 | `+0x04` | `0x446220` | `0x44c950` | `Close()` — `IDirectPlay::Destroy` via slot `+8` |
| 2 | `+0x08` | `0x446cf0` | `0x44caf0` | `Send(from, to, data, len, reliable) -> bool` |
| 3 | `+0x0c` | `0x446dc0` | `0x44cb00` | `Receive(&from, &data, &len) -> 0=empty, 1=message, 2=system msg consumed` |
| 4 | `+0x10` | `0x446c90` | `0x44cab0` | `CanSend()` — DP: `DAT_005290b8 & 0x40` (protocol capability bit) |
| 5 | `+0x14` | `0x446ca0` | `0x44cac0` | `IsConnected()` — DP: `DAT_00529090 != 0` |
| 6 | `+0x18` | `0x446cb0` | `0x44cad0` | `GetMaxMessageSize()` — DP: `clamp(DAT_005290bc, 256, 1024)`; VCR: `2048` |
| 7 | `+0x1c` | `0x446cd0` | `0x44cae0` | `GetTimeoutMs()` — DP: `clamp(DAT_005290d8, 10, 5000) + 50`; VCR: `1000` |
| 8 | `+0x20` | `0x4462f0` | `0x44c960` | `GetProtocolCount()` |
| 9 | `+0x24` | `0x4463e0` | `0x44c970` | `OpenProtocol(index) -> bool` |
| 10 | `+0x28` | `0x4466c0` | `0x44c980` | `CloseProtocol()` |
| 11 | `+0x2c` | `0x4466e0` | `0x44c990` | `GetSessionName()` — VCR writes `"demo session"` |
| 12 | `+0x30` | `0x446880` | `0x44c9d0` | `CreateSession()` (host) |
| 13 | `+0x34` | `0x4469c0` | `0x44c9e0` | `JoinSession(name)` |
| 14 | `+0x38` | `0x446b20` | `0x44c9f0` | `LeaveSession()` |
| 15 | `+0x3c` | `0x446b70` | `0x44ca00` | `AddPlayer(event, isServer)` — VCR errors `"VCR can't create a server player"` |
| 16 | `+0x40` | `0x446bf0` | `0x44ca60` | `FlushOutgoing()` |
| 17 | `+0x44` | `0x446c20` | `0x44ca70` | `ResetPlayers()` |

Slot 2/3 map onto `IDirectPlay::Send` (vtable `+0x68`) and `IDirectPlay::Receive` (vtable `+0x64`) on
`DAT_0052908c`, the `IDirectPlay*`. All DP calls are bracketed by `FUN_004a4920`/`FUN_004a4910` — a
**critical-section guard** (Enter/Leave), so the DirectPlay calls are serialized process-wide.

`FUN_00447760(HRESULT, char out[32])` is a DPERR→string table (`"Generic (undocumented)"`,
`"Unsupported"`, `"Invalid Parameters"`, `"Out of memory"`, `"Access denied"`, `"Already Initialized"`,
`"Buffer too small"`, `"Active Players"`, …). `Send`/`Receive` translate a small set of HRESULTs into
"not sent / retry" and route the rest here before returning failure.

### 4.1 DirectPlay system messages handled in `Receive` (`0x446dc0`)

| id | meaning | action |
|---:|---------|--------|
| `0x3` | data message | Huffman-decode into the caller's buffer, return 1 |
| `0x21` | player added | `SV_RegisterPlayer(playerId, name, isLocal, isServer)`, return 2 |
| `0x5` | session destroyed | return 2 (teardown) |
| `0x103` | name changed | logs `"Player %d name changed to %s\n"` or `"Group %d name changed to %s\n"`, return 2 |

Anything else returns 2 and is dropped.

### 4.2 IPX

No IPX socket code exists in the image. IPX arrives **only** as a DirectPlay service provider enumerated
by `DirectPlayEnumerate` and appears in the protocol table as just another `{name, vtable, guid}` entry —
consistent with the shipped `dplayx` imports and the DirectPlay registry key. **There is no separate IPX
code path to port**; a 3DS transport is one new vtable.

---

## 5. Reliable message layer — `NET_SendMsg` @ `0x449190`

`NET_SendMsg(from, to, sizebuf *sb, int reliable)`, 25 callers.

```
len = sb->cursize
assert len <= transport->GetMaxMessageSize() - 10      # "%d byte message too long\n"
if from == to: return                                   # loopback suppressed
if !reliable:
    transport->Send(from, to, sb->data, len, 0)        # class byte 0 already written by caller
    return
if transport->CanSend():
    transport->Send(from, to, sb->data, len, 1)        # driver-level reliable
    return
# else: application-level reliable
MSG_Clear(framing); MSG_WB(framing, 1)                 # class byte 1 = app-reliable
seq = ++seqMatrix[from][to]
copy = MM_Malloc(len, "timeoutmes")
MSG_WB(framing, 1); MSG_WL(framing, seq); MSG_WS(framing, len); MSG_WBUF(framing, payload, len)
transport->Send(from, to, framing, framing->cursize, 0)
ResendQueue_Insert({now + timeout, from, to, seq, copy, len})   # FUN_0044c010
```

* Sequence matrix: `(&DAT_00529110)[(from + to*0x21) * 2]` — a **33×33** per-direction counter, so the
  player table is sized for **33 slots**.
* Timeout base comes from slot 7 (`clamp(cvar,10,5000)+50` ms) and is cached in `_DAT_006d856c`.
* Broadcast helpers iterate the player table (`DAT_006d4c00`, **stride 0x130 = 304 bytes**, 33 entries):
  `NET_Broadcast(sb, reliable)` @ `0x4490f0` (18 callers, skips `+0x20 != 0`),
  `NET_SendToLocal(sb, reliable)` @ `0x449140` (16 callers),
  `NET_SendGroup(sb, reliable, from)` @ `0x4490b0`.
* Player record offsets observed: `+0x00` is-local, `+0x04` active, `+0x20` in-game, `+0x34`/`+0x3c`/`+0x40`
  state, `+0x44` name (up to 236 bytes), `+0x90`/`+0x94`/`+0x9c` client entity pointers, `+0xa4` yaw.
* `DAT_0052b338` = local player id, `DAT_0052b33c` = host/server player id.

**Network tick and retransmit — added by `verification/netcode-audit.md`; the draft omitted this entirely.**
`FUN_004493d0` (filed in the draft as "NET_FrameMark") is the **network tick**: it pumps receives, walks the
expiry tree to resend unacked messages, enforces a **25-retry cap**, and on exhaustion **drops the player
and purges their queue**. A port that implements the send path without this loop never resends and never
disconnects a dead peer.

**Message class byte.** Every message begins with a class byte written by the *caller*
(`MSG_WB(sb, 0)` then `MSG_WB(sb, type)`), consumed by the transport layer before the game dispatcher
runs. `0` = ordinary, `1` = app-reliable-framed. The dispatchers read the **type** byte directly.

---

## 6. Entity delta — `SV_WriteEntityDelta` @ `0x47abb0` / `CL_ReadEntityDelta` @ `0x41b8d0`

### 6.1 Framing — `SV_SendEntityUpdates` @ `0x47a0c0` / `CL_EntityUpdateMsg` @ `0x41b750`

Server→client message `0x2d`:

```
MSG_WB(sb, 0)                       # class
MSG_WB(sb, 0x2d)                    # type = ENTITY
MSG_WB(sb, (seq << 2) | flags)      # 6-bit sequence, bit0 = "is my own entity", bit1 = ?
MSG_WS(sb, 0)                       # entity count, patched in place after the loop
MSG_WFrac8(sb, frac)                # fractional frame time for interpolation
for each entity:
    MSG_WL(sb, mask)                # 32-bit presence mask
    MSG_RS/SB(sb, entityIndex)      # int16 entity number
    MSG_WBUF(sb, payload, payloadLen)
```

The reader mirrors this exactly: `MSG_RL` mask, `MSG_RS` index, then the payload.

### 6.2 Baseline record

The server keeps a **per-client, per-entity baseline** (`float[31]`, 0xb0 = 176 bytes) that mirrors the
client's view; the delta is `actor` vs `baseline`. The client keeps the same layout at
`DAT_005253cc + entityIndex * 0xb0`, plus a second per-entity record at `DAT_005253d0 + entityIndex * 0x5c`
(92 bytes) holding local prediction state.

Baseline float index → actor offset:

| idx | actor off | meaning | mask bit |
|----:|----------:|---------|---------|
| `0..2` | `+0x68/+0x6c/+0x70` | origin xyz | `0x2/0x4/0x8` |
| `3` | `+0xa4` | **yaw** | `0x80` |
| `4` | `+0xa8` | pitch | `0x40` |
| `5` | `+0xac` | **roll** | `0x20` |
| `6..8` | — | velocity xyz (int16) | `0x10` (reader only) |
| `9` | `+0x08` | model/class index (`int16`) | `0x100` |
| `10` | `+0x11c` | **entity flag word** | `0x1000000..0x08000000` |
| `0xb` lo byte | `+0x130` | animation frame | `0x2000` |
| `+0x2d` byte | `+0x170` | frame sub-index | `0x2000` |
| `0xc`,`0xd` | `+0xdc`,`+0xe0` | **cylinder radius, height** | `0x400` (+`0x400000`) |
| `0xe`,`0xf` | `+0x124`,`+0x128` | scale x,y | `0x1000` |
| `0x10` | `+0xe4` | scale z / alpha | `0x800` (+`0x800000`) |
| `0x11` | `+0x14c` | counter, quantised to 1/16 | `0x4000` |
| `0x12` | `+0x150` | int32 | `0x200000` |
| `0x13..0x17` | `+0x178..+0x188` | five floats | `0x10000..0x100000` |
| `0x18` | `+0x18c` | int16 | `0x40000000` |
| `+0x62` | `+0x1b8` | int16 | `0x20000000` |
| `0x19` | — | last origin-change timestamp | — |
| `0x1c..0x1e` | — | last-sent origin (threshold reference) | — |
| `0x1a`,`0x1b`,`0x1f..0x24` | — | client-side interpolation state | — |

### 6.3 Mask bits and wire order (writer order is authoritative)

| bit | field | wire encoding | condition |
|----:|-------|---------------|-----------|
| `0x00000001` | **remove/reset** | none | set when actor flag `+0x11c` bit31 is clear. Client zeroes the record and applies defaults (scale `2,2`, `+0x10=0.5`, `+0xe=+0xf=1`, `+0x62 = -1`) |
| `0x01000000` | flag byte 0 | `MSG_WB` | per-byte compare of `+0x11c` vs baseline, bytes 0..3 |
| `0x02000000` | flag byte 1 | `MSG_WB` | " |
| `0x04000000` | flag byte 2 | `MSG_WB` | " |
| `0x08000000` | flag byte 3 | `MSG_WB` | " — writer also **clears bit 27** in both actor and baseline after sending it (one-shot "spawned" notification) |
| `0x00000002` | origin.x | `MSG_WF` | `abs(a − baseline) > DAT_006c19cc` **or** `abs(a − lastSent) > DAT_006c19cc` |
| `0x00000004` | origin.y | `MSG_WF` | " |
| `0x00000008` | origin.z | `MSG_WF` | " |
| `0x00000020` | **roll** | `MSG_WA`, or `MSG_WA16` if flag `0x8000` (polyobj) | `!=` baseline; sets `0x80000000` when the 16-bit form is used |
| `0x00000040` | pitch | `MSG_WA` / `MSG_WA16` | " |
| `0x00000080` | **yaw** | `MSG_WA` / `MSG_WA16` | " — additionally suppressed for the owning client when `_DAT_006e958c >= 0.5` and flag `+0x9c & 0x400` is clear |
| `0x00000100` | model index | `MSG_WS` | `!=` baseline |
| `0x00000400` | radius + height | 2 × `MSG_WI8` | `!=` baseline; sets `0x400000` and uses 2 × `MSG_WF` if either exceeds 255.0 |
| `0x00000800` | `+0xe4` | `MSG_WFrac8` | `!=` baseline; sets `0x800000` and uses `MSG_WF` if outside `[0,1]` |
| `0x00001000` | scale x + y | 2 × `MSG_WF16` | either `!=` baseline |
| `0x00002000` | frame + sub-index | 1 × `MSG_WB` = `(sub << 3) \| (frame & 7)` | either changed. Frame is `DAT_006c18cc == 0 ? actor[+0x130] : (int)realtime` — a cvar selects animation-frame vs wall-clock |
| `0x00004000` | `+0x14c` | `MSG_WRatio8(f, 16.0f)` | `!=` baseline |
| `0x00200000` | `+0x150` | `MSG_WL` | `!=` baseline |
| `0x00010000`…`0x00100000` | `+0x178`…`+0x188` | 5 × `MSG_WF` | each `!=` baseline |
| `0x40000000` | `+0x18c` | `MSG_WS` | `(int)` value differs from stored int16 |
| `0x20000000` | `+0x1b8` | `MSG_WS` | `!=` baseline |
| `0x00000200` | **ownership marker** | none | set whenever *any* field changed **and** the entity is the client's own actor (`+0x90`/`+0x94`) or its `+0x24` owner index resolves to that actor |
| `0x80000000` | **precision flag** | none | set by the writer when any of yaw/pitch/roll used the 16-bit angle form; the reader branches on it for all three |

Origin threshold `DAT_006c19cc` is a cvar-driven epsilon. When any origin component is sent, the writer
stamps `baseline[0x19] = realtime` and refreshes `baseline[0x1c..0x1e]`.

### 6.4 Writer/reader asymmetries (must be preserved)

* **`0x10` (velocity, 3 × `MSG_RS`)** — the reader consumes it and stores into `baseline[6..8]`; **no writer
  in the image ever sets it**. Legacy/reserved.
* **`0x8000`** — the reader calls `MSG_RL` and **discards** the result. A removed field whose slot is still
  paid for on the wire if a peer sets it.
* **`0x80` (yaw, corrected)** — the reader may consume the angle bytes and then **throw them away** (when
  `pfVar10[7] & 4` and two cvars agree), and in that branch it instead writes the value into the player
  table `(&DAT_006d4c40)[player*0x4c]`. **Label corrected by `analysis/entity-axis.md`:** mask `0x80` carries
  `+0xa4`, which is **yaw**, not roll (`+0xa4=yaw` proven by `PC_Prim_thrustPitch`'s forward vector). The old
  "first-person *roll* applied to the view" rationale must be re-examined under the corrected label — a
  discarded-and-view-applied *yaw* is plausible (view yaw follows the player) but is not what the original
  text claimed.
* **`0x200`** is a pure flag with no payload; the reader decodes it as `pfVar10[7] = 1.0f`-bit-pattern
  (`0x00000001`).
* The reader's `0x80000000` test is against the **mask**, but the writer sets it from the *actor's*
  polyobj flag — so a hand-built packet must keep them consistent.

### 6.5 Client-side application

After applying fields, if origin changed or flag `+0x11c` bit30 is set:
* if the entity is "new or teleported" (`bVar2`: flag bit31 clear, or bit27 set, or bit5 set with bits
  `0x40060000` clear, or bit27 just arrived) the client **snaps** position and zeroes velocity, angular
  velocity and `pfVar10[3..5]`, and seeds four interpolation origin copies (`baseline[0x1f..0x24]`);
* otherwise it calls `CL_InterpReset` @ `0x416bd0` and `CL_InterpUpdate` @ `0x416ca0` with the message's
  fractional time.
* For two `cl_*` cvar modes (`_DAT_006e8b2c == 1 || == 3`) it also runs a trace (`FUN_004878f0`) from the
  entity origin to `origin.z + height − 10` — a foot/eye-position correction.

---

## 7. Message taxonomy

Both dispatchers read the type byte with `MSG_RC` after `MSG_StartRead`, and both end with a
"leftover bytes" error arm.

### 7.1 Server → client — `CL_HandleMsgs` @ `0x419f80`

| type | name | payload (in read order) |
|-----:|------|-------------------------|
| `0x01` | `PNAME` | → `CL_PlayerName` |
| `0x02` | `HNAME` | `MSG_RSTR` host name |
| `0x21` | `KICK` | `MSG_RSTR` reason → `CL_EndTransition(0)`, print, `queuecommand queuedemoloop` / `queuestart` |
| `0x22` | `WELCOME` | `MSG_RL` ×1, `MSG_RL` count, then count × {`RL`,`RL`,`RL`,`RL`,`RSTR`} |
| `0x23` | `PAUSE` | `MSG_RL` pause value → `CL_Pause` |
| `0x24` | `INFO` | `RSTR` map, `RL` playerCount |
| `0x25` | `LITERAL` | one `RSTR` → `Cbuf_InsertText` |
| `0x26` | `PARTICLE` | `RC`,`RC`,`RS`,`RS`,`RS`,`RF`, then a type-classified block: type0 1 → 3×`RS`, 2 → 3×`RF`, 0 → none (0x487860; the old "optional six" wording conflated the branches) |
| `0x27` | `STATINFO` | → `CL_StatInfo` |
| `0x28` | `STARTSOUND` | → `CL_StartSound` |
| `0x29` | `STOPSOUND` | → `CL_StopSound` |
| `0x2a` | `MUSIC` | `MSG_RL` song number |
| `0x2b` | `STATDOWN` | → `CL_StatDown` |
| `0x2c` | `SCORE` | → `CL_Score` |
| `0x2d` | **`ENTITY`** | §6.1 |
| `0x2e` | `TEXT` | `RF` time, `RC` flags, `RL` channel, `RSTR` text |
| `0x2f` | `TRANSITION` | `RSTR` → `CL_EndTransition(1)` |
| `0x30` | `NEWLEVEL` | `RL`,`RL`,`RL`, `RSTR` map → load, then client replies `0x44` and `0x4d` |
| `0x31` | `PLAYERINFO` | `RC` count, count × {`RL`,`RL`,`RL`,`RL`,`RSTR`}, `RC` n2, n2 × {`RC`,`RL`,`RSTR`} |
| `0x32` | `MULTITRANSITION` | `RL`, `RC`, repeated `RC` → `CL_EndTransition` variants |
| `0x33` | `SHOWSCORES` | `RC` → `ShowScore 0/1` or end-of-game banner |
| `0x34` | `PDDOPEN` | `RL` |
| `0x35` | `CANCELTRANS` | (no payload) → `CL_EndTransition(0)` |
| `0x36` | `ACTIVEPULSE` | → `CL_ActivePulse` |
| `0x42` | `JOINREQ` | client-side arm just clears the buffer — the client never legitimately receives this |
| default | — | `Sys_Error("CL: %d bytes left in buffer with message type of %d\n")` |

> **Correction 2026-12-05 (dispatch audit):** PAUSE carries a `MSG_RL` pause value
> (writers `FUN_00477830`, decomp 105179-105184 / 106520-106525; reader 23155),
> MUSIC carries a `MSG_RL` song number (`FUN_0047c390`/`FUN_0047c400`, decomp
> 108193-108196 / 108210-108213; reader 23162), and LITERAL is a single `RSTR`
> (writer 106040-106042; reader 23157), not repeated strings. The port handlers
> were corrected to match.

**`0x43` IS a real, distinct empty case** — corrected by `verification/netcode-audit.md`. The CL byte-table
entry routes to `0x41a06d` (after `MSG_Clear`); the actual `default:` arm is `0x41a060`, and `0x42` is a
third distinct target. The server side uses `0x43` for `INFOREQ`.

### 7.2 Client → server — `SV_HandleMsgs` @ `0x47c510`

| type | name | payload / behaviour |
|-----:|------|--------------------|
| `0x01` | `PNAME` | → `SV_PlayerName` |
| `0x02` | `HNAME` | rejected: `"SV: Received illegal hostname packet\n"` |
| `0x40` | *(unnamed)* | → `0x47d3e0` (4 args incl. sender handle) |
| `0x41` | `REMOTE` | → `0x47cf50` (remote console command) |
| `0x42` | `JOINREQ` | `RL` version, `RL`, `RL` team, `RL`, `RL`, `RSTR` name. Validates version against the build constant, `netgame_isMultiplayer`, `netgame_maxPlayers`, `netgame_clampteam`, clamps team to `[0,3]` and the last field to `[1000, 0x100000]`; rejects with `"Can't join single play"`, `"Player limit reached"`, `"Version Mismatch"`, `"In transition, try again"`. On success runs `0x47bdd0`/`0x47c030`/`0x47c260`/`0x47c390` and honours `netgame_welcome` / disallow-rejoin |
| `0x43` | `INFOREQ` | replies with `0x24` (map, player count) |
| `0x44` | `LEAVEREQ` | |
| `0x45` | `PAUSEREQ` | |
| `0x46` | `MESSAGE` | chat, broadcast |
| `0x47` | `IMPULSE` | |
| `0x48` | `TEAMUPDATE` | |
| `0x49` | `TRANS_RESPONSE` | |
| `0x4a` | `BANDWIDTH` | sets the client's rate → drives the origin epsilon and update rate |
| `0x4b` | `LEFT` | |
| `0x4c` | `MESSAGETO` | targeted chat |
| `0x4d` | `DONELOADING` | client finished loading the map; server begins entity streaming |
| default | — | `Sys_Error("SV: Unknown message type: %d (flags=%d)\n")` then `MSG_Discard` |

### 7.3 Connection sequence (observed)

```
transport OpenProtocol → CreateSession (host) / JoinSession (client)
  → DP system msg 0x21 (player added) → SV_RegisterPlayer
  → client sends 0x42 JOINREQ {version, …, team, …, name}
  → server validates (mode gate §8, version, slots) → 0x22 WELCOME + 0x31 PLAYERINFO
  → server 0x30 NEWLEVEL {3 longs, map}
  → client loads map, replies 0x44 then 0x4d DONELOADING
  → steady state: server streams 0x2d ENTITY each frame; client sends input/IMPULSE/MESSAGE
  → 0x44 LEAVEREQ / DP 0x5 session destroyed → SV_Disconnect
```

---

## 8. Game-mode gating — `SV_CheckModeAllowed` @ `0x497ae0`

Reads `netgame_NoAllowDM`, `netgame_NoAllowCoop`, `netgame_NoAllowAss`, `netgame_NoAllowYaht`,
`netgame_NoAllowCTC`, `netgame_NoAllowBBall`, `netgame_NoAllowSin` and cross-checks them against
key/value pairs on the level's control actor: `NODEATHMATCH`, `NOCOOPERATIVE`, `NOASSASSIN`,
`NOYAHTZEE`, `NOCTC`, `NOBBALL`, `NOSINGLE`. A map can therefore veto modes independently of the server's
cvars; the join path (`0x42`) consults this before admitting a client.

---

## 9. Portability assessment

**Clean seams.**
* The 18-slot transport vtable (§4) is the only place that touches DirectPlay. A 3DS driver implements
  those 18 functions; nothing above changes.
* `sizebuf`/`MSG_*` (§2) are pure, endian-explicit, unaligned-safe, and have no CRT or OS dependency.
* The Huffman coder (§3) is pure and allocation-light (one `MM_Malloc` per node, 511 nodes, built once).

**Hazards.**
1. **`Sys_Error` on overflow/over-read.** A 3DS MTU or buffer-size change will turn a tuning problem into a
   hard abort. Either keep buffers ≥1024 bytes post-compression, or convert these to disconnects — which
   changes observable behaviour.
2. **MTU.** The DP driver clamps max message to **1024 bytes** and `NET_SendMsg` reserves 10 bytes for
   reliable framing, so the usable game payload is **≤1014 bytes**. The entity stream (`DAT_006da430`) is
   built per-client and flushed as one message, so a busy frame with many entities can hit the limit;
   `"%d byte message too long\n"` is the failure. Any 3DS transport must either match the 1024-byte
   ceiling or implement fragmentation *below* the reliable layer (the current code does not fragment).
3. **Huffman tie-break is load-bearing.** §3.2 step 2 must be reproduced exactly, including the
   `<=`/`<` asymmetry, or peers disagree on the code table.
4. **The tree is not negotiated.** Mixing a re-encoded build with the original silently corrupts the stream.
5. **Writer/reader asymmetries (§6.4)** mean a "clean" reimplementation that drops the dead `0x10`/`0x8000`
   slots is wire-incompatible with the original.
6. **`float` bit patterns on the wire.** `MSG_WF` transmits raw IEEE-754 and the baseline record stores
   ints and flags *as floats* (`pfVar9[10]` holds the `+0x11c` flag word via type punning). Any port must
   keep 32-bit IEEE-754 and must not "fix" the punning.
7. **33-player hard limit** is baked into the sequence matrix stride (`0x21`) and the player table extent.
8. **The critical section around DirectPlay calls** (`FUN_004a4920`/`FUN_004a4910`) must map onto a real
   lock; the send/receive paths are not otherwise reentrant.

---

## 10. Open items

1. Dump the 256 floats at `0x513ee0` from `research/bin/tnp_z_extract/tnp.exe` and record the resulting
   code lengths — required before any reimplementation, and required to validate §3.2's tie-break.
2. `0x40` in the server switch (`FUN_0047d3e0`) has no log string; its purpose is unnamed.
3. `MSG_Shuffle` (`0x42bba0`) decompiled with unrecovered stack parameters; semantics inferred from the
   copy pattern only.
4. The exact HRESULT sets treated as "retry" in `Send`/`Receive` were read from Ghidra's signed rendering
   of DPERR constants and are `G`, not `V`.
5. `FUN_00447d60` (net-only debug log) vs `FUN_0047f210` (`Sys_Error`) vs `FUN_0042f020` (console print) —
   three distinct sinks; only the middle one is fatal. Worth confirming in the foundation notes.
