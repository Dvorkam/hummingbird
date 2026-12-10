#pragma once

#include <algorithm>

#include "layout/geometry/Geometry.h"

namespace Hummingbird::Layout {

inline bool rect_contains_point(const Rect& rect, const Point& point) {
    if (rect.width <= 0.0f || rect.height <= 0.0f) return false;
    return point.x >= rect.x && point.x <= rect.x + rect.width && point.y >= rect.y && point.y <= rect.y + rect.height;
}

inline bool rect_intersects(const Rect& a, const Rect& b) {
    if (a.width <= 0.0f || a.height <= 0.0f) return false;
    if (b.width <= 0.0f || b.height <= 0.0f) return false;
    return !(a.x + a.width <= b.x || a.x >= b.x + b.width || a.y + a.height <= b.y || a.y >= b.y + b.height);
}

// The region both rectangles cover, empty (zero-sized) when they miss entirely.
// An empty result is meaningful and must be kept rather than discarded: nested
// clips that do not overlap hide their content, and collapsing that to "no clip"
// would show it.
inline Rect rect_intersection(const Rect& a, const Rect& b) {
    const float left = std::max(a.x, b.x);
    const float top = std::max(a.y, b.y);
    const float right = std::min(a.x + a.width, b.x + b.width);
    const float bottom = std::min(a.y + a.height, b.y + b.height);
    return Rect{left, top, std::max(0.0f, right - left), std::max(0.0f, bottom - top)};
}

}  // namespace Hummingbird::Layout
