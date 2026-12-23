# Adversarial verification: d3d-mode.md (sections 2, 4.3, 9 points 1-4,8)

- Verifier model: litellm/deepseek-v4.1-flash
- Subject: research/notes/analysis/d3d-mode.md
- Scope: section 2 (dimmer colours and their place in the sum 0x48db90; limits 32/255; moving lights 0x486b90; white default), section 4.3 (sprites 0x48e520), section 9 points 1-4 and 8, script light table spot checks.
- Evidence looked at: evidence/tnp_decompiled.c (0x486b90, 0x48db90, 0x48e520, 0x483ac0, 0x45c200, 0x484480, 0x42bb40, 0x47abb0, loader 0x493f00/ParseVBMFile), evidence/SCRIPTS.RPC + evidence/rpc_dis (MakeExplosion, NuclearRodAI, FireRocket, a_TempFlame, w_gauss_spark, i_energyshield_in_use, MakePlasmaNuke, FireTachyonShot, Glow, UnGlow, fragExplode, w_rocket, w_crocket), evidence/all.dis (Glow, monsterThrustOffset). No engine disassembly (all.dis is script bytecode), so x87-hidden float math in the decompiled C could not be re-derived.

## Findings (wrong / unproven)

### F1. HIGH - Radius is NOT quantised to 16 for local rendering; `r = radius & 0xff0` is wrong
Spec: `research/notes/analysis/d3d-mode.md:131` ("`r` reaches the drawer as a byte in steps of 16, rounded down: 100 -> 96") and `:471` ("`r = radius & 0xff0`"; also table `:180` "500 (= 496)").
Right statement: the 16-step quantisation is only on the network wire. Locally the drawer reads the raw float radius.
- 0x486b90 reads the actor radius as a float: `tnp_decompiled.c:116553` `fVar5 = pfVar18[0x11]`, then `:116554/:116564` `fVar5 * 1.5` (+ random). There is no mask and no &0xff0.
- Local sync copies the game-actor float radius unchanged into the render actor: `tnp_decompiled.c:107479` `fVar7 = *(float *)(uVar11 + 0x14c); pfVar12[0x11] = fVar7;`. Quantisation only happens on send at `:107483` `FUN_0042bb40(iVar13,(float)(uint)fVar7,0x41800000)` (0x42bb40 divides by 16 and stores a char, `:35897-35910`), and on receive at `:24830` `FUN_0042c100(param_1, 0x41800000)` followed by round, stored as float.
- Concrete failing input: script sets radius 20 (w_rocket Glow: `PSHIB 20` at 0x020742). Original local face radius R = 1.5*20 + n = 30+n. Port with `20 & 0xff0` gives r=16, R = 24+n: every light from that actor is 6 units smaller and the flicker range differs. Radius 10 (or any <16) becomes 0 and is dropped entirely (0x486b90 `:116567` drops `local_60 <= 0`). FirePlasma r=92 (`d3d-mode.md:154`, not annotated) would become 80; MakePlasmaNuke r=200 (`d3d-mode.md:155`, "200") would become 192; r=500 -> 496.
- Internal inconsistency in the spec itself: `:180` annotates 500 as "(=496)" but `:142-180` leaves 200 (MakePlasmaNuke, r=200), 92 (FirePlasma), and MakeExplosion's 20+20*size+rand(40) unquantised.
- If the port receives radii from the network layer (multiple of 16) the mask is harmless, but for the local/script path it is wrong.

### F2. LOW - Script table: Glow row says "both", but Glow is 3D-only
Spec: `d3d-mode.md:182` last column "both" (header `:138` defines both = script clears 0x100000).
Right statement: Glow sets flags directly and leaves 0x100000 set.
- Glow disassembly (`SCRIPTS.RPC`, all.dis:84632-84643): `PSHID 0x47320031; PSHID 0x20000; BOR; EXLE 00; DPMI 47` -> flags = 0x47320031 | 0x20000 = 0x47320031 (0x20000 already present). `0x47320031 & 0x100000 == 0x100000`. No `BAND 0xffefffff` / clear of 0x100000 anywhere in Glow.
- 0x486b90 SW branch skips flag 0x100000 (`tnp_decompiled.c:116545-116547`), so SW never shows the Glow light. Table column should be "3D", not "both".
- (Unrelated observation, not a finding: the constant lacks 0x80000000; whether the script field write preserves that engine bit is unverified.)

