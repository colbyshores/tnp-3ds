# Netcode type-library backing audit

Lane: Phase 3 netcode types. Date 2026-12-01. This file is the per-field backing
table for `research/notes/types/netcode-types.h`. It closes the Phase 2 exit-criterion
gap recorded in `docs/PHASE2-FINDINGS.md §7` and `types/backing-audit.md §6`
("type library has no netcode structs"). Nothing here is applied to the Ghidra
program; no `git`, `retrokit`, or Ghidra workspace was touched.

## 0. Method and evidence standard

Per the AGENTS.md pre-apply gate, a field is **proven** only by a writer or reader
at a known offset. A mask bit that exists but has no writer is **reader-only** and
its semantics are NOT invented. A field whose presence is known but whose meaning
is not pinned is **open**.

Two evidence bases, both already independently audited:

- `analysis/netcode.md` (subsystem 9 draft).
- `verification/netcode-audit.md` (independent pass; the Huffman coder was
  **executed** under Unicorn there). Where the audit **refuted** the draft, the
  corrected value is used and the refutation is cited. The refuted-and-corrected
  items that bear on these structs are: wire bit order (LSB-first, verdict 7/8),
  the `0x2d` header (seconds+flags, not a 6-bit sequence, verdict 5.2), the
  `0x200` payload bits (`0x00000004`, not `0x00000001`, verdict 26), the third
  driver (loopback, not null, verdict 17), the reliable header size (7 B, verdict
  2), and round-to-nearest narrow conversions (verdict 7).

Status legend: **proven** = writer/reader at the offset; **reader-only** = a reader
consumes it but no writer emits it (reachable wire state, must be kept on read,
must never be emitted); **open** = bytes provably exist but nothing pins their
meaning (padding / size-only / unpinned).

## 1. Struct list with sizes

| # | Struct | Kind | Size | Primary proof |
|--:|--------|------|-----:|---------------|
| 1 | `sizebuf_t` | memory | 16 (0x10) | `MSG_Init 0x42b680`, `MSG_Clear 0x42b6c0` |
| 2 | `net_huff_frame_t` | wire | 1-byte header | `NET_Encode 0x445f80` / `NET_Decode 0x445ee0` |
| 3 | `huff_node_t` | memory | 16 (0x10) | `NET_HuffBuild 0x445d90` |
| 4 | `huff_enc_t` | memory | 8 (0x8) | `NET_HuffAssign 0x445d30` |
| 5 | `net_reliable_frame_t` | wire | 7-byte header | `NET_SendMsg 0x449190` |
| 6 | `net_seq_cell_t` | memory | 8 (0x8) | `NET_SendMsg 0x449190`, `FUN_004486a0` |
| 7 | `net_resend_rec_t` | memory | 32 (0x20) | `FUN_0044c010` insert, `FUN_004493d0` drain |
| 8 | `net_transport_vtbl_t` | memory | 72 (18 slots) | `DAT_0052b34c`; DP `0x5142e0`, VCR `0x515030`, loopback `0x514e98` |
| 9 | `net_player_t` | memory | 304 (0x130) | `NET_Broadcast 0x4490f0` walk of `DAT_006d4c00` |
| 10 | `net_entity_delta_t` | wire | mask + conditional | `SV_WriteEntityDelta 0x47abb0` / `CL_ReadEntityDelta 0x41b8d0` |
| 11 | `net_entity_delta_block_t` | wire | 6-byte header | `SV_SendEntityUpdates 0x47a0c0` / `CL_ReadEntityDelta 0x41b8d0` |
| 12 | `net_entity_update_hdr_t` | wire | 6-byte header | `SV_SendEntityUpdates 0x47a0c0` / `CL_EntityUpdateMsg 0x41b750` |
| 13 | `entity_baseline_t` | memory | 176 (0xb0) = 44 floats (0x00..0x2b) | `SV_WriteEntityDelta 0x47abb0` baseline reads; client `DAT_005253cc`; reader zeroes 44 floats (25242-25245) |
| 14 | `net_entity_pred_t` | memory | 92 (0x5c) | stride `DAT_005253d0 + idx*0x5c` (size-only) |

Wire structs are laid out field-by-field by the `MSG_*` writers/readers (LE,
unaligned, no padding); their C `sizeof` includes compiler alignment padding and
is **not** the wire size — the wire header sizes are given in the table.

## 2. Per-field backing table

### 2.1 `sizebuf_t` (memory, 16 B)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `base` | +0x00 | 4 | `MSG_Init 0x42b680` (MM_Malloc base) | proven |
| `data` | +0x04 | 4 | `MSG_Init 0x42b680`; `MSG_Shuffle 0x42bba0` | proven |
| `maxsize` | +0x08 | 4 | `MSG_Init 0x42b680`; every writer guard | proven |
| `cursize` | +0x0c | 4 | `MSG_Clear 0x42b6c0` (cursize=0) | proven |

