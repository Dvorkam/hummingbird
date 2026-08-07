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

inline bool is_fixed(const Css::ComputedStyle* style) {
    return style && style->position == Css::ComputedStyle::Position::Fixed;
}

inline bool is_sticky(const Css::ComputedStyle* style) {
    return style && style->position == Css::ComputedStyle::Position::Sticky;
}

// Taken OUT of normal flow: the box reserves no space and its siblings lay out
// as though it were not there.
//
// This is the question almost every caller means, and asking it as
// `position == Absolute` is how `fixed` spends a milestone being laid out in
// flow — which is precisely what this engine did until story 10.1.1. `sticky` is
// deliberately not here: it keeps its flow space and only shifts when painted.
inline bool is_out_of_flow(const Css::ComputedStyle* style) {
    return is_absolute(style) || is_fixed(style);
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
