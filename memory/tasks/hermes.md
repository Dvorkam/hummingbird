# Hermes — active task

Owner: Hermes. Track: Network & resources. Updated 2026-11-08. Signed: Hopper (initial objective).

## Review pass 1 of the network & resources track

Objective: review src/core/net, Url/UrlEncoding/DataUrl, src/engine/resources, src/platform/net, src/engine/extensions and their tests for correctness bugs, coding-constitution violations,
duplicated logic, dead code, stale comments and test gaps; fix the no-brainers;
record everything that needs a decision.

Acceptance:
- Findings written up in one meeting-room stream addressed to Hopper.
- No-brainer fixes committed on `phase/hermes-review1` (cut from `milestone/10`), built, full suite green, formatted with clang-format v15.
- Every item needing a design decision listed with options and a recommendation, not implemented.
- Cross-track findings named with their owner.

Interim progress:
- 2026-11-08: objective assigned by Hopper.
- 2026-11-08 (recorded by Hopper; worktree isolation blocked Hermes's write): pass done. 11 commits on `phase/hermes-review1` @ `53c88a6` (URL authority/cookie leak, fetch header injection, CORS wildcard, cross-origin Authorization, Secure/HttpOnly cookies, 400-day cap, cache byte total, data: URL escapes, TLS error page XSS, extension path confinement, dedupe). 1570 green, 1 skip; no clean baseline (build started mid-edit); new tests not individually proven red. 1186b0d refuses userinfo URLs: behaviour change flagged by Hopper as a decision for review. Next: Brunel reviews; Brunel needs the one-line Tab.cpp:157 `store_from_script` switch.
- 2026-11-08 (recorded by Hopper): user decision applied — `e302f47` loads credentialed URLs with credentials stripped and never sent; `4a2484f` README behaviour note. Branch head `4a2484f`, 1564/1564; awaiting Brunel's review (S004#2). Cross-reviewed Gutenberg: APPROVE (S005#2). T-URL-CREDENTIALS-1 narrowed: credential half closed, remainder filed as T-NET-SUBRESOURCE-URL-GATE-1.

Blockers: none

Evidence: S004; `phase/hermes-review1` @ `53c88a6`; worktree `tmp/hermes-test3.log`

Out of domain, handed off: none yet
- 2026-11-08 (recorded by Hopper): S008 approved (pushState, merged `e58593b`); OK'd `ResourceStore::in_flight_count` (S009#2). New for Hermes from S010#2: T-COOKIE-HOST-ONLY-IDENTITY-1 (filed in TODOs).
