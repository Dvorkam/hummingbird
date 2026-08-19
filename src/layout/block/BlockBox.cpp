#include "layout/block/BlockBox.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "core/dom/Element.h"
#include "core/utils/StringUtils.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlTagMetadata.h"
#include "html/HtmlTagNames.h"
#include "layout/block/FloatLayoutUtils.h"
#include "layout/flow/FlowLayoutUtils.h"
#include "layout/flow/inline/InlineLayoutUtils.h"
#include "layout/flow/inline/InlineRef.h"
#include "layout/flow/inline/InlineTypes.h"
#include "layout/flow/inline/InlineVerticalAlignUtils.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/metrics/InlineBaselineUtils.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird {
class IGraphicsContext;
}  // namespace Hummingbird

namespace Hummingbird::Layout {

constexpr float kMinInputContentWidth = 8.0f;
constexpr float kMinInputContentHeight = 12.0f;
// A checkbox is a small fixed square (MVP: not resizable via CSS yet, 7.2.6).
constexpr float kCheckboxSize = 16.0f;

std::optional<float> resolve_height_constraint(const Css::ComputedStyle* style,
                                               const Css::ComputedStyle::LengthValue& value, float reference_height,
                                               const Metrics::Insets& insets) {
    if (value.has_percent && reference_height <= 0.0f) {
        return std::nullopt;
    }
    float resolved = value.resolve(reference_height);
    return Metrics::resolve_border_box_height(style, resolved, insets);
}

bool is_text_control(const RenderObject& node) {
    const auto* element = dynamic_cast<const DOM::Element*>(node.get_dom_node());
    return element && Html::TagMetadata::is_text_control_tag(element->get_tag_name());
}

bool is_checkbox_input(const RenderObject& node) {
    const auto* element = dynamic_cast<const DOM::Element*>(node.get_dom_node());
    if (!element || element->get_tag_name() != Hummingbird::Html::TagNames::Input) {
        return false;
    }
    const auto* type = element->find_attribute(Hummingbird::Html::AttributeNames::Type);
    return type && Core::Utils::equals_ignore_case(*type, "checkbox");
}

void enforce_min_input_content_box(RenderObject& node, const Metrics::Insets& insets) {
    if (is_checkbox_input(node)) {
        // A checkbox renders as a fixed square regardless of the flow width it was
        // handed (the painter draws a box + checkmark within it).
        auto rect = node.get_rect();
        rect.width = kCheckboxSize;
        rect.height = kCheckboxSize;
        node.set_rect(rect);
        return;
    }
    if (!is_text_control(node)) {
        return;
    }
    auto rect = node.get_rect();
    rect.width = std::max(rect.width, insets.left + insets.right + kMinInputContentWidth);
    rect.height = std::max(rect.height, insets.top + insets.bottom + kMinInputContentHeight);
    node.set_rect(rect);
}

void BlockBox::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const SizeConstraint constraint = input.constraint;
    const auto* style = get_computed_style();
    Metrics::BoxMetrics metrics =
        Metrics::compute_box_metrics(style, bounds, m_rect, box_width_policy(), 0.0f, constraint);
    FlowLayout::LineCursor cursor{metrics.insets.left, metrics.insets.top, 0.0f};
    std::vector<FloatLayout::FloatBox> floats;
    float max_float_bottom = cursor.y;