### F3. LOW - Missing active-flag condition (0x80000000) in 2.4 and 9.3
Spec: `d3d-mode.md:119-124` and `:471-472` say lights are actors with flag 0x20000.
Right statement: 0x486b90 requires `(flags & 0x80000000) && (flags & 0x20000)` (`tnp_decompiled.c:116543-116544`); only then is the radius tested and a slot consumed. An actor with flags 0x00020000 and no sign bit is skipped and does not count toward the 16. Also `local_5c` (the 16 counter) increments only after the radius>0 / number!=0 test and the light's box overlapping the map grid (`:116567`, `:116588-116601`, `:116655-116657`).

### F4. LOW - Sprite mask membership uses the flickered R, not the plain radius
Spec: `d3d-mode.md:272` "each moving light in its mask, with the plain radius r (no 1.5, no flicker)".
Right statement: the per-sprite distance test in 0x48e520 does use the raw actor radius (`tnp_decompiled.c:120557-120564`, and note it is truncated to int before squaring: `local_e20 = (float)((int)fVar15 * (int)fVar15)` at `:120561`). But bit membership in `param_7` is set in 0x486b90 by testing distance <= `local_60` (the flickered `1.5*r + n`): `tnp_decompiled.c:116642-116648`. Effective condition is dist <= R_flicker AND dist^2 < ((int)r)^2, so for negative flicker R_flicker can be below plain r and sprites flicker out.
- Concrete input: r=60, n=-32 -> R_flicker=58. A sprite at distance 59 passes the plain r test (59<60) at `:120562-120563` but has no mask bit (`:116647` 59<=58 false), so it is unlit; result changes with the per-picture random n.
- Corner path uses float R^2 (`:116565`, consumed at `:120095`); sprite path uses int-truncated r^2. Fractional radius (never produced by scripts, but possible) would differ.

### F5. LOW / UNVERIFIED - Ambient 32, glow +150/+50, 205 and pulsing grey are not visible in the supplied decompiled code
Spec: `d3d-mode.md:104,109-110` (max(c,32) = vp_ambientlight), `:260-261` (205), `:271` (glow +150/+50), `:262` (pulsing grey), `:274` (sprite max(32)).
What was verifiable:
- Clamp to 0..255 after round, before gamma is visible in both 0x48db90 (`:120173`, `:120182`, `:120191`) and 0x48e520 (`:120597`, `:120606`, plus green/blue calls `:120612-120625`); gamma table `DAT_006b6240` lookup is visible.
- `DAT_006b61d0` default 32 is set in the init function FUN_00483c10 (`tnp_decompiled.c:114918`, inside 0x483c10..0x48447c so "set 0x4842c6" is plausible) and vp_ambientlight sets/clamps 0..255 (`:115579-115588`).
Not visible: 0x48db90 and 0x48e520 never reference DAT_006b61d0 in the recovered C; no max-with-32 appears. The decompiler also dropped all x87 float expressions in these functions (e.g., the inputs to FUN_0043e510 are not shown at all). Therefore the 32 lower bound, the 205 constant, and the glow constants cannot be confirmed from this listing. Section 8.1 measurements do corroborate a 32 lower bound ("no lower bound of 32: 6.4 against 0.4") and a +50 glow when lit. The "+150 when unlit" case has no measurement in 8.1 and no code reference in the recovered 0x48e520 (param_8 = flags&0x400000 is passed at `:122113` but never referenced in the recovered body `:120355-120721`).
Pulsing (unverified/possible contradiction): 3D caller computes `round(sin(...))` in {-1,0,1} and passes it as param_9 (`:122086-122094`); 0x48e520 lights the sprite when param_9 == 0 and skips lighting when param_9 != 0 (`:120493`). That means "no light" cannot hold for the whole pulse, and the continuous 100+64*sin formula cannot be confirmed from 0x48e520; 0x4913ab is not in the supplied decompiled file (function area between 0x490795 and 0x4919e0 is absent). Mark as unverified, not a demonstrated error.

