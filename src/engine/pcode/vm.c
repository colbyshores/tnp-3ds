/*
 * vm.c — the PCODE interpreter loop: fetch / decode / dispatch over the value
 * stack. Phase 3, C11. Port of the stack-machine half of PC_Interpret
 * (FUN_00455a40).
 *
 * WHAT THIS FILE IS
 *   The fetch/decode/dispatch half only. Typed-value semantics (arith, compare,
 *   convert) live in values.c and are *called*, never reimplemented here; the
 *   opcode table, operand widths and the branch-offset convention live in
 *   opcodes.c and are *called* (Pcode_DecodeOne / Pcode_JumpTarget), never
 *   duplicated here.
 *
 * SCOPE OF THIS STAGE (what runs vs what faults)
 *   RUNS   — pushes (PSHIB/PSHIW/PSHID/PUSHF/PUSHS/PUSHC/PUSHZ/PUSHN1), the
 *            arithmetic / logic / compare / convert set (delegated to values.c),
 *            the stack shufflers (POP1..POP8, POP, POPD, DUP, XCHG, DUPX), every
 *            jump form (JMP, JZ, JNZ, DJNZ, JEQ..JGE, JGTZ..JLEZ), the
 *            terminators I_RET / I_END, all three variable scopes that have
 *            storage here — GLOBAL (G), LOCAL (L) and NATURAL (N): extract
 *            (I_EXNI..I_EXLE), deposit (I_DPGI..I_DPLE), compound alter
 *            (I_ALTNA..I_ALTLD) and inc/dec (I_INCN..I_DECL) — the calls
 *            I_CALL (indirect, code ptr off the stack) / I_CALLD (direct, 4-byte
 *            code-address operand) over a bounded exec-frame stack, including the
 *            routine entry header that moves arguments from the value stack into
 *            the callee's locals (PD-V17..V19), and — once an entity is bound with
 *            PcodeVm_SetSelf / PcodeVm_SetSelfEntity — I_SELF plus the MEMBER (M)
 *            and SELF (S) variable ops (I_EXM, I_DPM, I_EXS, I_DPS families). I_SELF
 *            pushes the self INDEX (the engine's DAT_006d4a64); the ops address
 *            poolBase + entityIndex*444 + memberIndex*4 (the PINNED dword-index
 *            rule; entity-members.md), the M ops using the entity index they pop and
 *            the S ops the self index.
 *   FAULTS — I_SELF and the M/S variable ops FAULT (PCVM_UNIMPLEMENTED) while
 *            vm->entityPoolBase is NULL (no entity bound); with a pool bound they
 *            run, a member index past the 444-byte entity faults PCVM_MEMBER_RANGE,
 *            and an entity index outside the 512-slot pool clamps to entity 0
 *            (pinned retail behaviour; scripts use -1 sentinels).
 *            I_CALLAS installs the alternate self for the callee (clamped like
 *            the member ops); I_CALLDAS is unimplemented in retail too (PD-V20).
 *            Also faults: I_JTAB, I_RAND. Each sets vm->fault
 *            and stops; none can crash the loop.
 *            Process control (I_SUS/I_DLY) and I_ABORT stop too, with their own
 *            codes: they are *stops*, not clean returns, because the process
 *            model they belong to is a later stage.
 *
 * CALL / EXEC-FRAME MODEL — PINNED at PC_Interpret, not guessed
 *   See research/notes/analysis/pcode-calling.md for the line-by-line evidence.
 *   The CALL epilogue (LAB_00458597, reached from I_CALL 0x7a, I_CALLD 0x7b and
 *   I_CALLAS 0x89) does, in order:
 *     1. push [self][returnPc][callerFrameBase] onto the exec stack DAT_006d4a68;
 *     2. read the routine ENTRY HEADER — two BYTES at the target address:
 *        entry[0] = dwords of locals to reserve, entry[1] = count of args to move
 *        from the expression stack into locals — and set the callee IP to
 *        target + 2 (doc/rccobj.txt:40-44 calls these "2 DWORDs"; the shipped
 *        interpreter reads them as two bytes, so the doc's width is wrong);
 *     3. new frame base = exec SP, then exec SP += entry[0];
 *     4. copy the top entry[1] value-stack dwords into locals[0..argc) (deepest
 *        value = locals[0] = the leftmost argument) and POP them off the value
 *        stack.
 *   I_RET (case 0x7c) then does `execSP -= <1-byte operand>` (the routine's locals
 *   reserve) and pops frameBase, returnPc, self in that order.
 *   So ARGUMENTS ARE LOCAL (L) SCOPE: the callee reads them with I_EXL*, never with
 *   I_EXN*, and the value stack is empty of arguments by the time the callee's code
 *   runs. N scope is a different namespace entirely (PD-V12).
 *   A CALL whose target is negative is a prim/native call and takes none of this
 *   path (PD-V21) — no header, no frame.
 *
 * PORT DECISIONS for calls
 *   PD-V17 frame stack + locals windows (RESOLVED 2026-12-04 against the decomp).
 *          The engine tiles one exec/locals stack (DAT_006d4a68, SP at index
 *          0x100): the callee's frame base is the caller's exec SP and the SP then
 *          advances by the routine's locals reserve, so windows are contiguous and
 *          disjoint and a local is DAT_006d4a68[v + frameBase] with NO bounds
 *          check at all. PcodeVm keeps one shared locals[] and reproduces the
 *          tiling: a frame owns locals[localsBase .. localsBase + window) where
 *          window is the frame's declared locals count (localCount, 0 = the
 *          default PC_LOCALS_PER_FRAME), a CALL starts the callee at
 *          localsBase + window, and every local access is bounds-checked against
 *          both the window and the array (the port is stricter than retail, which
 *          trusts the compiler). The entry frame is depth 1 with base 0, matching
 *          PC_Interpret's callers, which pass frameBase = 0.
 *   PD-V18 calling convention (RESOLVED 2026-12-04 — this is no longer a port
 *          decision). Arguments are moved by the CALL itself, from the value stack
 *          into the callee's locals, driven by byte 1 of the routine entry header
 *          (LAB_00458597: `puVar12 = DAT_006d4924 + (sp - argc); puVar17 =
 *          DAT_006d4a68 + frameBase; copy argc; sp -= argc`). The earlier reading
 *          ("args stay on the shared value stack") was wrong and is superseded:
 *          after a CALL the callee's arguments are locals[0..argc) and the value
 *          stack no longer holds them. The copy moves the value dwords only — the
 *          engine's locals have no type tags (the opcode's type letter supplies the
 *          tag on extract); PcodeValue carries a tag, so the port copies it too,
 *          which is a superset and observable only through this port's own
 *          PD-V13 type check.
 *   PD-V19 I_RET operand. rccobj.h writes I_RET as `*[u_1]` and doc/rccobj.txt:46-48
 *          pins it as "the amount to adjust the execution stack" (the exec/locals
 *          frame, not the expression stack); loader-validation.md §6.1 records the
 *          opcode as "return (pops exec frame), 1 B". The engine subtracts it from
 *          the exec SP before popping the frame triple, and it must equal the
 *          routine's locals reserve. Under the restore-based model here the frame
 *          pop already releases the callee's window, so the adjustment is decoded
 *          (the decoder consumes the byte for nextPc) and realised by the frame pop
 *          itself — it is NOT used to pop the value stack (that would be a
 *          different, wrong convention).

 *   PD-V20 alternate self. I_CALLAS (`e c *`) pops an entity INDEX, enters the
 *          callee frame (which saves the caller's self triple), then rebinds self
 *          to the popped index for the callee; I_RET restores it. The index is
 *          clamped to 0 like the member ops when out of range. I_CALLDAS (`e
 *          *[c_4]`) has no retail case and faults PCVM_UNIMPLEMENTED, as in the
 *          original interpreter's default arm.
 *
 *   PD-V21 prim-call mechanism (PINNED where it matters, PORT DECISION on the
 *          exact code-value width). A prim is NOT reached by a bytecode address:
 *          the object's Prims record stores no code address (object.h: codeAddr is
 *          0, the retail loader zeroes that slot), only a native identity
 *          `field2 = 0xffff - i` and the declared arity `aux`. PINNED (scripting.md
 *          §2.2 + object.h): the compiler emits the prim as a NEGATIVE code value
 *          and "the interpreter maps a negative code value v to table byte offset
 *          (-1 - v) * 0x10", i.e. prim index = -1 - v; binding to a host function
 *          is LAZY and CASE-SENSITIVE by name (scripting.md §6), and the call site
 *          pops `argCount` args off the value stack (`sp -= argc`). So in I_CALL /
 *          I_CALLD, when the target code value read as int32 is negative, this
 *          stage: maps it to the bound object's Prims entry (index = -(v+1),
 *          bounds-checked against primCount), resolves the host fn by that entry's
 *          NAME via PcodePrims_FindByName (case-sensitive, matching retail), pops
 *          `aux` args (deepest = args[0], the first/outermost argument), calls via
 *          PcodePrim_Call, and pushes the return value unless it is void. An
 *          unregistered prim (no name match) faults PCVM_PRIM_UNREGISTERED — the
 *          port's equivalent of retail's "Primary (%s) unregistered!". The only
 *          unpinned detail is the exact 32-bit width the compiler writes for the
 *          identity: the notes pin the signed value v = -(i+1) and the mapping, and
 *          the object stores the 16-bit identity 0xffff - i, so the defensible
 *          reading is the 16-bit identity sign-extended to 32 bits (0xffff - i
 *          sign-extended == -(i+1) exactly, which reproduces index = -1 - v). A
 *          non-negative code value is a bytecode address and takes the frame path
 *          unchanged. With no object bound a negative target faults unresolved.
 *   PD-V22 string resolution (PORT DECISION on the resolve point). I_PUSHS carries
 *          a string-table INDEX (PD-V2). When an object is bound, the index is
 *          resolved through Object_String(obj, index) — the same extended table the
 *          retail loader builds (heap strings then service names) — and a non-NULL
 *          result is pushed as PCV_STRING with v.s pointing into the object's blob
 *          (the blob outlives the VM by the borrow contract). A NULL result (index
 *          outside the table) keeps the raw PCV_STRING_INDEX rather than faulting,
 *          so an unbound VM and an out-of-range index behave exactly as before and
 *          the PD-V2 "never strcmp an integer" guarantee holds: a value only becomes
 *          PCV_STRING once it names real text. Resolution is at push time (the retail
 *          I_PUSHS writes tag 3 with the index as the value and the string is read
 *          lazily by the consumer; resolving here is the port's choice and is
 *          observable only through the value's tag).
 *
 *
 * JUMP CONVENTION (pinned in opcodes.c, restated here because the loop depends
 * on it) — a jump's 2-byte operand is an int16 offset relative to the address of
 * the offset field itself, i.e. `target = (pc + 1 + operandBytes - 2) + off`.
 * Every taken branch here goes through Pcode_JumpTarget(), which computes exactly
 * that and rejects a target outside code[0..len); nothing in this file does its
 * own offset arithmetic, so the two halves cannot drift apart.
 *
 * PORT DECISIONS (unpinned by rccobj.h / PC_Interpret, chosen here)
 *   PD-V1  value-op numbering. vm.h says the `op` argument of
 *          Pcode_ValueArith/Compare/Convert is "a PCODE_OPCODE_* value" but no
 *          such constants exist in the tree, so this file pins them to the
 *          opcode BYTE values (the RCCInstruction_t indices the shared opcode
 *          table is indexed by). That is the only numbering shared with
 *          opcodes.c, and it lets the dispatch forward instr.opcode directly.
 *          values.c independently pinned the same numbers (its PD8), so the two
 *          lanes agree by construction, not by luck. tests/vm_selftest.c drives
 *          every value op through rccobj.h's own enumerators, so a drift fails
 *          the suite rather than silently mis-dispatching. If either side ever
 *          changes, pcode_value_op() is the single place to re-pin.
 *   PD-V2  I_PUSHS carries a string INDEX, not a pointer. The index is stored in
 *          the value union's uint32 `code` slot (never in `v.s`, which is a
 *          pointer type — fabricating a pointer from an index would be a
 *          dereference waiting to happen). Resolution against the object's string
 *          table is the object/string stage's job; it must read `v.code` for
 *          tag == PCV_STRING values produced here, and it must overwrite `v.s`
 *          when it resolves. That last point is a live cross-lane constraint:
 *          values.c compares PCV_STRING through `v.s` with strcmp (its PD5),
 *          which is right for a resolved string and wrong for an unresolved
 *          index — so an unresolved PUSHS value must never reach a string
 *          compare. Nothing can today: every path that pushes a string index also
 *          needs variable access or a call, both of which fault in this stage.
 *   PD-V3  I_DJNZ `*[v_1 a_2]`: decrement local v_1, branch while > 0. (An earlier
 *          reading ignored the index and decremented the top of the value stack,
 *          which broke every counted loop in SCRIPTS.RPC.)
 *   PD-V4  I_JGTZ..I_JLEZ. rccobj.h's operand token is `v *[a_2]`, which reads
 *          like a variable index, but the brief pins stack semantics: pop one
 *          value, compare it against zero of the same tag, branch. Implemented
 *          that way, by delegating to Pcode_ValueCompare with a zero of matching
 *          tag rather than hand-coding the test.
 *   PD-V5  I_POP. rccobj.h writes the stack effect as `... i *`, i.e. the count
 *          is ON the stack: pop the int, then pop that many more values (n + 1
 *          slots consumed in total). I_POPD is the immediate form (`*[u_1]`): the
 *          operand byte is the count and nothing extra is consumed.
 *   PD-V6  I_DUPX. rccobj.h: `d1 d2 * d2 d1 d2`. Implemented as XCHG-then-DUP:
 *          the two top slots swap and a copy of the original top is pushed, so
 *          the stack grows by one and ends `d2 d1 d2`.
 *   PD-V7  unary value ops (I_BNOT/I_LNOT/I_NEG) pass the operand as `a` and a
 *          PCV_VOID placeholder as `b`, because vm.h gives values.c one two-
 *          operand entry point for the whole arithmetic group.
 *   PD-V8  I_RET's 1-byte operand is the exec-frame adjustment
 *          (rccobj.h `*[u_1]`, doc/rccobj.txt:40-48). With the exec-frame stack
 *          now in place (PD-V17/V19) an I_RET in a callee frame pops that frame
 *          and resumes the caller; an I_RET in the entry frame is the clean
 *          top-level stop it was before. The operand is decoded and applied as
 *          the frame pop (PD-V19), not as a value-stack adjustment.
 *   PD-V9  operand bytes are read little-endian by hand (the retail image is
 *          x86). Explicit byte assembly rather than a pun, so the port is correct
 *          on a big-endian host too.
 *   PD-V10 stack discipline: `sp` is the number of live slots, 0..PC_STACK_MAX,
 *          and every push/pop is guarded. A runaway is capped at PCVM_MAX_STEPS
 *          instructions rather than hanging, or at vm->maxSteps. The original
 *          gives a routine up after 19999 (PCVM_RETAIL_STEPS) and goes on; here
 *          only player_leave gets that number, because some scripts of the
 *          single-player game run longer than that in the port (calcWeaponTargAng,
 *          outrageLeaveLevelCallback); whether they do in the original is open.
 *   PD-V11 variable operand encoding. Every EX/DP/ALT/INC/DEC opcode carries a
 *          single operand byte (opcodes.c: all of 35..102 are *[v_1] / *[m_1],
 *          width 1). For the G/L scopes that byte is the slot index into
 *          globals[] / locals[] — a plain unsigned slot number, exactly as the
 *          header's `v` legend says. It is read as code[pc+1] (the decoder has
 *          already bounds-checked the one-byte operand).
 *   PD-V12 natural (N) scope (RESOLVED 2026-12-04 — it is NOT a frame window).
 *          Every N-scope opcode addresses the bound object's Nats table, a third
 *          namespace alongside globals[] and locals[]: `p = *(DAT_0052e5f0 + 8 +
 *          n*0x10)` is a per-variable block created on first touch by
 *          PC_CreateObjectVars (0x459a60) and the value lives at `p + 0xc`
 *          (I_EXNI/I_EXNF 0x23/0x24, I_DPNI..I_DPNE 0x3c..0x40, I_ALTNA/NS/NM/ND
 *          0x55/0x58/0x5b/0x5e, I_INCN/I_DECN 0x61/0x64 — all of them test the
 *          NULL pointer and create first). The block is a console variable
 *          (CON_AddVariable / CON_AddStringVariable), which is why retail stores
 *          the value as a float and why a write can be refused with
 *          "Attempted write to Read Only Natural %s" (var+0x18 bit 8).
 *          PcodeVm backs this with nats[] — one typed slot per natural index,
 *          bounded by the object's Nats count when an object is bound (and by
 *          PC_NATS_MAX capacity otherwise), with readOnly as the port's stand-in
 *          for the engine's read-only bit. The port stores typed PcodeValues rather
 *          than console floats: the float round-trip is an artefact of the console
 *          variable backing (a 24-bit-mantissa int truncation), not of pcode
 *          semantics, and globals[] — which retail also stores as plain dwords —
 *          is already modelled this way here. The per-variable string heap the
 *          engine allocates for a string natural (var+8, MM_Malloc "varstring") has
 *          no port equivalent and is not modelled: a string natural holds the value
 *          the deposit pushed, exactly like a string global.
 *   PD-V13 extract type check = FAULT on mismatch (not coerce). The opcode's type
 *          letter is the variable's declared type; the engine fixes a variable's
 *          type at declaration, so a stored tag that differs from the declared tag
 *          means malformed bytecode. Two narrow, documented allowances: (a) an
 *          unwritten slot (tag PCV_VOID, the zeroed initial state) reads back as a
 *          typed zero of the declared type — a declared-but-unset variable reads
 *          0/0.0f/NULL/code 0/entity 0, matching the engine zeroing globals at
 *          load; (b) a PCV_STRING_INDEX stored in a string-typed slot round-trips
 *          unchanged (PUSHS -> DPGS -> EXGS) so the string stage can resolve it
 *          later. Any other mismatch (e.g. a string slot read as int) faults
 *          PCVM_TYPE. Coercion is deliberately NOT done here: promoting a string/
 *          code slot into a numeric would recreate the raw-index-as-pointer class
 *          the string audit removed. int<->float aliasing is left to the numeric
 *          ops (ALT/INC/DEC), which go through values.c's pinned promotion.
 *   PD-V14 deposit is untyped: it pops the top value and stores it verbatim with
 *          its own tag; the opcode's type letter is advisory (the compiler emits
 *          matching DP/EX pairs for a fixed-type variable). Bounds are checked
 *          before the pop so a bad index faults without mutating the stack.
 *   PD-V15 bounds. A G/L index must be < PC_GLOBALS_MAX / PC_LOCALS_MAX, and when
 *          globalCount / localCount is non-zero (i.e. set from the object's table)
 *          also < that count; otherwise PCVM_VAR_RANGE. (A one-byte operand can
 *          never exceed PC_GLOBALS_MAX=256, so the global array bound only bites
 *          via globalCount; the local bound bites at >= 64.)
 *   PD-V16 compound alter / inc / dec arithmetic is delegated to Pcode_ValueArith
 *          (ADD/SUB/MUL/DIV), so int/float promotion, the always-float DIV, and the
 *          wrap-on-overflow int rules match values.c exactly. ALT computes
 *          slot = slot OP pop() with the slot as the LEFT operand. INC/DEC add or
 *          subtract a one of the slot's own type (int -> +/-1, float -> +/-1.0f);
 *          an unwritten slot is treated as int 0 first. A non-numeric slot faults
 *          PCVM_TYPE.
 *
 * Provenance: spec-derived (GPL v2 posture), see vm.h.
 */

