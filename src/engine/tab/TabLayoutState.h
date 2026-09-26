#pragma once

#include <algorithm>

#include "layout/geometry/Geometry.h"

namespace Hummingbird::Engine {

class TabLayoutState {
public:
    Layout::Point scroll_offset{0.0f, 0.0f};
    // The measured document height may be smaller than its viewport. Keep it
    // separate from the scrollable extent, whose visible area is at least the
    // viewport and which excludes clipped/fixed descendants from its range.
    float content_height = 0.0f;
    Layout::Rect scroll_extent{0, 0, 0, 0};
    Layout::Rect last_viewport{0, 0, 0, 0};
    bool has_viewport = false;

    bool viewport_changed(const Layout::Rect& viewport) const {
        return !has_viewport || viewport.x != last_viewport.x || viewport.y != last_viewport.y ||
               viewport.width != last_viewport.width || viewport.height != last_viewport.height;
    }

    void reset() {
        scroll_offset = {0.0f, 0.0f};
        content_height = 0.0f;
        scroll_extent = Layout::Rect{0, 0, 0, 0};
        has_viewport = false;
        last_viewport = Layout::Rect{0, 0, 0, 0};
    }

    void update(const Layout::Rect& viewport, const Layout::Rect& extent, float new_content_height) {
        scroll_extent = extent;
        content_height = new_content_height;
        last_viewport = viewport;
        has_viewport = true;
        clamp_scroll_x(viewport.width);
        clamp_scroll(viewport.height);
    }

    void clamp_scroll(float viewport_height) {
        const float max_scroll = std::max(0.0f, scroll_extent.height - viewport_height);
        scroll_offset.y = std::clamp(scroll_offset.y, 0.0f, max_scroll);
    }

    void scroll_by(float delta_px, float viewport_height) {
        scroll_offset.y -= delta_px;
        clamp_scroll(viewport_height);
    }

    // An ABSOLUTE position, as `window.scrollTo` and `scrollIntoView` ask for
    // (10.2.2), clamped against the content already measured. Uses the last
    // known viewport rather than taking one: a script can scroll before any
    // resize, and the alternative — making the caller supply a height it does
    // not have — is how a scroll ends up clamped against zero.
    void scroll_to(const Layout::Point& offset) {
        scroll_offset = offset;
        clamp_scroll_x(last_viewport.width);
        clamp_scroll(last_viewport.height);
    }

    // The same move with the viewport supplied, as `scroll_by` takes it: a
    // keyboard scroll arrives with the live window size in hand, and
    // clamping against that rather than the last-laid-out one is what keeps
    // End honest across a resize.
    void scroll_to(float y, float viewport_height) {
        scroll_offset.y = y;
        clamp_scroll(viewport_height);
    }

private:
    void clamp_scroll_x(float viewport_width) {
        scroll_offset.x = std::clamp(scroll_offset.x, 0.0f, std::max(0.0f, scroll_extent.width - viewport_width));
    }
};

}  // namespace Hummingbird::Engine