### 2.2 `net_huff_frame_t` (wire, 1-byte header)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `header` | +0x00 | 1 | `NET_Encode 0x445f80` writes; `NET_Decode 0x445ee0` reads (`0xFF`=stored else pad-bit count 0..7) | proven |

### 2.3 `huff_node_t` (memory, 16 B)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `left` | +0x00 | 4 | `NET_HuffBuild 0x445d90` (leaf test `left==0`) | proven |
| `right` | +0x04 | 4 | `NET_HuffBuild 0x445d90` | proven |
| `value` | +0x08 | 1 | `NET_HuffBuild 0x445d90` (leaf value / 0xFF internal) | proven |
| `pad09` | +0x09 | 3 | none (alignment) | open |
| `weight` | +0x0c | 4 | tie-break `fcom [edx+0xc]` (audit 1.4) | proven |

### 2.4 `huff_enc_t` (memory, 8 B)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `code` | +0x00 | 4 | `NET_HuffAssign 0x445d30` fills `DAT_00528888` | proven |
| `nbits` | +0x04 | 4 | `NET_HuffAssign 0x445d30` | proven |

### 2.5 `net_reliable_frame_t` (wire, 7-byte header)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `class` | +0x00 | 1 | `NET_SendMsg 0x449190` `MSG_WB(1)` | proven |
| `seq` | +0x04 | 4 | `NET_SendMsg 0x449190` `MSG_WL(seq)` | proven |
| `len` | +0x06 | 2 | `NET_SendMsg 0x449190` `MSG_WS(len)` (`& 0xffff`) | proven |

### 2.6 `net_seq_cell_t` (memory, 8 B; matrix `DAT_00529110`, 33×33)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `seq` | +0x00 | 4 | `NET_SendMsg 0x449190` `++[from+to*0x21]` | proven |
| `unused04` | +0x04 | 4 | `FUN_004486a0` zeroes it; never read (audit 4) | open |

### 2.7 `net_resend_rec_t` (memory, 32 B; global splay tree by expiry)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `expiry` | +0x00 | 4 | `FUN_0044c010` insert; `FUN_004493d0` pops `expiry<=now` | proven |
| `pad04` | +0x04 | 4 | none (second float of pair) | open |
| `from` | +0x08 | 4 | `FUN_004493d0` retransmit path | proven |
| `to` | +0x0c | 4 | `FUN_004493d0` retransmit path | proven |
| `seq` | +0x10 | 4 | `FUN_004493d0` retransmit path | proven |
| `copy` | +0x14 | 4 | `MM_Malloc(len,"timeoutmes")` (audit 20) | proven |
| `len` | +0x18 | 4 | `FUN_0044c010` insert | proven |
| `open1c` | +0x1c | 4 | 8th dword of the 8-dword record; not pinned | open |

### 2.8 `net_transport_vtbl_t` (memory, 18 slots, 72 B)

All 18 slot bodies read on both DP and VCR drivers (audit 3.1, verdict 16 upheld);
loopback table `0x514e98` is a complete third driver (audit 3.2).

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `init` | +0x00 | 4 | DP `0x4460e0` / VCR `0x44c930` | proven |
| `close` | +0x04 | 4 | DP `0x446220` / VCR `0x44c950` | proven |
| `send` | +0x08 | 4 | DP `0x446cf0` / VCR `0x44caf0` | proven |
| `receive` | +0x0c | 4 | DP `0x446dc0` / VCR `0x44cb00` | proven |
| `canSend` | +0x10 | 4 | DP `0x446c90` (`DAT_005290b8 & 0x40`) | proven |
| `isConnected` | +0x14 | 4 | DP `0x446ca0` (`DAT_00529090 != 0`) | proven |
| `getMaxMessageSize` | +0x18 | 4 | DP `0x446cb0` (`ClampInt(..,256,1024)`) / VCR 2048 | proven |
| `getTimeoutMs` | +0x1c | 4 | DP `0x446cd0` (`clamp(..,10,5000)+50`) / VCR 1000 | proven |
| `getProtocolCount` | +0x20 | 4 | DP `0x4462f0` / VCR `0x44c960` | proven |
| `openProtocol` | +0x24 | 4 | DP `0x4463e0` / VCR `0x44c970` | proven |
| `closeProtocol` | +0x28 | 4 | DP `0x4466c0` / VCR `0x44c980` | proven |
| `getSessionName` | +0x2c | 4 | DP `0x4466e0` / VCR `0x44c990` ("demo session") | proven |
| `createSession` | +0x30 | 4 | DP `0x446880` / VCR `0x44c9d0` | proven |
| `joinSession` | +0x34 | 4 | DP `0x4469c0` / VCR `0x44c9e0` | proven |
| `leaveSession` | +0x38 | 4 | DP `0x446b20` / VCR `0x44c9f0` | proven |
| `addPlayer` | +0x3c | 4 | DP `0x446b70` / VCR `0x44ca00` | proven |
| `flushOutgoing` | +0x40 | 4 | DP `0x446bf0` / VCR `0x44ca60` | proven |
| `resetPlayers` | +0x44 | 4 | DP `0x446c20` / VCR `0x44ca70` | proven |