#include <stddef.h>
#include <math.h>
#include <string.h>

#include "vm.h"
#include "object.h"  /* Object_String, Object_GlobalCount, Prims table, Object_FindPrim* */
#include "prims.h"   /* PcodePrims_FindByName, PcodePrim_Call — host prim dispatch */

/* ------------------------------------------------------------------------ */
/* Opcode bytes                                                              */
/*                                                                           */
/* Explicit values, taken from the RCCInstruction_t order in                 */
/* research/sources/rtsource/rcc-freeze/rccobj.h — the same order the shared  */
/* pcodeOpcodeTable[] is built in. tests/vm_selftest.c asserts each of these  */
/* against pcodeOpcodeTable[N].name, so these cannot drift from the table.    */
/* ------------------------------------------------------------------------ */
enum {
    PC_OP_NOP      = 0,
    PC_OP_PSHIB    = 1,
    PC_OP_PSHIW    = 2,
    PC_OP_PSHID    = 3,
    PC_OP_PUSHF    = 4,
    PC_OP_PUSHS    = 5,
    PC_OP_PUSHC    = 6,
    PC_OP_SELF     = 7,

    PC_OP_ADD      = 8,
    PC_OP_SUB      = 9,
    PC_OP_MUL      = 10,
    PC_OP_DIV      = 11,
    PC_OP_MOD      = 12,

    PC_OP_TEQ      = 13,
    PC_OP_TNE      = 14,
    PC_OP_TLT      = 15,
    PC_OP_TGT      = 16,
    PC_OP_TLE      = 17,
    PC_OP_TGE      = 18,

    PC_OP_JEQ      = 19,
    PC_OP_JNE      = 20,
    PC_OP_JLT      = 21,
    PC_OP_JGT      = 22,
    PC_OP_JLE      = 23,
    PC_OP_JGE      = 24,

    PC_OP_BAND     = 25,
    PC_OP_LAND     = 26,
    PC_OP_BOR      = 27,
    PC_OP_LOR      = 28,
    PC_OP_BXOR     = 29,
    PC_OP_BNOT     = 30,
    PC_OP_LNOT     = 31,
    PC_OP_NEG      = 32,
    PC_OP_SHL      = 33,
    PC_OP_SHR      = 34,

    PC_OP_VAR_FIRST = 35,  /* I_EXNI  — first variable extract/alter/incdec */
    PC_OP_VAR_LAST  = 102, /* I_DECL  — last one                            */

    /* Variable-access sub-ranges (contiguous in RCCInstruction_t order). Each
     * opcode's scope/type letters are recovered arithmetically from its position
     * in these ranges — see vm_variable_op(). */
    PC_OP_EX_FIRST  = 35,  /* I_EXNI  .. I_EXSE  (extract)   */
    PC_OP_EX_LAST   = 59,
    PC_OP_DP_FIRST  = 60,  /* I_DPNI  .. I_DPSE  (deposit)   */
    PC_OP_DP_LAST   = 84,
    PC_OP_ALT_FIRST = 85,  /* I_ALTNA .. I_ALTLD (compound)  */
    PC_OP_ALT_LAST  = 96,
    PC_OP_INC_FIRST = 97,  /* I_INCN  .. I_DECL  (inc/dec)   */
    PC_OP_INC_LAST  = 102,

    /* Scope letters, in the order the enum groups them (N,G,L,M,S). */
    PC_SCOPE_NATURAL = 0,
    PC_SCOPE_GLOBAL  = 1,
    PC_SCOPE_LOCAL   = 2,
    PC_SCOPE_MEMBER  = 3,
    PC_SCOPE_SELF    = 4,

    PC_OP_POP1     = 103,
    PC_OP_POP2     = 104,
    PC_OP_POP3     = 105,
    PC_OP_POP4     = 106,
    PC_OP_POP5     = 107,
    PC_OP_POP6     = 108,
    PC_OP_POP7     = 109,
    PC_OP_POP8     = 110,
    PC_OP_POP      = 111,
    PC_OP_POPD     = 112,

    PC_OP_CVIF     = 113,
    PC_OP_CVFI     = 114,

    PC_OP_DUP      = 115,
    PC_OP_XCHG     = 116,
    PC_OP_JMP      = 117,
    PC_OP_JZ       = 118,
    PC_OP_JNZ      = 119,
    PC_OP_DJNZ     = 120,
    PC_OP_JTAB     = 121,

    PC_OP_CALL     = 122,
    PC_OP_CALLD    = 123,
    PC_OP_RET      = 124,
    PC_OP_SUS      = 125,
    PC_OP_END      = 126,
    PC_OP_DLY      = 127,
    PC_OP_DUPX     = 128,
    PC_OP_ABORT    = 129,

    PC_OP_JGTZ     = 130,
    PC_OP_JGEZ     = 131,
    PC_OP_JLTZ     = 132,
    PC_OP_JLEZ     = 133,

    PC_OP_PUSHZ    = 134,
    PC_OP_RAND     = 135,
    PC_OP_PUSHN1   = 136,
    PC_OP_CALLAS   = 137,
    PC_OP_CALLDAS  = 138
};

/*
 * PD-V1 — the `op` numbering handed to Pcode_ValueArith / Pcode_ValueCompare /
 * Pcode_ValueConvert. Equal to the opcode byte; see the file header.
 */
enum PcodeValueOp {
    PCODE_OPCODE_ADD  = PC_OP_ADD,
    PCODE_OPCODE_SUB  = PC_OP_SUB,
    PCODE_OPCODE_MUL  = PC_OP_MUL,
    PCODE_OPCODE_DIV  = PC_OP_DIV,
    PCODE_OPCODE_MOD  = PC_OP_MOD,
    PCODE_OPCODE_TEQ  = PC_OP_TEQ,
    PCODE_OPCODE_TNE  = PC_OP_TNE,
    PCODE_OPCODE_TLT  = PC_OP_TLT,
    PCODE_OPCODE_TGT  = PC_OP_TGT,
    PCODE_OPCODE_TLE  = PC_OP_TLE,
    PCODE_OPCODE_TGE  = PC_OP_TGE,
    PCODE_OPCODE_BAND = PC_OP_BAND,
    PCODE_OPCODE_LAND = PC_OP_LAND,
    PCODE_OPCODE_BOR  = PC_OP_BOR,
    PCODE_OPCODE_LOR  = PC_OP_LOR,
    PCODE_OPCODE_BXOR = PC_OP_BXOR,
    PCODE_OPCODE_BNOT = PC_OP_BNOT,
    PCODE_OPCODE_LNOT = PC_OP_LNOT,
    PCODE_OPCODE_NEG  = PC_OP_NEG,
    PCODE_OPCODE_SHL  = PC_OP_SHL,
    PCODE_OPCODE_SHR  = PC_OP_SHR,
    PCODE_OPCODE_CVIF = PC_OP_CVIF,
    PCODE_OPCODE_CVFI = PC_OP_CVFI
};

/* Fault codes. vm.h keeps `fault` an int and is not this lane's to edit, so the
 * codes live here; PcodeVm_FaultText() is the stable way to name one. Every
 * nonzero code is both stored in vm->fault and returned by PcodeVm_Execute. */
enum PcodeVmFault {
    PCVM_OK              = 0,  /* stopped on I_RET / I_END                     */
    PCVM_NULL_ARG        = 1,  /* NULL vm or code                              */
    PCVM_PC_OOB          = 2,  /* entryPc outside the buffer                   */
    PCVM_DECODE          = 3,  /* Pcode_DecodeOne rejected the instruction     */
    PCVM_STACK_OVERFLOW  = 4,
    PCVM_STACK_UNDERFLOW = 5,
    PCVM_TYPE            = 6,  /* values.c reported a type/domain error        */
    PCVM_UNIMPLEMENTED   = 7,  /* opcode valid but out of scope for this stage */
    PCVM_STEP_LIMIT      = 8,  /* PCVM_MAX_STEPS instructions without stopping */
    PCVM_JUMP_TARGET_OOB = 9,  /* branch target outside code[0..len)           */
    PCVM_SUSPEND         = 10, /* I_SUS / I_DLY: process control, later stage  */
    PCVM_ABORT           = 11, /* I_ABORT: emitted by the compiler on an error */
    PCVM_VAR_RANGE       = 12, /* global/local slot index out of range (PD-V15) */
    PCVM_VAR_UNINIT      = 13, /* ALT/INC/DEC on a never-written slot (audit)      */
    PCVM_FRAME_OVERFLOW  = 14, /* call deeper than PC_FRAME_MAX (PD-V17)           */
    PCVM_CALL_TARGET_OOB = 15, /* CALL/CALLD code address outside code[0..len)     */
    PCVM_PRIM_UNREGISTERED = 16, /* prim target has no registered host fn (PD-V21)  */
    PCVM_PRIM_FAULT        = 17, /* a registered prim returned a nonzero code       */
    PCVM_MEMBER_RANGE      = 18, /* entity member index past the 444-byte entity    */
    PCVM_NAT_READONLY      = 19, /* write to a read-only natural (PD-V12)           */
    PCVM_LOCALS_OVERFLOW   = 20, /* routine's locals/args do not fit the locals[] arena */
    PCVM_ENTITY_RANGE      = 21  /* entity index outside 0..PC_ENTITY_MAX_SLOTS-1    */
};

