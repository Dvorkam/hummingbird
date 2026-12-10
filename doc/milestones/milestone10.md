# Milestone 10: The Layouter II

> **Status: Active — scope revalidated at kickoff triage 2026-08-02.** Created
> 2026-07-26 by triaging `doc/TODOs.md` at the M9 kickoff; re-triaged against the
> shipped v0.9.0 tree on 2026-08-02, when M9 closed. **Every Scope line below was
> checked against the codebase on 2026-08-02** — the findings that changed a story
> are recorded inline as *Verified 2026-08-02*. Both the M8 and M9 kickoffs found
> pre-written scopes that no longer matched the tree; this one found four, listed
> under "What the 2026-08-02 revalidation changed".

## Current release scope — accepted cut, 2026-09-24

**M10 closes on reliable gate flows and correctness of its delivered features.**
[Release triage](m10_public_release.md) owns the required fixes, evidence gates,
deferrals and final acceptance. It supersedes the August 17 blanket Phase 3
commitment and September 6 expansion. Full flex/grid completion is M11; broader
selectors/generated content are M12 unless a captured gate failure promotes a fix.

**Current handoff (2026-09-24):** Phase 3 is in progress; 10.1.2, 10.4.5 and
10.4.2 have landed, followed by the nested-table exponential-cost fix. See the
[current handoff and release evidence checklist](m10_public_release.md#current-handoff--2026-09-24)
before choosing the next unit; the older dated sequencing below is history.
While the user is away, prioritize automated implementation/review and leave
live browsing certification pending. A reviewed phase merge does not close M10.

## Milestone 10 North Star Deliverable

**Before (after Milestone 9):**

* Pages can fetch and render live data, hold a session, and run scripts — but the
  *visual* model is still M6-era. There are no real scroll containers (only document
  scroll), `position: fixed` does not exist, stacking is a sibling sort rather than a
  stacking-context model, and absolute positioning ignores static position.
* Layout is recomputed whole on every interaction, and intrinsic sizing is faked
  with a 100000px sentinel probe that downstream code detects by threshold.
* Modern CSS the engine *parses* is silently dropped or, worse, mis-applied: an
  unsupported pseudo-class widens a selector instead of invalidating the rule.
* A document parsed without explicit `<html>`/`<body>` tags has no such elements at
  all, so UA and author `body { }` rules match nothing.
* A large stylesheet freezes the window for over a second — long enough that the
  close button does not respond.

**After (Milestone 10 done):**

* **Positioning:** `position: fixed` (non-negotiable), `sticky`, and correct static
  position for `auto` insets on absolutes.
* **Overflow + Scrolling v2:** real scroll containers with per-container scroll
  offsets, scrollbars, hit-testing through scroll transforms, and the script surface
  (`scrollTop`, `scrollIntoView`, `scroll` events) that pages drive them with — the
  other half of M8.5's clip-only MVP.
* **Stacking Context v1:** a real stacking-context model, so headers and menus layer
  sanely instead of being stable-sorted among their siblings.
* **Selector and length correctness:** rules the engine cannot evaluate match
  nothing instead of matching too much; one length resolver instead of five.
* **A real intrinsic-sizing signal** replacing the sentinel-probe idiom.
* **A document skeleton** every page can rely on, and the ~2231 named character
  references instead of 32.
* **A page that stays responsive while it loads.**
* **Proof target:** **Wikipedia desktop and old.reddit** render with sticky/fixed
  headers, scrollable panes, and correct layering, and back/forward works through a
  browse session.

*Continuity note:* M9's cross-origin proof already uses Wikipedia's REST API, so
this milestone escalates the same site from "we can read its API" to "we can render
its pages."

---

## What the 2026-08-02 revalidation changed

Four findings materially change a story. They are the reason this section exists;
do not start work from the 2026-07-26 text alone.

1. **`position: fixed` and `sticky` do not compute to "unpositioned" — they compute
   to `static`.** `ComputedStyle::Position` is `{ Static, Relative, Absolute }`
   (`src/style/types/ComputedStyle.h:125`) and `apply_position_value`
   (`src/style/compute/apply/ApplyLayout.cpp:257`) matches exactly three identifiers
   and silently ignores the rest. So a fixed header is not merely mispositioned — it
   is **laid out in normal flow**, taking space and pushing content down. 10.1.1 is
   an enum extension with shotgun reach (style types, value names, apply, layout,
   paint, hit-test), not a positioning tweak.
2. **`z-index` is already half-implemented, and the half that exists is misleading.**
   `Positioning::collect_children_in_paint_order`
   (`src/layout/geometry/PositioningUtils.h:32`) stable-sorts a node's **siblings**
   by `z_index_for`, which is `z_index.value_or(0)` for any non-static box — so
   `auto` and `0` are indistinguishable, negative z-index children never paint behind
   their parent's background, and a positioned descendant of a static parent never
   escapes to the nearest stacking context. 10.3.1 must **replace** this, not extend
   it. Three call sites depend on it (`Painter.cpp`, `HitTestUtils.h`,
   `DocumentInputController.cpp`, `DocumentInteraction.cpp`).
3. **The scroll offset is one document-level `float`, threaded by hand through the
   whole engine.** `scroll_y` appears as a parameter or member in `Tab`,
   `DocumentPipeline`, `DocumentRenderer`, `DocumentPainter` (including
   `display_list_scroll_y_`, which keys the retained display list), `HitTestUtils`,
   `DocumentInputController`, `DocumentInteraction`, `DocumentNavigation` and
   `DocumentScripting`. 10.2.1 is therefore an **engine-wide** change, not a layout
   one, and it was scoped as though it were layout-local. It is split into three
   stories below.
4. **There are no scroll-related script bindings at all.** No `scrollTop`,
   `scrollLeft`, `scrollTo`, `scrollBy`, `scrollIntoView`, and no `scroll` event.
   Wikipedia's table of contents and old.reddit's permalink jumps are both built on
   this surface, so it is on the proof-target path and was entirely unticketed.

---

## Real-world validation set

Two gates plus a sweep set. The gates are the roadmap's proof target and must pass.
The sweep set is *not* a gate — it exists so the milestone is validated against
pages nobody tuned it for, which is where M8.5 and M9 both found their real bugs.

| Page | Exercises | What breaks today |
|---|---|---|
| **GATE — Wikipedia desktop article** (e.g. `/wiki/Browser_engine`) | sticky/fixed header, sticky ToC sidebar, `#anchor` navigation, infobox table, floated thumbnails, inline SVG icons, named entities in article text | header lays out in flow (finding 1); ToC anchors have no scroll-into-view path (finding 4); accented entities render as `caf&eacute;` (10.0.2); inline SVG icons drop (10.8.1) |
| **GATE — old.reddit front page + a comment page** | fixed chrome bar, nested comment indentation, scrollable panes, `z-index` layering, back/forward through a browse session | fixed bar in flow; layering by sibling sort (finding 2); document lifecycle across a browse session unproven (10.9.2) |
| MDN article page | `position: sticky` sidebar, CSS grid with `grid-template-areas`, `aspect-ratio`, custom properties | grid areas collapse to one stack (10.6.2); sticky absent |
| lemonde.fr front page | very large stylesheet (2676 rules, 949 KB document) | **window unresponsive for ~1.2 s** — `style apply ms=884` (10.9.1) |
| novinky.cz article with a video embed | the `padding-top: 56.25%` aspect-ratio box | poster paints over three paragraphs; the container reserves nothing (10.4.5) |
| seznam.cz front page | `grid-template-areas`, flex alignment surface, `gap` | M8.5's known modern-portal cluster (10.6.1, 10.6.2) |
| A GitHub file view | sticky file header over a scroll pane | sticky absent; scroll pane is document scroll |

*Rule for the sweep set: run it once early (to record a baseline) and once at the
close. Anything new it turns up is filed, not fixed mid-milestone, unless it blocks
a gate.*

---

## Non-Goals

* No compositing, no retained raster, no 60fps guarantee — that is M14. Scrolling
  here must be *correct*, not smooth.
* **No incremental layout / dirty-tracking.** `T-PERF-LAYOUT-INCREMENTAL-1` stays
  M13. 10.9.1 addresses the cost of the **first** style pass only, which is a
  different problem and one that invalidation would not help.
* No CSS transitions/animations (untracked as a subsystem; decide at the M14
  kickoff).
* No SPA navigation beyond M9's History API MVP — the rest stays M12.
* No forms v2, focus, or clipboard work — that is M11.
* No multicol, no `line-clamp` (M11/M12 respectively).
* No `getComputedStyle` (M12) — resolved-value semantics depend on layout being
  settled, and this milestone is still changing it.
* **No smooth scrolling and no scroll anchoring.** Instant scroll only;
  `scroll-behavior: smooth` parses and is ignored.

---

## Critical Path (what must land for the proof target)

**Must-have**

* Real scroll containers with per-container offsets and hit-testing (10.2.1) —
  old.reddit and Wikipedia both have scrollable panes, and hit-testing through a
  scroll transform is what makes them clickable rather than merely visible.
* The scroll script surface (10.2.2) — Wikipedia's ToC is `#anchor` links into a
  scroll container, and there is no code path for that today.
* `position: fixed` and `sticky` (10.1.1) — Wikipedia's desktop header and
  old.reddit's chrome.
* Stacking contexts (10.3.1) — without it, fixed headers paint under content.
* Static position for `auto` insets (10.1.2) — already diagnosed on the DDG results
  page.
* History/document-lifecycle baseline (10.9.2) — the roadmap calls this out as a
  prerequisite for M12's SPA navigation, and old.reddit's gate is stated as a
  *browse session*, which is exactly what exercises it.
* The style-apply freeze (10.9.1) — a gate page that locks the window for a second
  is not a page that "renders correctly"; and both gates are large-stylesheet sites.

**Foundational (do early — later stories get simpler)**

* `T-LOG-TIMESTAMPS-1` (10.0.3) — an hour of work, and 10.9.1 cannot be measured
  honestly without it. Do it first.
* `T-HTML-TREE-SKELETON-1` (10.0.1) — until every document has `html`/`head`/`body`,
  a `body { }` rule matches nothing on some documents, so cascade debugging on a real
  page has a second lying variable in it besides 10.5.1.
* `T-CSS-PAREN-TOKENS-1` (10.5.2) — blocks 10.5.1 (validating functional pseudos) and
  10.6.2 (real `repeat()`/`minmax()`), and fixes `var()` fallback ambiguity.
* `T-CSS-SELECTOR-UNSUPPORTED-DROP-1` (10.5.1) — until this lands, every CSS fix is
  measured against a cascade that mis-applies rules, so debugging any layout
  problem on a real page is confounded.
* `T-LAYOUT-INTRINSIC-SIZE-CONSTRAINT-1` (10.4.1) — the root cause behind three
  separately-patched ballooning bugs. Every percentage/auto sizing story in this
  milestone gets easier once measurement is explicit.

---

## Milestone 10 Done When

* Wikipedia desktop renders with its header behaving correctly on scroll, its
  content pane scrolling independently where the page asks for it, correct layering,
  and its table-of-contents anchors scroll the right thing into view.
* old.reddit renders a browsable front page and comment page; back/forward through a
  browse session leaves no leaked documents and no dangling `string_view`.
* A rule the engine cannot evaluate (`div:first-child`, `a:not(.x)`, `p::before`)
  applies to **no** element.
* No sizing decision keys off a hard-coded ~20000/100000 constant.
* The existing shrink-to-fit / table-intrinsic / replaced-percent regression suite
  stays green against the new intrinsic-sizing signal.
* A document with no `<html>`/`<body>` tags still exposes `document.body`, and a
  `body { }` rule matches it.
* lemonde.fr's `style apply ms` drops by an order of magnitude and the window stays
  responsive through its load.
* Every named character reference in the WHATWG table decodes, in text and in
  attribute values, with the table checked against its pinned upstream in CI.
* The demo site (`assets/stub/pages/`) has an M10 page demonstrating fixed, sticky,
  a scroll container, and z-index layering, per the AGENTS.md demo rule.
* A snapshot regression harness covers at least one gate page, in the spirit of M6's
  DDG harness, so the milestone's own result cannot silently regress.

---

## Stories

### 10.0 - Document and Tooling Foundations

* **Story 10.0.1: Synthesize The `html`/`head`/`body` Skeleton During Parsing
  (T-HTML-TREE-SKELETON-1)** [P2] — **foundational**
* **Goal:** give every parsed document the element skeleton the HTML spec's tree
  construction guarantees, instead of only the tags the author happened to write.
* **Scope:** `HtmlParser` builds a synthetic `root` wrapper and then appends whatever
  tags appear, so `<p>hi</p>` yields `root > p` with **no `html`, `head` or `body`
  element at all** — where every real browser yields `html > head + body > p`.
  Implement the insertion-mode part of tree construction that creates the three
  implied elements (and routes `<title>`/`<meta>`/`<link>`/`<style>` into head,
  everything else into body).
* **Acceptance:** a document with no `<html>`/`<body>` tags still exposes
  `document.body`, and a `body { }` CSS rule matches it.
* **Tests:** parser tree-shape tests for bare fragments, implied-tag documents, and
  misnested skeletons.
* **Watch out:** `:root` currently works *by coincidence* — the selector parser falls
  through and produces a **tag selector `root`**, which happens to be the name of the
  synthetic wrapper (see 10.5.1). Changing the skeleton can therefore break `:root`
  from the other direction. **Sequence 10.0.1 and 10.5.1 together and test `:root`
  after each.** This coupling is the single most likely way to lose a day here.
* *Filed 2026-07-30 during `T-DOM-DOCUMENT-BODY-1`, which needed to know what
  `document.body` should return. It returns **null** for such a document —
  deliberately honest, since substituting the synthetic root would make
  `document.body.tagName === 'ROOT'` and quietly mislead every page that checks. This
  is the deeper half of that gap.*

* **Story 10.0.2: The Full Named-Entity Table (T-HTML-ENTITY-TABLE-1)** [P1]
* **Goal:** decode the named character references real pages actually use, instead of
  rendering them as visible source text.
* **Scope:** `HtmlEntityDecoder.cpp`'s `kNamedEntities` holds **32** hand-picked names
  (verified 2026-08-02: the whole file is 154 lines). The HTML standard defines ~2231.
  **Every accented Latin name is missing** — `&eacute;` `&aacute;` `&uuml;` `&ntilde;`
  `&scaron;` `&zcaron;` — so a page written with them shows the literal text
  `caf&eacute;`. Generate the full table from the WHATWG `entities.json`, following
  the vendored-and-pinned pattern `scripts/update_public_suffix_list.ps1` already
  establishes (recorded upstream commit, CI check, generated file listed under
  AGENTS.md "Generated files" and **never** hand-edited), and keep the lookup
  O(log n).
* **Acceptance:** all ~2231 named references decode, in text and in attribute values,
  and the generated table matches its pinned source in CI.
* **Tests:** a data-driven pass over the upstream table plus the existing hand-written
  cases.
* *Filed 2026-07-30 while testing `T-HTML-ATTR-ENTITY-DECODE-1`. **Note the language
  bias:** English pages mostly get away with 32 names; Czech/German/French/Spanish
  content degrades visibly, which matters given seznam.cz / novinky.cz are on the
  sweep set. Wikipedia articles are dense with `&ndash;`, `&nbsp;` and accented names,
  so this is on the gate path, not decoration.*

* **Story 10.0.3: Timestamps On Log Lines (T-LOG-TIMESTAMPS-1)** [P2] — **do first**
* **Goal:** make "it hung for a moment" a measurable statement instead of a
  recollection.
* **Scope:** `HB_LOG_*` emits `[level] [tag] message` with no clock reading. Add a
  per-line timestamp in `core/utils/Log.cpp` — monotonic since session start is more
  useful than wall-clock for reading a single log (`[  12.483s]`); consider carrying
  both. The file sink at minimum; the console sink may stay terse if width is a
  problem.
* **Acceptance:** any two lines in a session log can be subtracted to get a duration.
* **Tests:** a sink test asserting the field is present and monotonic.
* *Filed 2026-07-31 while investigating the shutdown hang. **Pulled to the front of
  M10 because 10.9.1 depends on it:** the logs are the primary diagnostic surface for
  anything involving the running app (the sandbox cannot launch it), and a diagnostic
  surface with no time axis costs a round trip every time duration matters — which,
  for a performance story, is every time.*

* **Story 10.0.4: Property-Level Missing-API Telemetry
  (T-JS-MISSING-PROPERTY-TELEMETRY-1)** [P1] — **instrument, not a feature**
* **Goal:** make the missing-API telemetry able to see a missing *property*, not
  only a missing global that gets called.
* **Why now, and why this is not new scope:** the roadmap's standing guardrail has
  said, since M7, "once-per-page logging of every JS API / **DOM property** a proof
  target touches that we don't implement… this list *is* the backlog generator for
  M12 and M16." Only the *global* half was ever built. The fail-soft stubs observe
  globals that get **called**, so a missing property reads as `undefined` and throws
  at the use site with nothing reported.
* **The evidence that this is the dominant failure shape:** four separate
  investigations, none found by the instrument built to find them, all found by
  reading logs by hand — `document.body` (9.x), `window.console` (9.x),
  `location.pathname` (9.x), and reflected attributes / `a.href` (10.9.3, which cost
  three diagnostic round trips and was killing Cloudflare's email decoder on a large
  share of the web). A fifth is already filed
  (`T-JS-UNDEFINED-PROPERTY-RESIDUE-1`). **The pattern is not that these are hard to
  fix — each was small — it is that they are invisible until a user reports a broken
  page.**
* **Scope:** a reporting sentinel at the **end** of a prototype chain, so it is
  consulted only when a read has missed everything else and costs nothing on the
  hot path. Install one behind `EventTarget.prototype` (covering every DOM node, and
  therefore the whole `el.someProperty` surface), and on `document`, `location` and
  `navigator`. Report through the existing `record_missing_api`, which already
  dedupes per document, with a distinct `(undefined property read)` suffix so triage
  never merges a property gap with a called-global stub — the same reasoning that
  gave ReferenceErrors their own suffix. Must never throw, must not fire for
  `Object.prototype` members or for internal probes (`then`, `toJSON`, symbols), and
  must not change any value a page observes.
* **Acceptance:** reading an unimplemented property on an element, on `document` or
  on `location` produces one `[missing-api]` line naming it; implemented properties
  produce none; every existing test stays green.
* **Tests:** binding tests for a hit on each trapped object, a no-false-positive
  case per object, and one asserting the trap does not alter the returned value.
* **Deliberately NOT in scope:** reporting *writes* to unknown properties (pages set
  their own expandos on elements constantly — that is legitimate and would be pure
  noise), and any behaviour change. This story adds an observer and nothing else.
* *Filed 2026-08-04 at the user's prompting — "it kind of feels we might want to
  create the mechanism for capturing these shortcomings sooner rather than later."
  Correct, and the roadmap already agreed: M12's scope is meant to be **derived**
  from this telemetry at kickoff, and an instrument blind to properties cannot carry
  that. Doing it in M10 means M11 and M12 are scoped from data rather than from
  whichever gap happened to break a page someone looked at.*

### 10.1 - Positioning

* **Story 10.1.1: `position: fixed` and `sticky`** *(the roadmap's headline item)*
* **Goal:** a fixed element positions against the viewport and does not scroll; a
  sticky element sticks within its scroll container.
* **Scope:** *Verified 2026-08-02 — worse than the original scope line implied.*
  `ComputedStyle::Position` is `{ Static, Relative, Absolute }` and
  `apply_position_value` ignores any other identifier, so `position:fixed` computes to
  **static** and the element is laid out in flow, consuming space. The work is:
  extend the enum, add the value names, apply them, then implement the two layout
  models — fixed resolves against the viewport (its containing block is the viewport,
  not the nearest positioned ancestor), sticky resolves against its nearest scroll
  container and its own flow position. Then paint and hit-test both correctly.
  Interacts with 10.2.1 (sticky is *defined* relative to a scroll container), 10.3.1
  (a fixed element establishes a stacking context and almost always needs to paint
  above content), and 10.3.2 (the retained display list is keyed on a single
  `display_list_scroll_y_`, an assumption a fixed element breaks by construction).
  **Sequence: 10.2.1 scroll containers → 10.3.1 stacking → fixed → sticky.**
* **Acceptance:** Wikipedia's desktop header stays put while the article scrolls, and
  remains clickable; a `position:sticky; top:0` table header sticks within its
  scrolling pane and releases at the end of its containing block.
* **Tests:** positioning + paint-order + hit-test tests, including sticky's three
  states (before, stuck, released).
* **File a smell if it bites:** adding one `Position` value touches style types, value
  names, apply, layout, paint and hit-test. If that mechanical spread is as wide as it
  looks, file it as a shotgun-surgery `T-*` per the AGENTS.md rule — do not refactor
  mid-story.
* **Measured 2026-08-07: it did not bite, and the reason is worth keeping.** Two
  values plus a shorthand came to 17 files, only 10 of them substantive, and five of
  those ten are tests and the demo page. The feature itself is ~106 lines in
  `StackingContext.cpp` and 19 in `PositioningUtils.h`; the six layers the scope line
  warned about changed by 1-6 lines each. Two earlier decisions paid for that.
  `Positioning::is_out_of_flow()` gave the layout passes ONE question to ask, so
  "fixed is out of flow" was three call sites rather than a search for every
  `== Absolute`. And 10.3.1's flat paint order meant fixed and sticky had to be
  taught to exactly one walker — paint and hit-test agreeing is now structural, so
  the "then paint and hit-test both correctly" half of this story cost nothing.
  **No `T-*` filed.** Recording the negative result deliberately: the rule exists to
  catch spread, and it is worth knowing when the architecture absorbed it instead.

* **Story 10.1.2: Static Position For `top:auto`/`left:auto` Absolutes
  (T-CSS-ABS-STATIC-1)** [P2]
* **Goal:** place an absolutely-positioned box with an `auto` inset at its **static
  position** (where it would sit in normal flow) rather than anchoring it to the
  containing block's top-left.
* **Scope:** compute and plumb the static position for absolute boxes and use it
  when the corresponding inset is `auto`.
* **Acceptance:** a `position:absolute; top:auto` box aligns to where it would be in
  flow, not `y=0` of its containing block.
* **Tests:** positioning tests.
* *Filed 2026-07-16 via F1 inspect on the DDG results page: the header logo
  (`.header__logo-wrap{position:absolute; margin-top:-8px}`, `top:auto`) renders at
  `rect.y=56` instead of the flow-aligned ~65, ~9px too high. Also named as a
  contributing cause of the seznam.cz overlap class (B) — M8.5's clip work reduced
  that bleed but explicitly did not finish it.*

* **Story 10.1.3: `inset` Shorthand (T-CSS-INSET-SHORTHAND-1)** [P3]
* **Goal:** expand `inset`/`inset-block`/`inset-inline` to the four physical
  longhands instead of dropping them.
* **Scope:** parse-time shorthand expansion; the longhands already exist. `inset`
  currently warns "unsupported" and is ignored, so an overlay using
  `position:absolute; inset:0` gets no offsets and anchors to the containing block's
  top-left at intrinsic size.
* **Acceptance:** `inset:0` on an absolute box stretches it to its containing block.
* **Tests:** shorthand-expansion + positioning tests.
* *Filed 2026-07-23. Small; rides with this milestone's positioning work. Cheap enough
  that it should ride with 10.1.1 rather than being scheduled separately.*

### 10.2 - Overflow + Scrolling v2

*Split into three at the 2026-08-02 revalidation. The original single story was
scoped as layout work; the scroll offset is actually a document-level `float`
threaded through nine engine types, and the script surface did not exist at all.*

* **Story 10.2.1: Real Scroll Containers** ✅ **DONE 2026-08-06** *(the roadmap's
  headline item; M8.5 shipped the clip-only half)*
* **Goal:** an `overflow: auto|scroll` box scrolls its own content, with correct
  hit-testing through the scroll offset.
* **Scope:** the deliberate boundary M8.5 drew: `RenderObject::paint`
  (`src/layout/RenderObject.cpp:33`) clips only when **both** overflow axes are
  `Hidden`; single-axis hidden plus `scroll`/`auto` were left unclipped precisely
  because a rectangular clip cannot express an unbounded axis and there are no scroll
  offsets yet. This story adds the offsets, which unlocks single-axis clipping,
  `overflow-x:hidden` done properly, and scroll-aware hit-testing.
  **The structural half, which the original scope line missed:** replace the single
  `float scroll_y` with a per-scroll-container offset owned by the render tree (the
  document/viewport becoming one such container rather than a special case), and
  update every consumer — `Tab`, `DocumentPipeline`, `DocumentRenderer`,
  `DocumentPainter` (including `display_list_scroll_y_`), `HitTestUtils`,
  `DocumentInputController`, `DocumentInteraction`, `DocumentNavigation`,
  `DocumentScripting`. Wheel input must route to the innermost scrollable container
  under the cursor and **chain to its ancestors when it is already at its limit**;
  keyboard scrolling (PgUp/PgDn/Home/End/arrows) must target the same container.
  Also decide and document the `overflow` propagation rule from `html`/`body` to the
  viewport — it is the reason `overflow:hidden` on `body` stops the *page* scrolling
  in a real browser (couples to 10.0.1).
* **Acceptance:** an `overflow:auto` box with oversized content scrolls
  independently of the document; clicks inside it land on the element under the
  cursor at the current scroll offset; the wheel over a fully-scrolled inner pane
  scrolls the page instead of stalling.
* **Tests:** scroll-container layout, paint, and hit-test tests, plus a scroll-chaining
  input test.

#### Substories (added 2026-08-05)

*This is the largest story in the milestone and the only one that rewrites an
engine-wide convention, so it lands in stages. Each substory builds, tests and
ships on its own; none leaves the tree in a half-converted state. The order is
chosen so the risky plumbing swap happens ONCE, against a model that is already
tested, rather than being invented and plumbed at the same time.*

* **10.2.1.0 — Scroll containers exist in the render tree (model only).**
  Classify which boxes are scroll containers (`overflow` other than `visible` on
  either axis, plus the viewport itself), compute each one's scrollable overflow
  size, and give it a scroll offset that is always zero. **Nothing reads the
  offset yet** — no paint, hit-test or input change. Purely additive, so it
  cannot regress rendering, and it gives every later substory something already
  under test to build on. *Tests: classification per overflow value, and overflow
  size for content larger and smaller than the box.*

*All six substories are complete as of 2026-08-06.*

* **10.2.1.1 — The viewport becomes a scroll container (plumbing swap).**
  Replace the document-level `float scroll_y` with the viewport container's
  offset, updating all nine engine consumers. **Behaviour must be identical** —
  this substory is done when the existing scroll tests pass unchanged. Expect a
  wide, shallow diff; that is the shape of a plumbing change and the AGENTS.md
  diff-shape check should be run and its result stated in the commit rather than
  waved through.

* **10.2.1.2 — Paint and clip through the offset.**
  Each container paints its subtree translated by its own offset and clips to its
  padding box. This is where M8.5's deliberate boundary is finally crossed:
  single-axis clipping and `overflow-x: hidden` become expressible, because an
  unbounded axis is no longer the only way to say "do not clip here".
  *Tests: paint/clip per overflow value and per axis.*

* **10.2.1.3 — Hit-test through the offset.** ✅ **DONE 2026-08-06.** The offsets
  were already shared (10.2.1.2 put them in the traversal both walkers use), so
  the real work was the other half: hit-testing did not CLIP. The clip rule moved
  into `Scroll::clip_rect_for` and both the painter and the hit-test now read it,
  rather than each stating it. Three candidate tests were written and two were
  discarded for passing without the fix — the case that earns it is a container
  with a border, where the clip (padding box) genuinely differs from the border
  box the walk tests against.
  A click inside a scrolled container resolves against the element under the
  cursor, not the one that was there before scrolling. **Must walk the same order
  the painter does, in reverse** — if the two disagree, clicks land on the wrong
  element, which is the classic way this feature ships half-broken.
  *Tests: hit-test at a non-zero offset, and one asserting painter and hit-test
  agree on the topmost element.*

* **10.2.1.4 — Input routing and scroll chaining.** ✅ **DONE 2026-08-06.** The
  wheel routes to the innermost scrollable box under the pointer and chains the
  remainder outward, ending at the document. Needed a pointer position on the
  wheel event: SDL2's wheel carries only a delta, so it is filled from the mouse
  state at translation time. **Also implements scroll LATCHING**, found by testing
  the demo: chaining that fires mid-gesture makes a short pane scroll to its end
  and jerk the page in the same flick. A gesture now stays with the box it
  started on until the user pauses (250ms), which is what browsers do; chaining
  still happens, it just waits for a new gesture. Keyboard scrolling still targets the document and is
  left to 10.2.2, which adds the scroll API that a focused element would need.
  The wheel scrolls the innermost scrollable container under the cursor, and
  **chains to its ancestors once that container is at its limit** — without
  chaining, a pane that has hit its end silently eats the gesture and the page
  feels stuck. Keyboard scrolling (PgUp/PgDn/Home/End/arrows) targets the same
  container. *Tests: routing to the innermost container, chaining at the limit,
  and keyboard parity.*

* **10.2.1.5 — `overflow` propagation from `html`/`body` to the viewport.**
  ✅ **DONE 2026-08-06.** Both halves: the propagating element does not clip its
  own content (landed early — see below), and the propagated value now reaches
  the viewport, so `overflow: hidden` on `html` or `body` actually pins the page.
  Precedence is the root element's, which is what DuckDuckGo's stylesheet
  depends on (`html{overflow:hidden;overflow-y:auto}` with
  `body{overflow:hidden}`), and both directions are pinned by tests.
  **Its ordering in this plan was wrong.** Enabling clipping without it renders any page that sets overflow on
  `html`/`body` blank, which is most of them — DuckDuckGo went blank the moment
  10.2.1.2 shipped. A substory that makes a rule enforceable must not ship before
  the substory that says who the rule exempts.
  The rule that makes `overflow: hidden` on `body` stop the *page* scrolling
  rather than creating a scroll container around it. Now implementable because
  10.0.1 guarantees those two elements exist. *Tests: propagation from each of
  `html` and `body`, and the precedence between them.*

*Deliberately NOT here: scrollbars and their layout gutter (10.2.3) and the
script surface (10.2.2). Both are already separate stories, and keeping them out
means 10.2.1 can be proven with wheel input alone.*

* **Story 10.2.2: The Scroll Script Surface** *(new at the 2026-08-02 revalidation)*
  [P1]
* **Goal:** let a page read, set, and react to scroll position — and let a fragment
  link land in the right place.
* **Scope:** *Verified 2026-08-02: none of this exists.* Add `scrollTop`/`scrollLeft`
  (read **and** write) on elements, `scrollWidth`/`scrollHeight`/`clientHeight`,
  `window.scrollX`/`scrollY`, `scrollTo`/`scrollBy` on window and element, and
  `Element.scrollIntoView()`. Add the `scroll` event, dispatched on the scrolling
  element (and on `document`/`window` for the viewport), **throttled to one per frame
  per container** rather than one per input event — an unthrottled scroll event on a
  whole-document-relayout engine is a hang, not a feature. Then route
  `Tab::navigate_fragment` (`src/engine/tab/Tab.cpp:541`) through `scrollIntoView` so
  a `#anchor` scrolls the *nearest scroll container*, not the document, when the
  target is inside a pane.
* **Acceptance:** Wikipedia's table-of-contents links scroll the article to the right
  heading; `el.scrollTop = 100` moves a scroll container's content and a subsequent
  read returns the clamped value; a `scroll` listener fires at most once per frame.
* **Tests:** binding tests per property/method, a fragment-navigation test into a
  scroll container, and a dispatch-rate test for the throttle.
* **Depends on 10.2.1** (there is nothing to read or set until offsets exist).
* *Filed at the 2026-08-02 kickoff triage. It was on the gate path and entirely
  unticketed — the M10 proof statement says Wikipedia's panes are scrollable, and the
  way a user actually scrolls a Wikipedia pane is by clicking a ToC link.*

* **Story 10.2.3: Scrollbars — Painting, Hit-Testing, and Gutter**
  **Partly delivered 2026-08-06:** the non-interactive INDICATOR shipped early at
  the user's suggestion — a translucent rounded thumb that tracks position and
  proportion, overlaid rather than given a gutter. What remains here is the
  interaction and the gutter decision, split out as
  `T-SCROLLBAR-INTERACTIVE-1`, which is where the risk actually sits.
  *(new at the 2026-08-02 revalidation)* [P2]
* **Goal:** make a scroll container's scrollability visible and draggable, and make it
  cost the layout space it really costs.
* **Scope:** paint a scrollbar for `overflow:scroll` (always) and `overflow:auto`
  (when content overflows); hit-test the thumb and track so dragging and track-clicks
  work. **The layout half matters more than the paint half:** a classic scrollbar
  consumes content-box width, so a scroll container's available width — and therefore
  every percentage inside it — is smaller than its border box. Get that into the
  layout pass rather than painting over content.
* **Acceptance:** an `overflow:auto` pane with oversized content shows a scrollbar,
  the thumb drags, and a `width:100%` child inside it does not extend under the
  scrollbar.
* **Tests:** paint tests for presence/absence per overflow value, a drag interaction
  test, and a layout test asserting the gutter is subtracted.
* **Depends on 10.2.1.** *Deliberately a separate story: 10.2.1 can be proven with
  wheel input alone, and splitting keeps the engine-wide plumbing change reviewable on
  its own.*

### 10.3 - Stacking

* **Story 10.3.1: Stacking Context v1 (`z-index`)** *(roadmap headline)*
* **Goal:** honor `z-index` for positioned elements so headers and menus layer
  predictably.
* **Scope:** *Verified 2026-08-02 — this is a replacement, not an addition.* A partial
  implementation already exists: `Positioning::collect_children_in_paint_order`
  (`src/layout/geometry/PositioningUtils.h:32`) stable-sorts each node's **direct
  siblings** by `z_index_for` = `z_index.value_or(0)`. That model is wrong in four
  ways that matter on a real page: `z-index:auto` and `z-index:0` are conflated (only
  the former leaves the element in its parent's context); negative z-index children
  must paint *behind* their parent's background and currently cannot; a positioned
  descendant of a static parent must be sorted into the nearest **stacking context**,
  not among its immediate siblings; and the CSS 2.1 Appendix E painting order
  (background → negative z children → block-level in-flow → floats → inline → z:auto/0
  positioned → positive z children) is not modelled at all. Build the real thing: a
  stacking-context tree over the display list, with the seven-step order, and delete
  the sibling sort. Note which properties establish a context besides positioned +
  z-index — `position:fixed` and `sticky` always do (10.1.1), and `transform`
  does, which is live already via `transform_has_translate`.
  Four call sites consume the current helper: `renderer/Painter.cpp:29`,
  `engine/document/HitTestUtils.h:30`, `DocumentInputController.cpp:257`,
  `DocumentInteraction.cpp:101` — **hit-testing must walk the same order in reverse**,
  or clicks and pixels will disagree, which is the classic way this feature ships
  half-broken.
* **Acceptance:** a `position:fixed; z-index:10` header paints above in-flow content
  and receives its clicks; a `z-index:-1` child paints behind its parent's background;
  a `z-index:1` element inside a `z-index:auto` positioned parent does not jump above
  that parent's `z-index:2` sibling.
* **Tests:** display-list ordering tests per Appendix E step, plus a hit-test test
  asserting the topmost-painted element is the one hit.
* **Sequenced with 10.1.1** because a fixed header that paints beneath content is
  indistinguishable from a fixed header that does not work.

* **Story 10.3.2: The Retained Display List Must Survive Fixed Elements And Nested
  Scroll** *(new at the 2026-08-02 revalidation)* [P1]
* **Goal:** keep the display-list reuse optimization correct once not everything moves
  with one scroll offset.
* **Scope:** `DocumentPainter` retains `display_list_` across frames and remembers
  `display_list_scroll_y_` — i.e. it assumes the entire painted result translates by a
  single scroll delta. 10.1.1 and 10.2.1 both break that assumption by construction: a
  fixed element must *not* translate, and a nested scroll container translates by its
  own offset. Decide and implement the model — most likely per-scroll-container
  (and viewport-anchored) display-list groups, each with its own offset applied at
  replay — and state the invalidation rule in the code.
* **Acceptance:** scrolling a page with a fixed header and a nested scroll pane
  produces correct pixels with the display list retained; forcing a full rebuild
  produces identical output (a differential test against the un-retained path).
* **Tests:** a retained-vs-rebuilt display-list equivalence test across scroll deltas.
* *Filed at the 2026-08-02 kickoff triage. **This is the story most likely to be
  discovered late and painfully**: nothing in 10.1.1 or 10.2.1's acceptance criteria
  forces anyone to look at the retained list, and the failure mode is smeared or stale
  pixels that only appear while scrolling — exactly the shape that gets misdiagnosed
  as a positioning bug. Note that the display list is also the M14 compositor's
  foundation, so getting the grouping model right here pays twice.*

### 10.4 - Layout Model Correctness

* **Story 10.4.1: A Real Intrinsic-Sizing Signal (T-LAYOUT-INTRINSIC-SIZE-CONSTRAINT-1)**
  [P2] — **foundational**
* **Goal:** replace the "lay children out at a huge sentinel width and read the
  result back" idiom with an explicit max-content/min-content measurement mode, so
  measurement code never has to *infer* that it is measuring from a suspiciously
  large width.
* **Scope:** *Verified 2026-08-02 — the sentinel has spread to five sites, one more
  than the original scope line listed.* The engine simulates unbounded space with
  `kInlineAtomicLayoutWidth`/`kIntrinsicMeasureWidth` = **100000px** in
  `block/BlockBox.cpp:29`, `flex/FlexBox.cpp:23` and **`flow/InlineBox.cpp:18`**, then
  detects the probe downstream by threshold: `table/TableColumnLayout.cpp:86` treats
  `available_width >= 20000` as auto, and
  `geometry/metrics/ReplacedElementUtils.h:47` treats a `percent_basis >= 20000` as
  indefinite. `BlockBox.cpp:147` even branches `text-align` on it. That threshold is a
  proxy for a signal the layout API does not carry. Thread a
  `SizeConstraint { Definite, MinContent, MaxContent }` through `RenderObject::layout`
  and the flow helpers so percentage and `auto` resolution branch on the real mode,
  and retire the magic constants.
* **The probe now leaks into a USED value on a live page — this is the story's proof
  case.** Reported 2026-08-05 from novinky.cz:
  `<span class='c_bq' rect=(598,418.26 100000x24) display=inline-block width=100%`.
  A box literally 100000px wide. The mechanism is exact and worth reading before
  starting: `BlockBox::layout_inline_block` early-returns
  `if (style && style->width.has_value())`, skipping the shrink-to-fit clamp on the
  reasoning that an author width is authoritative. That holds for `width: 200px`.
  It is catastrophic for `width: 100%`, because the percentage is indefinite under
  an intrinsic pass, so the box falls back to "fill available" — and available *is*
  the 100000px probe. **Note precisely what is wrong: the check asks whether the
  STYLE has a width, when the question is whether the width RESOLVED to a definite
  value.** That distinction is unaskable today and is exactly what `SizeConstraint`
  makes expressible, which is why this is the root fix and not another threshold.
  *Verified pre-existing, not a regression: no layout file changed on the
  milestone/10 branch. Newly visible — the same pattern already recorded on
  `T-CRASH-IMAGE-HEAVY-PAGE-1`, where making rendering more correct surfaced layout
  bugs that missing pixels had been hiding.*
* **Acceptance:** intrinsic measurement is requested explicitly, no sizing decision
  keys off a hard-coded ~20000/100000 constant, the novinky.cz `c_bq` case above
  resolves to its real containing block instead of 100000px, and the existing
  balloon-prevention tests still pass.
* **Tests:** the current shrink-to-fit / table-intrinsic / replaced-percent
  regression suite stays green against the new signal.
* *Filed 2026-07-23 — the user flagged the `>= 20000` guard as "feels like a gap
  even though it's needed." It is: a shared architectural shortcut, not a new bug.
  The symptom fixes `T-LAYOUT-SHRINK-TO-FIT-1` and
  `T-LAYOUT-TABLE-INTRINSIC-BLOCK-1` patched specific ballooning; this is the root.
  Do it early: 10.4.2, 10.4.3 and 10.4.5 all get simpler, and it subsumes
  `T-CSS-REPLACED-PERCENT-INLINE-1`'s missing-context problem.*
* **Do not pair with 10.10.1** (`T-DOM-STYLE-COUPLING-1`) in one pass — both touch
  every layout read site.

* **Story 10.4.2: Propagate Definite Containing-Block Heights
  (T-CSS-PERCENT-HEIGHT-PROPAGATE-1)** [P2]
* **Goal:** make `height: N%` resolve against a block ancestor that has a definite
  height.
* **Scope:** `FlowLayout::layout_block_child` (`src/layout/flow/FlowLayoutUtils.cpp`)
  hard-codes the child's `bounds.height = 0.0f`, so a block child never receives a
  containing-block height; `resolve_height_constraint` then ignores the percentage
  and the replaced-element path correctly treats it as `auto`, even when the parent
  *does* have a definite height that was lost in transit. Thread the parent's
  definite content height down as `bounds.height`, leaving it 0 when the parent
  height is auto (percentages stay indefinite, per CSS). This is the missing half of
  8.5.1: percentage *width* resolves because the containing block's width is always
  known at layout time; percentage *height* does not.
* **Acceptance:** `<div style="height:200px"><div style="height:50%">` is 100px, and
  an `<img style="width:100%;height:100%">` in a fixed-size cell fills it rather
  than merely degrading via its intrinsic ratio.
* **Tests:** block + replaced percent-height layout tests.
* *Filed 2026-07-23 from M8.5 in-app testing (a `height:100%` icon rendered 44×100
  instead of 44×44). Related: 10.4.1, 10.4.4, 10.4.5.*

* **Story 10.4.3: Percentage Sizing For Inline Replaced Elements
  (T-CSS-REPLACED-PERCENT-INLINE-1)** [P2]
* **Goal:** make `width:100%` / `max-width:100%` resolve on a default
  (inline/inline-block) `<img>`, not only a block-level one.
* **Scope:** `RenderImage`/`RenderSvg::measure_inline` call `compute_layout_size`
  with no containing-block basis, so every percentage on an inline replaced element —
  including the ubiquitous responsive `img { max-width:100% }` idiom — collapses to
  its bare magnitude (`max-width:100%` becomes `max-width:100px`). The caller (the
  inline line builder, driven from `BlockBox::layout`) does know the containing
  block's content width; thread it through `IInlineParticipant::measure_inline`
  (touches InlineBox/InlineBlockBox/TextBox/RenderImage/RenderSvg) — **or fold it
  into 10.4.1**, which is the same missing-context problem and would carry the
  definite-vs-probe distinction for free.
* **Acceptance:** an inline `<img style="width:100%">` in a 40px block is 40px wide,
  and `max-width:100%` clamps to the container instead of 100px.
* **Tests:** inline replaced sizing tests.
* *Filed 2026-07-23 from the M8.5 external review. NOT a regression — the inline
  path used the same fallback before 8.5.1; the block/flex paths that the seznam
  icons needed do resolve.*

* **Story 10.4.4: `aspect-ratio` Box Sizing (T-CSS-ASPECT-RATIO-1)** [P3]
* **Goal:** derive one box dimension from the other plus a ratio.
* **Scope:** `aspect-ratio` warns "unsupported". When one axis is definite and the
  other is `auto`, compute the auto axis from `width/height = ratio`. Parse the
  property and apply it in box + replaced sizing after the definite axis is known.
  Note that 8.5.1 already implemented *intrinsic* aspect-ratio preservation for
  replaced elements (CSS 2.1 §10.3.2) including re-derivation after box-sizing and
  min/max clamps — this story is the *author-specified* ratio, and should reuse that
  machinery rather than duplicate it.
* **Acceptance:** a box with `width:200px; aspect-ratio:2/1` resolves to 100px tall;
  a replaced element with a ratio and one definite axis sizes the other.
* **Tests:** box + replaced sizing tests.
* *This is the modern replacement for the hack in 10.4.5; do 10.4.5 first (real pages
  still ship the hack) but implement both.*

* **Story 10.4.5: Percentage Padding — The Aspect-Ratio Box
  (T-CSS-PERCENT-PADDING-1)** [P1]
* **Goal:** let a container reserve space for content it does not contain, which is
  how every video player and most responsive embeds are built.
* **Scope:** *Verified 2026-08-02: percentage padding is handled nowhere — not in the
  property parser, not in layout.* The canonical pattern is a container with
  `padding-top: 56.25%` (9/16) and a child at `position:absolute; width:100%;
  height:100%`: the padding reserves a 16:9 box in flow, the child fills it.
  **Percentage padding resolves against the containing block's WIDTH — for
  `padding-top`/`padding-bottom` as well as left/right**, which is the whole trick and
  the part that is easy to implement wrongly. Parse percentage padding, resolve it
  against the containing-block width in `FlowLayoutUtils`, and include it in the box's
  flow height. Percentage *margins* resolve the same way and should ride along.
* **Acceptance:** a `<div style="padding-top:56.25%">` inside a 588px column is
  330.75px tall in flow, and an absolutely-positioned child fills it without
  overlapping the content that follows.
* **Tests:** layout tests for percentage padding on each side, and one reproducing the
  player shape (zero-content container + absolute child + following text).
* *Filed 2026-07-30 from a live novinky.cz article where the video poster painted over
  three paragraphs. The inspect output is the whole story: `<img> rect=(42,254
  588x330.75) position=absolute width=100% height=100%` — the image is correctly OUT
  OF FLOW so it reserves nothing, and the container that should have reserved 330.75px
  reserved nothing either. Note 330.75 = 588 × 9/16 exactly: `height:100%` degraded to
  auto and the image sized itself from its own intrinsic ratio, which is 10.4.2 — the
  two are the same page's bug from two directions. **Not a regression from
  `T-RESOURCE-REF-1`:** an absolutely-positioned element never contributed to flow
  height. What changed is that the poster now paints reliably, so a long-standing
  layout gap became visible — worth remembering as a class, since making rendering
  more correct surfaces layout bugs that were previously hidden by missing pixels.*

* **Story 10.4.6: `object-position`** [P3]
* **Goal:** honor the companion property to `object-fit`, instead of always centring.
* **Scope:** deferred from M8.5's `object-fit` work because the `Value` struct is
  single-valued and a two-value position needs its own sub-struct and parser;
  `ObjectFitUtils.h` records the centred default. Add the two-value parse and apply it
  in the replaced-element placement path.
* **Acceptance:** `object-fit:cover; object-position:top left` anchors the visible
  crop to the top-left instead of the centre.
* **Tests:** replaced-element placement tests per position keyword/percentage.
* *Was sitting in the unscheduled list with "pick up with M10's replaced-element
  work"; scheduled here at the 2026-08-02 triage. Cheap, and 10.4.x is the replaced
  work it was waiting for.*

### 10.5 - CSS Correctness

* **Story 10.5.1: Unsupported Selectors Must Drop The Rule
  (T-CSS-SELECTOR-UNSUPPORTED-DROP-1)** [P1] — **foundational**
* **Goal:** make a selector the engine cannot faithfully evaluate match *nothing*,
  as CSS requires, instead of matching *more* than the author wrote.
* **Scope:** `Parser::parse_simple_selector` recognizes exactly four pseudo-classes
  (`:hover`, `:active`, `:focus`, `:visited`) and **silently discards every other
  one**, keeping the rest of the compound. Per CSS Syntax, an invalid or unsupported
  selector invalidates the whole rule. Three consequences, all verified against the
  build on 2026-07-24:
  - **over-match** — `div:first-child { … }` becomes plain `div` and styles *every*
    div (confirmed: the second div received the rule);
  - **inverted match** — because the tokenizer also drops parentheses
    (`T-CSS-PAREN-TOKENS-1`), `a:not(.hidden) { … }` parses as `a.hidden` and styles
    exactly the elements the author excluded (confirmed);
  - **pseudo-element leakage** — `p::before { … }` degrades to `p`, so declarations
    meant for a generated box land on the real element.
  Add a validity flag to the selector parser (unknown pseudo-class, unknown
  pseudo-element, or a functional pseudo whose arguments cannot be parsed ⇒ invalid)
  and skip such rules at `parse_one_rule`, ideally recording them through
  `CompatibilityWarnings` so the gap is visible rather than silent.
* **Acceptance:** `div:first-child`, `a:not(.hidden)`, and `p::before` rules apply to
  no element until each is genuinely implemented; the four supported pseudo-classes
  are unaffected.
* **Tests:** selector-parser validity tests per shape + a style test that the rules
  match nothing.
* **Related oddity to settle in the same pass:** a selector that *starts* with `:`
  is not a selector-start token, so `:root { … }` falls through the recovery path,
  the bare `:` is consumed, and the remainder parses as a **tag selector `root`** —
  which is the exact name of the HTML parser's synthetic wrapper element. So `:root`
  works today entirely by coincidence (verified: `:root{font-size:20px; --pad:7px}`
  correctly reaches every element by inheritance). Whatever this story does about
  validity **must keep `:root` working on purpose**, as a real pseudo-class matching
  the document root element. **Coupled to 10.0.1**, which changes what the root
  element *is*; do them adjacently and re-test `:root` after each.
* **Expect a visible regression, and say so up front.** Making bad rules match nothing
  will make some pages look *worse* than they do now, because a wrongly-applied rule
  sometimes happens to help. That is correct behaviour and the right trade
  (`feedback_prefer_correctness_over_compat`), but it means: re-baseline any snapshot
  harness immediately after this story, not later, or every subsequent story inherits
  a red baseline. **Consider implementing the cheap structural pseudo-classes
  (`:first-child`, `:last-child`, `:nth-child()`, `:not()`) in the same milestone** —
  10.5.2 gives you the parentheses, and they are the ones real pages lean on hardest.
  File as `T-CSS-STRUCTURAL-PSEUDO-1` if it does not fit this story.
* *Filed 2026-07-24 from the M8 pre-merge review. Pre-existing, not introduced by
  M8, but it belongs early here: contemporary CSS leans on `:not()`, `:nth-child()`,
  `:first-child`, and `::before`/`::after` constantly, so the engine currently does
  not merely miss those rules — it applies them to the wrong elements. Until it is
  fixed, every other layout fix in this milestone is measured against a cascade that
  lies.*

* **Story 10.5.2: Tokenize Parentheses (T-CSS-PAREN-TOKENS-1)** [**P2** — promoted]
* **Goal:** parse CSS functional notation with correct boundaries, so
  `grid-template-columns: repeat(2, 1fr) 100px` (repeat not last) and `minmax()`
  work.
* **Scope:** *Verified 2026-08-02: no `LParen`/`RParen` token exists anywhere in
  `src/style`.* The CSS tokenizer *drops* `(`/`)` (only `url(...)` is special-cased),
  so functions cannot be delimited — the grid MVP works around this by having
  `repeat()` greedily consume the rest of the track list. Emit `LParen`/`RParen`
  tokens (or capture the raw value span) and update the paren-agnostic consumers —
  `parse_calc`, colour functions, `read_one_grid_track`,
  `parse_grid_track_list_text` — to honor them; then support `repeat()` anywhere and
  add `minmax(min, max)`.
* **Acceptance:** `repeat(2, 1fr) 100px` yields 3 tracks and `repeat()` may appear
  before other tracks; `minmax(100px, 1fr)` clamps correctly.
* **Tests:** parser + grid layout tests.
* *Filed 2026-07-16 as a grid follow-up from `T-LAYOUT-GRID-1` (M6): the
  `// repeat() must be the last track-list component` limitation in CssParser is a
  symptom of the dropped-parens tokenizer, not a grid-specific one. Fixing it
  centrally also cleans up `calc()` and colour-function parsing.*
* **Blocks:** 10.5.1 (validating functional pseudo-classes) and 10.6.2
  (`grid-template-areas`). **Also blocks var() fidelity:** with parens dropped,
  `font-family: var(--x), georgia` (a family list after the var) is indistinguishable
  from `var(--x, georgia)` (a var fallback); the font-family var path shipped in M8.5
  necessarily reads it as the fallback form, so trailing families are dropped when the
  var resolves. Only real paren tokens can disambiguate.
* **Promoted P3 → P2 at the 2026-08-02 triage and moved to the front of the execution
  order:** the 2026-07-26 text already said "consider promoting"; three separate
  stories now block on it, so the decision is made.
* **Do not schedule alongside 10.5.4** — both rewrite `CssParser.cpp` for unrelated
  reasons.

* **Story 10.5.3: Centralize Computed Length Resolution (T-CSS-LENGTH-RESOLVER-1)**
  [P3] *(refactor)*
* **Goal:** make every CSS length consumer use one typed resolver instead of
  repeating unit switches.
* **Scope:** grid tracks, shadows, legacy `clip`, transform token parsing, and
  background identifier shorthands still decode px/em/rem independently even though
  ordinary properties now share `LengthResolutionContext`. Move those value shapes
  onto the same typed conversion API without changing behavior.
* **Acceptance:** adding a future absolute or font-relative unit changes one
  resolver rather than ApplyLayout + ApplyBackground + ApplyText.
* **Tests:** the existing parser/style length matrix stays green.
* *Filed 2026-07-24 while completing `rem`: threading the root-font context exposed
  shotgun unit handling across string-backed shorthands. Note that 10.2.x adds a new
  length context (viewport-relative units make sense once fixed positioning exists);
  if `vh`/`vw` get implemented here, do it through this resolver, not beside it.*

* **Story 10.5.4: Route `consume_declaration` Value Parsing Through The Registry
  (T-CSS-DECL-DISPATCH-1)** [P2] *(refactor)*
* **Goal:** cut the single highest-complexity function in the tree down to a thin
  dispatcher.
* **Scope:** `Css::Parser::consume_declaration` (`src/style/parser/CssParser.cpp`)
  is **CCN 206 / 486 NLOC** — by far the worst hotspot (next is 117). Despite the
  Phase-4 property registry, it still parses most shorthands
  (margin/padding/outline/background/font/grid/transform/gap) and many longhands
  inline via if/else chains, two switches, and ~20 `parse_*` helpers, so every new
  property's value grammar means another branch here. Give each shorthand/longhand
  value parser a named function and dispatch through the registry `ParserHook` (or a
  shorthand-expander table).
* **Acceptance:** `consume_declaration` drops below ~CCN 40; adding a property's
  value parsing is a registry/table edit.
* **Tests:** existing `CssParser`/registry tests stay green (behavior-preserving).
* ***Riskiest refactor in the tree; do NOT attempt near a release.*** *Sequence it
  early in the milestone, not late, and not alongside 10.5.2 (which touches the same
  file for a different reason).* **Concretely: land 10.5.2 first, then this, then
  everything else that adds a property.** M10 adds `position:fixed/sticky`,
  `aspect-ratio`, percentage padding, `inset`, `object-position`, `align-self`,
  `align-content`, `flex-flow`, `grid-template-areas`, `border-collapse` and
  `border-spacing` — eleven new value grammars. Doing this refactor *after* them
  wastes the benefit; doing it before makes each of them a table edit.

### 10.6 - Flex and Grid Completion

*10.6.1 and 10.6.2 close the seznam.cz modern-portal gaps that M8.5 explicitly left
open; 10.6.3 and 10.6.4 were filed while completing `T-DDG-LAYOUT-1` (M6), which
shipped row wrap and a font-metric baseline approximation and deferred the rest.*

* **Story 10.6.1: Flex Alignment Surface (T-CSS-FLEX-ALIGNMENT-2)** [P2]
* **Goal:** complete the flex alignment surface M6's v1 left out.
* **Scope:** M6 shipped direction, basic `align-items`/`justify-content`, and row
  wrap, but `align-self` (per-item cross-axis override), `align-content`
  (multi-line packing), `justify-self`, and the `flex-flow` shorthand are all
  dropped (each warns "unsupported"), and FlexBox ignores `row_gap`/`column_gap`
  even though the fields exist on `ComputedStyle` (added for grid). On seznam these
  no-ops collapse flex rows so items pile at main-start and lose their spacing. Add
  the missing fields to `ComputedStyle`, parse them (expand `flex-flow` to
  direction+wrap), and apply in `FlexBox`.
* **Acceptance:** an item with `align-self:flex-end` moves independently of its
  siblings, a wrapped container honors `align-content`, and `gap` spaces items.
* **Tests:** flex layout tests.

* **Story 10.6.2: Full Grid — Template Areas, Named Areas, Auto-Placement
  (T-CSS-GRID-TEMPLATE-AREAS-1)** [P2]
* **Goal:** lay out grids defined by named areas and auto-flow, not just explicit
  numeric tracks.
* **Scope:** the grid MVP shipped explicit `grid-template-columns/rows` placement,
  but `grid-template`/`grid-template-areas`, `grid-area: <name>`, line-name
  resolution, and auto-placement of un-positioned items are all missing (each warns
  "unsupported"); seznam builds whole page sections with `grid-template-areas`, so
  they collapse to a single stack. Parse the area/template grammar, resolve named
  areas to line ranges, and implement auto-flow placement.
* **Acceptance:** a container with `grid-template-areas` + children using
  `grid-area:<name>` places each child in its named region, and un-placed children
  auto-flow.
* **Tests:** grid layout tests over named areas + auto-placement.
* **Depends on 10.5.2** (real `repeat()`/`minmax()` tokenizing) — real templates use
  them. *The single biggest layout item in the seznam cluster.*

* **Story 10.6.3: Column-Direction Flex Wrap (T-LAYOUT-FLEX-WRAP-COL-1)** [P2]
* **Goal:** support `flex-wrap` for `flex-direction: column` containers, which M6
  only models for rows.
* **Scope:** FlexBox line-breaking against a definite column main size (height) and
  placing wrapped lines as side-by-side columns, with the container cross size
  (width) growing to fit.
* **Acceptance:** a column flex container with a fixed height and enough items wraps
  into multiple columns instead of one overflowing column.
* **Tests:** flex layout tests.

* **Story 10.6.4: Accurate Flex Baseline From Nested Content
  (T-LAYOUT-FLEX-BASELINE-2)** [P3]
* **Goal:** derive a flex item's baseline from its first in-flow line box rather
  than approximating from the item's own font metrics.
* **Scope:** expose a first-baseline query on RenderObject/line boxes and have
  FlexBox `align-items: baseline` use it (also covers column cross-baseline).
* **Acceptance:** an item whose text lives in a nested child aligns on that child's
  baseline.
* **Tests:** flex baseline tests.

### 10.7 - Inline, Table, and Legacy Gaps

* **Story 10.7.1: Inline Horizontal Margins + Inter-Element Whitespace
  (T-CSS-INLINE-SPACING-1)** [P2]
* **Goal:** put visible space between adjacent inline elements, from both
  `margin-left`/`margin-right` on inline boxes and collapsed source whitespace.
* **Scope:** inline links laid out side by side currently abut with no gap — the M7
  `example.dev/todo` filter bar rendered as "AllActiveCompleted" (worked around
  there with a flex row, whose *item* margins are honored). Two sub-gaps: horizontal
  margins on inline boxes are ignored by the inline line builder, and whitespace-only
  text between inline elements is dropped instead of collapsing to a single space.
* **Acceptance:** `<a>` links separated by whitespace and/or `margin-right` show a
  gap.
* **Tests:** inline layout tests.
* **On the gate path:** old.reddit's per-post link rows (`permalink | save | hide |
  report`) and Wikipedia's category footers are both whitespace-separated inline
  links. Promote to P1 if the gate sweep shows them running together.

* **Story 10.7.2: `border-collapse` / `border-spacing`
  (T-CSS-TABLE-BORDER-MODEL-1)** [P3]
* **Goal:** honor the two table border-model properties instead of always rendering
  the separated model at a fixed gap.
* **Scope:** both warn "unsupported". Implement `border-collapse:collapse` (shared
  single border between cells — the more common request) and `border-spacing`
  (explicit gap in the separated model) in the table layout/paint path.
* **Acceptance:** a `border-collapse:collapse` table draws one border between
  adjacent cells; `border-spacing:Npx` sets the separated-model gap.
* **Tests:** table layout + paint tests.
* *Appears widely — HN, seznam and every Wikipedia infobox/wikitable hit it — but low
  visual impact next to the sizing/positioning items.*

* **Story 10.7.3: Legacy Presentational Tags (T-HTML-PRESENTATIONAL-TAGS-1)** [P2]
* **Goal:** give legacy presentational elements their intended box and decoration
  instead of rendering them as generic unstyled blocks.
* **Scope:** *Verified 2026-08-02: `center` is not in `kKnownTags`
  (`src/html/HtmlTagMetadata.h:57`).* `<center>` and `<u>` warn as "Unsupported HTML
  Tag" and fall through to the generic `display:block` default — so `<center>` does
  not center (HN wraps its whole `#hnmain` in it, so the page renders left-hugging)
  and `<u>`, being laid out as a block rather than inline, both loses its underline
  **and breaks the surrounding inline text flow**. Add them to `kKnownTags` and give
  them UA defaults in `StyleDefaults::apply_user_agent_defaults` — `<center>` →
  `display:block; text-align:center`, `<u>` → `display:inline` + underline (mirror the
  `<a>` branch's `underline` set) — routed through the same `ComputedStyle` fields
  real CSS uses so a page's own CSS still overrides them; the sibling legacy tags
  (`<s>`/`<strike>`/`<small>`/`<big>`/`<tt>`/`<sub>`/`<sup>`/`<mark>`) are the same
  shape and can ride along.
* **Acceptance:** HN's top-level content centers and any inline `<u>` renders
  inline+underlined without breaking its line.
* **Tests:** style-default tests asserting the display/text-align/underline for each,
  plus a layout check that `<u>` stays inline.
* *Filed 2026-07-22 from the HN sidetour; re-homed M9 → M10 at the 2026-07-30
  re-triage because M10 owns both the inline box model and the UA defaults. See
  `doc/conformance/html_tag_support.md` for the full tier model.*

### 10.8 - Resources and Paint

* **Story 10.8.1: lunasvg Rejects The Inline `<svg>` Markup We Hand It
  (T-SVG-INLINE-RENDER-1)** [P2] — **investigation first, fix second**
* **Goal:** render the inline SVG that real pages embed, instead of dropping roughly
  eight icons per page.
* **Scope:** `DocumentResources::update_svg_resources` re-serialises each inline
  `<svg>` element (`serialize_svg_node`) and asks the decoder to render it; lunasvg
  returns null for a good share of them, so the icon is simply absent. `xmlns` is
  already synthesised by the serialiser, so that is NOT the cause and the real one is
  unknown. Start from the `[image] lunasvg could not load svg (N bytes): <prefix>`
  line added 2026-08-02 (DEBUG level, so run with `-LogLevel DEBUG`), which prints the
  exact markup that failed. Candidates in order: entity or namespace handling in
  `serialize_svg_node` (**note 10.0.2 may change this outright** — sequence after it);
  `<use href="#id">` references to defs outside the serialised subtree (very common in
  icon sprites, and unfixable by serialisation alone since the target lives elsewhere
  in the document); and SVG features lunasvg does not implement.
* **Acceptance:** the failing markup is identified and either serialised correctly or
  reported as a named renderer limitation with a ticket of its own.
* **Tests:** a decoder test per markup shape found, built from the real captured
  markup rather than invented.
* **Also fix while here:** the whole set is re-serialised and re-decoded on **every**
  render-tree rebuild — wasted work proportional to page complexity, and on the same
  hot path as 10.9.1. Cache by element identity once the correctness question is
  settled.
* *Filed 2026-08-02 after two rounds of narrowing. The count fell from 830 to 72 per
  sweep once file-level SVG sniffing was fixed; the remainder was identified as inline
  SVG by its signature in the log — exact groups of eight, repeating immediately after
  "render tree build". Wikipedia's UI is built out of inline SVG icons, so this is on
  the gate path.*

### 10.9 - Responsiveness and Lifecycle

* **Story 10.9.1: A Big Stylesheet Freezes The Window For Over A Second
  (T-PERF-STYLE-APPLY-1)** [P1]
* **Goal:** stop a large real page locking the UI hard enough that the close button
  does not respond.
* **Scope:** measured on lemonde.fr (2026-08-02, `logs/log-260802-133723.log`): a
  949 KB document with **2676 CSS rules** produces `style apply ms=884`,
  `layout ms=307`, and a combined `stylesheet update ms=1215` — and because style and
  layout run on the UI thread, the window is unresponsive for that whole time. The
  user reported clicking close and nothing happening until it finished.
  **The bottleneck is NOT yet proven and must be measured before anything is
  optimised.** Two candidates are visible in the same log: (a) selector matching, 2676
  rules against every element with no rule-set indexing — the standard fix is a
  hash-bucketed rule index keyed on the rightmost simple selector; and (b)
  `resolve_font_family` in `TextStyleUtils.h`, which re-splits and re-scans the raw
  `font-family` string on **every call** — the compatibility summary for that page
  reads `5376 occurrences, 3 unique`. (b) is obviously wasteful and cheap to memoise
  but is unlikely on its own to account for 884 ms, so fixing it without measuring
  first would be treating the symptom that was easiest to see.
* **Acceptance:** the same page's `style apply ms` drops by an order of magnitude, and
  the window stays responsive during load.
* **Tests:** a perf assertion over a large-stylesheet fixture, in the spirit of the
  layout-pass counters.
* **Depends on 10.0.3** (log timestamps) for honest measurement. **Interacts with
  10.5.1:** a rule index keyed on the rightmost simple selector is far easier to build
  once invalid selectors are dropped rather than silently truncated to their tag part —
  do 10.5.1 first.
* *Filed 2026-08-02 from the M9 live sweep. Distinct from `T-PERF-LAYOUT-INCREMENTAL-1`
  (M13), which is about re-running the whole pipeline per INTERACTION; this is the cost
  of the FIRST pass, which that story does not address and which no amount of
  invalidation would help. **Kept in M10 rather than deferred to M13** because both
  gate pages are large-stylesheet sites and "renders correctly" is not a meaningful
  claim about a page that locks the window while doing it — an unresponsive window
  reads as a crash.*

* **Story 10.9.2: History and Document-Lifecycle Baseline** *(the roadmap's item;
  written up as a story at the 2026-08-02 kickoff, as the previous checklist
  instructed)* [P1]
* **Goal:** make back/forward/reload through a real browse session structurally sound,
  so M12's SPA navigation is built on something that does not leak.
* **Scope:** the roadmap states this as "back/forward/reload with a stable document
  lifecycle (no leaks, no dangling `string_view`)". Concretely: audit and pin down what
  a document swap must release and in what order — arena, `ResourceStore` entries, the
  QuickJS per-document state (9.0.2 made per-document teardown load-bearing for
  in-flight fetches), pending timers and rAF callbacks, event listeners, and the
  retained display list (10.3.2). The `string_view` hazard is specific and worth
  naming: the DOM is zero-copy over the source buffer, so **any** view that outlives
  its document's buffer is a use-after-free of exactly the class M9 already paid for
  once (`T-RESOURCE-REF-1`). Establish the invariant, then enforce it with a test that
  drives a multi-page browse session with back/forward/reload and asserts documents,
  arenas and script contexts are actually destroyed.
* **Acceptance:** a scripted browse session (N forward navigations, back, forward,
  reload, back to the start) ends with document/arena/script-context counts back at
  baseline; no `string_view` in a surviving structure points into a released buffer.
* **Tests:** a lifecycle test with live-object counters, plus one navigating away with
  an in-flight fetch, a pending timer and a registered rAF callback outstanding.
* **This is a gate:** the old.reddit proof is stated as a *browse session*, not a page
  load. **Do it before 10.3.2** — the retained display list becomes another thing the
  lifecycle must release, and it is easier to add to a stated invariant than to
  retrofit one.
* **Consider running it under ASan on the Linux CI leg** if the fixture harness allows;
  this story's whole subject is the bug class ASan is best at.

* **Story 10.9.3: `cannot read property 'indexOf' of undefined`, 41 Times In One
  Session (T-JS-UNDEFINED-PROPERTY-SWEEP-1)** [P1] — **investigation**
* **Goal:** find which property this engine returns `undefined` for, and give it the
  shape real pages assume.
* **Scope:** the 2026-08-02 sweep produced **41** identical
  `[error] [js] TypeError: cannot read property 'indexOf' of undefined`, plus siblings
  (`'charAt' of undefined`, `'getAttribute' of undefined`, `'0' of undefined`). They
  arrive as `[error] [js]`.

  **Investigation log — 2026-08-03. Two of this story's own premises were wrong.
  They are corrected here rather than deleted, because each one cost a round trip.**

  - ~~"They arrive as `[error] [js]` rather than `[warn] [script] eval failed`, so
    they fire from **timers and event handlers**, not top-level script — which is
    why the page half-works and then stops."~~ **Wrong, and it was the load-bearing
    inference.** `[error] [js]` is `js_console_log` at `ConsoleLevel::Error` — it is
    the **page's own `console.error`**. The page catches these itself and logs them.
    They are not engine-reported uncaught exceptions, and nothing about the tag
    implies a timer.
  - ~~"`navigator` is not the culprit."~~ The conclusion held, but it was an
    assumption and is now *evidence*: a reporting trap on unknown `navigator`
    property reads (added 2026-08-03) fires **twice**, for `webdriver` alone — not
    41 times. Navigator is excluded.
  - **Timing, from the timestamps 10.0.3 added:** all 41 land between 3.803s and
    3.807s — **5 milliseconds**, inside a single `deferred run_scripts ms=7.8964`
    pass. That is one loop erroring per iteration, not a retry over time, and it
    contradicts the "timers and handlers" reading on its own.
  - **Reproduction is exact:** `https://www.wafer.ai/blog/kimi-k3-mi355x`. The
    2026-08-02 sweep reached it; the 2026-08-03 sweep did not. **Any count compared
    across those two logs is meaningless** — a number that fell because the page was
    never loaded says nothing, and it briefly looked like a fix.

  **ROOT CAUSE FOUND AND FIXED 2026-08-03; verified live.** Adding the stack to
  `console.error` named it on the first load:

  ```
  TypeError: cannot read property 'indexOf' of undefined
      at c (/cdn-cgi/scripts/.../cloudflare-static/email-decode.min.js:1:538)
  ```

  Cloudflare's email decoder walks the page's anchors and tests
  `a.href.indexOf('/cdn-cgi/l/email-protection')`. **There was no reflected `href`
  property on elements** — only `getAttribute` — so `a.href` was `undefined` and
  every anchor threw. 41 anchors, 41 errors, one `run_scripts` pass. Fixed by
  reflecting `id`/`title`/`name`/`type`/`alt`/`href`/`src` on Element, with
  `href`/`src` resolving to an absolute URL on read per the DOM. **Verified on the
  reproduction page: 41 → 0.** That script runs on a large share of the web, so this
  was never one site's problem.

  **This is the fourth instance of one shape** — `document.body`, `window.console`,
  `location.pathname`, now reflected attributes. The object exists, the members do
  not. Worth stating as a standing lesson: *an undefined property is not a degraded
  feature; it throws at the use site and takes the caller with it.* The engine has no
  telemetry that can see it (the fail-soft stubs observe globals that get CALLED),
  which is why all four were found by reading logs rather than by the instrument
  built to find them. **A property-level equivalent is still unbuilt and still
  wanted** — see the note on `T-DOM-DOCUMENT-BODY-1`.

  **Left open, filed separately** — same family, different causes, and deliberately
  not folded in because this story's subject was the 41:
  `T-JS-UNDEFINED-PROPERTY-RESIDUE-1`.
* **Acceptance:** the error count for a repeat sweep of the same sites drops to zero or
  names a genuinely-absent API instead.
* **Tests:** a binding test per property corrected.
* **Why it is in a layout milestone, stated plainly:** it is not layout work and does
  not belong to M10's theme. It is here because **you cannot judge whether Wikipedia
  desktop "renders" while 41 unexplained script deaths per session are outstanding** —
  a page whose script dies half-way lays out a half-built DOM, and every layout bug
  reported against it is suspect. Treat it as a **time-boxed spike run early** (find
  the property, fix the shape, stop); if it opens into a larger JS-surface problem,
  file the remainder to M12 and move on rather than letting it consume the milestone.
* *Filed 2026-08-02. Deliberately an INVESTIGATION rather than a guessed fix — the log
  proves the symptom and its frequency but not the property, and guessing would be
  exactly the "wrote a defensive check for a non-bug" mistake already on record. General
  lesson it re-confirms: a stub that exists but has the wrong SHAPE still kills the
  script, so "is it defined" is the wrong question and "does it behave like the real
  one" is the right one.*

### 10.10 - Riding Along (tech debt + hygiene)

*Each of these is a small, low-risk cleanup best paid at its next natural touch
point. They are listed here because this milestone touches the files in question;
**none is a milestone gate**, and none should displace a §10.1–10.9 story.*

* **10.10.1: DOM Node Should Not Point At Computed Style
  (T-DOM-STYLE-COUPLING-1)** [P3] — remove the inward-depends-outward edge
  `core/dom -> style/types`. `DOM::Node` caches a `shared_ptr<ComputedStyle>`, so the
  innermost layer depends on the style layer. Consider a side table
  (node → computed style) owned by the style/engine layer. *Filed 2026-07-17 from the
  `T-ARCH-GUARD-2` package diagram. Touches every computed-style read site — do it
  before M12 multiplies those sites, and **not in the same pass as 10.4.1**.*
* **10.10.2: JS `URL` Polyfill Has The Bug `Core::resolve_url` Already Fixed
  (T-URL-POLYFILL-DIVERGENCE-1)** [**P2** — promoted] — `QuickJSScriptEngine.cpp`'s
  `URLImpl` reimplements URL resolution in JS/regex instead of calling the native
  `Core::resolve_url`, so `new URL('#frag', base)` still drops the base query — the
  exact bug the native path fixed in `05efc9e`. Two resolvers with diverging behavior
  is itself the risk. *Its 2026-07-26 note said to re-check the priority at M10 kickoff
  because M9's fetch work makes URL resolution load-bearing in JS. Checked: it shipped,
  so promote. Also a candidate cause for 10.9.3 — a URL parse returning `undefined`
  where a string is expected is precisely the `'indexOf' of undefined` shape; **check
  this first when starting that spike.***
* **10.10.3: Three Copies Of HTML-Escaping Logic (T-HTML-ESCAPE-DEDUP-1)** [P3] —
  `DocumentScriptHost.cpp` (innerHTML), `DocumentResources.cpp` (SVG), and
  `BookmarkStore.cpp` each hand-roll the same escaping. **Now four:**
  `NetworkErrorPage.cpp` added a fourth copy in M8. One helper in `core/utils`,
  four call sites. *Natural touch point: 10.8.1 touches `DocumentResources.cpp`.*
* **10.10.4: Checkbox-Type Detection Re-Derived (T-CHECKBOX-DETECT-DEDUP-1)** [P3] —
  `BlockBox.cpp`'s `is_checkbox_input` and `StyleDefaults.cpp`'s
  `input_type_is_toggle` re-derive what `DocumentInputUtils::is_checkbox_input_element`
  already exports. *M8 set the precedent by consolidating `is_text_control_tag` into
  one list during the textarea rework. Natural touch point: 10.7.3 edits
  `StyleDefaults`.*
* **10.10.5: Selector Strings Re-Parsed On Every `querySelector`
  (T-QUERYSELECTOR-CACHE-1)** [P3] — `DocumentScriptHost::parse_selector_list`
  re-runs the CSS tokenizer/parser on every call with no cache; a render-on-mutation
  page reparses the same CSS on every keystroke. *Related to
  `T-PERF-LAYOUT-INCREMENTAL-1` (M13) and to 10.9.1, which builds selector-side
  indexing anyway.*
* **10.10.6: Bookmark Store I/O On The Navigation Path
  (T-BOOKMARK-STORE-IO-1)** [P3] — `BookmarkStore::add`/`save` truncate-and-rewrite
  the whole TSV per add, and `ResourceLoader` constructs a fresh `BookmarkStore`
  (re-reading the file) on every `about:bookmarks` navigation instead of reusing
  `BrowserApp`'s loaded instance.
* **10.10.7: Repeated Binding Boilerplate (T-QUICKJS-BINDING-DEDUP-1)** [**P2** —
  promoted] — ~25 binding functions repeat an identical "context lookup → null-check →
  node resolve → delegate" skeleton; `js_token_list_add`/`remove` are identical but for
  the method; the query-selector family shares an arg-validation preamble; `Tab.cpp`
  copy-pastes its history-record guard at 4 sites. *Its note said "if M9 makes it
  worse, promote this". M9 added the fetch/XHR/Headers/Response bindings and the
  fifteen-method `console` on top of it, and **M10 adds ten more bindings in 10.2.2
  alone** — so promote, and do it **before** 10.2.2 rather than after.*
* **10.10.8: Collapse Repeated Field-Parse Block In ExtensionManifest
  (T-EXT-MANIFEST-FIELD-HELPER-1)** [P3] — the same skip-whitespace / match-quote /
  set-error pattern repeats ~7× in `ExtensionManifest.cpp`. *Its original note said to
  bundle with M9's 9.4.1, which has now shipped; **fold this into 10.10.9 instead** —
  a shared JSON reader is the real fix and this is a symptom of not having one.*
* **10.10.9: Two Hand-Rolled JSON Readers In One Directory
  (T-JSON-SHARED-PARSER-1)** [P3] — `ExtensionManifest.cpp` and `FilterRuleSet.cpp`
  each carry their own cursor/`skip_ws`/`parse_string`/`skip_value` set, written
  independently and differing in detail (the manifest one reports offsets, the ruleset
  one does not; escape handling is not identical). Extract one small reader
  (`core/utils/Json.h`) and reimplement both on top of it. *Filed 2026-07-31 during
  9.4.1. The duplication was deliberate then — AGENTS.md says not to refactor
  mid-feature — but two is where it stops being a coincidence. The bug this class
  produces is already on record: the ruleset reader initially abandoned the parse
  mid-object on an invalid field, leaving the cursor off a rule boundary.*
* **10.10.10: Click Handling Can Trigger Two Style/Layout Passes
  (T-INVALIDATION-BUDGET-CLICK-DOUBLE-PASS-1)** [P3] — `DocumentEventRouter`'s
  mouse-down handler calls `Tab::dispatch_click` (which rebuilds if the handler
  mutated the DOM) and then `Tab::refresh_styles_for_interaction` (which rebuilds
  again), so a click that both mutates and changes focus spends two passes on one
  input task. Undercuts 7.4.1's one-pass-per-task guarantee. *Natural touch point:
  10.2.1 rewrites this input path anyway.*
* **10.10.11: Partition The HTTP Cache By Top-Level Site
  (T-NET-CACHE-PARTITION-1)** [P2] — real browsers double-keyed the cache (~2020)
  because a shared cache is a cross-site oracle: a site can time a subresource fetch
  and infer whether you have visited somewhere else. Add the top-level site to the
  cache key alongside method+URL+`Vary`+credentials class (`core/net/HttpCache.h`),
  which means the loader must thread the initiating document's top-level site down to
  `send_request`. Deliberately costs hit rate on genuinely shared assets — the trade
  browsers already made. *Filed 2026-07-29 during 9.3.2.*
* **10.10.12: Key The Cache On The Headers Actually Sent
  (T-NET-EFFECTIVE-REQUEST-HEADERS-1)** [P3] — `INetwork` backends add some request
  headers themselves (notably `Accept-Encoding`, which libcurl sets), so a response
  saying `Vary: accept-encoding` is keyed on the engine's empty value. Either have the
  engine own `Accept-Encoding` explicitly, or have `NetworkResponse` report the
  effective request headers. *Filed 2026-07-29 during 9.3.2, where HNPWA's real
  `Vary: x-fh-requested-host, accept-encoding` made it concrete.*
* **10.10.13: Honor `Accept-CH` Before Sending High-Entropy Client Hints
  (T-NET-CLIENT-HINTS-1)** [P3] — parse `Accept-CH` from responses, remember
  per-origin which hints an origin requested, and only then emit
  `Sec-CH-UA-Full-Version-List`; until then keep sending only the three low-entropy
  hints that ship today. *Pairs with 10.10.12 — both ask whether the cache key matches
  the headers actually sent, and splitting them across milestones is how one gets fixed
  and the other forgotten.*

> **Honest note on 10.10.11–13:** these three are networking, and M10 touches no
> networking code, so the "natural touch point" argument that justifies the rest of
> this section does not apply to them. They are parked here because no milestone after
> M9 owns the network layer, and the alternative is that they rot in an unowned list.
> **If M10 runs tight, cut all three first** — but re-home them deliberately (a
> hardening pass, or M15's profile-data work) rather than dropping them back into an
> unowned backlog.

---

### 10.11 - Release Triage For `v0.10.0` (moved in from `doc/TODOs.md`, 2026-08-17)

*These were open backlog tickets. They are here because each one is required by
an item in "Milestone 10 Done When" above, or breaks a gate page. Everything
else open against M10 on 2026-08-17 was re-homed to M11/M12 — see the triage
note at the end of this section.*

* **Story 10.11.1: An Inline-Block's Descendants Keep The ~100000px Probe
  Geometry (T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1)** [P1] — **release blocker**
* **Goal:** make the subtree of a shrink-to-fit box agree with the width that box
  actually ended up at.
* **Scope:** `InlineBlockBox::measure_inline` lays the box out once at
  `kInlineAtomicLayoutWidth` (100000px) with `SizeConstraint::MaxContent`, records
  the shrink-to-fit result, and `apply_inline_fragment` then writes the final width
  into **`m_rect` only**. No second layout pass happens, so every descendant keeps
  the rect it got at the probe: a block-level child that stretched to fill 100000px
  stays 100000px wide. The box itself is right and everything inside it is wrong,
  which is why it survived. Reproduced minimally as
  `<div style="display:inline-block"><ul><li>hello</li></ul></div>` at an 800px
  viewport: **`col=52, list=100000, item=100000`**. `InlineBox::measure_inline` has
  the identical structure for an inline with insets — check it in the same story
  rather than fixing one copy (`AGENTS.md` dedupe rule). Descendant backgrounds and
  borders paint 100000px wide, `text-align` centres against 100000, visual overflow
  makes the document scroll range enormous, and hit-testing claims the whole strip.
  Fix per the CSS model: shrink-to-fit determines a width, then the box is laid out
  AT that width.
* **Acceptance:** no descendant of an inline-block has a rect wider than the
  inline-block's content box; the old.reddit footer's `<li>` measures its column
  rather than 99969px.
* **Tests:** the minimal fixture asserted on the DESCENDANT width (the parent
  already passes today), a nested inline-block, an inline-with-padding case, and a
  paint/overflow assertion so the regression is caught at the observable.
* **Why it blocks the release:** two Done-When items. *"No sizing decision keys off
  a hard-coded ~20000/100000 constant"* — story 10.4.1 deleted the thresholds, but
  the probe still reaches a painted rect through this path. And *"old.reddit renders
  a browsable front page"* — old.reddit is a gate page and its footer is where this
  was found.
* *Filed 2026-08-16 from `logs/log-260816-192817.log`: six `<li>` rects at exactly
  **99969px**, which is 100000 minus 31px of ancestor insets. **The tenth member of
  the width-resolution family and the first that is not a resolution defect** —
  every width in it resolves correctly, once, against the right basis, and is then
  invalidated. See `doc/dev_guide/width_resolution.md`, checklist question 6.*

* **Story 10.11.2: Opposing Insets Resize A Positioned Box Without Relaying Out Its
  Contents (T-POSITION-STRETCH-RELAYOUT-1)** [P1] — **do with 10.11.1**
* **Goal:** make `left:0; right:0; width:auto` and its vertical counterpart
  establish the size their descendants actually use.
* **Scope:** `PositioningUtils::apply_positioning_recursive()` lays the node out and
  then implements opposing-inset stretch by assigning `rect.width`/`rect.height`
  directly. Wrapped text, percentage children and any width-dependent layout keep
  geometry computed for the old size inside the new outer rect. Re-enter layout with
  the resolved stretched bounds while avoiding a positioning recursion, and apply
  box-sizing/min/max consistently.
* **Acceptance:** text rewraps and a percentage child resolves against the stretched
  content box on both axes.
* **Tests:** absolute and fixed horizontal stretch plus a definite-height vertical case.
* **Sequence with 10.11.1 deliberately.** *This is the same defect shape — a width
  assigned to a rect after the children were laid out against the old one — and the
  same fix pattern. They were filed nine days apart, from different reviews, and
  nobody connected them until the width map grew a question about staleness. Doing
  them together is the difference between two patches and one understood rule.*
* *Filed 2026-08-08 during review of story 10.1.1.*

* **Story 10.11.3: A Layout Fixture Built From Real Page Markup, With Tree-Wide
  Invariants (T-TEST-REAL-PAGE-LAYOUT-CORPUS-1)** [P2] — **release blocker**
* **Goal:** catch balloon/collapse regressions in the test suite rather than in a
  live browsing report.
* **Scope:** every layout bug in the 2026-08-13..16 run was found by the user
  browsing, and each was reproducible in under 40 lines once the shape was known —
  because real markup combines declarations that hand-written fixtures do not (a
  `width: 100%` table containing a `width: 1%` cell beside a `width: 100%` cell,
  with an unwrappable inline list inside). Add one fixture modelled on a Wikipedia
  navbox and one on a Hacker News comment table, then assert INVARIANTS over the
  whole tree rather than specific numbers: no box wider than its containing block
  unless it establishes an overflow, no cell narrower than its own min-content, no
  box positioned beyond the document extent. Expose the invariant walk as a shared
  test helper so existing layout fixtures can opt in with one line — that is where
  most of the value is, since it makes every current fixture a balloon detector.
* **Acceptance:** the helper exists and runs over both new fixtures plus the
  existing table/flex suites, and re-introducing any of this fortnight's width
  defects trips it.
* **Tests:** this IS the test.
* **This absorbs the close-out item "snapshot regression harness over at least one
  gate page".** *They were filed separately and are the same job: `DdgHomeLayout`
  already establishes the pattern from M6, but DDG is not a gate page and a
  golden-numbers snapshot would not have caught a single one of the ten width
  defects — every one of them violates a PROPERTY. Build the invariant helper and
  point it at a gate-page fixture; that satisfies both.*
* *Filed 2026-08-16. The invariants matter more than the fixtures: a wrong number
  needs a specific expectation, but a balloon violates a property, and properties
  catch the bug you did not predict.*

* **Story 10.11.4: `flex-flow` Is Dropped Although Both Its Longhands Are
  Implemented (T-CSS-FLEX-FLOW-SHORTHAND-1)** [P2]
* **Goal:** stop a supported layout mode from being unreachable through the spelling
  most authors use.
* **Scope:** `flex-direction` and `flex-wrap` are both in `CssPropertyList.inl` and
  both work, but the `flex-flow` shorthand is not registered, so `flex-flow: column
  wrap` is dropped whole and the container silently stays a ROW. 15 occurrences in
  one browsing session. Two identifiers in either order, each optional, against
  machinery that already exists.
* **Acceptance:** all four forms set the same computed values as the equivalent
  longhands, and the shorthand resets the omitted longhand to its initial value.
* **Tests:** one parser case per form plus a layout test that `flex-flow: column`
  stacks items.
* **Also sweep for the same shape:** any shorthand absent from the registry whose
  longhands are all present is the same silent no-op.
* *Filed 2026-08-16. In the release cut because it is a **capability the engine has
  and cannot be asked for** — a different and worse thing than an unimplemented
  feature — and it is the cheap half of the user's "elements that should be in a
  column are shown in a row" report on seznam.cz and novinky.cz. The expensive half
  (multicol, grid shorthands) is a genuine gap and is deferred to M12.*

* **Story 10.11.5: Unimplemented-CSS Notices Are Logged At WARN, Which Is What Ships
  (T-LOG-COMPAT-GAP-LEVEL-1)** [P3] — **release hygiene**
* **Goal:** keep the default log readable for someone who is not developing the engine.
* **Scope:** `Unsupported CSS property encountered:` and `Unsupported CSS selector,
  rule dropped:` fire at WARN, once per occurrence with no dedupe — **2,300 of the
  2,636 warnings in `logs/log-260816-192817.log`**, including 343 for
  `font-feature-settings` alone. They describe a known engine gap on a well-formed
  page, so the level is wrong for a shipped default in exactly the way
  `[table-columns]` was (moved to DEBUG 2026-08-16 at the user's request). Move both
  to DEBUG; if a summary is wanted at WARN, route it through the existing
  `[compat-summary]` aggregator that already collapses 50,366 font-family notices
  into three lines.
* **Acceptance:** a normal page load at default level produces no per-declaration
  unsupported-CSS warnings, and the same information is reachable at DEBUG.
* **Tests:** a log-level assertion per message.
* *Filed 2026-08-16. Small, but this is a release: 0.10.0 is the first build where
  the default log is something a user sees rather than something we grep. The signal
  that mattered in that very session — six `<li>` rects at 99969px — was an INFO
  line found by reading past 2,300 gap notices.*

* **Story 10.11.6: Verify Or Fix The Wikipedia Container At Negative Y With A
  33000px Height (T-LAYOUT-WIKIPEDIA-CONTAINER-1)** [P2] — **verify first**
* **Goal:** confirm whether a known gate-page defect still reproduces before
  spending on it.
* **Scope:** reported 2026-08-06 from `en.wikipedia.org/wiki/Hello_(Adele_song)`:
  `<div class='mw-page-container' rect=(8,-11994.2 1008x33520.6)`. **It has not
  appeared in any log since**, and ten width-resolution defects have been fixed in
  between, at least two of which (`T-LAYOUT-AUTO-WIDTH-BALLOON-1` and the
  intrinsic-measurement leak) are plausible causes. **So the first deliverable is a
  reproduction attempt, not a patch.** If it reproduces, it is a release blocker —
  gate page, and it violates the Done-When line about box extents. If it does not,
  close it with the evidence and write the regression test from the recorded rect.
* **Acceptance:** either a fix with a test, or a documented close with the log
  evidence and a test that pins the current correct behaviour.
* *Filed 2026-08-06; re-triaged 2026-08-17. Listed as a story rather than closed on
  a hunch — "we fixed some things in that area and haven't seen it since" is exactly
  the reasoning that lets a bug survive a release.*

**Triage note, 2026-08-17.** Eight further tickets were open against M10 and were
re-homed rather than cut: `T-SCROLL-LATCH-TARGET-1`, `T-SCROLL-OFFSET-RECLAMP-1`,
`T-SCROLL-ABSPOS-CONTAINING-BLOCK-1`, `T-PAINT-ABSOLUTE-ESCAPES-CLIP-1` and
`T-FORM-SELECT-SIZING-RULES-1` to **M11**, which is the input/forms milestone and
already holds `T-SCROLLBAR-INTERACTIVE-1` and `T-PAINT-ORDER-REBUILD-1`;
`T-CSS-VAR-CYCLE-FALLBACK-1` and `T-DOM-ELEMENT-STYLE-1` to **M11**;
`T-JS-UNDEFINED-PROPERTY-RESIDUE-1` to **M12** with the rest of the JS surface.
None is a Done-When item and none breaks a gate page. `T-DOM-ELEMENT-STYLE-1` is
the one that stings — it is P1 and it is the most-used DOM member missing — but it
is a scripting story sitting in a layout milestone, and M10 has been open since
2026-07-26.

---

## Public-release additions — 10.12

Current ownership: [m10_public_release.md](m10_public_release.md). These September 6
groupings are historical; individual tickets remain separate reviewable units.

- [ ] 10.12.1: **Deferred M12** — attribute and complex relational selectors; only a captured gate failure can promote an attribute-selector slice.
- [ ] 10.12.2: **Deferred M12** — generated-content baseline; evidence-gated for essential M10 content.
- [ ] 10.12.3: Scroll review findings, latching/reclamping and interactive scrollbars.
  `T-M10-REVIEW-SCHEDULED-SCROLL-1` completed 2026-11-08, reviewed by Gutenberg in S007#6 (written 2026-09-27):
  the flush stays before timers/rAF; a callback's scroll-only write repaints in
  the same tick without dispatching and its event fires next tick. Eight real
  Tab regressions with fault proofs.
  `T-M10-REVIEW-SCROLLING-ELEMENT-1` completed 2026-09-26: readonly live-root
  alias with viewport metrics/writes, both axes and rebuild persistence. Current
  standards-style root policy is explicit; actual quirks mode remains deferred.
  `T-M10-REVIEW-VIEWPORT-X-1` completed 2026-09-26: two-axis viewport
  state/bridge, clamping and paint-cache identity, with real Tab integration tests.
  `T-M10-REVIEW-VIEWPORT-SCROLL-TARGET-1` completed 2026-09-26: shared
  Document-to-Window event path, viewport target, detached-path isolation and
  target-phase ordering/stops; independently reviewed and tested. Other scroll
  tickets remain open under the accepted release cut.
- [ ] 10.12.4: Public chrome, depth-crash handling, password masking and paste (formerly 11.1.1/.2).
- [ ] 10.12.5: **M10 close-out:** named-flow certification and release documentation. Exact selector diagnostics and seznam JS diagnosis move to M12.

## Execution Order Checklist

**Phase 0 — tooling and truth (days, not weeks; unblocks measurement)**
- [x] 10.0.3: Timestamps On Log Lines *(first; 10.9.1 needs it)* — **DONE
      2026-08-03.** File sink only; monotonic seconds since process start, with the
      absolute time anchored once in a session header line. Console stays terse, and
      that is asserted so it remains a decision rather than a detail.
- [x] 10.9.3: JS undefined-property spike — **DONE 2026-08-03, verified live (41 →
      0).** Root cause: no reflected `href` on elements, so Cloudflare's email
      decoder threw once per anchor. Residue filed as
      `T-JS-UNDEFINED-PROPERTY-RESIDUE-1`.
- [x] ~~10.9.3 (earlier state):~~
      **10.10.2 done 2026-08-03**, which removes one candidate cause: the JS `URL`
      had no `origin`/`port`/`toString`, so `u.origin.indexOf(...)` was exactly the
      reported shape. **Whether it was *the* cause needs a live sweep** — the
      sandbox cannot launch the app. Next step is a repeat sweep of the sites in
      `logs/log-260802-080143.log` on this build, comparing the error count.
- [x] 10.10.2: JS `URL` polyfill divergence — **DONE 2026-08-03.** Resolution now
      goes through `Core::resolve_url`; `origin`, `port`, `username`, `password`,
      `toString` and `toJSON` added (all were `undefined`, which throws at the use
      site rather than degrading).
- [x] 10.0.4: Property-level missing-API telemetry — **DONE 2026-08-04.** Sentinel
      at the end of the prototype chain of `EventTarget.prototype`, `document`,
      `location` and `navigator`; reads that miss everything real are named. The
      existing test that *pinned the blind spot* was inverted rather than deleted.
- [x] Baseline sweeps recorded during August (including 2026-08-16). The outstanding task is the release-candidate named-site matrix in `m10_public_release.md`.

**Phase 1 — foundational (everything downstream gets simpler or more trustworthy)**
- [x] 10.5.2: Tokenize Parentheses — **DONE 2026-08-04.** `repeat()` may now appear
      anywhere; `minmax()`/`fit-content()` parse; `calc()` ends at its own paren.
      **Unblocks 10.5.1 and 10.6.2.** Note the side effect: `a:not(.hidden)` no
      longer parses as `a.hidden`, so the inverted-match half of 10.5.1 is already
      closed — that story's remaining work is the over-match and pseudo-element
      halves plus `:root`.
- [x] 10.5.4: Route `consume_declaration` Through The Registry — **DONE 2026-08-04.**
      Measured with `scripts/health.ps1` (lizard): **CCN 206 -> 19**, NLOC 486 -> 53,
      against a target of ~40. `CssParser.cpp` is no longer the tree's worst
      hotspot; `FlexBox::layout` (CCN 117) now is, exactly as the story predicted.
      Behaviour-preserving: no test changed, 1109 green.
- [x] 10.0.1: Synthesize the `html`/`head`/`body` skeleton — **DONE 2026-08-04.**
      `document.body` now works for any document with no binding change (the
      binding was always right; the tree was the gap). Two real bugs the change
      surfaced and fixed: innerHTML needed a genuine fragment mode, and a
      frameset document must drop the implied body. `:root` re-tested and pinned.
- [x] 10.5.1: Unsupported Selectors Must Drop The Rule — **DONE 2026-08-04**, done
      adjacently with 10.0.1 as instructed. `:root` is now a real pseudo-class
      matching the document element, pinned by a test (`:root > body`) that tells
      it apart from the old accident. **No snapshot re-baseline was needed: our own
      demo pages and UA stylesheet use none of the affected selectors**, so the
      visible cost lands entirely on real sites. Follow-up filed as
      `T-CSS-STRUCTURAL-PSEUDO-1` (P1, in-milestone) — it converts this story's
      correct-but-visible regression into a net gain.
- [x] 10.4.1: A Real Intrinsic-Sizing Signal — **DONE 2026-08-05.** `SizeConstraint`
      threaded through layout via an NVI split (one default, one place). Both
      `>= 20000` thresholds deleted; the probe width survives only as the working
      width for a measurement pass, with nothing comparing against it. The
      novinky.cz `c_bq` box is fixed and pinned by a regression test verified to
      fail without the change.
- [x] 10.10.7: Binding boilerplate — **DONE 2026-08-10**, before 10.2.2 as
      planned. Four collapses onto the `magic` idiom the file already used: the
      seven tree-navigation getters, the childNodes/children pair, classList
      add/remove, and the `ReflectedAttr` enum-to-name switch — which existed
      **twice**, in the getter and the setter, and had already drifted (only the
      getter's copy knew `href`/`src` are URLs). Added the missing
      `define_method_magic`; `define_getter_magic` had existed since
      localStorage's `length`, so twelve magic-method registrations were
      open-coding the `JS_NewCFunctionMagic`/`JS_SetPropertyStr` pair. Net -47
      lines, no behaviour change (`wrap_node(nullptr)` is `JS_NULL`, so the
      collapsed getters answer failures exactly as the seven separate ones did).
      **The real finding was the test gap:** four of the seven relations
      (`lastChild`, `nextSibling`, `previousSibling`, `previousElementSibling`)
      had NO coverage, so a transposed magic value would have compiled and passed
      all 1259 tests. Two tests close it, with text nodes interleaved between the
      elements so `nextSibling` and `nextElementSibling` cannot return the same
      node — a test that cannot distinguish two bindings covers neither. Proven
      by injecting that transposition, watching it fail, and reverting.

**Phase 2 — P0 proof target (Wikipedia desktop + old.reddit)**
- [x] 10.9.2: History and document-lifecycle baseline — **DONE 2026-08-05.** Arena
      observability added so the invariant is a number, not a comment; browse-session
      and source-buffer-lifetime tests added. **Two findings:** the `string_view`
      hazard the roadmap names does not exist (the DOM copies into `std::string`,
      now pinned); and the teardown ORDER has no automated guard — reversing it
      fails nothing, filed as `T-CI-ASAN-LEG-1`.
- [x] 10.2.1: Real Scroll Containers — **DONE 2026-08-06**, across six substories
      (10.2.1.0-5). The single global `scroll_y` is gone: every box carries its own
      offset, the traversal applies it once so paint and hit-testing cannot disagree,
      the gesture routes to the innermost container under the pointer and chains
      outward, and `overflow` on `html`/`body` propagates to the viewport. See the
      story body above for the per-substory record.
- [x] 10.3.1: Stacking Context v1 — **DONE 2026-08-06.** The sibling sort is deleted;
      `Layout::Stacking::build_paint_order` builds the whole document's Appendix E
      order as one flat list, and the painter, hit-testing, the click/onclick
      dispatch and the input-control overlay all read that one list. **Paint/hit-test
      agreement is now structural** rather than two walkers obeying the same rule:
      hit-testing is the list reversed. All seven steps are modelled, including the
      block/float/inline split, so text can no longer be buried by a later block's
      background. Three deviations from spec are deliberate and noted in the header;
      two bugs fell out on the way — `inspect_at` and `paint_controls` each
      subtracted `scroll_y` on top of the scroll the tree already carries
      (story 10.2.1.1), so on a scrolled page the inspector named a box at twice the
      cursor's distance and every caret overlay was drawn there too. Follow-ups filed:
      `T-PAINT-ORDER-REBUILD-1` (the list is rebuilt per paint AND per hit test) and
      `T-STACKING-FLEX-GRID-Z-1` (z-index on flex/grid items without positioning).
      **Follow-up 2026-08-07, from the user checking the demo page:** four of the six
      cards layered wrongly on screen while every test passed, because the demo is
      the first content in the project written with `style="..."` attributes and
      **the engine had no inline-style support whatsoever**
      (`T-CSS-INLINE-STYLE-ATTRIBUTE-1`, fixed). The paint order was correct
      throughout; nothing it depended on was reaching it. The demo's markup is now
      pinned by `StackingContextDemoTest` so the page and the suite cannot diverge
      again. Note for 10.4.2/10.4.3/10.4.5: **their acceptance criteria are written
      in terms of inline styles and were unverifiable until this landed.**
- [x] 10.1.1: `position: fixed` and `sticky` — **DONE 2026-08-07**, with 10.1.3
      (`inset`) riding along as planned. `Position` gained two values; fixed is out
      of flow and anchored to the viewport, sticky keeps its flow space and shifts
      only when painted. Both always establish a stacking context. **Sticky's used
      offset is not a layout result** — it depends on how far its scroll container
      has scrolled, so it is computed per frame in `Stacking::build_paint_order`
      alongside everything else that decides where a box lands; that is also why
      hit-testing agrees with it for free. 12 tests including sticky's three states.
      **The predicted shotgun surgery did not happen** — see the note below.
- [x] 10.1.3: `inset` shorthand — **DONE 2026-08-07** with 10.1.1. One expander,
      the same 1-4 edge form as `margin`.
- [ ] 10.3.2: **DEFERRED TO M14, 2026-09-06** (performance only; script invalidation correctness was fixed in review). Retained display list under fixed + nested scroll — **re-scoped
      2026-08-07 after 10.1.1 landed: this is a PERFORMANCE story, not a correctness
      one.** The story's premise was that a single `display_list_scroll_y_` breaks by
      construction once a fixed element exists. It does not, because the list is
      never translated on replay: `can_reuse_display_list` returns false the moment
      the viewport offset differs, and `Tab::scroll_at` explicitly invalidates when a
      nested pane takes the gesture (story 10.2.1.4). So every scroll rebuilds
      everything, and fixed/sticky paint correctly — at the cost of a full rebuild
      per wheel tick. **The correctness hazard reappears the moment anyone tries to
      reuse the list by translating it**, which is what the story should now guard
      against, and it is the same design question as `T-PAINT-ORDER-REBUILD-1`.
      One real gap to close either way: a pane scrolled from SCRIPT (10.2.2's
      `scrollTop`) does not pass through `Tab::scroll_at` and would reuse a stale
      list.
- [x] `T-CSS-IDENT-ESCAPES-1`: CSS identifier escapes — **DONE 2026-08-07.** The
      tokenizer skipped `\` as an unknown character, so `.hover\:bg-black` read as
      the class `hover` plus an unknown pseudo-class `bg-black` and 10.5.1
      correctly dropped the rule. Every utility-framework variant class is written
      that way. **Found by tallying the dropped-selector log after
      `T-CSS-STRUCTURAL-PSEUDO-1` landed**: 555 distinct names, ~500 of them class
      names rather than selectors. Both escape forms decode; a lexeme is no longer
      guaranteed to be a substring of the source, so `tokenize` returns a
      `TokenStream` carrying the decoded text with the tokens. Non-ASCII ident code
      points went in with it (same two predicates). **The first implementation
      hung the tokenizer in an unbounded allocation loop on a backslash before a
      newline** — a one-character denial of service; the CSS fuzz corpus had no
      backslash in it at all and now has 23 escape cases. A lone `-` had to keep
      its non-spec treatment because the calc parser reads subtraction as an
      Identifier: filed as `T-CSS-MINUS-TOKEN-1`.
- [x] `T-CSS-STRUCTURAL-PSEUDO-1`: The structural pseudo-classes — **DONE
      2026-08-07**, the follow-up 10.5.1 filed and this milestone's doc anticipated.
      `:first-child`, `:last-child`, `:only-child`, `:nth-child()`, `:nth-of-type()`
      and `:not()` all match, plus the four that fall out of the same code
      (`:nth-last-child()`, `:first-of-type`, `:last-of-type`, `:only-of-type`,
      `:nth-last-of-type()`) — the named forms **are** the functional one with a
      fixed argument, so implementing them separately would have been four copies of
      one sibling walk. **An+B is parsed from reconstructed text, not from tokens**:
      the tokenizer splits `2n+1` into three tokens, `-n+3` into two and `n-1` into
      ONE (`-` is an identifier character), so a token-shaped grammar would have been
      a list of special cases. `:not()` takes a compound or a comma-separated list
      and contributes its argument's specificity, not its own. The 10.5.1 contract is
      intact: an argument that does not parse still drops the whole rule, and the
      parser depth-caps `:not()` nesting rather than trusting untrusted input.
      Three older tests had to move their example selector — they used
      `:first-child` and `:not()` precisely *because* those were unsupported.
- [x] 10.2.2: The scroll script surface — **DONE 2026-08-13.** `scrollTop`/
      `scrollLeft` (read+write), `scrollWidth`/`scrollHeight`/`clientWidth`/
      `clientHeight`, `window.scrollX`/`scrollY` (+ the `pageXOffset` aliases),
      `scrollTo`/`scrollBy` on both window and elements, `scrollIntoView()`, the
      throttled `scroll` event, and `navigate_fragment` routed through
      scrollIntoView. **There was no geometry surface on `IScriptHost` at all**,
      so the story's real content was the bridge: offsets live on `RenderObject`,
      scripts address DOM nodes, and nothing mapped between them. The laid-out
      tree is PUSHED to the host after every layout (a render tree is rebuilt
      wholesale, so a cached pointer would dangle) which also makes the one
      moment it changes the one moment the DOM→box map is dropped. All six
      properties come from one `ScrollMetrics` read — `el.scrollTop +
      el.clientHeight >= el.scrollHeight` is how pages ask "am I at the bottom",
      and six virtuals would have made that six tree walks. **Writing the page is
      not writing the root box:** the document's offset lives in `TabLayoutState`
      so it survives a rebuild, so script writes route back through a sink or the
      next sync silently undoes them. **The `scroll` throttle is a per-frame DIFF**
      rather than a notification at each scroll source — wheel, script write,
      scrollIntoView, fragment link and reflow re-clamp are five sources that
      would each have to be kept in step, where a diff catches all of them and
      cannot fire twice in one frame. Found and filed rather than worked around:
      `T-LAYOUT-EXPLICIT-WIDTH-CLAMP-1` (an explicit `width` is clamped to its
      containing block, so a 500px child of a 100px pane lays out at 100px).
- [x] 10.1.2: Static Position For `auto` Insets — **DONE 2026-09-06.** An `auto` inset now means the
      STATIC position, not zero. Flow layout records each out-of-flow child's anchor as it passes it —
      the start of the current line in a block context, and a placeholder run in a line for the inline
      case, which is how an absolute box keeps its place mid-sentence without taking width, breaking
      the line or adding to its height. `resolve_horizontal_offset`/`resolve_vertical_offset` return
      `nullopt` rather than 0 when their inset is absent, so the two axes stay independent: `right:5px`
      with no `top` anchors horizontally to the containing block and vertically to the flow.
      The DDG header logo (`position:absolute; margin-top:-8px`, no `top`) is a fixture, and the
      margin is measured FROM the static position as the spec requires. Flex parents use the sole-item
      alignment (Flexbox §4.1) rather than the corner. Demoed on m10.html.
      **Two behaviours had no test until fault injection said so** and both are now covered: an inline
      wrapper holding nothing but an out-of-flow child needs a real origin (visible only when it is
      `position:relative` and therefore the CONTAINING BLOCK — the tooltip idiom; with a bare static
      child the wrapper's error and the child's cancel out), and a BLOCK-level out-of-flow box
      interrupting a line anchors to the next line rather than the one it interrupted.
      A third branch — an inline/block split inside `record_static_position` — was **removed**: a probe
      that aborted whenever its two arms disagreed ran the whole suite without firing, because the
      inline run path takes every mid-line case before the block path can see it.
      Filed on the way: `T-LAYOUT-NONDETERMINISTIC-FLEX-SHRINK-1` (a flex row lays out two different
      ways from the same binary about once in thirty runs). **2026-09-24:** the cause was cache
      publication outside standalone intrinsic measurement scopes, corrected at all four entry points.
      Deterministic restyle regressions, repeated identical row geometry, and 200 full-suite runs pass;
      ASan passed (1,529 tests, two existing skips) and independent code review approved on 2026-09-25. See the ticket for evidence.
- [x] 10.9.1: The style-apply freeze — **DONE 2026-08-23.** `style apply ms=884` -> **`81.04ms`** on
      lemonde.fr, a 10.9x reduction, and `stylesheet update ms=1215` -> **`244.4ms`**. Acceptance was
      "drops by an order of magnitude"; this clears it.
      **Both of the story's named candidates were wrong about the dominant cost.** It guessed (a) selector
      matching and (b) `resolve_font_family` re-scanning. The bottleneck was neither: it was custom-property
      inheritance, ~358 CSS variables copied into every one of 14632 nodes, 5,237,898 string pairs in one
      restyle — a cost the story does not mention because nobody had measured it
      (`T-PERF-STYLE-APPLY-COST-1`). That fix alone took 920ms -> 141.6ms. Candidate (a) WAS the survivor and
      was then halved (119.5ms -> 61.0ms) by removing a per-candidate vector allocation in `has_all_classes`
      and a per-candidate `dynamic_cast` in `matches_simple_selector`. Candidate (b) is untouched and keeps
      its own ticket (`T-STYLE-FONT-FAMILY-RESOLUTION-COST-1`), as does sibling-index recomputation
      (`T-CSS-SIBLING-INDEX-COST-1`).
      **The story's own instruction — "the bottleneck is NOT yet proven and must be measured before anything
      is optimised" — was exactly right**, and worth quoting to whoever writes the next perf story: both
      inefficiencies visible in the log were real, and neither was the answer.
      *Superseded, kept for the record: the pre-fix status below noted the 884ms headline was "stale and
      understated" — the 2026-08-16 session measured 1133ms style apply and 1715ms stylesheet update on
      platform.claude.com at 3011 rules, and 50,366 font-family resolutions of 3 distinct values on one
      lemonde load (41,400 of them the same string). Those figures predate this work; platform.claude.com has
      not been re-measured since, so its number is unknown rather than fixed.*
- [x] 10.0.2: The full named-entity table — **DONE 2026-08-07.** 32 hand-picked
      names replaced by all 2231, generated from WHATWG's `entities.json` by
      `scripts/update_html_entities.ps1` and pinned by CONTENT HASH rather than an
      upstream commit — entities.json is a spec artifact with no git path to pin,
      and WHATWG has closed the table, so the script *fails* on a hash change
      instead of adopting it. **Two properties of the real table changed the
      decoder, not just its data.** 106 names have no trailing semicolon
      (`&amp`, `&nbsp`, `&copy`), so "read up to the next `;`" had to become
      longest-prefix matching — which is also what makes `&notin;` U+2209 rather
      than `¬in;`. And 93 names produce TWO code points, so an entry stores a
      UTF-8 string, not a scalar. **The semicolon-less names forced the ambiguous
      ampersand rule to become explicit**: `?page=1&copy=2` in an attribute was
      previously safe by accident (nothing matched without a `;`) and would now
      be silently rewritten, so `decode_named_entities` takes an `EntityContext`
      and the attribute call site passes it. An existing test asserting exactly
      that still passes, load-bearing for the first time. Tests: a data-driven
      pass over all 2231 entries plus sortedness/uniqueness of the generated
      table, and the accented cases end to end through the parser.
- [~] 10.2.3: Scrollbars — **indicator delivered 2026-08-06**; interaction and the
      gutter decision remain, split out as `T-SCROLLBAR-INTERACTIVE-1`.

**Phase 2.5 — release triage for `v0.10.0` (added 2026-08-17; section 10.11)**
- [x] 10.11.1: Inline-block descendants keep the ~100000px probe — **DONE
      2026-08-17** on `phase/stale-geometry`, with 10.11.2.
- [x] 10.11.2: Opposing-inset stretch does not relay out contents — **DONE
      2026-08-17** with 10.11.1. Sequencing them together paid: they are ONE
      defect — *a size assigned after the children were laid out has invalidated
      them* — and the correct pattern already existed twice in the codebase,
      including ten lines above the stretch branch that got it wrong. Both now
      re-enter layout at the decided size. `measure_atomic_inline` is shared by
      `InlineBlockBox` and `InlineBox` so the two cannot drift, and the three
      copies of the `100000.0f` probe constant collapsed into one
      (`InlineLayout::kInlineAtomicProbeWidth`). **`InlineBox` turned out NOT to
      have the defect** — its `layout_impl` sizes from its own content cursor
      rather than stretching to the bounds — which fault injection proved rather
      than assumed; it is pinned as a structural property, not credited as a fix.
      **The first version of the 10.11.2 tests was vacuous**: with `left:0;
      right:0` the initial layout already uses the full containing-block width,
      so the stretch computes the number it started with and nothing is stale.
      Non-zero insets are load-bearing in that fixture and are commented as such.
      Eight tests, each verified against the behaviour it replaced (100000px for
      the probe leak; 300 vs 200 and text running to 440px in a 240px box for the
      stretch). Demo cards added to `m10.html` for both, and pinned.
- [x] 10.11.6: Verify or fix the Wikipedia 33000px container — **DONE
      2026-08-17.** It had NOT been fixed by the width work; the reproduction
      attempt the story asked for found a live defect with a different cause.
      A percentage `top`/`bottom` on a `position: relative` box resolved
      against the containing block's laid-out height instead of resolving to
      zero when that height comes from content (CSS 2.1 §9.4.3), so the shift
      scaled with the document. **Found by treating the report as one data
      point rather than as the bug**: grepping every log for a large negative
      y turned up four such boxes across three sites, and all four were
      `position: relative`. The 33520px height in the report was not a defect
      — that page really is that tall — so the story's suspicion that the two
      symptoms shared a cause was wrong, and saying so is part of the result.
- [x] 10.11.3: Real-page layout fixtures + tree-wide invariants — **DONE
      2026-08-17.** `tests/test_utils/LayoutInvariants.{h,cpp}` plus
      `EXPECT_LAYOUT_INVARIANTS(root, viewport)`, and three fixtures built from
      real markup: a Wikipedia navbox, a Hacker News comment tree, and the
      old.reddit footer's inline-block columns.
      **Two of the three named invariants shipped**: no box wider than the
      document without an explicit width or a scrolling ancestor, and no box
      further above the document origin than one viewport. The third
      (no cell narrower than its min-content) cannot be a passive check —
      answering it re-lays the cell out, so it would mutate the tree it is
      inspecting — and is filed as `T-TEST-MIN-CONTENT-INVARIANT-1` rather than
      dropped.
      **The acceptance criterion was met the hard way**: re-introducing
      `T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1` in the ENGINE makes the
      inline-block fixture fail on its own and name the boxes — `<ul>` at
      99980px and `<li>` at 99962px in a 1024px document. That defect
      previously cost a browsing session, six inspector clicks and a 334KB log.
      Both invariants also have direct tests that they fire, and a test that
      they do NOT fire on legitimate overflow, a 1px negative margin, or a
      scroll container — a net that flags correct layout is worse than none.
      Opted in: every `FlexFixture` test (one line in the shared harness) and
      the table width-family regressions. **No new failures**, which is itself
      the result: the engine satisfies these properties everywhere they now run.
- [x] 10.11.4: `flex-flow` shorthand — **DONE 2026-08-17** on
      `phase/shorthand-sweep`, together with `T-CSS-BORDER-STYLE-VALUES-1`,
      because they are one defect: **a shorthand meets a component it does not
      recognise, drops it, and leaves the longhand at its INITIAL value.**
      `flex-flow` was unregistered, so `flex-flow: column wrap` was dropped
      whole; `border` knew five of the ten border-style keywords, so
      `border: 2px dashed` applied the width, left the style at `none`, and
      painted nothing while still moving the box. Both fixed, both with the
      keyword list now existing exactly once.
      **The sweep the ticket asked for was the real deliverable**, and it is
      finished: two questions asked over the property registry — *which
      shorthands are missing while all their longhands exist* (answer:
      `flex-flow`, now fixed, and `grid-area`) and *which registered shorthands
      expand to a longhand that does not exist* (answer: `outline`, missing
      `outline-style`). Both remainders are filed with reasons rather than
      half-done: `T-CSS-GRID-AREA-SHORTHAND-1` (the numeric form is twenty lines
      but the NAMED form needs `grid-template-areas`, and shipping the numeric
      half alone would recreate this very bug one layer up) and
      `T-CSS-OUTLINE-STYLE-1` (a fidelity gap, not a no-op — outline painting
      is not gated on a style, so it draws solid rather than vanishing).
      `T-CSS-PER-EDGE-BORDER-STYLE-1` filed alongside as a modelling gap with no
      user-visible symptom today.
- [ ] 10.11.5: **Deferred M11** — Unsupported-CSS notices to DEBUG (diagnostic
      hygiene, not an M10 correctness gate; decision 2026-09-24).

**Phase 2.6 — pulled into M10 2026-08-19**
- [ ] `T-PERF-RELAYOUT-ON-LOAD-1`: **PARTLY DELIVERED** (image-arrival skip landed; remaining work needs fresh timings). A page load runs 10-30 whole-document
      layouts *(P1; the load-path subset of the M13 incremental-layout story,
      promoted because it is measured and bounded: 62 of 125 layout passes in
      one session were image arrivals, and seznam.cz spends 2s in layout with
      no single pass over 86ms)*
- [x] `T-LAYOUT-TABLE-PROBE-WIDTH-1`: **DONE 2026-08-19**. Per-cell tracing found a block child inflating an inline intrinsic width; fixed and fault-injected. Evidence in `doc/TODOs.md`.

**Phase 3 — layout model + CSS correctness (re-triaged 2026-09-24)**
> Landed work stays delivered. The blanket commitment is superseded by the
> [accepted release cut](m10_public_release.md): retain the replaced-sizing
> defects; defer full flex/grid and promote other slices only from gate evidence.
- [x] 10.4.5: Percentage padding (the aspect-ratio box) — **DONE 2026-09-06, padding and margins both.**
      A percentage padding now resolves against the containing block's WIDTH on every side, top and
      bottom included, so `padding-top: 56.25%` reserves a 16:9 box that holds no content. The
      percentage is carried in the computed style (`padding_percent` beside `padding`) and resolved to a
      USED value at layout, never folded back — fold it and the box could never be laid out again at
      another width. It contributes NOTHING to an intrinsic pass: the probe measures at 100000px, and
      resolving against that made a shrink-to-fit box 50008px wide in the fixture that now pins it.
      Acceptance met exactly: 588 x 9/16 = 330.75px, with the absolute child filling it and the
      following text clear of it. Six fixtures, all fault-injected; demoed on m10.html.
      **Percentage MARGINS landed straight after** as `T-CSS-PERCENT-MARGIN-1`, and were a different
      consumer as expected — resolved by the box's PARENT before the child is laid out, through
      `compute_child_margins`, which now takes the containing-block width and the size constraint so the
      intrinsic rule sits in one place rather than at five call sites. Routing the `margin` SHORTHAND
      through the same helper fixed a second bug underneath it: it had resolved through
      `value_to_length` and dropped `auto`, so `margin: 0 auto` never set the centring flags.
      `InlineBox`'s private duplicate of `ChildMargins` and of the helper are both gone.
- [x] 10.4.2: Propagate Definite Containing-Block Heights — **DONE 2026-09-07**
      on `phase/definite-heights`. `height: 50%` inside `height: 200px` is 100px,
      and the icon the ticket was filed from — a 44x100 image asked to be
      `width:100%; height:100%` in a 44x44 slot — is 44x44 instead of 44x100.
      The containing block's height is now an `optional<float>` on `LayoutInput`
      rather than `bounds.height` with `<= 0` meaning indefinite: that is the
      sentinel idiom `SizeConstraint` exists to delete, and it is wrong in the
      same way, because a container that really is 0px tall is DEFINITE and a
      percentage of it is 0. Definiteness is threaded down the chain — a
      percentage height that resolved is definite in its turn, which is what
      makes the `html, body, #app { height: 100% }` ladder work — and a height
      that came from CONTENT is never offered, which is what keeps this from
      becoming `T-LAYOUT-WIKIPEDIA-CONTAINER-1` from the sizing direction.
      **The stale-height sites were the larger half, and there were FOUR, not
      two.** The ticket named `RenderTable`'s row stretch and `PositioningUtils`'
      opposing-inset stretch; asking the same question of the other two
      formatting contexts found `GridBox`'s track stretch and — the common one,
      since it is the default — `FlexBox`'s `align-items: stretch`. All four
      resized a box after its children had been laid out for a different height;
      all four now re-enter layout at the decided size (`LayoutInput::imposed_height`,
      the channel the width axis already had as `bounds.width`), and each does so
      only when the subtree actually contains a percentage length, so a page
      without one still costs exactly one layout per box. Two things rode along
      because they were the same missing number: a percentage GRID ROW track now
      resolves against a definite grid height (its "the grid does not have one
      here" comment was true until this story), and `resolve_definite_content_height`
      stopped being FlexBox's private copy of the shared rule. 14 fixtures plus a
      demo-page regression test, every one fault-injected; `doc/dev_guide/width_resolution.md`
      gains a height-axis section, and m10.html a card that states each number it
      claims.
      **A review round found two more, both real and both fixed before merge**,
      and they share a lesson worth keeping: *every fixture started beneath an
      explicit pixel height, so neither could be seen.* (1) The viewport reached
      the render root and stopped there — the parser's synthetic `<root>`
      element is not a CSS box, states no height, and answered "indefinite", so
      the advertised `html, body, #app { height: 100% }` ladder came out ZERO
      rather than merely unresolved. `TreeBuilder` now marks that box
      (`is_initial_containing_block`), because it is the only place that knows
      which box it is; a tree rooted at a real `<body>`, as several tests are,
      gets no mark. (2) A percentage `grid-template-rows` track was missing from
      the predicate that gates the stretch retries — it is a vertical size but
      not a `LengthValue`, so an auto-height grid stretched to a definite height
      kept its content-sized rows. Also pinned on the review's third point: a
      `height: 0` containing block is DEFINITE and gives zero, which is the
      whole reason the basis is an optional rather than a float, and nothing had
      exercised it.
      **A third round found the same gap once more**, which is the finding worth
      keeping: percentage `flex-basis` was also missing from that predicate, so a
      column stretched to a definite height left its `flex-basis: 50%` items at
      their content size. Three under-statements of one list is a design signal,
      not three mistakes — every one of them is a percentage whose axis or
      spelling hides it (a grid ROW track is not a `LengthValue`; a `flex-basis`
      is vertical only when its PARENT is a column, which the box cannot know, so
      it now counts unconditionally). The predicate is renamed
      `has_percent_size_needing_a_definite_height`, states the rule at its
      definition, and `width_resolution.md` says to extend it in the same change
      as any new height-resolving property.
      **A fourth round found the cost of that same predicate, and it was the
      most valuable finding of the four.** ONE subtree flag was answering two
      questions — "does an intrinsic pass need a real WIDTH" (percentage padding
      and margins) and "can a late HEIGHT change this" — so a page using nothing
      but percentage padding armed a whole-subtree re-layout at every stretch:
      **30,715 layout calls against 74** on twelve nested stretching flex rows.
      Split into `subtree_needs_definite_width` and
      `subtree_needs_definite_height`, with `flex-basis` attributed through the
      PARENT (it is a height only under a column), the two are now
      indistinguishable from a plain pixel height.
      Measuring that also exposed a real exponent underneath it, which no
      existing cost fixture could reach because none contained a percentage:
      nested stretching rows with a genuine `height: 50%` cost **25 / 115 / 475 /
      1915 / 7675** calls at depths 2 to 10 — 2^depth, the third time this engine
      has produced that curve. `Metrics::DeferredStretchScope` fixes it: a
      container that WILL re-lay an item out once its line's cross size is known
      says so before laying it out, and the retries underneath defer to that
      promise rather than each running their own and being thrown away. Narrower
      than `ProvisionalGeometryScope` on purpose — the pass that ends in a
      stretch needs real heights, and deferring a retry changes no box's size,
      only the inside of one. Now **42 / 135 / 282 / 483** at depths 3, 6, 9, 12:
      polynomial, and pinned as such by
      `StretchRetriesDoNotMultiplyWithNestingDepth`, which is the one cost test
      in that file that does NOT claim bounded-per-box. The residual quadratic is
      inherent without caching a layout result and is filed as
      `T-PERF-NESTED-STRETCH-RETRY-1` against M13's incremental layout.
      **A fifth round caught that only FLEX established the promise** — grid and
      table merely consumed the flag, which defers nothing, so nested grids kept
      the original recurrence at **37 / 317 / 2557** calls for depths 3, 6, 9.
      All four sites now promise before their first child layout; grid measures
      **26 / 77 / 155**. Proving the same for tables meant measuring the baseline
      on `milestone/10`, and that turned up something unrelated and worse:
      **nested tables were already exponential before this branch existed** —
      67 / 1822 / **49,207** layout calls at depths 3 / 6 / 9, identical with a
      percentage leaf and a pixel one, so it is the column algorithm
      re-measuring nested tables and not percentage resolution at all. Filed as
      `T-PERF-NESTED-TABLE-MEASUREMENT-1` [M11 P1] rather than fixed here, since
      this branch has no business carrying a table-algorithm change; the table's
      cost test therefore pins what this story owns (the retry adds 3.9x, and
      12.4x without the promise) rather than claiming a baseline it did not
      create.
- [~] 10.4.3: Percentage Sizing For Inline Replaced Elements — **containing-block
      plumbing delivered with `T-LAYOUT-REPLACED-MINMAX-1`, 2026-08-19; revalidated
      2026-09-24.** `RenderImage` and `RenderSvg::measure_inline` receive the basis
      through `InlineMeasureContext`. `InlineImageIsSizedLikeTheSameImageAsABlock`
      pins `max-width:100%` at 400px, and
      `InlineImagePercentWidthResolvesAgainstItsContainingBlock` pins 50% at 200px.
      Do not reimplement the original scope. The release triage keeps
      `T-LAYOUT-REPLACED-PERCENT-WIDTH-INDEFINITE-1` and
      `T-LAYOUT-REPLACED-CONTENT-MINIMUM-1` alongside this story; both remain open.
- [ ] 10.6.1: **Deferred M11** — Flex Alignment Surface
- [ ] 10.6.2: **Deferred M11** — Full Grid — Template Areas + Auto-Placement
- [ ] 10.7.1: **Evidence gate; remainder M11** — Inline Horizontal Margins + Whitespace
- [ ] 10.8.1: **Evidence gate; remainder M11** — Inline SVG investigation; caching M14 unless measured sooner
- [ ] 10.7.3: **Evidence gate; broad sweep M11** — Legacy presentational tags

**Phase 4 — deferred 2026-09-24 (not M10 blockers)**
Visual/layout stories below belong to M11. 10.5.3 and unfinished 10.10.x refactors
belong at their owning subsystem's next natural touch point; retain stable IDs.
- [ ] 10.4.4: `aspect-ratio`
- [ ] 10.4.6: `object-position`
- [ ] 10.6.3: Column-Direction Flex Wrap
- [ ] 10.6.4: Flex Baseline From Nested Content
- [ ] 10.7.2: `border-collapse` / `border-spacing`
- [ ] 10.5.3: Centralize Computed Length Resolution
- [ ] 10.10.x: Riding along (thirteen items; each at its natural touch point;
      10.10.11–13 are the first cut if the milestone runs tight)

**Close-out (do not skip — these are Done-When items)**
- [x] Demo page under `assets/stub/pages/` for fixed, sticky, scroll containers and
      z-index layering, with the "Added in M10" note *(AGENTS.md demo rule)* —
      **DONE; `assets/stub/pages/m10.html` covers all four** (3 `position: fixed`
      and 3 `position: sticky` cases, the scroll-container pane, the scroll script
      surface, and six z-index sections pinned by `StackingContextDemoTest`).
      Verified 2026-08-17; it had simply never been ticked. Keep adding to it as
      10.11 lands — 10.11.4's `flex-flow` needs a demo row.
- [x] Snapshot regression harness over at least one gate page — **DONE via
      story 10.11.3**, as invariants rather than golden numbers. A numbers
      snapshot would not have caught any of the ten width defects; each
      violates a property, and properties catch the case nobody predicted.
- [ ] Fresh release-candidate named-flow validation and release documentation,
      using the [release evidence checklist](m10_public_release.md#release-candidate-evidence-checklist).
      August sweeps are historical baselines. File new findings; promote fixes
      only against the current release scope and the selected flow's acceptance.
- [x] Re-triage `doc/TODOs.md` into `milestone11.md` at the M10 close — **DONE
      2026-08-17**, early rather than at close, because the backlog had grown to
      thirteen open M10 tickets and it was no longer obvious which ones the
      release actually needed. Six kept (section 10.11), eight re-homed.

---

### Historical release decision: 2026-08-17 — superseded 2026-09-24

The following records the earlier decision, not current execution instructions.
The accepted cut at the top of this document now owns scope.

**`v0.10.0` ships the milestone as scoped, not the Done-When contract alone.**
Phase 3 stays in the release; Phase 4 remains "if schedule allows" as originally
written. The reasoning that won: a milestone called "The Layouter II" that skips
the layout-model work is a release in name, and grid/flex-alignment are the gaps
most likely to surface on the next real site browsed — deferring them would mean
shipping a layout release that fails on the next page.

**What that changes about the order.** The release is now long enough that the
sequencing matters more than the cut did:

1. **Phase 2.5 first** (10.11.1/.2 together, then .6, .3, .4) — 10.11.1 is the only
   open defect reaching a painted rect, and **10.11.3's invariant helper is worth
   the most if it exists before Phase 3 starts**, not after. Eight layout stories
   landing against a suite that can detect a balloon is a materially different risk
   profile from eight landing without one. This is the one ordering claim in the
   plan that would be expensive to get wrong.
2. **10.11.6 before 10.4.2** — the Wikipedia container's reproduction attempt tells
   us whether percentage-height-against-indefinite-basis is implicated. If it is,
   10.4.2 gains a real acceptance case instead of a synthetic one.
3. **Then Phase 3**, in its existing order.
4. **10.9.1 and 10.1.2** are still Done-When items and still required.
5. **10.11.5** (log levels) during release prep, last — it is the only item here
   whose value is entirely about what a user sees on day one.

*The counter-argument, recorded so it is not re-litigated from scratch: this is
roughly a month against roughly a week, and the ten width fixes plus the scroll
surface sit unreleased on a branch open since 2026-07-26 in the meantime. The
mitigation is that Phase 3 is eight independent stories — if the schedule turns,
the cut back to the contract is still available at any point, and 10.11.3 makes
that cut safe to take mid-flight.*

### The original framing, kept for the record

`v0.10.0` ships when the "Milestone 10 Done When" list is met. Checked against the
tree on 2026-08-17, that list needs: **10.9.1** (the only Done-When item with a
number attached — lemonde's style apply down an order of magnitude), **10.1.2**,
**10.11.1** (the ~100000px constant reaching a painted rect, and old.reddit's
footer), **10.11.3** (the harness), and the two remaining close-out lines.
Everything else in Phase 2 is done.

**Phase 3 and Phase 4 are not on that list.** They are eight and seven stories of
genuine layout-model work — percentage heights, flex alignment, full grid, inline
margins, legacy tags. Nothing in the Done-When contract asks for them, and nothing
on a gate page has been reported as needing them.

So the decision was what `v0.10.0` means, and it was not one the checklist could
make:

* **Ship on the contract** — release after Phase 2.5 and close-out, and open M11
  with Phase 3 carried forward as "Layouter III". Fastest path to a release; the
  milestone's own Done-When list is honoured exactly as written.
* **Ship the milestone as scoped** — Phase 3 too, on the argument that a milestone
  called "The Layouter II" that skips the layout-model work is a release in name.
  **← chosen 2026-08-17.**

*Both readings were defensible and the difference was roughly a week against
roughly a month, which is why it was escalated rather than assumed. Note for the
next milestone close: the Done-When list turned out NOT to describe the release
anyone actually wanted, which is worth knowing when writing M11's.*

---

## Notes For Whoever Picks This Up

* **Code-review P2 follow-ups live in
  [`m10_review_p2.md`](m10_review_p2.md).** They cover viewport horizontal
  scrolling, page-scroll event targeting, `document.scrollingElement`, and
  timer/rAF scroll invalidation.
* **Read `AGENTS.md` first**, then `doc/coding_constitution.md`. The rules that bite
  most on this milestone: never work around a bug, demo every user-visible feature,
  and file code smells rather than refactoring mid-story.
* **Sequencing is load-bearing here in a way it was not in M9.** Four hard
  dependencies: 10.5.2 → 10.5.1 and 10.6.2; 10.2.1 → 10.1.1 (sticky), 10.2.2, 10.2.3;
  10.3.1 → 10.1.1 (fixed); 10.9.2 → 10.3.2. Two anti-pairings: 10.5.2 must not run
  alongside 10.5.4 (same file), and 10.4.1 must not run alongside 10.10.1 (same read
  sites).
* **The three biggest stories are 10.2.1, 10.3.1 and 10.5.4.** Each deserves its own
  reviewed commit, and 10.2.1 touches nine engine types — plan the render-tree-side
  ownership of the scroll offset before writing any of it.
* **Expect this milestone to make some pages look worse before better** (10.5.1
  especially). That is the recorded project position, not an accident — see
  `feedback_prefer_correctness_over_compat` and stress it in release notes rather than
  compromising the code.
* **Two stories are deliberately investigations** (10.8.1, 10.9.3): the first
  deliverable is a named cause, not a patch. Do not let them turn into guessed fixes.
* **Every Scope line dated *Verified 2026-08-02* was checked against the tree that
  day.** Anything not so marked is inherited from the 2026-07-26 draft — check it
  before you trust it.
