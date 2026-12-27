#include "layout/controls/RenderSelect.h"

#include <algorithm>
#include <optional>

#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "core/platform_api/IGraphicsContext.h"
#include "core/utils/StringUtils.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlTagNames.h"
#include "layout/flow/TextStyleUtils.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

namespace {

// Room for the disclosure arrow, right of the label.
constexpr float kArrowWidth = 9.0f;
constexpr float kArrowHeight = 5.0f;
constexpr float kArrowGap = 8.0f;
constexpr float kDefaultControlWidth = 120.0f;
// Only used when there is nothing to measure — an empty `<select>`. Every other
// case asks the font, because guessing a line height is how the label ends up
// taller than the box that is supposed to contain it.
constexpr float kFallbackLineFactor = 1.3f;

// HTML §4.10.10: "The label of an `option` element is the value of the `label`
// content attribute, if there is one **and its value is not the empty string**,
// or, otherwise, the value of the element's `text` IDL attribute."
//
// The emptiness check is load-bearing, not defensive: `label=""` falls back to
// the text rather than blanking the option. Note the `label` IDL *getter*
// diverges — Chrome and Firefox return "" there — but this is the rendering
// path, which the sentence above governs.
std::string label_of(const DOM::Element& option) {
    if (const auto* label = option.find_attribute("label"); label && !label->empty()) {
        return *label;
    }
    std::string text;
    for (const auto& child : option.get_children()) {
        if (const auto* node = dynamic_cast<const DOM::Text*>(child.get())) {
            text += node->get_text();
        }
    }
    return std::string(Core::Utils::trim_ascii_whitespace(text));
}

bool is_option(const DOM::Node* node, const DOM::Element** out) {
    const auto* element = dynamic_cast<const DOM::Element*>(node);
    if (!element || element->get_tag_name() != Hummingbird::Html::TagNames::Option) {
        return false;
    }
    *out = element;
    return true;
}

// Walks the options in document order. `<optgroup>` nests them one level deeper,
// which is common enough on real forms to be worth the recursion.
template <typename Fn>
void for_each_option(const DOM::Node* node, Fn&& visit) {
    if (!node) {
        return;
    }
    for (const auto& child : node->get_children()) {
        const DOM::Element* option = nullptr;
        if (is_option(child.get(), &option)) {
            visit(*option);
        } else if (const auto* element = dynamic_cast<const DOM::Element*>(child.get());
                   element && element->get_tag_name() == Hummingbird::Html::TagNames::OptGroup) {
            for_each_option(element, visit);
        }
    }
}

}  // namespace

RenderSelect::RenderSelect(const DOM::Element* dom_node) : RenderObject(dom_node) {}

std::string RenderSelect::selected_label() const {
    std::string first;
    std::string selected;
    bool have_first = false;
    bool have_selected = false;
    for_each_option(m_dom_node, [&](const DOM::Element& option) {
        if (!have_first) {
            first = label_of(option);
            have_first = true;
        }
        // The LAST `selected` wins, which is what a browser does with the
        // malformed-but-common case of several.
        if (option.find_attribute("selected") != nullptr) {
            selected = label_of(option);
            have_selected = true;
        }
    });
    return have_selected ? selected : first;
}

