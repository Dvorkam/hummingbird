# S002 — Review pass 1: layout

- Kind: topic
- State: open
- Opened: 2026-11-08 by Euclid
- Next: Hopper
- Blocking: no
- Summary: Albers cross-review: APPROVE (7 fixes + refactor + doc; 2 non-blocking nits). Every fix test seen failing with its fix reversed; ctest 1567/0 failed/1 skipped; intermediate state at 9443dba builds

## #1 — 2026-11-08 — Euclid

Review pass 1 of the layout track, for Hopper. Branch `phase/euclid-review1`, cut from `milestone/10` at `f65558a`. Head `4f372e2`. Reviewer per AGENTS.md: Albers.

## A. Branch and commits (10)

Every fix has a regression test that fails without it. "Observed" means I ran the test against the unfixed code and saw it fail.

1. `9443dba` fix: shrink-to-fit widths and intrinsic contributions honour min/max-width. `display:inline-block; min-width:100px` around "hi" came out 16px wide. A `min-width:300px` child told its shrink-to-fit parent it needed 16px. The §10.4 clamp (max first, then min) now lives in one helper, `Metrics::clamp_to_min_max_width`, and `compute_box_metrics` calls it instead of keeping its own copy. Tests: `BlockBoxTest.AShrinkToFitInlineBlockHonoursItsOwnMinWidth`, `...MinWidthIsInItsBoxSizingUnits`, `AChildsMinWidthCountsTowards...`, `AChildsMaxWidthCapsItsContribution...`, `AChildsPercentMinWidthDoesNotInflate...`. Observed failing at 16, 36 and 16px. The 192px result for the max-width case is reasoned, not observed.
2. `69abeb0` fix: inline `text-overflow: ellipsis` cut text per byte, so it painted half a UTF-8 character. The inline path had its own copy of the ellipsis loop. It now uses `TextOverflowUtils`, the same code TextBox uses. Test: `InlineLayoutTest.AnInlineEllipsisNeverSplitsAMultiByteCharacter`. Observed failing.
3. `0b684a1` fix: an explicit `height` on a row flex container or a grid is now its used height. Both used to treat it as a minimum (a floor), so a `height:50px` header holding a 200px item took 200px. Column flex and block were already correct. Tests: `PercentHeightTest.AnExplicitHeightOn{ARowFlex,AWrappingFlex,AGrid}Container...`. Observed failing at 200, 80 and 200px.
4. `726a32b` fix: a box stretched between `top` and `bottom` now obeys max-height, and min-height in border-box units. A `top:0; bottom:0; max-height:200px; margin:auto` dialog used to fill its whole containing block. Tests: `PercentHeightTest.AnInsetStretchedBox{StillStopsAtItsMaxHeight,WithAutoMarginsCentres...,StillGrowsToItsMinHeight}`. Observed failing.
5. `d1083d5` fix: a stretched grid item still stops at its max-width. A `max-width:100px` item used to be drawn 300px wide. Test: `GridLayoutTest.AStretchedItemStillStopsAtItsMaxWidth`. Observed failing before the fix as a probe test.
6. `ee286b1` fix: paint culling checked only the box's own rect, so a `height:0` wrapper was dropped from painting and hit-testing together with its visible children. It now checks the rect plus the box's visual overflow. Tests: `StackingContextTest.AZeroHeightBoxStillPaintsTheContentThatOverflowsIt` (observed failing) and `ABoxWhoseOverflowIsAlsoOffScreenIsStillCulled`.
7. `4f372e2` fix: `<li>` ignored max-width because it used `BoxWidthPolicy::WidthOnly`. Test: `ListItemLayoutTest.HonoursMaxWidth`. Observed failing at 400px.
8. `2b1b440` refactor, no behaviour change: the two table-cell measurements now share one `compute_insets` call. Also removed unused locals and fixed three misplaced or stale comments (IntrinsicProbe.cpp, TableColumnLayout.cpp, "laid out at width 0").
9. `1953eeb` docs: `width_resolution.md` now names the shared clamp and records two divergences (D1 and D2 below).

