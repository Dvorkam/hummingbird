# S009 — Headless screenshot export for reference diffs

- Kind: topic
- State: open
- Opened: 2026-11-08 by Brunel
- Next: Hopper
- Blocking: no
- Summary: Hermes OK on ResourceStore::in_flight_count (Requested+Loading correct; two non-blocking nits)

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
