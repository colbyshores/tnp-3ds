# Phase 2 Type-Library Audit — Independent Verification

**Auditor:** verifier agent (adversarial pass). **Date:** 2026-11-30.
**Target:** `research/notes/types/` (`vbm.md`, `vpk.md`, `zone.md`, `texture.md`, `sprite-seq.md`, `pcode.md`, `audio.md`, `engine-types.h`).
**Claimed:** 40 structs / 279 field rows — 234 confirmed, 7 probable, 0 hypothesis.

**Method.** Read-only. Primary evidence `~/tools/ws/tnp_snapshot_v1/decomp/tnp_decompiled.c`
(cited as `L<lineno>`); function VAs are module-relative. Where decompiler pointer
arithmetic was ambiguous (dword index vs byte offset), the byte-level truth was taken
from `objdump -d` on `research/bin/tnp_z_extract/tnp.exe` (read-only; cited by VA).

**Sampled:** 172 field rows across all seven notes (§1.1–1.7), weighted to the
highest-downstream structures (VBM face/plane/bsp/actor/poly/dimmer, the 76 B VPK index
record, the 40 B zone block, the 24 B `.SEQ` frame, `miptex_t`, the pcode tables,
`DsSlot`, `SoundRecord`).

**Verdict split (172 sampled rows):** **163 upheld, 7 refuted, 2 partially refuted, 0
insufficient-evidence** (plus 5 doc-level refutations outside the row sample, and 2
count/typedef errors). The all-`confirmed` rows that fail are concentrated in two places
where the author read a **dword-indexed** Ghidra expression as a **byte** stride/offset
(`DsSlot`, `SeqSoundEntry`) plus one arithmetic slip on `VbmPlane`.

---

## 1. Verdict table (sampled rows)

### 1.1 `vbm.md` — VBM runtime (54 rows)

