#pragma once

#include <optional>
#include <utility>

#include "core/dom/Node.h"
#include "layout/RenderObject.h"
#include "layout/geometry/GeometryUtils.h"
#include "layout/paint/StackingContext.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Engine::HitTest {

// The topmost thing under `point` that `resolve` accepts.
//
// "Topmost" means exactly one thing since story 10.3.1: last in the paint order.
// So this walks the painter's own list backwards rather than re-deriving the
// order from the tree, and paint/hit-test agreement is no longer a rule two
// walkers have to keep separately — there is one list. The failure that
// prevents (the user clicking something other than what is drawn under the
// cursor) has shipped here twice: an `overflow` clip the painter honoured and
// the hit-test did not left DuckDuckGo blank while its search field still took
// typing.
template <typename ResultT, typename ResolveFn>
std::optional<ResultT> hit_test_z_order(const Layout::RenderObject* render_tree, const Layout::Point& point,
                                        const Layout::Rect& viewport, ResolveFn&& resolve) {
    if (!render_tree) {
        return std::nullopt;
    }
    if (!Layout::rect_contains_point(viewport, point)) {
        return std::nullopt;
    }

    const auto order = Layout::Stacking::build_paint_order(*render_tree, &viewport);
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        // The scroll indicator is drawn, not clicked — making it draggable is
        // T-SCROLLBAR-INTERACTIVE-1.
        if (it->kind != Layout::Stacking::PaintEntry::Kind::Box || !it->node) {
            continue;
        }
        if (!Layout::rect_contains_point(it->absolute, point)) {
            continue;
        }
        // Content a container clipped away is not clickable either: the clip on
        // the entry is the same one the painter applied to it.
        if (it->clip && !Layout::rect_contains_point(*it->clip, point)) {
            continue;
        }
        // `visibility:hidden`/`collapse` and `pointer-events:none` boxes are
        // transparent to hit-testing. Both are inherited, so a descendant that
        // re-enables one still gets its own entry and can be hit.
        if (const auto* style = it->node->get_computed_style()) {
            if (style->visibility != Css::ComputedStyle::Visibility::Visible ||
                style->pointer_events == Css::ComputedStyle::PointerEvents::None) {
                continue;
            }
        }
        if (auto hit = resolve(*it->node, it->absolute)) {
            return hit;
        }
    }
    return std::nullopt;
}

// The DOM node a click at `point` targets: that of the topmost box there, or
// nullptr. One definition, because the click event and the activation that
// follows it (a checkbox ticking, a label passing the click on) must agree on
// the target. A `::before`/`::after` box has no node of its own; a click on
// one targets its originating element, as in every browser (it used to fall
// through to whatever lay behind the generated content).
inline DOM::Node* topmost_dom_node(const Layout::RenderObject* render_tree, const Layout::Point& point,
                                   const Layout::Rect& viewport) {
    auto target = hit_test_z_order<DOM::Node*>(
        render_tree, point, viewport,
        [](const Layout::RenderObject& node, const Layout::Rect&) -> std::optional<DOM::Node*> {
            if (const auto* dom = node.get_dom_node()) {
                return const_cast<DOM::Node*>(dom);
            }
            if (const auto* originating = node.originating_element()) {
                return const_cast<DOM::Node*>(originating);
            }
            return std::nullopt;
        });
    return target.value_or(nullptr);
}

}  // namespace Hummingbird::Engine::HitTest
