# Renderer note — independent verification audit

**Date:** 2026-11-30
**Note audited:** `research/notes/analysis/renderer.md` (744 lines, 15 sections)
**Name CSV audited:** `research/notes/names/renderer.csv` (83 rows, 9 `V`)
**Evidence:** `~/tools/ws/tnp_snapshot_v1/decomp/` (read-only) + byte/disassembly checks against
`research/bin/tnp_z_extract/tnp.exe` (ImageBase `0x400000`, `.text` RVA `0x1000`/raw `0x400`; capstone).
**Method:** every load-bearing claim re-derived from the binary, not from the note. Where the
decompiler lost a computation (x87 args, table indexing) the disassembly is authoritative. Scratch
tooling in `/tmp/kilo/`.
**Verdict key:** `U` upheld · `R` refuted · `P` partially upheld (right conclusion, wrong mechanism or
scope) · `I` insufficient.

**Result (37 claim rows): 23 upheld · 6 partially upheld · 7 refuted · 1 insufficient.**
Headline claim (baked lighting) **survives for world faces** but its universal form does not.

---

## 1. Verdict table

| # | Claim | Evidence (address) | Verdict |
|---|---|---|---|
| 1 | `MungeTexture` converts lightmap sample to colormap row offset `((0xff-v)&0x3ffffff)>>2<<8` | `0x4a0797: mov esi,[eax+ecx*4]` / `0x4a079a: mov edx,0xff` / `0x4a079f: sub edx,esi` / `0x4a07a1: shl edx,6` / `0x4a07a4: and dl,0` → `((0xff-v)<<6)&0xffffff00` ≡ `((0xff-v)>>2)<<8`, max `0x3f00` = 63·256 | **U** (mechanism differs: shift+mask, not `>>2<<8`; the `&0x3ffffff` in the C is a Ghidra artefact of `and dl,0`) |
| 2 | Colormap is 64×256 / 16 KB and is `colormap.lmp` | `0x4a07a4`⇒row 0..63; loader `FUN_00483c10` @ `0x483c39: call 0x470090`("colormap.lmp") then copies `0x1000` dwords into `&DAT_006b8460` (=16,384 B) | **U** |
| 3 | Blit through `PTR_FUN_0051b4e8[mip]` does the colormap deref | data table `0x51b4e8..0x51b4f4` holds `{0x4a13f0, 0x4a15dc, 0x4a1750, 0x4a188a}` (4 entries); `0x4a13f0` indexes `&DAT_006b8460 + (rowOfs|texel)` per texel | **U** |
| 4 | `FUN_0049d410` is the default/main span drawer | `0x48d7f7: mov [0x6b5ca4], 0x49d410` — fall-through of `FUN_0048d740` (`0x48d740`, 1 caller = BSP traversal) | **U** |
| 5 | `FUN_0049d410` has **no colormap read and no lightmap read** | Exhaustive operand scan of all 1428 B: data refs are only `0x6b5cb0` (baked surface), `0x691560` (colour rows), `0x6b5d00..4c/24/28`, `0x6afc3c/44`, scratch `0x691d0c/0x69202c/0x69207c/780`. **No** `0x6b8460`, **no** `0x6b5d7c`. Single callee `0x4a03fd`. Tail loop `0x49d8xx: *local_1c = *puVar15` = plain byte copy | **U** |
| 6 | Therefore lighting is baked into the surface cache, not per pixel | see §A | **P** — true for all BSP/world face rasterisers; **false for sprites**, which do a per-pixel colormap read (§A.3) |
| 7 | `0x10000000<<mip` dirty protocol is real and three-way | `VP_DimmerSetIntensity` `0x4a11f0`: `*(u32*)(face+4) \|= 0xf0000000`; `MungeTexture` `0x4a05e9: mov eax,0x10000000 / 0x4a05fe: shl eax,cl / 0x4a060d: not eax / 0x4a060f: and [ebp+4],eax`; `FUN_00499780` `0x4997bb: test [face+4], 0x10000000<<mip` then lazy `MungeTexture(face)` | **U** |
| 8 | `VP_DimmerSetIntensity` sets *all four* bits | `0xf0000000` = bits 28–31 = mips 0–3; no other user of bits 28–31 in any face-flag test | **U** |
| 9 | x87: frame begin sets 24-bit + chop; end restores | see §B: begin `0x47e369: push 0x30300 / push 0x20300 / call 0x4b0290`; end `0x47e380: push 0x30300 / push 0 / call 0x4b0290` | **P** — 24-bit + chop correct; restore is **64-bit** + nearest, not 53-bit |
| 10 | Scope is the whole render pass | FPU bracket `0x486a85→0x486aaf` in `FUN_00486670`, single `ret` at `0x486ab9`. Contains BSP (`0x483230`), entities (`0x486ac0`), sprites (`0x48ca50`), translucent (`0x493970`), overlay (`0x487050`). Excludes `R_SetupView` (`0x484640`), row-table rebuild, framebuffer+Z clears, visible-set build (`0x486b90`), dimmer animation | **P** (rasterisers covered; "whole render pass" overstated) |
| 11 | Restore on every path including early returns | one `ret`, no early return between begin and end; but `0x47e360` is software-only while `0x47e380` is unconditional | **U** (safe; asymmetric) |
| 12 | Z buffer is 16-bit | alloc `0x484873: shl eax,1` on `width*height`; clear `0x4867xx` writes `(w*h & 0x7fffffff)>>1` dwords; row table `0x4848b4: lea edx,[ebx+ebx]` (2 B/px) | **U** |
| 13 | Z is cleared per frame | `FUN_00486670` `0x486838` (load `[0x6b8448]`) then the zero-fill loop, guarded by `_DAT_006b5c8c != 0` **and** software | **U** |
| 14 | `FUN_0048d670` / `FUN_0048d6c0` really Z-test | `0x48d6a9: cmp [puVar4],param_4; jae skip` then write both colour and Z; identical shape in `0x48d6c0` with `transtbl[DAT_006b7e50][src*0x100+dst]` | **U** (but test is `stored < z` ⇒ *reversed* Z: larger = nearer; note writes `z < zbuf`) |
| 15 | `FUN_0049d410` writes Z at span tail via `FUN_004a03fd` | `0x4a03fd` writes `*(short*)p = z>>16`; called by `0x49d8xx`; opaque drawer never *tests* Z | **U** |
| 16 | `0x499–0x49e` cluster = span-drawer family (**not** pcode handlers) | see §C.1 | **U** |
| 17 | `FUN_004878f0` = 49-case effect dispatcher, **not** the frame loop | 49 distinct `case` labels `0…0x31`; 23 callers spread `0x416600–0x42af50` (gameplay) + `0x47a0c0`/`0x48bd30` | **U** (but "23 parameters" is wrong — 23 *callers*, 5 params; and it has no direct `0x480a10` caller) |
| 18 | Real frame loop is `FUN_00480a10` and is now explained | `0x47f7a0 WinMain → 0x480a10` (sole caller); contains the `%2.2f fps %u/%u/%u S: L:` stat and `FUN_00486670` call | **U** |
| 19 | `0x401–0x414` "CRT" block contains renderer/video code | see §C.3 | **U** (block is misclassified) |
| 20 | `FUN_00403bb0..0x403e80` *write* the renderer selector | they only **read** it: `0x403bb1/0x403c00/0x403e97: mov eax,[0x692720]; test` — they are vtable methods on `DAT_00524620` (`call [edx+0x48]`, `[eax+0x28]`, `[eax+0x0c]`, `[eax+8]`) | **R** — writers are `0x4a4213: mov [0x692720],0` and `0x4a4361: mov [0x692720],edi (edi=1)` in `FUN_004a4310` |
| 21 | `DAT_00692720` is 0=software / non-zero=D3D | both writer sites set 0 or 1; read at 36 sites | **U** (and D3D path *can* be live — `FUN_004a4310` sets 1 when `FUN_00403920` returns true) |
| 22 | `__FILE__` strings exist at the stated addresses | `Vampire.c`@`0x519f04`→`0x480a10`; `Vp_main.c`@`0x51a9b4`→`0x487050`; `Vp_rend.c`@`0x51ab80`→`0x493560`; `dr_draw.c`@`0x4f0734`→{`DR_DrawFont`,`0x438ca0`,`0x438d20`,`0x4394d0`,`0x439ac0`}; `ovl_man.c`@`0x5150ac`→{`0x44cba0`,`0x44d030`,`0x44d540`} | **U** (every listed referrer exact) |
| 23 | "Vp_rend.c owns the rasterizer" | only **one** function (`0x493560`) references any renderer `__FILE__`; no drawer/`MungeTexture` references one | **P** — module membership is a 1-anchor inference, `G` not `V` |
| 24 | Renderer-region counts 62 / 12 / 15 / 11 ≈ 100 | actual: `0x4860c0–0x493f00`=**61**; `0x483000–0x483ac0`=**5**; `0x499000–0x49d9b0`=**21**; `0x49d9b0–0x4a1240`=**28** (Σ 115) | **R** |
| 25 | `FUN_0048d890` mip selection `3/2/1/0` and clamps | `0x48d9a0`/`0x48d9bf`/`0x48d9da` compare against `_DAT_00691590`: `size*4.0 < metric → 3; size+size <= → 2; size <= → 1; else 0`; `DAT_006afc3c = (width-1)*scale*0x10000-0x10000` | **U** |
| 26 | `DAT_006b5cac` = width×height pixel budget | `FUN_004990a0`: `DAT_006b5cac = DAT_006b82b4 * DAT_006b8320` | **U** |
| 27 | Stat `L:` field "masked to 9 decimal digits" | `0x80cex: ((int)x<0)-1 & x` = clamp-to-0 when negative, not a mask | **R** (cosmetic) |
| 28 | `MungeTexture` step 2 "add (rand&0xff) to every texel, N passes" | real loop `0x4a0704: mov al,[esi+edx]` / `fild` / `fmul [ecx+0x28]` / `call 0x43e510` / `and eax,0xff` / add — a per-texel **noise table** (`face+0x6c`→{ptr, scale@+0x28}) scaled by a float, not `qrand()` | **R** |
| 29 | Change-stamp test is `face+0x74 && face+0x78 != frame` | `0x4a074a: mov eax,[ebp+0x78] / 0x4a074e: or eax,0x6bc5d0 / 0x4a0753: cmp eax,ecx / 0x4a0755: jne skip` ⇒ fires when **equal**; `+0x74` cleared unconditionally | **R** (inverted) |
| 30 | Texture scroll offsets are `rand % modulus` | `0x4a07e8: fild [0x6afc40] / fmul [ebp+0x40] / fsub [-64000.0] / __ftol` then `div` ⇒ `((int)(width·face[0x40])+64000) % width` — deterministic phase, no RNG | **R** |
| 31 | Animated textures get "+0x20 extra rows" | bit0 (scroll U) adds `+0x20` **bytes per staging row** (`iVar11 += 0x20`); bit1 (scroll V) adds `+0x20` **rows** (`uVar14 += 0x20`) | **P** (bit0 description wrong) |
| 32 | `FUN_00486670` clears the framebuffer "if no new view" | unconditional software clear of the whole primary surface (`DAT_006bc600` rows × `DAT_006bc608` B) | **R** (scope) |
| 33 | `FUN_004a4200` registers `d3d_blit2d*` as renderer **vtable entries** | it pushes the name strings into `FUN_0042f910` (`0x4a420a: push 0x51b864` "d3d_blit2d"; `0x4a4252`), a 4-arg registration helper with 23 callers — cvar/command registration, not a vtable store | **I** (probable refutation) |
| 34 | `FUN_0048cfc0` noise table at `0x51a9c0`, 512 B, immediately *after* `Vp_main.c` | `0x51a9b4` string + 12 B pad; `0x51a9c0` = 512 B of palette ramps (`[24,23,22,…16,15,…,166,166,167,…]`) | **U** (note's self-correction is right) |
| 35 | `DAT_006b8448` is the Z "base" | it is a **pointer variable** holding the `malloc`'d base (`0x48487b: mov [0x6b8448],eax`); base address, not array | **P** (wording) |
| 36 | `0x48d670/0x48d6c0` used by "the Z-tested paths" | sole caller `FUN_0048d230` ← `0x48ca50` (sprite pass) | **U** |
| 37 | `FUN_0049d410` unrolled 16-px + <16 tail + `FUN_004a03fd` | confirmed; `local_c = n>>4`, `local_8 = n & 0xf` | **U** |

---

## A. The baked-lighting claim (dedicated)

### A.1 What the binary actually does

1. `MungeTexture` (`0x4a05e0`, 1076 B, 1 caller `0x499780`) allocates `face->mipCache[mip]` from
   zone `0x6920c8` tag `0xd` label `"surfcache"` (`0x4a0655: push 0x51b55c`).
2. It RLE-decodes `face+0x54` into an int-per-texel staging array `DAT_006b5d7c`
   (`0x4a06a7`: `test al,0x80`; literal=1, else `and al,0x7f` + count byte).
3. It clamps to `[DAT_006b61d0, 0xff]` and converts to `((0xff−v)>>2)<<8` (verified at
   `0x4a0797–0x4a07a7`).
4. It delta-codes along rows (`0x4a07ba: sub edi,[edx+esi*4]`).
5. It builds a staging atlas at `0x699300` and calls `PTR_FUN_0051b4e8[mip]` per source row:
   `0x4a0843: mov edx,[ecx*4+0x51b4e8]` … `0x4a0a00: call dword ptr [esp+0x34]` with arg `height−1`.
6. The four blit routines index **`colormap[0x6b8460]` per texel** (16/8/4/2 refs respectively);
   `0x4a13f0+0xNN` builds `(rowOffset & 0xffffff00) | texel`.

⇒ The surface cache contains **final palette indices already mapped through a fixed 64-level
colormap**. Confirmed at instruction level; the note's arithmetic is right modulo the shift/mask
wording.

### A.2 The span drawer confirms the bake

`FUN_0049d410`'s complete set of absolute data references is
`{0x6b5cb0, 0x691560, 0x6b5d00,04,08,0c,10,14,18,1c,20,24,28,3c,40,44,4c, 0x6afc3c,0x6afc44,
0x691d0c,0x69202c,0x69207c,0x692078}` — no `0x6b8460`, no `0x6b5d7c`. The two "lookup-looking"
strings in the decompiled C (`*(int*)(&DAT_0069207c + carry*-4)`) are a 2-element conditional-add
trick, not a table. The <16 tail is `*dst = *src`. **Claim 1(b) is upheld.**

### A.3 Where the claim breaks: sprites re-colormap per pixel

The blanket statement "no per-pixel colormap … the only place the colormap is dereferenced" is false:

* `DAT_006b8460` is referenced by **`VP_RenderSpriteQuad`** itself
  (`0x4916cc: shl eax,8 / 0x4916cf: add eax,0x6b8460 / 0x4916d4: mov [0x6b7364],eax` — a random/sine
  row; `0x491931: shl ecx,6 / and ecx,0xff00 / add 0x6b8460`), which stores the row in `0x6b7364`.
* **Seven live** sibling drawers load that row and read it **per pixel**:
  `0x499bb8: mov eax,[0x6b7364]` → scratch `0x691c80`, then
  `0x499fa2: add ebx,[0x691c80] / 0x499fac: mov bl,[ebx]` inside a Z-tested loop.
  They are `0x4998d0, 0x499ba0, 0x49a1c0, 0x49ab50, 0x49aed0, 0x49b870, 0x49beb0`.
* The eighth live sprite drawer `0x49b250` is the *translucent* variant: it Z-tests and blends through
  `DAT_006b7e50` (`transtbl.lmp`) instead of the colormap row.
* Of the six unreferenced siblings, `0x49c7e0` indexes the full colormap directly and `0x49c4f0` is a
  colormap-row twin of `0x49b250` — i.e. the dead code preserves both the opaque-colormap and
  translucent-colormap sprite variants.

**Consequence for the port:** world faces = pre-shaded, one colormap per light style; sprites/particles
= *runtime* colormap row computed per object (and randomised), i.e. the classic Quake
`R_DrawSprite`/`d_pcolormap` split. A port that deletes the colormap after munge will lose sprite
shading. The note's advice "keep the 64-level quantisation or change the munge contract" is necessary
but not sufficient — the sprite path needs the same 64×256 table live at draw time.

### A.4 Verdict

**Baked lighting survives, scoped to BSP world faces.** The note's structural conclusion (surface
cache holds final palette indices; `FUN_0049d410` is a plain byte copy) is correct and is the right
basis for a port. The universal phrasing ("not applied per pixel", "the only place the colormap is
dereferenced") must be narrowed.

---

## B. x87 control-word verdict — exact decoded bits

The wrapper is the pre-VC++2005 MSVC `_control87`, which uses the *abstract* flag encoding and
translates to/from the hardware CW:

* `FUN_004b0320` (hw CW → abstract): `RC = bits10-11` → abstract `0x000`/`0x100`/`0x200`/`0x300`;
  `PC = bits8-9` → abstract `0x000` (64-bit), `0x10000` (53-bit), `0x20000` (24-bit)
  (RC `0x4b0357–0x4b038c`, PC `0x4b038e–0x4b03a5`).
* `FUN_004b03c0` (abstract → hw CW): abstract `0x300`→`or ah,0xc` (RC=11 truncate);
  `0x20000`→no-op (PC=00 24-bit); `0x10000`→`or ah,2` (PC=10 53-bit); `0`→`or ah,3` (PC=11 64-bit)
  (`0x4b03f6–0x4b043e`).

**Begin** `FUN_0047e360` (software only, `0x47e360: mov eax,[0x692720]; test; jne ret`):

```
0x47e369  push 0x30300     ; mask  = _MCW_PC(0x30000) | _MCW_RC(0x300)
0x47e36e  push 0x20300     ; value = _PC_24(0x20000) | _RC_CHOP(0x300)
0x47e373  call 0x4b0290
```
Decoded: **PC = 00 (24-bit mantissa), RC = 11 (round toward zero / chop)**. ✔ note's conclusion.

**End** `FUN_0047e380` (unconditional):

```
0x47e380  push 0x30300
0x47e385  push 0
0x47e387  call 0x4b0290
```
Decoded: abstract `0` ⇒ **PC = 11 (64-bit mantissa), RC = 00 (round-nearest)** — i.e. the CRT
default `0x037F`, **not `_PC_53`**. It does not restore the previous CW; it forces the default
(so a caller-set 53-bit mode is clobbered at frame end).

**Note's specific bit errors:** the note (and CSV row `0x47e360`) says
`_PC_24 = 0x200`, `_RC_CHOP = 0x20000`. Backwards: `0x200` is in the *RC* field (and means
"round down"), `0x20000` is `_PC_24`; `_RC_CHOP = 0x300`. The headline "24-bit + chop" is right only
because the abstract encoding uses those two constants elsewhere.

**Scope, precisely:** bracket is `0x486a85`→`0x486aaf` inside `FUN_00486670` (one `ret` at
`0x486ab9`, no early exit). Covered: BSP traversal `0x483230`, entity pass `0x486ac0`, sprite pass
`0x48ca50`, translucent `0x493970`, player overlay `0x487050` — and therefore all `MungeTexture` and
all span drawers. **Not** covered: `FUN_00484640` (projection constants + buffer/Z allocation),
framebuffer/Z clears, `FUN_00486b90` visible-set build, and the light-style integrator.

**Portability impact (unchanged in kind, changed in magnitude):** `(int)` casts compile to
`fistp qword` via `__ftol` `0x43e510` (`0x43e510: fistp [0x4f0f4c]`), so every `ROUND()` in the
rasterisers is PC/RC-sensitive: 24-bit chop rounds *down* at the 24-bit mantissa. On SSE2
`cvttsd2si` = chop at 53-bit, which matches `RC_CHOP` but **not** the 24-bit precision; results
diverge wherever an intermediate exceeds 2^24 in magnitude. The error budget should be set against
**24-bit/chop**, not 53-bit/chop.

---

## C. Inventory rulings (three)

### C.1 The `0x499–0x49e` cluster is the span-drawer family, **not** pcode handlers — **UPHELD**

Settled five ways:

1. **The pcode VM has no external opcode handlers.** `PC_Interpret` `0x455a40` is a single
   13,293-byte function containing an inline `switch((byte)*param_1)` with `case 0…` handlers
   writing the value stack `DAT_006d4924`. There is nothing to dispatch to.
2. **Every cluster function touches the framebuffer.** 18 functions in `0x4998d0–0x49e420`:
   all reference `DAT_00691560` (colour rows) and/or `DAT_006b840c` (Z rows) and/or `DAT_006b5cb0`
   (baked surface) and/or `0x6b7364` (sprite colormap row). None references any pcode global.
3. **Each has its own static scratch word** in one contiguous array
   `0x51b424, 0x51b428, 0x51b42c, 0x51b430, 0x51b434, 0x51b438, 0x51b43c, 0x51b440, 0x51b444, 0x51b448`
   — a hand-written sibling family compiled from one source file.
4. **They are installed by name** from the face/sprite dispatchers:
   `0x48d7f7→0x49d410`; `0x491574→0x49b250`; `0x49158d→0x49ab50`; `0x4915c6→0x49b870`;
   `0x4915dc→0x49aed0`; `0x491612→0x49beb0`; `0x491639→0x49a1c0`; `0x49165b→0x4998d0`; `0x491664→0x499ba0`.
5. **Two sub-families, not one.** 12 live functions. *Sprite* drawers (Z + `0x6b7364` colormap row):
   `0x4998d0, 0x499ba0, 0x49a1c0, 0x49ab50, 0x49aed0, 0x49b870, 0x49beb0`; translucent sprite drawer
   `0x49b250` (Z + `transtbl`). *Face* drawers (baked surface + Z): `0x49d410, 0x49dba0, 0x49de00,
   0x49e420` (+ the 5 named variants `0x49ea40, 0x49eb10, 0x49f1c0, 0x4a01b0`).
   **6 are dead code** — `0x49a800, 0x49c4f0, 0x49c7e0, 0x49cb50, 0x49ce90, 0x49d9c0` occur nowhere
   in the binary as a 4-byte value and have no relocation (searched all sections).
   `0x49c7e0` is the only full-colormap drawer and it is unreachable.

*Quantification:* the inventory's "20 functions / 20,858 B" cluster ≈ **19 functions / 20,707 B**
(`0x499800–0x49e500`); of these 18 are drawers + 1 one-byte padding stub. Verdict for the scripting
agent: the `0x499–0x49e` range contains **zero** pcode code; continue looking inside `0x455a40`.

### C.2 `FUN_004878f0` is a 49-case effect dispatcher — **UPHELD**; frame loop identified

* 49 distinct `case` labels, values `0x00–0x31` (verified by enumerating the switch body).
* 23 callers, all gameplay/HUD: `0x416600, 0x416ca0, 0x419f80, 0x41b8d0, 0x421d40, 0x423180,
  0x4253b0, 0x425900, 0x4264b0, 0x426620, 0x4268e0, 0x426b80, 0x426d50, 0x426ed0, 0x428870,
  0x4289e0, 0x4291d0, 0x429340, 0x42a860, 0x42acf0, 0x42af50, 0x47a0c0, 0x48bd30`.
* 5 parameters (`float* pos, uint id, undefined4, float* dir, float t`) — **not 23**.
* Real frame loop: `WinMain 0x47f7a0 → FUN_00480a10` (sole caller), 1260 B, contains the
  `fps/faces/spans/S:/L:` stat block and the `FUN_00486670` render call. Named `VP_Frame` = OK.

*Exit-criterion status:* the frame loop is now explained, but the criterion "no unexplained hot-path
function" is **not met**. Of the inventory's top-10 unexplained, this note resolves 2
(`0x4878f0`, `0x480a10`) and gives roles only for `0x419f80`, `0x47a0c0`, `0x47c510`; five remain
unnamed: `0x42e570, 0x479c20, 0x416fa0, 0x4142b0, 0x4812e0` (the last is the
`colormap.lmp`/material-init caller).

### C.3 The `0x401–0x414` block does contain renderer/video code — **UPHELD**; but the evidence is wrong

Quantification (functions.csv, 4104-fn snapshot):

| measure | value |
|---|---|
| functions `< 0x414000` assigned to CRT purely by the "CRT prologue" address rule | **325 fns / 74,327 B** |
| of these, functions below the first STL/library symbol (`0x40dce0`, first `std__`) | **201 fns / 50,054 B** |
| contiguous renderer-object/video block `0x403360–0x404e70` | **59 fns / 6,400 B** |
| of those, direct users of `DAT_00524620` (renderer object) or `DAT_00692720` | **29 fns / 3,499 B** |
| functions with a `std__`/`__`/`~`/`_Decref` name in the block | 34 (3,350 B) |

So: **at least 59 functions (2.7 % of the 2,193-fn CRT bucket) are provably renderer/video**; the
plausible extent is **~201 (9.2 %)**. If all 201 move out of CRT, the non-library denominator goes
`1819 → ~2020` and the 61.4 % attribution falls to ≈55.3 %. Renderer (§4) would grow 313 → up to ~460.

**Correction inside the ruling:** the note says `FUN_00403bb0, 0x403c00, 0x403e10, 0x403e80` "all
write the renderer-selection flag". They **read** it (`0x403bb1`, `0x403c00`, `0x403e97`, and
`0x403e2b`) and are virtual methods on `DAT_00524620`. The only stores to `DAT_00692720` in the whole
image are `0x4a4213: mov [..],0` (`FUN_004a4200`) and `0x4a4361: mov [..],edi=1` / `0x4a43dc:
mov [..],0` (`FUN_004a4310`, driven by `FUN_00403920`'s return). This also **answers open question 7**:
the D3D path is reachable iff `FUN_00403920` succeeds, so `0x48db90` is *conditionally live*, not dead.

---

## D. Name-CSV verdicts (`research/notes/names/renderer.csv`)

### D.1 The nine `V`s

| addr | name | V verdict |
|---|---|---|
| `0x499430` | `VP_InsertSpan` | **keep** — unique string `"VP_InsertSpan: Invalid span"` @`0x51b474`, one owner |
| `0x4a05e0` | `MungeTexture` | **keep** — unique string @`0x51b52c`, one owner |
| `0x43e280` | `M_ScreenShot` | **keep** — unique string @`0x4f0f1c`, one owner |
| `0x486570` | `VP_PolyChangeTexture` | **keep** — unique string @`0x51a98c`, one owner |
| `0x438f10` | `DR_DrawFont` | **keep, annotate** — `"DR_DrawFont:  NULL string"` @`0x4f0740` is shared with `0x4394d0`/`0x439ac0`; family anchor |
| `0x4a11f0` | `VP_DimmerSetIntensity` | **keep, annotate** — assert @`0x51b568` shared by `0x4a1170/0x4a11b0/0x4a11f0/0x4a1260`; body pins it (writes `rec[10]`, ORs `0xf0000000`) |
| `0x493560` | `R_DrawSpriteModel` | **demote → G** — only evidence is the `Vp_rend.c` *module* string; no string names the function |
| `0x44d030` | `OVL_ConsoleBegin` | **demote → G** — only evidence is the `ovl_man.c` *module* string |
| `0x443fc0` | `VID_EnumModes` | **demote → G** — `"VID_SETMODE %d"` @`0x513cf8` does not name it, and the seed CSV itself marks it `[G]`; the body filters/echoes modes, and with 0 callers it is likely a console-command body |

**Net: 6 V kept (2 annotated), 3 demoted → 6 V / 77 G.**

Cross-note conflict: `analysis/map-geometry.md` §8.2 calls **`0x4a1260`** `VP_DimmerSetIntensity`;
this note calls **`0x4a11f0`**. Both cite the same shared assert. Recommendation:
`0x4a11f0` = `VP_DimmerSetIntensity` (index + dirty, used by the frame driver at `0x486670`),
`0x4a1260` = `VP_DimmerSetIntensityByName`, `0x4a1170` = `VP_DimmerSetIntensityValue`
(writes `+0x2c`, no dirtying), `0x4a11b0` = `VP_DimmerGetIntensity` (reads `+0x2c`). Note the
`+0x28`/`+0x2c` split: `0x4a11f0` writes `+0x28`, `0x4a1170` writes `+0x2c`.

### D.2 `G` rationales that cite evidence living in another function

Mechanical check: for every `DAT_xxxx` named in a row, is it a relocation owned by that row's
function? 43 of the 83 rows cite at least one global; **12 of those 43** cite a global the function
does not reference. Five are benign (the cited global belongs to the installer/caller or is a
base+offset alias: `0x48db90`, `0x499430`, `0x49d410`, `0x4a0d50`, `0x415c70`). The seven substantive
defects:

| row | defect |
|---|---|
| `0x48bd30` `HUD_ComposeFrame` | cites `0x69157c` (function owns `0x691578`), `0x6b82b4`, `0x6b8320`, `0x6bc4a8` — **none referenced**. Real data: `0x51a9c0` (colour table), `0x69156c/74/78/80`, `0x6bc684`. The role is probably right; the evidence is fabricated. |
| `0x47e640` `VID_SwapBuffers` | 5-byte thunk (`jmp 0x4a47a0`); all four cited globals belong to `0x4a47a0`. Describes the callee, not the row. |
| `0x4a4820` `VID_GetPrimaryMetrics` | cites `0x6bc600/0x6bc608`, owned by `0x47e660`; it writes through out-params (`0x524608/0x52460c`). |
| `0x49dba0`, `0x4a01b0` | cite `0x6b7e49`/`0x6b5ca4` — the *selection* test lives in `0x48d740`. |
| `0x4a0d50` `R_RebuildFaceLight` | cites `0x6bc5d0` (frame counter, owned by `0x486670`); the comparison lives in `MungeTexture`. |
| `0x48f250` `R_TransformPoly` | cites `0x6b7c20`; function references `0x6b7c24` (off by 4). Also size is 528 B, not 577. |
| `0x403920` `R_InitRendererObject` | "`DAT_00692720` is set from the initialisation result" — the store is in `0x4a4310`. |

### D.3 Systematic column misread: "N parameters" is really "N callers"

The note/CSV repeatedly take the `callers` column as a parameter count:

| function | note says | actual |
|---|---|---|
| `0x4878f0` | 23 parameters | 5 params, **23 callers** |
| `0x438f10` | 37 parameters | 9 listed params, **37 callers** |
| `0x492270` | 13 parameters | 4 params, **13 callers** |
| `0x44cba0` | 9 params | 5 params, **9 callers** |
| `0x4a03fd` | 5 parameters visible | 3 params, **5 callers** |

(`0x48e520` "11 parameters" is genuinely 11 — the one correct case.)

---

## E. Other refuted/partial details (not in the table above)

* **`FUN_004a11f0` size** is 98 B, not 49 (49 is `FUN_004a11b0`).
* **`FUN_00486ac0` render-type override** applies to `0x80000`-flagged actors gated by
  `DAT_005258c0+0x44 & 1`, not "0x40000 actors" (`0x486b0e` save / `0x486b22` force 9 / `0x486b32` restore).
* **`VID_SetMode`** is `0x47e660`; the `"mode %d not available"` / `"Unable to switch"` strings are
  its, but the reconstruction of `FUN_004a4820` as "(out_stride, out_height)" is a guess
  (`G`, fine).
* **Dimmer fields**: `map-geometry` §8.2's `+0x28` intensity is right; the note's `rec[10]` is
  `+0x28`. `+0x2c` is a *different* field (see D.1).
* **`MungeTexture` "step 5 row-delta"** is a *column* delta: `[i] -= [i − width]` for `i ≥ width`
  (`0x4a07ba`), i.e. along the row. Wording only.
* **Open question 2 (`_DAT_006b828c`)** is answerable from `FUN_00486670`: it is a float, used as
  "full-bright / cshift" and compared `== 0.0`; it is not a cvar string. Still `G`.

---

## F. Prioritised correction list

**Port-breaking (must fix before Phase 3 design):**

1. **Scope the baked-lighting claim to world faces** and add the sprite path: `VP_RenderSpriteQuad`
   writes a per-object colormap row (`0x6b7364`, random/sine-derived) and **seven** live sprite
   drawers read `colormap[row + texel]` per pixel, Z-tested (an eighth blends via `transtbl`). Keep a live 64×256 colormap in the port.
   Delete the sentence "the only place the colormap is actually dereferenced".
2. **x87 restore is 64-bit + nearest (CW `0x037F`), not 53-bit**, and it does not preserve the prior
   CW. Fix §3 table row, §13, and CSV `0x47e380`. State the error budget as **24-bit/chop**.
3. **The FPU bracket does not cover the whole render pass.** It wraps only BSP→overlay
   (`0x486a85–0x486aaf`); view setup, buffer/Z allocation, clears and the visible-set build run in the
   default 64-bit mode. Fix §3/§6 ordering (the note puts the FPU begin before the row-table rebuild).
4. **`DAT_00692720` is written only by `0x4a4213` and `0x4a4361`** (0 / 1), not by
   `FUN_00403bb0..0x403e80`. Correct §3 and CSV rows 42/77. Answer open question 7: D3D is live iff
   `FUN_00403920` succeeds; `0x48db90` is not dead.

**Structural / naming:**

5. **Demote `R_DrawSpriteModel` (0x493560), `OVL_ConsoleBegin` (0x44d030), `VID_EnumModes`
   (0x443fc0) from V to G** (module strings / non-naming format strings). 9 V → 6 V.
6. **Reconcile `VP_DimmerSetIntensity`** across notes: `0x4a11f0` (index) vs `0x4a1260` (name).
   Adopt the four-way split in D.1.
7. **Rewrite the `HUD_ComposeFrame` (0x48bd30) rationale** — 4/4 cited globals are wrong; use
   `0x51a9c0`, `0x69156c..80`, `0x6bc684`.
8. **Fix the "N parameters" figures** (5 rows, §D.3) and the `0x48f250` size (528) and
   `0x4a11f0` size (98).
9. **Fix the renderer-region counts** (61/5/21/28, Σ115) and drop "≈100".

**Correctness details:**

10. **`MungeTexture` change-stamp test is `==`, not `!=`**, and `+0x74` is cleared unconditionally
    (`0x4a074a–0x4a0760`).
11. **`MungeTexture` jitter is a per-texel noise table `[face+0x6c]→{ptr, scale@+0x28}`, not
    `qrand()&0xff`** (`0x4a06f7–0x4a0728`).
12. **Texture scroll offsets are deterministic** `((int)(W·face[0x40])+64000) % W` (and `H·face[0x44]`),
    not `rand % W` (`0x4a07e8`, constant `-64000.0` @`0x4e5560`). Matters for demo determinism.
13. **Animated-texture bit0 (scroll U) adds 0x20 bytes/row; only bit1 (scroll V) adds 0x20 rows.**
14. **Z test direction**: fills write when `stored_z < new_z` (reversed-Z, larger = nearer); §7's
    "where `z < zbuf`" is inverted. `DAT_006b8448` is a pointer variable, not the array base.
15. **Framebuffer clear is unconditional per software frame**, not "if no new view"; `L:` is a
    clamp-to-0, not a 9-digit mask.
16. **`FUN_004a4200` pushes `d3d_blit2d*` into a registration helper (`FUN_0042f910`)**; do not call
    them "renderer vtable entries" without the vtable evidence.

**Still open (not refuted, but unproven):** `0x48e520`'s role; the style-byte enum in
`FUN_0048cfc0`; `DAT_006b6240`; the `PTR_FUN_0051aac0` default.