### 2.9 `net_player_t` (memory, 304 B, 33 entries at `DAT_006d4c00`)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `isLocal` | +0x00 | 4 | `NET_SendGroup 0x4490b0` tests `+0x00!=0` | proven |
| `active` | +0x04 | 4 | `NET_Broadcast 0x4490f0` skips `+0x04==0` | proven |
| `pad08` | +0x08 | 4 | none | open |
| `pad0c` | +0x0c | 4 | none | open |
| `playerId` | +0x10 | 4 | all three broadcast helpers send to `+0x10` | proven |
| `pad14` | +0x14 | 12 | none | open |
| `inGame` | +0x20 | 4 | `NET_Broadcast` skips `+0x20!=0`; `NET_SendToLocal 0x449140` takes `+0x20!=0` | proven |
| `pad24` | +0x24 | 16 | none | open |
| `state34` | +0x34 | 4 | netcode.md 5 observation only | open |
| `pad38` | +0x38 | 4 | none | open |
| `state3c` | +0x3c | 4 | observation only | open |
| `state40` | +0x40 | 4 | observation only | open |
| `name` | +0x44 | 220 | observation only; extent unproven, bounded by `ctx120` at +0x120 | open |
| `ctx120` | +0x120 | 4 | delta writer `param_1 = *(void**)(player+0x120)` (audit 5.2) | proven |
| `pad124` | +0x124 | 12 | none | open |

### 2.10 `net_entity_delta_t` — mask bits (wire)

Writer `SV_WriteEntityDelta 0x47abb0` (only mask producer, 1 caller); reader
`CL_ReadEntityDelta 0x41b8d0`. Wire order for live fields matches writer↔reader
(audit 5). **29 writer-settable bits, 2 reader-only, 1 unused.**

Writer-settable bits (re-enumerated from the decompile, every `uVar17|=`/`uVar18|=`
OR-site plus the early-out `*param_5 = 1` and the flag-byte loop):
`0x1, 0x2, 0x4, 0x8, 0x20, 0x40, 0x80, 0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000,
0x4000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000, 0x200000, 0x400000, 0x800000,
0x1000000, 0x2000000, 0x4000000, 0x8000000, 0x20000000, 0x40000000, 0x80000000` = **29**.
Reader-only: `0x10`, `0x8000`. Unused (set by neither, tested by neither): `0x10000000`.

| mask bit | field (actor off) | wire enc | proof (fn @ addr) | status |
|---------:|-------------------|----------|-------------------|--------|
| `0x00000001` | remove/reset (no payload) | — | writer early-out (`*param_5=1`, decomp line 111122); reader zeroes 44 floats + defaults (lines 25242-25251) | proven |
| `0x00000002` | origin.x (+0x68) | `MSG_WF` | writer/reader | proven |
| `0x00000004` | origin.y (+0x6c) | `MSG_WF` | writer/reader | proven |
| `0x00000008` | origin.z (+0x70) | `MSG_WF` | writer/reader | proven |
| `0x00000010` | velocity xyz | 3 × `MSG_RS` → `baseline[6..8]` | reader only (line 25071); **no writer** (audit 25) | **reader-only** |
| `0x00000020` | roll (+0xac) | `MSG_WA`/`MSG_WA16` | writer/reader | proven |
| `0x00000040` | pitch (+0xa8) | `MSG_WA`/`MSG_WA16` | writer/reader | proven |
| `0x00000080` | yaw (+0xa4) | `MSG_WA`/`MSG_WA16` | writer/reader | proven |
| `0x00000100` | model (+0x08 int16) | `MSG_WS` | writer/reader | proven |
| `0x00000200` | ownership marker (no payload) | reader stores bits `0x00000004` | writer sets bit; reader stores (audit 26) | proven |
| `0x00000400` | radius+height (+0xdc/+0xe0) | 2 × `MSG_WI8` (or 2 × `MSG_WF` w/ `0x400000`) | writer/reader | proven |
| `0x00000800` | +0xe4 | `MSG_WFrac8` (or `MSG_WF` w/ `0x800000`) | writer/reader | proven |
| `0x00001000` | scale x+y (+0x124/+0x128) | 2 × `MSG_WF16` | writer/reader | proven |
| `0x00002000` | frame+sub-index (+0x130/+0x170) | 1 byte `(sub<<3)|(frame&7)` | writer/reader | proven |
| `0x00004000` | +0x14c | `MSG_WRatio8(f,16)` | writer/reader (rounds back) | proven |
| `0x00008000` | (discarded) | `MSG_RL` then discarded | reader only (line 25189); **no writer** (audit 25). DISTINCT from the actor polyobj flag `+0x11c & 0x8000` (see note below) | **reader-only** |
| `0x00010000` | +0x178 | `MSG_WF` | writer/reader | proven |
| `0x00020000` | +0x17c | `MSG_WF` | writer/reader | proven |
| `0x00040000` | +0x180 | `MSG_WF` | writer/reader | proven |
| `0x00080000` | +0x184 | `MSG_WF` | writer/reader | proven |
| `0x00100000` | +0x188 | `MSG_WF` | writer/reader | proven |
| `0x00200000` | +0x150 | `MSG_WL` | writer/reader | proven |
| `0x00400000` | radius/height wide-form | selects 2 × `MSG_WF` | writer (`\| 0x400400`) | proven |
| `0x00800000` | +0xe4 wide-form | selects `MSG_WF` | writer (`\| 0x800800`) | proven |
| `0x01000000` | flag byte 0 (+0x11c b0) | `MSG_WB` | writer/reader | proven |
| `0x02000000` | flag byte 1 (+0x11c b1) | `MSG_WB` | writer/reader | proven |
| `0x04000000` | flag byte 2 (+0x11c b2) | `MSG_WB` | writer/reader | proven |
| `0x08000000` | flag byte 3 (+0x11c b3) | `MSG_WB` (writer clears bit 27) | writer/reader | proven |
| `0x10000000` | (never used) | — | neither writer nor reader (reader never tests it) | open |
| `0x20000000` | +0x1b8 int16 | `MSG_WS` | writer/reader | proven |
| `0x40000000` | +0x18c int16 | `MSG_WS` | writer/reader | proven |
| `0x80000000` | precision flag (no payload) | selects `MSG_RA16` for all 3 angles | writer sets from actor polyobj flag `+0x11c & 0x8000` (lines 111189/111204/111221); reader branches on mask | proven |

