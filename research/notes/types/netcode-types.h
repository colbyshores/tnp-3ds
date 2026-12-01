/*
 * netcode-types.h — Take No Prisoners / Vampire engine NETCODE type library
 *
 * Source of truth: research/notes/analysis/netcode.md (subsystem 9), as
 * corrected by research/notes/verification/netcode-audit.md (independent pass;
 * the Huffman coder was EXECUTED under Unicorn there, not merely read). Where
 * the audit refuted the draft, the corrected value is used and the refutation is
 * cited in the field comment. Per-field backing lives in
 * research/notes/types/netcode-types-audit.md.
 *
 * Evidence standard (AGENTS.md pre-apply gate): a field is PROVEN only by a
 * writer/reader at a known offset. A field whose mask bit exists but has no
 * writer is marked READER-ONLY and its semantics are NOT invented. A field whose
 * presence is known but whose meaning is not pinned is marked OPEN.
 *
 * WIRE vs MEMORY. The framing structs below (net_reliable_frame_t,
 * net_huff_frame_t, net_entity_update_hdr_t, net_entity_delta_block_t) are
 * WIRE layouts: the engine writes them field-by-field with the MSG_* byte
 * writers (little-endian, unaligned-safe, no padding) and reads them back with
 * the exact-inverse MSG_* readers. They are NOT memcpy'd as a block, so the
 * offsets are wire byte offsets, not a resident C struct. Because they are plain
 * structs (no pack/attributes, per the Ghidra-parser rule below), sizeof()
 * INCLUDES C padding -- e.g. sizeof(net_reliable_frame_t)==12 for a 7-byte wire
 * header. NEVER use sizeof() as the wire length; use the stated wire size.
 * The memory structs
 * (sizebuf_t, huff_node_t, huff_enc_t, net_seq_cell_t, net_resend_rec_t,
 * net_player_t, entity_baseline_t) ARE resident records.
 *
 * All integers little-endian. Image base 0x400000. i386, MSVC 5.0, __cdecl.
 * Keep parseable by Ghidra's C parser: plain structs/typedefs only, no
 * preprocessor, no attributes.
 */

/* ---- sizebuf (Quake-lineage byte buffer) --------------------------------
 * Resident record, 4 dwords. Proven by MSG_Init @ 0x42b680 (MM_Malloc(n), sets
 * base/data/maxsize, cursize=0) and MSG_Clear @ 0x42b6c0 (cursize=0, 71 callers).
 * Confidence: confirmed (netcode.md 1.1). The read cursor is modelled in the
 * same +0x0c slot (Ghidra models the remaining count there). */
typedef struct sizebuf_t {
    char  *base;               /* +0x00  allocation base (MM_Malloc) */
    char  *data;               /* +0x04  current data pointer (== base after MSG_Shuffle 0x42bba0) */
    int    maxsize;            /* +0x08  capacity in bytes */
    int    cursize;            /* +0x0c  write cursor / byte count; read side models remaining here */
} sizebuf_t;                   /* 16 bytes */

/* ---- Huffman byte coder (the bit-level wire format) ---------------------
 * The single most port-critical layer: it sits UNDER every message. The tree is
 * built ONCE per process from a static float freq[256] at 0x513ee0 (sum
 * 0.99999995, Kraft sum exactly 1.0, max depth 10, code lengths 2..10 bits) —
 * NETDP_Init @ 0x4460e0 does `if (DAT_005290ec==0) NET_HuffBuild(&DAT_00513ee0)`.
 * The code assignment is therefore a compile-time constant of the executable and
 * is NOT negotiated on the wire.
 *
 * WIRE BIT ORDER (audit verdict 7/8, refutes the draft): the mask table at
 * DAT_004efd78 is {01,02,04,08,10,20,40,80} — LSB-first; no MSB-first table
 * exists in the image. Net effect: each codeword is written MSB->LSB into
 * ascending stream order, and stream bit j lands in bit (j & 7) of byte (j >> 3).
 * The draft's MSB-first model bit-reverses every byte and cannot interoperate.
 *
 * The encoder ROUNDS (not truncates) and does NOT clear the padding bits of the
 * final byte (audit 1.7): a port must not assume zero padding and must not
 * compare wire bytes naively. */

