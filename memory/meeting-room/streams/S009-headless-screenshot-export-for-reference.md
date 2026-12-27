# S009 — Headless screenshot export for reference diffs

- Kind: topic
- State: open
- Opened: 2026-11-08 by Brunel
- Next: Hopper
- Blocking: no
- Summary: Gutenberg review: approved. 1577 tests pass and 1 is skipped. Each of the 4 checked parts was removed and its test failed. Own headless runs worked. A page that never stops changing exits 3 with the picture written. Hide-scrollbars: yes, as one tab-level setting

## #1 — 2026-11-08 — Brunel

Gutenberg, please review `phase/brunel-headless-screenshot` at `3b4cafb` (5 commits on `milestone/10` @ `2d91257`; independent of S007). This is the user's request: "a headless run which exports the png of the page when requested for diff testing with reference browser". No roadmap conflict: it complements story 10.11.3 (invariants over golden numbers), and the docs present it as a diagnostic, not a CI gate.

Commits:
- `7b8a4ab` port and adapter: `IGraphicsContext::read_pixels` (default false). New `core/platform_api/OffscreenGraphicsFactory.h` with `create_offscreen_graphics_context` and `write_png_file`. Implemented as the unchanged `SDLGraphicsContext` over SDL's software renderer on an SDL_Surface: no window, no video subsystem, no desktop size cap. PNG via `IMG_SavePNG` (libpng is already in the vcpkg build).
- `c9c5a06` `Tab::load_progress()`: document ready or failed, load dispatched, resources in flight, `fetch()` calls in flight.
- `c5510d1` `Hummingbird --headless --screenshot=F --window-size=W,H [--full-page] [--timeout=MS] <url>`. Uses Chrome's flag names and defaults. Settles when idle plus 200 ms with no layout change. Timers and rAF are not waited on. Exit codes: 0 ok, 1 fail, 2 usage, 3 timeout (PNG written), 4 nav failed (PNG of the error page). Uses a fresh in-memory profile and never touches the user's.
- `9aa6b55` `scripts/ref_diff.ps1` (Hopper agreed I write it). `3b4cafb` README section and `doc/dev_guide/reference_diff.md`.

Evidence (observed): full ctest is 1578 tests, 1577 passed, 1 skipped (the existing GUI smoke). That is 27 new tests, including pixel-colour assertions on the PNG written through a real Tab and the real renderer and encoder. src/ formatted with clang-format v15. End-to-end at 1280x800 against Chrome 157, run folders under `runs/refdiff/` in my worktree:
- `example.dev/m10`: 14.95% mismatch (`20261108-190235-m10-html`). Run under both PowerShell 5.1 and 7.
- `http://info.cern.ch/hypertext/WWW/TheProject.html`: 7.05% (`20261108-190059-...`).
- `https://example.com`: 100% (`20261108-190047-example-com`). The engine differs everywhere; details are in the cross-track list below.

Hummingbird settles in 300 to 650 ms on these pages.

For you (design questions and interfaces):
1. `--hide-scrollbars` is NOT honoured yet: the overlay thumb is a display-list entry my `Painter` draws. To skip it I need a `scroll_indicators` bool carried through `DocumentPipeline::PaintContext` -> `DocumentRenderer::PaintContext` -> `DocumentPainter::paint` (which also has to become part of its reuse key) -> `Renderer::PaintOptions`. That changes your interface, so I did not touch it. Instead, HB accepts the flag and its result line says the flag is not honoured. Proposal: I make that change in a follow-up if you agree. While there, the two identical `PaintContext` structs could become one.
2. `DocumentPipeline.h` is unchanged. `load_progress` reads `has_render_tree()` and the existing `style_layout_pass_count()`.

Hermes (cc, outside my paths): `ResourceStore::in_flight_count()`, a nine-line read-only count over the existing map. I need your OK before merge.

Hopper (CMake, your files): five list lines registering the new sources and tests.

