# M10 release cut — 2026-09-24

**Accepted scope decision.** This replaces the August 17 blanket Phase 3
commitment and the September 6 public-announcement expansion. Historical story
bodies remain useful evidence, but their old release assignments do not override
this cut.

**0.10.0 delivers:** Wikipedia and old.reddit are reliably readable and navigable;
M10 positioning, scrolling and stacking work correctly; existing DDG HTML and
Hacker News flows remain usable. Broad modern-site compatibility is not a gate.

## Current handoff — 2026-09-24

Implementation baseline: `milestone/10` at `42f0f30`. Static position (10.1.2),
percentage padding/margins (10.4.5), definite heights (10.4.2), and removal of
exponential nested-table measurement have landed. 10.4.3's inline containing-block
plumbing also exists; only its remaining sizing defects below need implementation.

Local baseline: Windows Release build passed; 1,526 tests passed, one GUI smoke
test skipped. See local `build/m10-readiness-tests.log`. This was not ASan,
remote CI or live-site certification.

**Current execution constraint:** prioritize tasks provable with automated tests;
the user is away from the PC. Implement one coherent unit on a `phase/*` branch,
then have a separate agent review it. Merge that unit into `milestone/10` only
after required checks and review pass. Live/visual acceptance remains pending;
merging a unit is not declaring the milestone complete or publishing a release.

## Required implementation before M10 closes

Existing detailed ticket bodies live in `../TODOs.md`, the
[milestone stories](milestone10.md), or [scroll review](m10_review_p2.md).
Revalidate the implementation before changing it. Each row may contain multiple
separate reviewable units, not one implementation branch.

