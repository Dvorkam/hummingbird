#pragma once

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

// Records a minimum somebody obtained WITHOUT paying for a layout, so the probe
// above can serve it later.
//
// The saving is what makes nesting affordable. Laying one box out at a wrap
// width lays its whole subtree out at that width too, so every flex item inside
// it is momentarily sitting at its own min-content size — the answer for all of
// them is on the floor, free, and gone the instant anything is laid out again.
// Without this each nested container re-measured its own item later, one full
// subtree layout per level, which is quadratic in depth
// (T-LAYOUT-FLEX-AUTO-MIN-SIZE-1).
//
// Caller's responsibility that the box really is at min-content geometry right
// now; there is no way for this to check.
void cache_min_content(const RenderObject& box, float minimum);

// Bounds the lifetime of the cache to a single layout pass, so a stale
// intrinsic size cannot outlive the tree it was measured from. Opened by the
// OUTERMOST `RenderObject::layout()` on the stack and closed when it returns —
// nesting is counted, so the many reentrant calls inside a pass share one cache
// and the cache is emptied the moment the pass ends.
//
// Deliberately not a generation counter that someone has to remember to bump:
// every layout, in the app and in every test, goes through `layout()`, so
// scoping it there means there is no entry point that can forget.
class ProbePassScope {
public:
    ProbePassScope();
    ~ProbePassScope();
    ProbePassScope(const ProbePassScope&) = delete;
    ProbePassScope& operator=(const ProbePassScope&) = delete;
};

}  // namespace Hummingbird::Layout::Metrics