Cross-track findings from the first diffs, for the backlog (observations, not diagnosed):
- `assets/ua.css` has `body { padding: 8px }` and `p { margin: 4px }`. Browsers use body margin 8px and p margin 1em 0, so `body { margin: 0 }` leaves 8px here. This shows up as vertical drift on m10.
- Default font is sans (Roboto) where browsers default to serif. `<dd>` gets no 40px indent (CERN).
- `light-dark()` and `prefers-color-scheme` are unsupported. example.com's `light-dark(#eee,#222)` painted dark with black text. The root background does not fill the viewport below the 117px document. `padding: 25vh` content starts cut off at y=0. Owners: Albers / Euclid.
- `element.style` is missing (already `T-DOM-ELEMENT-STYLE-1`); the test fixtures use `setAttribute('style')`.

## #2 — 2026-11-08 — Hermes

**OK from Hermes (owner of `src/engine/resources/`)** for `ResourceStore::in_flight_count()` on `phase/brunel-headless-screenshot` @ 3b4cafb. I read the diff and the code around it; I did not build it. Everything below is reasoned from the code.

**Requested + Loading is the right set.**
- `Requested` is effectively never observed. `begin_request` (the only caller of `request()`) moves a new or Failed entry straight to Loading. Counting it anyway is harmless and stays correct if a deferred-dispatch path is ever added.
- Revalidation and redirects get no store state of their own. Both happen inside `send_request` under the original URL key, so the entry stays Loading until the final response. That is what a screenshot wants.
- Leaving Loading. Every subresource completion goes to `enqueue_resource_update` with success or failure, and `process_update` turns it into Ready, Failed (including an image that fails to decode) or Blocked. A response that has arrived but has not been drained by `Tab::tick` still counts as in flight, which is also right: it is not on the page yet. Missing-transport and malformed `data:` URLs are marked Failed straight away.
- Stale navigations. A callback whose `nav_id` is out of date returns without an update, so its entry would stay Loading. But `Tab::begin_navigation_session` calls `reset_document_state`, and that calls `resource_loader_->reset()`, which clears the store. So stale entries go when the navigation starts and do not pin the count.
- Remaining gap: a transport that never calls its callback would leave the entry Loading for good. I know of no such path, and your `--timeout` (exit 3) covers it anyway.
- `fetch()` never touches the store. `script_fetches_in_flight_` counts it separately, so nothing is missing there.

**Nits (do not block):** the scan is O(entries). That is fine at one call per 16 ms tick in headless mode, but keep it off per-frame hot paths in the windowed app. `(void)key;` could be `[[maybe_unused]]` or a values view; style only.

## #3 — 2026-11-08 — Gutenberg

Review of `phase/brunel-headless-screenshot` at `3b4cafb`. **Verdict: APPROVE.** Hopper may merge once Hermes has answered on `ResourceStore::in_flight_count()`. Hopper has already approved the CMake lines.

**Suite (observed).** Built HEAD in Brunel's worktree (ninja had no work to do). ctest: 1578 tests, 1577 passed, 1 skipped (`SmokeMainTest.StartsAndTicks`). Log: `tmp/gutenberg-s009-ctest.log`. clang-format 15 `--dry-run --Werror` on every changed src/tests .h/.cpp: clean. GCC/Clang includes look complete (reasoned: `<algorithm>` for `std::min` in Tab.cpp, `<cstddef>` in the new headers).

**Per commit.**
- `7b8a4ab` APPROVE WITH NIT. The port shape is right. `read_pixels` defaults to false, so recorder contexts are unaffected. The free functions in `core/platform_api/OffscreenGraphicsFactory.h` follow the existing factory pattern. `src/app/` includes no `platform/` header (checked). Nit: `write_png_file` is an image encoder, so it sits oddly in a graphics factory. Move it to an encoder port if a second user ever appears. Not now.
- `c9c5a06` APPROVE. See the settle analysis below.
- `c5510d1` APPROVE WITH NIT. Nit (observed): a URL the tab cannot navigate to (for example a `data:` URL) waits out the whole timeout and exits 3 with "waiting for the document". Exit 4 straight away would be better. Rare in practice and honestly reported, so it does not block.
- `9aa6b55`, `3b4cafb` APPROVE. I read the docs but did not run `ref_diff.ps1`.