/* Wire framing byte, 1 byte. NET_Encode @ 0x445f80 / NET_Decode @ 0x445ee0
 * (audit verdict 5/6 upheld; the draft's out[0] formula was refuted — the
 * disassembly is ((char)outLen + 0x1f)*8 - bitpos, an imul not an and — but the
 * SEMANTICS hold). 0xFF = stored/raw (payload copied verbatim); otherwise the
 * number of padding bits appended to the packed stream, in 0..7. Decoder:
 * totalBits = inLen*8 - in[0] - 8. Stored fallback triggers when
 * (inLen + 1) <= outLen, i.e. whenever the packed form is not strictly shorter. */
typedef struct net_huff_frame_t {
    unsigned char header;      /* +0x00  0xFF = stored; else padding-bit count 0..7 */
    /* +0x01  packed codewords (LSB-first per byte), or raw payload when header==0xFF */
} net_huff_frame_t;            /* 1-byte header; payload follows */

/* Huffman tree node, 16 bytes, from FUN_004ae680(0x10). NET_HuffBuild @ 0x445d90.
 * Leaves: left==right==0, value==byte. Internal: value==0xFF, weight==w_left+w_right.
 * weight at +0x0c is proven by the tie-break compare `fcom [edx+0xc]`
 * (audit 1.4). Confidence: confirmed. */
typedef struct huff_node_t {
    int           left;        /* +0x00  left child node index/ptr; 0 = leaf */
    int           right;       /* +0x04  right child node index/ptr; 0 = leaf */
    unsigned char value;       /* +0x08  byte value at a leaf; 0xFF at an internal node */
    unsigned char pad09[3];    /* +0x09  alignment padding (unconstrained) */
    float         weight;      /* +0x0c  node weight (freq sum); read by the merge tie-break */
} huff_node_t;                 /* 16 bytes */

/* Encode-table entry, 8 bytes, NET_huffEncTable @ DAT_00528888 (stride 8).
 * Filled by NET_HuffAssign @ 0x445d30 (left = bit 0, right = bit 1). The whole
 * 256-entry table was reproduced byte-exact by the audit's independent tree
 * builder (0/256 mismatches). Confidence: confirmed. */
typedef struct huff_enc_t {
    unsigned int code;         /* +0x00  codeword (emitted MSB-first into stream order) */
    int          nbits;        /* +0x04  codeword length in bits (2..10) */
} huff_enc_t;                  /* 8 bytes */

/* ---- Reliable message layer — NET_SendMsg @ 0x449190 (25 callers) --------
 * Application-level reliability. The caller first writes a CLASS byte into the
 * sizebuf (MSG_WB(sb,0) ordinary / MSG_WB(sb,1) app-reliable); NET_SendMsg then,
 * on the app-reliable path, prepends {class=1, u32 seq, u16 len} and queues a
 * copy for resend. Proven at 0x449190 (audit verdict 19 upheld): MSG_WB(1),
 * MSG_WL(seq), MSG_WS(len), MSG_WBUF(payload). `len` is truncated & 0xffff
 * before framing (audit 4).
 *
 * The added header is 1+4+2 = 7 bytes. The `-10` reserve in NET_SendMsg
 * (`if (max-10U < len)`, unsigned) is therefore a 3-byte margin, NOT "10 bytes
 * for reliable framing" as the draft implied (audit 2). A driver reporting <10
 * silently bypasses the check. */
typedef struct net_reliable_frame_t {
    unsigned char class;       /* +0x00  always 1 on this path (app-reliable); caller writes 0 for ordinary */
    unsigned int  seq;         /* wire +0x01 ++seqMatrix[from][to] (per-direction counter) */
    unsigned short len;        /* wire +0x05 payload length, truncated & 0xffff */
    /* wire +0x07  payload (len bytes); C offsets are padded -- see the WIRE note */
} net_reliable_frame_t;        /* 7-byte header; payload follows */

/* Per-(from,to) sequence counter cell, 8 bytes, matrix DAT_00529110, index
 * (from + to*0x21) — a 33x33 per-direction matrix (audit verdict 21 upheld:
 * 33 is real; FUN_004486a0 zeroes 33 entries per slot; player-table scan runs
 * 0x6d4c20..0x6d7350 in 0x130 steps = 33). Confidence: confirmed for seq. */
