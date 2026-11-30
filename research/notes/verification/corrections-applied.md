# Phase 2 Type Library — Corrections Applied

**Applied by:** type-library correction agent (single Ghidra writer for this pass).
**Date:** 2026-11-30.
**Input:** `research/notes/verification/type-library-audit.md` (independent verifier).
**Files touched:** `research/notes/types/{engine-types.h,vbm.md,zone.md,audio.md,sprite-seq.md,texture.md,vpk.md,README.md}`, the Ghidra program DTM in `~/tools/ws/tnp_analysis`, and the read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/`.

Nothing was applied on trust. Every claim below was re-derived from the read-only
snapshot decompilation (`~/tools/ws/tnp_snapshot_v1/decomp/tnp_decompiled.c`) or from
`objdump -d` on `research/bin/tnp_z_extract/tnp.exe` before the note was edited.
No git commands were run. Nothing was written under `/mnt/nas/Vaults`.

## 1. Verdict on each required correction

| # | Claim | Verdict | Independent evidence | Action |
| --- | --- | --- | --- | --- |
| 1 | `vbm_header_t`: `+0x08` and `+0x30` never read; `collDataOffset` (+104) is not a header field | **Upheld** | `FUN_004ad130(&local_710,0x68,1,puVar12)` (L123813) is the only header read. The local table for `ParseVBMFile` (L123763–123777) declares `local_710/70f/70e/70d/70c` then `local_704` — nothing at `+0x06..+0x0b` — and jumps from `local_6e4` (`+0x2c`) to `local_6dc` (`+0x34`), so no local exists at `+0x30`. `local_6a8` is the `VPK_LookupFile` out-param (L123800), not a header field. | `engine-types.h`: header comment replaced with the audit's §2 text verbatim; `fileSize` and `lightMapOffset` comments replaced with the audit's field lines. `vbm.md` already said "never read / open" — left as is; no prose anywhere now calls `+0x30` read. |
| 2 | `rface_t` is wrong and must not be applied as-is | **Upheld** | `puVar16[0xc]=local_7a8` after the `"vbm_triangles"` arena (L124184) ⇒ `+0x30 triangleIndices`; `puVar16[0x15]=local_7a8` after `"vbm_staticMap"` (L124450) ⇒ `+0x54 lightmap`; `puVar16[0x16..0x19]=0` (L124467–71) ⇒ `+0x58 mipCache[4]`; `puVar16[0x1b]=puVar24` after `"vbm_dim"` (L124316) ⇒ `+0x6c dims`; `*(char*)((int)puVar16+0x7d)=(char)iVar11+2` (L124267) ⇒ `+0x7d expandedCount`; `puVar16[0x20]=local_7a8` (L124254) ⇒ `+0x80 expandedIndices`; `puVar16[0x21]=0` (L124187) ⇒ `+0x84`. | `rface_t` rebuilt from scratch (full field list in §3). Applied and verified in the program DTM. |
| 3 | `DsSlot` stride is `0x30`, `instanceCount` at `+0x2c`, `instances` is `IDirectSoundBuffer*[10]` at `+0x04` | **Upheld** | `0x4a67c5` `lea edi,[eax+eax*2]` + `0x4a67cd` `shl edi,0x4` ⇒ `slot*48`; `0x4a67d4` `mov eax,[edi+0x693180]`. `0x4a6b53` `mov [edi+0x6931ac],esi` ⇒ `+0x2c`; `0x4a6b3a` `cmp esi,0xa` bounds it. `0x4a6b5f` `lea ebp,[edi+0x693184]` is the `DuplicateSoundBuffer` destination and the loop tail `0x4a6c52` `add ebp,4; dec esi; jne` walks 4-byte slots ⇒ `instances[10]` at `+0x04`. `4+40+4 = 0x30` closes the stride exactly. | `audio.md` `DsSlot` section and typedef rewritten. |
| 4 | `SeqSoundEntry`: `+0x04` is a real parameter byte, on-disk advance is `strlen+4`; delete the "always 0" claims | **Upheld** | `0x4755e5` `repnz scas`; `not ecx; dec ecx` ⇒ `ecx = L`; `0x4755ea` `mov al,[esi+ecx*1+0x1]` ⇒ `name[L+1]`, stored at `+0x04` by `0x4755fa`. `0x475603` `mov dl,[esi-1]` ⇒ `name[L+2]` → `+0x05`; `0x475611` `mov cl,[esi-1]` ⇒ `name[L+3]` → `+0x06`; cursor ends at `name+L+4`. The decompiler agrees once its scan variable is evaluated: `uVar5 = strlen+1`, so `pcVar11[uVar5]` is `name[L+1]` and `pcVar11 + uVar5 + 3` is `name+L+4` (L103264–103286). `SND_Register` receives those three bytes (L103281–103285, asm `0x47562d–0x475642`). | `sprite-seq.md` rows and on-disk prose rewritten; `audio.md` intro, `flags04` comment and open question 1 corrected. |
| 5 | `VbmPlane`: the `& 0xfe` byte is at `+0x14`, not `+0x10` | **Upheld** | `0x4944d0` `lea edi,[ebp+0x8]` with `ebp = DAT_006b5dbc` ⇒ `edi = plane base + 8`; `0x494559` `mov cl,[edi+0xc]`, `0x49455f` `and cl,0xfe`, `0x494563` `mov [edi+0xc],cl` ⇒ byte `+0x14`. The four `SafeReadFloat` calls write `edi-4 … edi+0xb` = `+0x00..+0x0f`, and the plane array is **not** zeroed (contrast the `TextureSystems` zero loop at L124028), so `+0x10..+0x17` is uninitialised. | `vbm.md` `VbmPlane` table split into `+0x10` (open) / `+0x14` (mask) / `+0x15` (open) with the on-disk-vs-runtime note corrected; `engine-types.h` `rplane_t` tail replaced. |
| 6 | `ZoneDescriptor`: gap is 16 bytes `+0x1c..+0x2b`, `freeHead` at `+0x2c`; `unknown_1c[12]` relocates `freeHead` to `+0x28` | **Upheld** | `FUN_0043fd60` (L53718–53737) writes `param_1[0..6]`, `param_1[0xb]`, then `param_1[0xc..0x11]` (which are the first block's own header fields), `*piVar2 = *param_1 - 0x30` and the footer. Nothing writes `param_1[7..0xa]` = `+0x1c..+0x2b`. | `zone.md` row, typedef (`unknown_1c[16]`) and open question 1 corrected, with a warning about the `+0x28` trap. |
| 7 | README "hypothesis = 0 / two guesses" contradicts `MidiBlockHdr` and `clampType` | **Upheld** | Four rows carry `hypothesis (name)` as their second label: `vbm.md:307` `VbmWorldActor.polyObjIndex`, `sprite-seq.md:163` `Entity.linkedEntityIndex`, `texture.md:158` `DAT_006b8384.clampType`, `audio.md:123` `MdsBlock.streamId`; plus `audio.md:159–166` declares the whole `MidiBlockHdr` WinMM naming a hypothesis. | README tally rewritten: the dual-label convention is stated explicitly, a `dual w/ hypothesis (name)` column added, and the "two guesses" sentence replaced. |
| 8 | Relabel `VbmWorldActor` 28 (arena stride) and `rmiptex_t` 20 / `sfd_frame_t` 8 (format sizes) | **Upheld** | `MM_TagMalloc(200000,5,0,"vbm_wactors")` with the carve test `local_6c8 * 0x1c` and cursor `+= 7` dwords (L124681–124692) — never `count*0x1c`. `rmiptex_t`: only `+0x00..+0x0f` are read (`mipOfs[0..2]`), `+0x10` never; `sfd_frame_t`: `+0x00..+0x06` read by the blitters. Both are file-layout facts. | `vbm.md` heading + lead paragraph; `engine-types.h` `actor_t`, `rmiptex_t`, `sfd_frame_t` comments; `texture.md` size caveat. |
| 9 | Re-run the README counts | **Upheld** | Re-counted mechanically (rule stated in the README). | New totals: **40 structs / 281 rows — 237 confirmed, 6 probable, 0 hypothesis (first label), 37 open, 1 n/a, 46 dual-labelled, 4 of them `hypothesis (name)`**. |

## 2. Corrections applied beyond the audit's numbered list

These came out of the same re-verification and are recorded here because they change
notes or the header:

1. **`SeqAnimEntry` on-disk layout (audit flagged "off by one" without a fix).**
   `0x4756d9` `lea edx,[edx+ecx*1+0x1]` ⇒ the startFrame dword is read from
   `name + strlen + 1`, and `0x4756df` `add edx,4` ⇒ the cursor advances
   `strlen + 5`, not `strlen + 4`. `sprite-seq.md` corrected.
2. **`VbmDimRef` (audit §5, "under-characterised").** Both dwords are written by the
   dim-map loop: `*local_798 = DAT_006b5db0 + (short)local_77c * 0xc` (a **`VbmDimmer*`**,
   L124855) and `local_798[1] = MM_TagMalloc(w*h,5,0,"vbm_dimStaticMap")` (L124866),
   immediately filled by `fread`. The old `inUse` / `dimmerIndex (never read)` rows were
   wrong. `vbm.md` corrected and open question 6 rewritten.
3. **`vpk.md` page-growth open question closed.** `FUN_00471220` allocates
   `MM_Malloc(8,"directory list")` + `MM_Malloc(0x13000,"directory array")` when
   `(DAT_005356c8 & 0x3ff) == 0` (L99958–99960) — identical to the first page.
4. **`texture.md` size guard prose.** Code is `0x16900 < (int)(uVar14 * (uVar7 + uVar10))`
   (L131783) with `uVar10 = DAT_006afc40` (width), `uVar14 = DAT_006b5c60` (height),
   `uVar7 = 0x10 >> mip` — i.e. `height * (mipScale + width)`, not `width*(width+height)`.
5. **`engine-types.h` resource-record naming.** `vpk_indexrec_t.hashId` → `dirId` and
   `res_idrec_t.indexHashId` → `dirId`, with `refCount`/`state` filled in for the two
   previously-padded dwords (`+0x3c`/`+0x40`, proven in `vpk.md`). The "hash-slot"
   wording contradicted the audit's upheld finding that the lists are chained linear
   lists with dense ids.
6. **`texture_runtime_t` documented as an alias of `rface_t`, and its field names
   aligned.** The audit's headline finding (MungeTexture's `param_1` is a `VbmFace*`)
   means the two structs describe one record. The header now says so, and the alias's
   misleading field names were corrected to the proven ones: `srcPixels` → `lightmap`
   (`+0x54`), `frameCount` → `dimCount` (`+0x68`, with the overload caveat), `pad6c` →
   `dims` (`+0x6c`), `flag74` → `mungePending` (`+0x74`), `colormapOverride` → `owner`
   (`+0x78`). The header was re-applied after this change.

## 3. Corrections to the audit itself

* **Zone-init line citations are wrong, the claim is right.** The audit cites
  `L53905/L53918–53926` for the `ZoneDescriptor` writes; those lines are inside
  `MM_Reserve`. The writes are in `FUN_0043fd60` at L53723–53737. Substance unaffected.
* **`DsSlot.instances`** — the audit said "upheld, but array[10]". The loop tail
  (`0x4a6c52`) proves the 4-byte stride, so the row is fully confirmed, not partially.
* **`SeqSoundEntry +0x05/+0x06`** — the audit called these "partially refuted (byte index
  off by one)". Confirmed: `name[L+2]` and `name[L+3]`; the field *roles* were already
  correct in the note.
* No audit claim was rejected. The one place the audit was *softer* than the evidence
  (§5 "under-characterised" for `VbmDimRef`) turned out to be a positive error, fixed above.

## 4. Corrected `rface_t` (136 bytes, `MM_TagMalloc(faceCount*0x88, 5, 0, "Faces")`)

| offset | type | name |
| --- | --- | --- |
| `+0x00` | `int` | `unknown_00` (zeroed, never written by the loader) |
| `+0x04` | `int` | `flags` (`0x08` liquid, `0x20` reverse winding, `0x40000` no-lightmap) |
| `+0x08` | `int[6]` | `unknown_08` (zeroed) |
| `+0x20` | `void*` | `plane` |
| `+0x24` | `short` | `vertexCount` |
| `+0x26` | `short` | `unknown_26` |
| `+0x28` | `void*` | `vertices` |
| `+0x2c` | `char*` | `vertexColors` |
| `+0x30` | `char*` | **`triangleIndices`** |
| `+0x34` | `void*` | `texSys` |
| `+0x38` | `short` | `textureId` |
| `+0x3a` | `short` | `width` |
| `+0x3c` | `short` | `height` |
| `+0x3e` | `short` | `unknown_3e` |
| `+0x40` | `float[4]` | `uv` |
| `+0x50` | `float` | `f50` |
| `+0x54` | `void*` | **`lightmap`** |
| `+0x58` | `void*[4]` | **`mipCache`** |
| `+0x68` | `short` | `dimCount` |
| `+0x6a` | `short` | `unknown_6a` |
| `+0x6c` | `void*` | **`dims`** |
| `+0x70` | `char*` | `dimColors` |
| `+0x74` | `short` | `mungePending` |
| `+0x76` | `short` | `unknown_76` |
| `+0x78` | `void*` | `owner` |
| `+0x7c` | `char` | `unknown_7c` |
| `+0x7d` | `char` | **`expandedCount`** |
| `+0x7e` | `char[2]` | `unknown_7e` |
| `+0x80` | `char*` | **`expandedIndices`** |
| `+0x84` | `int` | `zeroed_84` |

## 5. Ghidra re-application

Procedure: the documented headless path (`analyzeHeadless` + `ApplyEngineTypes.java`,
`CParserUtils.parseHeaderFiles` with the **absolute** header path, no `#define` in the
header). `ApplyEngineTypes.java` was extended so re-application is safe and idempotent:
it now removes every existing definition of the 16 tracked structs (and any
`name<digits>` parser duplicate) with `DataTypeManager.remove(List, TaskMonitor)` before
parsing, then re-verifies sizes and dumps `rface_t`'s components.

