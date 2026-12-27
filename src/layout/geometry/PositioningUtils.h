#pragma once

#include <algorithm>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/geometry/Geometry.h"
#include "layout/geometry/PositionPredicates.h"
#include "layout/paint/RenderTreeTraversal.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout::Positioning {

// is_positioned / is_absolute / is_fixed / is_sticky / is_out_of_flow now live
// in PositionPredicates.h, included above and in the same namespace, so every
// existing caller of this header still sees them. They moved so that
// LayoutMetricsUtils.h can ask the same questions without taking on a graphics
// context and the paint traversal, and — the actual point — so it asks the SAME
// question rather than its own copy.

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