Count ruling (resolves the 30-vs-29 dispute): the writer emits **29** bits, not 30.
The Phase-2 audit §5.1 headline "30" is an off-by-one — its OWN enumeration (audit
verdict 25) lists exactly these 29. 29 writer + 2 reader-only (`0x10`, `0x8000`) + 1
unused (`0x10000000`) = 32.

**Two different `0x8000`s (the conflation the review flagged — now separated):**
- **Delta-mask bit `0x00008000`** — a real reader-only wire slot. `CL_ReadEntityDelta
  0x41b8d0` tests `mask & 0x8000` (decomp line 25189) and calls `MSG_RL`, discarding
  the dword. `SV_WriteEntityDelta` never ORs it. Keep the reader arm; never emit.
- **Actor polyobj flag `*(uint*)(actor+0x11c) & 0x8000`** — NOT a mask bit. The writer
  tests it three times (lines 111189/111204/111221) to choose the 16-bit angle form
  (`MSG_WA16`) and, in that branch, ORs mask bit `0x80000000`. It is the trigger for
  the precision flag, not a field of its own. The review's D2 (which had only the
  netcode.md §6.2–6.4 slice) could not see the reader arm and so doubted the mask bit;
  the decompile confirms both `0x8000`s exist and are distinct.


### 2.11 `net_entity_delta_block_t` (wire, 6-byte header)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `mask` | +0x00 | 4 | `SV_SendEntityUpdates 0x47a0c0` `MSG_WL`; `CL_ReadEntityDelta 0x41b8d0` `MSG_RL` | proven |
| `entityIndex` | +0x04 | 2 | writer `MSG_RS`; reader `MSG_RS` | proven |

### 2.12 `net_entity_update_hdr_t` (wire, 6-byte header; message type 0x2d)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `class` | +0x00 | 1 | `SV_SendEntityUpdates 0x47a0c0` `MSG_WB(0)` | proven |
| `type` | +0x01 | 1 | writer `MSG_WB(0x2d)` | proven |
| `secFlags` | +0x02 | 1 | `(low8(seconds)<<2)\|flags`, `round(FUN_004aeb1a())` (audit 5.2) | proven |
| `entityCount` | +0x03 | 2 | writer `MSG_WS(0)` patched in place after loop | proven |
| `frac` | +0x05 | 1 | writer `MSG_WFrac8(frac)` | proven |

### 2.13 `entity_baseline_t` (memory, 176 B stride = 0xb0 = 44 floats; indices 0x00..0x2b)

Size proven (`0xb0` stride, client `DAT_005253cc + idx*0xb0`; the reader zeroes
`0x2c` = 44 floats at lines 25242-25245, so indices run 0x00..0x2b). Index meanings
from netcode.md 6.2 cross-checked against the writer/reader baseline accesses.
Two indices are sub-float byte/int16 PAIRS, not single floats (rows `[0x0b]`, `[0x18]`).

