# Verification: rounded-hull `clip_face` strict-tangent change

Model: deepseek-v4.1-flash
Scope: the one-line `else { strict = 1; }` in `clip_face` (src/engine/world/world_collide.c:354-356)
and the PD-WC4 note (same file, header comment ~line 239 and post-0x467c20 comment). Other
hunks in evidence/wc_turn.diff (TurnOffset/push_offset) were read for context only and are
not reviewed here.
Method: read the port (src/engine/world/world_collide.c), evidence/wc_turn.diff,
evidence/tnp_decompiled.c sections 0x466cd0 (91781-91922), 0x4656d0 (91062-91180),
0x465f40 (91380-91780), 0x467c20 (92636-92860), 0x43e820 (52730), 0x45e640 (86515);
cross-checked callers at 86938-86960, 87044-87060, 87147-87160, 92300-92320.
No build/run was performed (read-only task); all behaviour below is from code reading.

## Q1. Which comparison decides "no nearest point", and does the port match in every branch?

Original `FUN_00466cd0` (rounded, 0x466cd0):

- Side-plane loop: `if (local_1c < local_20) return 0;` (line 91829) — **strict `<`**
  (`local_1c` = limit, `local_20` = t).
- No nearest point (`iVar5 = FUN_00465f40(...); if (iVar5 == 0)`, 91836-91843):
  ```
  *param_7 = local_20;
  if (ABS(local_20) <= ABS(param_6)) return 1;   // 91839: <= (LESS-OR-EQUAL)
  return 0;
  ```
  It ignores `param_9` (strict) completely; values are `|t|` vs `|limit|`.
  So a rounded hull with no nearest point **accepts equality** `|t| == |limit|` and rejects
  only strictly-farther `|limit| < |t|`.
- Nearest point exists (91844-91884):
  - `|vd| < 1e-6`: `if (-1e-6 < dot+w) return 0;` (91870-91872), strict.
  - `vd <= 0`: `if (local_20 - 0.001 < fVar3) { clip_take }` (91850), strict `<`.
  - `vd > 0`: `if (local_1c < 0.001) return 0; if (local_1c < param_6) ...` (strict `<`).
  - `LAB_00466fa2`: `if (local_1c < local_20) return 0;` (signed, strict `<`);
    then `*param_7 = local_20;`
  - `if (param_9 != 0 && ABS(local_1c) < ABS(local_20)) return 0;` (strict `<` on magnitudes).

Port `clip_face` (world_collide.c:315-358):

| Branch | Original 0x466cd0 | Port before change | Port after change |
|---|---|---|---|
| per-plane | `local_1c < local_20` strict `>` update / reject | `clip_plane` 175/184: `t > k->t`, `!(limit < t)` strict | same (unchanged) |
| rounded, no nearest | `ABS(t) <= ABS(limit)` (91839) | final line, `strict` from caller: `!(|limit|<|t|)` only if strict; with strict=0 returned 1 always | `strict = 1` at 355; final line = `!(|limit|<|t|)` ≡ `|t|<=|limit|` — **matches** |
| rounded, nearest exists, `|vd|<1e-6` | `-1e-6 < t0` reject (91871) | 337-339 `t > -1e-6` reject | same |
| rounded, nearest, `vd<=0` | `t > old_t - 0.001` take (91850) | 343 `t > k->t - 0.001` take | same |
| rounded, nearest, `vd>0` | `t < 0.001` reject; min limit (91875-91879) | 346-349 same | same |
| rounded, nearest, signed | `limit < t` reject, irrespective of param_9 | 352 `k->limit < k->t` reject (inside `if`) | same; correctly **not** applied in the `else`/no-nearest branch |
| rounded, nearest, strict abs | only if `param_9 != 0`: `ABS(limit) < ABS(t)` reject | 357 `!strict \|\| !(|limit|<|t|)` | same |
| non-rounded (`round==0`) | `FUN_004656d0` end (91166): `if (ABS(param_4) < ABS(t)) return 0; return 1;` (always strict `<` on |limit|<|t|) | else fell through with caller `strict` | else sets `strict=1`, same as original; currently no caller passes round=0,strict=0 anyway |

