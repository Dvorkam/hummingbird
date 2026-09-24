# M10 public announcement triage — 2026-09-06

M10 is the first release intended for a wider public announcement. This changes
the August 17 triage criterion: a release needs usable, repeatable named-site
flows and usable browser chrome as well as the layout stories. Phase 3 remains
committed. This document is the current scope decision; older dated decisions
remain as history, not competing instructions.

## Current handoff — 2026-09-24

Reviewed against `milestone/10` at `42f0f30`. **Phase 3 is in progress;
0.10.0 is not at release-candidate signoff.** The September 6 scope still applies.
The [execution checklist](milestone10.md#execution-order-checklist) records story
completion; this document owns release assignments and the evidence needed to ship.

- **Recently landed:** absolute static position (10.1.2), percentage padding and
  margins (10.4.5), definite containing-block heights (10.4.2), and nested-table
  intrinsic memoization (`T-PERF-NESTED-TABLE-MEASUREMENT-1`). The last fix removes
  exponential growth: its recorded depth-nine fixture fell from 49,207 to 263
  layout calls. It does not claim constant cost per box; the remaining polynomial
  cost stays with M13's layout-result caching work.
- **Next recommended unit:** investigate `T-LAYOUT-NONDETERMINISTIC-FLEX-SHRINK-1`
  before extending sizing. It is already an open M10 P1 in `../TODOs.md`, but was
  absent from this release table. One green suite does not settle an intermittent
  wrong-layout report. The suspected probe-cache mechanism remains unproven.
- **Then resume Phase 3:** revalidate 10.4.3's remaining replaced-sizing work,
  followed by flex/grid completion, inline margins/whitespace, the inline-SVG
  investigation and legacy presentational tags. The original 10.4.3 inline
  containing-block plumbing already exists; implement its remaining defects,
  not the August description again.
- **Public-use work is still required:** selectors and generated content,
  scrolling correctness and scrollbar interaction, bounded DOM depth, chrome,
  password masking/paste, measured load responsiveness, and named-flow signoff.
  These are the September 6 commitments below, not new scope from this review.

This is meaningful progress toward the layout proof targets: the recent changes
fix geometry and remove measured pathological work. The release risk is allowing
every newly observed compatibility gap to extend M10. Keep Phase 4 optional and
later-milestone work deferred unless a chosen release flow supplies evidence for
promotion. Run named-flow checks during the remaining implementation as well as
at close-out, so the first full interaction check is not the release attempt.

**Local verification for this review:** `scripts/build.ps1` passed on Windows
Release; `scripts/test.ps1` reported 1,526 passing tests and one skipped GUI smoke
test (1,527 registered, zero failures). Log: `build/m10-readiness-tests.log`
(local build artifact). No live-site certification, ASan run or remote CI check
was performed in this review; this is not release signoff.

## What a named site promises

The announcement names a **flow**, with its limitations beside it. A successful
load, a missing-API count of zero, or a screenshot is insufficient on its own.
The initial proposed matrix is below. No row is certified on the current release
candidate yet; all need a fresh validation record before publication.

| Site | Proposed announcement claim | Required manual proof | Boundary |
|---|---|---|---|
| DuckDuckGo HTML | Search and follow results | Type and paste a query, submit, follow a result, Back, resize | HTML endpoint; no claim about the main JS application |
| Hacker News | Read threads, collapse comments; login/comment/session flow | Front page to thread and Back; collapse/expand; masked password and paste; session restart | Publishing a comment requires explicit user authorization; record the actual identity mode used |
| Wikipedia desktop | Read articles and navigate their contents | Browser_engine and Los_Angeles: header/ToC, anchors, infobox/navbox, images, scrolling, Back/Forward, resize | Reading; editing/login not claimed |
| old.reddit | Browse front page and comment threads | Front page to thread and Back/Forward; nesting, links, scroll and layering | Modern Reddit and login excluded |
| seznam.cz, novinky.cz, lemonde.fr, MDN | Compatibility previews pending validation | Record a concrete URL, readable main content, images, navigation, scrolling, and broken controls | Do not list as supported flows until the corresponding checks pass |

The preview rows are an initial scope assumption, not a decision to abandon
these sites. A preview can become an announced target when its concrete flow is
chosen and the blocking tickets below are promoted explicitly. Never describe a
dead primary control as supported merely because the surrounding page renders.

## Release requirements and backlog ownership

Each row below is a schedulable unit, not one large implementation branch. Existing
ticket scopes remain in `../TODOs.md` where linked by ID; this table owns their
release assignment. Revalidate the implementation before working from an old
ticket. Add demos for visible behavior, fixtures from actual computed styles,
and fault-injection checks for regressions where practical.

| Work | M10 decision and acceptance |
|---|---|
| **10.1.2 `T-CSS-ABS-STATIC-1`** | **Done 2026-09-06.** Static anchors, independent inset axes, margins, flex alignment and the DDG logo regression are recorded in the milestone execution checklist. Keep them green through Phase 3. |
| **Phase 3, 10.4.2/.3/.5, 10.6.1/.2, 10.7.1/.3, 10.8.1** | Keep the August 17 commitment. Revalidate completed portions before coding; don't reimplement inline SVG simply because the investigation checkbox remains open. |
| `T-LAYOUT-NONDETERMINISTIC-FLEX-SHRINK-1` | **Existing M10 P1; next recommended investigation.** Name and fix the mechanism behind the recorded 50px/70px divergence. Retain the ticket's direct regression and 200 consecutive full-suite-run acceptance; isolated CTest cases or one green run do not exercise the reported cross-test context sufficiently. |
| `T-CSS-ATTRIBUTE-SELECTORS-1` | **M11 → M10 P1.** All attribute operators and case flags, specificity, conservative recovery and indexing. Cover `:not([hidden])` and `:has(> input[type=checkbox]:checked)`. The old singular ID `T-CSS-ATTRIBUTE-SELECTOR-1` is an alias, not a second story. |
| `T-CSS-RELATIONAL-SELECTOR-COMPLEX-1` | **New M10 P1.** Extend the existing relational representation/matcher to complex `:has()` arguments and complex arguments of `:not()`; add `:is()`/`:where()` with their actual specificity and list-validity rules. Preserve the nested-`:has()` rejection. Acceptance includes the two logged `.atm-expander-icon + .atm-expander-label` orders; attribute selectors alone cannot fix these. |
| `T-CSS-GENERATED-CONTENT-1` | **Consolidated M10 P1 baseline.** Actual generated boxes, string/empty-string `content`, originating-element inheritance, layout and paint for `::before`/`::after`; Wikipedia's hlist separator is the regression. Counters, quotes and image/`attr()` content remain a separate M12 extension. Never accept the selector while dropping its content. |
| `T-CSS-FLEX-ALIGNMENT-PROPERTIES-1`, `T-LAYOUT-GRID-INTRINSIC-WIDTH-1`, `T-CSS-GRID-AREA-SHORTHAND-1` | Fold into **10.6.1 / 10.6.2**, retaining IDs for their regressions. Named `grid-area` and intrinsic tracks ship with grid completion; flex/grid properties retain their distinct applicability. |
| `T-LAYOUT-REPLACED-CONTENT-MINIMUM-1`, `T-LAYOUT-REPLACED-PERCENT-WIDTH-INDEFINITE-1` | Keep/promote to **M10 P1/P2**, alongside **10.4.3**. An authored image size must not erase its content minimum, and an indefinite percentage must not become a pixel number. |
| `T-STACKING-FLEX-GRID-Z-1` | **M11 → M10 P2**, with flex/grid completion. Layering on the layout modes the release advertises must not require an unnecessary `position:relative`. |
| `T-SCROLL-LATCH-TARGET-1`, `T-SCROLL-OFFSET-RECLAMP-1` | **M11 → M10**. Revalidate first: some rebuild restoration/clamping already exists. Keep a gesture on its actual pane and clamp after definite reflow without clamping during intrinsic probes. |
| Four `T-M10-REVIEW-*` scroll findings | **M10 correctness work**, scopes in `m10_review_p2.md`: viewport X, Document→Window event path, root scrolling-element identity/routing, timer/rAF paint invalidation. Preserve one event per frame and paint/hit-test agreement. |
| `T-SCROLLBAR-INTERACTIVE-1` | **M11 → M10 P2**, completes **10.2.3**. Drag and track-click must work. Decide overlay vs reserved gutter explicitly; if reserved, sizing and hit-testing must share it. Do not keep advertising a draggable scrollbar that is only an indicator. |
| `T-PERF-RELAYOUT-ON-LOAD-1`, `T-PERF-STYLESHEET-REBUILD-STORM-1` | **Keep M10 P1**, with fresh measurement. Image skip and style-apply fixes already landed; August's 16-second example is not today's baseline. Pin pass counts, bound waits for failed stylesheets, preserve dynamic CSS and script ordering. Keep whole-document restyle unless relational invalidation is designed. |
| `T-STACK-DEPTH-LIMIT-1` | **M11 → M10 P1.** Close the known reproducible process crash before inviting more input. Cover parsing, script-created/reparented depth and teardown; a parser-only cap does not bound mutable DOM. A budget failure must leave a valid document and report the limit. |
| `T-CHROME-TEXT-OVERFLOW-1`, `T-NET-IDENTITY-UI-1` | **M11 → M10 P1.** Long URLs/titles stay inside chrome and the caret remains reachable; identity mode is visible and changeable. Keep the existing explicit per-origin policy. Auto-offer heuristics remain M11. |
| **11.1.1 / 11.1.2**, `T-FORM-INPUT-PASTE-1`, `T-FORM-PASSWORD-MASK-1` | **Move to M10 P1**, before an announced login flow. Paste at the caret, mask both paint and caret metrics, submit the original value. Full selection/clipboard and textarea semantics remain M11. |
| `T-M10-PUBLIC-SITE-MATRIX-1` | **New M10 P1 close-out.** Publish exact tested flows and limitations in README/release notes from a release-candidate validation record; include reproducible local fixtures, platform/build/date/viewport, URLs, identity mode, screenshots and log paths. Broken rows remain previews or are omitted. Never silently turn a previously promised flow into a screenshot-only claim. |

## Deliberate later work

| Work | Owner and reason |
|---|---|
| `T-CSS-CONTAINER-QUERIES-1` | **M12 P1**, substantial style/layout dependency design. Pull forward only if a chosen announced flow needs it; do not assume that every wrong sidebar is a container-query defect. |
| `T-CSS-LINE-CLAMP-1` | **M11 P2 / 11.4.2**, consolidated with `T-CSS-WEBKIT-BOX-LINE-CLAMP-1`. If a named news-site flow has overlapping unreadable teasers, this becomes its M10 prerequisite. |
| `T-JS-GET-COMPUTED-STYLE-1`, `T-JS-DOCUMENT-WRITE-1`, `T-DOM-ELEMENT-STYLE-1` | **M12 / M12 / M11**, with a separate M10 diagnosis below. Real styles and parser insertion need proper semantics; callable no-ops are not a compatibility implementation. |
| `T-STYLE-SUPER-CZ-BACKDROP-1`, `T-LAYOUT-SECURELIST-OVERFLOW-1` | **M11**, outside the initial named-site set. Keep captured evidence; promotion requires choosing those flows, not another guessed fixture. |
| `T-LAYOUT-SVG-DESCENDANTS-1` | **M11 P2** internal cleanup, or do at 10.8.1's natural touch point. Nested phantom SVG boxes are distinct from a visible outer icon collapsing. |
| `T-LAYOUT-FLEX-AUTO-MIN-SIZE-COLUMN-1`, `T-LAYOUT-INTRINSIC-PASS-STRETCHES-BLOCKS-1` | **M11**, sizing extension and a separate intrinsic-geometry redesign respectively. Promote a measured named-flow regression if one appears. |
| `T-RENDER-TEXT-RUN-PER-WORD-1` | **M11**, with text shaping/fallback; shared measurement and paint advances matter more than a draw-call count. |
| `T-LAYOUT-MIN-CONTENT-SUBTREE-COST-1`, `T-CSS-SIBLING-INDEX-COST-1`, `T-STYLE-FONT-FAMILY-RESOLUTION-COST-1`, `T-PAINT-ORDER-REBUILD-1`, **10.3.2** | **M14**, performance work after the correctness fixes. Pull forward only against fresh named-flow timing evidence; retaining a display list must not break fixed/sticky/nested scrolling. |
| `T-DIAG-AT-RULE-TALLY-1` | **M12**, immediately before container-query investigation if needed. The exact-selector-source diagnostic below is the current measured blind spot. |
| WOFF2, general font fallback/emoji, full textarea/select/focus/clipboard, CSS shorthand resets, border-style fidelity | **M11** as already owned. Claims must disclose visible limitations; a flow-blocking regression can still promote a bounded slice. |
| Framework APIs, observers, custom elements, modern Reddit login, storage property access, remaining JS long tail | **M12**. Named reading flows do not imply application-shell or account compatibility. |
| Incremental layout, extension hosting/filter-list expansion, media, compositor and process isolation | Keep their existing **M13+** ownership; no speculative subsystem pull-forward for the announcement. |

## Two bounded investigations before named-site signoff

- [ ] **[M10 P2] T-JS-SEZNAM-INLINE-DIAG-1**: capture the two failing inline
  expressions and their surrounding script, preserving source locations; reproduce
  each exception in a fixture and identify which controls depend on that script.
  `log-260906-090237.log:435` records `document.write` missing, followed by a
  `getComputedStyle` report and another TypeError. The latter is already a callable
  stub returning `getPropertyValue`/`getPropertyPriority`/`item`; adjacency does not
  identify the failed call. Acceptance is a named cause and required API semantics,
  not `mutated>0`. If seznam becomes a supported interactive flow, promote its
  measured prerequisites before signoff; otherwise retain an explicit preview.
- [ ] **[M10 P2] T-DIAG-SELECTOR-SOURCE-1**: report original selector source spans,
  not concatenated token lexemes. `source_between` currently loses unsupported
  punctuation: the latest log says `>inputtypecheckbox:checked`. Preserve original
  source ownership through tokenization and escape decoding; assert the complete
  attribute-bearing expression and the complex sibling expression in diagnostics.
  This is tooling needed to build fixtures from reported inputs.

## Reconciliation and execution

- The Wikipedia infobox probe-width defect is **done (2026-08-19)**; fix the stale
  M10 checkbox. The image-arrival relayout story is **partly delivered**, not done:
  skip logic exists, and the new log still records repeated relayouts.
- Collapse duplicate attribute, generated-content and line-clamp tickets. Replace
  the incorrect combined document-write/getComputedStyle ticket with the diagnosis
  and separate real API stories above. `getComputedStyle` belongs with M12's DOM
  compatibility work, not M13 media.
- The old baseline-sweep checkbox is historical: August sweeps exist. Keep a fresh
  **release-candidate matrix** as the outstanding validation task, not a request to
  recreate an early-August baseline.
- The original September 6 next step (triage, then **10.1.2**) is complete.
  Continue from the current handoff above on separate `phase/*` branches, one
  reviewable unit at a time. Use the execution checklist for landed work and
  this table for release ownership.
- A release announcement, release publication, or comment submission is not
  authorized by this planning document. Prepare reviewable artifacts first.

## Release-candidate evidence checklist

Use this alongside the story checklist; completed implementation does not certify
a live flow. Keep the final evidence tied to one candidate commit, and recheck
affected flows if that candidate changes.

- [ ] Committed Phase 3 and public-use requirements above are complete, with
  demos and regression coverage. Any changed scope has an explicit dated decision.
- [ ] Candidate commit, build configuration, platform, date, viewport and identity
  mode are recorded with each named-flow result. Include exact URLs, steps,
  observed results, screenshots and log paths; link local regression fixtures.
  Mark unrun or blocked steps explicitly rather than treating them as passes.
- [ ] Wikipedia and old.reddit proof flows pass. DDG/HN announcement claims match
  fresh evidence; secondary sites remain previews unless their chosen flows pass.
  A historical HN session proof is not certification of the current candidate.
- [ ] Load timings and relayout/restyle counts are refreshed for the performance
  requirements; August timings explain prior work but do not measure today's tree.
- [ ] Windows build/tests and the candidate's Ubuntu/clang CI checks pass;
  lifetime changes have the required ASan evidence. The intermittent flex ticket
  has its own acceptance evidence, separate from the ordinary suite result.
- [ ] README and release notes state tested flows and known limitations. Prepare
  the version change from the current `CMakeLists.txt` value (`0.9.0`) to `0.10.0`
  during release preparation, and verify the packaged executable's version.
- [ ] Release-workflow prerequisites pass, including generated data checks and
  the public-suffix upstream-current gate. Publication remains a separate action.