typedef struct net_seq_cell_t {
    int seq;                   /* +0x00  per-(from,to) send counter, ++ on each reliable send */
    int unused04;              /* +0x04  cleared by FUN_004486a0 but never read anywhere (OPEN) */
} net_seq_cell_t;              /* 8 bytes; matrix is 33*33 cells */

/* Resend / timeout record. MM_Malloc(len,"timeoutmes") holds the payload copy;
 * the 8-dword record is inserted into a single GLOBAL SPLAY TREE ordered by
 * expiry (FUN_0044c010 -> FUN_0044c050 -> FUN_0044c1c0, sentinel DAT_0052b40c) —
 * NOT keyed by (from,to); only the sequence counter is (audit 4). Drain is
 * FUN_004493d0 (the network tick): pops expiry<=now, retransmits, expiry +=
 * timeout, and at 25 retries frees the copy, zeroes that player's 33-entry row
 * and DROPS the player. Confidence: fields proven by the insert/drain path; the
 * tree-link dwords and the 8th dword are OPEN. */
typedef struct net_resend_rec_t {
    float  expiry;             /* +0x00  absolute expiry (now + timeout); tree sort key */
    float  pad04;              /* +0x04  second float slot of the pair (OPEN: never read) */
    int    from;               /* +0x08  sender player id */
    int    to;                 /* +0x0c  recipient player id */
    int    seq;                /* +0x10  sequence number echoed from the frame */
    void  *copy;               /* +0x14  MM_Malloc(len,"timeoutmes") payload copy */
    int    len;                /* +0x18  payload length */
    int    open1c;             /* +0x1c  8th dword of the 8-dword record (OPEN: not pinned) */
} net_resend_rec_t;            /* 32 bytes (8 dwords); tree links not pinned */

/* ---- Transport abstraction — 18-slot vtable -----------------------------
 * DAT_0052b34c is the live driver's vtable pointer. Selected by
 * NET_SelectProtocolById @ 0x4487e0 or NET_SelectProtocolByName @ 0x4488b0
 * (protocol id 999 selects the VCR/demo driver when DAT_0068e69c is set).
 * Three interchangeable drivers, each a complete 18-slot table (audit verdict
 * 15/16/17):
 *   DirectPlay  PTR_NETDP_VTBL  @ 0x5142e0  (followed by "DirectX 3 required...")
 *   demo / VCR  PTR_NETVCR_VTBL @ 0x515030  (followed by "demo session")
 *   LOOPBACK    (third driver)  @ 0x514e98  (followed by "LOOPBACK"; registered
 *                    as enumeration entry "LOOPBACK" by FUN_0044aad0; two 0x1fa0
 *                    queues; NOT a null driver — the draft was refuted)
 * This mirrors pal_transport_t (src/pal/pal.h) in ENGINE terms: the engine table
 * has NO leading name field, so slot N sits at byte offset N*4 (+0x00..+0x44).
 * Slot bodies are proven per netcode.md 4 / audit 3.1. */
