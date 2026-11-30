# PCode (RCC Virtual Machine) Runtime Types

Evidence: `PC_LoadObject` @ `0x4546c0` (1 caller, 8 callees) is the authoritative
loader. Runtime consumers are spread across the interpreter (`DAT_0052e5e0` has 33
references, `DAT_0052e5f0` 54, `DAT_0052e5e4` 37 in the snapshot).

The engine loads **one** PCode object at a time. `PC_LoadObject` frees the previous
tables, `MM_Malloc`s fresh ones, and repoints the globals. Every runtime table uses a
**stride of `0x10`**.

## Globals

| global | meaning | count global | alloc tag |
| --- | --- | --- | --- |
| `DAT_0052e5f8` | `byte*` blob base (the loaded `.OBJ` resource) | — | pinned resource |
| `DAT_005154f4` | `int32` resource id of the loaded object (`-1` when none) | — | — |
| `DAT_0052e5e8` | `PcService*` services | `DAT_0052e5fc` | `"PC_Services"` |
| `DAT_0052e5e0` | `PcRoutine*` routines | `DAT_0052e600` | `"PC_Routines"` |
| `DAT_0052e5ec` | `PcPrim*` primitives | `DAT_0052e604` | `"PC_Prims"` |
| `DAT_0052e5f0` | `PcNat*` native fields | `DAT_0052e610` | `"PC_Nats"` |
| `DAT_0052e5dc` | `int32*` globals | `DAT_0052e60c` | `"PC_Globals"` |
| `DAT_0052e5e4` | `char**` string table | `DAT_0052e608` | `"PC_Strings"` |
| `DAT_0052e60c` | global count | | |
| `DAT_0052e608` | string count (**includes the appended service names**) | | |

`FUN_00470090(param_1, &DAT_0052e5f8)` loads and pins the blob; on a magic mismatch the
loader prints `"Not a valid pcode object file."`, releases the resource with
`FUN_0046ff70(DAT_005154f4)`, and nulls `DAT_0052e5f8`.

## `RccObjectHeader` — blob-relative

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 8 | `char[8]` | `magic` | byte-wise compare against the constant at `DAT_005160b8`; failure ⇒ `"Not a valid pcode object file."` | confirmed (presence) / open (value) |
| `+0x08` | 4 | `int32` | `majorVersion` | `if (*(DAT_0052e5f8 + 8) != 2)` ⇒ `"ERROR: Old object file (%d.%d) != (%d.%d)"` and abort | confirmed |
| `+0x0c` | 4 | `int32` | `minorVersion` | `if (*(DAT_0052e5f8 + 0xc) != 0x11)` ⇒ warning only | confirmed |
| `+0x10` | 4 | `int32` | `serviceTableOffset` | `DAT_0052e5fc = *(DAT_0052e5f8 + *(int*)(DAT_0052e5f8 + 0x10))`; `puVar7 = DAT_0052e5f8 + *(…+0x10) + 4` | confirmed |

```c
typedef struct RccObjectHeader {   /* +0x00 .. +0x13 */
    char    magic[8];              /* +0x00  compared with DAT_005160b8 */
    int32_t majorVersion;          /* +0x08  must be 2 */
    int32_t minorVersion;          /* +0x0c  warns unless 0x11 */
    int32_t serviceTableOffset;    /* +0x10  blob-relative */
} RccObjectHeader;
```

## Blob stream layout

After `serviceTableOffset` the blob is a **sequential stream**, not a table of offsets:

```
int32  serviceCount
PcServiceDisk[serviceCount]
int32  routineCount
PcRoutineDisk[routineCount]
int32  primCount
PcPrimDisk[primCount]
int32  natCount
PcNatDisk[natCount]
int32  entsize            // asserted == 0x1bc
int32  globalCount
int32  stringCount
int32  stringOffset[stringCount]   // blob-relative char*
```

```c
FUN_00438d10(1, "entsize is %d, actual is %d\n", *puVar7, 0x1bc);   /* 0x4546c0 */
```

## `PcService` / `PcRoutine` — runtime 0x10 (identical layout)

Both are parsed by the same code shape.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `char*` | `name` | `*(uint**)((int)table + i) = puVar7` — points into the blob | confirmed |
| `+0x04` | 4 | `int32` | `address` | `*(uint*)(table + i + 4) = *(uint*)pbVar9` where `pbVar9 = name + strlen(name)` | confirmed (presence) / probable (name) |
| `+0x08` | 2 | `int16` | `paramCount` | `*(ushort*)(table + i + 8) = *(ushort*)(pbVar9 + 4)` | confirmed (presence) / probable (name) |
| `+0x0a` | 6 | — | — | `MM_Malloc` does not zero; never written | open |

**On-disk record (variable length):** `char name[]; u8 nul; u8 b1; u8 b2; u8 b3; u16 v;`
— the cursor advances by `strlen(name) + 6`. The runtime `+0x04` dword spans the
terminator and the three bytes after it, so `b1..b3` cannot be separated from the code.

Service names are additionally appended to the string table (see below), which is how
`DAT_0052e5e4` resolves a service by index.