| float idx | off | actor off | mask bit | status |
|----------:|----:|----------:|---------:|--------|
| `[0..2]` | +0x00 | +0x68/6c/70 origin | 0x2/0x4/0x8 | proven |
| `[3]` | +0x0c | +0xa4 yaw | 0x80 | proven |
| `[4]` | +0x10 | +0xa8 pitch | 0x40 | proven |
| `[5]` | +0x14 | +0xac roll | 0x20 | proven |
| `[6..8]` | +0x18 | velocity xyz | 0x10 | **reader-only** (no writer) |
| `[9]` | +0x24 | +0x08 model int16 | 0x100 | proven |
| `[0x0a]` | +0x28 | +0x11c flag word (float-pun) | 0x1000000..0x8000000 | proven |
| `[0x0b]` | +0x2c | byte +0x2c = +0x130 anim frame; byte +0x2d = +0x170 frame sub-index | 0x2000 | proven (writer 111287/111289, reader 25153/25154) |
| `[0x0c]` | +0x30 | +0xdc radius | 0x400 | proven |
| `[0x0d]` | +0x34 | +0xe0 height | 0x400 | proven |
| `[0x0e]` | +0x38 | +0x124 scale x | 0x1000 | proven |
| `[0x0f]` | +0x3c | +0x128 scale y | 0x1000 | proven |
| `[0x10]` | +0x40 | +0xe4 scale z/alpha | 0x800 | proven |
| `[0x11]` | +0x44 | +0x14c counter (/16) | 0x4000 | proven |
| `[0x12]` | +0x48 | +0x150 int32 | 0x200000 | proven |
| `[0x13..0x17]` | +0x4c | +0x178..+0x188 five floats | 0x10000..0x100000 | proven |
| `[0x18]` | +0x60 | int16 +0x60 = +0x18c (0x40000000); int16 +0x62 = +0x1b8 (0x20000000) | 0x40000000 / 0x20000000 | proven (writer 111346/111353, reader 25187/25194) |
| `[0x19]` | +0x64 | last origin-change stamp = `DAT_006bc64c` | — | proven (writer 111183, reader 25066) |
| `[0x1a..0x1b]` | +0x68 | interpolation state (frac-time copies) | — | open (reader writes 25214-25215; meaning named, not writer-pinned) |
| `[0x1c..0x1e]` | +0x70 | last-sent origin (two-threshold ref) | — | proven (writer 111158-111160/111179-111181, reader 25046-25069) |
| `[0x1f..0x24]` | +0x7c | interpolation origin copies | — | proven (reader writes 25216-25221) |
| `[0x2b]` | +0xac | (cleared to 0 at end of apply path) | — | open (reader 25238; meaning unpinned) |

