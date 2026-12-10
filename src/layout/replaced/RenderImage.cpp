#include "layout/replaced/RenderImage.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/dom/ElementUtils.h"
#include "core/platform_api/IImageDecoder.h"
#include "core/utils/AssetPath.h"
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
constexpr float kDefaultImageWidth = 300.0f;
constexpr float kDefaultImageHeight = 150.0f;
constexpr float kAltTextPadding = 4.0f;

const Color kPlaceholderFill{230, 230, 230, 255};
const Color kPlaceholderStroke{150, 150, 150, 255};

const std::string& resolve_default_font_path() {
    static const std::string kDefaultFontPath =
        Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/Roboto-Regular.ttf");
    return kDefaultFontPath;
}
}  // namespace

void RenderImage::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const SizeConstraint constraint = input.constraint;
    auto* element = static_cast<const DOM::Element*>(get_dom_node());
    const auto* style = get_computed_style();
    ReplacedSizing::IntrinsicSize intrinsic;
    const ImageBitmap* resolved = resolve_image(context);
    if (resolved && resolved->width > 0) {
        intrinsic.width = static_cast<float>(resolved->width);
        intrinsic.has_width = true;
    }
    if (resolved && resolved->height > 0) {
        intrinsic.height = static_cast<float>(resolved->height);
        intrinsic.has_height = true;
    }
    // Resolve percentage dimensions against the containing block (story 8.5.1).
    // A non-positive extent is indefinite, so a percentage against it is treated
    // as auto — same guard as BlockBox::resolve_height_constraint.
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
    remember_intrinsic(intrinsic.has_width && intrinsic.has_height, intrinsic.width, intrinsic.height);
    ReplacedElementUtils::LayoutSize size = ReplacedSizing::compute_layout_size(
        *element, style, kDefaultImageWidth, kDefaultImageHeight, intrinsic, cb_w, cb_h, padding_basis);

    m_rect.x = bounds.x;
    m_rect.y = bounds.y;
    m_rect.width = size.width;
    m_rect.height = size.height;
}

void RenderImage::paint_self(IGraphicsContext& context, const Point& offset) const {
    RenderObject::paint_self(context, offset);

    auto* element = static_cast<const DOM::Element*>(get_dom_node());
    const auto* style = get_computed_style();
    Metrics::Insets insets = Metrics::compute_insets(*this);

    Rect content{offset.x + m_rect.x + insets.left, offset.y + m_rect.y + insets.top,
                 m_rect.width - insets.left - insets.right, m_rect.height - insets.top - insets.bottom};

    if (content.width <= 0.0f || content.height <= 0.0f) {
        return;
    }

    if (const ImageBitmap* resolved = resolve_image(context)) {
        // object-fit (story 8.5.2): fit the intrinsic pixels inside the content
        // box; a cover/none image that exceeds the box is clipped to it. The
        // resolved pixels supply the intrinsic size; the DRAW passes the handle,
        // so a retained display list records a reference rather than a pointer.
        const auto fit = style ? style->object_fit : Css::ComputedStyle::ObjectFit::Fill;
        PaintUtils::paint_replaced_bitmap(context, content, m_image_ref, fit, *resolved);
        return;
    }

    bool fill_placeholder = !(style && style->background.has_value());
    PaintUtils::draw_placeholder_box(context, content, kPlaceholderFill, kPlaceholderStroke, fill_placeholder);

    std::string alt_text;
    if (const auto value = DOM::find_attribute_value(*element, Hummingbird::Html::AttributeNames::Alt)) {
        alt_text.assign(*value);
    }
    if (alt_text.empty()) {
        return;
    }

    TextStyle& text_style = alt_text_style_;
    if (text_style.font_path.empty()) {
        text_style.font_path = resolve_default_font_path();
    }
    text_style.font_size = style ? style->font_size : 12.0f;
    text_style.bold = false;
    text_style.italic = false;
    text_style.monospace = false;
    text_style.color = style ? style->color : Color{80, 80, 80, 255};

    float text_x = content.x + kAltTextPadding;
    float text_y = content.y + kAltTextPadding;
    context.draw_text(alt_text, text_x, text_y, text_style);
}

void RenderImage::remember_intrinsic(bool has_size, float width, float height) const {
    m_sized_with_intrinsic = has_size;
    m_sized_intrinsic_width = width;
    m_sized_intrinsic_height = height;
}