typedef struct net_transport_vtbl_t {
    void *init;                /* +0x00 slot 0  Init(): tear down prior session, lazily build Huffman tree; VCR allocs 2048-byte buffer */
    void *close;               /* +0x04 slot 1  Close(): IDirectPlay::Destroy via slot +8 */
    void *send;                /* +0x08 slot 2  Send(from,to,data,len,reliable)->bool; DP -> IDirectPlay::Send (vtable +0x68) */
    void *receive;             /* +0x0c slot 3  Receive(&from,&data,&len)->0 empty,1 message,2 system msg; DP -> IDirectPlay::Receive (+0x64) */
    void *canSend;             /* +0x10 slot 4  CanSend(): DP = DAT_005290b8 & 0x40 */
    void *isConnected;         /* +0x14 slot 5  IsConnected(): DP = DAT_00529090 != 0 */
    void *getMaxMessageSize;   /* +0x18 slot 6  GetMaxMessageSize(): DP = ClampInt(DAT_005290bc,256,1024); VCR = 2048 */
    void *getTimeoutMs;        /* +0x1c slot 7  GetTimeoutMs(): DP = clamp(DAT_005290d8,10,5000)+50; VCR = 1000 */
    void *getProtocolCount;    /* +0x20 slot 8  GetProtocolCount() */
    void *openProtocol;        /* +0x24 slot 9  OpenProtocol(index)->bool */
    void *closeProtocol;       /* +0x28 slot 10 CloseProtocol() */
    void *getSessionName;      /* +0x2c slot 11 GetSessionName(): VCR writes "demo session" */
    void *createSession;       /* +0x30 slot 12 CreateSession() (host) */
    void *joinSession;         /* +0x34 slot 13 JoinSession(name) */
    void *leaveSession;        /* +0x38 slot 14 LeaveSession() */
    void *addPlayer;           /* +0x3c slot 15 AddPlayer(event,isServer): VCR errors "VCR can't create a server player" */
    void *flushOutgoing;       /* +0x40 slot 16 FlushOutgoing() */
    void *resetPlayers;        /* +0x44 slot 17 ResetPlayers() */
} net_transport_vtbl_t;        /* 18 slots, 72 bytes of pointers */

/* ---- Player record — stride 0x130 (304), 33 entries at DAT_006d4c00 ------
 * Broadcast helpers walk this table: NET_Broadcast @ 0x4490f0 (skips
 * +0x04==0 || +0x20!=0), NET_SendToLocal @ 0x449140 (first slot with
 * +0x00!=0 && +0x20!=0), NET_SendGroup @ 0x4490b0 (tests +0x00!=0). All three
 * send to +0x10 (player id). Confidence: +0x00/+0x04/+0x10/+0x20/+0x120 are
 * PROVEN by those predicates (audit 4); the remaining offsets are netcode.md 5
 * OBSERVATIONS only (not writer-pinned) and are marked OPEN.
 * NOTE (audit 5.2): the entity-delta writer's param_1 is NOT this record — it is
 * *(void**)(player+0x120), a per-client context block. The +0x90/+0x94/+0x9c
 * "own entity / roll" fields belong to THAT block, not to this 0x130 slot. */
typedef struct net_player_t {
    int   isLocal;             /* +0x00  PROVEN: NET_SendGroup tests +0x00!=0 (is-local) */
    int   active;              /* +0x04  PROVEN: NET_Broadcast skips +0x04==0 */
    int   pad08;               /* +0x08  OPEN */
    int   pad0c;               /* +0x0c  OPEN */
    int   playerId;            /* +0x10  PROVEN: all three broadcast helpers send to +0x10 */
    int   pad14[3];            /* +0x14  OPEN (+0x14..+0x20) */
    int   inGame;              /* +0x20  PROVEN: NET_Broadcast skips +0x20!=0; NET_SendToLocal takes +0x20!=0 */
    int   pad24[4];            /* +0x24  OPEN (+0x24..+0x34) */
    int   state34;             /* +0x34  OPEN (netcode.md 5 observation) */
    int   pad38;               /* +0x38  OPEN */
    int   state3c;             /* +0x3c  OPEN (observation) */
    int   state40;             /* +0x40  OPEN (observation) */
    char  name[220];           /* +0x44  OPEN: player name. netcode.md 5 says "up to 236 B", but the
                                        * extent is unproven and must end by +0x120 where ctx120 is proven,
                                        * so the declared extent here (220 B, +0x44..+0x120) is a bound, not
                                        * a proven size. */
    void *ctx120;              /* +0x120 PROVEN: *(void**)(player+0x120) is the delta writer's param_1 (per-client context block) */
    int   pad124[3];           /* +0x124  OPEN (+0x124..+0x130) */
} net_player_t;                /* 304 bytes (0x130) */