Conclusion Q1: the original uses **less-or-equal** in the no-nearest branch, and the port now
does the same (`!(|limit|<|t|)` is the same acceptance set on finite values) in every branch
the port has. The signed `limit<t` check correctly remains inside the nearest-point branch,
so a no-nearest case with opposite-signed limit/t is accepted exactly as original 91839 does.
Checked right (file:line): world_collide.c:334-357 vs tnp_decompiled.c:91836-91884,
91166-91171. No branch mismatch found (NaN caveat in F4).

## Q2. Which inputs give another result than before?

The change is only observable when ALL of these hold:
1. `strict == 0` on entry, AND the `else` is taken.
2. `strict == 0` is possible at only one call site: world_collide.c:1995 `brush_meets`,
   `strict = !player`, `round = player`, `player = Entity_HasFlag(e, WC_F_PLAYER)` (1976).
   The other caller (452) passes literal `1`. So `strict==0` ⇒ actor is WC_F_PLAYER
   ⇒ `round==1`.
3. `nearest_plane(k,f,nf,wf,n,&w)` returns 0 (round!=0 path), and `|limit| < |t|`.

Concretely: a player (`WC_F_PLAYER`) actor tested by `brush_meets` against a brush face where
`nearest_plane` fails (e.g. non-convex/degenerate face outline: `outline_point` returns 0) and
the entry distance `t` is strictly farther than the sweep `limit`, or a negative limit with
`|t| > |limit|`.
- Old: 357 `!strict` short-circuits ⇒ returned 1 (hit).
- New: returns 0 (miss).
This is the only changed input class. Relative to the original it is a **fix**: original
91839 returns 0 for the same `|t| > |limit|`. Relative to the pre-change port, a player that
used to be noted/pushed by a brush can now be missed in that strict=0/no-nearest case.

Specific asked-for inputs:
- Equal distances to two faces / equality `|t| == |limit|`: `|limit| < |t|` is false, so new
  returns 1, same as old strict=0 (which returned 1) and same as original `<=`. **No change.**
- Start in contact / distance 0 (t == 0): `|limit| < 0` is false, new returns 1; old returned 1;
  original `0 <= |limit|` returns 1 (for finite limit). **No change.** In the nearest branch
  t==0 follows 343/352 identically old/new.
- Negative limit (`limit < 0`, e.g. after a prior face set h->dist = k->t < 0 in brush_meets
  1995-1997): new rejects when `|limit| < |t|` (e.g. limit=-1, t=2 ⇒ |−1|=1 < 2 ⇒ miss);
  old (strict=0) returned 1. **Changed**; new matches original 91839's abs comparison.
  Note the signed check is not applied in the no-nearest branch (matching original): limit=-1,
  t=0.5 is accepted by both original and new port.
- Can an actor now pass through a face or get stuck where the original does not? For finite
  inputs, no: the new predicate is exactly the original's 91839 predicate, and the rest of
  the function is untouched. The only path where the port can differ from the original is a
  pre-existing `nearest_plane`/`outline_point` mismatch (port returns 0 where original
  0x465f40 returns 1); that is out of this diff's scope and **unverified** (F5). For the
  movement paths (`test_near_face`, 452) strict was already 1, so no input changes there at
  all. Return values only shrink from 1→0 in brush_meets; `brush_meets` never adds blocking
  from a 0, so the change cannot create a new "stuck"; it can only drop a push/notification
  (the old false positive), which original also drops.

## Q3. Is `strict` set or read on a path where it was not set before, or left over?

`strict` is a by-value function parameter of `clip_face` (315-316). It is not a field of
`Clip` (144-149) or `Hull` (418), not static, and there are only two call sites (452 and
1995), both passing an explicit expression. Therefore:
- Nothing carries `strict` from one face to the next; every call re-derives it. No
  "left over from an earlier face" path exists.
