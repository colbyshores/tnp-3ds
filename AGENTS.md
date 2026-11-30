# Project instructions — Take No Prisoners RE

## Adversarial verifier policy (standing)

Every subsystem note and every coordinator decision that has not yet had an independent pass must be
reviewed by an adversarial verifier subagent, not by the agent that drafted it.

**Verifier model preference, in order:**

1. `litellm/glm-5.3-flash-nvidia` — preferred. Free endpoint, so it may time out or fail to respond.
2. `litellm/deepseek-v4.1-flash` — fallback, used when (1) times out, errors, or returns no usable result.

Use `variant: "high"` unless there is a specific reason not to. When dispatching a verifier, state which
model actually produced the result; if (1) failed and (2) was used, say so in the audit file header so the
evidence chain is honest about who reviewed what.

Do not claim a result was "validated by a stronger model". The verifier is a different model from the
drafter, which buys independence, not superiority.

## Standing constraints

- Never write to `/mnt/nas/Vaults`.
- Never mutate a Ghidra workspace concurrently. Verifiers are read-only; only the coordinator applies
  names, and only serially, after snapshotting `~/tools/ws/tnp_analysis`.
- Verifiers create exactly one file (`research/notes/verification/<subject>.md`) and edit nothing else.
- Name ledger must stay a clean bijection. Validate all three rules before applying:
  address→many-names, name→many-addresses, and duplicate `(addr,name)` pairs.
  Script: `/tmp/kilo/validate_names.py` (recreate from `research/notes/names/DEDUP.md` if missing).
