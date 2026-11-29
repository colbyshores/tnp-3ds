# RCC / pcode — Raven C Compiler scripting VM

**Status:** `confirmed` instruction set and object format (recovered compiler source + docs). `hypothesis` that TNP uses this exact VM/version until matched against `tnp.exe`'s pcode interpreter.
**Primary sources:** `research/sources/rtsource/rcc-freeze/rccobj.h`, `CommonTypes.h`, `doc/rcc.txt`, `doc/rccobj.txt`.
**Lineage:** same scripting VM family as MageSlayer / Vampire engine (`rcc.txt:273` imports `mageslay.h`).

## Object (`.o`) file format (`doc/rccobj.txt:1-31`)

```
'RCC-OBJ',0            (8 bytes magic)
major version (4)      doc says 0; rccobj.h OBJECT_MAJOR_VERSION = 2
minor version (4)      doc says 7; rccobj.h OBJECT_MINOR_VERSION = 17
info table offset (4)
... pcode ...
... string heap ...
```

Info table: service table (`count`, then per service `name\0` + `pcode address`), then string table (`count`, then per string a 4-byte address into the string heap) (`doc/rccobj.txt:13-31`).

> **Version discrepancy (open question):** the doc text (major 0 / minor 7) disagrees with `rccobj.h:11-12` (`OBJECT_MAJOR_VERSION 2`, `OBJECT_MINOR_VERSION 17`). Treat the header as the newer authority; confirm against a shipped script object's header.

## Value types (`rccobj.h:206-214`)

`VTYPE_VOID, VTYPE_INT, VTYPE_FLOAT, VTYPE_STRING, VTYPE_CODE, VTYPE_ENTITY`.

## Instruction set (`rccobj.h:15-186`, `RCCInstruction_t`)

Stack machine. Operand-size legend (`rccobj.h:17-26`): `i` int, `u` uint, `f` float, `s` string index, `c` code ptr, `e` entity, `a` address, `v` var index, `m` entity member index.

Representative opcodes (full enum in `rccobj.h`):
- Push: `I_NOP, I_PSHIB/I_PSHIW/I_PSHID` (int byte/word/dword), `I_PUSHF, I_PUSHS, I_PUSHC, I_SELF, I_PUSHZ, I_PUSHN1` (`:28-35`, `179-183`).
- Arithmetic/compare: `I_ADD..I_MOD`, `I_TEQ..I_TGE`, `I_BAND/I_LAND/I_BOR/I_LOR/I_BXOR/I_BNOT/I_LNOT/I_NEG/I_SHL/I_SHR` (`:36-62`).
- Jumps: `I_JEQ..I_JGE`, `I_JMP, I_JZ, I_JNZ, I_DJNZ, I_JGTZ/I_JGEZ/I_JLTZ/I_JLEZ, I_JTAB` (`:47-52`, `160-164`, `174-177`).
- Variable access, 5 types × {natural,global,local,member,self} × {extract `I_EX*`, deposit `I_DP*`}: e.g. `I_EXNI, I_EXGF, I_EXLE, I_EXMS, I_EXSE, I_DPGI, I_DPMF, I_DPSE` (`:64-122`).
- Compound alter: `I_ALTNA/I_ALTGA/I_ALTLA` (add), `...S` (sub), `...M` (mul), `...D` (div) (`:124-135`); inc/dec `I_INCN..I_DECL` (`:137-142`).
- Stack: `I_POP1..I_POP8, I_POP, I_POPD, I_DUP, I_XCHG, I_DUPX` (`:144-153`, `158-159`, `171`).
- Convert: `I_CVIF, I_CVFI` (`:155-156`).
- Calls: `I_CALL` (indirect), `I_CALLD` (direct), `I_CALLAS/I_CALLDAS` (call with alternate self), `I_RET` (`:165-167`, `182-183`).
- Process control: `I_SUS` (suspend), `I_END` (terminate), `I_DLY` (delay), `I_RAND`, `I_ABORT` (`:168-172`, `180`).

Terminator `PCODE_INSTRUCTION_COUNT` (`:185`).

## Jump tables (`rccobj.h:188-204`, `doc/rccobj.txt:50-65`)

`I_JTAB` is followed by a jump table of commands: `JT_END, JT_EQB/JT_EQW/JT_EQD, JT_NE, JT_LT, JT_GT, JT_LE, JT_GE, JT_RANGE, JT_TABLE, JT_DEFAULT`. Each compares the top-of-stack to immediate data; on true, IP jumps to that case's address; `JT_END` = fall-through (`doc/rccobj.txt:50-65`).

## Routine frame (`doc/rccobj.txt:40-48`)

`I_CALL`/`I_CALLD` set IP from the operand. The routine entry frame is 2 DWORDs: [locals size to reserve on exec stack][count of args to move from expression stack into locals]. `I_RET` is followed by an immediate = exec-stack adjustment.

## Language surface (`doc/rcc.txt`)

`primary` (engine functions), `natural` (engine data), `service` (coroutine entrypoints), `routine`, `establish entity { ... }` (entity field schema), `code` pointers + `$(...)` indirect calls, multiple return values with `??` stack-top and `<-` multi-assign, `repeat`/`loop`/`until`/`switch` with `case a..b` ranges and `or` concatenation. Note `&&`/`||` do **not** short-circuit (`rcc.txt:281`); `repeat(0)` runs once (`rcc.txt:294`).

## Open questions

- Locate the pcode interpreter in `tnp.exe` (search for the opcode dispatch table sized `PCODE_INSTRUCTION_COUNT`, and the `"RCC-OBJ"` magic if scripts are embedded). This is the anchor for the AI/scripting subsystem.
- Confirm which version TNP ships (doc 0.7 vs header 2.17) and whether scripts are separate files in `TNP.VPK` or embedded.
