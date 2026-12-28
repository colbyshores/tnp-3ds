# Project instructions — Take No Prisoners RE

## Adversarial verifier policy (standing)

**Every major work step must be adversarially verified after it lands — not batched up.** A
"major work step" is any of: a subsystem/slice implementation, a coordinator decision, a name/ledger
apply, a type/struct ruling, or a claim that changes measured behaviour. Do not build the next step
on top of unverified work.

**Verifier model (mandatory, in order):**

1. `litellm/deepseek-v4.1-flash` (`variant: "high"`) — the standard adversarial verifier for every
   major step. Assume it will catch things the drafter missed; make its scope small and adversarial,
   and require it to WRITE its audit file (verify the file exists — an empty return is not a pass).
2. `litellm/minimax-m3.1-flash-nvidia` — **escalation**, used when deepseek fails/times out, returns
   no usable result, or the work is high-stakes enough to warrant a second independent pass.

State in the audit-file header which model actually reviewed it. Do not claim a result was
"validated by a stronger model" — the verifier is a different model from the drafter, which buys
independence, not superiority.

**Drafters (builder agents):** use up to **three `litellm/qwen` agents** (`variant: "high"`) in
parallel as draft agents, in disjoint file scopes. Every qwen-drafted output is then adversarially
verified per the rule above before it is trusted or built upon.

## Standing constraints

- Never write to `/mnt/nas/Vaults`.
- Never mutate a Ghidra workspace concurrently. Verifiers are read-only; only the coordinator applies
  names, and only serially, after snapshotting `~/tools/ws/tnp_analysis`.
- Verifiers create exactly one file (`research/notes/verification/<subject>.md`) and edit nothing else.
- Name ledger must stay a clean bijection. Validate all three rules before applying:
  address→many-names, name→many-addresses, and duplicate `(addr,name)` pairs.
  Script: `/tmp/kilo/validate_names.py` (recreate from `research/notes/names/DEDUP.md` if missing).

## 3DS build and release policy (standing)

- **Default to the complete ("fat") CIA.** Build and ship `make -C src/pal/n3ds cia` (`src/pal/n3ds/build/tnp.cia`), which embeds all game
  content in the romfs. Do not build or publish the program-only `public` CIA unless the user explicitly asks for it.
- Every 3DS CIA build includes the current custom banner from `assets/banner/banner.bnr` (currently the shotgun blast banner built by
  `tools/banner/`); verify the built CIA carries that banner and publisher `killprocess` before uploading.
- Pushing to production means publishing that fat CIA: upload it to the `tnp-3ds` archive.org item as `tnp.cia` (`tools/release.sh`)
  and keep `version` metadata in step with `src/pal/n3ds/VERSION`.

## Pre-apply gate (mechanical — do not skip because the work "looks fine")

These four checks exist because coordinator work that no audit had touched still shipped a backwards name
assignment and six phantom rows. Each one is cheap and none of them depend on judgement:

1. **Naming evidence:** before assigning a name, record the caller count and the anchor — a registration
   site (`PC_RegisterPrim`, `CON_AddCommand`), an embedded string, or a unique xref. **Never** infer identity
   from a function's signature shape. A `byte *` parameter does not mean "pcode native"; dead code can carry
   any signature.
2. **Grade tier:** every `V` row must state which tier of the `DEDUP.md` bar it rests on. An unstated tier is
   how two incompatible standards coexisted (`SC_GetFloat` `V` / `SC_ExpectFloat` `G` on one literal).
3. **Ledger ↔ export reconciliation:** after applying, diff the ledger against `functions.csv`. Every live
   address must be either an applied function or an explicitly disclosed label. Report both counts; never
   describe "N addresses" as "N functions".
4. **Arithmetic:** generate totals from the CSVs. Record superseded/duplicate rows as their own term — a
   duplicate row collapsing is not a demotion (`360 − 1 duplicate − 7 + 2 = 354`, not `360 − 7 + 2`).
