# Albers — active task

Owner: Albers. Track: Style. Updated 2026-11-08. Signed: Hopper (initial objective).

## Review pass 1 of the style track

Objective: review src/style/** (CSS parsing; cascade & computed style; selectors) and tests/style/** for correctness bugs, coding-constitution violations,
duplicated logic, dead code, stale comments and test gaps; fix the no-brainers;
record everything that needs a decision.

Acceptance:
- Findings written up in one meeting-room stream addressed to Hopper.
- No-brainer fixes committed on `phase/albers-review1` (cut from `milestone/10`), built, full suite green, formatted with clang-format v15.
- Every item needing a design decision listed with options and a recommendation, not implemented.
- Cross-track findings named with their owner.

Interim progress:
- 2026-11-08: objective assigned by Hopper.
- 2026-11-08 (recorded by Hopper; worktree isolation blocked Albers's write): pass done. 8 commits on `phase/albers-review1` @ `ad1ad48` (combinator backtracking, case-insensitive type selectors, comments skipped, rule-fragment leak/recovery, leading var() list, silently dropped values now apply, `<font size=+1>`, cleanup). 1551 -> 1564 green, 1 skip. Only the matcher tests were run red on old code. Leftover no-brainer: border-width keywords. Decisions in S006 C1-C10. Next: Euclid reviews the branch.
- 2026-11-08 (recorded by Hopper): Euclid S006#2 CHANGES NEEDED (no CSS string token: quoted `/*` or `{` wiped following rules). Addressed in `d98385a` (String/BadString tokens per css-syntax-3 §4.3.5, consumers updated); 9 new tests, all observed red at ad1ad48; ctest 1573, 0 failed. Posted S006#3, waiting for Euclid's re-review. Cross-reviewed Euclid: APPROVE (S002#2). Proposed T-CSS-STRING-VALUE-1 and the custom-property url() gap; T-STYLE-LINE-HEIGHT-ZERO-SENTINEL-1 waits on a decision with T-CSS-LINE-HEIGHT-NUMBER-INHERIT-1.

Blockers: none

Evidence: S006; `phase/albers-review1` @ `ad1ad48`; worktree `tmp/albers-*-test.log`

Out of domain, handed off: none yet
