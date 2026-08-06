#pragma once

#include <algorithm>
#include <optional>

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

// The clip a container imposes on its content, in absolute coordinates, or
// nullopt when it imposes none.
//
// Lives here, shared, because PAINT and HIT-TESTING must agree exactly: if the
// painter clips something the hit-test still accepts, the user can click things
// they cannot see — which is not hypothetical, it is how DuckDuckGo presented
// when a zero-height clip erased the page while its search field kept taking
// input (story 10.2.1.2).
//
// `viewport` stands in for "unbounded" on an axis whose overflow is `visible`; a
// rectangle cannot express infinity, and nothing outside the viewport is visible
// anyway. Pass nullptr when there is no viewport, and an axis that would need
// one declines to clip rather than guessing a bound.
inline std::optional<Rect> clip_rect_for(const Css::ComputedStyle* style, bool is_scroll_container,
                                         bool has_escaping_absolute, const Rect& absolute, const Rect* viewport) {
    if (!style || !is_scroll_container) {
        return std::nullopt;
    }
    // An absolutely-positioned descendant whose containing block is above a
    // STATIC box is not clipped by it (CSS 2.1 §11.1.1), and a push/pop clip
    // cannot express "except that subtree" — see T-PAINT-ABSOLUTE-ESCAPES-CLIP-1.
    if (style->position == Css::ComputedStyle::Position::Static && has_escaping_absolute) {
        return std::nullopt;
    }
    const float bl = style->border_width.left;
    const float bt = style->border_width.top;
    const float br = style->border_width.right;
    const float bb = style->border_width.bottom;
    Rect clip{absolute.x + bl, absolute.y + bt, std::max(0.0f, absolute.width - bl - br),
              std::max(0.0f, absolute.height - bt - bb)};

    const bool free_x = style->overflow_x == Css::ComputedStyle::Overflow::Visible;
    const bool free_y = style->overflow_y == Css::ComputedStyle::Overflow::Visible;
    if (free_x || free_y) {
        if (!viewport) {
            return std::nullopt;
        }
        if (free_x) {
            clip.x = viewport->x;
            clip.width = viewport->width;
        }
        if (free_y) {
            clip.y = viewport->y;
            clip.height = viewport->height;
        }
    }
    return clip;
}

// How much of `delta` this container can actually absorb on each axis, given
// where it is now. The REMAINDER is what its ancestors get — that is scroll
// chaining, and without it a pane that has reached its end silently eats the
// gesture and the page underneath feels stuck.
inline Point consume(Point& offset, const ScrollRange& range, Point delta) {
    const Point before = offset;
    offset = clamp_offset({offset.x + delta.x, offset.y + delta.y}, range);
    return Point{delta.x - (offset.x - before.x), delta.y - (offset.y - before.y)};
}

}  // namespace Scroll

}  // namespace Hummingbird::Layout