| Claim (`file:line`) | Evidence (quoted, VA / L) | Verdict |
|---|---|---|
| `+0x00` magic `"VBM "` (`vbm.md:22`) | `local_710=='V' && local_70f=='B' && local_70e=='M' && local_70d==' '` (0x493f00, L123817) | upheld |
| `+0x04` version==10 (`:23`) | `if (local_70c != 10)` `"Invalid VBM version"` (L123818) | upheld |
| `+0x0c` textureCount, alloc `<<5` (`:26`) | `MM_TagMalloc(local_704 << 5,5,0,"textures")` (L123831) | upheld |
| `+0x10` textureTableOffset (`:27`) | `FUN_004af3b0(f, local_700 + local_780, 0)` (L123830) | upheld |
| `+0x14` kvPairCount, alloc `<<6` (`:28`) | `MM_TagMalloc(local_6fc << 6,5,0,"kvpairs")` (L123944) | upheld |
| `+0x18` kvPairTableOffset (`:29`) | `FUN_004af3b0(f, local_6f8 + local_780, 0)` (L123942) | upheld |
| `+0x1c` vertexCount `*0xc` (`:30`) | `MM_TagMalloc(local_6f4 * 0xc,5,0,"Vertices")` (L123965) | upheld |
| `+0x20` vertexTableOffset (`:31`) | `FUN_004af3b0(f, local_6f0 + local_780, 0)` (L123967) | upheld |
| `+0x24` planeCount `*0x18` (`:32`) | `MM_TagMalloc(local_6ec * 0x18,5,0,"Planes")` (L123993) | upheld |
| `+0x28` planeTableOffset (`:33`) | `FUN_004af3b0(f, local_6e8 + local_780, 0)` (L123994) | upheld |
| `+0x2c` faceCount `*0x88` (`:34`) | `MM_TagMalloc(DAT_006b5da0 * 0x88,5,0,"Faces")` (L124075) | upheld |
| `+0x34` faceTableOffset (`:36`) | `FUN_004af3b0(f, local_6dc + local_780, 0)` (L124074) | upheld |
| `+0x38` texsysCount `*0x1c` (`:37`) | `MM_TagMalloc(DAT_006b5db8 * 0x1c,5,0,"TextureSystems")` (L124026) | upheld |
| `+0x3c` texsysTableOffset (`:38`) | `FUN_004af3b0(f, local_6d4 + local_780, 0)` (L124025) | upheld |
| `+0x40` bspCount `*0x5c` (`:39`) | `MM_TagMalloc(local_6d0 * 0x5c,5,0,"BSPnodes")` (L124547) | upheld |
| `+0x44` bspTableOffset (`:40`) | `FUN_004af3b0(f, local_6cc + local_780, 0)` (L124558) | upheld |
| `+0x48` actorCount (`:41`) | carve `local_6c8 * 0x1c`; stride 7 dwords (L124682,124748). **Alloc is 200000 "vbm_wactors", never `count*0x1c`** | upheld (stride) |
| `+0x50` polyCount `*0xec` (`:43`) | `MM_TagMalloc(local_6c0 * 0xec,5,0,"vbm_polyobjs")` (L124756) | upheld |
| `+0x58` dimmerCount `*0x30` (`:45`) | `MM_TagMalloc(local_6b8 * 0x30,5,0,"vbm_dimmers")` (L124787) | upheld |
| `+0x60` dimMapCount `*4` (`:47`) | `MM_TagMalloc(local_6b0 * 4,5,0,"vbm_dimMapFaces")` (L124823) | upheld |
| `VbmVertex +0x00/04/08` (`:125-127`) | three `FUN_004ad130(...,4,...)` into `puVar24`, `puVar16-1`, `puVar16` (L123973-123981) | upheld |
| `VbmPlane +0x00..+0x0c` normal+dist (`:133-136`) | 4 float reads (L124000-124012) | upheld |
| **`VbmPlane +0x10` type, `& 0xfe`** (`:137`) | `*(byte*)(puVar16+3) = (byte)puVar16[3] & 0xfe` with `puVar16 = DAT_006b5dbc + 2` ⇒ **byte +0x14**; asm 0x494559 `mov 0xc(%edi),%cl; and $0xfe,%cl` with `edi = DAT_006b5dbc+8` ⇒ +0x14. | **REFUTED** (offset is +0x14, not +0x10) |
| `VbmTextureSystem +0x00..+0x14` six floats (`:149-154`) | 6 float reads, `puVar24 += 7` (L124040-124067) | upheld |
| `VbmTextureSystem +0x18` zeroed (`:155`) | init loop zeroes `count*7` dwords (L124028) | upheld |
| `VbmFace +0x04` flags (`:171`) | `FUN_004ad130(puVar16 + 1,4,1,..)` (L124113) | upheld |
| `VbmFace +0x20` plane (`:173`) | `puVar16[8] = DAT_006b5dbc + local_766*6` (L124112) | upheld |
| `VbmFace +0x24` vertexCount (`:174`) | `FUN_004ad130(puVar24=puVar16+9,2,1,..)` (L124121) | upheld |
| `VbmFace +0x28` vertices (`:176`) | `puVar16[10]=local_7a8` (L124134) | upheld |
| `VbmFace +0x2c` vertexColors (`:177`) | `puVar16[0xb]=local_7a8` (L124156) | upheld |
| `VbmFace +0x30` triangleIndices (`:178`) | `puVar16[0xc]=local_7a8` after "vbm_triangles" (L124184) | upheld |
| `VbmFace +0x34` texSys (`:179`) | `puVar16[0xd]=DAT_006b5d6c + local_768*7` (L124122) | upheld |
| `VbmFace +0x38` textureId (`:180`) | `*(short*)(puVar16+0xe)=sVar9` after bounds check `"Invalid textureId"` (L124335-124338) | upheld |
| `VbmFace +0x3a` width (`:181`) | `FUN_004ad130((short*)((int)puVar16+0x3a),2,1,..)` (L124339) | upheld |
| `VbmFace +0x3c` height (`:182`) | `FUN_004ad130(puVar16+0xf,2,1,..)` (L124343) | upheld |
| `VbmFace +0x40..+0x50` uv[4]+f50 (`:183-187`) | 5 float reads `puVar16+0x10..+0x14` (L124347-124365) | upheld |
| `VbmFace +0x54` lightmap (`:188`) | `puVar16[0x15]=local_7a8` after "vbm_staticMap" (L124450) | upheld |
| `VbmFace +0x58..+0x64` mipCache[4] (`:189-192`) | `puVar16[0x16..0x19]=0` (L124467-124471) | upheld |
| `VbmFace +0x68` dimCount, `abs()` if <0 (`:193`) | `if ((short)puVar16[0x1a]<0) ... = -(...)` (L124272-124274) | upheld |
| `VbmFace +0x6c` dims (`:195`) | `puVar16[0x1b]=puVar24` after "vbm_dim" (L124316) | upheld |
| `VbmFace +0x70` dimColors (`:196`) | `puVar16[0x1c]=puVar24`/0 (L124282,124307) | upheld |
| `VbmFace +0x7d` expandedCount (`:201`) | `*(char*)((int)puVar16+0x7d)=(char)iVar11+2` (L124267) | upheld |
| `VbmFace +0x80` expandedIndices (`:203`) | `puVar16[0x20]=local_7a8` (L124254) | upheld |
| `VbmFace +0x84` zeroed (`:204`) | `puVar16[0x21]=0` (L124187) | upheld |
| `LightmapBlob +0x00` rowOffset[height+1] (`:260`) | encoder `*local_78c=(short)pbVar14-(short)local_72c`; `local_72c[height]=total` (L124406,124443). Decoder `puVar5[*(short*)(face+0x3c)]` (L131699) | upheld |
| `VbmBspNode +0x00..+0x0e` children/counts (`:281-288`) | reads into `puVar24`, `puVar16-6/-1/-2`, `puVar16`, `+2`, `puVar16+1`, `+6` (L124564-124616) | upheld |
| `VbmBspNode +0x14..+0x28` bbox floats (`:290-295`) | `puVar16[3..8]=(float)(short)` (L124625-124655) | upheld |
| `VbmWorldActor +0x00..+0x14` (`:307-312`) | reads into `local_798`, `puVar16-1/0/1`, `puVar24=puVar16+2`, `puVar16[3]` (L124706-124734) | upheld |
| `VbmPolyObj +0xc4/+0xc8` (`:320-321`) | `*puVar16`, `puVar16[1]` with `puVar16=DAT_006b5dc8+0x31`; `"Bad polyentity face index"` (L124766-124779) | upheld |
| `VbmDimmer +0x00/+0x04/+0x08` (`:331-333`) | `*puVar16`, `puVar24[-1]`, `FUN_004ad130(puVar24,1,0x20,..)` (L124804-124810) | upheld |
| `VbmDimMapFace +0x00` face ptr (`:345`) | `DAT_006b5d58[i]=(uint)(DAT_006b5d5c + idx*0x22)` (L124837-124838) | upheld |
| `VbmFace.flags 0x20` reverse winding (`:246`) | `local_78c=(puVar16[1] & 0x20)`; `fVar3 *= -1.0` (L124206,124222) | upheld |
| `VbmFace.flags 0x40000` no-lightmap (`:250`) | set when `w*h==0` or `(flags&0xe)`; reader skips munge `if ((flags & 0x40000)==0)` (L124387,127526) | upheld |
| `VbmFace.flags 0x8` liquid (`:245`) | `puVar16[1] |= 8` when textureId hits `DAT_006bc5cc` (L124379-124381) | upheld |

### 1.2 `vpk.md` — resource layer (17 rows)

