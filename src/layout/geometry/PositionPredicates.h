#pragma once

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

}  // namespace Hummingbird::Layout::Positioning