/* ---- Entity delta — SV_WriteEntityDelta @ 0x47abb0 / CL_ReadEntityDelta ----
 * The delta is `actor` vs a per-client `baseline`. The writer emits a 32-bit
 * presence MASK then the fields whose bits are set; the reader consumes them in
 * the SAME order for every live field (audit 5): flag bytes -> origin -> roll ->
 * pitch -> yaw -> model -> radius/height -> +0xe4 -> scale -> frame -> +0x14c ->
 * +0x150 -> 5 floats -> +0x18c -> +0x1b8. (Wire order is roll(0x20,+0xac) BEFORE
 * pitch(0x40,+0xa8) BEFORE yaw(0x80,+0xa4): the writer tests +0xac at 0x47ab..
 * line 111187, then +0xa8 at 111202, then +0xa4 at 111217.)
 *
 * COUNT (re-enumerated from SV_WriteEntityDelta 0x47abb0, resolves the 30-vs-29
 * dispute): the writer sets exactly **29** distinct mask bits —
 *   0x1, 0x2, 0x4, 0x8, 0x20, 0x40, 0x80, 0x100, 0x200, 0x400, 0x800, 0x1000,
 *   0x2000, 0x4000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000, 0x200000,
 *   0x400000, 0x800000, 0x1000000, 0x2000000, 0x4000000, 0x8000000, 0x20000000,
 *   0x40000000, 0x80000000.
 * The audit §5.1 headline "30" is an off-by-one: its OWN enumeration (audit 25)
 * lists these same 29. The full mask space is 32 bits = 29 writer-settable + 2
 * reader-only (0x10, 0x8000) + 1 unused (0x10000000). Bits 0x1 and 0x200 carry no
 * payload. "21 conditional fields" = 20 payload sites + 1 four-byte flag group.
 *
 * TWO DIFFERENT 0x8000s (must not be conflated):
 *   (a) DELTA-MASK bit 0x00008000 — a reader-only wire slot. CL_ReadEntityDelta
 *       0x41b8d0 tests `mask & 0x8000` (decomp line 25189) and calls MSG_RL, then
 *       DISCARDS the dword. SV_WriteEntityDelta NEVER sets it (writer scan: no
 *       `| 0x8000`). Keep the reader arm; never emit it.
 *   (b) ACTOR POLYOBJ FLAG `*(uint*)(actor+0x11c) & 0x8000` — NOT a mask bit. The
 *       writer tests it three times (decomp lines 111189/111204/111221) to pick the
 *       16-bit angle form (MSG_WA16) and, in that branch, ORs mask bit 0x80000000.
 *       This is the trigger for the precision flag, not a field of its own.
 *
 * ASYMMETRIES (audit 5.1, must be preserved): mask bits 0x10 (velocity, 3 x
 * MSG_RS into baseline[6..8], reader line 25071) and 0x8000 (MSG_RL, discarded,
 * reader line 25189) are READ but NEVER WRITTEN — SV_WriteEntityDelta is the only
 * mask producer and a full writer scan sets 29 bits, never these two. A port must
 * KEEP the reader arms (reachable wire states) but must NEVER emit them. Velocity
 * is therefore NOT on the wire (PHASE2-FINDINGS 4). */

