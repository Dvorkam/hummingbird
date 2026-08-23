#include "layout/geometry/metrics/IntrinsicProbe.h"

#include <unordered_map>

#include "layout/RenderObject.h"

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
        cache().provisional = false;
    }
}

bool has_probe_geometry(const RenderObject& box) {
    const auto& entries = cache().entries;
    return entries.find(&box) != entries.end();
}

ProbeResult probe_max_content(IGraphicsContext& context, RenderObject& box) {
    const bool provisional = geometry_is_provisional();
    auto& entries = cache().entries;
    if (const auto found = entries.find(&box); found != entries.end()) {
        if (found->second.provisional && !provisional) {
            // The size is still right — it is intrinsic — but the rects under
            // it are the probe's, left there by a pass that expected to be
            // redone. Nobody is coming, so settle them at the width already
            // measured rather than measuring the subtree again from scratch.
            box.layout(context, {Rect{0.0f, 0.0f, found->second.size.width, 0.0f}, SizeConstraint::Definite});
            found->second.provisional = false;
        }
        return found->second.size;
    }
    box.layout(context, {Rect{0.0f, 0.0f, kIntrinsicProbeWidth, 0.0f}, SizeConstraint::MaxContent});
    const Entry entry{{box.get_rect().width, box.get_rect().height}, provisional};
    entries.emplace(&box, entry);
    return entry.size;
}

}  // namespace Hummingbird::Layout::Metrics