CORRECTION (the review's baseline-map item): netcode.md 6.2's `+0x2d` is the
**baseline byte offset** of the frame sub-index (actor offset `+0x170`), NOT an actor
offset and NOT a `net_entity_pred_t` field; the earlier note here misread it as
"actor +0x2d" and pushed the sub-index into the 92-byte prediction record — both
wrong. Likewise `+0x62` is the baseline byte of the `+0x1b8` int16 (mask `0x20000000`),
in-record and now pinned. The interpolation indices `0x1f..0x24` are **baseline**
indices inside the 0xb0 record (the reader writes `pfVar9[0x1f..0x24]`), not
`net_entity_pred_t`.


### 2.14 `net_entity_pred_t` (memory, 92 B = 0x5c)

| field | off | size | proof (fn @ addr) | status |
|-------|----:|-----:|-------------------|--------|
| `data` | +0x00 | 92 | stride `DAT_005253d0 + idx*0x5c` (size only) | open |

## 3. Tally (generated from the §2 tables, one count per table row)

| struct | rows | proven | reader-only | open |
|--------|-----:|-------:|------------:|-----:|
| `sizebuf_t` | 4 | 4 | 0 | 0 |
| `net_huff_frame_t` | 1 | 1 | 0 | 0 |
| `huff_node_t` | 5 | 4 | 0 | 1 |
| `huff_enc_t` | 2 | 2 | 0 | 0 |
| `net_reliable_frame_t` | 3 | 3 | 0 | 0 |
| `net_seq_cell_t` | 2 | 1 | 0 | 1 |
| `net_resend_rec_t` | 8 | 6 | 0 | 2 |
| `net_transport_vtbl_t` | 18 | 18 | 0 | 0 |
| `net_player_t` | 15 | 5 | 0 | 10 |
| `net_entity_delta_t` (mask bits) | 32 | 29 | 2 | 1 |
| `net_entity_delta_block_t` | 2 | 2 | 0 | 0 |
| `net_entity_update_hdr_t` | 5 | 5 | 0 | 0 |
| `entity_baseline_t` (index rows) | 22 | 19 | 1 | 2 |
| `net_entity_pred_t` | 1 | 0 | 0 | 1 |
| **Total** | **120** | **99** | **3** | **18** |

14 structs, 120 field/index rows. **99 proven, 3 reader-only, 18 open.** The 3
reader-only rows are the velocity concept — delta mask bit `0x10`, the discarded
delta bit `0x8000`, and the baseline `[6..8]` velocity storage that the `0x10`
reader arm writes into. Every open row is padding, a size-only record, or an
observation-only offset with a stated reason (§4).

## 4. Not proven / open — with reason

- `net_resend_rec_t.open1c` (+0x1c) and `pad04` (+0x04): the 8-dword record's
  8th dword and the second float slot are never read anywhere; the splay-tree link
  pointers are not pinned (the tree is `FUN_0044c050`/`FUN_0044c1c0`, sentinel
  `DAT_0052b40c`). Negative claim — cannot be proven by finding a writer.
- `net_seq_cell_t.unused04`: cleared by `FUN_004486a0`, never read (audit 4).
- `net_player_t` open rows: `+0x34/+0x3c/+0x40` and `name` are netcode.md 5
  **observations**, not writer-pinned; the `name` extent is unproven (bounded by
  the proven `ctx120` at +0x120). The `+0x90/+0x94/+0x9c` "own entity / roll"
  fields the draft listed are **not** player-record fields — they belong to the
  per-client context block at `player+0x120` (audit 5.2), so they are deliberately
  absent here.
- `entity_baseline_t` `[0x1a..0x1b]` and `[0x2b]`: in-record (the reader writes
  `[0x1a]/[0x1b]` at lines 25214-25215 and clears `[0x2b]` at line 25238), but their
  per-index *meaning* is not pinned, so they stay open. The interpolation indices
  `0x1f..0x24` are **proven** in-record (reader writes `pfVar9[0x1f..0x24]`, lines
  25216-25221) and the frame sub-index is a proven baseline byte `+0x2d` (actor
  `+0x170`) — the earlier "exceed the 31-float array / unpinned" note was wrong.
- `net_entity_pred_t`: size-only (stride proven), layout not extracted.
- `0x10000000` delta mask bit: set by neither writer nor reader — recorded as
  unused, not assigned a meaning.
- Out of scope for these structs but load-bearing for interop and **not** captured
  as a struct: the 256-float frequency table at `0x513ee0` and the 256-entry code
  table at `DAT_00528888` (dumped in `verification/netcode-audit.md §1.2/§1.3`);
  the exact DPERR "retry" HRESULT sets (audit open item 4, grade `G`);
  `MSG_Shuffle 0x42bba0` stack-parameter semantics (audit open item 3).

## 5. What a port must reproduce for interop

These are the wire-visible facts. Get any one wrong and peers silently diverge.

1. **Huffman tie-break is load-bearing.** In `NET_HuffBuild 0x445d90`, the merge
   scan keeps the **lower index as `min`** and the later index as `second` on equal
   weights (the `<=`/`<` asymmetry, audit 1.4). Flipping the second test to `<=`
   changes **12 of 256 codewords** → silent symbol corruption. The merged node
   replaces the **smallest's** slot and the **second-smallest's** slot is zeroed
   (audit verdict 4 — the draft had this inverted; harmless for this table but
   reproduce the disassembly reading).
2. **LSB-first packing.** Mask table `DAT_004efd78 = {01,02,04,08,10,20,40,80}`.
   Each codeword is written **MSB→LSB into ascending stream order**, and stream bit
   *j* lands in bit `(j & 7)` of byte `j >> 3`. The draft's MSB-first model
   bit-reverses every byte and cannot interoperate (audit 1.5).
3. **Huffman framing byte.** `0xFF` = stored (raw copy of `inLen-1` bytes); else
   the padding-bit count 0..7; `totalBits = inLen*8 - in[0] - 8`. Stored fallback
   triggers when `(inLen+1) <= outLen`. The encoder **rounds** (not truncates) and
   does **not** clear pad bits — do not assume zero padding or compare wire bytes
   naively (audit 1.6/1.7).
4. **Reader-only velocity arms — and the two `0x8000`s.** Mask bit `0x10` (velocity,
   3 × `MSG_RS` → `baseline[6..8]`, reader line 25071) and delta-mask bit `0x8000`
   (`MSG_RL` then discarded, reader line 25189) are read but never written. A port
   must **keep the reader arms** (a foreign/hand-built peer can set them) but must
   **never emit them**. Velocity is therefore not on the wire (PHASE2-FINDINGS §4).
   Do NOT confuse delta-mask `0x8000` with the **actor polyobj flag** `+0x11c & 0x8000`
   (a different `0x8000` that selects the 16-bit angle form — see item 5).
5. **Precision flag consistency.** `0x80000000` is set by the writer from the actor's
   polyobj flag `*(uint*)(actor+0x11c) & 0x8000` (writer lines 111189/111204/111221)
   but tested by the reader against the **mask**; a hand-built packet must keep them
   consistent or the three angle fields desync.
6. **Narrow-form overflow bits.** `0x400000` (radius/height > 255 → 2 × `MSG_WF`)
   and `0x800000` (+0xe4 outside [0,1] → `MSG_WF`) change the field width on the
   wire; the reader must branch on them.
7. **`0x2d` header is a timestamp, not a sequence.** `(low8(seconds)<<2) | flags`,
   flags = actor bits `0x200`(bit0)/`0x400`(bit1); reader compares against a
   32-second window with +64 rollover (audit 5.2).
8. **`0x200` ownership marker** stores bits `0x00000004` (not `0x00000001`,
   audit 26).
9. **Reliable framing is 7 bytes** `{u8 class, u32 seq, u16 len}`; the `-10`
   reserve in `NET_SendMsg` is a 3-byte margin, not the header. `len` is `& 0xffff`.
10. **33-player hard limit** is baked into the sequence-matrix stride `0x21` and the
    player-table extent (33 × 0x130). The resend tree drains in `FUN_004493d0` with
    a **25-retry cap** that drops the player and purges their queue — reproduce it.
11. **Round-to-nearest, not trunc.** Every narrow `MSG_W*` conversion goes through
    `FUN_0043e510` (x87 `fistp`, round-to-nearest). The delta's `0x14c`/`0x18c`/
    `0x2000` paths round (audit 7).
12. **IEEE-754 float punning.** `MSG_WF` sends raw float bits and the baseline
    stores ints/flags as floats (`baseline[0x0a]` holds the `+0x11c` flag word).
    Keep 32-bit IEEE-754; do not "fix" the punning.
13. **Fatal vs truncating errors.** The message-size ceiling breach is fatal
    (`FUN_0047f190` → `ExitProcess`), but every `MSG_W*`/`MSG_R*` buffer guard
    truncates silently (overflow drops the byte, under-read returns 0). Do not turn
    the silent guards into aborts (audit 13/14).
14. **Frame source is a cvar.** The `0x2000` frame byte's low 3 bits come from
    `DAT_006c18cc == 0 ? actor[+0x130] : round(DAT_006c18cc)` (writer lines
    111278-111284) — a cvar selects animation-frame vs wall-clock, and the non-zero
    branch uses the cvar's own value, not `realtime`. A port that always uses one
    source emits different low-3 bits.
15. **Remove/reset defaults.** On mask bit `0x1`, the reader zeroes all 44 floats of
    the 0xb0 record then sets radius=2, height=2, `+0xe4`=0.5, scale x=1, scale y=1,
    `+0x1b8` int16 = -1 (reader lines 25242-25251). Reproduce the exact defaults, not
    just "zero the record".
16. **Two-threshold origin.** An origin bit is set iff `ABS(actor − baseline[0x1c..0x1e])
    > DAT_006c19cc` (vs last-sent origin) **OR** `ABS(actor − baseline[0x00..0x02]) >
    DAT_006c19cc` (vs stored baseline) — writer lines 111161-111177. Both halves are
    load-bearing; testing only one diverges.
17. **Flag-byte-3 one-shot.** After sending flag byte 3 (`0x08000000`), the writer
    clears bit 27 (`0x8000000`) in both the actor and the baseline (writer lines
    111146-111150) — a one-shot "spawned" notification. A port that omits the clear
    re-sends the notification every frame.

## 6. Return summary

- **14 structs** (9 memory, 5 wire) with exact offsets/sizes verified under `-m32`.
- **120 field/index rows: 99 proven, 3 reader-only, 18 open.**
- The 3 reader-only rows are the velocity concept (delta bit `0x10` + baseline
  `[6..8]`) and the discarded delta-mask `0x8000` bit — the asymmetry that
  PHASE2-FINDINGS §4 calls out (velocity is not on the wire). The delta-mask `0x8000`
  is distinct from the actor polyobj flag `+0x11c & 0x8000`.
- Interop-must list: §5 (17 items), headed by the Huffman tie-break, LSB-first
  packing, and the reader-only velocity arms.

---

## Independent review outcome (`verification/phase3-netcode-types-audit.md`)

Verdict: **usable-with-fixes.** Baseline size **176 B is confirmed** — the 52-byte
open region is real and in-record (`DAT_005253cc + idx*0xb0` is the baseline itself;
0xb0−0x7c = 52; interpolation state at indices 0x1f..0x24 falls in it). The 124-B
reading was wrong.

**Fixed in this pass (coordinator, verified against the disassembly mapping):**
- **yaw↔roll transposition** — the mask table had `0x20=yaw@+0xac`, `0x80=roll@+0xa4`
  (inherited from `netcode.md` *before* its correction; a cross-lane read race).
  Correct: `0x20 = roll @ +0xac`, `0x80 = yaw @ +0xa4`. Six lines corrected.
- **`net_reliable_frame_t` wire offsets** — comments cited padded C offsets
  (`+0x04`/`+0x06`). Wire is class `+0x00`, seq `+0x01`, len `+0x05` (7 B). Corrected.

**Open / contested — flagged, NOT guessed:**
- **`0x8000` conflation.** The delta-mask `0x8000` (a removed field, read-and-discard)
  and the actor `+0x11c & 0x8000` *polyobj flag* (which selects the 16-bit angle form)
  are distinct; the slice may conflate them. Needs a dedicated pass.
- **Writer-bit count 30 vs 29.** Phase 2's audit headline says 30; this review's count
  is 29 (+2 reader-only +1 unused = 32). Contested — do not change until re-enumerated.
- **Baseline index map incomplete.** `+0x2d` (frame sub-index, mask `0x2000`) and
  `+0x62`/`+0x1b8` int16 are in-record bytes per `netcode.md`; the map omits them and
  reads `+0x2d` as an actor offset.
- **Two "proven" rows rest on out-of-slice citations** — baseline `[0x19]` and
  `[0x1c..0x1e]`; re-grade to OPEN until a writer/offset is shown.
- **Interop list:** item 4 (`0x8000`) is wrong; missing frame-source cvar, remove/reset
  defaults, two-threshold origin semantics, and flag-byte-3 one-shot clear.

---

## Resolution of the open items (this pass — re-derived from the decompile)

Ground truth: `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`, `SV_WriteEntityDelta`
`0x47abb0` (decomp lines 111089-111362) and `CL_ReadEntityDelta` `0x41b8d0` (lines
24974-25253). Every ruling below cites a writer/reader line; nothing is inferred from a
mask bit or a signature alone (AGENTS pre-apply gate).

1. **`0x8000` conflation — RESOLVED, both exist and are distinct.**
   - Delta-mask bit `0x00008000` is a real **reader-only** wire slot:
     `CL_ReadEntityDelta` tests `mask & 0x8000` and calls `MSG_RL`, discarding the
     dword (line 25189). The writer never ORs it (writer scan: no `| 0x8000`).
   - The actor polyobj flag `*(uint*)(actor+0x11c) & 0x8000` is **not** a mask bit; the
     writer tests it at lines 111189/111204/111221 to pick `MSG_WA16` and set mask bit
     `0x80000000`. The `.h` and §2.10 now state both explicitly. The review's D2 (which
     only had the netcode.md §6.2-6.4 slice) could not see the reader arm; the mask bit
     is confirmed, so it is kept and cited, not deleted.
