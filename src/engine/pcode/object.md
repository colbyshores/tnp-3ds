# `.RPC` object loader — `object.c` / `object.h`

The lane `README.md` in this directory covers the opcode table and decoder
(`opcodes.c`), a different lane. This file documents the object loader only.

Source of truth for the layout is the retail loader itself, `PC_LoadObject`
@ `004546c0`, decompiled at `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c:78209-78430`
(cited inline below). The recovered RCC 0.7 reference in
`research/sources/rtsource/rcc-freeze/` is *incomplete* — it predates the shipped
2.17 format and disagrees with it — so nothing here is taken from it.

## 1. Contract

`Object_Load(blob, len, &obj, &warnings)` parses a whole `.RPC` image out of a
caller-owned buffer. The loader copies nothing: every `name`, every string, and
`Object_CodeAt` point into the caller's blob, so the blob must outlive the
`PcodeObject`. `Object_Free` releases only the index arrays the loader allocated
through `PAL_Mem_Alloc`. No libc beyond `<stddef.h>`/`<stdint.h>`; allocation and
the file seam come from PAL, so the loader is usable from the engine, from a
tool, and from a test with no pack mounted.

## 2. Parse order (verified against the retail loader)

```
0x00  "RCC-OBJ\0"        magic, 8 bytes, NUL included in the compare   :78259
0x08  u32 major          must be 2, else refuse                        :78264
0x0c  u32 minor          != 17 warns and continues                     :78272
0x10  u32 infoOffset     base-relative offset of the info table        :78274
0x14  <code>             interpreter entry points, base-relative
      <string heap>      NUL-terminated strings
infoOffset:
      u32 serviceCount   then serviceCount records                     :78280
      u32 routineCount   then routineCount records                      :78307
      u32 primCount      then primCount records                         :78334
      u32 natCount       then natCount records                          :78374
      u32 entitySize     debug-compared against 444, never asserted     :78397
      u32 globalCount    count only — no per-global records             :78403
      u32 stringCount    then stringCount u32 heap offsets              :78408
      EOF
```

The three record shapes differ, which is the part the 0.7 reference gets wrong:

| table | record |
|---|---|
| Services, Routines | `name\0` `u32 codeAddr` `u16 sourceFileIndex` |
| Prims | `name\0` `u16 nativeIdentity` `u8 arity` |
| Nats | `name\0` `u8 valueType` |

Globals have a count and nothing else: retail allocates `globalCount * 4` bytes
of zeros (`"PC_Globals"`) and the object carries no names for them.

## 3. Region model

`code = blob + 0x14`, `stringHeap = lowest string offset`, `infoOffset` as read.
Both shipped objects tile the file exactly — header + code + heap + info table =
file size, with the heap's last string ending on `infoOffset`:

| | DEFAULT.RPC | SCRIPTS.RPC |
|---|---|---|
| version | 2.1 | 2.17 |
| size | 150,929 B | 369,781 B |
| code | 122,442 B @ `0x14` | 293,064 B @ `0x14` |
| string heap | 10,177 B @ `0x1de5e` | 30,319 B @ `0x478dc` |
| info table | `0x2061f` | `0x4ef4b` |
| Services / Routines | 215 / 446 (31 codeless) | 345 / 1242 (0 codeless) |
| Prims / Nats | 139 / 30 | 235 / 51 |
| entitySize | 332 | 400 |
| Globals / Strings | 24 / 807 | 143 / 2325 |
| nat types seen | 1:9 2:20 3:1 | 1:21 2:25 3:5 |
| case-variant name collisions | services 1, routines 2 | none |

`entitySize` is *not* a file-format constant: retail only prints
`"entsize is %d, actual is %d\n"` with the file's value against `0x1bc`
(444) through the level-1 debug channel (`:78397`). Neither shipped object
matches 444 (332 and 400), so the port keeps it as a warning and the loader
never uses the value.

## 4. What the loader guarantees beyond retail

The retail loader has no bounds checking at all: it walks `puVar7` forward on the
strength of the counts alone, so a corrupt count walks off the allocation. The
port rejects instead, and every rejection is a *refusal*, not a truncation:

- any read that would pass `len` → `OBJECT_ERR_TRUNCATED`; a count is rejected
  before it can drive an allocation if `count > bytesLeft / minRecordSize`;
- a name with no NUL before the end of the image → `OBJECT_ERR_TRUNCATED`;
- `infoOffset` outside `(0x14, len)` → `OBJECT_ERR_RANGE`;
- a `codeAddr` outside `[0x14, stringHeap)` → `OBJECT_ERR_RANGE`. Code cannot
  live in the header, and at or past the heap it is in the heap or the info
  table. Both shipped objects satisfy this: their lowest live address is exactly
  `0x14` and their highest (`0x1ddfc`, `0x4788a`) is below the heap start;