- The new assignment (355) executes in the `else` for both `round==0` and
  `round!=0 && nearest_plane()==0`. For all current callers the only time it changes the
  value is call 1995 with `player==1` (strict 0→1). At 452 strict is already the literal 1;
  at 1995 with player==0, round==0 and strict==1 already.
- Read paths: line 357 reads `strict` after either the caller value (nearest branch) or the
  new assignment (else). No uninitialized read introduced. Setting `strict=1` (never 0) on
  the `round==0` else-path is harmless and actually matches 0x4656d0's always-strict end
  check.

## Q4. PD-WC4 claim (original loop never ends) and safety of skipping in the port

Claim: "Retail never gets past him (0x467c20, line 92780: its loop goes on with the same
actor)."

Verified as stated. In `FUN_00467c20` the actor walk is
`LAB_0046881a` → `joined_r0x0046882c` (92778-92779) → `if (iVar4 == 0) goto ...`;
`FUN_0043e820(iVar4+0x68, local_348+1, &local_448)` (92786) computes
`actor_origin - mover_origin`; `fVar17 = FUN_0043e6e0(&local_448)` (92787) is its length;
the zero test is `if (fVar17 < 1e-06)` at **92788** (line 92780 in the note is just the first
statement inside the `do` body). That branch posts a message via `FUN_0045e640` (92794),
restores locals and executes `goto joined_r0x0046882c` at **92813**, re-entering the same
`do` body with the **same `iVar4`** and **without** the `iVar4 = *(int *)(iVar4 + 0x1a8);`
advance that is only at the bottom of the loop (outside the branch). `FUN_0045e640` (86515
ff.) only pops a 256-slot message block and links it at `param_1+0x154`; it does not change
the actor's flags/spawner/pointer, and the loop condition (92782-92785) depends only on
unchanged fields/functions. Hence the same actor is retested forever. Claim is right.

Is skipping safe in the port? Port condition at 2183-2191: only actors passing `in_brush_way`
are considered, `d = actor_origin - m.origin`, `l = len3(d)`, `if (l < 1e-6f) continue;`.
`m.origin` is the brush entity origin (WorldCollide_Begin 1806), which is the same value
original uses as `local_348+1` (copy of the move's origin at +4). So the skip set matches
the original's hanging set (modulo the float vs float10 threshold at exactly ~1e-6 and the
`in_brush_way` filter).
- It prevents an unbounded loop and cannot cause a hang or state corruption.
- The pivot point itself has zero rotational displacement, so not shoving a point actor is
  geometrically defensible; no original terminating behavior exists to match.
- Caveat (F3): an actor with finite radius whose origin is exactly at the pivot is skipped
  before `brush_meets`, so the port neither pushes it nor reports contact (no 0x11/0x14, no
  hit record), while original's zero branch at 92789-92795 at least builds a contact struct
  (`local_398._0_1_=1`, type 2, `FUN_0045e640`) before hanging. Port therefore lets a
  turning brush ignore an actor centered on its hinge even though its swept body may pass
  through that actor's volume. Only reachable on inputs where original never terminates;
  severity low, and "correct" intent is unverified.

## Findings

F1 (LOW, documentation): world_collide.c:355 comment `/* no nearest point: 0x466cd0, line
91850 */` cites the wrong line. The no-nearest branch is tnp_decompiled.c:91837-91842
(`if (iVar5 == 0) ... ABS(local_20) <= ABS(param_6)`); line 91850 is
`if (local_20 - 0.001 < fVar3)` inside the nearest-point branch. Failing input: an auditor
opening line 91850 to check the `<=` sees an unrelated threshold. Evidence: tnp_decompiled.c
91836-91852. Logic itself is correct.

F2 (LOW, documentation): PD-WC4 note (world_collide.c comment near 1910; also line ~239)
cites "0x467c20, line 92780". Line 92780 is `local_430 = iVar14;` inside the loop; the
zero-distance test is 92788 and the re-entry that skips the advance is `goto
joined_r0x0046882c` at 92813 (label 92778). Failing input: auditing the claim at the cited
line does not show the goto. Claim verified anyway from 92778-92814.