/* The delta as the writer assembles it: a 32-bit presence MASK then the
 * conditional fields in wire order. This is a WIRE layout (an MSG_* stream), not
 * a resident struct; the "offsets" below are the ORDER the fields appear, not
 * fixed byte offsets (each field is present only when its mask bit is set).
 *
 * Mask-bit legend (writer-settable unless marked READER-ONLY). The full mask
 * space is 32 bits: 29 writer-settable + 2 reader-only (0x10, 0x8000) + 1 unused
 * (0x10000000).
 *   0x00000001 remove/reset (no payload; reader zeroes all 44 floats of the 0xb0
 *              record then sets defaults radius=2,height=2,+0xe4=0.5,scalex=1,
 *              scaley=1,+0x1b8 int16=-1 — CL_ReadEntityDelta 0x41b8d0 lines
 *              25242-25251)
 *   0x00000002 origin.x  actor +0x68  MSG_WF
 *   0x00000004 origin.y  actor +0x6c  MSG_WF
 *   0x00000008 origin.z  actor +0x70  MSG_WF
 *   0x00000010 velocity  READER-ONLY (3 x MSG_RS -> baseline[6..8], reader line
 *              25071); NEVER written
 *   0x00000020 roll      actor +0xac  MSG_WA / MSG_WA16
 *   0x00000040 pitch     actor +0xa8  MSG_WA / MSG_WA16
 *   0x00000080 yaw       actor +0xa4  MSG_WA / MSG_WA16
 *   0x00000100 model     actor +0x08 int16  MSG_WS
 *   0x00000200 ownership marker (no payload; reader stores bits 0x00000004)
 *   0x00000400 radius+height actor +0xdc/+0xe0  2 x MSG_WI8 (or 2 x MSG_WF with 0x400000)
 *   0x00000800 +0xe4     MSG_WFrac8 (or MSG_WF with 0x800000)
 *   0x00001000 scale x+y actor +0x124/+0x128  2 x MSG_WF16
 *   0x00002000 frame+sub-index  1 byte (sub<<3)|(frame&7). Frame source is a cvar:
 *              DAT_006c18cc==0 ? actor[+0x130] : round(DAT_006c18cc) (writer lines
 *              111278-111284); sub-index is actor +0x170.
 *   0x00004000 +0x14c    MSG_WRatio8(f,16), reader rounds back
 *   0x00008000 READER-ONLY delta-mask bit (MSG_RL then DISCARDED, reader line
 *              25189); NEVER written. DISTINCT from the actor polyobj flag
 *              +0x11c & 0x8000 (see the two-0x8000 note above).
 *   0x00010000 +0x178    MSG_WF
 *   0x00020000 +0x17c    MSG_WF
 *   0x00040000 +0x180    MSG_WF
 *   0x00080000 +0x184    MSG_WF
 *   0x00100000 +0x188    MSG_WF
 *   0x00200000 +0x150    MSG_WL
 *   0x00400000 radius/height wide-form overflow (-> 2 x MSG_WF)
 *   0x00800000 +0xe4 wide-form overflow (-> MSG_WF)
 *   0x01000000 flag byte 0  actor +0x11c byte 0  MSG_WB
 *   0x02000000 flag byte 1  actor +0x11c byte 1  MSG_WB
 *   0x04000000 flag byte 2  actor +0x11c byte 2  MSG_WB
 *   0x08000000 flag byte 3  actor +0x11c byte 3  MSG_WB (writer also clears bit 27
 *              in actor+baseline: one-shot "spawned", writer lines 111146-111150)
 *   0x10000000 (unused by writer AND reader — never tested)
 *   0x20000000 +0x1b8 int16  MSG_WS
 *   0x40000000 +0x18c int16  MSG_WS
 *   0x80000000 precision flag: set by the writer when the actor polyobj flag
 *              +0x11c & 0x8000 selects the 16-bit angle form for any of
 *              roll/pitch/yaw; reader branches on it for all three */
typedef struct net_entity_delta_t {
    unsigned int mask;         /* +0  32-bit presence mask (SV_WriteEntityDelta 0x47abb0) */
    /* conditional fields follow, in wire order, each present iff its mask bit is set:
     *   flag bytes 0..3    1 byte each  (actor +0x11c bytes 0..3)
     *   origin x/y/z       4 bytes each (actor +0x68/+0x6c/+0x70)
     *   velocity           6 bytes      READER-ONLY (3 x MSG_RS, reader line
     *              25071) — never written
     *   roll               1 or 2 bytes (actor +0xac; 2 bytes when 0x80000000 set)
     *   pitch              1 or 2 bytes (actor +0xa8)
     *   yaw                1 or 2 bytes (actor +0xa4)
     *   model              2 bytes      (actor +0x08 int16)
     *   reader-only 0x8000 4 bytes      (MSG_RL, discarded, reader line 25189) — never written
     *   radius+height      2 bytes (2 x MSG_WI8) or 8 bytes (2 x MSG_WF with 0x400000)
     *   +0xe4              1 byte (MSG_WFrac8) or 4 bytes (MSG_WF with 0x800000)
     *   scale x+y          4 bytes      (2 x MSG_WF16)
     *   frame              1 byte       ((sub<<3)|(frame&7))
     *   +0x14c             1 byte       (MSG_WRatio8(f,16))
     *   +0x150             4 bytes      (MSG_WL)
     *   +0x178..+0x188     4 bytes each (5 x MSG_WF)
     *   +0x18c             2 bytes      (MSG_WS)
     *   +0x1b8             2 bytes      (MSG_WS)
     *   mask-only (no payload bytes): 0x1 remove, 0x200 ownership, 0x80000000
     *   precision, 0x400000 / 0x800000 narrow-form overflow selectors */
} net_entity_delta_t;