    size_t i = 0;
    while (i < m_children.size()) {
        auto& child = m_children[i];
        const auto* child_style = child->get_computed_style();
        if (Positioning::is_out_of_flow(child_style)) {
            ++i;
            continue;
        }
        FlowLayout::ChildMargins margins = FlowLayout::compute_child_margins(child_style, true);

        // `clear` drops this child below the bottom edge of earlier floats on
        // the relevant side(s). Applied as a delta so any pending inline line
        // height is preserved for the subsequent flush.
        if (child_style && child_style->clear != Css::ComputedStyle::Clear::None && !floats.empty()) {
            float effective_bottom = cursor.y + cursor.line_height;
            float cleared = FloatLayout::clearance_y(floats, child_style->clear, effective_bottom);
            cursor.y += cleared - effective_bottom;
        }

        Css::ComputedStyle::Float float_type = FlowLayout::resolve_float_type(*child, true);
        if (float_type != Css::ComputedStyle::Float::None) {
            FlowLayout::layout_float_child(context, *child, margins, cursor, float_type, floats, max_float_bottom,
                                           metrics.insets.left, metrics.insets.left + metrics.content_width,
                                           constraint);
            ++i;
            continue;
        }

        if (!child->Inline()) {
            float content_left = metrics.insets.left;
            float content_width = metrics.content_width;
            if (!floats.empty()) {
                float line_height_hint = FloatLayout::kFloatLineHeightFallback;
                if (child_style) {
                    if (child_style->line_height > 0.0f) {
                        line_height_hint = child_style->line_height;
                    } else {
                        line_height_hint = child_style->font_size;
                    }
                }
                if (line_height_hint <= 0.0f) {
                    line_height_hint = FloatLayout::kFloatLineHeightFallback;
                }
                float margin_top = margins.top > 0.0f ? margins.top : 0.0f;
                float band_y = cursor.y + margin_top;
                FloatLayout::FloatBand band = FloatLayout::compute_float_band(
                    floats, band_y, line_height_hint, metrics.insets.left, metrics.insets.left + metrics.content_width);
                if (band.has_overlap && (band.right - band.left) <= 0.0f && band.clear_y > band_y) {
                    cursor.y = band.clear_y;
                    band_y = cursor.y + margin_top;
                    band = FloatLayout::compute_float_band(floats, band_y, line_height_hint, metrics.insets.left,
                                                           metrics.insets.left + metrics.content_width);
                }
                content_left = band.left;
                content_width = band.right - band.left;
            }
            FlowLayout::layout_block_child(context, *child, margins, cursor, content_left, content_width, constraint);
            ++i;
            continue;
        }
        const auto align = FlowLayout::resolve_text_align(style, constraint);
        float line_height_hint =
            std::max(cursor.line_height, style ? style->font_size : FloatLayout::kFloatLineHeightFallback);
        if (line_height_hint <= 0.0f) {
            line_height_hint = FloatLayout::kFloatLineHeightFallback;
        }
        FloatLayout::FloatBand band = FloatLayout::compute_float_band(
            floats, cursor.y, line_height_hint, metrics.insets.left, metrics.insets.left + metrics.content_width);
        if (band.has_overlap && (band.right - band.left) <= 0.0f && band.clear_y > cursor.y) {
            cursor.y = band.clear_y;
            band = FloatLayout::compute_float_band(floats, cursor.y, line_height_hint, metrics.insets.left,
                                                   metrics.insets.left + metrics.content_width);
        }
        float wrap_width = FlowLayout::resolve_wrap_width(style, band.right - band.left, constraint);
        bool no_wrap = style && style->whitespace == Css::ComputedStyle::WhiteSpace::NoWrap;
        bool text_overflow_ellipsis = style && style->text_overflow == Css::ComputedStyle::TextOverflow::Ellipsis;
        bool at_block_first_line =
            cursor.line_height == 0.0f && cursor.y == metrics.insets.top && cursor.x <= (band.left + 0.01f);
        if (at_block_first_line && style && style->text_indent != 0.0f) {
            cursor.x = std::clamp(cursor.x + style->text_indent, band.left, band.right);
        }
        cursor.x = std::max(cursor.x, band.left);
        // The percentage basis is THIS block's content width, not the float band
        // and not the probe: `img { max-width: 100% }` means the block, and
        // during an intrinsic pass there is no containing block at all.
        const InlineMeasureContext measure{
            is_intrinsic_measurement(constraint) ? std::nullopt : std::optional<float>(metrics.content_width)};
        FlowLayout::layout_inline_group(context, m_children, i, cursor, band.left, band.right - band.left, align,
                                        wrap_width, no_wrap, text_overflow_ellipsis, false, measure);
    }

    FlowLayout::flush_line(cursor, metrics.insets.left);
    float content_bottom = std::max(cursor.y, max_float_bottom);
    m_rect.height = content_bottom + metrics.insets.bottom;

    // Explicit height wins over content height (content may overflow, per CSS).
    if (style && style->height.has_value()) {
        if (auto target = resolve_height_constraint(style, *style->height, bounds.height, metrics.insets)) {
            m_rect.height = *target;
        }
    }

    if (style) {
        if (style->min_height.has_value()) {
            if (auto target = resolve_height_constraint(style, *style->min_height, bounds.height, metrics.insets)) {
                if (m_rect.height < *target) {
                    m_rect.height = *target;
                }
            }
        }
        if (style->max_height.has_value()) {
            if (auto target = resolve_height_constraint(style, *style->max_height, bounds.height, metrics.insets)) {
                if (m_rect.height > *target) {
                    m_rect.height = *target;
                }
            }
        }
    }

    // Inputs styled as display:block still need an editable content box.
    enforce_min_input_content_box(*this, metrics.insets);
}

void InlineBlockBox::reset_inline_layout() {
    m_inline_atomic = false;
    m_inline_measured_width = 0.0f;
    m_inline_measured_height = 0.0f;
}

