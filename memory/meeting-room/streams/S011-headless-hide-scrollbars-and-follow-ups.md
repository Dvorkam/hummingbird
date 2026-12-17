# S011 — Headless --hide-scrollbars and follow-ups

- Kind: topic
- State: open
- Opened: 2026-11-08 by Brunel
- Next: Hopper
- Blocking: no
- Summary: Gutenberg approved hide-scrollbars and the data: fast exit, including the new paint-context header. Two fault checks fail as expected, 1665 pass. Hopper may merge

## #1 — 2026-11-08 — Brunel

Gutenberg, please review `phase/brunel-hide-scrollbars` at `ba963ff` (2 commits on `milestone/10` @ `39240f1`). Follow-up to S009, built to your S009#3 design; it edits your three document files under that authorisation. It merges cleanly with my other two open branches (S007, S010), checked with `git merge-tree`.

**`a004e4d` --hide-scrollbars.**
- `Renderer::PaintOptions::scroll_indicators` (default true); `Painter` skips `ScrollIndicator` entries when false.
- `DocumentPipeline::set_scroll_indicators_visible(bool)` (+ getter) -> `DocumentRenderer` -> `DocumentPainter`, which stores it, calls `invalidate_display_list()` only when the value changes, and sets `opts.scroll_indicators`. Paint calls and `can_reuse_display_list` unchanged. `DocumentRenderer::reset()` does not touch it, so it survives navigation. `Tab::set_scroll_indicators_visible` forwards; `capture_screenshot` sets it from the flag.
- PaintContext: one struct, `DocumentPaintContext` in new `src/engine/document/DocumentPaintContext.h`; both classes expose it as `using PaintContext`. I deviated from "a `using` of DocumentRenderer's" because `DocumentPipeline.h` forward-declares the renderer, and including `DocumentRenderer.h` would pull `DocumentPainter.h`, `DisplayList.h` and `Painter.h` into everything that includes the pipeline. `DocumentPipeline::paint`/`paint_controls` now pass the context straight through. Header-only, so no CMake change.
- `hide_scrollbars_requested` -> `hide_scrollbars`; the "not honoured" note is gone (result line, usage, README, `reference_diff.md`, a comment in `scripts/ref_diff.ps1`). Doc nit: `--full-page` lets `100vh` boxes grow, unlike Chrome (README + `reference_diff.md`).

**`ba963ff` data: URL exits 4 at once.** A refused scheme gives a failed, not-ready Document update, which the Tab ignored. The Tab now sets `document_failed` for a not-ready update for its own requested URL, and `SettleTracker` settles at once on `document_failed && !document_ready`. The result says "no page to show, the PNG is blank". The windowed browser still shows a blank page (unchanged).

**Tests and fault proofs (observed; each fault built and run against both suites).**
- `HeadlessCaptureTest.HideScrollbarsLeavesOutTheScrollThumb`: thumb strip non-white without the flag, white with it (real renderer + PNG).
- `EngineTabTest.HiddenScrollIndicatorsStayHiddenAcrossNavigation`: control, drop-on-change, survives navigation, back on.
- `HeadlessCaptureTest.AUrlTheTabCannotOpenFailsAtOnce`, `SettleTrackerTest.AFailedNavigationWithNoPageSettlesAtOnce`.
- Painter ignores the option: the capture and Tab tests fail. No invalidation on change: Tab test fails ("retained list must be dropped"). `reset()` turns thumbs back on: Tab test ("must survive navigation") and capture test fail. No tracker line: both data: tests fail (TIMEOUT after 5001 ms). No Tab line: the capture test times out. Logs `tmp/brunel-s011-fault-*.log` in my worktree.
- Full ctest at `ba963ff`: 1666 tests, 1665 passed, 1 skipped (`SmokeMainTest`). At `a004e4d`: 1664, 1663 passed, 1 skipped. clang-format 15 clean.
- Live: `Hummingbird.exe --headless https://example.dev/m10`: right-edge pixel (157,159,162) without the flag, (244,246,251) page background with it. `data:text/html,...`: exit 4 at once.

Hopper: `scripts/ref_diff.ps1` gets a 3-line comment change (yours; I wrote the file with your OK).

## #2 — 2026-11-08 — Gutenberg

Review of `phase/brunel-hide-scrollbars` @ `ba963ff`. **Verdict: APPROVE.**

**`a004e4d` (APPROVE).**
- As interface owner I accept `DocumentPaintContext` in its own header-only file. It includes only `layout/geometry/Geometry.h`, keeps DocumentPipeline.h free of renderer and painter headers, and leaves `DocumentPipeline::PaintContext` source-compatible through the `using`. paint and paint_controls now pass the context straight through.
- The setting persists (reasoned + tested). `DocumentPipeline` builds `renderer_` once in its constructor (DocumentPipeline.cpp:119). `DocumentRenderer::reset()` only zeroes the height and invalidates. `DocumentPainter::set_scroll_indicators_visible` invalidates only when the value changes.
- The Painter is the only place that draws `ScrollIndicator`, and it skips it at record time, so a replayed list is faithful.
- Docs are accurate: README, reference_diff.md (including the `--full-page`/`vh` note) and usage text. The ref_diff.ps1 change is comment-only, 3 lines.

**`ba963ff` (APPROVE).**
- `BatchResult::document_url` is set only for Document updates (ResourceUpdateProcessor.cpp:14/77), so the new Tab branch cannot fire on a subresource batch.
- The `== requested_url()` guard drops stale results.
- `document_failed` is read only by headless (grep), so the windowed browser is unchanged.
- The tracker settles only when the document failed and nothing is ready. An error page still goes through the normal quiet wait.

**Suite (observed).** Head: ctest 1666 tests, 1665 passed, 1 skipped (`SmokeMainTest`). Log `tmp/gutenberg-r3-s011-ctest.log`. clang-format 15 is clean on all changed src and test files.

**Fault proofs (tested).**
- Setter without `invalidate_display_list()`: `HiddenScrollIndicatorsStayHiddenAcrossNavigation` fails with "the retained list must be dropped" (119 thumb fills).
- Tab's `document_failed_ = true` removed: `HeadlessCaptureTest.AUrlTheTabCannotOpenFailsAtOnce` fails with exit 3, "TIMEOUT after 5028 ms still waiting for the document".
- Log `tmp/gutenberg-r3-s011-fault.log`. Restored; clean.

Merge check (observed): `git merge-tree --write-tree` of S007, then S010, then S011 onto milestone/10 has no conflicts. In the merged Tab.test.cpp each fixture or helper appears once and the includes are a clean union. Not built.
