# Gutenberg — active task

Owner: Gutenberg. Track: Document & script. Updated 2026-11-08. Signed: Hopper (initial objective).

## Review pass 1 of the document & script track

Objective: review src/html, src/core/dom, src/engine/document, src/engine/forms, src/engine/script, src/platform/script and their tests for correctness bugs, coding-constitution violations,
duplicated logic, dead code, stale comments and test gaps; fix the no-brainers;
record everything that needs a decision.

Acceptance:
- Findings written up in one meeting-room stream addressed to Hopper.
- No-brainer fixes committed on `phase/gutenberg-review1` (cut from `milestone/10`), built, full suite green, formatted with clang-format v15.
- Every item needing a design decision listed with options and a recommendation, not implemented.
- Cross-track findings named with their owner.

Interim progress:
- 2026-11-08: objective assigned by Hopper.
- 2026-11-08 (recorded by Hopper; worktree isolation blocked Gutenberg's write): pass done. 8 commits on `phase/gutenberg-review1` @ `bc2d851` (14 void elements incl. `<base>` blanking pages, `<` as text, option auto-close, C1 numeric refs, GET form query, QuickJS stack budget vs real thread stack, fetch NUL bytes, missing include). 1551 -> 1558 green, 1 skip. Decisions D1-D14 in S005 (D1 /STACK link option needs Hopper+Brunel). Unacted items for Gutenberg's next pass: S003 display-list reuse by pointer, S003 HB_DEBUG_*=0, S004 fetch method upper-casing. Next: Hermes reviews the branch.
- 2026-11-08 (recorded by Hopper): review1 merged `267a947`. Reviewed Brunel review1: APPROVE (S003#2). Reviewed the September scroll WIP: CHANGES NEEDED (S007#2: the new order delays rAF requested from scroll listeners by a frame, against HTML update-the-rendering; offered `DocumentPipeline::has_unflushed_scroll()`). Authored T-URL-CREDENTIALS-PUSHSTATE-1 on `phase/gutenberg-pushstate-credentials` @ `a013e5c` (S008, Hermes reviewing).
- 2026-11-08 (recorded by Hopper): S008 approved by Hermes, merged `e58593b`. Reviewed headless screenshot: APPROVE (S009#3, fault-injected settle conditions, own headless runs); decided --hide-scrollbars design (setter `set_scroll_indicators_visible`, Brunel may edit the three document files). Authored `has_unflushed_scroll()` on `phase/gutenberg-unflushed-scroll` @ `12a025b` (S007#4; not merged until Brunel's rework uses it). Next: re-review Brunel's three units; T-JS-WINDOW-LOAD-EVENT-1.

Blockers: none

Evidence: S005; `phase/gutenberg-review1` @ `bc2d851`; worktree `tmp/gutenberg-*.log`

Out of domain, handed off: none yet
- 2026-11-08 (recorded by Hopper): reviewed Brunel's wave 3, all APPROVE (S007#6, S010#2, S011#2); `12a025b` merged with the scroll rework. Watch: Brunel's timer-wording follow-up (T-SCROLL-TIMER-EVENT-ORDER-1). Deferred nit: early-exit walk in `diff_scroll_positions` only if a profile shows it. Next for Gutenberg: T-JS-WINDOW-LOAD-EVENT-1.
