#pragma once

#include <optional>
#include <utility>

#include "layout/RenderObject.h"
#include "layout/geometry/GeometryUtils.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/paint/RenderTreeTraversal.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Engine::HitTest {

template <typename ResultT, typename ResolveFn>
std::optional<ResultT> hit_test_z_order(const Layout::RenderObject* render_tree, const Layout::Point& point,
                                        const Layout::Rect& viewport, ResolveFn&& resolve) {
    if (!render_tree) {
        return std::nullopt;
    }
    if (!Layout::rect_contains_point(viewport, point)) {
        return std::nullopt;
    }

    // The root IS the viewport scroll container, so where the document is
    // scrolled to is a property of the tree rather than something every caller
    // has to carry down to here (story 10.2.1.1).
    Layout::Point offset{-render_tree->scroll_offset().x, -render_tree->scroll_offset().y};
    std::optional<ResultT> result;

    Layout::Positioning::traverse_render_tree_z_order(
        *render_tree, offset,
        [&](const Layout::RenderObject& node, const Layout::Rect& absolute, const Layout::Point& /*local_offset*/) {
            // A `clip:rect(...)` that collapses to an empty region hides the box
            // and its whole subtree from hit-testing (accessibility hide pattern).
            if (const auto* style = node.get_computed_style()) {
                if (style->position == Css::ComputedStyle::Position::Absolute && style->clip &&
                    style->clip->hides_content()) {
                    return Layout::Traversal::TraverseAction::SkipChildren;
                }
            }
            if (!Layout::rect_intersects(absolute, viewport) || !Layout::rect_contains_point(absolute, point)) {
                if (node.has_absolute_descendant()) {
                    return Layout::Traversal::TraverseAction::Continue;
                }
                return Layout::Traversal::TraverseAction::SkipChildren;
            }
            return Layout::Traversal::TraverseAction::Continue;
        },
        [&](const Layout::RenderObject& node, const Layout::Rect& absolute, const Layout::Point& /*local_offset*/) {
            // Nodes kept in the walk only to reach absolute descendants must not
            // resolve themselves: only boxes actually under the cursor may hit.
            if (!Layout::rect_contains_point(absolute, point)) {
                return Layout::Traversal::TraverseAction::Continue;
            }
            // `visibility:hidden`/`collapse` and `pointer-events:none` boxes are
            // transparent to hit-testing. Both properties are inherited, so a
            // descendant that re-enables (`visibility:visible`/`pointer-events:auto`)
            // still resolves on its own visit; the walk continues regardless.
            if (const auto* style = node.get_computed_style()) {
                if (style->visibility != Css::ComputedStyle::Visibility::Visible ||
                    style->pointer_events == Css::ComputedStyle::PointerEvents::None) {
                    return Layout::Traversal::TraverseAction::Continue;
                }
            }
            auto hit = resolve(node);
            if (hit) {
                result = std::move(*hit);
                return Layout::Traversal::TraverseAction::Stop;
            }
            return Layout::Traversal::TraverseAction::Continue;
        },
        Layout::Traversal::ChildOrder::Reverse);

    return result;
}

}  // namespace Hummingbird::Engine::HitTest