/* Per-entity delta block inside the 0x2d stream. SV_SendEntityUpdates @ 0x47a0c0
 * writes MSG_WL(mask), MSG_RS(entityIndex), MSG_WBUF(payload); CL_ReadEntityDelta
 * @ 0x41b8d0 mirrors it (MSG_RL, MSG_RS, then payload). Confidence: confirmed. */
typedef struct net_entity_delta_block_t {
    unsigned int   mask;       /* +0x00  presence mask (net_entity_delta_t) */
    unsigned short entityIndex;/* +0x04  entity number (int16) */
    /* +0x06  delta payload (conditional fields per mask) */
} net_entity_delta_block_t;    /* 6-byte header; payload follows */

/* ---- Server->client entity-update framing (message type 0x2d) -----------
 * SV_SendEntityUpdates @ 0x47a0c0 / CL_EntityUpdateMsg @ 0x41b750. The header
 * byte is CORRECTED by audit 5.2: it is NOT a "6-bit sequence" — it is
 * (low8(seconds) << 2) | flags, built from round(FUN_004aeb1a()); the reader
 * compares it against a 32-second window with +64 rollover. Flags are actor bits
 * 0x200 (bit 0) and 0x400 (bit 1), not "is my own entity" + a mystery.
 * Entity count is written as 0 then patched in place after the entity loop. */
typedef struct net_entity_update_hdr_t {
    unsigned char class;       /* +0x00  class byte (0 = ordinary) */
    unsigned char type;        /* +0x01  message type = 0x2d (ENTITY) */
    unsigned char secFlags;    /* +0x02  (low8(seconds) << 2) | flags; flags = actor bits 0x200(bit0)/0x400(bit1) */
    unsigned short entityCount;/* +0x03  int16 count, patched in place after the loop (unaligned) */
    unsigned char frac;        /* +0x05  fractional frame time (MSG_WFrac8) for interpolation */
    /* +0x06  entityCount x net_entity_delta_block_t */
} net_entity_update_hdr_t;     /* 6-byte header; per-entity blocks follow */

