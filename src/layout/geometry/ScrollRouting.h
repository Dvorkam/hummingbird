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

// One box under the pointer that clips or scrolls, and whether the gesture may
// go to it. Rejected candidates are kept because "what it tried to scroll" is
// only half the question — the useful half is usually what it DECLINED to
// scroll and why, which is unrecoverable from the chain alone.
struct ScrollCandidate {
    RenderObject* node = nullptr;
    Rect absolute{};
    ScrollRange range{};
    Css::ComputedStyle::Overflow overflow_x = Css::ComputedStyle::Overflow::Visible;
    Css::ComputedStyle::Overflow overflow_y = Css::ComputedStyle::Overflow::Visible;
    bool eligible = false;  // the USER may scroll it on an axis that has range
    Point taken{};          // filled in by `scroll_at`
};

// Every scroll container under the pointer, innermost first.
inline std::vector<ScrollCandidate> scroll_candidates_at(RenderObject& tree, const Point& point, const Rect& viewport) {
    std::vector<ScrollCandidate> found;
    Traversal::traverse_render_tree(
        tree, Point{0.0f, 0.0f},
        [&](RenderObject& node, const Rect& absolute, const Point&) {
            const bool contains = rect_contains_point(absolute, point);
            if (!contains) {
                // The pointer is outside this box — but `overflow: visible` lets
                // a descendant paint outside it, and such a descendant can be a
                // scroll container in its own right. Pruning on the BORDER box
                // therefore loses panes that are plainly visible under the
                // cursor, which is half of T-SCROLL-VISUAL-OVERFLOW-1.
                //
                // The visual overflow rect is the honest bound: it covers this
                // box and everything escaping it, so a pointer outside THAT
                // cannot be over anything inside. Pruning on it keeps the walk
                // as narrow as the old border-box test in the common case —
                // without it every wheel tick would walk the entire tree.
                // `visual_overflow` covers the descendants only, so union it
                // with the border box to get everything this subtree can reach.
                const Rect& overflow = node.visual_overflow();
                const float left = std::min(0.0f, overflow.x);
                const float top = std::min(0.0f, overflow.y);
                const float right = std::max(absolute.width, overflow.x + overflow.width);
                const float bottom = std::max(absolute.height, overflow.y + overflow.height);
                const Rect reach{absolute.x + left, absolute.y + top, right - left, bottom - top};
                // A box that clips cannot let anything escape, so its border box
                // is already the whole story.
                if (node.is_scroll_container() || !rect_contains_point(reach, point)) {
                    return Traversal::TraverseAction::SkipChildren;
                }
                // Keep descending: a descendant may still be under the pointer,
                // but this box itself is not a candidate.
                return Traversal::TraverseAction::Continue;
            }
            const auto* style = node.get_computed_style();
            if (!style || !node.is_scroll_container()) {
                return Traversal::TraverseAction::Continue;
            }
            ScrollCandidate candidate;
            candidate.node = &node;
            candidate.absolute = absolute;
            candidate.range = node.scroll_range();
            candidate.overflow_x = style->overflow_x;
            candidate.overflow_y = style->overflow_y;
            // Being a scroll container is not enough — the USER has to be able
            // to scroll it. `overflow: hidden` is a scroll container (that is
            // what makes it clip) whose content overflows by definition, so
            // asking only those two questions routes the gesture into a box
            // nobody can scroll, which then absorbs it. With the gesture latch
            // that swallowed the rest of the gesture too, and the page stopped
            // responding to the wheel wherever a clipped box sat under the
            // pointer (T-SCROLL-HIDDEN-SWALLOWS-GESTURE-1).
            candidate.eligible = (candidate.range.y > 0.0f && axis_is_user_scrollable(style->overflow_y)) ||
                                 (candidate.range.x > 0.0f && axis_is_user_scrollable(style->overflow_x));
            found.push_back(candidate);
            return Traversal::TraverseAction::Continue;
        },
        [](RenderObject&, const Rect&, const Point&) { return Traversal::TraverseAction::Continue; });

    // Collected outermost-first; the gesture belongs to the innermost box.
    std::reverse(found.begin(), found.end());
    return found;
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
//
// `trace`, when given, is filled with every candidate under the pointer —
// eligible or not — and how much each one took. That is the shape a scroll
// investigation actually needs: "nothing moved" is compatible with an empty
// chain, with a full chain that consumed nothing, and with a clipped box eating
// the gesture, and those three want completely different fixes.
inline Point scroll_at(RenderObject& tree, const Point& point, Point delta, const Rect& viewport,
                       std::vector<ScrollCandidate>* trace = nullptr) {
    auto candidates = scroll_candidates_at(tree, point, viewport);
    for (auto& candidate : candidates) {
        if (!candidate.eligible) {
            continue;
        }
        Point offset = candidate.node->scroll_offset();
        const Point before = offset;
        const bool can_scroll_x = candidate.range.x > 0.0f && axis_is_user_scrollable(candidate.overflow_x);
        const bool can_scroll_y = candidate.range.y > 0.0f && axis_is_user_scrollable(candidate.overflow_y);
        const Point accepted{can_scroll_x ? delta.x : 0.0f, can_scroll_y ? delta.y : 0.0f};
        const Point remainder = consume(offset, candidate.range, accepted);
        // A box consumes only the axes whose overflow value permits user
        // scrolling. Preserve the other component for an ancestor or viewport;
        // eligibility on one axis must not make `overflow: hidden` scroll on
        // the other.
        if (can_scroll_x) delta.x = remainder.x;
        if (can_scroll_y) delta.y = remainder.y;
        candidate.node->set_scroll_offset(offset);
        candidate.taken = Point{offset.x - before.x, offset.y - before.y};
        if (delta.x == 0.0f && delta.y == 0.0f) {
            break;
        }
    }
    if (trace) {
        *trace = std::move(candidates);
    }
    return delta;
}

}  // namespace Hummingbird::Layout::Scroll
