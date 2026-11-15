#include "layout/controls/RenderRule.h"

#include <algorithm>
#include <optional>

#include "core/platform_api/IGraphicsContext.h"
#include "layout/geometry/Geometry.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

namespace {
constexpr float kDefaultRuleHeight = 2.0f;
}  // namespace

void RenderRule::layout_impl(IGraphicsContext& /*context*/, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const auto* style = get_computed_style();
    // Percentages against the containing block, not the space in `bounds`
    // (T-LAYOUT-PERCENT-WIDTH-BASIS-1); with no definite basis they do not
    // apply. The rule still sizes itself outside `compute_box_metrics`, which
    // is T-FORM-SELECT-SIZING-RULES-1.
    const std::optional<float> width_basis = Metrics::definite_percent_basis(input);
    float width = bounds.width;
    if (style && style->width.has_value()) {
        width = Metrics::resolve_percent_axis(*style->width, width_basis).value_or(width);
    }
    if (style && style->min_width.has_value()) {
        if (const auto min_width = Metrics::resolve_percent_axis(*style->min_width, width_basis)) {
            width = std::max(width, *min_width);
        }
    }
    if (style && style->max_width.has_value()) {
        if (const auto max_width = Metrics::resolve_percent_axis(*style->max_width, width_basis)) {
            width = std::min(width, *max_width);
        }
    }
    if (width < 0.0f) {
        width = 0.0f;
    }

    float h = kDefaultRuleHeight;
    // The containing block's height, not the bounds: `bounds.height` is the
    // space handed to this box and is zero everywhere in normal flow, so a
    // percentage read from it silently became nothing (story 10.4.2). Absent
    // means indefinite, and the default height stands.
    const std::optional<float> height_basis = input.percent_height_basis;
    if (style && style->height.has_value()) {
        if (const auto resolved = Metrics::resolve_percent_axis(*style->height, height_basis)) {
            h = *resolved;
        }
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
        if (const auto min_height = Metrics::resolve_percent_axis(*style->min_height, height_basis)) {
            h = std::max(h, *min_height);
        }
    }
    if (style && style->max_height.has_value()) {
        if (const auto max_height = Metrics::resolve_percent_axis(*style->max_height, height_basis)) {
            h = std::min(h, *max_height);
        }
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
