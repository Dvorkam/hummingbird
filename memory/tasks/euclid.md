# Euclid — active task

Owner: Euclid. Track: Layout. Updated 2026-11-08. Signed: Hopper (initial objective).

## Review pass 1 of the layout track

Objective: review src/layout/** (formatting contexts; geometry & sizing; layout paint order & diagnostics) and tests/layout/** for correctness bugs, coding-constitution violations,
duplicated logic, dead code, stale comments and test gaps; fix the no-brainers;
record everything that needs a decision.

Acceptance:
- Findings written up in one meeting-room stream addressed to Hopper.
- No-brainer fixes committed on `phase/euclid-review1` (cut from `milestone/10`), built, full suite green, formatted with clang-format v15.
- Every item needing a design decision listed with options and a recommendation, not implemented.
- Cross-track findings named with their owner.

Interim progress:
- 2026-11-08: objective assigned by Hopper.
- 2026-11-08 (recorded by Hopper; worktree isolation blocked Euclid's write): pass done. 9 commits on `phase/euclid-review1` (head `4f372e2`): 7 fixes, 1 refactor, 1 doc. Suite 1551 -> 1567 green, 1 skip (smoke). 13 decisions D1-D13 in S002; D1 inline-block percentage basis is P1. Next: Albers reviews the branch.

Blockers: none

Evidence: S002; `phase/euclid-review1` @ `4f372e2`; logs in worktree `tmp/euclid-*-test*.log`; probes in Hopper's scratchpad `euclid_probe_tests.cpp`

Out of domain, handed off: none yet