### F6. LOW - Section 9 hardcodes 32 instead of the ambient variable
Spec: `d3d-mode.md:109` says 32 is vp_ambientlight (default, settable/clamped 0..255 via 0x4852d0, `tnp_decompiled.c:115579-115588`), but `:473` says `clamp(L, 32, 255)`. If the GPU renderer honours the console/script variable, the lower bound must be `vp_ambientlight` (32 by default), not a literal.

## Checked and found right

- Dimmer colours and place in sum (0x48db90): corner colours read as bytes 0,1,2 = R,G,B (`tnp_decompiled.c:120073-120082`); moving-light additions add `number>>24` to the same channel as byte 0, `>>16` to byte 1, `>>8` to byte 2 (`:120110-120116` with `node` bytes in `:120105-120109`), confirming R<<24|G<<16|B<<8|intensity; dimmers are added after moving lights, before round/clamp/gamma, each dimmer entry adding `dimmer_corner_rgb[j] * *(float*)(dimmer+0x28)` for all corners j (`:120131-120156`). Base is 175,175,175 (0x432f0000) when the face has no corner-colour pointer (`:120051-120067`).
- 0x48db90 alpha: 150 for flag 2, 100 for flag 4, else 255 (`:119986-120046`). Colour mask `DAT_006bc4a8` applied at the end (`:120300`).
- Loader contrast stretch: histogram over all faces' corner colours (`:124206`), max bin zeroed / replaced with second largest, prefix sum, *255/(sum+1) (`:124508-124535`), applied per channel only to corner-colour blocks (+0x2c, `:124555-124575`); dimmer colours untouched. Matches 2.2 and §9.1's "keep dimColors unchanged".
- 0x486b90 flags: SW skips 0x100000 (`:116546`), 3D uses it; radius 1.5*r + n with n in -32..31 when 1.5r<=150 else -128..127 (`:116553-116564`); random source is MSVC rand 0..32767 (`FUN_004aed40`, `:150964-150974`); radius <=0 or number==0 dropped (`:116567`); white fill when upper 24 bits of number are 0 (`:116550-116552`, preserves low intensity byte); light number format R<<24|G<<16|B<<8|intensity also confirmed by 0x45c200 (`:82720-82732`, writes actor+0x150 and flags |= 0x120000). Low byte not used in 3D colour (`:120110-120116`, sprite `:120565-120570`).
- At most 16 lights, slot order: scans actors 0..0x1ff in order and returns after 16 accepted (`:116541-116668`); mask bit 1<<slot is 16-bit (`:120089`, `:116601`), per-frame stamp check `face+0x78 == DAT_006bc5d0` (`:120089`), stamp set `:116629`; `DAT_006bc5d0` incremented once per frame in FUN_00486670 (`:116308`) before 0x486b90 is called (`:116377`). So flicker is per picture.
- Faces in grid: 0x496ad0 called from ParseVBMFile (0x493f00) at `:125067` over BSP-node-referenced face indices (`DAT_006919a4`, derived from BSP node face counts `:124593-124654`), not all faces; consistent with "BSP only / not brushes" (I did not trace the runtime creation of movable brush face copies, so the exact brush case is inferred rather than directly observed).
- 0x48e520 sprite path: shadow param_5==1 zeroes RGB and sets alpha 150, skips gamma (`:120487-120492`, one-colour pack `:120632`); flags 0x200 -> alpha 150, 0x1000 -> alpha 100 (`:120579-120584`); lighting block is gated by `param_3==0 && param_4==0` (`:120494-120495`) so both fixed-flag paths skip lighting; pulsing path alpha 255 (`:120587-120588`); plain sprite uses quad centre q (midpoint of corners, `:120497-120501`), face from 0x483ac0 (caller `:122104-122106`, face fields +0x24 corners, +0x28 positions, +0x2c colours, +0x68/0x6c/0x70 dimmers at `:120502-120548`), and the `d2<1 -> use that corner` special case is visible (`:120519-120532`). Weighted average itself is in the stripped x87 math (not directly readable; structure and 8.1 ratios consistent). One colour per sprite confirmed (`local_e30` copied to all vertices `:120632-120660`), gamma + clamp 0..255 + colour mask (`:120590-120635`). Moving lights use mask bits, raw actor radius, d2 < r^2, and extract R>>24, G>>16, B>>8 (`:120551-120576`).
- 0x483ac0 is the floor/face lookup helper called with actor position and a height output (`:114675-114730`; decompiler shows void return though callers use the return as the face pointer, a known decompiler typing loss).
- Script table spot checks (all match colour/intensity/radius and the "both" rule where stated):
  - MakeExplosion (`SCRIPTS.RPC` 0x16fd1-0x16fe4, 0x16ff7-0x17003): i=20+20*arg+rand(40), R,G,B=200,120,40, r=same rule, clears 0x100000 (BAND 0xffefffff on field 0x47) -> both. Spec row correct.
  - FireRocket (0x020884-0x02089e): i=128, RGB=200,100,0, r=64, clears 0x100000 -> both. Correct.
  - a_TempFlame (0x017a44-0x017a56): i=100, RGB=200,140,40, r=80, no clear -> 3D. Correct.
  - w_gauss_spark (0x01fd4f-0x01fd5f): i=100, RGB=0,50,200, r=64, no clear -> 3D. Correct.
  - i_energyshield_in_use (0x01db46-0x01db60): i=250, RGB=0,0,250, r=96, clears 0x100000 -> both. Correct.
  - MakePlasmaNuke (0x021a0c-0x021a2b): i=250, RGB=200,100,50, r=200, clears 0x100000 -> both. Correct (note r=200, not 192).
  - FireTachyonShot (0x020d98-0x020db7): i=250, RGB=150,150,200, r=128, clears 0x100000 -> both. Correct.
  - NuclearRodAI (0x037934-0x037953): i=200, RGB=200,150,150, r=500, clears 0x100000 -> both. Colours/intensity/raw r correct; annotation "(=496)" wrong (F1).
  - Glow (`Glow` 0x34ba7-0x34bc3): sets field 0x47 flags = 0x47320031|0x20000, radius field 0x53, number field 0x54 = intensity. 0x486b90 test/white-fill confirms white in 3D for number with zero upper 24 bits. Row's "both" is wrong (F2).
