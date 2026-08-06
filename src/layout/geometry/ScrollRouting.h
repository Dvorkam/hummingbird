#pragma once

#include <algorithm>
#include <vector>

#include "layout/RenderObject.h"
#include "layout/geometry/GeometryUtils.h"
#include "layout/geometry/ScrollContainer.h"
#include "layout/paint/RenderTreeTraversal.h"

namespace Hummingbird::Layout::Scroll {

// Routes a scroll gesture to the right box, story 10.2.1.4.
//
// A wheel turn belongs to the INNERMOST scrollable container under the pointer,
// not to the document — that is what makes a comment pane, a sidebar or a code
// block scroll on its own. When that container has reached its limit the
// remainder CHAINS outward to its ancestors and finally to the viewport;
// without chaining a pane that has hit its end silently swallows the gesture
// and the page underneath feels stuck, which reads as the browser ignoring the
// user.
//
// The chain is collected with the same traversal the painter and hit-test walk,
// so "under the pointer" means the same thing to all three.
inline std::vector<RenderObject*> scroll_chain_at(RenderObject& tree, const Point& point, const Rect& viewport) {
    std::vector<RenderObject*> chain;
    Traversal::traverse_render_tree(
        tree, Point{0.0f, 0.0f},
        [&](RenderObject& node, const Rect& absolute, const Point&) {
            if (!rect_contains_point(absolute, point)) {
                // A box that does not contain the pointer cannot be scrolled by
                // it, and neither can anything inside it.
                return Traversal::TraverseAction::SkipChildren;
            }
            if (node.is_scroll_container() && node.scroll_range().scrollable()) {
                chain.push_back(&node);
            }
            return Traversal::TraverseAction::Continue;
        },
        [](RenderObject&, const Rect&, const Point&) { return Traversal::TraverseAction::Continue; });

    // Collected outermost-first; the gesture belongs to the innermost box.
    std::reverse(chain.begin(), chain.end());
    return chain;
}

// Applies `delta` at `point`, innermost box first, passing whatever each box
// cannot absorb to the next one out. Returns the part nobody could take, which
// the caller may hand to the viewport (or ignore, to stop the gesture escaping
// the page).
inline Point scroll_at(RenderObject& tree, const Point& point, Point delta, const Rect& viewport) {
    for (auto* container : scroll_chain_at(tree, point, viewport)) {
        Point offset = container->scroll_offset();
        delta = consume(offset, container->scroll_range(), delta);
        container->set_scroll_offset(offset);
        if (delta.x == 0.0f && delta.y == 0.0f) {
            break;
        }
    }
    return delta;
}

}  // namespace Hummingbird::Layout::Scroll
