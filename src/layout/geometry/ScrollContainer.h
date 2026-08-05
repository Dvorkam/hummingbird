#pragma once

#include <algorithm>

#include "layout/geometry/Geometry.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

class RenderObject;

// Scroll containers, story 10.2.1.0 — the model only. Nothing reads a scroll
// offset yet; later substories add paint, hit-testing and input on top of what
// is classified here.
//
// The engine has had exactly one scroll offset since M3: a `float scroll_y`
// threaded by hand through nine engine types, describing the document and
// nothing else. `overflow: auto` boxes therefore could not scroll, and
// `RenderObject::paint` deliberately declined to clip them, because clipping
// content the user has no way to reach is worse than letting it spill
// (M8.5 recorded that as a considered boundary, not an oversight).
namespace Scroll {

// A box establishes a scroll container when either axis is anything other than
// `visible`. `hidden` counts: it is a scroll container that cannot be scrolled
// by the user, which is exactly why `overflow: hidden` clips — the clipping and
// the scrolling are the same mechanism, and treating them separately is how an
// engine ends up with two subtly different notions of "the box's inside".
inline bool establishes_scroll_container(const Css::ComputedStyle* style) {
    if (!style) {
        return false;
    }
    return style->overflow_x != Css::ComputedStyle::Overflow::Visible ||
           style->overflow_y != Css::ComputedStyle::Overflow::Visible;
}

// Whether the USER can scroll an axis, as opposed to the box merely clipping it.
// `hidden` clips without scrolling; `scroll` and `auto` both scroll (they differ
// only in whether the scrollbar is always shown, which is 10.2.3's problem).
inline bool axis_is_user_scrollable(Css::ComputedStyle::Overflow overflow) {
    return overflow == Css::ComputedStyle::Overflow::Scroll || overflow == Css::ComputedStyle::Overflow::Auto;
}

// How far a container can be scrolled on each axis: the amount by which its
// content overflows its own content box, never negative. A box whose content
// fits has a range of zero on both axes and is inert even if it is a scroll
// container by the classification above.
struct ScrollRange {
    float x = 0.0f;
    float y = 0.0f;

    bool scrollable() const { return x > 0.0f || y > 0.0f; }
};

inline ScrollRange range_from(float content_width, float content_height, float scrollable_width,
                              float scrollable_height) {
    ScrollRange range;
    range.x = std::max(0.0f, scrollable_width - content_width);
    range.y = std::max(0.0f, scrollable_height - content_height);
    return range;
}

// Clamps an offset into a container's range. Offsets are POSITIVE distances
// scrolled from the origin, matching `scrollTop`/`scrollLeft` and the existing
// `scroll_y`, so paint subtracts them.
inline Point clamp_offset(Point offset, const ScrollRange& range) {
    offset.x = std::clamp(offset.x, 0.0f, range.x);
    offset.y = std::clamp(offset.y, 0.0f, range.y);
    return offset;
}

}  // namespace Scroll

}  // namespace Hummingbird::Layout