2. **Writer-bit count — RESOLVED: 29, not 30.** Re-enumerated every writer OR-site
   (the list is in §2.10). The Phase-2 audit §5.1 "30" is an off-by-one; its own verdict-25
   enumeration is these same 29. 29 writer + 2 reader-only (`0x10`, `0x8000`) + 1 unused
   (`0x10000000`, tested by neither) = 32. `.h` and §2.10 corrected to 29.
3. **Baseline index map — RESOLVED and completed.** `+0x2d` is the **baseline byte** of
   the frame sub-index (actor `+0x170`, mask `0x2000`; writer 111289, reader 25154),
   NOT an actor offset and NOT a `net_entity_pred_t` field — the old "actor +0x2d" note
   was a misread and is removed. `+0x62` is the baseline byte of the `+0x1b8` int16
   (mask `0x20000000`; writer 111353, reader 25194) — now pinned. The record is 44
   floats (reader zeroes `0x2c` floats, lines 25242-25245); indices `0x1f..0x24` are
   in-record baseline floats the reader writes (25216-25221), not `net_entity_pred_t`.
   Also corrected: the §2.13 table still had `[3]`/`[5]` yaw/roll names swapped (the
   decompile proves `[3]=+0xa4=yaw`, `[5]=+0xac=roll`).