F3 (LOW, unverified design caveat): skipping at world_collide.c:2190-2191 drops contact
reporting for an actor at the brush origin, whereas original 92789-92795 records a contact
before looping forever. Input: turning brush, actor origin == brush origin (within 1e-6),
actor radius > 0. Original hangs, so there is no terminating original result to regress
against; but the port's brush completes its turn with `frac` unreduced and no message.
Evidence: world_collide.c:2183-2200 vs tnp_decompiled.c:92782-92813. Marked caveat, not a
proven bug.

F4 (LOW, unverified reachability): NaN asymmetry. Original 91839 (`ABS(t) <= ABS(limit)`)
is false for NaN ⇒ returns 0; port 357 `!(fabs(limit) < fabs(t))` is true for NaN ⇒ returns
1. Pre-existing for strict=1 paths; now also applies to the previously always-1 strict=0
player/brush path. Only if `k->t` or limit becomes NaN (e.g. NaN entity origin/face vertex).
Evidence: world_collide.c:357, 1995; tnp_decompiled.c:91839. Not shown reachable.

F5 (INFO, unverified, out of scope): the change's effect depends on port `nearest_plane`
(274-299) returning 0 exactly when original `FUN_00465f40` (91380-91779) returns 0. The
port comment itself says `outline_point` (220-270) is "simply the nearest point" only on
convex faces; for concave/degenerate faces a pre-existing 0/1 mismatch would now turn into a
player brush-sweep miss (where original with param_9=0 might accept). Not attributed to this
diff; evidence tnp_decompiled.c:91574-91760 vs world_collide.c:220-299. No test covers it
(selftest change at tests/world_collide_selftest.c:1471-1515 tests turn physics, not
clip_face/no-nearest).

## Checked and found right

- no-nearest comparison: original `<=` (91839) vs new port `!(|limit|<|t|)` with strict=1
  (world_collide.c:354-357) — identical on finite values; equality accepted, only strict
  `|limit|<|t|` rejected.
- nearest branch comparisons all match: |vd|<1e-6 reject (91871 vs 337-339); 0.001 take
  threshold (91850 vs 343); t<0.001 reject / min limit (91875-91879 vs 346-349); signed
  `limit<t` reject (LAB 91866 vs 352) — strict `<` in both.
- signed check is correctly inside the nearest branch only, so no-nearest opposite-sign
  cases (limit=-1,t=0.5) are accepted by both original and new port.
- per-side-plane comparison strict in both: clip_plane 175/184 vs 91805-91829.
- round=0: original 0x4656d0 always rejects `|limit|<|t|` (91166-91171); else branch sets
  strict=1, consistent.
- caller mapping: world_collide.c:452 strict=1 ↔ original 0x466cd0 callers with param_9=1
  (86954, 87053, 87156); world_collide.c:1995 strict=!player ↔ original 92313 param_9=0 for
  WC_F_PLAYER actor and 0x4656d0 for non-rounded.
- strict lifetime: by-value parameter, not in Clip/Hull, both call sites explicit, no
  cross-face leakage (Q3).
- changed-result classes: only strict=0 & else & |limit|<|t|; equality, t=0/contact, and
  nearest-exists cases unchanged; negative-limit change matches original; cannot create new
  blocking/stuck because return only shrinks 1→0 in brush_meets.
- PD-WC4 infinite loop: verified at 92778-92813; FUN_0045e640 does not mutate `iVar4` or
  its filter fields; distance computed is `|actor_origin - mov.origin|` (FUN_0043e820,
  52730-52738), matching port's `len3(at - m.origin)`.

## Resolution (author, after the audit)

| Finding | Result |
|---|---|
| F1, F2 line numbers in two comments | **Fixed**: 91839 and 92813. |
| F3, F4, F5 | No change: the original never ends there (F3); NaN not reachable as far as known (F4); F5 is outside this change. |
