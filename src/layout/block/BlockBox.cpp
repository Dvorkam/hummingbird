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
#include "layout/flex/FlexBox.h"
#include "layout/flow/FlowLayoutUtils.h"
#include "layout/flow/inline/InlineLayoutUtils.h"
#include "layout/flow/inline/InlineRef.h"
#include "layout/flow/inline/InlineTypes.h"
#include "layout/flow/inline/InlineVerticalAlignUtils.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/metrics/InlineBaselineUtils.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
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

// A vertical constraint resolved to a BORDER-BOX height, or nothing when the
// percentage had no definite basis to resolve against.
//
// The basis is `LayoutInput::percent_height_basis` -- the containing block's
// content height -- and NOT `bounds.height`, which is the space this box was
// handed and is zero at almost every call site in the engine. Reading the
// bounds is what made `height: 50%` inside `height: 200px` resolve to nothing
// (story 10.4.2): the number was never in the bounds to begin with.
std::optional<float> resolve_height_constraint(const Css::ComputedStyle* style,
                                               const Css::ComputedStyle::LengthValue& value, std::optional<float> basis,
                                               const Metrics::Insets& insets) {
    const auto resolved = Metrics::resolve_percent_axis(value, basis);
    if (!resolved.has_value()) {
        return std::nullopt;
    }
    return Metrics::resolve_border_box_height(style, *resolved, insets);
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
    const SizeConstraint constraint = input.constraint;
    const auto* style = get_computed_style();
    Metrics::BoxMetrics metrics = Metrics::compute_box_metrics(*this, input, m_rect, box_width_policy());
    // What this block offers its children as a containing-block height, decided
    // BEFORE they are laid out because that is when they need it. Absent unless
    // this box's own height is definite -- a content height is not a containing
    // block for a percentage, it is a consequence of one.
    const std::optional<float> child_height_basis = Metrics::offered_content_height(*this, input, metrics.insets);
    FlowLayout::LineCursor cursor{metrics.insets.left, metrics.insets.top, 0.0f};
    std::vector<FloatLayout::FloatBox> floats;
    float max_float_bottom = cursor.y;

    size_t i = 0;
    while (i < m_children.size()) {
        auto& child = m_children[i];
        const auto* child_style = child->get_computed_style();
        if (FlowLayout::record_static_position(*child, {metrics.insets.left, cursor.y})) {
            ++i;
            continue;
        }
        FlowLayout::ChildMargins margins =
            FlowLayout::compute_child_margins(child_style, true, metrics.content_width, constraint);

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
                                           metrics.insets.left, metrics.insets.left + metrics.content_width, constraint,
                                           child_height_basis);
            ++i;
            continue;
        }

        if (!child->Inline()) {
            FlowLayout::layout_block_child(context, *child, margins, cursor, floats, metrics.insets.left,
                                           metrics.content_width, constraint, child_height_basis);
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
        // The percentage basis is THIS block, not the float band and not the
        // probe: `img { max-width: 100% }` means the block.
        const InlineMeasureContext measure{FlowLayout::resolve_inline_percent_basis(metrics.content_width, constraint),
                                           child_height_basis};
        FlowLayout::layout_inline_group(context, m_children, i, cursor, band.left, band.right - band.left, align,
                                        wrap_width, no_wrap, text_overflow_ellipsis, false, measure);
    }

    FlowLayout::flush_line(cursor, metrics.insets.left);
    float content_bottom = std::max(cursor.y, max_float_bottom);
    m_rect.height = content_bottom + metrics.insets.bottom;

    // Explicit height wins over content height (content may overflow, per CSS).
    if (style && style->height.has_value()) {
        if (auto target =
                resolve_height_constraint(style, *style->height, input.percent_height_basis, metrics.insets)) {
            m_rect.height = *target;
        }
    }

    if (style) {
        if (style->min_height.has_value()) {
            if (auto target =
                    resolve_height_constraint(style, *style->min_height, input.percent_height_basis, metrics.insets)) {
                if (m_rect.height < *target) {
                    m_rect.height = *target;
                }
            }
        }
        if (style->max_height.has_value()) {
            if (auto target =
                    resolve_height_constraint(style, *style->max_height, input.percent_height_basis, metrics.insets)) {
                if (m_rect.height > *target) {
                    m_rect.height = *target;
                }
            }
        }
    }

    // Inputs styled as display:block still need an editable content box.
    enforce_min_input_content_box(*this, metrics.insets);
}