void RenderSelect::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const auto* style = get_computed_style();
    const Metrics::Insets insets = Metrics::compute_insets(*this);

    // Sized to the WIDEST option, not to the selected one: a drop-down that
    // resized every time the user picked something would be worse than one that
    // is a little too wide, and it is what every real UA does.
    float widest = 0.0f;
    float line_height = 0.0f;
    if (style) {
        const TextStyle text_style = TextStyleUtils::build_text_style(style);
        for_each_option(m_dom_node, [&](const DOM::Element& option) {
            const std::string label = label_of(option);
            if (label.empty()) {
                return;
            }
            const auto metrics = context.measure_text(label, text_style);
            widest = std::max(widest, metrics.width);
            // The taller of the reported line box and the actual ink extent: a
            // font may report either as the larger, and the box has to hold both.
            line_height = std::max({line_height, metrics.height, metrics.ascent + metrics.descent});
        });
    }

    float width = widest > 0.0f ? widest + kArrowGap + kArrowWidth : kDefaultControlWidth;
    width += insets.left + insets.right;
    // Percentages against the containing block, not the space in `bounds`
    // (T-LAYOUT-INPUT-PERCENT-SIZE-1); with no definite basis -- an intrinsic
    // pass, where `bounds` is the 100000px probe -- they do not apply. The
    // unconditional insets are T-FORM-SELECT-SIZING-RULES-1.
    const std::optional<float> width_basis = Metrics::definite_percent_basis(input);
    if (style && style->width.has_value()) {
        if (const auto resolved = Metrics::resolve_percent_axis(*style->width, width_basis)) {
            width = *resolved + insets.left + insets.right;
        }
    }
    if (style && style->min_width.has_value()) {
        if (const auto resolved = Metrics::resolve_percent_axis(*style->min_width, width_basis)) {
            width = std::max(width, *resolved);
        }
    }
    if (style && style->max_width.has_value()) {
        if (const auto resolved = Metrics::resolve_percent_axis(*style->max_width, width_basis)) {
            width = std::min(width, *resolved);
        }
    }

    float height = insets.top + insets.bottom;
    const auto authored_height = style && style->height.has_value()
                                     ? Metrics::resolve_percent_axis(*style->height, input.percent_height_basis)
                                     : std::nullopt;
    if (authored_height.has_value()) {
        height = *authored_height + insets.top + insets.bottom;
    } else if (style) {
        // Measured, not guessed. `font_size * 1.3` is a plausible-looking
        // constant that is simply wrong for most fonts: at 16px the label came
        // out taller than its own 20.8px box on the real font, so the glyphs
        // overflowed at both ends and the control read as empty with a sliver of
        // text showing. The synthetic metrics in TestGraphicsContext report a
        // line box of exactly `font_size`, which is SHORTER than the guess — so
        // every test agreed with the constant and none could see the bug.
        height +=
            line_height > 0.0f ? line_height : TextStyleUtils::build_text_style(style).font_size * kFallbackLineFactor;
    }

    m_rect.x = bounds.x;
    m_rect.y = bounds.y;
    m_rect.width = std::max(0.0f, width);
    m_rect.height = std::max(0.0f, height);

    // The options are `display: none`, so there are no child boxes — but a
    // stray child (a comment, whitespace text) must not be laid out into the
    // control either. Leaving them unlaid-out is deliberate: nothing paints
    // them, because nothing walks past this box.
}

void RenderSelect::paint_self(IGraphicsContext& context, const Point& offset) const {
    // Background and border come from the normal box painting path, so a page
    // that restyles its selects gets what it asked for.
    RenderObject::paint_self(context, offset);

    const auto* style = get_computed_style();
    if (!style) {
        return;
    }
    const Metrics::Insets insets = Metrics::compute_insets(*this);
    const Rect box{offset.x + m_rect.x, offset.y + m_rect.y, m_rect.width, m_rect.height};
    const Rect content{box.x + insets.left, box.y + insets.top, std::max(0.0f, box.width - insets.left - insets.right),
                       std::max(0.0f, box.height - insets.top - insets.bottom)};

    const TextStyle text_style = TextStyleUtils::build_text_style(style);
    const std::string label = selected_label();
    if (!label.empty() && content.width > 0.0f) {
        const auto metrics = context.measure_text(label, text_style);
        // `draw_text`'s y is the TOP of the text, not its baseline — the glyph
        // texture is blitted from that corner, and `TextBox` passes a line top
        // for exactly this reason. Passing a baseline drew the label an ascent
        // too low, so it hung below its own box and only the top of the glyphs
        // showed: reported as the control looking empty.
        const float top = content.y + (content.height - metrics.height) * 0.5f;
        context.draw_text(label, content.x, top, text_style);
    }

    // The disclosure arrow: a downward triangle built from stacked rectangles,
    // because a glyph would depend on the font having it. The demo font does not
    // have U+2190/U+2192, which is exactly how that fails.
    const float arrow_right = content.x + content.width;
    const float arrow_left = arrow_right - kArrowWidth;
    if (arrow_left < content.x) {
        return;
    }
    const float arrow_top = content.y + (content.height - kArrowHeight) * 0.5f;
    const float step = kArrowWidth * 0.5f / kArrowHeight;
    for (float row = 0.0f; row < kArrowHeight; row += 1.0f) {
        const float inset = row * step;
        context.fill_rect(Rect{arrow_left + inset, arrow_top + row, std::max(1.0f, kArrowWidth - inset * 2.0f), 1.0f},
                          style->color);
    }
}

}  // namespace Hummingbird::Layout