- Section 9 agreement: points 1, 2, 4 (modulo hardcoded 32, F6), 8 agree with the checked code; point 3 agrees on the sum form, both light kinds, 16 limit/slot order, colour/white rule and brush exclusion, except `r = radius & 0xff0` (F1) and the missing active-sign-bit condition (F3). Point 8 (one colour, shadow black 150) confirmed.

## Resolution (coordinator, after the audit)

By the drafter of the note (Claude Opus 5.6), 2026-12-23, with the disassembly and the running original. Not yet verified by a second model.

| Finding | Result | Evidence |
|---|---|---|
| F1, radius cut to 16 | **Not upheld.** The cut applies in the local game too | Line 107479 writes the server's own record of what a client has (third argument of 0x47abb0), not the actor that is drawn. The drawer reads the client's actor (0x5253cc), filled from the message by 0x41b8d0. Measured in a single-player level, server radius → client radius: 10 → 0, 20 → 16, 92 → 80, 100 → 96, 200 → 192, 500 → 496; the lights' R followed (100: 112..175). The script table now says that it holds the scripts' numbers |
| F2, Glow | Upheld: 3D only | 0x47320031 holds 0x100000; no clearing in `Glow` |
| F3, flag 0x80000000 | Upheld, added, with the other conditions for a place among the 16 | 0x486bb0, 0x486cac |
| F4, sprite mask | Upheld: distance <= flickering R and d2 < r*r | 0x486b90 end, 0x48eba0 |
| F5, 32, 205, +150/+50, pulse not visible | They are in the machine code; the decompiler drops them | 0x48deda (`fild 0x6b61d0`, compare, take the larger), same at 0x48ec41; 205 at 0x4e53c8; +50 and +150 at 0x4e53d4 and 0x4e53d8, used 0x48eae6 to 0x48eb0e; pulse 0x4913ab: `100 + 64*sin(...)`, rounded after the product, so not -1..1. Measured: pulse 0.23 to 0.80 against 0.24 to 0.81; blended sprites with 205 off by 1 to 3 |
| F6, 32 is a variable | Upheld | `vp_ambientlight 100`: off 0.55 with 100, 2.4 with 32 |
