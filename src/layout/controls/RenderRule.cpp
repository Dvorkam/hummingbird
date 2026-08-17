#include "layout/controls/RenderRule.h"

#include <algorithm>
#include <optional>

#include "core/platform_api/IGraphicsContext.h"
#include "layout/geometry/Geometry.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

namespace {
constexpr float kDefaultRuleHeight = 2.0f;

float resolve_axis(const Css::ComputedStyle::LengthValue& length, float reference) {
    return length.resolve(reference);
}
}  // namespace

void RenderRule::layout_impl(IGraphicsContext& /*context*/, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const auto* style = get_computed_style();
    float width = bounds.width;
    if (style && style->width.has_value()) {
        width = resolve_axis(*style->width, bounds.width);
    }
    if (style && style->min_width.has_value()) {
        float min_width = resolve_axis(*style->min_width, bounds.width);
        width = std::max(width, min_width);
    }
    if (style && style->max_width.has_value()) {
        float max_width = resolve_axis(*style->max_width, bounds.width);
        width = std::min(width, max_width);
    }
    if (width < 0.0f) {
        width = 0.0f;
    }

    float h = kDefaultRuleHeight;
    if (style && style->height.has_value()) {
        h = resolve_axis(*style->height, bounds.height);
        // Any style that DRAWS, not just `solid`. This asked for Solid alone
        // until 2026-08-17, so an `<hr style="border: 2px dashed">` fell past
        // it to the legacy dark fill and ignored the declared size and colour
        // entirely (T-CSS-BORDER-STYLE-VALUES-1's consumer sweep missed this
        // file, because the grep that found the other three sites looked for
        // comparisons against `None`).
    } else if (style && Css::ComputedStyle::border_style_paints(style->border_style)) {
        const auto& bw = style->border_width;
        float border_height = bw.top + bw.bottom;
        if (border_height > 0.0f) {
            h = border_height;
        }
    }
    if (style && style->min_height.has_value()) {
        float min_height = resolve_axis(*style->min_height, bounds.height);
        h = std::max(h, min_height);
    }
    if (style && style->max_height.has_value()) {
        float max_height = resolve_axis(*style->max_height, bounds.height);
        h = std::min(h, max_height);
    }
    if (h < 0.0f) {
        h = 0.0f;
    }
    m_rect.x = bounds.x;
    m_rect.y = bounds.y;
    m_rect.width = width;
    m_rect.height = h;
}

void RenderRule::paint_self(IGraphicsContext& context, const Point& offset) const {
    const auto* style = get_computed_style();
    bool has_background = style && style->background.has_value();
    bool has_border = false;
    if (style && Css::ComputedStyle::border_style_paints(style->border_style)) {
        const auto& bw = style->border_width;
        has_border = bw.top > 0.0f || bw.right > 0.0f || bw.bottom > 0.0f || bw.left > 0.0f;
    }

    if (has_background || has_border) {
        RenderObject::paint_self(context, offset);
        return;
    }

    Rect rect{offset.x + m_rect.x, offset.y + m_rect.y, m_rect.width, m_rect.height};
    context.fill_rect(rect, Color{50, 50, 50, 255});
}

}  // namespace Hummingbird::Layout