| Claim (`file:line`) | Evidence (quoted) | Verdict |
|---|---|---|
| `ResPage +0x00` records (`:24`) | `*puVar6 = (uint)puVar7` (0x470c00, L99565) | upheld |
| `ResPage +0x04` next (`:25`) | `puVar6[1]=0`; page walk `param_4=(int*)param_4[1]` (L99566, L98908) | upheld |
| `VpkDirEntry +0x00` name (`:44`) | byte-compare at `(*param_4 + (uVar8&0x3ff)*0x4c)`; `strncpy(_Dest,_Source,0x37)` (L98876, L99952) | upheld (extent ≤56; copy limit 0x37=55) |
| `+0x38` packIndex (`:45`) | `*(pbVar1+0x38)=param_1` (L99936); read `*(pbVar10+0x38)` (L98898) | upheld |
| `+0x3c` compressionType (`:46`) | `*(pbVar1+0x3c)=param_5`; `if (*(iVar4+0x3c)!=0)` decompress (L99939, L98188) | upheld |
| `+0x40` filePos (`:47`) | `*(pbVar1+0x40)=param_3`; `FUN_00433600(uVar2,*(iVar4+0x40))` (L99937, L98187) | upheld |
| `+0x44` fileLen (`:48`) | `*(pbVar1+0x44)=param_4`; `FUN_004ae680(*(iVar4+0x44))` (L99938, L98189) | upheld |
| `+0x48` dirId (`:49`) | `*(iVar7+0x48+uVar3*0x4c)=DAT_005356c8`; desync assert (L99950, L98181) | upheld |
| `VpkPack` stride 0x40, 10 slots (`:70`) | `puVar5=&DAT_006c9ffc; ... puVar5+=0x10 dwords; while <0x6ca27c` ⇒ 10×0x40 | upheld |
| `VpkPack +0x38` mounted (`:76`) | init `0xffffffff`; `(&DAT_006c9ff8)[idx*0x10]!=0` (L98898) | upheld |
| `VpkPack +0x3c` fileHandle (`:77`) | `(&DAT_006c9ffc)[idx*0x10]` → `FUN_00433600/20` (L98186) | upheld (doc says probable; it is proven) |
| `ResRecord +0x00` name (`:103`) | `pcVar3` used as `%s` and MM tag name; `MM_TagMalloc(len,0xc,(int*)(pcVar3+0x38),pcVar3)` (L98198) | upheld |
| `+0x38` data (`:104`) | `MM_TagMalloc(...,(int*)(pcVar3+0x38),..)`; `*param_2=*(iVar2+0x38)` (L98198, L98678) | upheld |
| `+0x3c` refCount (`:105`) | `++` in 0x470090, `--` in 0x46ff70 (L98659, L98561) | upheld |
| `+0x44` dirId (`:107`) | `uVar8=*(param_1+0x44)`; synthetic `pbVar13[0x44..0x47]=0xff` (L98171, L97957) | upheld |
| `+0x48` resId (`:108`) | `*(pbVar13+0x48)=DAT_005356bc`; assert compares (L97934) | upheld |
| `+0x4c` loadedSize (`:109`) | `*(pcVar3+0x4c)=iVar6` / `=*(iVar4+0x44)` (L98199, L98209) | upheld |

### 1.3 `zone.md` — allocator (21 rows)

| Claim (`file:line`) | Evidence | Verdict |
|---|---|---|
| `ZoneDescriptor +0x00` size (`:32`) | `MM_Reserve` `*DAT_00528194 -= uVar3`; `FUN_0043fd60` `*piVar2 = *param_1 - 0x30` (L53905, L53928) | upheld |
| `+0x04` listSentinel (`:33`) | `param_1[0xf]=param_1[0x10]=param_1+1`; `*piVar1=0` (L53925-53926, L53924) | upheld |
| `+0x08` flag08=1 (`:34`) | `param_1[2]=1` (L53920) | upheld |
| `+0x0c` flag0c=0 (`:35`) | `param_1[3]=0` (L53921) | upheld |
| `+0x10` firstBlock (`:36`) | `param_1[4]=param_1+0xc` (L53919) | upheld |
| `+0x14` initialFreeHead (`:37`) | `param_1[5]=param_1+0xc` (L53918) | upheld |
| `+0x18` self (`:38`) | `param_1[6]=param_1` (L53922) | upheld |
| **`+0x1c` 12 bytes open (`:39`)** | init writes only `+0x00..+0x18` and `+0x2c`; `freeHead` is at **+0x2c** (`param_1[0xb]`, L53923). Gap is **+0x1c..+0x2b = 16 bytes**, not 12. | **REFUTED** (extent) |
| `+0x2c` freeHead (`:40`) | `param_1[0xb]=param_1+0xc`; `*(DAT_00528194+0x2c)` scan start (L53923, L54114) | upheld |
| `MemBlock +0x00` size (`:71`) | header `param_1-0x28`; `*puVar5` size (L53944, L54179) | upheld |
| `+0x04` tag (`:72`) | `MM_Free: *(param_1-0x24)==0` "freed a freed pointer"; set 0 (L53948) | upheld |
| `+0x08` zoneId (`:73`) | `*(param_1-0x20)!=0x1d4a11`; `puVar5[2]=0x1d4a11` (L53945, L54161) | upheld |
| `+0x0c` next (`:74`) | `piVar1[3]`; `puVar5[3]=uVar3` (L53961, L54159) | upheld |
| `+0x10` prev (`:75`) | `*(param_1-0x18)`; `*(uVar3+0x10)=piVar1` (L53952, L54160) | upheld |
| `+0x14` ownerSlot (`:76`) | `if (0x100 < *(param_1-0x14)) **(void**)(param_1-0x14)=0` (L53951) | upheld |
| `+0x18` name[16] (`:77`) | `strncpy((char*)(puVar5+6),param_4,0xf)`; 16 B zeroed (L54185) | upheld |
| `+0x18` stateMark `'@'` free (`:78`) | `*(char*)(param_1-0x10)=0x40` (L53956) | upheld |
| stateMark `'*'` split / `'$'` merge (`:78`) | `*(undefined1*)(piVar1+6)=0x2a`; `=0x24` (L54154, L54223) | upheld |
| `+0x19` forced 0 (`:79`) | `*(undefined1*)((int)piVar1+0x19)=0` (L54155, L54224) | upheld |
| `+0x28` user (`:81`) | `MM_Free(puVar4+10)` = +0x28 (L53948 caller); return `puVar5+10` (L54190) | upheld |
| `size-4` footerZoneId (`:82`) | `*(int*)((int)puVar5+(*puVar5-4))=0x1d4a11`; MM_DumpHeap check (L54186) | upheld |

### 1.4 `texture.md` — texture cache (18 rows)