bool RenderImage::intrinsic_size_changed(IGraphicsContext& context) const {
    const ImageBitmap* resolved = resolve_image(context);
    const bool have_now = resolved && resolved->width > 0 && resolved->height > 0;
    if (have_now != m_sized_with_intrinsic) {
        // Pixels arrived where there were none (or went away). The box was sized
        // from a default or an attribute ratio and now has a real measurement.
        return true;
    }
    if (!have_now) {
        return false;
    }
    return static_cast<float>(resolved->width) != m_sized_intrinsic_width ||
           static_cast<float>(resolved->height) != m_sized_intrinsic_height;
}

IInlineParticipant* RenderImage::as_inline_participant() {
    return should_inline() ? this : nullptr;
}

const IInlineParticipant* RenderImage::as_inline_participant() const {
    return should_inline() ? this : nullptr;
}

void RenderImage::reset_inline_layout() {
    m_inline_measured_width = 0.0f;
    m_inline_measured_height = 0.0f;
    m_inline_margins = {};
}

void RenderImage::measure_inline(IGraphicsContext& context, const InlineMeasureContext& measure) {
    // This path sizes the box without going through `layout()`, so nothing else
    // records the used padding and `paint_self` below drew the bitmap from the
    // border edge across it.
    record_used_padding(measure.percent_basis);
    auto* element = static_cast<const DOM::Element*>(get_dom_node());
    const auto* style = get_computed_style();
    ReplacedSizing::IntrinsicSize intrinsic;
    const ImageBitmap* resolved = resolve_image(context);
    if (resolved && resolved->width > 0) {
        intrinsic.width = static_cast<float>(resolved->width);
        intrinsic.has_width = true;
    }
    if (resolved && resolved->height > 0) {
        intrinsic.height = static_cast<float>(resolved->height);
        intrinsic.has_height = true;
    }
    // The inline path used to pass no containing block at all while `layout_impl`
    // above passed one, so the same image measured differently depending on its
    // `display` — `max-width: 100%` clamped an inline image to a literal 100px.
    // The HEIGHT basis is the block this image sits in, NOT the line box being
    // built around it: the two are unrelated, and the block's height -- when it
    // has a definite one -- is settled before any line is laid out (story
    // 10.4.2). Absent, as it usually is, `compute_layout_size` treats the
    // percentage as auto.
    remember_intrinsic(intrinsic.has_width && intrinsic.has_height, intrinsic.width, intrinsic.height);
    ReplacedElementUtils::LayoutSize size =
        ReplacedSizing::compute_layout_size(*element, style, kDefaultImageWidth, kDefaultImageHeight, intrinsic,
                                            measure.percent_basis, measure.percent_height_basis, measure.percent_basis);
    m_inline_measured_width = size.width;
    m_inline_measured_height = size.height;
    m_inline_margins = InlineLayout::resolve_atomic_inline_margins(style, measure);
}

void RenderImage::collect_inline_runs(IGraphicsContext& /*context*/, std::vector<InlineRun>& runs) {
    // A replaced element has no baseline of its own: it sits on the line by
    // its bottom margin edge.
    runs.push_back(InlineLayout::make_atomic_inline_run(*this, m_inline_measured_width, m_inline_measured_height,
                                                        m_inline_measured_height, m_inline_margins));
}

void RenderImage::apply_inline_fragment(size_t index, const InlineFragment& fragment, const InlineRun& run) {
    if (index != 0) {
        return;
    }
    m_rect = InlineLayout::atomic_inline_border_box(fragment, run);
}

void RenderImage::finalize_inline_layout() {}

bool RenderImage::set_image(ResourceRef image) {
    if (image == m_image_ref) {
        return false;
    }
    m_image_ref = image;
    return true;
}

const ImageBitmap* RenderImage::resolve_image(IGraphicsContext& context) const {
    const IResourceResolver* resolver = context.resource_resolver();
    return resolver ? resolver->resolve_image(m_image_ref) : nullptr;
}

bool RenderImage::should_inline() const {
    const auto* style = get_computed_style();
    auto display = style ? style->display : Css::ComputedStyle::Display::Inline;
    return display == Css::ComputedStyle::Display::Inline || display == Css::ComputedStyle::Display::InlineBlock;
}

}  // namespace Hummingbird::Layout