static const char *const g_pcodeFaultText[] = {
    "clean-stop",
    "null-argument",
    "pc-out-of-range",
    "decode-failed",
    "stack-overflow",
    "stack-underflow",
    "type-error",
    "unimplemented-opcode",
    "step-limit",
    "jump-target-out-of-range",
    "process-suspend",
    "abort",
    "variable-index-out-of-range",
    "variable-uninitialized",
    "call-frame-overflow",
    "call-target-out-of-range",
    "prim-unregistered",
    "prim-fault",
    "member-index-out-of-range",
    "natural-read-only",
    "locals-window-overflow",
    "entity-index-out-of-range"
};

#define PCVM_MAX_STEPS 1000000

/*
 * Record cap for one I_JTAB. The walk is done into a fixed array rather than
 * allocated: shipped SCRIPTS.RPC has 475 jump tables whose largest is 29 records
 * (measured over the whole code region), so 128 is generous headroom, and a table
 * beyond it faults PCVM_DECODE instead of growing the frame or truncating the
 * scan silently.
 */
#define PCVM_JTAB_MAX 128

/*
 * Name a fault code. Declared here only — vm.h is not this lane's to edit — so a
 * caller that wants it declares `const char *PcodeVm_FaultText(int);` (the
 * coordinator may promote the prototype into vm.h). Never returns NULL.
 */
const char *PcodeVm_FaultText(int fault)
{
    const size_t n = sizeof g_pcodeFaultText / sizeof g_pcodeFaultText[0];

    if (fault < 0 || (size_t)fault >= n) {
        return "unknown-fault";
    }
    return g_pcodeFaultText[fault];
}

/*
 * Fault classification probe (measurement instrumentation).
 *
 * A measurement harness (the COMPANY-spawn fault classifier) sets this to tally
 * every type-error and unimplemented-opcode fault AT ITS SOURCE: the opcode
 * byte, the fault code, and the two tags involved. `fromTag` is the stored /
 * first-operand tag and `toTag` the declared / second-operand tag; either is -1
 * when the fault site has only one tag in play. NULL (the only state a shipped
 * build ever has) costs one predictable branch on a fault path that already
 * stops the VM, and nothing else in the tree ever sets it. The hook observes
 * only — it cannot change execution.
 */
void (*PcodeVm_FaultProbe)(unsigned opcode, int fault, int fromTag, int toTag) = NULL;

static void pcvm_probe(unsigned opcode, int fault, int fromTag, int toTag)
{
    if (PcodeVm_FaultProbe != NULL) {
        PcodeVm_FaultProbe(opcode, fault, fromTag, toTag);
    }
}

/* ------------------------------------------------------------------------ */
/* Operand readers (PD-V9: explicit little-endian assembly, no punning)      */
/* ------------------------------------------------------------------------ */

_Static_assert(sizeof(float) == 4, "pcode PUSHF assumes a 4-byte float");

static uint16_t pc_rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t pc_rd32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static float pc_rd_f32(const uint8_t *p)
{
    uint32_t bits = pc_rd32(p);
    float    f;

    memcpy(&f, &bits, sizeof f);
    return f;
}

/* Little-endian 32-bit store — the engine's entity image is x86, so member
 * writes are byte-compatible with the real Entity on any host (PD-V9 mirror). */
static void pc_wr32(uint8_t *p, uint32_t u)
{
    p[0] = (uint8_t)(u & 0xffu);
    p[1] = (uint8_t)((u >> 8) & 0xffu);
    p[2] = (uint8_t)((u >> 16) & 0xffu);
    p[3] = (uint8_t)(u >> 24);
}

/* ------------------------------------------------------------------------ */
/* Value constructors                                                        */
/* ------------------------------------------------------------------------ */

/*
 * Every constructor starts from a zeroed union. PcodeValue's union is wider than
 * the int32/uint32 members on LP64 (the `s` pointer is 8 bytes), so writing only
 * one member would leave the rest indeterminate — and a later stage that reads
 * the slot through a different member would then see garbage rather than a
 * defined value. Zeroing keeps every alias of a pushed slot deterministic.
 */
static PcodeValue pc_value(uint8_t tag)
{
    PcodeValue v;

    memset(&v, 0, sizeof v);
    v.tag = tag;
    return v;
}

static PcodeValue pc_int(int32_t i)
{
    PcodeValue v = pc_value((uint8_t)PCV_INT);

    v.v.i = i;
    return v;
}

static PcodeValue pc_float(float f)
{
    PcodeValue v = pc_value((uint8_t)PCV_FLOAT);

    v.v.f = f;
    return v;
}

/* PD-V2 — the raw string index rides in the union's uint32 slot. */
static PcodeValue pc_string_index(uint32_t index)
{
    PcodeValue v = pc_value((uint8_t)PCV_STRING_INDEX);   /* unresolved */

    v.v.code = index;
    return v;
}

static PcodeValue pc_code(uint32_t code)
{
    PcodeValue v = pc_value((uint8_t)PCV_CODE);

    v.v.code = code;
    return v;
}

/* An entity reference: a PCV_ENTITY whose value is the entity INDEX (the engine's
 * convention). I_SELF pushes the self index here, a member-stored entity reference
 * (EXME) carries the raw 32-bit index read from the member, and the M-scope ops
 * pop this index and address poolBase + index*444 + member*4 with it. See
 * entity-members.md. */
static PcodeValue pc_entity(int32_t index)
{
    PcodeValue v = pc_value((uint8_t)PCV_ENTITY);

    v.v.i = index;
    return v;
}

static PcodeValue pc_void(void)
{
    return pc_value((uint8_t)PCV_VOID);
}

/* ------------------------------------------------------------------------ */
/* Stack helpers (PD-V10)                                                    */
/* ------------------------------------------------------------------------ */

/*
 * Public push helper (vm.h). The single re-pin point for stack discipline: it is
 * both the interpreter's internal push and the seam a multi-value host prim uses
 * to publish several results (PcodePrimMultiFn, prims.h). A push at a full stack
 * sets the overflow fault and writes nothing, so a multi-value prim that runs off
 * the end faults rather than corrupting memory.
 */
int PcodeVm_Push(PcodeVm *vm, PcodeValue value)
{
    if (vm == NULL) {
        return -1;
    }
    if (vm->sp >= PC_STACK_MAX) {
        vm->fault = PCVM_STACK_OVERFLOW;
        return -1;
    }
    vm->stack[vm->sp].tag = value.tag;
    vm->stack[vm->sp].v = value.v;
    vm->sp++;
    return 0;
}

static int vm_push(PcodeVm *vm, PcodeValue value)
{
    return PcodeVm_Push(vm, value);
}

static int vm_pop(PcodeVm *vm, PcodeValue *out)
{
    if (vm->sp <= 0) {
        vm->fault = PCVM_STACK_UNDERFLOW;
        return -1;
    }
    vm->sp--;
    out->tag = vm->stack[vm->sp].tag;
    out->v = vm->stack[vm->sp].v;
    return 0;
}

static int vm_peek_top(PcodeVm *vm, PcodeValue *out)
{
    if (vm->sp <= 0) {
        vm->fault = PCVM_STACK_UNDERFLOW;
        return -1;
    }
    *out = vm->stack[vm->sp - 1];
    return 0;
}

/*
 * Discard `n` values. Retail only subtracts from its stack pointer (0x457d90 family), and
 * a shipped script depends on that: CallDamage (0x4c75) can fall off its end without a
 * result, which DangerousGasSprayAI then drops, taking the pointer to -1 before it goes
 * on to remove itself.
 * PORT DECISION: stop at an empty stack instead of going below it. Later pushes and pops
 * pair up exactly as in retail; only the unused depth differs.
 */
static void vm_drop(PcodeVm *vm, int32_t n)
{
    if (n > 0)
        vm->sp = (n < vm->sp) ? vm->sp - n : 0;
}

/*
 * Resolve a taken branch through the decoder's convention so the width and the
 * offset base cannot drift from opcodes.c. Returns 0 and *targetOut on success.
 */
static int vm_branch(const uint8_t *code, size_t len, size_t pc,
                     const PcodeInstr *in, size_t *targetOut)
{
    PcodeDecodeResult r = Pcode_JumpTarget(code, len, pc, in, targetOut);

    if (r == PCODE_DECODE_PC_OOB) {
        return PCVM_JUMP_TARGET_OOB;
    }
    if (r != PCODE_DECODE_OK) {
        return PCVM_DECODE;
    }
    return PCVM_OK;
}

/* PD-V1 — single re-pin point if values.c ends up with its own op numbering. */
static int pcode_value_op(uint8_t opcode)
{
    return (int)opcode;
}

/* Map a compare-jump opcode onto the value-compare op it tests (PD-V4 covers
 * the J*Z forms, which compare against zero instead of a second operand). */
static int pcode_compare_op(uint8_t opcode)
{
    switch (opcode) {
    case PC_OP_JEQ:  return PCODE_OPCODE_TEQ;
    case PC_OP_JNE:  return PCODE_OPCODE_TNE;
    case PC_OP_JLT:  return PCODE_OPCODE_TLT;
    case PC_OP_JGT:  return PCODE_OPCODE_TGT;
    case PC_OP_JLE:  return PCODE_OPCODE_TLE;
    case PC_OP_JGE:  return PCODE_OPCODE_TGE;
    case PC_OP_JGTZ: return PCODE_OPCODE_TGT;
    case PC_OP_JGEZ: return PCODE_OPCODE_TGE;
    case PC_OP_JLTZ: return PCODE_OPCODE_TLT;
    case PC_OP_JLEZ: return PCODE_OPCODE_TLE;
    default:         return -1;
    }
}

/* Zero of the same tag as `a`, for the J*Z forms. Entity references compare as
 * their slot index, so entity zero is the zero; strings and code values have no
 * ordering against zero. */
static int pc_zero_like(const PcodeValue *a, PcodeValue *zero)
{
    if (a->tag == (uint8_t)PCV_INT) {
        *zero = pc_int(0);
        return 0;
    }
    if (a->tag == (uint8_t)PCV_FLOAT) {
        *zero = pc_float(0.0f);
        return 0;
    }
    if (a->tag == (uint8_t)PCV_ENTITY) {
        *zero = pc_entity(0);          /* entity 0 (find miss is -1, not 0) */
        return 0;
    }
    return -1;
}

/* ------------------------------------------------------------------------ */
/* Call / exec frames (PD-V17/V18).                                           */
/* ------------------------------------------------------------------------ */

/*
 * The current frame's locals window size — the port's stand-in for the distance
 * between this frame's exec-stack base and the next frame's. A frame that
 * declares nothing gets the default window; a callee's declaration is the routine
 * entry header's locals-reserve byte (PD-V17). Clamped to the arena so the value
 * is always a usable bound.
 */
static int vm_locals_window(const PcodeVm *vm)
{
    int n = vm->localCount;

    if (n <= 0) {
        return PC_LOCALS_PER_FRAME;
    }
    if (n > PC_LOCALS_MAX) {
        return PC_LOCALS_MAX;
    }
    return n;
}

/*
 * Enter a callee frame (PD-V17/V18). `target` is the routine's CODE ADDRESS, i.e.
 * the address of its 2-byte entry header, exactly as the engine's CALL sees it:
 *   entry[0] = dwords of locals to reserve, entry[1] = args to move off the value
 *   stack, callee body = target + 2   (PC_Interpret LAB_00458597).
 * `target` is object-BASE-relative; `codeBase` is the object-relative offset of the
 * `code` buffer (0x14 for a bound object's code region, 0 for a raw buffer), so the
 * header is read at code[target - codeBase]. See the body for why.
 *
 * It validates the target and the header, checks the frame cap, the argument
 * count against the value stack and the declared window, and only then mutates
 * anything: it pushes the caller's [self][returnPc][localsBase] triple, copies
 * the arguments from the top of the value stack into the callee's locals[0..argc)
 * (deepest value = locals[0] = leftmost argument), pops them off the value stack,
 * switches the VM to the callee's window and reports the body pc.
 *
 * Returns 0 with *pcOut set, or -1 with vm->fault set and NOTHING consumed:
 * PCVM_CALL_TARGET_OOB (target is before the buffer or its header runs past it),
 * PCVM_FRAME_OVERFLOW (call deeper than PC_FRAME_MAX), PCVM_STACK_UNDERFLOW
 * (fewer than argc values on the stack), PCVM_LOCALS_OVERFLOW (argc exceeds the
 * declared reserve, or the new window does not fit locals[]).
 */
