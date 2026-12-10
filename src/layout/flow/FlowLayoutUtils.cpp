#include "layout/flow/FlowLayoutUtils.h"

#include <algorithm>

#include "layout/geometry/PositioningUtils.h"

namespace Hummingbird::Layout::FlowLayout {

bool record_static_position(RenderObject& child, const Point& anchor) {
    if (!Positioning::is_out_of_flow(child.get_computed_style())) {
        return false;
    }
    child.set_static_position(anchor);
    return true;
}

ChildMargins compute_child_margins(const Css::ComputedStyle* style, bool allow_auto, float percent_basis,
                                   SizeConstraint constraint) {
    ChildMargins margins;
    if (!style) {
        return margins;
    }
    // Every side against the containing block's WIDTH, top and bottom included
    // -- the same rule percentage padding follows, and the arithmetic for it
    // lives on `ComputedStyle` beside the two halves it adds together rather
    // than a second time here.
    //
    // What belongs to this function is the pair of rules around it: a
    // percentage contributes nothing to an intrinsic pass, and `auto` is a
    // third state that lives in the flags rather than the numbers.
    const bool resolve_percentages = style->has_percent_margin && constraint == SizeConstraint::Definite;
    const Css::EdgeSizes used = resolve_percentages ? style->used_margin(percent_basis) : style->margin;
    margins.left = used.left;
    margins.right = used.right;
    margins.top = used.top;
    margins.bottom = used.bottom;
    if (allow_auto) {
        margins.left_auto = style->margin_left_auto;
        margins.right_auto = style->margin_right_auto;
    }
    return margins;
}

Css::ComputedStyle::Float resolve_float_type(RenderObject& child, bool ignore_absolute) {
    const auto* style = child.get_computed_style();
    if (ignore_absolute && Positioning::is_out_of_flow(style)) {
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

void flush_line(LineCursor& cursor, float cursor_left) {
    cursor.y += cursor.line_height;
    cursor.x = cursor_left;
    cursor.line_height = 0.0f;
}

namespace {

// The horizontal band a block child beside earlier floats is laid out in: the
// containing block's content box less the floats that overlap the child's top
// line. Drops the cursor below the floats when they leave no room at all.
struct BlockBand {
    float left;
    float width;
};

BlockBand block_band_beside_floats(const RenderObject& child, const ChildMargins& margins, LineCursor& cursor,
                                   const std::vector<FloatLayout::FloatBox>& floats, float content_left,
                                   float content_width) {
    if (floats.empty()) {
        return {content_left, content_width};
    }
    const auto* child_style = child.get_computed_style();
    float line_height_hint = FloatLayout::kFloatLineHeightFallback;
    if (child_style) {
        line_height_hint = child_style->line_height > 0.0f ? child_style->line_height : child_style->font_size;
    }
    if (line_height_hint <= 0.0f) {
        line_height_hint = FloatLayout::kFloatLineHeightFallback;
    }
    const float content_right = content_left + content_width;
    const float margin_top = margins.top > 0.0f ? margins.top : 0.0f;
    float band_y = cursor.y + margin_top;
    FloatLayout::FloatBand band =
        FloatLayout::compute_float_band(floats, band_y, line_height_hint, content_left, content_right);
    if (band.has_overlap && (band.right - band.left) <= 0.0f && band.clear_y > band_y) {
        cursor.y = band.clear_y;
        band_y = cursor.y + margin_top;
        band = FloatLayout::compute_float_band(floats, band_y, line_height_hint, content_left, content_right);
    }
    return {band.left, band.right - band.left};
}

}  // namespace

void layout_block_child(IGraphicsContext& context, RenderObject& child, const ChildMargins& margins, LineCursor& cursor,
                        const std::vector<FloatLayout::FloatBox>& floats, float cb_content_left, float cb_content_width,
                        SizeConstraint constraint, std::optional<float> height_basis) {
    const BlockBand band = block_band_beside_floats(child, margins, cursor, floats, cb_content_left, cb_content_width);
    const float content_left = band.left;
    const float content_width = band.width;
    if (margins.top > 0.0f) {
        cursor.y += margins.top;
    }
    flush_line(cursor, content_left);
    float child_x = content_left + margins.left;
    float child_y = cursor.y;
    float available_width =
        content_width - (margins.left_auto ? 0.0f : margins.left) - (margins.right_auto ? 0.0f : margins.right);
    if (available_width < 0.0f) {
        available_width = 0.0f;
    }
    Rect child_bounds = {child_x, child_y, available_width, 0.0f};
    // The percentage basis is the containing block's content width, BEFORE this
    // child's margins or any float band came out of it -- neither
    // `available_width` nor the band is that number.
    //
    // The bounds height stays zero and means nothing: it is the space reserved
    // for the child, which in normal flow is decided by the child. The
    // containing block's height is a separate, usually absent, signal
    // (story 10.4.2) -- conflating the two is what left `bounds.height` reading
    // as "indefinite" at every call site in the engine.
    child.layout(context, {child_bounds, constraint, cb_content_width, height_basis});
    if (margins.left_auto || margins.right_auto) {
        float remaining = content_width - child.get_rect().width - (margins.left_auto ? 0.0f : margins.left) -
                          (margins.right_auto ? 0.0f : margins.right);
        if (remaining < 0.0f) {
            remaining = 0.0f;
        }
        float left_margin = margins.left;
        float right_margin = margins.right;
        if (margins.left_auto && margins.right_auto) {
            left_margin = remaining * 0.5f;
            right_margin = remaining * 0.5f;
        } else if (margins.left_auto) {
            left_margin = remaining;
        } else if (margins.right_auto) {
            right_margin = remaining;
        }
        child_x = content_left + left_margin;
        child.set_rect({child_x, child.get_rect().y, child.get_rect().width, child.get_rect().height});
    }
    cursor.y = child_y + child.get_rect().height + margins.bottom;
}

void layout_float_child(IGraphicsContext& context, RenderObject& child, const ChildMargins& margins, LineCursor& cursor,
                        Css::ComputedStyle::Float float_type, std::vector<FloatLayout::FloatBox>& floats,
                        float& max_float_bottom, float content_left, float content_right, SizeConstraint constraint,
                        std::optional<float> height_basis) {
    flush_line(cursor, content_left);

    float available_width = content_right - content_left - margins.left - margins.right;
    if (available_width < 0.0f) {
        available_width = 0.0f;
    }
    Rect child_bounds = {content_left, cursor.y, available_width, 0.0f};
    // `available_width` already has this float's margins out of it; a percentage
    // is a fraction of the containing block, so the basis is the full content box.
    // A float's containing block is the block's content box, so its percentage
    // height resolves against the same basis a block child's does.
    child.layout(context, {child_bounds, constraint, content_right - content_left, height_basis});

    FloatLayout::FloatPlacement placement =
        FloatLayout::place_float(floats, float_type, cursor.y, child.get_rect().width, child.get_rect().height,
                                 margins.left, margins.right, margins.top, margins.bottom, content_left, content_right);
    child.set_rect(placement.rect);
    floats.push_back({placement.margin_rect, float_type});
    max_float_bottom = std::max(max_float_bottom, placement.margin_rect.y + placement.margin_rect.height);
}

InlineLayout::InlineLayoutResult layout_inline_group(IGraphicsContext& context,
                                                     std::vector<std::unique_ptr<RenderObject>>& children, size_t& i,
                                                     LineCursor& cursor, float base_x, float content_width,
                                                     Css::ComputedStyle::TextAlign text_align, float wrap_width,
                                                     bool no_wrap, bool text_overflow_ellipsis, bool capture_fragments,
                                                     const InlineMeasureContext& measure) {
    InlineLayout::GroupLayoutContext layout_context;
    layout_context.measure = measure;
    layout_context.start_x = cursor.x - base_x;
    layout_context.base_x = base_x;
    layout_context.base_y = cursor.y;
    layout_context.content_width = content_width;
    layout_context.align = text_align;
    layout_context.wrap_width = wrap_width;
    layout_context.no_wrap = no_wrap;
    layout_context.text_overflow_ellipsis = text_overflow_ellipsis;
    layout_context.capture_fragments = capture_fragments;
    InlineLayout::InlineLayoutResult result = InlineLayout::layout_inline_group(context, children, i, layout_context);

    InlineLayout::update_cursor_for_inline(cursor.x, cursor.y, cursor.line_height, layout_context.base_x,
                                           layout_context.base_y, result);
    return result;
}

}  // namespace Hummingbird::Layout::FlowLayout
