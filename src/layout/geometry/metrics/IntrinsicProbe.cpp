#include "layout/geometry/metrics/IntrinsicProbe.h"

#include <algorithm>
#include <optional>
#include <unordered_map>

#include "layout/RenderObject.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"

namespace Hummingbird::Layout::Metrics {

namespace {
struct Entry {
    ProbeResult size;
    // True while the subtree still holds probe geometry that its measurer
    // expected a later pass to overwrite.
    bool provisional = false;
};

// Layout is single-threaded — it runs on the thread that owns the window, and
// nothing in the engine lays a second document out in parallel. A file-local
// cache is therefore safe, and threading a cache object through would mean
// passing it down through `measure_inline` and back out through every
// `layout_impl` override: a great deal of interface for a pass-local detail
// (AGENTS.md's interface-tax check).
struct ProbeCache {
    std::unordered_map<const RenderObject*, Entry> entries;
    // Content-based minimums, same lifetime and same soundness argument as the
    // max-content entries above; separate because they answer a different
    // question and a box may be asked for one without the other.
    std::unordered_map<const RenderObject*, float> minimums;
    // Table cell intrinsics, one map per question. Separate from `minimums`
    // above, which answers a different one: that is a box's content-based
    // minimum as flex measures it, this is a cell's min-content width with its
    // own insets folded in the way the column algorithm wants them.
    std::unordered_map<const RenderObject*, float> cell_min_widths;
    std::unordered_map<const RenderObject*, float> cell_max_widths;
    int depth = 0;
    bool provisional = false;
    bool stretch_deferred = false;
};

ProbeCache& cache() {
    static ProbeCache instance;
    return instance;
}
}  // namespace

bool geometry_is_provisional() {
    return cache().provisional;
}

ProvisionalGeometryScope::ProvisionalGeometryScope(bool provisional) : m_previous(cache().provisional) {
    cache().provisional = m_previous || provisional;
}

ProvisionalGeometryScope::~ProvisionalGeometryScope() {
    cache().provisional = m_previous;
}

std::optional<float> cached_cell_intrinsic_width(const RenderObject& cell, bool min_content) {
    const auto& map = min_content ? cache().cell_min_widths : cache().cell_max_widths;
    if (const auto found = map.find(&cell); found != map.end()) {
        return found->second;
    }
    return std::nullopt;
}

void cache_cell_intrinsic_width(const RenderObject& cell, bool min_content, float width) {
    auto& map = min_content ? cache().cell_min_widths : cache().cell_max_widths;
    map[&cell] = width;
}

bool stretch_retry_is_deferred() {
    return cache().stretch_deferred;
}

DeferredStretchScope::DeferredStretchScope(bool deferred) : m_previous(cache().stretch_deferred) {
    cache().stretch_deferred = m_previous || deferred;
}

DeferredStretchScope::~DeferredStretchScope() {
    cache().stretch_deferred = m_previous;
}

ProbePassScope::ProbePassScope() {
    ++cache().depth;
}

ProbePassScope::~ProbePassScope() {
    if (--cache().depth == 0) {
        cache().entries.clear();
        cache().minimums.clear();
        cache().cell_min_widths.clear();
        cache().cell_max_widths.clear();
        cache().provisional = false;
    }
}

namespace {

// A child's min-content width, from the table when it is already there.
//
// `cache_subtree_min_content` fills the table depth-first, so by the time a
// parent is measured every one of its children is already in it — and taking
// the answer from the table instead of re-deriving it is what keeps that walk
// linear rather than quadratic.
//
// The two short-circuits mirror `intrinsic_width` exactly, and have to: a box
// laid out to an explicit width, or one that sizes itself rather than
// stretching, is its own answer and is never entered in the table.
float cached_child_min_content(RenderObject& child, IntrinsicSize which) {
    if (which != IntrinsicSize::MinContent) {
        return intrinsic_width(child, which);
    }
    const auto* style = child.get_computed_style();
    if (style && style->width.has_value() && !style->width->has_percent) {
        return child.get_rect().width;
    }
    if (static_cast<bool>(child.Inline())) {
        return child.get_rect().width;
    }
    if (const auto found = cache().minimums.find(&child); found != cache().minimums.end()) {
        return found->second;
    }
    return intrinsic_width(child, which);
}

// The min-content width of a box whose subtree is ALREADY laid out at
// min-content, read out of the rects without laying anything out again.
//
// A box with no CHILDREN decomposes into nothing and the loop returns its
// insets. That is right for an empty box and wrong for one that carries content
// itself — a text run placed straight into the render tree reported a minimum of
// zero, so a tight row squeezed it to nothing. An AUTHORED width is excluded
// because it is a statement about the box rather than its content: an empty
// `width: 200px` item may still be squeezed to nothing.
//
// That exclusion also catches REPLACED leaves, which is wrong and is not fixed
// here: an intrinsically 100px `<img>` declared `width: 200px` has a content
// minimum of 100 and is reported as having none. The obvious discriminator —
// "does the box take part in inline layout" — does not work, because
// `RenderImage::should_inline` gates on the computed `display`, and blockifying
// flex items makes every replaced item block-level, so `Inline()` is false for
// exactly the boxes it would need to catch. A correct fix needs a predicate for
// "carries intrinsic content" that does not mean "is inline-level"
// (T-LAYOUT-REPLACED-CONTENT-MINIMUM-1).
float min_content_from_current_geometry(RenderObject& box) {
    const auto* style = box.get_computed_style();
    const Insets insets = compute_insets(style);
    float minimum =
        intrinsic_content_right(box, insets, IntrinsicSize::MinContent, &cached_child_min_content) + insets.right;
    if (box.get_children().empty()) {
        const bool authored_width = style && style->width.has_value() && !style->width->has_percent;
        if (!authored_width) {
            minimum = std::max(minimum, box.get_rect().width);
        }
    }
    // Clamped by the box's own min/max-width, as `intrinsic_width` clamps it:
    // the table filled here answers for the same children that function would
    // otherwise be asked about, and a cache hit must not disagree with a miss.
    return clamp_border_box_width_to_min_max(style, insets, minimum, std::nullopt);
}

// Records the min-content width of every box in a subtree that has just been
// laid out at min-content.
//
// This is where the nesting cost goes. Laying one box out at a wrap width lays
// its WHOLE subtree out at that width too, so every box inside is momentarily
// sitting at its own min-content size — the answer for all of them is on the
// floor, free, and gone the instant anything is laid out again. Without taking
// it, each nested container re-measured its own items later: one full subtree
// layout per level, quadratic in depth, and 97.4 layout calls per box at nine
// levels where the bound is 3.3.
//
// It is taken HERE, and only here, because this is the one place the precondition
// is known rather than assumed. An earlier version let `FlexBox` cache from its
// basis loop during a min-content pass, which looked equivalent and was not: an
// item whose basis comes from an authored `width` or `flex-basis` is resolved
// from style and never laid out there, so that write published whatever rects
// the item happened to be carrying — a previous pass's max-content, or nothing
// at all — as its minimum, for every later reader in the pass to believe.
//
// Depth-first, so a parent is measured after the children it decomposes into.
// `emplace` never overwrites: a value measured directly is at least as good.
void cache_subtree_min_content(RenderObject& box) {
    for (const auto& child : box.get_children()) {
        if (child) {
            cache_subtree_min_content(*child);
        }
    }
    cache().minimums.emplace(&box, min_content_from_current_geometry(box));
}

}  // namespace

float probe_min_content(IGraphicsContext& context, RenderObject& box, bool* laid_out) {
    // A standalone probe must own the writes after box.layout() returns too.
    // Otherwise layout's scope ends first and these raw-pointer keys outlive
    // the measured tree. Nested probes share the enclosing pass as before.
    ProbePassScope pass;
    if (laid_out) {
        *laid_out = false;
    }
    if (const auto found = cache().minimums.find(&box); found != cache().minimums.end()) {
        return found->second;
    }
    // The narrowest POSITIVE width, so every run wraps at its first opportunity
    // and each unbreakable unit lands on its own line; the widest line is then
    // the min-content size. Zero would mean "never wrap" and return the widest.
    constexpr float kMinContentMeasureWidth = 1.0f;
    // Except a REPLACED box asked about itself (a picture that is a flex item):
    // its own min-content size is its natural size (CSS Sizing 3 §5.1). The
    // min-content pass sizes a picture with a percentage width or max-width to
    // nothing, because that is its CONTRIBUTION to the box around it (§5.2.2,
    // `ReplacedSizing::percent_bases`); here there is no box around it, and the
    // two passes otherwise size a replaced box alike.
    const SizeConstraint measure_pass = box.is_replaced() ? SizeConstraint::MaxContent : SizeConstraint::MinContent;
    box.layout(context, {Rect{0.0f, 0.0f, kMinContentMeasureWidth, 0.0f}, measure_pass});
    if (laid_out) {
        *laid_out = true;
    }
    // Decomposed into children rather than asked of `intrinsic_width`, which
    // short-circuits on an explicit width and would hand back the declared size
    // instead of the content's.
    //
    // Every DESCENDANT is recorded at the same time. The layout above put the
    // whole subtree at min-content, so their answers cost nothing to read now
    // and a full subtree layout each if they are asked for later.
    cache_subtree_min_content(box);
    const float minimum = min_content_from_current_geometry(box);
    return minimum;
}

bool has_probe_geometry(const RenderObject& box) {
    const auto& entries = cache().entries;
    return entries.find(&box) != entries.end();
}

std::optional<float> recorded_max_content_width(const RenderObject& box) {
    const auto& entries = cache().entries;
    if (const auto found = entries.find(&box); found != entries.end()) {
        return found->second.size.max_content_width;
    }
    return std::nullopt;
}

ProbeResult probe_max_content(IGraphicsContext& context, RenderObject& box) {
    ProbePassScope pass;
    const bool provisional = geometry_is_provisional();
    if (const auto found = cache().entries.find(&box); found != cache().entries.end()) {
        // Copied, not held. `box.layout()` below recurses, and a nested probe
        // inserting its own entry can rehash this very map — which invalidates
        // `found` even though the element it names is untouched. Reading
        // through it afterwards is undefined, and quietly so: the node itself
        // stays alive on the implementations we build against, so the read
        // usually succeeds and neither the suite nor ASan has anything to
        // catch. Nothing here may outlive the call.
        const ProbeResult size = found->second.size;
        if (!found->second.provisional || provisional) {
            return size;
        }
        // The size is still right — it is intrinsic — but the rects under it
        // are the probe's, left there by a pass that expected to be redone.
        // Nobody is coming, so settle them at the width already measured
        // rather than measuring the subtree again from scratch.
        box.layout(context, {Rect{0.0f, 0.0f, size.width, 0.0f}, SizeConstraint::Definite});
        if (const auto settled = cache().entries.find(&box); settled != cache().entries.end()) {
            settled->second.provisional = false;
        }
        return size;
    }
    box.layout(context, {Rect{0.0f, 0.0f, kIntrinsicProbeWidth, 0.0f}, SizeConstraint::MaxContent});
    // Likewise looked up only after the recursion has finished.
    // The contribution is taken NOW, while the rects under the box are this
    // probe's. It is a walk of rects the layout above just wrote, so it costs
    // less than that layout did and is paid once per box per pass.
    const Entry entry{{box.get_rect().width, box.get_rect().height, max_content_width(box)}, provisional};
    cache().entries.emplace(&box, entry);
    return entry.size;
}

std::optional<float> shrink_to_fit_width(IGraphicsContext& context, RenderObject& box, const LayoutInput& input) {
    if (input.constraint == SizeConstraint::MinContent || input.imposed_width.has_value()) {
        return std::nullopt;
    }
    const auto* style = box.get_computed_style();
    const std::optional<float> percent_basis = definite_percent_basis(input);
    if (style && style->width.has_value() && (!style->width->has_percent || percent_basis.has_value())) {
        return std::nullopt;
    }
    const float available = input.bounds.width;
    const float percent_padding = percent_basis ? percent_padding_inline(style, *percent_basis) : 0.0f;
    ProvisionalGeometryScope provisional(true);
    // The CONTRIBUTION, not the probe's rect: a block laid out at the probe is
    // as wide as the probe.
    float used = probe_max_content(context, box).max_content_width + percent_padding;
    if (used > available) {
        used = std::max(probe_min_content(context, box) + percent_padding, available);
    }
    return used;
}

}  // namespace Hummingbird::Layout::Metrics