static int vm_enter_frame(PcodeVm *vm, const uint8_t *code, size_t len,
                          size_t returnPc, size_t target, size_t codeBase,
                          size_t *pcOut)
{
    int idx, base, window;
    int reserve, argc, i;
    size_t hidx;

    /* CALL/CALLD operands are object-BASE-relative code addresses — the address of
     * the routine's 2-byte entry header, exactly as PC_Interpret computes it
     * (target + objectBase). The buffer the VM runs is object->code, which starts
     * OBJECT_HEADER_SIZE (0x14) past the object base, so the buffer index of that
     * header is target - codeBase. codeBase is 0x14 for a bound object and 0 for a
     * raw buffer (the selftest assembles code values as buffer indices). Reading
     * the header at the raw object-relative address instead reads 0x14 bytes too
     * far into the blob — the COMPANY stack-underflow. */
    if (target < codeBase) {                   /* routine address is before the buffer */
        vm->fault = PCVM_CALL_TARGET_OOB;
        return -1;
    }
    hidx = target - codeBase;
    if (hidx + 2 > len) {                      /* code address or its header is OOB */
        vm->fault = PCVM_CALL_TARGET_OOB;
        return -1;
    }
    reserve = (int)code[hidx];                 /* entry[0]: locals dwords to reserve */
    argc    = (int)code[hidx + 1];             /* entry[1]: args to move             */
    if (vm->frameDepth >= PC_FRAME_MAX) {      /* call deeper than the cap (PD-V17) */
        vm->fault = PCVM_FRAME_OVERFLOW;
        return -1;
    }
    if (vm->sp < argc) {                       /* bounds before any mutation */
        vm->fault = PCVM_STACK_UNDERFLOW;
        return -1;
    }
    window = vm_locals_window(vm);
    base   = vm->localsBase + window;          /* the engine's exec SP */
    if (argc > reserve) {                      /* args must land inside the window */
        vm->fault = PCVM_LOCALS_OVERFLOW;
        return -1;
    }
    if (base + reserve > PC_LOCALS_MAX) {      /* window would run off the arena */
        vm->fault = PCVM_LOCALS_OVERFLOW;
        return -1;
    }

    idx = vm->frameDepth;                      /* the callee's frame index */
    vm->frames[idx].returnPc        = returnPc;
    vm->frames[idx].savedLocalCount = vm->localCount;
    vm->frames[idx].localsBase      = vm->localsBase;
    vm->frames[idx].selfEntity      = vm->selfEntity;
    vm->frames[idx].selfPoolBase    = vm->entityPoolBase;
    vm->frames[idx].selfIndex       = vm->selfIndex;
    vm->frames[idx].selfPoolCount   = vm->selfPoolCount;

    /* PD-V18: move the arguments from the expression stack into the callee's
     * locals, deepest value first, then drop them from the value stack. The engine
     * copies raw dwords (its locals carry no tags); PcodeValue carries one, so the
     * port copies the whole slot. */
    for (i = 0; i < argc; i++) {
        vm->locals[base + i] = vm->stack[vm->sp - argc + i];
    }
    vm->sp -= argc;

    vm->localsBase = base;
    vm->localCount = reserve;                  /* the callee's declared window */
    vm->frameDepth = idx + 1;
    *pcOut = hidx + 2;                         /* body follows the 2-byte header */
    return 0;
}

/*
 * Leave the current frame on I_RET: restore the caller's locals window base,
 * localCount and self from the frame the callee occupies, and report the pc to
 * resume — the reverse of the [self][returnPc][localsBase] triple the CALL pushed,
 * which is also the engine's pop order in case 0x7c. The caller must have checked
 * frameDepth > 1 (an entry-frame I_RET is a clean stop, not a frame pop). The RET
 * operand (exec-stack adjustment, PD-V19) is realised by this window release.
 */
static size_t vm_leave_frame(PcodeVm *vm)
{
    int         idx = vm->frameDepth - 1;      /* the callee's frame index */
    const PcodeFrame *f = &vm->frames[idx];
    size_t      returnPc = f->returnPc;

    vm->localsBase = f->localsBase;
    vm->localCount = f->savedLocalCount;
    vm->selfEntity     = f->selfEntity;
    vm->entityPoolBase = f->selfPoolBase;
    vm->selfIndex      = f->selfIndex;
    vm->selfPoolCount  = f->selfPoolCount;
    vm->frameDepth = idx;                      /* caller is now the top frame */
    return returnPc;
}

/*
 * PD-V21 — dispatch a prim call. `codeValue` is the target read as a signed value
 * and MUST be negative (the caller has already tested that). It maps to the bound
 * object's Prims entry by index = -(codeValue + 1) (the retail "(-1 - v)" table
 * offset, scripting.md §2.2), the host function is resolved by that entry's NAME
 * through the process-global registry (lazy, case-sensitive — scripting.md §6),
 * `aux` arguments are popped into source order (args[0] = deepest = first pushed),
 * and the prim is invoked. Two prim shapes are dispatched here:
 *   - a SINGLE-value prim (PcodePrimFn) writes one *ret; the dispatcher pushes it
 *     unless it is void (the port's calling convention, PD-P1).
 *   - a MULTI-value prim (PcodePrimMultiFn, prims.h) pushes its own results through
 *     PcodeVm_Push and returns no *ret; the dispatcher pushes NOTHING after it, so
 *     the prim owns its stack effect exactly as the retail multi-push natives do
 *     (PC_Prim_keyNormalFor @ 0x453400 pushes three floats, PC_Prim_manyKeyValuesFor
 *     @ 0x4535b0 pushes N floats then a count). A multi prim is identified by its
 *     registry entry carrying a non-NULL multifn.
 *
 * Returns 0 on success (the caller advances pc past the CALL) or -1 with vm->fault
 * set: PCVM_PRIM_UNREGISTERED when no object is bound, the index is outside the
 * Prims table, or no host fn is registered under the name; PCVM_STACK_UNDERFLOW
 * when fewer than `aux` values are on the stack (checked before any pop, so a bad
 * arity never mutates the stack); PCVM_PRIM_FAULT when the prim itself returns a
 * nonzero code (a multi prim's own PcodeVm_Push overflow instead leaves the
 * stack-overflow fault the push set). None of these can crash: every table read is
 * bounds-checked and the registry call is null-guarded inside PcodePrim_*Call.
 */