| Claim (`file:line`) | Evidence | Verdict |
|---|---|---|
| `TextureRecord +0x00` flags (`:23`) | zeroed `*(iVar11+DAT_006b61c8)=0`, OR-ed from `DAT_006bc5d8` (L123914, L123928) | upheld |
| `+0x04` resourceId (`:24`) | `RES_FindResource(...)` stored at `iVar11+4` (L123912) | upheld |
| `+0x08` invHeight (`:25`) | `1.0/(float)iVar6` where `iVar6=height` (L123582) | upheld |
| `+0x0c` invWidth (`:26`) | `1.0/(float)iVar12` where `iVar12=width` (L123583) | upheld |
| `+0x10/+0x14/+0x18` mip[0..2] (`:27-29`) | `FUN_004a4610((int)piVar1+*piVar8,...)`; `(iVar10+local_2c)*4` (L123593-123596) | upheld |
| `+0x1c` mip[3] zeroed (`:30`) | `*(DAT_006b61c8+iVar10*4)=0` after loop (L123604) | upheld |
| `rmiptex +0x00` width (`:51`) | `iVar12=(short)*piVar1` (L123575) | upheld |
| `+0x02` height (`:52`) | `iVar6=*(short*)((int)piVar1+2)` (L123576) | upheld |
| `+0x04/+0x08/+0x0c` mipOfs[0..2] (`:53-55`) | `piVar8=piVar1; +1` per iter; 3 iterations (L123586-123601) | upheld |
| `DAT_006b8384 +0x00` surface (`:156`) | `*(DAT_006b8384+iVar6*4)=FUN_004a4610(...)` (L123652,123664) | upheld |
| `DAT_006b8384 +0x4c` clampType (`:158`) | `switch(*(undefined4*)(iVar18*0x50+0x4c+DAT_006b8384))` (L124967) | upheld (presence) |
| `MungeTexture +0x04` flags (`:95`) | `*(uint*)(param_1+4) &= ~(0x10000000 << mip)` (L131688) | upheld |
| `+0x38` textureId (`:96`) | `*(uint*)(*(short*)(param_1+0x38)*0x20 + DAT_006b61c8)` (L131775) | upheld |
| `+0x3a/+0x3c` width/height (`:97-98`) | `*(short*)(param_1+0x3a)`, `+0x3c` (L131691-131692) | upheld |
| `+0x54` lightmap (`:99`) | `puVar5=*(ushort**)(param_1+0x54)` (L131698) | upheld |
| `+0x58` mipCache (`:100`) | `MM_TagMallocFromZone(...,0xd,param_1+0x58+mip*4,"surfcache")` (L131693-131695) | upheld |
| `+0x68` as noise loop count (`:101`) | `*(short*)(param_1+0x68)` loop bound (L131720-131733) | upheld (overload caveat correct) |
| `+0x74/+0x78` mungePending/owner (`:102-103`) | `if (*(short*)(param_1+0x74)!=0){ if (*(int*)(param_1+0x78)==DAT_006bc5d0) ...; =0 }` (L131735-131739) | upheld |

### 1.5 `sprite-seq.md` — SEQ / entity (30 rows)

| Claim (`file:line`) | Evidence | Verdict |
|---|---|---|
| `SeqHeader +0x04` version==4 (`:21`) | `if (*(DAT_006c9cc0+4)!=4)` (0x4754d0, L103253) | upheld |
| `+0x08` soundNameOffset (`:22`) | `*(..+8)+base` → `pcVar11` (L103258) | upheld |
| `+0x0c` soundCount (`:23`) | `MM_Malloc(*(..+0xc)<<3,"soundHdr")` (L103261) | upheld |
| `+0x14` sfdNameOffset (`:25`) | `*(..+0x14)+base` → `pcVar10` (L103259) | upheld |
| `+0x18` sfdCount (`:26`) | `MM_Malloc(*(..+0x18)<<3,"sfdHdr")` (L103262) | upheld |
| `+0x20` animNameOffset (`:28`) | `*(..+0x20)+base` → `puVar13` (L103257) | upheld |
| `+0x24` animCount (`:29`) | `MM_Malloc(*(..+0x24)<<3,"animHdr")` (L103260) | upheld |
| `+0x2c` frameTableOffset (`:31`) | `DAT_0068e58c=*(..+0x2c)+base` (L103256) | upheld |
| `+0x30` frameCount (`:32`) | `MM_Malloc(*(..+0x30),"sfdPrecache")` (L103263) | upheld |
| `SeqSoundEntry +0x00` name (`:66`) | `DAT_0068e594[i*2]=(uint)pcVar11` (L103267) | upheld |
| **`SeqSoundEntry +0x04` = name[strlen], "zero/terminator"** (`:67`) | Asm 0x4755e7-0x4755fa: after `strlen=L`, `mov 0x1(%esi,%ecx,1),%al` ⇒ **name[L+1]**; `mov %al,0x4(...)`. The byte after the NUL, not the NUL. | **REFUTED** |
| `+0x05` = name[strlen+1] (`:68`) | Actual source `name[L+2]` (`mov -0x1(%esi)` after two `inc`) | partially refuted (field role fine; byte index off by one) |
| `+0x06` = name[strlen+2] (`:69`) | Actual source `name[L+3]` (0x475611) | partially refuted (same) |
| on-disk advance `strlen+3` (`:72-75`) | Actual `esi = name+L+4` (0x4755f8-f9,f606) | **REFUTED** (`strlen+4`, 3 bytes after the NUL) |
| "runtime +0x04 is always 0" (`:74-75`) | follows from the above: +0x04 = first param byte | **REFUTED** |
| `SeqSfdEntry +0x00/+0x04` (`:84-85`) | `*puVar9=RES_FindResource(...)`, `puVar9[1]=pcVar10` (L103295-103298) | upheld |
| `SeqAnimEntry +0x00` name (`:94`) | `DAT_0068e590[i*2]=(uint)puVar13`; `__strcmpi` (L103316) | upheld |
| `SeqAnimEntry +0x04` startFrame (`:95`) | `DAT_0068e590[i*2+1]=*puVar9`; dword at name+L+1 (L103326) | upheld (field), on-disk prose off by one |
| `SeqFrame +0x00` sfdIndex→resourceId (`:108`) | `<0 ⇒ RES_FindResource("default.sfd")` else `sfdTable[idx]`; written back (L103334-103340) | upheld |
| `+0x04` modelArg (`:109`) | `FUN_00439c00(...,*(DAT_0068e58c+4+handle*0x18))` (L103450) | upheld |
| `+0x08` soundIndex (`:110`) | `if (-1<*(int*)(DAT_0068e58c+8+i*0x18)) FUN_00459ba0(...)` (L103675) | upheld |
| `+0x0c` nextFrame (`:111`) | chain follow; `FUN_00475ae0` returns `*(..+0xc+..)` (L103609) | upheld |
| `+0x10` duration (`:112`) | `*(float*)(DAT_0068e58c+0x10+frame*0x18)` (L103496, L103595) | upheld |
| `+0x16` sprType remap (`:114`) | `if (sVar2<0xf) v=*(short*)(&DAT_00517fd0+sVar2*4)`; write back (L103341-103348) | upheld |
| `Entity +0x00` prevAnimIndex (`:155`) | `*piVar1 = piVar1[1]` (L103491) | upheld |
| `+0x04` animIndex (`:156`) | `piVar1[1]=param_2`; indexes `DAT_0068e590` (L103492) | upheld |
| `+0x08` "animTime" (`:157`) | `*(int*)(ent+8)` minus startFrame; set to startFrame (L103494, L103677) — **present, but it is the current frame index, not a time** | upheld (presence) / name suspect |
| `+0x11c` flags (`:161`) | `&0x8000` polyobj assert, `&0x80000000` inactive (L103668, L1161) | upheld |
| `+0x148` linkedEntityIndex (`:163`) | `DAT_005245d0 + *(int*)(ent+0x148)*0x1bc` (L1160) | upheld |
| `+0x174` frameRateScale (`:165`) | `*(float*)(ent+0x174)` multiplier (L103496, L103778) | upheld |