```
DTYPES start: 5349
REMOVED stale: 16
DTYPES after removal: 5333
TYPEPARSE: .../engine-types.h dtypes 5333 -> 5351 (net +2)
```

Two further runs: `5351 → remove 16 → 5335 → 5351 (net 0)` — the application is
idempotent. The `+2` on the first run is a parser bookkeeping artifact (two datatypes
counted that are not among the 16 tracked names and are not name-duplicates of them);
it did not recur and does not affect any tracked struct.

All 16 structs are present in the program DTM under category `/engine-types.h`:

| struct | size | expected | | struct | size | expected |
| --- | --: | --: | --- | --- | --: | --: |
| `vbm_header_t` | 104 | 104 | | `vpk_packdesc_t` | 64 | 64 |
| `rplane_t` | 24 | 24 | | `vpk_indexrec_t` | 76 | 76 |
| `texture_system_t` | 28 | 28 | | `res_idrec_t` | 80 | 80 |
| `rface_t` | 136 | 136 | | `zone_block_t` | 40 | 40 |
| `bsp_node_t` | 92 | 92 | | `rmiptex_t` | 20 | 20 |
| `actor_t` | 28 | 28 | | `texture_runtime_t` | 120 | not asserted |
| `polyentity_t` | 236 | 236 | | `sfd_frame_t` | 8 | 8 |
| `dimmer_t` | 48 | 48 | | `seq_frame_t` | 24 | 24 |