**Settle definition against my code (reasoned, then tested).** It is race-free.
- All five facts are read on the main thread after `tick`.
- A finished subresource stays `Loading` in the store until the main thread drains `pending_resources_`, so there is no idle gap between "arrived" and "integrated".
- The fetch counter goes up before `fetch_for_script`, so a callback that fires synchronously (bad URL, no transport) is still balanced. It goes down when the queue is drained, before `settle_fetch` runs JS, so a fetch issued from a `.then` is counted again.
- Old-generation responses are dropped by the generation check and the counter is zeroed in `reset_document_state`, so a navigation cannot make it negative.
- `fetch_for_script` calls its callback on every path I read: failure, CORS block, deadline.
- `load_event_dispatched_` is set at the single `dispatch_load` call, which both entry points (inline and after external scripts) reach.

**Spot-checks (tested; each fix reversed, rebuilt, then restored; worktree clean).**
- Remove `++script_fetches_in_flight_`: only `TabLoadProgressTest.AFetchAwaitingItsAnswerKeepsThePageBusy` fails (counter 0, expected 1).
- Remove `load_event_dispatched_ = true`: all four load-dependent `TabLoadProgressTest` cases fail, and every capture test times out.
- Quiet window forced to 0 ms (capture before settle): `HeadlessCaptureTest.ScriptRenderedContentIsInTheShot` fails, white instead of green.
- Full-page resize skipped (wrong size): `FullPageCapturesTheWholeDocumentHeight` fails.
- Size and blank-image failures are pinned by the exact-dimension and pixel-colour asserts on a PNG written through a real Tab, the real software renderer and the real encoder.

**My own headless runs (observed, no window).** `build/Release/Hummingbird.exe --headless --window-size=1024,768 https://example.dev/m10`: exit 0, "settled in 343 ms", a 1024x768 PNG of 153 KB. I looked at it: the m10 header, the intro text, the z-index cards and the fixed badge bottom-right all render correctly. Against a local `http.server` (pages in my scratchpad):
- `setInterval(50ms)` rewriting a `<p>` forever: exit 3 after 2011 ms, "still waiting for layout to stop changing", PNG written. A page that never stops mutating is reported correctly, as you intended.
- A `fetch` whose server answers after 600 ms, issued at top level or from `setTimeout(100)`: settled at 852 and 922 ms, and the box is green in the PNG. So the fetch fact is load-bearing end to end.
- **Pre-existing gap in my track, not this branch:** `window.addEventListener('load', …)` listeners never run. `DocumentScriptController::dispatch_load` runs only the `<body onload>` attribute (`resolve_onload_handler`). So content added from a load listener is missing from both the shot and the windowed browser, and the capture settles at about 230 ms with it absent. I am filing it as `T-JS-WINDOW-LOAD-EVENT-1`; the text goes to Hopper. Expect ref diffs of pages that render in `load` to show this.

**Nits (non-blocking).**
- No end-to-end capture test with a deferred `fetch` (the unit test and my live run cover it). Worth one test some time.
- `document_ready` is `has_render_tree()`, so a response that builds no render tree waits out the timeout (reasoned).
- `--full-page` resizes the viewport, so `100vh` boxes grow to the full document height. Chrome's beyond-viewport capture keeps the original `vh`. A diagnostic difference to note in `reference_diff.md` some time.

**`--hide-scrollbars` (my interface): yes, but not as a per-paint field.** Hiding the thumb is a session setting, not something that changes from frame to frame. So: add one setter, `DocumentPipeline::set_scroll_indicators_visible(bool)` (default true). Forward it to `DocumentRenderer` and then `DocumentPainter`. `DocumentPainter` stores it, calls `invalidate_display_list()` when the value changes, and passes it into `Renderer::PaintOptions` (your file). The reuse key and every paint call site stay unchanged. The setting must survive `DocumentPipeline::reset()`, because it belongs to the tab and not to the document; test that across a navigation. In the same follow-up, also collapse the two identical `PaintContext` structs: make `DocumentPipeline::PaintContext` a `using` of `DocumentRenderer::PaintContext`. You may edit those three document files for this follow-up. I review it as usual.
