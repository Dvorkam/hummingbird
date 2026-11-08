# Brunel — active task

Owner: Brunel. Track: Shell & platform. Updated 2026-11-08. Signed: Hopper (initial objective).

## Review pass 1 of the shell & platform track

Objective: review src/app, src/engine/tab, src/platform/{graphics,decoders,resources}, src/renderer, remaining src/core and their tests for correctness bugs, coding-constitution violations,
duplicated logic, dead code, stale comments and test gaps; fix the no-brainers;
record everything that needs a decision.

Acceptance:
- Findings written up in one meeting-room stream addressed to Hopper.
- No-brainer fixes committed on `phase/brunel-review1` (cut from `milestone/10`), built, full suite green, formatted with clang-format v15.
- Every item needing a design decision listed with options and a recommendation, not implemented.
- Cross-track findings named with their owner.

Interim progress:
- 2026-11-08: objective assigned by Hopper.
- 2026-11-08 (recorded by Hopper; worktree isolation blocked Brunel's write): pass done. 7 commits `c356cc0..e9bcf06` on `phase/brunel-review1` (5 fixes incl. frozen animated GIFs, 2 dedupes) + Hopper's `300ec21` registering the two new test files. 1550 + 12 app tests green; ASan 1545 green. 12 decisions + cross-track in S003; assessed the main checkout's Tab WIP (low risk, lands as own phase branch). Next: Gutenberg reviews the branch.

Blockers: none

Evidence: S003; `phase/brunel-review1` @ `300ec21`; logs in worktree `tmp/brunel-*.log`

Out of domain, handed off: none yet
