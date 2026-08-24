#include "layout/geometry/metrics/IntrinsicProbe.h"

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
    int depth = 0;
    bool provisional = false;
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

ProbePassScope::ProbePassScope() {
    ++cache().depth;
}

ProbePassScope::~ProbePassScope() {
    if (--cache().depth == 0) {
        cache().entries.clear();
        cache().minimums.clear();
        cache().provisional = false;
    }
}

void cache_min_content(const RenderObject& box, float minimum) {
    cache().minimums.emplace(&box, minimum);
}

float probe_min_content(IGraphicsContext& context, RenderObject& box, bool* laid_out) {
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
    box.layout(context, {Rect{0.0f, 0.0f, kMinContentMeasureWidth, 0.0f}, SizeConstraint::MinContent});
    if (laid_out) {
        *laid_out = true;
    }
    // Decomposed into children rather than asked of `intrinsic_width`, which
    // short-circuits on an explicit width and would hand back the declared size
    // instead of the content's.
    const Insets insets = compute_insets(box.get_computed_style());
    const float minimum = intrinsic_content_right(box, insets, IntrinsicSize::MinContent) + insets.right;
    // Inserted only after the recursion above has finished, so no iterator into
    // this map is held across a layout that can rehash it.
    cache().minimums.emplace(&box, minimum);
    return minimum;
}

bool has_probe_geometry(const RenderObject& box) {
    const auto& entries = cache().entries;
    return entries.find(&box) != entries.end();
}

ProbeResult probe_max_content(IGraphicsContext& context, RenderObject& box) {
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
    const Entry entry{{box.get_rect().width, box.get_rect().height}, provisional};
    cache().entries.emplace(&box, entry);
    return entry.size;
}

}  // namespace Hummingbird::Layout::Metrics
