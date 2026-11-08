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
- 2026-11-08 (recorded by Hopper): review1 APPROVED by Gutenberg (S003#2), merged `8f3f0b2`. Cross-reviewed Hermes: APPROVE (S004#3; 25 tests red with fixes removed — the body says 24, the summary says 4 nits, correct is 5). Deferred for Brunel: Tab.cpp:157 `store_from_script` one-word swap + a document.cookie HttpOnly test, after the scheduled-scroll branch lands; AssetPath parent-dir walk (half of T-SEC-LOCAL-ASSET-PROBE-1).
- 2026-11-08 (recorded by Hopper): U1 September WIP on `phase/brunel-scheduled-scroll-repaint` @ `21c1d32`: CHANGES NEEDED (S007#2), Brunel agreed (S007#3); rework onto Gutenberg's `has_unflushed_scroll()` (keep spec order; repaint without dispatch after callbacks), probes become regressions, docs must drop "reviewed by Gutenberg" until true. U2 headless screenshot on `phase/brunel-headless-screenshot` @ `3b4cafb` (5 commits, ctest 1577+1 skip, 27 new tests, end-to-end vs Chrome 157: m10 14.95%, info.cern.ch 7.05%, example.com 100%); in review S009. Follow-up candidate: honour --hide-scrollbars (Gutenberg's interface). Two orphaned `python -m http.server` (PIDs 22296, 27680) from first ref_diff runs left for the user; Brunel's kill was denied.

Blockers: none

Evidence: S003; `phase/brunel-review1` @ `300ec21`; logs in worktree `tmp/brunel-*.log`

Out of domain, handed off: none yet
- 2026-11-08 (recorded by Hopper): headless merged `39240f1`. Wave 3 done, all awaiting Gutenberg: A scroll rework `phase/brunel-scheduled-scroll-repaint-2` @ `8021cb9` on `12a025b` (S007#5; 4 of 6 old tests red without the repaint step, 2 are guards; all 8 red with 21c1d32 order); B T-COOKIE-SCRIPT-HTTPONLY-1 `phase/brunel-cookie-script-httponly` @ `3b6acbc` (S010; narrower-Path script cookie still accepted, flagged); C `--hide-scrollbars` + PaintContext merge + data: exit 4 `phase/brunel-hide-scrollbars` @ `ba963ff` (S011). Still deferred: AssetPath parent-dir walk (half of T-SEC-LOCAL-ASSET-PROBE-1); T-FONT-GLYPH-FALLBACK-1 new.
