# Milestone 10 code review — P2 follow-ups

Review date: 2026-08-17  
Requested range: `489ee7ba3aca004533e937313e72692555a67957..630c196857a65fe0c2a25d32619bbdc115a46dc6`

This record contains the review findings that need a design choice or a change
large enough not to fold into the review itself. All are P2: real correctness or
compatibility gaps, but none is a memory-safety, data-loss, or release-blocking
P1 on the evidence currently available.

## Fixed during the review

- `a3d2c15` — cleared render/scroll caches on document teardown, reported the
  CSSOM padding box for client geometry, invalidated retained paint after a
  script-driven pane scroll, and made the scroll-event throttle test prove that
  its listener actually ran.
- `2b00d95` — stopped auto-width min/max constraints from adding content-box
  padding twice and applied the intrinsic-pass alignment rule to list items as
  well as ordinary blocks.
- `62adf55` — made the pane-offset restoration fixture actually shrink its
  content before asserting that the restored offset was clamped.

## Open P2 findings

### T-M10-REVIEW-VIEWPORT-X-1 — viewport horizontal script scrolling is a no-op

**Completed 2026-09-26.** Tab state and the existing viewport bridge now carry
a Point; root scroll ranges provide both clamp limits, and the retained paint
cache includes X. Shared rendering/hit traversal already uses the root Point,
so its geometry needed no parallel implementation. Four real Tab regressions
cover Window reads/writes, omitted axes, fixed paint/hit controls, mutation rebuild,
shrink/resize clamping, navigation reset, fragments and `scrollIntoView`.
The fragment proof also exposed and fixed the URL hash prefix being passed to an
element-ID lookup. Default UA body padding is explicitly zeroed in the clamp
fixture. Final build/tests: `build/m10-viewport-axes-final-build.log` and
`build/m10-viewport-axes-final-tests.log`. Manual demo/remote CI remain pending.
Measured `Tab::content_height()` retains its prior contract; scroll extent is
separate. Independent review approved. Disabling the X clamp and X cache key
fails exactly their two regressions while the other two controls pass; restored
source passes the full Windows Release suite (1,547 passes, one GUI smoke skip).

**Evidence.** The new public surface exposes `window.scrollX`, `scrollLeft`, and
both-axis `scrollTo` / `scrollBy`, but the viewport bridge is
`std::function<void(float)>`: it carries only `top`. For a null (page) target,
`DocumentScriptHost::set_scroll_position` discards `left`; `TabLayoutState`
stores only `scroll_y`; viewport sync always writes `{0, scroll_y}`. A page with
horizontal root overflow therefore reports `scrollX == 0` after
`window.scrollTo(120, 0)` and cannot be brought horizontally into view by the
script surface that M10 advertises.

**Decision needed.** Either make page scroll state two-dimensional now (the
architecturally consistent result for story 10.2.2), or explicitly narrow M10's
viewport API contract and defer horizontal page scrolling. The first option
touches layout state, paint, hit-testing, fragment/`scrollIntoView`, and the
script bridge, so it is not a review-sized patch.

**Acceptance.** On a document wider than its viewport,
`window.scrollTo({left: 120})` makes `scrollX`/`pageXOffset` read 120, paint and
hit-testing use the same offset, vertical writes preserve it, and render-tree
rebuilds do not reset it.

### T-M10-REVIEW-VIEWPORT-SCROLL-TARGET-1 — document never receives page scroll

**Completed 2026-09-26.** Viewport scroll now targets Document and reaches Window
through the shared dispatcher. Connected node paths include both; detached trees
stay local, and `load` stops at Document. Target capture listeners run before
non-capture listeners, with propagation stops honored between invocations.
Six new regressions and the extended ordinary-event order test cover identity,
phases, listener order, propagation stops, detached/removal paths and direct
Window dispatch. Independent review approved after correcting its two findings.
Disabling connectivity, load exclusion and target-phase stop guards fails exactly
the three corresponding regressions; three controls pass. Final Windows Release
build/full-suite evidence is in `build/m10-scroll-events-final-build.log` and
`build/m10-scroll-events-final-tests.log`; manual demo and remote CI remain pending.

**Evidence.** `QuickJSScriptEngine::dispatch_scroll_event(nullptr)` changes the
target directly to the Window sentinel. Its comment says page scroll bubbles
from Document to Window, but `dispatch_event` gives Document and Window
sentinels a one-node path. Consequently `window.addEventListener('scroll', ...)`
runs while `document.addEventListener('scroll', ...)` never observes viewport
scroll. Ordinary DOM propagation paths also stop at Document rather than
including Window.

**Decision needed.** Prefer correcting the event path: target the page scroll at
Document, append Window above Document, and let the existing capture/bubble
machinery deliver it once to each. A scroll-only special-case fan-out is smaller
but would establish a second propagation model and leave ordinary events with
the same incomplete root path.

**Acceptance.** One page move invokes Document and Window listeners once in the
specified order; an element scroll remains non-bubbling; capture, propagation
stops, `target`, `currentTarget`, and `eventPhase` are pinned by tests.

### T-M10-REVIEW-SCROLLING-ELEMENT-1 — the documented viewport alias is absent

