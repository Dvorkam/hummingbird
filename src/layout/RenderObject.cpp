#include "layout/RenderObject.h"

#include <algorithm>
#include <optional>

#include "core/platform_api/IGraphicsContext.h"
#include "core/platform_api/IImageDecoder.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "layout/paint/PaintUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

// Story 10.2.1.0. Children are positioned relative to this box's border-box
// origin (see the paint loop below, which offsets by `m_rect.x/y` before
// recursing), so the far edge of the content is simply the largest child edge in
// that same space. Subtracting the container's own content box gives how far it
// can scroll.
//
// Measured from the CONTENT box, not the border box: CSS scrollable overflow is
// content that escapes the padding box, and a container's own padding is space
// its content legitimately occupies rather than overflow to be scrolled to.
Scroll::ScrollRange RenderObject::scroll_range() const {
    const auto* style = get_computed_style();
    const Metrics::Insets insets = Metrics::compute_insets(style);
    // The viewport's visible size is the window, not its own box — see
    // set_visible_size_override. Every other container sees its own content box.
    const float content_width = m_visible_size_override ? m_visible_size_override->width
                                                        : std::max(0.0f, m_rect.width - insets.left - insets.right);
    const float content_height = m_visible_size_override ? m_visible_size_override->height
                                                         : std::max(0.0f, m_rect.height - insets.top - insets.bottom);

    float far_right = 0.0f;
    float far_bottom = 0.0f;
    for (const auto& child : m_children) {
        if (!child) {
            continue;
        }
        const Rect& child_rect = child->get_rect();
        far_right = std::max(far_right, child_rect.x + child_rect.width);
        far_bottom = std::max(far_bottom, child_rect.y + child_rect.height);
    }
    // Child positions include this box's leading insets, so take them back off to
    // express the extent in content-box space.
    const float scrollable_width = std::max(0.0f, far_right - insets.left);
    const float scrollable_height = std::max(0.0f, far_bottom - insets.top);
    if (m_visible_size_override) {
        // The root's own box already spans the document, and a child may be
        // shorter than it (the document height comes from the flow, not from any
        // single child), so the box itself is the honest content extent.
        return Scroll::range_from(content_width, content_height, std::max(scrollable_width, m_rect.width),
                                  std::max(scrollable_height, m_rect.height));
    }
    return Scroll::range_from(content_width, content_height, scrollable_width, scrollable_height);
}

void RenderObject::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    m_rect = bounds;
}

void RenderObject::paint(IGraphicsContext& context, const Point& offset) const {
    const auto* style = get_computed_style();
    Point paint_offset = offset;
    if (style && style->transform_has_translate) {
        paint_offset.x += style->transform_translate_x;
        paint_offset.y += style->transform_translate_y;
    }
    paint_self(context, paint_offset);

    // overflow: hidden clips descendants to this box (story 8.5.3). We clip only
    // when both axes are Hidden — the `overflow: hidden` shorthand — because a
    // single-axis clip needs an unbounded clip on the visible axis, which
    // push_clip's rectangle cannot express; over-clipping the common
    // `overflow-x: hidden` idiom would hide content the page means to keep. The
    // box's own border/background already painted above, so only content clips.
    // Scroll/Auto are not clipped here: without scroll offsets (M10) that would
    // hide content the user cannot reach.
    const bool clip_children = style && style->overflow_x == Css::ComputedStyle::Overflow::Hidden &&
                               style->overflow_y == Css::ComputedStyle::Overflow::Hidden;
    if (clip_children) {
        // Clip at the padding box (inside the border), which is where CSS overflow
        // clips — the border itself, painted above, stays visible.
        const float bl = style->border_width.left;
        const float bt = style->border_width.top;
        const float br = style->border_width.right;
        const float bb = style->border_width.bottom;
        context.push_clip(Rect{paint_offset.x + m_rect.x + bl, paint_offset.y + m_rect.y + bt, m_rect.width - bl - br,
                               m_rect.height - bt - bb});
    }
    Point child_offset = {paint_offset.x + m_rect.x, paint_offset.y + m_rect.y};
    for (auto& child : m_children) {
        child->paint(context, child_offset);
    }
    if (clip_children) {
        context.pop_clip();
    }
}

void RenderObject::paint_self(IGraphicsContext& context, const Point& offset) const {
    const auto* style = get_computed_style();
    Layout::Rect rect{offset.x + m_rect.x, offset.y + m_rect.y, m_rect.width, m_rect.height};
    PaintUtils::draw_box_decoration(context, rect, style, m_background_image);
}

}  // namespace Hummingbird::Layout