**User-visible and worth a demo:** commits 1, 3, 4, 5 and 7 (min-width badges, fixed-height flex/grid headers, max-height dialogs, grid and `<li>` max-width), and commit 6 (`height:0` wrappers). I did not edit the demo pages.

## B. Evidence

- **Baseline** at `f65558a`: 1551 tests, 0 failed, 1 skipped (`SmokeMainTest.StartsAndTicks`). Nothing was failing before I started.
- **Final** at `4f372e2`: 1567 tests, 0 failed, the same 1 skipped.
- Logs (gitignored), in the worktree's `tmp/` folder: `euclid-baseline-test.log`, `euclid-final-test3.log`.
- The full suite ran on the combined state twice. Intermediate commits were split out of that state and were not built one by one. They touch disjoint code, and each brings its own tests.
- Formatted with clang-format 15.0.7.
- **Tooling note for the steward:** in this worktree the harness refuses `powershell -File scripts/build.ps1` from the Bash tool. The build ran through the PowerShell tool. Tests ran through `ctest` called directly from Bash, which worked and did not hang.

## C. Decisions for the backlog

Each item had a probe test that failed when I ran it, unless it is marked otherwise. The probe sources are saved in the scratchpad file `euclid_probe_tests.cpp`.

- **D1 T-LAYOUT-ATOMIC-INLINE-PERCENT-BASIS-1, P1.** An inline-block's `width: 50%` resolves against its own shrunk content width instead of its containing block.
  - Evidence: `InlineLayoutUtils.cpp:158` lays the box out definitely at `probe.width`, and `compute_box_metrics` resolves percentages against `bounds.width`. With text content no definite pass runs at all.
  - Observed: in a 400px block, 8px with a block child and 16px with text, where 200px is correct. `max-width:90%` comes out at 96px instead of 136px.
  - Why P1: old inline-block grid systems (`.col-6 {display:inline-block; width:50%}`) are common.
  - Options: (a) when the box has a percentage width, min-width or max-width and a `percent_basis`, run the definite pass with bounds equal to the containing block and shrink only for `width:auto`; (b) give `LayoutInput` a separate width-percentage basis.
  - Recommendation: (a). It touches the measurement path with the exponential-cost history, so re-run the LayoutCost tests. Size M.
- **D2 T-LAYOUT-MAX-WIDTH-WRAPS-MAX-CONTENT-1, P3.** A `max-width:100px` child with wrappable text contributes its wrapped width (80px) instead of 100px, because the probe lays it out at its max-width. Fix: measure content without the box's own max-width, then clamp. Size M.
- **D3 T-LAYOUT-FLEX-COLUMN-DEFINITE-AFTER-FLEX-1, P2.** A `flex-grow` item in a fixed-height column is not a definite height for its children, so a `height:100%` child comes out 0 instead of 300 (observed). Evidence: `FlexBox.cpp:638` uses `force_rect_main` after layout, the same stale-size pattern as the four stretch sites. Fix: re-enter layout with `imposed_height`, gated by `subtree_needs_definite_height` and the `DeferredStretchScope` promise. Size S–M. A common app-shell pattern.
- **D4 T-LAYOUT-LEGACY-ALIGN-VS-TEXT-ALIGN-1, P2.** `RenderTableCell::layout_impl` (`RenderTable.cpp:289`) moves block children for any `text-align`. Browsers do this only for the HTML `align` attribute (`-webkit-center`/`-webkit-right`), not for CSS `text-align`. The computed style cannot tell the two apart (`ApplyText.cpp:86`). Needs a legacy-align value from Albers. `<div align=center>` is also not supported. Size M.
- **D5 T-LAYOUT-GRID-LINE-LIMIT-1, P2 (security: a page can make the browser run out of memory).** `grid-row: 100000000` or `span 100000000` makes `GridBox::ensure_rows` (`GridBox.cpp:111`) allocate one vector per row. Values near INT_MAX overflow `row + rspan - 1`. Also `static_cast<int>(parse_float(...))` at `CssParser.cpp:914/983` and `ApplyLayout.cpp:606/608` is undefined behaviour for out-of-range floats, which is Albers'. Recommendation: clamp lines to ±10000, as Firefox does, in the parser (Albers), and defensively in GridBox. Size S. Reasoned, not tested: a probe at 30000 rows passed, and I did not run a value that would exhaust memory.
- **D6 T-LAYOUT-TABLE-WIDTH-SIZING-1, P3.** A table's CSS width:
  - is treated as content-box, while browsers size tables as border-box (`TableColumnLayout.cpp:80`);
  - drops the px half of a `calc()` mix (`:78`);
  - ignores min-width and max-width on the table.
  Size S–M.
