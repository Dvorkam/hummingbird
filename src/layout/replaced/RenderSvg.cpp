#include "layout/replaced/RenderSvg.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "core/dom/ElementUtils.h"
#include "core/platform_api/IImageDecoder.h"
#include "core/utils/ParseUtils.h"
#include "html/HtmlAttributeNames.h"
#include "layout/flow/inline/InlineTypes.h"
#include "layout/flow/inline/InlineVerticalAlignUtils.h"
#include "layout/geometry/metrics/ReplacedElementUtils.h"
#include "layout/paint/PaintUtils.h"
#include "layout/replaced/ObjectFitUtils.h"
#include "layout/replaced/ReplacedSizingUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

namespace {
constexpr float kDefaultSvgWidth = 300.0f;
constexpr float kDefaultSvgHeight = 150.0f;

const Color kPlaceholderFill{230, 230, 230, 255};
const Color kPlaceholderStroke{150, 150, 150, 255};

// The aspect ratio a `viewBox="min-x min-y width height"` gives, or nothing
// when the attribute is absent, malformed or has a non-positive size (SVG 2
// §8.6: such a viewBox is an error and is ignored).
std::optional<float> view_box_ratio(const DOM::Element& element) {
    // The HTML parser keeps the attribute as written; markup built by script
    // or by hand may carry it lower-cased.
    auto value = DOM::find_attribute_value(element, "viewBox");
    if (!value) {
        value = DOM::find_attribute_value(element, "viewbox");
    }
    if (!value) {
        return std::nullopt;
    }
    float numbers[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    size_t count = 0;
    std::string_view rest = *value;
    const auto is_separator = [](char c) { return c == ' ' || c == ',' || c == '\t' || c == '\n' || c == '\r'; };
    while (!rest.empty()) {
        while (!rest.empty() && is_separator(rest.front())) {
            rest.remove_prefix(1);
        }
        size_t length = 0;
        while (length < rest.size() && !is_separator(rest[length])) {
            ++length;
        }
        if (length == 0) {
            break;
        }
        const auto number = Core::Utils::parse_float(rest.substr(0, length), Core::Utils::NumberParseMode::Strict);
        if (!number || count == 4) {
            return std::nullopt;
        }
        numbers[count++] = *number;
        rest.remove_prefix(length);
    }
    if (count != 4 || numbers[2] <= 0.0f || numbers[3] <= 0.0f) {
        return std::nullopt;
    }
    return numbers[2] / numbers[3];
}

}  // namespace

// What an `<svg>` brings to its own sizing: a ratio from its `viewBox`, and no
// natural dimensions. Its `width` and `height` attributes are presentational
// hints and arrive through the computed style like the CSS properties.
//
// NOT the size of the decoded bitmap. That is whatever the rasteriser chose to
// draw at when it was told nothing (the content's bounding box, in whole
// pixels), so it made the box a different size once the picture arrived, and
// it was read as a ratio only after decoding. The reported case never got that
// far (see `RenderObject::is_replaced`), and Chrome sizes
// `<svg viewBox="0 0 14 12" style="height:12px">` 14x12 with nothing decoded.
ReplacedSizing::IntrinsicSize RenderSvg::intrinsic_size() const {
    ReplacedSizing::IntrinsicSize intrinsic;
    if (const auto* element = static_cast<const DOM::Element*>(get_dom_node())) {
        intrinsic.ratio = view_box_ratio(*element);
    }
    return intrinsic;
}

void RenderSvg::layout_impl(IGraphicsContext& /*context*/, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const SizeConstraint constraint = input.constraint;
    auto* element = static_cast<const DOM::Element*>(get_dom_node());
    const auto* style = get_computed_style();
    const ReplacedSizing::IntrinsicSize intrinsic = intrinsic_size();
    // Resolve percentage dimensions against the containing block (story 8.5.1);
    // a non-positive extent is indefinite -> percentage treated as auto.
    // During an intrinsic pass `bounds` is a measurement probe, not a containing
    // block, so there is no basis to resolve a percentage against — say so
    // rather than handing down a number downstream has to second-guess.
    const bool definite = !is_intrinsic_measurement(constraint);
    // The containing block, not `bounds.width` -- that is the space left for
    // this box once its own margins came out, and sizing against it disagreed
    // with the padding this same box records and paints. Taken as given rather
    // than second-guessed when it is zero: a zero-width containing block is a
    // real one, a percentage of it really is nothing, and substituting whatever
    // bounds were available resolved against the wrong box entirely.
    // A collapsed containing block is INDEFINITE for the dimensions -- see
    // `SizeOptions::percent_padding_basis` for why the padding does not agree.
    const std::optional<float> cb_w =
        definite && input.percent_basis.value_or(0.0f) > 0.0f ? input.percent_basis : std::nullopt;
    const std::optional<float> padding_basis =
        definite ? std::optional<float>(input.percent_basis.value_or(0.0f)) : std::nullopt;
    // The containing block's HEIGHT, which only the caller can state: it is not
    // in `bounds`, which carries the space this box was handed rather than the
    // block it sits in (story 10.4.2). Absent means indefinite, and an
    // indefinite height on a replaced element means `auto` -- the intrinsic
    // ratio derives it from the used width, which is how a 44x100 icon asked to
    // be `height: 100%` in a 44px slot came out 100px tall.
    const std::optional<float> cb_h = definite ? input.percent_height_basis : std::nullopt;
    ReplacedElementUtils::LayoutSize size = ReplacedSizing::compute_layout_size(
        *element, style, kDefaultSvgWidth, kDefaultSvgHeight, intrinsic, cb_w, cb_h, padding_basis);

    m_rect.x = bounds.x;
    m_rect.y = bounds.y;
    m_rect.width = size.width;
    m_rect.height = size.height;
}

void RenderSvg::paint_self(IGraphicsContext& context, const Point& offset) const {
    RenderObject::paint_self(context, offset);

    const auto* style = get_computed_style();
    Metrics::Insets insets = Metrics::compute_insets(*this);
    Rect content{offset.x + m_rect.x + insets.left, offset.y + m_rect.y + insets.top,
                 m_rect.width - insets.left - insets.right, m_rect.height - insets.top - insets.bottom};

    if (content.width <= 0.0f || content.height <= 0.0f) {
        return;
    }

    if (m_image) {
        // object-fit (story 8.5.2): fit the rasterized SVG inside the content box;
        // clip a cover/none result that exceeds the box.
        const auto fit = style ? style->object_fit : Css::ComputedStyle::ObjectFit::Fill;
        const auto placement = ObjectFitUtils::compute_fit(fit, content, static_cast<float>(m_image->width),
                                                           static_cast<float>(m_image->height));
        if (placement.needs_clip) {
            context.push_clip(content);
            context.draw_image(*m_image, placement.dest);
            context.pop_clip();
        } else {
            context.draw_image(*m_image, placement.dest);
        }
        return;
    }

    bool fill_placeholder = !(style && style->background.has_value());
    PaintUtils::draw_placeholder_box(context, content, kPlaceholderFill, kPlaceholderStroke, fill_placeholder);
}

IInlineParticipant* RenderSvg::as_inline_participant() {
    return should_inline() ? this : nullptr;
}

const IInlineParticipant* RenderSvg::as_inline_participant() const {
    return should_inline() ? this : nullptr;
}

void RenderSvg::reset_inline_layout() {
    m_inline_measured_width = 0.0f;
    m_inline_measured_height = 0.0f;
    m_inline_margins = {};
}

void RenderSvg::measure_inline(IGraphicsContext& /*context*/, const InlineMeasureContext& measure) {
    record_used_padding(measure.percent_basis);
    auto* element = static_cast<const DOM::Element*>(get_dom_node());
    const auto* style = get_computed_style();
    const ReplacedSizing::IntrinsicSize intrinsic = intrinsic_size();
    // Same containing block the block path gets — see RenderImage::measure_inline
    // for why measuring without one made `display` change an image's size.
    ReplacedElementUtils::LayoutSize size =
        ReplacedSizing::compute_layout_size(*element, style, kDefaultSvgWidth, kDefaultSvgHeight, intrinsic,
                                            measure.percent_basis, measure.percent_height_basis, measure.percent_basis);
    m_inline_measured_width = size.width;
    m_inline_measured_height = size.height;
    m_inline_margins = InlineLayout::resolve_atomic_inline_margins(style, measure);
}

void RenderSvg::collect_inline_runs(IGraphicsContext& /*context*/, std::vector<InlineRun>& runs) {
    // A replaced element has no baseline of its own: it sits on the line by
    // its bottom margin edge.
    runs.push_back(InlineLayout::make_atomic_inline_run(*this, m_inline_measured_width, m_inline_measured_height,
                                                        m_inline_measured_height, m_inline_margins));
}

void RenderSvg::apply_inline_fragment(size_t index, const InlineFragment& fragment, const InlineRun& run) {
    if (index != 0) {
        return;
    }
    m_rect = InlineLayout::atomic_inline_border_box(fragment, run);
}

void RenderSvg::finalize_inline_layout() {}

bool RenderSvg::set_image(std::unique_ptr<ImageBitmap> image) {
    const bool had_image = static_cast<bool>(m_image);
    const bool has_image = static_cast<bool>(image);
    if (had_image && has_image) {
        if (m_image->width == image->width && m_image->height == image->height) {
            m_image = std::move(image);
            return false;
        }
    }
    m_image = std::move(image);
    return had_image != has_image || has_image;
}

bool RenderSvg::should_inline() const {
    const auto* style = get_computed_style();
    auto display = style ? style->display : Css::ComputedStyle::Display::Inline;
    return display == Css::ComputedStyle::Display::Inline || display == Css::ComputedStyle::Display::InlineBlock;
}

}  // namespace Hummingbird::Layout