`TYPE SUMMARY: 16/16 structs present at expected size`. `texture_runtime_t` is
deliberately not size-checked: it is the partial `VbmFace` alias and its declared fields
stop at `+0x7c`.

`rface_t` field check performed against the program DTM (30 components, 136 bytes):

```
RFACE OK:  +0x30 expected=triangleIndices got=triangleIndices
RFACE OK:  +0x54 expected=lightmap got=lightmap
RFACE OK:  +0x58 expected=mipCache got=mipCache
RFACE OK:  +0x6c expected=dims got=dims
RFACE OK:  +0x7d expected=expandedCount got=expandedCount
RFACE OK:  +0x80 expected=expandedIndices got=expandedIndices
```

The stale `pad30` / `pad54[5]` / `pad6c` / `reserved[5]` layout is gone from the program.
Program saved (`Save succeeded for processed file: /tnp.exe`).

## 6. Re-export and snapshot refresh

`retrokit reexport .` (3 m 49 s): **4104 functions**, `decomp/tnp_decompiled.c`
5,931,712 B, RTTI 232 virtual-method names re-applied, prototypes recovered for 4026
functions, entries pass unchanged (34 residual addresses, 0 created).

Snapshot refreshed with `cp -f decomp/* ~/tools/ws/tnp_snapshot_v1/decomp/`; all nine
export files are byte-identical to the workspace (md5 verified per file).