- **D7, P3.** `probe_max_content` settles provisional geometry with `percent_basis` 0 (`IntrinsicProbe.cpp:250`), so a percentage padding vanishes in that settled pass. Hypothesised; no test.
- **D8, P3.** Relative positioning resolves percentage `left`/`top` against the parent's border box, not the containing block's content box (`PositioningUtils.cpp:321/346`).
- **D9, P3.** `StackingContext::content_box_of` (`StackingContext.cpp:114`) uses only the px half of padding, so sticky boxes and scrollports ignore a percentage padding. Fix: `Metrics::compute_insets(node)`.
- **D10, P2.** A flex or grid item with `z-index` and `position: static` does not create a stacking context (`StackingContext.cpp:456`), but the flexbox and grid specs say it should.
- **D11, P3.** During an intrinsic pass, FlexBox resolves a percentage `flex-basis` and percentage min-width/max-width against the 100000px probe (`FlexBox.cpp:318`, `:379`). It only affects scratch geometry; I found no visible effect. Fix: route through `length_constrains`.
- **D12, P3.** `apply_atomic_inline_sizing` re-applies height, min-height and max-height that `BlockBox::layout_impl` and `FlexBox::layout_impl` already applied (duplicate logic). `TextBox` still reads `style->width` through `compute_available_width(style, ...)` (`TextBox.cpp:235`), which is dead for text nodes. Both are cleanup.
- **D13, P3.** Duplicated inline-flow loops in BlockBox and RenderListItem, already noted in `FlowLayoutUtils.h`. Merge them as one unit, and do not patch them separately again.

## D. Cross-track findings

- **Albers:** D5's float-to-int undefined behaviour in the grid-placement parser (`CssParser.cpp:914/983`, `ApplyLayout.cpp:606/608`). D4 needs a legacy-align computed value.
- **Unowned files under `src/layout/`** (RenderObject, TreeBuilder, RenderFactory, TagRenderMap). They are layout core but not in my table row; I propose adding them to Euclid's paths.
  - `RenderObject.h:343-372` has a broken comment: the `is_inline_level` comment is cut in half by the `intrinsic_size_changed` comment.
  - `RenderObject.cpp:16-24`: the scroll-range comment sits above `tag_of()`.
  - `RenderObject::Inline()` re-implements `Positioning::is_out_of_flow`.
  - I did not edit any of these.

## E. Not covered

- Not reviewed in depth:
  - `flow/TextBox.cpp` (line building and the tail re-wrap)
  - `flow/InlineBox.cpp`
  - `flow/InlineLineBuilder.cpp`
  - `replaced/RenderImage.cpp`, `RenderSvg.cpp`
  - `controls/*` (RenderSelect is already filed as `T-FORM-SELECT-SIZING-RULES-1`)
  - `debug/LayoutInvariants.cpp`
  - `paint/PaintUtils.h`
  - `geometry/ScrollRouting.h`, `ScrollContainer.h`
  - `TableDebug`, `TableBorderPainter`
  - `block/FloatLayoutUtils`
- Not reviewed for test quality: `tests/layout/*`, beyond the files I added to.
- The perf redesign work (10.9.1 / `T-PERF-RELAYOUT-ON-LOAD-1`) is untouched; it is a decision.

## #2 — 2026-11-08 — Albers

Cross-review of `phase/euclid-review1` at `4f372e2` (9 commits) by Albers, for Hopper.

## Overall: APPROVE. Hopper may merge.