// The sizing an ATOMIC INLINE applies on top of whatever formatting context it
// ran inside: resolve its own height constraints, then shrink-to-fit its width.
//
// Free function rather than a method because it is identical for every atomic
// inline and touches nothing but the box's own rect and style. `inline-block`
// and `inline-flex` differ ENTIRELY in what happens inside them, and not at all
// in this — so this had to exist once rather than be copied into the second one
// (T-CSS-INLINE-FLEX-1).
void apply_atomic_inline_sizing(RenderObject& box, const LayoutInput& input) {
    Rect rect = box.get_rect();
    const auto* style = box.get_computed_style();
    // The box has been laid out by the time this runs, so this is its resolved
    // padding -- including a percentage one, which the style alone cannot say.
    // Read once for all four uses below: when only the width read was migrated,
    // `max-height` went on resolving with zero padding and clamped a 210px
    // inline-block back to the 10px its `max-height` named, leaving its line box
    // over 200px of used padding. `max-height` was the only one to show it,
    // being the only constraint here that clamps DOWN.
    const Metrics::Insets insets = Metrics::compute_insets(box);
    if (style && style->height.has_value()) {
        if (auto target_height = resolve_height_constraint(style, *style->height, input.percent_height_basis, insets)) {
            if (rect.height < *target_height) {
                rect.height = *target_height;
            }
        }
    }
    if (style) {
        if (style->min_height.has_value()) {
            if (auto target_height =
                    resolve_height_constraint(style, *style->min_height, input.percent_height_basis, insets)) {
                if (rect.height < *target_height) {
                    rect.height = *target_height;
                }
            }
        }
        if (style->max_height.has_value()) {
            if (auto target_height =
                    resolve_height_constraint(style, *style->max_height, input.percent_height_basis, insets)) {
                if (rect.height > *target_height) {
                    rect.height = *target_height;
                }
            }
        }
    }
    // An author width is authoritative and skips shrink-to-fit — but only when
    // it actually RESOLVED to something definite. A percentage width has no
    // basis during an intrinsic pass, so it did not resolve; the box fell back
    // to "fill available", and available is the 100000px probe. That is how
    // novinky.cz produced a `<span>` 100000px wide
    // (T-LAYOUT-INTRINSIC-SIZE-CONSTRAINT-1).
    //
    // The old check asked whether the STYLE had a width. The question is whether
    // the WIDTH RESOLVED, and until SizeConstraint existed that was unaskable.
    //
    // A percentage resolves only against a definite basis, and the definite
    // pass of `measure_atomic_inline` has one exactly when the containing block
    // is known -- not when an ancestor is still measuring.
    const std::optional<float> percent_basis = Metrics::definite_percent_basis(input);
    const bool width_is_definite =
        style && style->width.has_value() && (!style->width->has_percent || percent_basis.has_value());
    if (width_is_definite) {
        box.set_rect(rect);
        enforce_min_input_content_box(box, insets);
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
    const float content_right = Metrics::intrinsic_content_right(box, insets);

    float required_width = content_right + inset_right;
    if (required_width < inset_left + inset_right) {
        required_width = inset_left + inset_right;
    }

    // The shrink-to-fit width is the TENTATIVE width (CSS 2.1 §10.3.9), and
    // §10.4 clamps it like any other. `rect.width` already honours max-width --
    // the layout above applied it -- but shrinking it afterwards could undercut
    // min-width, so a `min-width: 100px` badge reading "hi" came out 16px wide.
    //
    // Against the containing block, which the definite pass of
    // `measure_atomic_inline` states; the probe pass states none, so a
    // percentage min/max does not apply there. This was `std::nullopt` while
    // the box's own layout resolved its percentages against the shrunk width
    // it was handed, because repeating that wrong basis here would only have
    // repeated the defect (T-LAYOUT-PERCENT-WIDTH-BASIS-1 fixed the basis).
    rect.width =
        Metrics::clamp_border_box_width_to_min_max(style, insets, std::min(rect.width, required_width), percent_basis);

    box.set_rect(rect);
    enforce_min_input_content_box(box, insets);
}

void InlineBlockBox::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    BlockBox::layout_impl(context, input);
    apply_atomic_inline_sizing(*this, input);
}

void ShrinkToFitBlockBox::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    // Being MEASURED -- an ancestor's intrinsic pass, or the probes below: the
    // box's size is its content's, which is exactly what an atomic inline
    // reports under a probe, so it is the same sizing and not a copy of it.
    if (is_intrinsic_measurement(input.constraint)) {
        BlockBox::layout_impl(context, input);
        apply_atomic_inline_sizing(*this, input);
        return;
    }

    // A width somebody decided -- the author's, or the caller's (a flex row
    // imposes the flexed size) -- is the width; there is nothing to fit.
    const auto* style = get_computed_style();
    const std::optional<float> percent_basis = Metrics::definite_percent_basis(input);
    const bool width_is_definite =
        input.imposed_width.has_value() ||
        (style && style->width.has_value() && (!style->width->has_percent || percent_basis.has_value()));
    if (width_is_definite) {
        BlockBox::layout_impl(context, input);
        return;
    }

    // CSS 2.1 §10.3.5: min(max(min-content, available), max-content). The
    // max-content size alone is NOT the answer when it does not fit: content
    // wider than the space takes all of the space and wraps inside it, and the
    // widest wrapped line is narrower than the box it wrapped in. Min-content
    // is only measured in that case, since it can only matter there.
    //
    // Both probes are cached for the pass, so an ancestor that measures this
    // box too pays for the subtree once; and both leave measuring geometry
    // behind that the layout below overwrites, which is what the provisional
    // scope promises the boxes inside. The probes resolve a percentage padding
    // to zero (no containing block), so the definite pass adds it back, as
    // `measure_atomic_inline` does.
    const float available = input.bounds.width;
    const float percent_padding = percent_basis ? Metrics::percent_padding_inline(style, *percent_basis) : 0.0f;
    float used = 0.0f;
    {
        Metrics::ProvisionalGeometryScope provisional(true);
        used = Metrics::probe_max_content(context, *this).width + percent_padding;
        if (used > available) {
            used = std::max(Metrics::probe_min_content(context, *this) + percent_padding, available);
        }
    }

    // The probes went through `layout()` and left their own used padding and
    // constraint on this box; restate this pass's before laying out for real.
    LayoutInput fitted = input;
    fitted.bounds.width = used;
    begin_direct_layout_pass(fitted);
    BlockBox::layout_impl(context, fitted);
}

void InlineFlexBox::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    FlexBox::layout_impl(context, input);
    apply_atomic_inline_sizing(*this, input);
}

}  // namespace Hummingbird::Layout