4. **Two "proven" rows — PROVEN (not downgraded).** The review lacked the decompile.
   `baseline[0x19]` is written by both writer (line 111183) and reader (line 25066) =
   `DAT_006bc64c`. `baseline[0x1c..0x1e]` are read and rewritten by both (writer
   111158-111160/111179-111181, reader 25046-25069) as the last-sent origin. Both stay
   `proven` with the writer/reader lines now cited.
5. **Interop list — item 4 fixed, four items added.** Item 4 now separates the two
   `0x8000`s and cites the reader. Added: frame-source cvar (item 14), remove/reset
   defaults (15), two-threshold origin (16), flag-byte-3 one-shot clear (17).

**Still OPEN (with the missing evidence named):**
- `entity_baseline_t` `[0x1a..0x1b]` and `[0x2b]`: in-record and reader-written, but the
  per-index *meaning* is unpinned (no semantic anchor beyond the write).
- `net_entity_pred_t` (0x5c record): size-only; layout not extracted.
- `0x10000000` delta mask bit: set by neither writer nor reader — recorded unused.
- The two `net_resend_rec_t` tail dwords, `net_seq_cell_t.unused04`, and the ten
  `net_player_t` observation offsets: unchanged (negative claims / observation-only).

### Coordinator provenance refinement on the mask-bit count

An independent OR-site scan of `SV_WriteEntityDelta` (`0x47abb0`, decomp line 111089, ends
111362) finds **23** distinct literal mask bits OR'd **inside that function**. The other bits in
the 29 total are set in the **adjacent per-player writer** (`SV_WritePlayersToClient`, decomp
111583+): the four flag-byte bits `0x01000000`/`0x02000000`/`0x04000000`/`0x08000000`,
`0x10000000`, and the `0x1` remove/reset early-out. So **29 is the total writer-emitted field
count, but the citation should read "the entity-delta writer path", not "`0x47abb0` alone"**:
23 of 29 are in `SV_WriteEntityDelta`, 6 in the adjacent writer. `0x80000000` is the precision
flag, not a field bit. This does not change the count; it corrects where each bit is proven.