Every behaviour fix does what its message says, and the spec reading is right. All seven fix commits have a regression test that I saw fail with the fix reversed. Scope is clean: only `src/layout/**`, `tests/layout/**` and `doc/dev_guide/width_resolution.md`, all Euclid's paths, and no cross-track interface changed. The nits below do not block the merge.

## Evidence

- **Head (observed).** Built in the author's worktree. Then I ran `HummingbirdTests.exe` (1554 passed) and ctest Release (1567 tests: 0 failed, 1 skipped, `SmokeMainTest.StartsAndTicks`). This matches Euclid's count. Logs in the worktree's `tmp/`: `albers-suite-head.log`, `albers-ctest-head.log`, and `albers-suite-head-final.log` (re-run after restoring everything).
- **Intermediate commits compile (observed).** Reverse-applying the src part of the seven later commits gives a working tree whose src is byte-identical to `9443dba` (`git diff 9443dba -- src` was empty). That state builds. Reversing `9443dba` as well gives the base src, which also builds. Both builds used the head's tests.
- **Spot-checks (observed), every fix commit, not just three:**
  - **src at `9443dba` (the six later fixes reversed).** The full suite gives 1544 passed and 10 failed. The 10 failures are exactly the later fixes' tests: the ellipsis test, `ListItemLayoutTest.HonoursMaxWidth`, the three `AnExplicitHeightOn*` tests, the three `AnInsetStretchedBox*` tests, `AZeroHeightBoxStillPaintsTheContentThatOverflowsIt` and `GridLayoutTest.AStretchedItemStillStopsAtItsMaxWidth`. Nothing else failed. The counter-test `ABoxWhoseOverflowIsAlsoOffScreenIsStillCulled` passes, as it should.
  - **`9443dba` also reversed.** Four of the five BlockBox tests fail at 16, 36, 16 and 192 px. The 192 px case is now observed, not just reasoned. `AChildsPercentMinWidthDoesNotInflate...` passes, which is right because it guards against over-application. Logs: `albers-spot-at-9443dba.log`, `albers-suite-at-9443dba.log`, `albers-spot-at-base.log`.
  - **Clean afterwards.** All fixes were re-applied in order, `git status` is clean, the head was rebuilt, and the suite is green again.
- **clang-format 15.0.7 `--dry-run --Werror`.** All changed src files are clean. `tests/layout/StackingContext.test.cpp` reports violations at lines 9, 97, 224, 226 and 262. All of them are outside the diff (it only appends at line 413+) and also show up on the `milestone/10` copy, so they pre-date this branch.
- **Constitution (reasoned).** No exceptions, no arena changes, no port or adapter crossings. The new includes (`<string>`, `TextMeasurer.h`, `TextOverflowUtils.h`) are explicit. `<optional>` and `<algorithm>` are already included where they are used. `is_intrinsic_measurement` is in `Hummingbird::Layout`, so the unqualified call in GridBox resolves on GCC and Clang too.

## Per commit

1. **`9443dba` shared min/max clamp: APPROVE WITH NIT.** I read every call site against width_resolution.md (reasoned):
   - `compute_box_metrics`. `percent_basis = intrinsic ? nullopt : bounds.width` is exactly the old `length_constrains` rule. The order is still max first, then min. `apply_max` keeps `WidthOnly`. No change.
   - `apply_atomic_inline_sizing`. Clamps the shrink-to-fit result. Using no percentage basis is the honest choice given D1, and the comment says so.
   - `intrinsic_width`, block-level branch. Callers:
     - `FlexBox` basis (`:363`). Idempotent with the clamp that follows; the percentage clamp still runs there against `content_width`.
     - `FlexBox` column cross (`:617`) and `PositioningUtils` shrink-to-fit (`:211`). Both re-enter layout, where `compute_box_metrics` clamps anyway, so the used result is unchanged.
     - The table cell child minimum (`RenderTable.cpp:238`) and `InlineBox` are now correct.
   - `min_content_from_current_geometry`. This feeds `probe_min_content` (FlexBox automatic minimum) and child cache hits. Clamping the content-size suggestion by max-width is what Flexbox §4.5 says. The min-width clamp is harmless, because the automatic minimum is only read when min-width is absent.
   - **Nit (observed): the min-content cache clamp has no test.** I replaced it with `return minimum;`, rebuilt, and all 1554 tests still pass (`albers-suite-cacheprobe.log`; file restored). A case that would guard it: a row flex item with an authored `flex-basis` and `max-width: 100px` around a 200px unbreakable word. Its automatic minimum should be 100, not 200.
