#pragma once

#include <cstddef>
#include <utility>
#include <vector>

#include "core/dom/Node.h"

namespace Hummingbird::DOM {

// Count every node, including the parser's synthetic root and text nodes.
// The budget is deliberately below the stack limit measured in instrumented
// builds; every recursive consumer of the DOM inherits this bound.
inline constexpr size_t kMaxDomDepth = 96;

inline size_t node_depth(const Node* node) {
    size_t depth = 0;
    for (; node; node = node->get_parent()) ++depth;
    return depth;
}

inline bool can_append_at_depth(const Node* parent, const Node* child) {
    if (!parent || !child) return false;
    const size_t child_depth = node_depth(parent) + 1;
    if (child_depth > kMaxDomDepth) return false;

    // Moving a detached subtree can exceed the budget even when its root fits.
    // Walk iteratively so checking a hostile tree cannot itself overflow.
    std::vector<std::pair<const Node*, size_t>> pending{{child, child_depth}};
    while (!pending.empty()) {
        auto [current, depth] = pending.back();
        pending.pop_back();
        if (depth > kMaxDomDepth) return false;
        for (const auto& descendant : current->get_children()) {
            pending.emplace_back(descendant.get(), depth + 1);
        }
    }
    return true;
}

inline bool can_append_leaf_at_depth(const Node* parent) {
    return parent && node_depth(parent) < kMaxDomDepth;
}

}  // namespace Hummingbird::DOM