### 1.6 `pcode.md` — PCode VM (14 rows)

| Claim (`file:line`) | Evidence | Verdict |
|---|---|---|
| `RccObjectHeader +0x00` magic (`:34`) | byte-compare vs `DAT_005160b8` (0x4546c0, L75825) | upheld (presence) |
| `+0x08` majorVersion==2 (`:35`) | `if (*(base+8)!=2)` `"Old object file"` (L75848) | upheld |
| `+0x0c` minorVersion==0x11 (`:36`) | `if (*(base+0xc)!=0x11)` warning (L75855) | upheld |
| `+0x10` serviceTableOffset (`:37`) | `DAT_0052e5fc=*(base+*(base+0x10))`; `puVar7=base+*(..+0x10)+4` (L75859-75860) | upheld |
| `PcService +0x00` name (`:77`) | `*(uint**)(table+i)=puVar7` (L75870) | upheld |
| `+0x04` address (`:78`) | `*(i+4)=*(dword*)pbVar9` (L75879) | upheld (presence) |
| `+0x08` paramCount (`:79`) | `*(u16*)(i+8)=*(u16*)(pbVar9+4)` (L75881) | upheld |
| `PcPrim +0x00` name (`:93`) | `*(uint**)(table+i)=puVar7` (L75924) | upheld |
| `+0x04` zero (`:94`) | `*(i+4)=0` (L75923) | upheld |
| `+0x08` value08 (`:95`) | `*(u16*)(i+8)=*(u16*)(puVar8+2)` (L75932) | upheld |
| `+0x0a` value0a (`:96`) | `*(byte*)(i+10)=(byte)puVar8[1]` (L75934) | upheld |
| `PcNat +0x00/+0x04` name/fieldType (`:116-117`) | `*(table+i)=puVar7`; `*(i+4)=*(byte*)(puVar8+2)`; `==3 ⇒ local_4++` (L75965,75973-75975) | upheld |
| `PcNat +0x08/+0x0c` instanceData/Count (`:118-119`) | set 0 at load; reload frees if `+0xc!=0` then `MM_Free(+8)` (L75963-75964,75945-75947) | upheld |
| entsize assert `0x1bc` (`:68`) | `FUN_00438d10(1,"entsize is %d, actual is %d\n",*puVar7,0x1bc)` (L75981) | upheld |

### 1.7 `audio.md` — audio (18 rows)

| Claim (`file:line`) | Evidence | Verdict |
|---|---|---|
| `SoundRecord +0x00` resourceId (`:20`) | `(&DAT_006c1aa0)[slot*0x12]=param_2` (0x476aa0, L104424) — 0x12 dwords = 0x48 B | upheld |
| `+0x04` flags04 (`:21`) | `*(byte*)(&DAT_006c1aa4+slot*0x12)=param_3` (L104422) | upheld |
| `+0x05` instances (`:22`) | `*(byte*)(...+iVar6+1)=param_4`; passed as duplicate count (L104423,104428) | upheld |
| `+0x06` loaded=1 (`:23`) | `*(byte*)(...+2)=1` (L104425) | upheld |
| `+0x07` flags07 (`:24`) | `*(byte*)(...+3)=param_5` (L104426) | upheld |
| `+0x08` name[64] (`:25`) | `strncpy`-style to `&DAT_006c1aa8+iVar6`; 0x48-0x08=64 (L104411) | upheld |
| **`DsSlot` stride `0xc`** (`:42-58`) | Asm 0x4a67c5-0x4a67cd: `lea (%eax,%eax,2),%edi; shl $0x4,%edi` ⇒ **`slot*0x30`**; `mov 0x693180(%edi)`. | **REFUTED** (0x30, not 0xc) |
| **`DsSlot +0x08` instanceCount** (`:50`) | `mov %esi,0x6931ac(%edi)` ⇒ **+0x2c**; limit `cmp $0xa` (0x4a6b3a-53) | **REFUTED** |
| `DsSlot +0x00` original (`:48`) | `mov 0x693180(%edi),%eax` (0x4a67d4) | upheld |
| `DsSlot +0x04` instances (`:49`) | `lea 0x693184(%edi),%ebp`, `10`-element DuplicateSoundBuffer dest (0x4a6b5f) | upheld, but **array[10]**, not one pointer |
| WAV `+0x28` dataSize / `+0x2c` data (`:69-70`) | `dwBytes=*(DWORD*)(param_2+0x28)`; `puVar2=param_2+0x2c` (0x4a67a0, L139750-139751) | upheld |
| WAV header not parsed (`:71`) | only `+0x28`/`+0x2c` referenced; no RIFF walk | upheld |
| WAVEFORMATEX 1/1/11025/11025/1/8/0 (`:88-94`) | stack `local_28=0x10001` (tag1,ch1); `local_24=0x2b11`; `local_20=0x2b11`; `local_1c=0x80001` (align1,bits8); `local_18=0` (L139760-139766) | upheld |
| `DSBUFFERDESC` cbSize 0x14 / flags 0xe2 (`:83-84`) | `local_14=0x14`; `local_10=0xe2` (L139767-139768) | upheld |
| `MdsHeader +0x00/+0x14/+0x18/+0x1c/+0x28/+0x2c` (`:109-114`) | `*param_1==0x46464952`; `[5]`,`[6]`,`[7]&1`,`[10]`,`+0xb` (0x4a94a0, L143230-143234) | upheld |
| `MdsBlock +0x00/+0x04/+0x08` (`:123-125`) | `uVar4=piVar5[1]`; `puVar6=piVar5+2`; cursor `puVar6+uVar4` (L143247-143255) | upheld |
| `MidiBlockHdr +0x00..+0x14` / payload `+0x40` (`:137-144`) | `*puVar2=puVar2+0x10`; `[1]=uVar1`; `[2]=uVar4`; `[3]=[4]=0`; `[5]=next`; copy to `puVar2+0x10` (L143248-143256) | upheld |
| `SongEntry +0x00/+0x04` (`:195-196`) | `(&DAT_006e9040)[i*2]=MM_Malloc`; `(&DAT_006e9044)[i*2]=DAT_006c9ccc` (0x4174b0) | upheld |