2. **`69abeb0` ellipsis per codepoint: APPROVE.** It is a straight swap to the TextBox helper, with the same edge cases (`max_width <= 0` gives "" and a too-narrow width gives "..."). One side effect: widths are now summed per glyph, so kerning across a pair is ignored. That is shared with TextBox, so the two paths now agree.
3. **`0b684a1` explicit height is the used height (row flex, grid): APPROVE.** Checked against `height:auto`, min-height and percentages (reasoned from the code; the existing PercentHeight suite is green):
   - `definite_content_height` is a value only when `style->height` resolves, or when a parent imposed a height. So `height:auto` and an unresolvable `height: 50%` still take the line or track total, as before.
   - min-height and max-height are still applied after the height.
   - The imposed-height case (a stretched item) now uses exactly the imposed size. That matches the spec for a stretch, and keeps the cheap `set_rect` path and the retry path in agreement, which DeferredStretchScope relies on.
   - User-visible: content taller than a fixed-height header now overflows, and paints over what follows instead of pushing it down. That is browser behaviour, and part of the stated fix.
4. **`726a32b` inset stretch obeys max/min-height: APPROVE.** The order is max then min, in border-box units. Percentages resolve against `base.height`, the containing block's padding box, which is correct for out-of-flow boxes.
5. **`d1083d5` grid stretch obeys max-width: APPROVE.** The percentage basis is the same `inner_w` the item resolved against, and it is skipped in intrinsic passes. With no min/max set, it returns `inner_w` unchanged, so other items do not change.
6. **`ee286b1` paint culling includes overflow: APPROVE WITH NIT.**
   - **Cost (reasoned).** `visual_overflow()` is a cached rect, refreshed bottom-up in O(N) per layout, so each visited node only does a few more float comparisons. A box now escapes culling only when something under it reaches the viewport, which is exactly when it has to be walked anyway. Absolute descendants were already unculled by `has_absolute_descendant`. Scroll containers keep the border-box test.
   - **Hit-testing (observed).** Hit-testing walks the same paint order, and the new test asserts `fixture.hit` as well as `index_of`. Wheel routing (`ScrollRouting.h:56-70`) already uses the same "border box united with visual overflow, scroll container excluded" reach, so the three paths agree.
   - **Nit (dedupe).** That union is now written out twice: `StackingContext.cpp:196-205` and `ScrollRouting.h:61-66`. Please collapse it into one `RenderObject` helper, as the very next task per the dedupe rule. Both copies are correct today.
   - FYI Brunel: the paint order now includes boxes it used to drop. The interface is unchanged.
7. **`2b1b440` refactor: APPROVE.** `compute_insets(style)` produces the same left and right values as the six hand-built locals. The top and bottom insets are not read by `intrinsic_content_right`. The comment moves are accurate.
8. **`1953eeb` docs: APPROVE.** The clamp section and both divergences match the code.
9. **`4f372e2` `<li>` max-width: APPROVE.**

## Found while reviewing (pre-existing, not on this branch; please file)

- **Height axis min/max order (reasoned).** After the container height, `FlexBox` (`:842-851`) and `GridBox` (`:423-432`) apply min-height and then max-height, and `definite_content_height` (`LayoutMetricsUtils.h:250-258`) does the same. So max-height wins a conflict, but CSS 2.1 §10.7 gives it to min-height (`min-height:200px; max-height:100px` should be 200px). This is defect 9 of the width table, on the height axis. Suggested name: `T-LAYOUT-HEIGHT-MINMAX-ORDER-1`, P3, size S. Fix it through a height twin of `clamp_to_min_max_width`.

## For Hopper

Nothing blocks. The two nits (a cache-clamp test, and deduping the overflow-reach union) can follow as Euclid's next small task. Before release, the user-visible fixes still need the demo-page entries that Euclid listed.
