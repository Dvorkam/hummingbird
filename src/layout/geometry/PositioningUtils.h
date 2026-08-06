#pragma once

#include <algorithm>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/geometry/Geometry.h"
#include "layout/paint/RenderTreeTraversal.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout::Positioning {

inline bool is_positioned(const Css::ComputedStyle* style) {
    return style && style->position != Css::ComputedStyle::Position::Static;
}

inline bool is_absolute(const Css::ComputedStyle* style) {
    return style && style->position == Css::ComputedStyle::Position::Absolute;
}

// The z-index sibling sort that stood here is gone, story 10.3.1. It sorted each
// node's DIRECT children by `z_index.value_or(0)` — a model in which a page's
// paint order is decided one parent at a time. It cannot express a positioned
// box sorting into an ancestor's stacking context, a negative z-index painting
// behind its parent's background, or `z-index: auto` differing from `z-index: 0`.
// `Layout::Stacking::build_paint_order` replaces it with the real Appendix E
// order, and everything that used to walk the tree in "z-order" now reads that
// one list.

void apply_positioning(RenderObject& root, IGraphicsContext& context, const Rect& viewport);

}  // namespace Hummingbird::Layout::Positioning