static int vm_call_prim(PcodeVm *vm, int32_t codeValue)
{
    const ObjectEntry *prims;
    const ObjectEntry *entry;
    PcodePrim         *prim;
    PcodeValue         args[PC_STACK_MAX];
    PcodeValue         ret;
    uint32_t           primCount;
    uint32_t           index;
    int                argc;
    int                i;

    if (vm->object == NULL) {                  /* no object -> identity is meaningless */
        vm->fault = PCVM_PRIM_UNREGISTERED;
        return -1;
    }
    index = (uint32_t)(-(codeValue + 1));      /* codeValue < 0, so this cannot overflow */
    prims = Object_Table(vm->object, OBJECT_TABLE_PRIMS, &primCount);
    if (prims == NULL || index >= primCount) {
        vm->fault = PCVM_PRIM_UNREGISTERED;
        return -1;
    }
    entry = &prims[index];
    prim  = PcodePrims_FindByName(entry->name);/* retail binds the loaded record by name */
    if (prim == NULL || (prim->fn == NULL && prim->multifn == NULL)) {
        PcodePrims_ReportUnregistered(entry->name);  /* measurement hook */
        /* setFaceFlags is unregistered in RETAIL too: the interpreter prints
         * "Primary (%s) unregistered!" and continues, touching no stack slot. A
         * registered no-op would pop its declared 2 args where InitSwimming pushes 1. */
        if (PcodePrims_IsRetailUnregistered(entry->name))
            return 0;
        vm->fault = PCVM_PRIM_UNREGISTERED;
        return -1;
    }
    argc = (int)entry->aux;                    /* declared arity from the object record */
    if (argc < 0 || argc > PC_STACK_MAX) {
        vm->fault = PCVM_PRIM_UNREGISTERED;
        return -1;
    }
    if (vm->sp < argc) {                       /* bounds before any pop (PD-V14 style) */
        vm->fault = PCVM_STACK_UNDERFLOW;
        return -1;
    }
    for (i = argc - 1; i >= 0; i--) {          /* top of stack is the last/innermost arg */
        if (vm_pop(vm, &args[i]) != 0) {
            return -1;
        }
    }
    if (prim->multifn != NULL) {               /* multi-value prim: it pushes its own results */
        if (PcodePrim_MultiCall(prim, vm, args, argc) != 0) {
            if (vm->fault == PCVM_OK) {        /* keep a stack-overflow the push already set */
                vm->fault = PCVM_PRIM_FAULT;
            }
            return -1;
        }
        return 0;                              /* a multi prim leaves no *ret to push */
    }
    memset(&ret, 0, sizeof ret);
    if (PcodePrim_Call(prim, vm, args, argc, &ret) != 0) {
        vm->fault = PCVM_PRIM_FAULT;
        return -1;
    }
    if (ret.tag != (uint8_t)PCV_VOID) {        /* a void prim leaves nothing on the stack */
        if (vm_push(vm, ret) != 0) {
            return -1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------ */
/* Variable access (N / G / L scopes). M / S fault without an entity (PD-V12). */
/* ------------------------------------------------------------------------ */

/* Type letter (0=I 1=F 2=S 3=C 4=E) -> the tag the opcode declares. */
static uint8_t pc_type_tag(int type)
{
    switch (type) {
    case 0:  return (uint8_t)PCV_INT;
    case 1:  return (uint8_t)PCV_FLOAT;
    case 2:  return (uint8_t)PCV_STRING;
    case 3:  return (uint8_t)PCV_CODE;
    default: return (uint8_t)PCV_ENTITY;   /* 4 */
    }
}

/*
 * A freshly-declared (unwritten) variable reads back as a typed zero (PD-V13a).
 *
 * The string case is an INDEX, not a null pointer, and that is deliberate. Retail
 * has no null string: a tag-3 slot is a raw DWORD read as DAT_0052e5e4[idx], so
 * the zero image in a string slot means "string-table index 0" — the same zero
 * image the entity case already models as entity index 0 rather than a null
 * pointer. A null char * was the wrong zero here: it is not a comparable string
 * (values.c rejects it as a type error), and on COMPANY that single mismatch was
 * the whole of the residual type-error class — 8 actors, all I_JNE (0x14) of an
 * unwritten local string slot against a literal, where retail compares the two
 * raw dwords, finds them unequal, and takes the branch. Index 0 resolves to real
 * text and produces the same branch outcome.
 */
static PcodeValue pc_typed_zero(int type)
{
    switch (type) {
    case 0:  return pc_int(0);
    case 1:  return pc_float(0.0f);
    case 2:  return pc_value((uint8_t)PCV_STRING_INDEX);   /* string-table index 0 */
    case 3:  return pc_code(0);
    default: return pc_value((uint8_t)PCV_ENTITY);   /* entity index 0 */
    }
}

/*
 * The 32-bit image a value contributes to a variable slot. Every tag except a
 * resolved PCV_STRING keeps its payload in the low four bytes of the value union,
 * which is the single DWORD PC_Interpret moves (`puVar12[sp] = DAT_...[idx]` on
 * extract, `DAT_...[idx] = DAT_006d4924[sp]` on deposit), so this is that copy.
 * A resolved PCV_STRING is a POINTER and must go through pc_string_index_of()
 * first; nothing here may silently truncate one, because a truncated pointer that
 * later reads back as a string is the raw-index-as-char* class the string audit
 * removed.
 */
static uint32_t pc_raw32(const PcodeValue *v)
{
    uint32_t u = 0u;

    memcpy(&u, &v->v, sizeof u);
    return u;
}

/* One of the engine's slot dwords, tagged with the type the opcode declares. */
static PcodeValue pc_from_raw32(uint32_t raw, uint8_t tag)
{
    PcodeValue v = pc_value(tag);

    memcpy(&v.v, &raw, sizeof raw);
    return v;
}

/*
 * Map a resolved PCV_STRING pointer back to the string-table index retail would
 * have stored. PINNED: a retail tag-3 value slot holds an INDEX into the runtime
 * string table DAT_0052e5e4, never a char* — I_PUSHS (case 0x5) pushes the index,
 * I_EXMS/I_EXSS (cases 0x34/0x39, decomp 80084..80121) push the member dword
 * tagged 3, and the member deposits (cases 0x4d/0x52, decomp 80330..80380) store
 * that dword verbatim. So `self.member = "text"` writes the INDEX, not a pointer.
 * The port resolves index -> text at push time (PD-V22), so a raw-dword store has
 * to undo that resolution. Matching is by POINTER IDENTITY against the same table
 * Object_String() reads, which recovers the index that produced the pointer
 * exactly and keeps two entries holding identical text distinct — retail's own
 * index-equality behaviour (values.c PD5).
 *
 * Returns 1 with *outIndex set, or 0 when the pointer is not in the bound object's
 * table (a host prim's own buffer, say). The caller must then fault: there is no
 * dword that names such a pointer, and inventing one is exactly the unsafe move
 * this function exists to prevent.
 */
static int pc_string_index_of(const PcodeVm *vm, const char *s, uint32_t *outIndex)
{
    int32_t i = (vm->object != NULL) ? Object_StringIdentity(vm->object, s) : -1;

    if (i < 0)
        return 0;
    *outIndex = (uint32_t)i;
    return 1;
}

/*
 * Resolve a PCV_STRING_INDEX for a value-level op (compare). Retail compares a
 * tag-3 slot as the raw dword it is, i.e. two string-table indices compared
 * numerically, so retail string equality is index equality; this port chose
 * content comparison instead (values.c PD5), so an index that names a table entry
 * is resolved to its text here and then compared like any other PCV_STRING. An
 * index that does not resolve (no bound object, or past the end of the table) is
 * left alone, and values.c rejects it as a non-string operand — the same fault as
 * before, never a comparison against NULL text.
 */
static void vm_resolve_string_index(const PcodeVm *vm, PcodeValue *v)
{
    const char *s;

    if (v->tag != (uint8_t)PCV_STRING_INDEX || vm->object == NULL) {
        return;
    }
    s = Object_String(vm->object, (int32_t)v->v.code);
    if (s != NULL) {
        v->tag = (uint8_t)PCV_STRING;
        v->v.s = s;
    }
}

/* Two table indices compare raw, as retail does (string equality IS index equality).
 * An index is only turned into text when the other side is already text. */
static void vm_resolve_string_pair(const PcodeVm *vm, PcodeValue *a, PcodeValue *b)
{
    if (a->tag == (uint8_t)PCV_STRING) vm_resolve_string_index(vm, b);
    if (b->tag == (uint8_t)PCV_STRING) vm_resolve_string_index(vm, a);
}

/*
 * Resolve a G/L/N slot pointer and bounds-check the index (PD-V15). scope is
 * PC_SCOPE_NATURAL, PC_SCOPE_GLOBAL or PC_SCOPE_LOCAL (the caller has already
 * rejected M/S). Returns 0 with *slotOut set, or -1 with vm->fault set.
 */
static int vm_slot(PcodeVm *vm, int scope, unsigned idx, PcodeValue **slotOut)
{
    if (scope == PC_SCOPE_NATURAL) {
        /* PD-V12: the operand byte indexes the object's Nats table. Same bound
         * rule as globals — a bound object's real count is the bound even when it
         * is 0, an unbound VM is bounded by capacity. */
        int nbound;
        if (vm->natCount > 0)           nbound = vm->natCount;
        else if (vm->object != NULL)    nbound = 0;
        else                            nbound = PC_NATS_MAX;
        if (idx >= (unsigned)PC_NATS_MAX || (int)idx >= nbound) {
            vm->fault = PCVM_VAR_RANGE;
            return -1;
        }
        *slotOut = &vm->nats[idx].value;
        return 0;
    }
    if (scope == PC_SCOPE_GLOBAL) {
        /* When an object is bound its real global count is the bound EVEN IF 0
         * (a 0-global object rejects all access); unbound VMs bound by capacity
         * (audit: former 'globalCount>0' let a 0-global object read any slot). */
        int gbound;
        if (vm->globalCount > 0)          gbound = vm->globalCount;  /* explicit count */
        else if (vm->object != NULL)      gbound = 0;                /* bound, 0 globals: reject all */
        else                              gbound = PC_GLOBALS_MAX;  /* unbound: capacity */
        if (idx >= (unsigned)PC_GLOBALS_MAX || (int)idx >= gbound) {
            vm->fault = PCVM_VAR_RANGE;
            return -1;
        }
        *slotOut = &vm->globals[idx];
        return 0;
    }
    /* PC_SCOPE_LOCAL: the slot index is relative to the current frame's locals
     * window (PD-V17), whose size is the frame's declared locals count. The engine
     * does not bounds-check a local at all (DAT_006d4a68[v + frameBase] is a raw
     * index), so both the window and the array are checked here — the port is the
     * stricter one. */
    {
        int bound = vm_locals_window(vm);

        if ((int)idx >= bound || vm->localsBase + (int)idx >= PC_LOCALS_MAX) {
            vm->fault = PCVM_VAR_RANGE;
            return -1;
        }
        *slotOut = &vm->locals[vm->localsBase + (int)idx];
        return 0;
    }
}

/*
 * Write gate for deposits. A natural whose read-only bit is set refuses the write
 * entirely — retail prints "Attempted write to Read Only Natural %s" and stores
 * nothing (PC_Interpret cases 0x3c..0x40 test `*(byte *)(var + 0x18) & 8`).
 * Called BEFORE anything is popped, so a refused write leaves the stack as it was,
 * like a bounds fault does. G/L are always writable.
 *
 * DELIBERATE ASYMMETRY, mirroring retail rather than tidying it up: the read-only
 * test exists ONLY on the deposit path. I_ALTNA/NS/NM/ND (0x55/0x58/0x5b/0x5e) and
 * I_INCN/I_DECN (0x61/0x64) write the same var+0xc with no such test, so in the
 * original a read-only natural can still be altered and incremented. This port
 * reproduces that (only DP faults) rather than "fixing" it, because behavioural
 * equivalence with tnp.exe is the goal; the divergence a fix would cause is a
 * script that runs here and aborts there. Flagged for the verifier in
 * research/notes/analysis/pcode-calling.md.
 */
static int vm_writable(PcodeVm *vm, int scope, unsigned idx)
{
    if (scope == PC_SCOPE_NATURAL && idx < (unsigned)PC_NATS_MAX &&
        vm->nats[idx].readOnly) {
        vm->fault = PCVM_NAT_READONLY;
        return 0;
    }
    return 1;
}

/* True for the scopes this stage can back; M/S fault with their own note. */
static int vm_scope_supported(PcodeVm *vm, int scope, unsigned opcode)
{
    if (scope == PC_SCOPE_NATURAL || scope == PC_SCOPE_GLOBAL ||
        scope == PC_SCOPE_LOCAL) {
        return 1;
    }
    /* member/self are handled by vm_extract_member / vm_deposit_member before this
     * is reached; reaching it with M/S means no entity is bound, which faults here. */
    pcvm_probe(opcode, PCVM_UNIMPLEMENTED, -1, -1);
    vm->fault = PCVM_UNIMPLEMENTED;
    return 0;
}

/* ------------------------------------------------------------------------ */
/* Entity-member access (M / S scopes). PINNED address rule:                    */
/* poolBase + entityIndex*444 + memberIndex*4 (entity-members.md §0). The engine  */
/* computes DAT_005245d0 + (entityIndex*0x6f + memberIndex)*4; the port keeps a   */
/* pool base + index instead of a single borrowed entity.                          */
/* ------------------------------------------------------------------------ */

/*
 * Pre-check shared by the M and S member ops, run BEFORE any pop (PD-V14): a pool
 * must be bound (else PCVM_UNIMPLEMENTED, the prior stage's fault) and the member
 * operand must lie inside the 444-byte entity (else PCVM_MEMBER_RANGE — the port
 * is stricter than the engine, which adds the raw byte operand with no bound).
 * Returns 1 when the access may proceed, 0 with vm->fault set and the stack
 * untouched.
 */
static int vm_member_precheck(PcodeVm *vm, unsigned member, unsigned opcode)
{
    if (vm->entityPoolBase == NULL) {
        pcvm_probe(opcode, PCVM_UNIMPLEMENTED, -1, -1);
        vm->fault = PCVM_UNIMPLEMENTED;
        return 0;
    }
    if (member >= (unsigned)PC_ENTITY_MEMBER_COUNT) {   /* 4*member + 4 > 444 */
        vm->fault = PCVM_MEMBER_RANGE;
        return 0;
    }
    return 1;
}

/*
 * Resolve poolBase + index*444 + member*4 once the entity index is known. The
 * index is clamped to entity 0 when outside the 512-slot pool, matching the
 * engine's permissive EntityFromIndex use (scripts pass -1 sentinels). The member
 * bound is already covered by vm_member_precheck. Returns the 4-byte member
 * address, or NULL with vm->fault set.
 */
static uint8_t *vm_entity_member(PcodeVm *vm, int index, unsigned member)
{
    /* PINNED retail behaviour: the engine clamps an out-of-range popped entity
     * index to entity 0 (the M/S address is base+idx*444; the original's
     * EntityFromIndex-style use is permissive). Scripts rely on -1 meaning "no
     * entity" and then read a member anyway; faulting here stopped the real
     * player_spawn service on such a read. Reproduce the clamp. */
    if (index < 0 || index >= PC_ENTITY_MAX_SLOTS)
        index = 0;
    return (uint8_t *)vm->entityPoolBase
         + (size_t)index * (size_t)PC_ENTITY_SIZE_BYTES
         + (size_t)member * 4u;
}

/*
 * I_EXM<type> / I_EXS<type>: read the 4-byte member and push it tagged per the
 * type letter (the raw bytes are identical for every type; only the tag differs,
 * exactly as in the engine). The M scope pops the entity INDEX on top of the stack
 * and addresses it (rccobj.h `e *[m_1] <type>`); the S scope uses the self index
 * and pushes without popping (self is implicit). The member operand and the pool
 * binding are checked before any pop; the popped index is checked after it is read
 * (the engine likewise pops the index before using it).
 */
static int vm_extract_member(PcodeVm *vm, int scope, int type, unsigned member,
                             unsigned opcode)
{
    int         index;
    uint8_t    *addr;
    uint32_t    raw;
    PcodeValue  pushed;

    if (!vm_member_precheck(vm, member, opcode)) {
        return -1;                       /* faulted before touching the stack */
    }
    if (scope == PC_SCOPE_MEMBER) {      /* pop the entity index (top) */
        PcodeValue ref;
        if (vm_pop(vm, &ref) != 0) {
            return -1;
        }
        index = ref.v.i;
    } else {
        index = vm->selfIndex;
    }
    addr = vm_entity_member(vm, index, member);
    if (addr == NULL) {
        return -1;                       /* entity index out of range */
    }
    raw = pc_rd32(addr);
    switch (type) {
    case 0:  pushed = pc_int((int32_t)raw); break;
    case 1:  { float f; memcpy(&f, &raw, sizeof f); pushed = pc_float(f); } break;
    case 2:  pushed = pc_string_index(raw); break;  /* string member = string-table index */
    case 3:  pushed = pc_code(raw); break;
    default: pushed = pc_entity((int32_t)raw); break;
    }
    return vm_push(vm, pushed);
}

/*
 * I_DPM<type> / I_DPS<type>: pop the value (and, for the M scope, the entity INDEX
 * above it — rccobj.h `d e *[m_1]`, entity index on top) and store its 32-bit
 * form at poolBase + entityIndex*444 + member*4 (the M scope uses the popped
 * index, the S scope the self index). The type letter only decides the float<->int
 * coercion, matching the engine (only the F cases differ from the grouped
 * I/S/C/E cases in the decomp): an F member stores a float (int->float if the
 * pushed value was int); any other member stores an int (float->int if it was
 * float). A resolved PCV_STRING is stored as its string-table INDEX (see below),
 * and one with no table identity faults PCVM_TYPE. The pool binding and
 * member operand are checked before any pop; the popped index after it is read.
 */
static int vm_deposit_member(PcodeVm *vm, int scope, int type, unsigned member,
                             unsigned opcode)
{
    int         index;
    uint8_t    *addr;
    PcodeValue  ref;
    PcodeValue  val;
    uint32_t    payload;
    int         need;
    int         isFloat;

    if (!vm_member_precheck(vm, member, opcode)) {
        return -1;                       /* pool/member bounds, before any pop */
    }
    need = (scope == PC_SCOPE_MEMBER) ? 2 : 1;   /* entity index + value, or value alone */
    if (vm->sp < need) {                          /* bounds before any pop (PD-V14) */
        vm->fault = PCVM_STACK_UNDERFLOW;
        return -1;
    }
    if (scope == PC_SCOPE_MEMBER) {
        if (vm_pop(vm, &ref) != 0) {              /* entity index is on top */
            return -1;
        }
        index = ref.v.i;
    } else {
        index = vm->selfIndex;
    }
    if (vm_pop(vm, &val) != 0) {
        return -1;
    }
    addr = vm_entity_member(vm, index, member);
    if (addr == NULL) {
        return -1;                       /* entity index out of range */
    }
    /* Retail stores the popped DWORD verbatim for every tag except 2 (cases
     * 0x4b/0x4d/0x4e/0x4f for the M scope and 0x50/0x52/0x53/0x54 for the S
     * scope, decomp 80330..80395), and a retail tag-3 slot holds a string-table
     * INDEX rather than a char*. So I_DPSS / I_DPMS write the INDEX — that is the
     * answer to "does retail store the string index, not the pointer": yes, and
     * the member is a raw dword, so nothing else could fit. The port resolved the
     * index to text at push time (PD-V22), so recover the index by identity here;
     * a pointer with no table identity still faults rather than storing a dword
     * that names nothing, which keeps the string-index safety intact. */
    isFloat = (val.tag == (uint8_t)PCV_FLOAT);
    if (val.tag == (uint8_t)PCV_STRING) {
        if (!pc_string_index_of(vm, val.v.s, &payload)) {
            pcvm_probe(opcode, PCVM_TYPE, (int)val.tag, pc_type_tag(type));
            vm->fault = PCVM_TYPE;
            return -1;
        }
    } else {
        memcpy(&payload, &val.v, sizeof payload); /* int/code/index/entity/float all live in the low 4 bytes */
    }
    if (type == 1) {                              /* F member: store a float */
        if (!isFloat) {
            float f = (float)(int32_t)payload;
            memcpy(&payload, &f, sizeof payload);
        }
    } else if (isFloat) {                         /* non-F member: store an int */
        payload = (uint32_t)Pcode_FloatToInt(val.v.f);
    }
    pc_wr32(addr, payload);
    return 0;
}

/*
 * I_EX<scope><type>: read the slot and push it.
 *
 * RETAIL RULE (PINNED, PC_Interpret cases 0x23..0x36): an extract is a raw DWORD
 * copy plus a tag taken from the opcode's own type letter — I_EXLI (0x2d) is
 * `puVar12[sp] = DAT_006d4a68[v + param_2]; goto LAB_00457e9d` (tag 1) and
 * I_EXLF (0x2e) is the identical copy `goto LAB_004581dc` (tag 2), decomp
 * 80042..80049. The engine's variable storage carries NO tags, so there is no
 * stored type to disagree with and no check of any kind: the declared letter wins
 * and the bits move unchanged. The port keeps a tag per slot, so a mismatch is
 * representable here — and it is not malformed bytecode: on COMPANY that shape
 * alone (an int-shaped dword read by I_EXLF) accounts for 42 of the 156
 * type-errors, every one of them a zero dword.
 *
 * The one case the port cannot follow is a resolved PCV_STRING: retail's slot
 * dword is a string-table INDEX where the port's is a char*, and re-tagging a
 * pointer as an int/float/code/entity dword would let a later read fabricate a
 * pointer from truncated bits. That case stays a fault. Every other re-tagging
 * moves only 32-bit integer-domain bits and cannot produce a pointer.
 */
static int vm_extract(PcodeVm *vm, int scope, int type, unsigned idx, unsigned opcode)
{
    PcodeValue *slot;
    PcodeValue  pushed;
    uint8_t     want;

    if (scope == PC_SCOPE_MEMBER || scope == PC_SCOPE_SELF) {
        return vm_extract_member(vm, scope, type, idx, opcode);
    }
    if (!vm_scope_supported(vm, scope, opcode)) {
        return -1;
    }
    if (vm_slot(vm, scope, idx, &slot) != 0) {
        return -1;
    }
    want = pc_type_tag(type);
    if (slot->tag == want) {
        pushed = *slot;
    } else if (slot->tag == (uint8_t)PCV_VOID) {
        pushed = pc_typed_zero(type);          /* PD-V13a */
    } else if (slot->tag == (uint8_t)PCV_STRING) {
        pcvm_probe(opcode, PCVM_TYPE, (int)slot->tag, (int)want);
        vm->fault = PCVM_TYPE;                 /* a pointer is not a slot dword */
        return -1;
    } else if (want == (uint8_t)PCV_STRING) {
        /* retail tags the raw dword 3 and a tag-3 dword IS a string-table index,
         * so the port's index tag is the faithful shape (PD-V13b generalised). */
        pushed = pc_from_raw32(pc_raw32(slot), (uint8_t)PCV_STRING_INDEX);
    } else {
        pushed = pc_from_raw32(pc_raw32(slot), want);
    }
    return vm_push(vm, pushed);
}

/*
 * I_DP<scope><type>: pop the top value and store it as the declared type.
 *
 * RETAIL RULE (PINNED, cases 0x3c..0x54): a deposit checks NO declared type either.
 * For a non-float-declared slot the engine converts only a float — cases
 * 0x41/0x43/0x44/0x45 (globals) and 0x46/0x48/0x49/0x4a (locals), decomp
 * 80262..80320: `if (tag == 2) { lVar27 = CRT_FloatToInteger(); store lVar27; }
 * else store the popped dword verbatim` — so a float into a string local becomes
 * its rounded int and an int into an entity local is the int. For a
 * float-declared slot (0x42/0x47) the mirror holds: an int becomes `(float)(int)`
 * and a float is stored unchanged.
 *
 * The port stores the value tagged with the DECLARED type, because the engine's
 * next I_EX<type> supplies that same tag from its own opcode letter — so the two
 * models agree on every observable read while the port keeps its typed slots. A
 * string-declared slot is the exception: retail's string dword is an INDEX, so an
 * index-shaped payload keeps the index tag rather than being read back as a char*.
 */
static int vm_deposit(PcodeVm *vm, int scope, int type, unsigned idx, unsigned opcode)
{
    PcodeValue *slot;
    PcodeValue  val;
    uint8_t     want;

    if (scope == PC_SCOPE_MEMBER || scope == PC_SCOPE_SELF) {
        return vm_deposit_member(vm, scope, type, idx, opcode);
    }
    if (!vm_scope_supported(vm, scope, opcode)) {
        return -1;                 /* bounds checked before the pop */
    }
    if (vm_slot(vm, scope, idx, &slot) != 0) {
        return -1;                 /* bounds checked before the pop */
    }
    if (!vm_writable(vm, scope, idx)) {
        return -1;                 /* read-only natural: nothing is popped */
    }
    if (vm_pop(vm, &val) != 0) {
        return -1;
    }
    /* A resolved string (PCV_STRING = char*) must be stored as its string-table
     * INDEX, not the ASLR-dependent pointer (audit: string slot = index). */
    if (val.tag == (uint8_t)PCV_STRING && vm->object != NULL) {
        uint32_t index = 0;                  /* text outside the table stores 0 */
        (void)pc_string_index_of(vm, val.v.s, &index);
        val = pc_from_raw32(index, (uint8_t)PCV_STRING_INDEX);
    }
    want = pc_type_tag(type);
    if (val.tag == (uint8_t)PCV_VOID) {
        val = pc_typed_zero(type);
    } else if (val.tag == want) {
        /* store verbatim */
    } else if (want == (uint8_t)PCV_FLOAT) {
        val = pc_float((float)(int32_t)pc_raw32(&val));  /* retail `(float)(int)slot` */
    } else if (val.tag == (uint8_t)PCV_FLOAT) {
        /* PINNED (cases 0x46, 0x48..0x4a): a float rounds into a non-float slot. */
        val = pc_int(Pcode_FloatToInt(val.v.f));
    } else if (want == (uint8_t)PCV_STRING) {
        val = pc_from_raw32(pc_raw32(&val), (uint8_t)PCV_STRING_INDEX);
    } else {
        val = pc_from_raw32(pc_raw32(&val), want);
    }
    *slot = val;
    return 0;
}

/*
 * I_ALT<scope>{A,S,M,D}: slot = slot OP pop(), slot as the LEFT operand (PD-V16).
 * altop is 0=add 1=sub 2=mul 3=div, which maps onto the opcode bytes ADD..DIV.
 */
static int vm_alter(PcodeVm *vm, int scope, unsigned altop, unsigned idx,
                    unsigned opcode)
{
    PcodeValue *slot;
    PcodeValue  lhs;
    PcodeValue  rhs;
    PcodeValue  out;

    if (!vm_scope_supported(vm, scope, opcode)) {
        return -1;
    }
    if (vm_slot(vm, scope, idx, &slot) != 0) {
        return -1;
    }
    if (vm_pop(vm, &rhs) != 0) {
        return -1;
    }
    lhs = *slot;
    if (lhs.tag == (uint8_t)PCV_VOID) {
        /* Retail slots are untyped and start as 0: the operand's type decides. */
        lhs = (rhs.tag == (uint8_t)PCV_FLOAT) ? pc_float(0.0f) : pc_int(0);
    }
    if (Pcode_ValueArith(PC_OP_ADD + (int)altop, lhs, rhs, &out) != 0) {
        pcvm_probe(opcode, PCVM_TYPE, (int)lhs.tag, (int)rhs.tag);
        vm->fault = PCVM_TYPE;
        return -1;
    }
    *slot = out;
    return 0;
}

/*
 * I_INC<scope> / I_DEC<scope>: slot +/- one of the slot's own type (PD-V16).
 * incdec is 0=inc 1=dec. An unwritten slot is treated as int 0 first.
 */
static int vm_incdec(PcodeVm *vm, int scope, unsigned incdec, unsigned idx,
                     unsigned opcode)
{
    PcodeValue *slot;
    PcodeValue  cur;
    PcodeValue  one;
    PcodeValue  out;

    if (!vm_scope_supported(vm, scope, opcode)) {
        return -1;
    }
    if (vm_slot(vm, scope, idx, &slot) != 0) {
        return -1;
    }
    cur = *slot;
    if (cur.tag == (uint8_t)PCV_VOID)
        cur = pc_int(0);                    /* never written: retail reads 0 */
    if (cur.tag == (uint8_t)PCV_FLOAT) {
        one = pc_float(1.0f);
    } else if (cur.tag == (uint8_t)PCV_INT) {
        one = pc_int(1);
    } else if (cur.tag == (uint8_t)PCV_ENTITY || cur.tag == (uint8_t)PCV_STRING_INDEX ||
               cur.tag == (uint8_t)PCV_CODE) {
        /* PINNED (decomp 78219-78255): the int form adds +-1 to the raw dword whatever
         * the slot holds; outrageLeaveLevelCallback walks actors this way. */
        slot->v.i = (int32_t)((uint32_t)slot->v.i + (incdec ? 0xffffffffu : 1u));
        return 0;
    } else {
        pcvm_probe(opcode, PCVM_TYPE, (int)cur.tag, -1);
        vm->fault = PCVM_TYPE;
        return -1;
    }
    if (Pcode_ValueArith(incdec ? PC_OP_SUB : PC_OP_ADD, cur, one, &out) != 0) {
        pcvm_probe(opcode, PCVM_TYPE, (int)cur.tag, (int)one.tag);
        vm->fault = PCVM_TYPE;
        return -1;
    }
    *slot = out;
    return 0;
}

/*
 * Dispatch one variable-access opcode (35..102). The scope and type letters are
 * recovered from the opcode's position in its contiguous sub-range:
 *   EX/DP: 5 types per scope, scopes grouped N,G,L,M,S  -> scope = g/5, type = g%5
 *   ALT:   3 scopes (N,G,L) per op (A,S,M,D)           -> altop = g/3, scope = g%3
 *   INCDEC:3 scopes (N,G,L) per op (inc,dec)          -> incdec  = g/3, scope = g%3
 * Returns 0 on success (caller advances pc) or -1 with vm->fault set.
 */
static int vm_variable_op(PcodeVm *vm, const uint8_t *code, size_t pc,
                          const PcodeInstr *instr)
{
    unsigned op   = instr->opcode;
    unsigned vidx = code[pc + 1];   /* the single operand byte (PD-V11) */

    if (op <= (unsigned)PC_OP_EX_LAST) {
        unsigned g = op - (unsigned)PC_OP_EX_FIRST;
        return vm_extract(vm, (int)(g / 5u), (int)(g % 5u), vidx, op);
    }
    if (op <= (unsigned)PC_OP_DP_LAST) {
        unsigned g = op - (unsigned)PC_OP_DP_FIRST;
        return vm_deposit(vm, (int)(g / 5u), (int)(g % 5u), vidx, op);
    }
    if (op <= (unsigned)PC_OP_ALT_LAST) {
        unsigned g = op - (unsigned)PC_OP_ALT_FIRST;
        return vm_alter(vm, (int)(g % 3u), g / 3u, vidx, op);
    }
    /* PC_OP_INC_FIRST .. PC_OP_INC_LAST */
    {
        unsigned g = op - (unsigned)PC_OP_INC_FIRST;
        return vm_incdec(vm, (int)(g % 3u), g / 3u, vidx, op);
    }
}

/* ------------------------------------------------------------------------ */
/* Public entry points                                                       */
/* ------------------------------------------------------------------------ */

void PcodeVm_Init(PcodeVm *vm)
{
    if (vm == NULL) {
        return;
    }
    memset(vm, 0, sizeof *vm);
}

void PcodeVm_BindObject(PcodeVm *vm, const PcodeObject *obj)
{
    if (vm == NULL) {
        return;
    }
    vm->object = obj;
    if (obj != NULL) {
        uint32_t g = Object_GlobalCount(obj);
        uint32_t n = Object_NatCount(obj);

        /* A one-byte variable operand can never index past PC_GLOBALS_MAX, so the
         * clamp only keeps globalCount honest for the PD-V15 bounds check. */
        vm->globalCount = (g > (uint32_t)PC_GLOBALS_MAX)
                          ? PC_GLOBALS_MAX : (int)g;
        /* Same for the Nats table (PD-V12): it is the bound of the N namespace. */
        vm->natCount = (n > (uint32_t)PC_NATS_MAX) ? PC_NATS_MAX : (int)n;
    } else {
        vm->globalCount = 0;
        vm->natCount    = 0;
    }
}

void PcodeVm_SetNatReadOnly(PcodeVm *vm, unsigned index, int readOnly)
{
    if (vm == NULL || index >= (unsigned)PC_NATS_MAX) {
        return;
    }
    vm->nats[index].readOnly = (uint8_t)(readOnly ? 1 : 0);
}

void PcodeVm_SetSelf(PcodeVm *vm, void *poolBase, int index)
{
    if (vm == NULL) {
        return;
    }
    if (poolBase == NULL || index < 0 || index >= PC_ENTITY_MAX_SLOTS) {
        vm->entityPoolBase = NULL;
        vm->selfEntity     = NULL;
        vm->selfIndex      = 0;
        vm->selfPoolCount  = 0;
        return;
    }
    vm->entityPoolBase = poolBase;
    vm->selfIndex      = index;
    vm->selfPoolCount  = PC_ENTITY_MAX_SLOTS;
    vm->selfEntity     = (uint8_t *)poolBase + (size_t)index * (size_t)PC_ENTITY_SIZE_BYTES;
}

void PcodeVm_SetSelfEntity(PcodeVm *vm, void *entity)
{
    /* Compatibility shim: a bare entity pointer is bound as a one-slot pool, so the
     * derived self index is 0 and member access addresses entity + 4*member exactly
     * as the earlier single-entity model did. PcodeVm_SetSelf is the engine-faithful
     * path (real pool base + slot index, cross-entity addressing). */
    PcodeVm_SetSelf(vm, entity, 0);
    if (vm != NULL && vm->entityPoolBase != NULL) {
        vm->selfPoolCount = 1;   /* one-slot shim: only index 0 is valid (audit F7) */
    }
}

#define PCVM_PUSH(value)   do { if (vm_push(vm, (value)) != 0) { goto finished; } } while (0)
#define PCVM_POP(dst)      do { if (vm_pop(vm, &(dst)) != 0) { goto finished; } } while (0)
#define PCVM_SET_FAULT(c)  do { vm->fault = (c); goto finished; } while (0)

/* Taken branch: resolve through the decoder, then continue there. */
#define PCVM_BRANCH_TAKEN()                                                \
    do {                                                                   \
        int branchRc = vm_branch(code, len, pc, &instr, &target);           \
        if (branchRc != PCVM_OK) {                                         \
            vm->fault = branchRc;                                          \
            goto finished;                                                 \
        }                                                                  \
        pc = target;                                                       \
    } while (0)

static int vm_run(PcodeVm *vm, const uint8_t *code, size_t len, size_t entryPc,
                  int resume)
{
    PcodeInstr        instr;
    PcodeDecodeResult dec;
    size_t            pc = 0;
    size_t            target;
    size_t            codeBase = 0;
    int               steps;
    int               most;
    int               truth;

    if (vm == NULL) {
        return PCVM_NULL_ARG;
    }
    most = vm->maxSteps > 0 ? vm->maxSteps : PCVM_MAX_STEPS;
    vm->fault = PCVM_OK;
    vm->suspended = 0;
    if (code == NULL || len == 0 || entryPc >= len) {
        vm->fault = PCVM_PC_OOB;
        return vm->fault;
    }

    pc = entryPc;

    /* CALL/CALLD operands are object-base-relative code addresses, but `code` is a
     * buffer that may start partway into the object. When the caller passes a bound
     * object's code region (world.c passes object->code = blob + OBJECT_HEADER_SIZE),
     * the buffer's object-relative base is code - blob, and a routine at object
     * address A lives at buffer index A - codeBase. A raw buffer (the selftest) is
     * not inside any bound object, so codeBase stays 0 and code values are buffer
     * indices — which is exactly how the selftest assembles them. */
    if (vm->object != NULL && code >= vm->object->blob &&
        code < vm->object->blob + vm->object->blobSize) {
        codeBase = (size_t)(code - vm->object->blob);
    }

    /* Each Execute run starts in the entry frame (depth 1) with frame base 0 —
     * exactly what PC_Interpret's own callers pass as param_2, e.g.
     * PC_Con_RunService: PC_Interpret(routineAddr + 1 + objectBase, 0). The entry
     * frame's window is the service's 1-byte locals reserve: PC_CallScriptFunction
     * reads the byte at codeAddr and turns it into the entry exec SP, and world.c
     * enters at codeAddr + 1, so that header byte is the one just before the body,
     * at code[entryPc - 1]. A raw buffer (codeBase 0) has no such header and keeps
     * the default window. globalCount / natCount come from PcodeVm_BindObject. */
    if (!resume) {
        vm->frameDepth = 1;
        vm->localsBase = 0;
        vm->localCount  = (codeBase != 0 && entryPc >= 1) ? (int)code[entryPc - 1] : 0;
        /* PC_CallScriptFunction sets the value-stack SP=0 before PC_Interpret(
         * service.codeAddr+1, 0) -- each top-level call starts with an EMPTY value
         * stack. Not resetting it let a stale sp underflow the next entity. */
        vm->sp = 0;
    }

    for (steps = 0; steps < most; steps++) {
        /*
         * Pcode_DecodeOne bounds-checks pc, the opcode byte and the whole
         * operand, so every code[pc + 1 + k] read below is inside the buffer.
         */
        dec = Pcode_DecodeOne(code, len, pc, &instr);
        if (dec != PCODE_DECODE_OK) {
            PCVM_SET_FAULT(PCVM_DECODE);
        }

        switch (instr.opcode) {

        /* ---- push ------------------------------------------------------ */
        case PC_OP_NOP:
            pc = instr.nextPc;
            continue;

        case PC_OP_PSHIB:
            PCVM_PUSH(pc_int((int32_t)(int8_t)code[pc + 1]));
            pc = instr.nextPc;
            continue;

        case PC_OP_PSHIW:
            PCVM_PUSH(pc_int((int32_t)(int16_t)pc_rd16(code + pc + 1)));
            pc = instr.nextPc;
            continue;

        case PC_OP_PSHID:
            PCVM_PUSH(pc_int((int32_t)pc_rd32(code + pc + 1)));
            pc = instr.nextPc;
            continue;

        case PC_OP_PUSHF:
            PCVM_PUSH(pc_float(pc_rd_f32(code + pc + 1)));
            pc = instr.nextPc;
            continue;

        case PC_OP_PUSHS: {  /* PD-V2 / PD-V22: index, resolved when an object is bound */
            uint32_t   index = (uint32_t)pc_rd16(code + pc + 1);
            PcodeValue pushed = pc_string_index(index);

            if (vm->object != NULL) {
                const char *s = Object_String(vm->object, (int32_t)index);

                if (s != NULL) {               /* valid index -> real string text */
                    pushed = pc_value((uint8_t)PCV_STRING);
                    pushed.v.s = s;            /* points into the borrowed blob */
                }
                /* else: out of range -> keep the raw index (never deref an int) */
            }
            PCVM_PUSH(pushed);
            pc = instr.nextPc;
            continue;
        }

        case PC_OP_PUSHC:
            PCVM_PUSH(pc_code(pc_rd32(code + pc + 1)));
            pc = instr.nextPc;
            continue;

        case PC_OP_PUSHZ:
            PCVM_PUSH(pc_int(0));
            pc = instr.nextPc;
            continue;

        case PC_OP_PUSHN1:
            PCVM_PUSH(pc_int(-1));
            pc = instr.nextPc;
            continue;

        case PC_OP_SELF:
            /* Push the self entity INDEX as PCV_ENTITY (rccobj.h `* e`), matching
             * the engine, which pushes DAT_006d4a64 (the self index). The M-scope
             * ops address the index they pop and the S ops use this same self
             * index, both as poolBase + index*444 + member*4 (entity-members.md).
             * With no pool bound it faults as before (PCVM_UNIMPLEMENTED). */
            if (vm->entityPoolBase == NULL) {
                pcvm_probe(instr.opcode, PCVM_UNIMPLEMENTED, -1, -1);
                PCVM_SET_FAULT(PCVM_UNIMPLEMENTED);
            }
            PCVM_PUSH(pc_entity(vm->selfIndex));
            pc = instr.nextPc;
            continue;

        /* ---- arithmetic / logic (delegated to values.c) ---------------- */
        case PCODE_OPCODE_ADD:
        case PCODE_OPCODE_SUB:
        case PCODE_OPCODE_MUL:
        case PCODE_OPCODE_DIV:
        case PCODE_OPCODE_MOD:
        case PCODE_OPCODE_BAND:
        case PCODE_OPCODE_LAND:
        case PCODE_OPCODE_BOR:
        case PCODE_OPCODE_LOR:
        case PCODE_OPCODE_BXOR:
        case PCODE_OPCODE_SHL:
        case PCODE_OPCODE_SHR: {
            PcodeValue a;
            PcodeValue b;
            PcodeValue out;

            PCVM_POP(b);            /* pushed second = right operand */
            PCVM_POP(a);
            if (Pcode_ValueArith(pcode_value_op(instr.opcode), a, b, &out) != 0) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)a.tag, (int)b.tag);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            PCVM_PUSH(out);
            pc = instr.nextPc;
            continue;
        }

        case PCODE_OPCODE_BNOT:    /* PD-V7: unary — `b` is a VOID placeholder */
        case PCODE_OPCODE_LNOT:
        case PCODE_OPCODE_NEG: {
            PcodeValue a;
            PcodeValue out;

            PCVM_POP(a);
            if (Pcode_ValueArith(pcode_value_op(instr.opcode), a, pc_void(), &out) != 0) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)a.tag, -1);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            PCVM_PUSH(out);
            pc = instr.nextPc;
            continue;
        }

        /* ---- compare: pushes int 0/1 ----------------------------------- */
        case PCODE_OPCODE_TEQ:
        case PCODE_OPCODE_TNE:
        case PCODE_OPCODE_TLT:
        case PCODE_OPCODE_TGT:
        case PCODE_OPCODE_TLE:
        case PCODE_OPCODE_TGE: {
            PcodeValue a;
            PcodeValue b;

            PCVM_POP(b);
            PCVM_POP(a);
            /* A member-extracted string arrives as a raw table index (EXMS/EXSS);
             * resolve it so it compares as text against a literal, per the port's
             * content-comparison decision (values.c PD5). */
            vm_resolve_string_pair(vm, &a, &b);
            if (Pcode_ValueCompare(pcode_value_op(instr.opcode), a, b, &truth) != 0) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)a.tag, (int)b.tag);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            PCVM_PUSH(pc_int(truth ? 1 : 0));
            pc = instr.nextPc;
            continue;
        }

        /* ---- convert --------------------------------------------------- */
        case PCODE_OPCODE_CVIF:
        case PCODE_OPCODE_CVFI: {
            PcodeValue a;
            PcodeValue out;

            PCVM_POP(a);
            /* PINNED 0x457eb4: CVFI only relabels a non-float. StockBackpack (0x34380)
             * relies on it: an item name crosses a float member as its string reference
             * and BackpackPickup casts it back. Here that reference is the table index. */
            if (a.tag == (uint8_t)PCV_STRING) {
                uint32_t index;
                if (pc_string_index_of(vm, a.v.s, &index))
                    a = pc_string_index(index);
            }
            if (Pcode_ValueConvert(pcode_value_op(instr.opcode), a, &out) != 0) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)a.tag, -1);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            PCVM_PUSH(out);
            pc = instr.nextPc;
            continue;
        }

        /* ---- stack shufflers ------------------------------------------- */
        case PC_OP_POP1: case PC_OP_POP2: case PC_OP_POP3: case PC_OP_POP4:
        case PC_OP_POP5: case PC_OP_POP6: case PC_OP_POP7: case PC_OP_POP8:
            vm_drop(vm, (int32_t)instr.opcode - PC_OP_POP1 + 1);
            pc = instr.nextPc;
            continue;

        case PC_OP_POP:            /* PD-V5: count comes off the stack */
        {
            PcodeValue n;

            PCVM_POP(n);
            if (n.tag != (uint8_t)PCV_INT) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)n.tag, -1);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            if (n.v.i < 0) {
                PCVM_SET_FAULT(PCVM_STACK_UNDERFLOW);
            }
            vm_drop(vm, n.v.i);
            pc = instr.nextPc;
            continue;
        }

        case PC_OP_POPD:           /* PD-V5: count is the operand byte */
            vm_drop(vm, (int32_t)code[pc + 1]);
            pc = instr.nextPc;
            continue;

        case PC_OP_DUP: {
            PcodeValue top;

            if (vm_peek_top(vm, &top) != 0) {
                goto finished;
            }
            PCVM_PUSH(top);
            pc = instr.nextPc;
            continue;
        }

        case PC_OP_XCHG: {
            PcodeValue swap;

            if (vm->sp < 2) {
                PCVM_SET_FAULT(PCVM_STACK_UNDERFLOW);
            }
            swap = vm->stack[vm->sp - 1];
            vm->stack[vm->sp - 1] = vm->stack[vm->sp - 2];
            vm->stack[vm->sp - 2] = swap;
            pc = instr.nextPc;
            continue;
        }

        case PC_OP_DUPX: {         /* PD-V6: d1 d2 -> d2 d1 d2 */
            PcodeValue top;

            if (vm->sp < 2) {
                PCVM_SET_FAULT(PCVM_STACK_UNDERFLOW);
            }
            top = vm->stack[vm->sp - 1];
            vm->stack[vm->sp - 1] = vm->stack[vm->sp - 2];
            vm->stack[vm->sp - 2] = top;
            PCVM_PUSH(top);
            pc = instr.nextPc;
            continue;
        }

        /* ---- jumps ------------------------------------------------------ */
        case PC_OP_JMP:
            PCVM_BRANCH_TAKEN();
            continue;

        case PC_OP_JZ:
        case PC_OP_JNZ: {
            PcodeValue a;
            int        isZero;

            PCVM_POP(a);
            /* PINNED (PC_Interpret cases 0x76, 0x77): the raw dword against 0, whatever its
             * type. crouch_ai (0xa087) asks an actor field that way. */
            if (a.tag == (uint8_t)PCV_STRING) {
                uint32_t index;                 /* retail has the id here; 0 is "NULL" */
                isZero = a.v.s == NULL || (pc_string_index_of(vm, a.v.s, &index) && index == 0u);
            } else if (a.tag != (uint8_t)PCV_VOID) {
                isZero = (a.v.i == 0);
            } else {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)a.tag, -1);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            if (isZero == (instr.opcode == PC_OP_JZ)) {
                PCVM_BRANCH_TAKEN();
            } else {
                pc = instr.nextPc;
            }
            continue;
        }

        case PC_OP_JEQ: case PC_OP_JNE: case PC_OP_JLT:
        case PC_OP_JGT: case PC_OP_JLE: case PC_OP_JGE: {
            PcodeValue a;
            PcodeValue b;

            PCVM_POP(b);
            PCVM_POP(a);
            vm_resolve_string_pair(vm, &a, &b);
            if (Pcode_ValueCompare(pcode_compare_op(instr.opcode), a, b, &truth) != 0) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)a.tag, (int)b.tag);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            if (truth) {
                PCVM_BRANCH_TAKEN();
            } else {
                pc = instr.nextPc;
            }
            continue;
        }

        case PC_OP_JGTZ: case PC_OP_JGEZ: case PC_OP_JLTZ: case PC_OP_JLEZ: {
            PcodeValue a;
            PcodeValue zero;

            PCVM_POP(a);
            if (pc_zero_like(&a, &zero) != 0) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)a.tag, -1);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            if (Pcode_ValueCompare(pcode_compare_op(instr.opcode), a, zero, &truth) != 0) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)a.tag, (int)zero.tag);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            if (truth) {
                PCVM_BRANCH_TAKEN();
            } else {
                pc = instr.nextPc;
            }
            continue;
        }

        case PC_OP_DJNZ: {         /* PD-V3: [v_1 a_2] */
            /* PINNED (PC_Interpret case 0x78): the operand byte is a LOCAL index off
             * the frame base; that raw dword is decremented and the jump is taken
             * while it is still > 0 (signed), so a zero or negative counter falls
             * through. The value stack is not touched. */
            PcodeValue *ctr;

            if (vm_slot(vm, PC_SCOPE_LOCAL, code[pc + 1], &ctr) != 0) {
                goto finished;
            }
            ctr->v.i = (int32_t)((uint32_t)ctr->v.i - 1u);
            if (ctr->v.i > 0) {
                PCVM_BRANCH_TAKEN();
            } else {
                pc = instr.nextPc;
            }
            continue;
        }

        /* ---- calls (PD-V17/V18/V21) ------------------------------------- */
        case PC_OP_CALL: {         /* indirect: pop a CODE value and call it */
            PcodeValue codeVal;
            size_t     newPc;
            int32_t    cv;

            PCVM_POP(codeVal);
            if (codeVal.tag != (uint8_t)PCV_CODE) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)codeVal.tag, -1);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            cv = (int32_t)codeVal.v.code;
            if (cv < 0) {                       /* negative code value = a prim (PD-V21) */
                if (vm_call_prim(vm, cv) != 0) {
                    goto finished;
                }
                pc = instr.nextPc;
                continue;
            }
            /* The popped value is the routine's CODE ADDRESS, i.e. the address of
             * its entry header; the args the caller pushed below it move into the
             * callee's locals here (PD-V18). */
            if (vm_enter_frame(vm, code, len, instr.nextPc,
                               (size_t)codeVal.v.code, codeBase, &newPc) != 0) {
                goto finished;
            }
            pc = newPc;
            continue;
        }

        case PC_OP_CALLD: {        /* direct: 4-byte code-address operand */
            size_t  newPc;
            int32_t cv = (int32_t)pc_rd32(code + pc + 1);

            if (cv < 0) {                       /* direct call to a prim (PD-V21) */
                if (vm_call_prim(vm, cv) != 0) {
                    goto finished;
                }
                pc = instr.nextPc;
                continue;
            }
            if (vm_enter_frame(vm, code, len, instr.nextPc, (size_t)cv, codeBase, &newPc) != 0) {
                goto finished;
            }
            pc = newPc;
            continue;
        }

        /* ---- stops ------------------------------------------------------ */
        case PC_OP_RET:            /* PD-V8/V19: pops the exec frame */
            if (vm->frameDepth <= 1) {
                goto finished;      /* return from the entry frame: clean stop */
            }
            pc = vm_leave_frame(vm);
            continue;

        case PC_OP_END:
            goto finished;          /* terminate the process: clean stop */

        case PC_OP_SUS:            /* 0x7d: save the process, stop (0x4581.. PCsav) */
            if (vm->selfEntity == NULL) {
                PCVM_SET_FAULT(PCVM_SUSPEND);   /* no entity to own the process */
            }
            vm->suspended = 1;
            vm->resumePc  = instr.nextPc;
            goto finished;

        case PC_OP_DLY: {          /* 0x7f: pop a delay, set self+0x64, stop */
            /* PINNED (PC_Interpret case 0x7f): a zero or negative-int delay stores
             * -1 (never think again); a negative float is stored as is; otherwise the
             * delay is ADDED to the current next-think, or to CurrentTime when that is
             * already negative. Adding to next-think (not to "now") is what keeps a
             * periodic think drift-free. The process then ends. */
            PcodeValue d;
            float      delay, next;
            uint8_t   *nextp;

            if (vm->selfEntity == NULL) {
                PCVM_SET_FAULT(PCVM_SUSPEND);
            }
            PCVM_POP(d);
            nextp = (uint8_t *)vm->selfEntity + 0x64;
            memcpy(&next, nextp, sizeof next);
            if (d.tag == (uint8_t)PCV_FLOAT) {
                delay = d.v.f;
                if (delay == 0.0f) {
                    next = -1.0f;
                } else if (delay < 0.0f) {
                    next = delay;
                } else {
                    next = delay + ((next < 0.0f) ? vm->clock : next);
                }
            } else if (d.v.i <= 0) {
                next = -1.0f;
            } else {
                next = (float)d.v.i + ((next < 0.0f) ? vm->clock : next);
            }
            memcpy(nextp, &next, sizeof next);
            goto finished;
        }

        case PC_OP_ABORT:
            PCVM_SET_FAULT(PCVM_ABORT);

        /* ---- jump table (PINNED at PC_Interpret case 0x79, decomp 80820..80916) --- *
         * Pop the selector, then walk the JT record chain from the operand byte.
         * The selector is the popped DWORD, converted only when its tag is 2
         * (`if (tag == 2) { lVar27 = CRT_FloatToInteger(); uVar15 = lVar27; }`) —
         * every other tag is used as the raw dword, so no tag combination faults.
         * Each record either branches (execution resumes at the branch target) or
         * is not taken and the scan continues at the NEXT RECORD, not past the
         * table (`LAB_0045851b: puVar17 = puVar16; if (!bVar24) <done>; goto
         * LAB_004583ce;`). JT_END ends the scan and resumes after itself.
         * Record widths, operand fields and the `target = offsetField + int16`
         * convention all come from the decoder's own walk (Pcode_WalkJumpTable),
         * so the VM and the disassembler cannot drift apart.
         */
        case PC_OP_JTAB: {
            PcodeJumpTabRecord recs[PCVM_JTAB_MAX];
            PcodeValue         key;
            PcodeDecodeResult  jr;
            size_t             endPc = 0;
            size_t             newPc;
            int32_t            v;
            int              nrec = 0;
            int              i;

            PCVM_POP(key);
            if (key.tag == (uint8_t)PCV_FLOAT) {
                PcodeValue iv;
                if (Pcode_ValueConvert(PCODE_OPCODE_CVFI, key, &iv) != 0) {
                    pcvm_probe(instr.opcode, PCVM_TYPE, (int)key.tag, -1);
                    PCVM_SET_FAULT(PCVM_TYPE);
                }
                v = iv.v.i;
            } else {
                v = (int32_t)pc_raw32(&key);      /* retail uses the raw dword for tag != 2 */
            }

            jr = Pcode_WalkJumpTable(code, len, &instr, recs, PCVM_JTAB_MAX,
                                     &nrec, &endPc);
            if (jr != PCODE_DECODE_OK) {
                pcvm_probe(instr.opcode, PCVM_DECODE, -1, -1);
                PCVM_SET_FAULT(PCVM_DECODE);
            }
            if (nrec > PCVM_JTAB_MAX) {           /* walk reports the TOTAL count */
                pcvm_probe(instr.opcode, PCVM_DECODE, -1, -1);
                PCVM_SET_FAULT(PCVM_DECODE);
            }

            newPc = endPc;                        /* defensive: the walk ends at JT_END */
            for (i = 0; i < nrec; i++) {
                const PcodeJumpTabRecord *r = &recs[i];
                uint32_t   cmp;
                int        taken = 0;
                int64_t    tgt = 0;

                switch (r->kind) {
                case PCODE_JT_END:
                    newPc = r->nextAddr;
                    goto jtab_scan_done;
                case PCODE_JT_EQB:
                    cmp = (uint32_t)code[r->addr + 1];              /* zero-extended byte */
                    taken = ((uint32_t)v == cmp);
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_EQW:
                    cmp = (uint32_t)(int16_t)pc_rd16(code + r->addr + 1);
                    taken = ((uint32_t)v == cmp);
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_EQD:
                    cmp = pc_rd32(code + r->addr + 1);
                    taken = ((uint32_t)v == cmp);
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_NE:
                    cmp = pc_rd32(code + r->addr + 1);
                    taken = ((uint32_t)v != cmp);
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_LT:
                    taken = (v < (int32_t)pc_rd32(code + r->addr + 1));
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_GT:
                    taken = ((int32_t)pc_rd32(code + r->addr + 1) < v);
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_LE:
                    taken = (v <= (int32_t)pc_rd32(code + r->addr + 1));
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_GE:
                    taken = ((int32_t)pc_rd32(code + r->addr + 1) <= v);
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_RANGE:
                    /* `if ((int)v < lo || hi < (int)v) puVar16 = rec + 0xb;` — out of
                     * range means NOT taken, and the scan continues at the next
                     * record; in range branches to the record's own offset field. */
                    if (v < r->lo || r->hi < v) {
                        newPc = r->nextAddr;
                        continue;
                    }
                    taken = 1;
                    tgt = (int64_t)r->offsetField + (int64_t)r->offset;
                    break;
                case PCODE_JT_TABLE: {
                    /* entry i lives at tableAddr + 2*i (tableAddr = rec+9 + the
                     * record's own 2-byte base field, as the decoder computed it)
                     * and holds an offset relative to its OWN address, the same
                     * convention as every other branch here. */
                    size_t entryAddr;
                    uint32_t idx;

                    if (v < r->lo || r->hi < v) {
                        newPc = r->nextAddr;
                        continue;
                    }
                    idx       = (uint32_t)(v - r->lo);
                    entryAddr = r->tableAddr + (size_t)idx * 2u;
                    if (entryAddr + 2u > len) {   /* already excluded by the walk */
                        pcvm_probe(instr.opcode, PCVM_DECODE, -1, -1);
                        PCVM_SET_FAULT(PCVM_DECODE);
                    }
                    tgt   = (int64_t)entryAddr + (int64_t)(int16_t)pc_rd16(code + entryAddr);
                    taken = 1;
                    break;
                }
                default:
                    /* JT_DEFAULT (11): retail prints "PC_MAN: Unknown opcode in
                     * JmpTbl! [%d]" and advances ONE byte, then keeps scanning.
                     * Its width is unpinned (opcodes.h PD3), so Pcode_DecodeOne
                     * refuses such a table before this loop runs and the case is
                     * unreachable here. */
                    pcvm_probe(instr.opcode, PCVM_DECODE, -1, -1);
                    PCVM_SET_FAULT(PCVM_DECODE);
                }

                if (taken) {
                    if (tgt < 0 || tgt >= (int64_t)len) {
                        PCVM_SET_FAULT(PCVM_JUMP_TARGET_OOB);
                    }
                    newPc = (size_t)tgt;
                    goto jtab_scan_done;
                }
                newPc = r->nextAddr;              /* not taken: next record */
            }
        jtab_scan_done:
            pc = newPc;
            continue;
        }

        /* ---- alternate self (PINNED at case 0x89, decomp 81107..81115) --------- *
         * rccobj.h writes I_CALLAS as `e c *`: the entity INDEX is on top and is
         * popped first, then the code target, and both fall into the shared CALL
         * epilogue LAB_00458597. There the engine pushes the CALLER's self, sets
         * DAT_006d4a64 to the popped index, pushes returnPc and the caller's frame
         * base, and runs the callee with that self; I_RET (case 0x7c) pops the
         * saved self back. So the alternate self is scoped to the callee frame.
         * On the prim path (negative target) the popped index is simply discarded —
         * LAB_00458597 overwrites the register before the native call — so self is
         * unchanged there.
         */
        case PC_OP_CALLAS: {
            PcodeValue selfVal;
            PcodeValue codeVal;
            size_t     newPc;
            int32_t    cv;
            int        altIndex;

            PCVM_POP(selfVal);                    /* entity index, on top */
            PCVM_POP(codeVal);
            if (codeVal.tag != (uint8_t)PCV_CODE) {
                pcvm_probe(instr.opcode, PCVM_TYPE, (int)codeVal.tag, -1);
                PCVM_SET_FAULT(PCVM_TYPE);
            }
            cv = (int32_t)codeVal.v.code;
            if (cv < 0) {                         /* prim call: alt self is discarded */
                if (vm_call_prim(vm, cv) != 0) {
                    goto finished;
                }
                pc = instr.nextPc;
                continue;
            }
            if (vm->entityPoolBase == NULL) {     /* no pool: same fault as the M/S ops */
                pcvm_probe(instr.opcode, PCVM_UNIMPLEMENTED, -1, -1);
                PCVM_SET_FAULT(PCVM_UNIMPLEMENTED);
            }
            altIndex = (int32_t)pc_raw32(&selfVal);
            if (altIndex < 0 || altIndex >= PC_ENTITY_MAX_SLOTS ||
                (vm->selfPoolCount > 0 && altIndex >= vm->selfPoolCount))
                altIndex = 0;                 /* retail clamp (member ops match) */
            /* Enter the frame FIRST: vm_enter_frame saves the caller's self into the
             * callee's frame, which is what makes I_RET restore it. Setting the
             * alternate self before the frame push would save the wrong value. */
            if (vm_enter_frame(vm, code, len, instr.nextPc, (size_t)cv, codeBase,
                               &newPc) != 0) {
                goto finished;
            }
            {
                int poolCount = vm->selfPoolCount;
                PcodeVm_SetSelf(vm, vm->entityPoolBase, altIndex);
                /* SetSelf resets the count to 512; preserve the caller's pool
                 * length (the one-slot shim would otherwise expose 512 slots). */
                if (poolCount > 0)
                    vm->selfPoolCount = poolCount;
            }
            pc = newPc;
            continue;
        }

        /* ---- valid, but not this stage ---------------------------------- */
        case PC_OP_RAND: {         /* 0x87: pop n, push rand() % n as an int   */
            /* PINNED (PC_Interpret case 0x87): a raw-zero operand yields 0 without
             * drawing; a float operand goes through the rounding float->int helper.
             * PORT GUARD: a float that rounds to 0 divides by zero in retail; here it
             * draws and yields 0. With no RNG installed the opcode still faults. */
            PcodeValue n;
            int32_t    m, r = 0;

            if (!PcodePrims_HasRand()) {
                pcvm_probe(instr.opcode, PCVM_UNIMPLEMENTED, -1, -1);
                PCVM_SET_FAULT(PCVM_UNIMPLEMENTED);
            }
            PCVM_POP(n);
            if (n.v.i != 0) {
                m = (n.tag == (uint8_t)PCV_FLOAT) ? Pcode_FloatToInt(n.v.f) : n.v.i;
                r = (int32_t)PcodePrims_Rand();
                r = (m == 0 || m == -1) ? 0 : r % m;
            }
            PCVM_PUSH(pc_int(r));
            pc = instr.nextPc;
            continue;
        }

        case PC_OP_CALLDAS:
            /* I_CALLDAS (138) is declared in rccobj.h but PC_Interpret has NO case
             * for it: 0x8a falls into the interpreter's `default:` arm, which prints
             * "PC_Parse: Unknown Code [138]" and stops. Retail therefore does not
             * implement it either, so there is nothing to pin and the port's
             * unimplemented fault is the faithful behaviour (opcodes.h cross-check
             * note 2). */
            pcvm_probe(instr.opcode, PCVM_UNIMPLEMENTED, -1, -1);
            PCVM_SET_FAULT(PCVM_UNIMPLEMENTED);

        default:
            if (instr.opcode >= PC_OP_VAR_FIRST && instr.opcode <= PC_OP_VAR_LAST) {
                /* EX/DP/ALT/INC/DEC family: N/G/L run; M/S run when an entity is
                 * bound (else fault). See vm_variable_op / vm_slot. */
                if (vm_variable_op(vm, code, pc, &instr) != 0) {
                    goto finished;
                }
                pc = instr.nextPc;
                continue;
            }
            PCVM_SET_FAULT(PCVM_DECODE);
        }
    }

    /* Only the step cap can leave the loop with no fault and no stop. */
    vm->fault = PCVM_STEP_LIMIT;

finished:
    if (vm->fault != PCVM_OK)
        vm->faultPc = pc;
    return vm->fault;
}

int PcodeVm_Execute(PcodeVm *vm, const uint8_t *code, size_t len, size_t entryPc)
{
    return vm_run(vm, code, len, entryPc, 0);
}

int PcodeVm_Resume(PcodeVm *vm, const uint8_t *code, size_t len, size_t resumePc)
{
    return vm_run(vm, code, len, resumePc, 1);
}