## `PcPrim` — runtime 0x10

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `char*` | `name` | `*(uint**)(table + i) = puVar7` | confirmed |
| `+0x04` | 4 | `int32` | `zero` | explicitly `*(uint*)(table + i + 4) = 0` | confirmed |
| `+0x08` | 2 | `int16` | `value08` | `*(ushort*)(table + i + 8) = *(ushort*)((int)puVar8 + 2)` | confirmed (presence) / open (meaning) |
| `+0x0a` | 1 | `int8` | `value0a` | `*(byte*)(table + i + 10) = (byte)puVar8[1]` | confirmed (presence) / open (meaning) |
| `+0x0b` | 5 | — | — | never written | open |

Before storing the name, the loader calls `FUN_004af870(name)` — a validation or
normalisation step on the prim name.

**On-disk record:** two consecutive NUL-terminated strings followed by a `u16` and a
`u8`. The scan loop is
`bVar2 = *(byte*)(name + 1); while (bVar2) { bVar2 = *(byte*)(p + 2); p += 1; }`,
i.e. it locates the terminator of the **second** string. The cursor then advances by
`(secondStringEnd - name) + 3`. The second string's purpose is not observable from the
loader alone — `probable`: a parameter/type signature used by the interpreter's dispatch.

## `PcNat` — runtime 0x10

Native entity fields. This is the table that should eventually yield the `Entity` field
names (see [`sprite-seq.md`](sprite-seq.md#entity--stride-0x1bc-444-bytes-array-at-dat_005245d0)).

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `char*` | `name` | `*(uint**)(table + i) = puVar7` | confirmed |
| `+0x04` | 4 | `int32` | `fieldType` | `*(uint*)(table + i + 4) = (uint)*(byte*)((int)puVar8 + 2)`; `if (… == 3) local_4++;` | confirmed (presence) / probable (name) |
| `+0x08` | 4 | `void*` | `instanceData` | `*(uint*)(table + i + 8) = 0` at load; on reload, `if (rec[0xc]) MM_Free(rec[8])` | confirmed |
| `+0x0c` | 4 | `int32` | `instanceCount` | `*(uint*)(table + i + 0xc) = 0` at load; gates the free path (`FUN_0042fae0(*(rec+8))` then `MM_Free(rec[8])`) | confirmed |

Type `3` is special: the loader counts type-3 nats (`local_4`) and adds that count to the
string-table allocation, so **type 3 = string-valued field**. Other type values are not
distinguished anywhere in `PC_LoadObject`.

**On-disk record:** `char name[]; u8 nul; char fieldName[]; u8 nul; u8 type;` — same
two-string scan as prims, cursor advances by `(secondStringEnd - name) + 1`.

## `PC_Globals` — `int32[globalCount]`

`DAT_0052e5dc = MM_Malloc(DAT_0052e60c * 4, "PC_Globals")`. Contents are **not** filled
by `PC_LoadObject` — the interpreter initialises them.

## `PC_Strings` — `char*[DAT_0052e608]`

Allocated as `(type3NatCount + stringCount + serviceCount) * 4` and filled in two
passes:

| range | contents | evidence |
| --- | --- | --- |
| `[0, stringCount)` | `DAT_0052e5f8 + stringOffset[i]` — blob-relative C strings | `DAT_0052e5e4[i] = DAT_0052e5f8 + *puVar8` |
| `[stringCount, +serviceCount)` | the `name` pointer of each `PcService`, in order | `DAT_0052e5e4[DAT_0052e608 + i] = *(uint*)(DAT_0052e5e8 + i*0x10)` |

After the second pass `DAT_0052e608 += DAT_0052e5fc`, so the string count reported at
runtime includes the appended service names.

Interpreter usage confirms the element type:
`pcVar6 = *(char**)(DAT_0052e5e4 + (int)*param_2 * 4);` (e.g. snapshot lines 72504,
73089, 73209).

## Reload / teardown order

`PC_LoadObject` frees in a specific order before reallocating, which is the evidence for
`PcNat.+0x08`/`+0x0c`:

```c
if (DAT_0052e5f0 != 0) {                       /* previous Nats table */
    for (i = 0; i < DAT_0052e610; i++) {
        if (nats[i].instanceCount != 0) {
            FUN_0042fae0(nats[i].instanceData);
            MM_Free(nats[i].instanceData);
        }
    }
    MM_Free(DAT_0052e5f0);
}
```

Services, routines, prims and globals are freed with a plain `MM_Free` (no per-entry
cleanup).

## Open questions

1. `RccObjectHeader.magic` — the constant at `DAT_005160b8` is the ground truth but its
   bytes were not extracted here. The `formats/rcc-pcode.md` note should be reconciled
   against it.
2. `PcService.address` / `PcRoutine.address` — the dword read after the name is almost
   certainly a code offset into the object's bytecode, but nothing in `PC_LoadObject`
   proves it. Needs the interpreter's call/dispatch path.
3. `PcPrim.+0x08` and `+0x0a` — two opaque values with no observable consumer yet.
4. `PcNat.fieldType` — only `3` (string) is distinguished. The full enum is needed to
   finish `Entity`.
5. The second NUL-terminated string in the prim and nat records — its role is inferred,
   not proven.
6. `FUN_004af870` (called on every prim name) and `FUN_0042fae0` (called before freeing
   nat instance data) are not characterised.