**Refuted-row count:** 7 fully refuted (`VbmPlane +0x10`; `ZoneDescriptor +0x1c` extent; `SeqSoundEntry +0x04`; `SeqSoundEntry` on-disk advance; `SeqSoundEntry` "always 0"; `DsSlot` stride; `DsSlot +0x08`) plus 2 partially refuted (`SeqSoundEntry +0x05/+0x06` on-disk byte index). **Insufficient-evidence:** 0 — the ambiguous DsSlot rows were resolved by disassembly rather than left open. All remaining 163 rows upheld. **Everything else sampled is upheld.**

---

## 2. The VBM header dispute — RESOLVED

**Question:** Is the header read as one 104-byte block or field-by-field; is `+0x30` read; is `+0x08` read; is any dword ≥104 read?

**(a) One 104-byte block.** L123813 (0x493f00):
`uVar13 = FUN_004ad130(&local_710,0x68,1,puVar12);` — a single `fread` of `0x68` = 104 bytes into `&local_710`. The 104-byte span is exactly `local_710` (−0x00) through `local_6ac` (−0x64, 4 B), i.e. `+0x00..+0x67`. `local_6a8[4]` is **not** part of the header — it is a separate out-param to `VPK_LookupFile` (L123800).

**(b) `+0x30` is never used.** The decompiler declares `local_6e4` at `+0x2c` (`faceCount`) and then `local_6dc` at `+0x34` (`faceTableOffset`) — **it skips `+0x30` entirely** (extract lines 88–90: `local_6e8`, `local_6e4`, `local_6dc`). Ghidra drops locals that are never referenced, so the absence of a symbol at `+0x30` is itself the proof that no instruction reads it. Confirmed by enumerating every reference to the header buffer: only `local_710/70f/70e/70d/70c` (magic/version) and `local_704` (textureCount, later re-read at L123648 for the `textureId` bounds check) are used. A second independent header reader, `FUN_004973b0` (L125770+), likewise does a single `0x68` fread and touches only `+0x04`,`+0x14`,`+0x18`.

**(c) `+0x08` is never used.** `+0x08` lies in the gap between `local_70c` (`+0x04`, 2 B) and `local_704` (`+0x0c`): no local is declared in `+0x06..+0x0b`. No reference exists.

**(d) Nothing at ≥104 is read.** After the 104-byte read, the next operation is `FUN_004af3b0(puVar12, local_700 + local_780, 0)` (L123830) — an `fseek` to the texture table — followed by 32-byte reads. There is no second header read and no `local_6a8`-relative field access. Lightmaps come from a per-face `lightmapFileOffset` (`FUN_004ad130(&local_71c,4,1,..)` then `FUN_004af3b0(puVar12, local_71c + local_780, 0)`, L124367–124372), not from any header dword.

**Verdict: the type-library author is correct on all three points.** `+0x30` is *not read at all* (not "read but unused"); `+0x08` is not read; and `collDataOffset` at `+104` is *outside* the record the loader reads — it is not a header field. `vbm.md` already states this correctly (rows `+0x08` and `+0x30` = `open`/"never read", `vbm.md:25,35`); **`engine-types.h` is the file that is wrong.**

### Corrected comment text

Header block (`engine-types.h:20-24`) replace with:

```
/* ---- VBM map header (runtime read = 104 bytes) --------------------------
 * Proven by ParseVBMFile @ 0x493f00 (loader-validation.md 1.1). Confidence:
 * confirmed. The loader reads the whole header with one fread of 0x68 = 104
 * bytes into a contiguous buffer (FUN_004ad130(&local_710, 0x68, 1, f)) and
 * then references only the fields that have a named local. The dwords at
 * +0x08 and +0x30 fall in unread gaps — Ghidra declares no local for either,
 * because nothing in ParseVBMFile ever loads them. Lightmaps are reached via
 * each face's per-face (back-patched) lightmapFileOffset, not via a header
 * field. Nothing at or beyond +0x68 is read: 0x68 is simply the first byte
 * past the 104-byte record, so there is no collDataOffset access and none may
 * be described as a header field. majorVersion (+0x04) must be 10. */
```

Field lines:

- `int fileSize; /* +0x08 not read: in the unread gap between version@+0x04 and textureCount@+0x0c; no local is bound to it */`
- `int lightMapOffset; /* +0x30 not read at all: no local is bound to this offset; the 104-byte fread covers it but nothing consumes it */`

Also correct `vbm.md:71-74`'s note: the `+0x2c/+0x30/+0x34` "unread dword between" is right; ensure no prose elsewhere calls `+0x30` "read".

---

## 3. Count / size audit

Every claimed struct size **is** backed by an allocation or a proven stride, with **one
caveat and one non-allocation case**:

| struct | claimed | proof | verdict |
|---|---|---|---|
| `VbmFace` | 136 (0x88) | `MM_TagMalloc(count*0x88)`, cursor `+=0x22` dwords (L124075,124472) | real alloc |
| `VbmBspNode` | 92 (0x5c) | `MM_TagMalloc(count*0x5c)`, cursor `+=0x17` dwords (L124547,124674) | real alloc |
| `VbmPlane` | 24 (0x18) | `MM_TagMalloc(count*0x18)`, cursor `+=6` dwords (L123993,124016) | real alloc |
| `VbmTextureSystem` | 28 (0x1c) | `MM_TagMalloc(count*0x1c)`, cursor `+=7` dwords (L124026,124067) | real alloc |
| `VbmWorldActor` | 28 (0x1c) | **stride only** — alloc is `200000 "vbm_wactors"`; carve uses `count*0x1c`, cursor `+=7` dwords (L124682,124748) | stride (flagged, valid) |
| `VbmPolyObj` | 236 (0xec) | `MM_TagMalloc(count*0xec)`, cursor `+=0x3b` dwords (L124756,124782) | real alloc |
| `VbmDimmer` | 48 (0x30) | `MM_TagMalloc(count*0x30)`, cursor `+=0xc` dwords (L124787,124815) | real alloc |
| `VpkDirEntry` | 76 (0x4c) | page array `0x13000 = 1024*0x4c`; `*0x4c` indexing (L99564, L98876) | real alloc |
| `ResRecord` | 80 (0x50) | page array `0x14000 = 1024*0x50`; `*0x50` indexing (L99578, L97903) | real alloc |
| `MemBlock` | 40 (0x28) | user ptr − 0x28 everywhere (`MM_Free`, `MM_Shrink`); user at `puVar5+10` | real layout |
| `ZoneDescriptor` | 48 (0x30) | first block at `param_1+0xc` dwords; `MM_Reserve` writes size at top | real layout; **field table wrong at +0x1c (see §1.3)** |
| `SeqFrame` | 24 (0x18) | `param_1*0x18` stride (L103448, L103609) | real stride |
| `rmiptex_t` | 20 | **not an allocation**; only `+0x00..+0x0f` are read (`+0x10` unread). Size 20 is from Phase-1 file tiling, not from code. | flag: size not code-proven |
| `sfd_frame_t` | 8 | not an allocation; `+0x00..+0x06` read (`DR_DrawFont`/blitters) | flag: size from format note |
| `TextureRecord` | 32 (0x20) | `MM_TagMalloc(count<<5)` (L123831) | real alloc |
| `SoundRecord` | 72 (0x48) | `slot*0x48`; `(&DAT_006c1aa0)[slot*0x12]` (L104399,104424) | real stride |
| **`DsSlot`** | **claimed 12 (0xc)** | **Asm `slot*0x30` (`lea;shl 4`)** | **REFUTED — 0x30 (48)** |
| `MidiBlockHdr` | 64 hdr+payload | `MM_Malloc(count*(blockSize+0x40))`; stride `blockSize+0x40` (L143242-143250) | real alloc |

**Flags:** (i) `VbmWorldActor 28` is a stride, never a `count*0x1c` allocation — acceptable but should be labelled "stride, arena-carved". (ii) `rmiptex_t 20` and `sfd_frame_t 8` are not allocations; sizes come from file tiling, so they are format facts, not runtime allocation proofs. (iii) `DsSlot` size is wrong (see §1.7). (iv) `ZoneDescriptor` size 0x30 is right but its field table leaves `+0x28` uncovered (§1.3). No other size is unsupported.

---

## 4. Headline-claim verdicts

1. **`MungeTexture` operates on a `VbmFace*` (not a texture struct) — CONFIRMED, and stronger than claimed.** Three independent proofs: (a) single call site `MungeTexture(DAT_006b5ca8)` at L127530, guarded by reads of face fields `+0x04` (flags), `+0x38` (textureId), `+0x58+mip*4`; (b) `MungeTexture` itself reads `+0x38/+0x3a/+0x3c/+0x54/+0x58/+0x68/+0x74/+0x78` — all `VbmFace` fields; (c) **decisively**, renderer code computes the face index as `(DAT_006b5ca8 - DAT_006b5d5c) / 0x88` (L130592, L130850), i.e. `DAT_006b5ca8` is a pointer into the `"Faces"` array.

2. **`VpkDirEntry` stride `0x4c` vs `ResRecord` `0x50` — CONFIRMED.** Both are the true page strides (`0x13000 = 1024·0x4c`, `0x14000 = 1024·0x50`; `*0x4c`/`*0x50` indexing in `VPK_LookupFile`/`RES_FindResource`). `SoundRecord` is likewise `0x48` (`0x12` dwords). But the same dword-index reasoning was applied wrongly to `DsSlot`.

3. **Resource "hash table" is a chained linear list, not hashed — CONFIRMED.** `RES_FindResource` (0x46f6f0) linearly scans all `DAT_005356bc` records, walking pages with `local_1c = local_1c[1]` when `(slot & 0x3ff)==0x3ff`; `VPK_LookupFile`/`FUN_00471220` do the same over the `0x4c` list. The `>>10` / `&0x3ff` split is page/slot, and `dirId`/`resId` are dense (`= DAT_005356c8`/`DAT_005356bc`), with desync asserts. No bucket array exists.

4. **`MemBlock` header `0x28` with `name[0]` doubling as a state mark — CONFIRMED.** User pointer − `0x28`; states `'@'`=0x40 (free, `MM_Free`), `'*'`=0x2a (split, `MM_TagMallocCore`), `'$'`=0x24 (merge, `MM_Shrink`), with `name[1]` forced 0 in the latter two. `zoneId` at `+0x08` independently re-confirmed by `FUN_0046ff70`'s `*(int*)(data-0x20)==0x1d4a11`.

5. **Every WAV forced to 8-bit mono 11025 Hz — CONFIRMED.** `DS_LoadSound` writes a fixed stack `WAVEFORMATEX`: `local_28=0x10001` (PCM, 1 ch), `local_24=local_20=0x2b11` (11025), `local_1c=0x80001` (blockAlign 1, bits 8), `local_18=0` (cbSize). It reads only `dataSize @+0x28` and `data @+0x2c` and never parses RIFF. This is the mechanism behind the two 16-bit `.WAV` defects.

---

## 5. Things marked `confirmed` that are inference, and other discrepancies