- a string offset outside `[0x14, infoOffset)`, or one whose string does not
  terminate before `infoOffset` → `OBJECT_ERR_RANGE`;
- the six sub-tables must close on EOF; leftover bytes are a warning
  (`trailingBytes`), never a silent ignore.

Warnings (load succeeds, retail prints the first two):
`minorMismatch`, `entitySizeMismatch`, `trailingBytes`, `unknownNatType`,
`unresolvableSource`. `ObjectWarnings.text` carries one line per finding, in that
order, using retail's own wording for the first two.

## 5. Findings that matter to the interpreter lane

1. **The runtime string table is heap strings, then service names.** Retail
   allocates `PC_Strings` with `(natsOfType3 + stringCount + serviceCount)` slots
   (`:78408`), fills `[0, stringCount)` from the heap offsets, then writes the
   *service* name pointers at `[stringCount, stringCount + serviceCount)` and
   bumps the runtime string count by `serviceCount`. `Object_String(o, i)`
   reproduces exactly that indexing, including the service extension. The
   type-3-nat reserve at the end is allocated but never filled by
   `PC_LoadObject` — 1 slot in DEFAULT.RPC, 5 in SCRIPTS.RPC.
2. **`sourceFileIndex` is a string index.** Every Service and Routine resolves
   through it: 661/661 in DEFAULT.RPC, 1587/1587 in SCRIPTS.RPC. The 31 DEFAULT
   routines whose `codeAddr` is `0xffffffff` resolve to the string `"NULL"`,
   which is string 0 in both files.
3. **`0xffffffff` means "declared, no code".** It is a sentinel, not an address:
   `Object_CodeAt` refuses it and `Object_FindRoutineByAddr` will not match it.
   Only DEFAULT.RPC uses it (31 routines); SCRIPTS.RPC has none.
4. **Name lookups are first-match case-insensitive, and real data has
   collisions.** DEFAULT.RPC contains services `"Rhoid"` (140) / `"RHOID"` (158)
   and routines `"Rhoid_Init"` (373) / `"RHOID_Init"` (398), `"RhoidAI"` (374) /
   `"RHOIDAI"` (399). Retail compares with `__strcmpi` and stops at the first hit,
   so `RHOID` resolves to record 140 — the mixed-case one. A port that compares
   case-sensitively, or prefers the exactly-cased record, dispatches those three
   names to different code than the original.
5. **Prim identity is `0xffff - index`** in both files, and the byte after it is
   the prim's argument count (retail prints it as such at `:78602`); observed
   arities run 0..9. `Object_FindPrimByIdentity` is the lookup the interpreter's
   prim dispatch needs.
6. **Nat `valueType` values seen are 1, 2, 3** (`int`, `float`, `string`);
   anything above `OBJECT_VTYPE_ENTITY` warns.
7. **String offsets are strictly increasing** and the heap is tiled with no slack
   in both files. The loader does not *require* sortedness (it only requires each
   string to terminate inside the heap), but the probe asserts it so drift shows
   up.

## 6. Tests

`tests/Makefile.object` (separate from the opcode lane's `tests/Makefile`):

```
make -f Makefile.object check                          # synthetic, no assets
make -f Makefile.object probe VPK=/path/to/TC/TNP.VPK  # real objects via Resource
make -f Makefile.object asan  VPK=/path/to/TC/TNP.VPK  # both under ASan/UBSan
```

`object_selftest` (335 checks) builds valid and deliberately broken objects in
memory: every header field, every truncation length, unterminated names, absurd
counts, out-of-range code addresses and string offsets, each warning on its own,
empty tables, the duplicate-name rule, and every lookup. `object_probe` (36
checks) mounts a user-supplied pack through `Resource_Init`/`Resource_LoadFile`
— so the RLE path is exercised before the parser sees a byte — and checks region
tiling, heap tiling, the string/service-name extension, every code address,
first-match lookups, and the census table above. Both are clean under
`-fsanitize=address,undefined`, and `object.c` compiles warning-free inside the
engine build (`make -C src/engine pcode/object.o`).

## 7. Not pinned

- *Why* 31 DEFAULT.RPC routines are codeless (stripped, or engine-provided
  implementations) — the sentinel is observed, its cause is not.
- The purpose of the type-3-nat reserve in `PC_Strings`; nothing in
  `PC_LoadObject` fills it.
- Whether `entitySize` was ever meant to gate loading. Retail only prints it.
- The nat `valueType` names beyond the 1/2/3 values seen in shipped data.
