#pragma once

#include "layout/RenderObject.h"
#include "style/types/ComputedStyle.h"

// The "where does this box sit in the flow" questions, on their own.
//
// Split out of `PositioningUtils.h` so that code which only needs to ASK can do
// so without pulling in the machinery that ANSWERS — that header reaches a
// graphics context and the paint-order traversal, which is a great deal of
// weight for a comparison against an enum.
//
// The split exists to stop the predicates being copied. `LayoutMetricsUtils.h`
// needs to know which children take part in flex layout, and `FlexBox` decides
// exactly the same thing when it collects its items; when the two disagree, the
// measurement describes a layout that never happened, which is how an
// absolutely positioned 500px badge added 500px to a shrink-to-fit flex row it
// was never part of (T-LAYOUT-FLEX-JUSTIFY-BALLOON-1 review). One definition
// keeps them in lockstep, so changing the rule changes both.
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

// The side a block container's child FLOATS to, or `None` when it is in flow.
//
// An inline wrapper whose only child floats is laid out as that float, which is
// why this is a question about the box and not only about its style.
// `ignore_absolute`: an out-of-flow box with a `float` is not a float (CSS 2.1
// §9.7); `RenderListItem` asks without it.
//
// Here rather than in `FlowLayout`, which lays the floats out, because the
// intrinsic measurement has to ask the same question about the same children
// (`Metrics::intrinsic_content_right` sums floats that sit side by side), and
// a measurement that disagrees with the layout about which children float
// describes a layout that never happens.
inline Css::ComputedStyle::Float resolve_float_type(RenderObject& child, bool ignore_absolute) {
    const auto* style = child.get_computed_style();
    if (ignore_absolute && is_out_of_flow(style)) {
        return Css::ComputedStyle::Float::None;
    }
    if (style && style->float_type != Css::ComputedStyle::Float::None) {
        return style->float_type;
    }
    if (!child.Inline()) {
        return Css::ComputedStyle::Float::None;
    }
    if (child.get_children().size() != 1) {
        return Css::ComputedStyle::Float::None;
    }
    const auto* grand_style = child.get_children()[0]->get_computed_style();
    if (grand_style && grand_style->float_type != Css::ComputedStyle::Float::None) {
        return grand_style->float_type;
    }
    return Css::ComputedStyle::Float::None;
}

}  // namespace Hummingbird::Layout::Positioning