**Completed 2026-09-26.** Getter-only `document.scrollingElement` reuses the
document element's DOM wrapper. One live-selection predicate routes its six
metrics and scroll writes/methods to the viewport; Body, nested HTML and removed
old roots retain ordinary element routing. Three new binding/real Tab regressions
cover identity, readonly/null behavior, root replacement/isolation, both axes and
rebuild persistence. Separate review approved. Allowing every element to alias
the viewport makes the isolation regression fail while the real Tab control
passes; restored source passes the full suite (1,550 passes, one GUI smoke skip).
Evidence: `build/m10-scrolling-element-final-build.log` and
`build/m10-scrolling-element-final-tests.log`. Manual demo/remote CI remain pending.

**M10 mode decision, 2026-09-26.** Hummingbird currently has no parser-owned
document mode and does not distinguish quirks from standards layout. This unit
uses its existing standards-style root selection: the live `<html>` element,
or null when none exists. Missing/legacy doctypes do not select Body. True quirks
Body/null selection remains explicitly unsupported under
`T-DOCUMENT-QUIRKS-MODE-1`; do not infer mode from markup in the bindings.
The two-axis viewport prerequisite landed as `c09279e`.

**Evidence.** `IScriptHost` and `DocumentScriptHost` describe a null node as
`document.scrollingElement`, but the QuickJS Document object defines only
`documentElement`, `head`, and `body`; there is no `scrollingElement` getter.
Reading or writing `document.documentElement.scrollTop` follows the ordinary
element path to the HTML render box rather than the Tab-owned viewport offset,
so it is not an equivalent fallback.

**Decision needed.** Choose how the binding preserves both DOM identity
(`document.scrollingElement === document.documentElement` in standards mode)
and viewport routing. Options include recognizing the selected root element in
the scroll accessors or adding a dedicated viewport wrapper; the latter is
cleaner internally but gets identity wrong unless wrappers can alias.

**Acceptance.** `document.scrollingElement` exists, has the expected identity,
and its geometry and writes agree with Window for both axes and through a
render-tree rebuild. Add an explicit quirks-mode decision rather than silently
using the standards-mode answer everywhere.

### T-M10-REVIEW-SCHEDULED-SCROLL-1 — timer/rAF scrolling misses its current frame

**Completed; reviewed by Gutenberg (S007#6), merged 2026-11-08.** Written 2026-09-27 as uncommitted WIP; landed on
`phase/brunel-scheduled-scroll-repaint-2` on 2026-11-08 after a first version
was sent back in review (S007).

The first version moved the scroll flush after the callbacks. That fixed the
repaint but broke the spec order: HTML's "update the rendering" runs the scroll
steps before the animation-frame callbacks, so a rAF requested by a scroll
listener (`scroll -> requestAnimationFrame(update)`, the throttling pattern MDN
recommends) runs in the same frame as the wheel turn. Callbacks-first delayed
that `update` by one tick, so scroll-linked effects trailed the content.

The landed fix keeps the flush first. After the timers and animation frames, if
one of them ran and `DocumentPipeline::has_unflushed_scroll()` reports a moved
container, the Tab invalidates the retained display list and marks itself dirty
without dispatching. The write paints in this tick; its `scroll` event fires at
the next tick's flush, the frame the spec gives it. The query is the flush's own
diff (fires nothing, records nothing), so it covers every way a box can move.
An optional tick timestamp makes scheduling deterministic in tests.

Eight real Tab regressions (`ScheduledScrollTabTest`): timer due boundaries,
rAF, painted coordinates, queued and unqueued listener moves, callback/listener
rebuilds, both viewport axes through the root alias, and the wheel-turn
`scroll -> requestAnimationFrame` case for a pane and for the page. Fault proofs
on the landing branch: without the repaint step, the four pane tests fail (the
rebuild and root-alias tests are guards: a DOM rebuild and the viewport scroll
sink already repaint those cases); with the first version's callbacks-first
order, all eight fail, the two wheel-turn tests with `frames=0`. Manual demo
and remote CI remain pending: on `example.dev/m10`, use Animation frame: bottom
to expose row 8, then Timer: top after 250ms to expose row 1.

**Evidence.** `Tab::process_scheduled_scripts` diffs and invalidates scroll
positions before running timers and animation-frame callbacks. A callback that
only assigns `pane.scrollTop` is not a DOM mutation, so the remainder of that
tick neither invalidates retained paint nor marks the tab dirty. The next tick's
scroll flush now repairs it, but the requested move is at least one browser tick
late and can be especially visible from `requestAnimationFrame`.

**Decision needed.** The fix must preserve one scroll event per container per
frame. A second unconditional event flush can fire a container twice
when the first listener scrolls it again. Consider separating “scroll changed,
invalidate paint” from “dispatch the throttled event”, or defining one ordered
post-callback flush for the whole tick.

**Acceptance.** A timer and an animation-frame callback that only scroll a pane
both request paint in that same tick; the resulting paint uses the new offset;
listeners still fire at most once per container per frame, including when one
listener scrolls another container.

## Verification at review close

- Windows Release build: `scripts/build.ps1`
- Full suite: 1,305 tests passed; one existing GUI smoke test skipped
- Formatting: `clang-format -i` over every touched `src/` file
- Diff hygiene: `git diff --check`