/* ---- Entity baseline record (delta encoding) ----------------------------
 * The server keeps a per-client, per-entity baseline (176 B = 0xb0 stride = 44
 * floats) that mirrors the client's view; the delta is `actor` vs `baseline`. The
 * client keeps the same layout at DAT_005253cc + entityIndex*0xb0. The 176 B / 44
 * -float extent is PROVEN by the reader's reset arm: CL_ReadEntityDelta 0x41b8d0
 * zeroes 0x2c (=44) floats at pfVar9 (decomp lines 25242-25245), so indices run
 * 0x00..0x2b. Confidence: size confirmed (0xb0); index meanings per netcode.md 6.2
 * cross-checked against the writer's baseline reads (audit 5.2). The flag word is
 * stored as a FLOAT via type punning (baseline[0x0a] holds actor +0x11c) — a port
 * must keep 32-bit IEEE-754 and must not "fix" the punning (netcode.md 9.6).
 *
 * Index map (float index -> actor offset -> mask bit). Two indices are PAIRS of
 * sub-float byte/int16 fields, not single floats — see the byte notes.
 *   [0x00..0x02] +0x68/+0x6c/+0x70 origin xyz        0x2/0x4/0x8
 *   [0x03]       +0xa4 yaw                           0x80
 *   [0x04]       +0xa8 pitch                         0x40
 *   [0x05]       +0xac roll                          0x20
 *   [0x06..0x08] velocity xyz (int16)                0x10  READER-ONLY (never written)
 *   [0x09]       +0x08 model/class index (int16)     0x100
 *   [0x0a]       +0x11c entity flag word (float-pun) 0x1000000..0x08000000
 *   [0x0b]       BYTE PAIR: byte +0x2c = +0x130 animation frame; byte +0x2d =
 *                +0x170 frame sub-index              0x2000
 *                (writer lines 111287/111289, reader lines 25153/25154)
 *   [0x0c]       +0xdc  cylinder radius              0x400 (+0x400000)
 *   [0x0d]       +0xe0  cylinder height              0x400 (+0x400000)
 *   [0x0e]       +0x124 scale x                      0x1000
 *   [0x0f]       +0x128 scale y                      0x1000
 *   [0x10]       +0xe4  scale z / alpha             0x800 (+0x800000)
 *   [0x11]       +0x14c counter (quantised 1/16)     0x4000
 *   [0x12]       +0x150 int32                        0x200000
 *   [0x13..0x17] +0x178..+0x188 five floats          0x10000..0x100000
 *   [0x18]       INT16 PAIR: int16 +0x60 = +0x18c; int16 +0x62 = +0x1b8
 *                +0x60 half -> 0x40000000; +0x62 half -> 0x20000000
 *                (writer lines 111346/111353, reader lines 25187/25194)
 *   [0x19]       last origin-change stamp. PROVEN: writer line 111183 and reader
 *                line 25066 both store baseline[0x19] = DAT_006bc64c when any
 *                origin bit (0xe) is set.
 *   [0x1a..0x1b] interpolation state (frac-time copies). Reader writes baseline
 *                [0x1a],[0x1b] = param_2 (message frac time) on the snap path
 *                (lines 25214-25215). In-record; meaning named, not writer-pinned.
 *   [0x1c..0x1e] last-sent origin (threshold reference). PROVEN: writer reads them
 *                (lines 111158-111160) and rewrites them (111179-111181); reader
 *                reads (25046-25053) and rewrites (25067-25069). They are the
 *                "last-sent" half of the two-threshold origin test (see below).
 *   [0x1f..0x24] interpolation origin copies. PROVEN in-record: reader writes
 *                baseline[0x1f..0x24] on the snap path (lines 25216-25221). These
 *                are BASELINE indices inside the 0xb0 record, NOT net_entity_pred_t.
 *   [0x2b]       reader clears baseline[0x2b]=0 at end of the apply path (line
 *                25238). In-record; meaning OPEN.
 *
 * TWO-THRESHOLD ORIGIN (writer lines 111152-111181): an origin bit is set iff
 * `ABS(actor - baseline[0x1c..0x1e]) > DAT_006c19cc` (vs last-sent origin) OR
 * `ABS(actor - baseline[0x00..0x02]) > DAT_006c19cc` (vs stored baseline). Both
 * halves are load-bearing; a port that tests only one diverges.
 *
 * CORRECTION: netcode.md 6.2's "+0x2d" is the BASELINE byte offset of the frame
 * sub-index (actor offset +0x170), NOT an actor offset and NOT a net_entity_pred_t
 * field. The earlier note here misread it as "actor +0x2d" and pushed the sub-index
 * into the 92-byte prediction record; both were wrong. */
typedef struct entity_baseline_t {
    float f[31];               /* +0x00  float indices 0x00..0x1e = 124 B (0x7c) */
    unsigned char open_7c[52]; /* +0x7c..+0xb0  52 B = float indices 0x1f..0x2b.
                                 * NOT padding: the record is 44 floats (proven by the
                                 * reader zeroing 0x2c floats, lines 25242-25245). At
                                 * least [0x1f..0x24] (interpolation origin copies,
                                 * reader 25216-25221) and [0x2b] (line 25238) live
                                 * here; their exact per-index meaning is OPEN. */
} entity_baseline_t;           /* 176 bytes (0xb0) = 44 floats */

/* Second per-entity client record: local prediction state, 92 bytes (0x5c) at
 * DAT_005253d0 + entityIndex*0x5c. Size proven by the stride; field layout NOT
 * extracted (SIZE-ONLY). The interpolation-state indices "0x1f..0x24" named in
 * netcode.md 6.2 do NOT live here — they are baseline indices inside the 0xb0
 * record (CL_ReadEntityDelta writes pfVar9[0x1f..0x24], lines 25216-25221). This
 * 0x5c record is a separate structure (pfVar10 in the reader); its layout is OPEN. */
typedef struct net_entity_pred_t {
    int data[23];              /* +0x00  92 bytes (0x5c), layout OPEN */
} net_entity_pred_t;           /* 92 bytes (0x5c) */