- **`SeqSoundEntry.+0x04`** (`sprite-seq.md:67`) is labelled `confirmed` "copied from name[strlen], i.e. the terminator". Hardware shows it is `name[strlen+1]` (a real parameter byte). This is both a wrong offset-in-source and a wrong semantic; the "always 0" claim in `audio.md:14-16` (and `SoundRecord.flags04 "always 0"`) inherits the error. **Downgrade and fix.**
- **`DsSlot`** (`audio.md:42-58`) is presented as fully `confirmed` at stride `0xc`/`+0x08`; disassembly gives stride `0x30`, `instances[10]` at `+0x04`, `instanceCount` at `+0x2c`. **Refuted.**
- **`VbmPlane.+0x10`** (`vbm.md:137`) is `confirmed` but the masked byte is at `+0x14`; `+0x10..+0x13` is never written (the plane array is *not* zeroed, unlike Faces). **Refuted / reclassify.**
- **README "hypothesis = 0" and "the two places … are `VbmWorldActor.polyObjIndex`, `MdsBlock.streamId`"** (`README.md:97-100`) is inaccurate. `texture.md:158` labels `DAT_006b8384.+0x4c clampType` as *hypothesis (name)* and `audio.md:159-166` declares the entire `MidiBlockHdr` WinMM field naming a *hypothesis*. Those rows are counted under `confirmed` via the "(presence)/hypothesis (name)" convention, but the prose claim of exactly two guesses is wrong. Either widen the dual-label convention's disclosure or stop asserting `hypothesis = 0`.
- **`VbmPlane` on-disk size prose** implies the `+0x10` flag is file data; it is runtime-only (planes are read as four floats = 16 B on disk; the `0x18` runtime record's tail is uninitialised). Correct the note at `vbm.md:140-141`.
- **`VbmDimRef.+0x04`** (`vbm.md:352`) is `open`/"never read", but the dim-map loop writes it (`local_798[1] = puVar24`, the `"vbm_dimStaticMap"` block, L124866) and `+0x00` receives the dimmer pointer (L124855). The row is under-characterised, not false (it is `open`), but the type is a pointer, not an `int32 dimmerIndex`.
- **Stale open question:** `vpk.md:160-161` says the growth allocation of later pages "was not captured"; it is in the snapshot — `FUN_00471220` chains `MM_Malloc(8,…)+MM_Malloc(0x13000,…)` (L99959-99960). Close it.
- **Minor prose:** `texture.md:140-141` states the size guard is `width*(width+height) > 0x16900`; the code is `height*(mipScale+width) > 0x16900` (`uVar14*(uVar7+uVar10)`, L131783). Not a field error.

### `engine-types.h` is internally inconsistent with the notes (blocks Ghidra application)

`rface_t` disagrees with `vbm.md` and with the code on four offsets that **are** loaded:

| offset | `engine-types.h` | code / `vbm.md` |
|---|---|---|
| `+0x30` | `int pad30;` | `puVar16[0xc]=…` triangle indices (`vbm.md` `triangleIndices`) — L124184 |
| `+0x54` | inside `int pad54[5];` | `puVar16[0x15]=…` `lightmap` — L124450 |
| `+0x58..+0x64` | inside `pad54[5]` | `mipCache[4]` — L124467-124471 |
| `+0x6c` | `int pad6c;` | `puVar16[0x1b]=…` `dims` — L124316 |
| `+0x7d/+0x80` | inside `int reserved[5];` | `expandedCount` / `expandedIndices` — L124267, L124254 |

Any Ghidra application of `rface_t` as written will mis-type the triangle array, the
lightmap pointer, the four surface-cache pointers, the dimmer-ref pointer, and the
expanded-index array — the exact fields the renderer touches on the hot path.

---

## 6. Prioritised corrections for the type library

1. **`engine-types.h` `vbm_header_t` comments** — apply §2 corrected text (`+0x08` and `+0x30` "not read"; drop `collDataOffset` as a header field). This is the blocker.
2. **`engine-types.h` `rface_t`** — fix `+0x30` (`triangleIndices`), add `+0x54 lightmap` and `+0x58 mipCache[4]`, `+0x6c dims`, `+0x7d/+0x80 expandedCount/expandedIndices`; or delete the struct and drive Ghidra from `vbm.md`. It cannot be applied as-is.
3. **`audio.md` `DsSlot`** — rewrite as `{ IDirectSoundBuffer *original; IDirectSoundBuffer *instances[10]; int instanceCount; }`, size `0x30`, `instanceCount @ +0x2c`; cite 0x4a67c5 (`slot*0x30`) and 0x4a6b53 (`0x6931ac(%edi)`).
4. **`sprite-seq.md` `SeqSoundEntry`** — `+0x04 = name[strlen+1]`, `+0x05 = name[strlen+2]`, `+0x06 = name[strlen+3]`; on-disk record is `name…NUL + 3 bytes`, advance `strlen+4`; delete "always 0". Propagate to `audio.md`'s `flags04` note.
5. **`vbm.md` `VbmPlane`** — move the `& 0xfe` flag to `+0x14`; `+0x10..+0x13` uninitialised; correct the "on-disk vs runtime" note.
6. **`zone.md` `ZoneDescriptor`** — `+0x1c` is 16 bytes (`+0x1c..+0x2b`); the typedef's `unknown_1c[12]` must be `[16]` or `freeHead` silently lands at `+0x28`.
7. **`README.md` confidence accounting** — reconcile "hypothesis = 0"/"two guesses" with `MidiBlockHdr` and `clampType`, or state the dual-label convention explicitly.
8. **Housekeeping** — label `VbmWorldActor 28` as an arena stride; note `rmiptex_t 20`/`sfd_frame_t 8` are format sizes, not allocation proofs; fix `VbmDimRef.+0x04` (pointer); close `vpk.md`'s page-growth open question.

---

## 7. Verdict summary

- **Sampled rows:** 172 (≥60 required), spanning all seven notes and weighted to the
  named high-value structures.
- **Split:** 163 upheld · 7 refuted · 2 partially refuted · 0 insufficient-evidence
  (ambiguous cases resolved by disassembly, not left open). Five further **doc-level**
  refutations outside the row sample (VBM header comment, `rface_t`, zone typedef,
  README counting, plane on-disk prose).
- **VBM header:** author vindicated — single 104-byte `fread`; `+0x30` and `+0x08`
  never read; nothing ≥104 read; `collDataOffset` is not a header field. Corrected
  comment text supplied in §2.
- **Sizes:** every claimed size is allocation- or stride-backed **except** `DsSlot`
  (0xc → **0x30**, refuted). `VbmWorldActor 28` is a stride (not an allocation);
  `rmiptex_t 20` / `sfd_frame_t 8` are format sizes, not allocation proofs — flagged.
- **Headline claims:** all five **confirmed** (MungeTexture→`VbmFace*` proven three
  ways; 0x4c vs 0x50 correct; chained linear list correct; `MemBlock 0x28` + state
  mark correct; WAV forced 8-bit mono 11025 correct).
- **Top corrections:** (1) `vbm_header_t` comments; (2) `rface_t`; (3) `DsSlot`;
  (4) `SeqSoundEntry` off-by-one; (5) `VbmPlane +0x14`; (6) `ZoneDescriptor +0x1c`.
