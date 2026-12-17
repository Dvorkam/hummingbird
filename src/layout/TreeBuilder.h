#pragma once

#include <cstdint>
#include <memory>

#include "core/dom/Node.h"
#include "layout/RenderObject.h"

namespace Hummingbird::Layout {

class TreeBuilder {
public:
    template <DOM::NodeLike NodeT>
    std::unique_ptr<RenderObject> build(const NodeT* dom_root) {
        return build_impl(static_cast<const DOM::Node*>(dom_root));
    }

    // Siblings examined while deciding which whitespace-only text nodes make
    // a box, since the last reset. A cost counter in the manner of
    // `RenderObject::layout_call_count`: the build must look at each sibling a
    // bounded number of times, and wall-clock cannot say that in a test.
    static uint64_t whitespace_sibling_visits() { return s_whitespace_sibling_visits; }
    static void reset_whitespace_sibling_visits() { s_whitespace_sibling_visits = 0; }
    static void count_whitespace_sibling_visit() { ++s_whitespace_sibling_visits; }

private:
    std::unique_ptr<RenderObject> build_impl(const DOM::Node* dom_root);

    inline static uint64_t s_whitespace_sibling_visits = 0;
};

}  // namespace Hummingbird::Layout
