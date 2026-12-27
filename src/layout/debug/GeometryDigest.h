#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "layout/RenderObject.h"

namespace Hummingbird::Layout::Debug {

// A cheap fingerprint of every box's geometry in the tree.
//
// `T-PERF-RELAYOUT-ON-LOAD-1` measured that a page load runs ten to thirty
// WHOLE-DOCUMENT layouts, most of them triggered by arriving images, and named
// two candidate levers — coalesce arrivals per tick, or scope the relayout to
// the subtree that changed. The ticket says to measure before choosing, and the
// measurement it needs is not how many passes run but **how many of them change
// anything**. A pass that produces byte-identical geometry is pure waste and
// coalescing removes it; a pass that changes one subtree is the case scoping is
// for. Those want different fixes and the pass count alone cannot tell them
// apart.
//
// Content height was already logged and is not enough: a box can move, or a
// column can rebalance, without the document getting taller. This walks every
// rect.
//
// Deliberately a hash rather than a count or a sum. A sum of coordinates
// cancels — one box moving left by ten while another moves right by ten is a
// real change and an unchanged total — and that is exactly the shape of a
// reflow. Order matters here, which is why the mix folds in position.
inline uint64_t geometry_digest(const RenderObject& root) {
    uint64_t hash = 1469598103934665603ULL;  // FNV-1a offset basis
    const auto mix = [&hash](float value) {
        // Bit-identical comparison on purpose: this asks "did anything move",
        // and a sub-pixel move is still a move. Rounding here would hide the
        // very churn the measurement is looking for.
        uint32_t bits = 0;
        static_assert(sizeof(bits) == sizeof(value), "float is not 32 bits");
        std::memcpy(&bits, &value, sizeof(bits));
        hash ^= bits;
        hash *= 1099511628211ULL;  // FNV-1a prime
    };
    const auto visit = [&mix](const RenderObject& box, auto&& self) -> void {
        const Rect& rect = box.get_rect();
        mix(rect.x);
        mix(rect.y);
        mix(rect.width);
        mix(rect.height);
        for (const auto& child : box.get_children()) {
            if (child) self(*child, self);
        }
    };
    visit(root, visit);
    return hash;
}

}  // namespace Hummingbird::Layout::Debug