void InlineBlockBox::measure_inline(IGraphicsContext& context, const InlineMeasureContext& /*measure*/) {
    m_inline_atomic = true;
    const auto measured = InlineLayout::measure_atomic_inline(context, *this);
    m_inline_measured_width = measured.width;
    m_inline_measured_height = measured.height;
}

void InlineBlockBox::collect_inline_runs(IGraphicsContext& context, std::vector<InlineRun>& runs) {
    const auto* style = get_computed_style();
    Metrics::Insets insets = Metrics::compute_insets(style);
    const auto* element = dynamic_cast<const DOM::Element*>(get_dom_node());
    bool use_text_baseline = InlineBaselineUtils::needs_text_baseline(element, !m_children.empty());
    InlineRun run;
    run.owner = this;
    run.local_index = 0;
    run.width = m_inline_measured_width;
    run.height = m_inline_measured_height;
    run.ascent =
        InlineBaselineUtils::resolve_atomic_inline_ascent(context, style, insets, run.height, use_text_baseline);
    run.vertical_align = resolve_inline_vertical_align(style);
    runs.push_back(std::move(run));
}

void InlineBlockBox::apply_inline_fragment(size_t index, const InlineFragment& fragment, const InlineRun& run) {
    if (!m_inline_atomic || index != 0) {
        return;
    }
    m_rect.x = fragment.rect.x;
    m_rect.y = fragment.rect.y;
    m_rect.width = run.width;
    m_rect.height = run.height;
}

void InlineBlockBox::finalize_inline_layout() {
    if (!m_inline_atomic) {
        m_rect = {};
    }
}

void InlineBlockBox::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const SizeConstraint constraint = input.constraint;
    BlockBox::layout_impl(context, input);

    const auto* style = get_computed_style();
    if (style && style->height.has_value()) {
        Metrics::Insets insets = Metrics::compute_insets(style);
        if (auto target_height = resolve_height_constraint(style, *style->height, bounds.height, insets)) {
            if (m_rect.height < *target_height) {
                m_rect.height = *target_height;
            }
        }
    }
    if (style) {
        Metrics::Insets insets = Metrics::compute_insets(style);
        if (style->min_height.has_value()) {
            if (auto target_height = resolve_height_constraint(style, *style->min_height, bounds.height, insets)) {
                if (m_rect.height < *target_height) {
                    m_rect.height = *target_height;
                }
            }
        }
        if (style->max_height.has_value()) {
            if (auto target_height = resolve_height_constraint(style, *style->max_height, bounds.height, insets)) {
                if (m_rect.height > *target_height) {
                    m_rect.height = *target_height;
                }
            }
        }
    }
    Metrics::Insets insets = Metrics::compute_insets(style);
    // An author width is authoritative and skips shrink-to-fit — but only when
    // it actually RESOLVED to something definite. A percentage width has no
    // basis during an intrinsic pass, so it did not resolve; the box fell back
    // to "fill available", and available is the 100000px probe. That is how
    // novinky.cz produced a `<span>` 100000px wide
    // (T-LAYOUT-INTRINSIC-SIZE-CONSTRAINT-1).
    //
    // The old check asked whether the STYLE had a width. The question is whether
    // the WIDTH RESOLVED, and until SizeConstraint existed that was unaskable.
    const bool width_is_definite =
        style && style->width.has_value() && !(style->width->has_percent && is_intrinsic_measurement(constraint));
    if (width_is_definite) {
        enforce_min_input_content_box(*this, insets);
        return;
    }

    float inset_left = insets.left;
    float inset_right = insets.right;

    // Children were laid out at the oversized InlineLayout::kInlineAtomicProbeWidth
    // above; a display:block child stretches to fill it, so derive its width
    // from content instead, or it balloons this inline-block's shrink-to-fit
    // width to ~the probe (T-LAYOUT-SHRINK-TO-FIT-1, same bug as
    // T-LAYOUT-TABLE-INTRINSIC-BLOCK-1). Note this reads the children's stale
    // probe geometry ON PURPOSE — it is measuring, and the probe pass is what
    // it is measuring. `measure_atomic_inline` lays them out again afterwards,
    // once this has chosen the width (T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1).
    // Shared with max_content_width rather than copied. This loop existed twice,
    // and both copies added the child's laid-out x — which is a placement made
    // against the probe width, so a `margin: 0 auto` child reported ~50000px of
    // content (T-LAYOUT-AUTO-WIDTH-BALLOON-1).
    const float content_right = Metrics::intrinsic_content_right(*this, insets);

    float required_width = content_right + inset_right;
    if (required_width < inset_left + inset_right) {
        required_width = inset_left + inset_right;
    }

    m_rect.width = std::min(m_rect.width, required_width);

    enforce_min_input_content_box(*this, insets);
}

}  // namespace Hummingbird::Layout
