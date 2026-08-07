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
            // Being a scroll container is not enough — the USER has to be able
            // to scroll it. `overflow: hidden` is a scroll container (that is
            // what makes it clip) whose content overflows by definition, so
            // asking only those two questions routes the gesture into a box
            // nobody can scroll, which then absorbs it. With the latch below
            // that swallowed the rest of the gesture too, and the page stopped
            // responding to the wheel wherever a clipped box sat under the
            // pointer.
            if (const auto* style = node.get_computed_style()) {
                const auto range = node.scroll_range();
                const bool takes_y = range.y > 0.0f && axis_is_user_scrollable(style->overflow_y);
                const bool takes_x = range.x > 0.0f && axis_is_user_scrollable(style->overflow_x);
                if (takes_x || takes_y) {
                    chain.push_back(&node);
                }
            }
            return Traversal::TraverseAction::Continue;
        },
        [](RenderObject&, const Rect&, const Point&) { return Traversal::TraverseAction::Continue; });

    // Collected outermost-first; the gesture belongs to the innermost box.
    std::reverse(chain.begin(), chain.end());
    return chain;
}

// The overflow the VIEWPORT takes from the document (CSS 2.1 §11.1.1): from the
// root element, or from `body` when the root leaves it `visible`.
//
// This is the other half of propagation. `RenderObject::is_scroll_container`
// already stops `html`/`body` CLIPPING their own content — without which a page
// that sets `overflow: hidden` on either renders blank. This half is what makes
// that declaration do what the author meant: stop the PAGE scrolling.
inline Css::ComputedStyle::Overflow viewport_overflow_y(const RenderObject& root) {
    const RenderObject* html = nullptr;
    for (const auto& child : root.get_children()) {
        if (child && child->is_document_element_box()) {
            html = child.get();
            break;
        }
    }
    if (!html) {
        return Css::ComputedStyle::Overflow::Visible;
    }
    if (const auto* style = html->get_computed_style();
        style && style->overflow_y != Css::ComputedStyle::Overflow::Visible) {
        return style->overflow_y;  // the root element wins
    }
    // The root left it visible, so `body` gets to speak.
    for (const auto& child : html->get_children()) {
        if (child && child->is_body_box()) {
            if (const auto* style = child->get_computed_style()) {
                return style->overflow_y;
            }
        }
    }
    return Css::ComputedStyle::Overflow::Visible;
}

// Whether the user may scroll the page at all. `hidden` propagated to the
// viewport means no — which is how a modal or a fullscreen app pins the page
// behind it, and getting it wrong makes those pages scroll under their overlay.
inline bool viewport_is_scrollable(const RenderObject& root) {
    return viewport_overflow_y(root) != Css::ComputedStyle::Overflow::Hidden;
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