**Honest caveat:** `tnp_decompiled.c` is byte-identical to the pre-correction snapshot
(same md5 `dbb3fe70…`). The corrected structs live in the program DTM but are still not
applied to any function's locals or parameters — that is the step `foundation.md` §3
explicitly deferred. The re-export therefore refreshes the export artifacts and the DTM
they are derived from, but no decompiled line changes until someone types
`ParseVBMFile`'s stack buffer as `vbm_header_t`, `MungeTexture`'s `param_1` as `rface_t`,
and so on. Anyone expecting to see `rface_t` field names in the C text should treat that
as still-open work, not as a failed re-application.

## 7. Still open after this pass

1. Apply the types to locals/params (the deferred step above) — until then the decompiled
   text is unaffected by the type library.
2. `ZoneDescriptor` is documented only in `zone.md`; it is **not** in `engine-types.h`, so
   `DAT_00528194` cannot be typed in Ghidra from the header. Adding a `zone_desc_t` would
   break the "16 structs" contract used by `foundation.md` and the tracker, so it was left
   out of scope here.
3. The two unaccounted datatypes in the `5349 → 5351` delta (§5) are unidentified.
4. `texture_runtime_t` and `rface_t` should eventually be merged into one struct once the
   renderer passes name the `+0x00`/`+0x08..+0x1f` fields.
