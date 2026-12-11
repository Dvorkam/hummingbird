#include "layout/replaced/ReplacedSizingUtils.h"

#include "core/dom/ElementUtils.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/geometry/SizeConstraint.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout::ReplacedSizing {

namespace {

// A replaced element whose `width` or `max-width` is a percentage is
// COMPRESSIBLE (CSS Sizing 3 §5.2.2): for its MIN-CONTENT contribution the
// percentage resolves against zero, so its content box contributes nothing and
// the box only its padding, border and any fixed `min-width`.
//
// This is the responsive image, `img { max-width: 100% }`, inside a box sized
// from its content. Measured at its natural width instead, a 300px picture
// made a float around it 300 wide in a 200px column and overflowed it, where
// Chrome fits the float to the column and the picture to the float; the same
// in an auto-width table cell and an inline-block
// (T-LAYOUT-COMPRESSIBLE-REPLACED-MIN-CONTENT-1). Its MAX-content contribution
// is unchanged, so where there is room the picture keeps its own size.
//
// Answered HERE, where the box is sized, rather than by the readers of a
// min-content measurement: every one of them -- a float's shrink-to-fit, a
// table cell, an inline-block, a line inside an `<a>` -- measures by laying the
// subtree out in a min-content pass and reading the rects, so a box that is the
// right size in that pass is right for all of them. A first attempt answered
// in the readers and missed the picture inside a link, whose line had already
// been laid out with the picture at full width.
std::optional<float> compressed_width_basis(const Css::ComputedStyle* style, bool min_content,
                                            std::optional<float> basis) {
    if (!min_content || !style) {
        return basis;
    }
    const auto is_percent = [](const std::optional<Css::ComputedStyle::LengthValue>& length) {
        return length.has_value() && length->has_percent;
    };
    return is_percent(style->width) || is_percent(style->max_width) ? std::optional<float>(0.0f) : basis;
}

}  // namespace

PercentBases percent_bases(const Css::ComputedStyle* style, const LayoutInput& input) {
    // During an intrinsic pass `bounds` is a measurement probe, not a containing
    // block, so there is no basis to resolve a percentage against -- say so
    // rather than handing down a number downstream has to second-guess.
    const bool definite = !is_intrinsic_measurement(input.constraint);
    PercentBases bases;
    // The containing block, not `bounds.width` -- that is the space left for
    // this box once its own margins came out, and sizing against it disagreed
    // with the padding this same box records and paints. A collapsed containing
    // block is INDEFINITE for the dimensions -- see
    // `SizeOptions::percent_padding_basis` for why the padding does not agree:
    // a zero-width containing block is a real one, and a percentage padding of
    // it really is nothing.
    bases.width = definite && input.percent_basis.value_or(0.0f) > 0.0f ? input.percent_basis : std::nullopt;
    bases.width = compressed_width_basis(style, input.constraint == SizeConstraint::MinContent, bases.width);
    bases.padding = definite ? std::optional<float>(input.percent_basis.value_or(0.0f)) : std::nullopt;
    // The containing block's HEIGHT, which only the caller can state: it is not
    // in `bounds`, which carries the space this box was handed rather than the
    // block it sits in (story 10.4.2). Absent means indefinite, and an
    // indefinite height on a replaced element means `auto` -- the intrinsic
    // ratio derives it from the used width, which is how a 44x100 icon asked to
    // be `height: 100%` in a 44px slot came out 100px tall.
    bases.height = definite ? input.percent_height_basis : std::nullopt;
    return bases;
}

PercentBases percent_bases(const Css::ComputedStyle* style, const InlineMeasureContext& measure) {
    // The inline path used to pass no containing block at all while the block
    // path passed one, so the same image measured differently depending on its
    // `display` -- `max-width: 100%` clamped an inline image to a literal 100px.
    // The HEIGHT basis is the block this image sits in, NOT the line box being
    // built around it: the two are unrelated, and the block's height -- when it
    // has a definite one -- is settled before any line is laid out (story
    // 10.4.2).
    PercentBases bases;
    bases.width = compressed_width_basis(style, measure.min_content, measure.percent_basis);
    bases.height = measure.percent_height_basis;
    bases.padding = measure.percent_basis;
    return bases;
}

ReplacedElementUtils::LayoutSize compute_layout_size(const DOM::Element& element, const Css::ComputedStyle* style,
                                                     float default_width, float default_height,
                                                     const IntrinsicSize& intrinsic, std::optional<float> cb_width,
                                                     std::optional<float> cb_height,
                                                     std::optional<float> padding_basis) {
    ReplacedElementUtils::SizeOptions options;
    options.default_width = default_width;
    options.default_height = default_height;
    if (intrinsic.has_width) {
        options.intrinsic_width = intrinsic.width;
    }
    if (intrinsic.has_height) {
        options.intrinsic_height = intrinsic.height;
    }
    options.intrinsic_ratio = intrinsic.ratio;
    options.containing_block_width = cb_width;
    options.containing_block_height = cb_height;
    options.percent_padding_basis = padding_basis;
    return ReplacedElementUtils::compute_layout_size(element, style, options);
}

}  // namespace Hummingbird::Layout::ReplacedSizing
