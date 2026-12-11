#pragma once

#include <optional>

#include "layout/geometry/SizeConstraint.h"

namespace Hummingbird {
class IGraphicsContext;
namespace Layout {
class RenderObject;
}  // namespace Layout
}  // namespace Hummingbird

namespace Hummingbird::Layout::Metrics {

// The oversized available width a box is laid out at when what is wanted is its
// INTRINSIC size rather than a fitted one. Large enough that nothing wraps, so
// the box shrink-to-fits to its own content.
//
// One constant, because it was two: `InlineLayout::kInlineAtomicProbeWidth` and
// `FlexBox`'s file-local `kIntrinsicMeasureWidth` were the same 100000.0f under
// different names, and anything that reasons about "was this a probe?" has to
// recognise every one of them.
inline constexpr float kIntrinsicProbeWidth = 100000.0f;

struct ProbeResult {
    float width = 0.0f;
    float height = 0.0f;
    // The box's max-content CONTRIBUTION -- `max_content_width(box)` -- read
    // while the probe's geometry was still under it.
    //
    // Not the same number as `width` for a block-level box, which stretched to
    // the probe and is ~100000px wide; this one is derived from its content.
    // It is recorded here, rather than read by the caller afterwards, because
    // "afterwards" is only the probe's geometry on a cache MISS. On a hit the
    // box holds whatever was laid out last, and a caller that reads the tree
    // then is measuring some other pass. `FlexBox` did exactly that: an outer
    // row measured an item's automatic minimum (a 1px layout of its subtree),
    // the item's own flex container then asked for its child's flex base size,
    // the probe was a hit, and the child's "max-content" was read off the 1px
    // layout -- a three-line paragraph came out one character wide
    // (T-LAYOUT-FLEX-ITEM-NARROW-TEXT-1).
    float max_content_width = 0.0f;
};

// Is the geometry being produced right now going to be OVERWRITTEN by a later
// pass over the same subtree?
//
// This is the question a measuring box actually needs answered, and it is not
// the same as "is the constraint intrinsic". A box that measures a subtree
// usually lays it out again at the size it chose, and while that second pass is
// still coming the first pass's rects are scratch work. But not always — an
// atomic inline with no block-level child runs no second pass, because nothing
// inside it stretched to the probe, so its probe geometry is FINAL.
//
// Asking the wrong one of those two questions leaves ~100000px rects in the
// tree: a phantom scroll range across the whole document, and a page that
// hit-tests as if it were a hundred thousand pixels wide
// (T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1). Not a hypothetical — the first
// version of this change asked "is the constraint intrinsic" and broke exactly
// that test.
bool geometry_is_provisional();

// Declares that everything laid out while this is alive will be laid out again
// afterwards. Sticky in the true direction: once an ancestor has promised to
// redo the subtree a descendant cannot un-promise it, because the ancestor's
// pass covers the descendant too.
class ProvisionalGeometryScope {
public:
    explicit ProvisionalGeometryScope(bool provisional);
    ~ProvisionalGeometryScope();
    ProvisionalGeometryScope(const ProvisionalGeometryScope&) = delete;
    ProvisionalGeometryScope& operator=(const ProvisionalGeometryScope&) = delete;

private:
    bool m_previous;
};

// Is a STRETCH RETRY already promised further up, so that one down here would be
// redone and thrown away?
//
// Narrower than `geometry_is_provisional`, and deliberately a separate signal.
// "Provisional" means the rects in here are scratch -- callers may skip work
// that would only tidy them, and `probe_max_content` geometry is allowed to
// stand in. That is too strong for this: the pass that ends in a stretch needs
// each item's REAL height at its real width, or the line's cross size comes out
// wrong and the height it then imposes is wrong with it.
//
// Skipping a stretch retry changes no box's SIZE -- the cheap `set_rect` branch
// arrives at the same height -- it only leaves the INSIDE of a stretched box
// laid out for the height it had before. That is exactly what the promised redo
// repairs, and it is why deferring is sound here while declaring the geometry
// provisional would not be.
//
// This exists because story 10.4.2 made four sites re-enter layout after a
// stretch, and re-entering inside a construct that nests is how this engine has
// produced exponential layout twice before. Measured on nested flex rows that
// stretch at every level: 25 / 115 / 475 / 1915 / 7675 calls at depths 2 to 10,
// which is 2^depth.
bool stretch_retry_is_deferred();

// Declares that the box laid out while this is alive WILL be laid out again
// after its parent has decided a height for it. Sticky in the true direction,
// like the scope above: once an ancestor has promised the redo, a descendant's
// own retry is redundant whatever it thinks.
//
// The promise has to be unconditional. A site that opens this and then decides
// not to redo after all has silently discarded every retry underneath it, so
// the deferral is only sound where the redo happens even when the stretch turns
// out to be a no-op.
class DeferredStretchScope {
public:
    explicit DeferredStretchScope(bool deferred);
    ~DeferredStretchScope();
    DeferredStretchScope(const DeferredStretchScope&) = delete;
    DeferredStretchScope& operator=(const DeferredStretchScope&) = delete;

private:
    bool m_previous;
};

// Lays `box` out at the probe under MaxContent and reports the size it chose —
// AT MOST ONCE PER BOX PER LAYOUT PASS.
//
// The saving is the entire point. A box that measures a subtree and then lays
// it out again at the width it chose does the subtree twice, and if that
// subtree measures in turn, the cost DOUBLES per nesting level. Measured on
// nested fixtures before this existed: nine levels of inline-blocks cost 2557
// layout calls over 21 boxes, nine levels of flex containers 2046 — 122 and 97
// layouts per box. lemonde.fr, which nests cards seven deep, ran 87025 layout
// calls over 4954 boxes and spent 1748ms on one pass, against 3429 calls over
// 6018 boxes and 41ms for a page that does not nest
// (T-PERF-LAYOUT-CALL-MULTIPLIER-1).
//
// Caching is sound because a max-content size is a PURE FUNCTION of the
// subtree: it depends on the box's descendants, their computed styles and the
// font metrics, and none of those change while a layout pass is running. The
// available width cannot influence it — that is what makes it intrinsic. So
// two probes of one box inside one pass can only ever produce the same answer.
//
// The GEOMETRY behind that answer is a different matter, and this settles it:
// if the cached size was measured under a provisional scope and the caller is
// not itself provisional, the promised second pass never came, so one runs here
// before the answer is served.
ProbeResult probe_max_content(IGraphicsContext& context, RenderObject& box);

// The max-content contribution `probe_max_content` recorded for `box` in this
// pass, if it was probed. `intrinsic_width` asks before deriving the number
// from rects, for the reason given on `ProbeResult::max_content_width`.
std::optional<float> recorded_max_content_width(const RenderObject& box);

// Has `box` been probed in this pass — i.e. does it currently hold geometry
// from a probe rather than from an unrelated layout? Asked before REUSING that
// geometry in place of laying the box out again.
bool has_probe_geometry(const RenderObject& box);

// The narrowest `box` can be: its CONTENT-BASED minimum, cached for the pass on
// the same terms and for the same reason as the max-content probe above.
//
// Sound for the identical reason: a min-content size is a pure function of the
// subtree, so two askings inside one pass cannot disagree. Measured by laying
// the box out at the narrowest POSITIVE width — not zero, which
// `InlineLineBuilder::should_wrap` reads as "never wrap", returning the widest
// line rather than the narrowest (T-LAYOUT-WRAP-WIDTH-SENTINEL-1).
//
// The cache is what keeps the answer affordable. `FlexBox` asks once per item
// per SHRINKING LINE, and a container is laid out several times in a pass —
// basis probe, final pass, and again for every ancestor that measures it — so
// without caching the subtree is re-measured every time. Nested nine deep that
// cost 110 layout calls over 21 boxes where 44 was the bound
// (T-LAYOUT-FLEX-AUTO-MIN-SIZE-1).
//
// `laid_out` reports whether this call actually laid the box out, because that
// leaves the subtree holding measuring geometry the caller must overwrite. A
// cache hit touches nothing.
float probe_min_content(IGraphicsContext& context, RenderObject& box, bool* laid_out = nullptr);

// The SHRINK-TO-FIT width of `box` in the pass `input` describes: CSS 2.1
// §10.3.5's min(max(preferred minimum, available), preferred), as a border-box
// width. `input.bounds.width` is the available width (the caller has taken the
// box's margins out of it), `input.percent_basis` the containing block.
//
// Nothing when there is nothing to fit: the width is somebody's decision
// already (`imposed_width`, or an authored `width` that resolves in this pass),
// or the pass is a MIN-content measurement, where the box is laid out at the
// narrowest width anyway and its measurer reads the widest unbreakable unit.
//
// A MAX-content pass does fit, and the formula gives the box's own max-content
// there because the available width is the probe. That is what lets a measuring
// ancestor see floats side by side: filling the probe instead, each float of a
// `li { float: left }` menu inside a float took a 100000px row of its own, and
// the menu was measured, and then laid out, as a column (S084).
//
// The max-content size alone is NOT the answer when it does not fit: content
// wider than the space takes all of the space and wraps inside it, and the
// widest wrapped line is narrower than the box it wrapped in. Min-content is
// only measured in that case, since it can only matter there.
//
// Both probes are cached for the pass, so an ancestor that measures this box
// too pays for the subtree once. Both leave MEASURING geometry under the box:
// the caller lays the box out at the returned width afterwards, which is what
// the provisional scope held here promises the boxes inside. The probes resolve
// a percentage padding to zero (no containing block), so it is added back, as
// `measure_atomic_inline` does.
//
// One function for the two boxes §10.3.5 names that are block containers here:
// a `display: table` box (`ShrinkToFitBlockBox`) and a float
// (`FlowLayout::layout_float_child`). It was written for the first; floats went
// on filling their containing block until the second called it
// (T-LAYOUT-FLOAT-SHRINK-TO-FIT-1).
std::optional<float> shrink_to_fit_width(IGraphicsContext& context, RenderObject& box, const LayoutInput& input);

// A TABLE CELL's intrinsic widths, memoized for the pass — min and max, because
// a table's column algorithm needs both and they are separate measurements at
// separate probe widths.
//
// Kept here rather than in `RenderTableCell` so they share the `ProbePassScope`
// that already bounds every other intrinsic to one layout pass; sound for the
// same reason as the two probes above, since an intrinsic width is a pure
// function of the subtree.
//
// The saving is per NESTING LEVEL, and it is the whole reason this exists. A
// table lays each cell's subtree out three times — once for min-content, once
// for max-content, once for real — so a table inside a cell is laid out three
// times, and one inside that nine, and the cost is 3^depth. Measured before
// this: nine levels of nested tables cost 49,207 layout calls over 39 boxes
// (T-PERF-NESTED-TABLE-MEASUREMENT-1). Memoizing collapses the two measuring
// passes to one apiece per pass, whoever asks.
//
// A cache HIT lays nothing out, so it also leaves the cell's subtree holding
// whatever geometry it already had. That is safe here and nowhere else by
// accident: `layout_table_children` lays every cell out again at its used width
// immediately afterwards, and nothing between the two reads a cell's rect.
std::optional<float> cached_cell_intrinsic_width(const RenderObject& cell, bool min_content);
void cache_cell_intrinsic_width(const RenderObject& cell, bool min_content, float width);

// Bounds the lifetime of the cache to a single layout pass, so a stale
// intrinsic size cannot outlive the tree it was measured from. Opened by the
// OUTERMOST layout or intrinsic measurement on the stack and closed when it returns —
// nesting is counted, so the many reentrant calls inside a pass share one cache
// and the cache is emptied the moment the pass ends.
//
// Deliberately not a generation counter that someone has to remember to bump:
// measurement entry points also open a scope: they publish their cache results
// AFTER nested layout returns, and may be called without an enclosing layout.
// Keep lookup, measurement and publication inside the same scope.
class ProbePassScope {
public:
    ProbePassScope();
    ~ProbePassScope();
    ProbePassScope(const ProbePassScope&) = delete;
    ProbePassScope& operator=(const ProbePassScope&) = delete;
};

}  // namespace Hummingbird::Layout::Metrics