| Work | Required result | Automated evidence |
|---|---|---|
| `T-LAYOUT-NONDETERMINISTIC-FLEX-SHRINK-1` | **Done 2026-09-25:** standalone intrinsic measurements published cache entries after their layout scope ended. Scope all four measurement entry points. Independent code review approved. | Deterministic stale-size regressions and nested reuse controls; 200 consecutive full engine+app suites passed, all engine tests together in one process per run. CTest: 1,530 passed, one GUI smoke skip. ASan: 1,529 passed, two existing skips (GUI smoke and depth stress). |
| `T-STACK-DEPTH-LIMIT-1` | **Done 2026-09-26:** shared 96-node path budget for parser and script-created/reparented trees. Rejected mutations preserve ownership; parser recovers after omitted content, including malformed ancestor closes. | Boundary, mutation, recovery and full rendering/teardown tests; independent review approved. Release and ASan: 1,537 passed, one existing GUI smoke skip each. Former ASan depth skip removed. |
| `T-M10-REVIEW-VIEWPORT-X-1` | **Done 2026-09-26:** two-axis Tab state/bridge, root-range clamping and X-aware paint cache; corrected fragment hash-to-ID adaptation. | Four real Tab tests cover Window aliases, paint/hit coordinates, fixed content, omitted axes, rebuild, shrink/resize, navigation, fragments and `scrollIntoView`. Release: 1,547 passes, one existing GUI smoke skip. |
| `T-M10-REVIEW-VIEWPORT-SCROLL-TARGET-1` | **Done 2026-09-26:** viewport scroll targets Document and propagates to Window through the shared dispatcher; detached paths stay local and `load` excludes Window. Target phases honor capture order and propagation stops. | Identity, phases, listener order, propagation stops, detached/removal paths and direct Window tests; three guard mutations fail exactly the expected regressions. Independent review approved. Release: 1,543 passed, one existing GUI smoke skip. |
| `T-M10-REVIEW-SCROLLING-ELEMENT-1` | **Done 2026-09-26:** readonly live-root DOM alias with shared viewport metrics/writes; old roots, Body and unrelated HTML stay local. M10 uses the existing standards-style root policy; actual quirks mode is deferred under `T-DOCUMENT-QUIRKS-MODE-1`. | Three binding/real Tab regressions cover identity/null/readonly, root retirement, both axes and rebuilds; isolation fault proof and independent review approved. Release: 1,550 passes, one existing GUI smoke skip. |
| `T-M10-REVIEW-SCHEDULED-SCROLL-1` | **Done 2026-11-08, reviewed by Gutenberg in S007#6 (written 2026-09-27):** the scroll flush keeps its place before timers/rAF; a callback's scroll-only write is repainted in the same tick without dispatching, and its event fires at the next flush. | Eight deterministic real Tab regressions cover paint coordinates, next-tick event counts, rebuilds, root axes and `scroll -> requestAnimationFrame` in the same tick. Without the repaint step four fail; with the callbacks-first order all eight fail. |
| `T-SCROLL-LATCH-TARGET-1`, `T-SCROLL-OFFSET-RECLAMP-1` | Preserve the actual gesture target; clamp after definite reflow, never during probes. | Nested/sibling panes, rebuild, resize and intrinsic-probe tests. |
| `T-SCROLLBAR-INTERACTIVE-1` / 10.2.3 | Thumb drag and track click work. Overlay is an acceptable bounded choice; reserved gutters are not required. | Synthetic pointer/input tests and recorded paint geometry; live interaction signoff at close. |
| `T-LAYOUT-REPLACED-CONTENT-MINIMUM-1`, `T-LAYOUT-REPLACED-PERCENT-WIDTH-INDEFINITE-1` / 10.4.3 | Preserve replaced content minima and distinguish intrinsic min/max measurement from a definite percentage basis. | Exact reported geometry, min/max-content and inline/block regressions. |
| `T-STACKING-FLEX-GRID-Z-1` | Honor z-index on existing flex/grid items without requiring positioning. Independent of full grid completion. | Paint-order and hit-test tests for both parent modes. |
| `T-CHROME-TEXT-OVERFLOW-1` | URL caret remains reachable and chrome text stays inside its widget. | Text-edit, clipping and recorded paint tests; visual signoff later. |
| `T-FORM-INPUT-PASTE-1`, `T-FORM-PASSWORD-MASK-1` (11.1.1/.2, owned by M10) | Paste at caret; mask painted text and caret metrics while submitting the original value. | Input, recorded paint and submission tests. Full selection/textarea work remains M11. |
| **Release stop, DONE 2026-11-15 (`1a1824b`, reviewed S015#2):** `T-SVG-IMAGE-LOCAL-FILE-1` (added 2026-11-15) | An SVG on a web page (inline or via `<img>`) can no longer make the engine open a local file; only `data:` hrefs reach lunasvg. User: "thats a release stop until resolved". | Absolute, relative, `file:` and UNC href fixtures paint nothing; `data:` still paints; each guard fault-checked. |
| **Release stop (added 2026-12-11):** `T-DDG-CHALLENGE-PAGE-1` | DuckDuckGo's HTML search, the one search that worked in M9, now answers every non-mainstream client with a picture challenge (not a regression in our request; see `T-DDG-SEARCH-BOT-CHECK-1`). A person must be able to answer that challenge in our window: tiles laid out, tickable, and only ticked tiles submitted. User: "in that case we will need to resolve the challange thing before we ship milestone 10". | Fixtures from the captured page; the user answers the challenge in the window and the outcome is recorded. |
| **Push gate (added 2026-11-15):** `T-SEZNAM-FAMILY-REGULAR-USE-1` | seznam.cz, novinky.cz and seznamzpravy.cz are usable for regular use: front pages readable, articles readable to the end, Back works, a seznam.cz search returns readable results. Definition confirmed by the user 2026-12-10, judged against Chrome with scripts off (no script-layer work in M10). User: push `milestone/10` "when we can confidently say that seznam seznamzravy and novinky are usable (for regular use, we dont need the advance functions that we are missing base for". | A recorded audit per site (build SHA, URLs, screenshots beside Chrome's, steps and results); every gap filed with an owner, and the blocking ones closed. |
| **Release stop (added 2026-11-15), DONE 2026-11-15 (`8d10ba4`, `633f646`, `707f8fe`, `e21a6a6`; plus `0a08a11`, `8339c78` so refused fonts still paint text):** `T-SEC-LOCAL-ASSET-PROBE-1`, done together with `T-APP-ASSET-ROOT-1` | A remote page's subresource URLs never resolve against Hummingbird's own files; internal pages still find their assets, from the exe's directory rather than a walk up from the working directory. User, asked whether this is a release stop: "1 yes". | A remote page's `<img src="assets/config/cookies.tsv">` and `<img src="Pictures/x.png">` open no local file (each guard fault-checked); internal pages still load `ua.css`, fonts and icons; a capture run outside the repo root finds its assets or fails loudly. |
| seznam.cz usable (added 2026-11-15, user-agreed order; **DONE 2026-11-15: all five merged, last at `d7d1d16`; seznam.cz zero-area invariant lines 232 -> 1; the search field paints; typing+submitting a search is T-SEZNAM-SEARCH-E2E-1**): `T-LAYOUT-PERCENT-WIDTH-BASIS-1` + `T-LAYOUT-INPUT-PERCENT-SIZE-1`; `T-CSS-ATTRIBUTE-SELECTORS-1` slice; `T-STYLE-UA-HIDDEN-ATTRIBUTE-1`; `T-STYLE-BLOCKIFY-FLOAT-ABSPOS-1` + `T-CSS-GENERATED-CONTENT-1` geometry slice; `T-CSS-MEDIA-REM-1` | Columns at Chrome's width and the search field usable; feed cards open; hidden controls hidden; thumbnails painted; desktop media rules applied. Detail: `../TODOs.md` "Found by the Seznam-family reference diff". | The S012 fixtures as regression tests; a fresh `scripts/ref_diff.ps1` run of seznam.cz after each unit, mismatch recorded. |

Demo entries remain required for user-visible changes. A deterministic geometry
or recorded-paint test can validate implementation while manual certification waits.

## Evidence gates — investigate before promoting implementation

These are **not unconditional feature-completion blockers**. Record fresh evidence
and a disposition before closing M10. A failed gate flow promotes a bounded,
proper fix; a warning count or cosmetic difference alone does not.

| Work | M10 decision | Default owner of remaining implementation |
|---|---|---|
| `T-PERF-RELAYOUT-ON-LOAD-1`, `T-PERF-STYLESHEET-REBUILD-STORM-1` | Refresh load timings/pass counts. Fix remaining freezes or materially unusable gate loads; do not require an optimal pass count. Preserve script order, dynamic CSS and relational invalidation. | M13 for remaining load coalescing/incremental work |
| 10.7.1 inline margins/whitespace | Keep a bounded fix if gate links/text run together. | M11 |
| 10.8.1 inline SVG | Identify essential missing gate icons/content; either fix the captured cause or record a named renderer limitation. Existing serialization is not an unimplemented feature. | M11 correctness; M14 caching unless measured sooner |
| `T-CSS-ATTRIBUTE-SELECTORS-1`, `T-CSS-GENERATED-CONTENT-1` | **Gate met 2026-11-15 (S012):** the `[a]`/`[a=v]` slice (seznam.cz feed collapsed) and the geometry-only `content:""` slice (thumbnails 0x0) are promoted to the required table above. Otherwise: promote only for a captured broken control or unreadable gate content. Cosmetic hlist separators/dropped-rule counts do not suffice. Unsupported syntax must stay honestly rejected. | M12 |
| `T-LAYOUT-GRID-INTRINSIC-WIDTH-1` | Promote if it causes captured gate collapse/overflow; do not couple it to full grid. | M11 |
| 10.7.3 legacy tags | Retain only a demonstrated reading regression; no broad tag sweep. | M11 |

Live browsing and fresh named-site performance measurements are pending while the
user is away. Automated work above can proceed independently.

## Deferred ownership

| Work | Destination and boundary |
|---|---|
| 10.6.1 full flex alignment; `T-CSS-FLEX-ALIGNMENT-PROPERTIES-1` | M11 layout follow-up; only a demonstrated gate blocker can promote a slice. |
| 10.6.2 full grid, named areas/auto-placement; `T-CSS-GRID-AREA-SHORTHAND-1` | M11 layout follow-up. Keep the named/numeric forms coherent. |
| `T-CSS-RELATIONAL-SELECTOR-COMPLEX-1`, remaining attribute selectors | M12 compatibility, including complex :has/:not and :is/:where. |
| Generated-content baseline and extensions | M12 unless the evidence gate above promotes a needed baseline slice. |
| `T-NET-IDENTITY-UI-1` | M11. Document the existing per-origin keyboard control and record the mode used in proof flows; no new settings UI required for M10. |
| `T-JS-SEZNAM-INLINE-DIAG-1`, `T-DIAG-SELECTOR-SOURCE-1` | M12; diagnostic work may be pulled in only when needed to explain a selected M10 blocker. |
| Phase 4: 10.4.4 aspect-ratio, 10.4.6 object-position, 10.6.3 column wrap, 10.6.4 baseline, 10.7.2 table borders | M11 layout/visual follow-ups. |
| 10.5.3 length-resolver consolidation; unfinished 10.10.x hygiene | Deferred to the owning subsystem's next natural touch point. No standalone M10 blocker; retain ticket IDs. |
| 10.11.5 unsupported-CSS log-level hygiene | M11 diagnostic follow-up; not a correctness gate. |
| Further nested-layout result caching | M13, retaining nested-table and stretch-residual acceptance fixtures. |
| 10.3.2 retained display lists; paint-order, sibling-index, font-family and min-content cost improvements | M14 unless fresh gate measurements justify a bounded promotion. |
| Forms v2, focus/selection/clipboard, fonts/emoji/WOFF2, line clamp | M11 as already owned. |
| Container queries, framework APIs, observers, custom elements, getComputedStyle/document.write | M12 as already owned. |
| Media, compositor, process isolation | Existing later-milestone ownership. |

## Named-flow certification

No row is certified on the release candidate yet. Preserve existing functionality;
do not silently downgrade a previously promised interaction to a screenshot.

| Site | Required proof | Boundary |
|---|---|---|
| DuckDuckGo HTML | Type/paste query, submit, follow result, Back, resize | HTML endpoint only |
| Hacker News | Front page/thread/Back, collapse/expand, masked login/paste, session restart | Record identity mode; posting a comment requires separate explicit authorization |
| Wikipedia desktop | Browser_engine and Los_Angeles: header/ToC, anchors, infobox/navbox, images, scroll, Back/Forward, resize | Reading only |
| old.reddit | Front page/thread, nesting, links, scroll, layering, Back/Forward | No modern Reddit or login claim |
| seznam.cz, novinky.cz, lemonde.fr, MDN | Optional compatibility previews, with observed limitations | No additional supported-flow promise |

## Release-candidate evidence checklist

- [ ] Required implementation above passes review, automated checks and demos.
- [ ] Each evidence-gated item has a fresh result and explicit disposition.
- [ ] Candidate SHA, platform/configuration, date, viewport, identity mode, exact
  URLs, steps/results, screenshots/log paths and local fixtures are recorded.
- [ ] Wikipedia/old.reddit gates and existing DDG/HN flows pass on that candidate;
  unrun/blocked steps remain visibly pending.
- [ ] Windows tests and candidate Ubuntu/clang CI pass; lifetime changes have ASan
  evidence; the nondeterminism ticket has its separate repetition evidence.
- [ ] README/CHANGELOG describe tested flows and limits; prepare 0.10.0 version,
  demo version chip and packaged-executable checks during release preparation.
- [ ] Generated-data and public-suffix upstream-current release gates pass.

Merging reviewed phase branches into M10 does not satisfy the final checklist.
Merge M10 as complete only after signoff. Publishing a release or announcement is
a separate action.
