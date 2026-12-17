#pragma once

#include <algorithm>
#include <optional>
#include <string_view>

#include "core/dom/Element.h"
#include "core/dom/ElementUtils.h"
#include "core/utils/ParseUtils.h"
#include "html/HtmlAttributeNames.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout::ReplacedElementUtils {

struct LayoutSize {
    float width = 0.0f;
    float height = 0.0f;
};

struct SizeOptions {
    float default_width = 0.0f;
    float default_height = 0.0f;
    std::optional<float> intrinsic_width;
    std::optional<float> intrinsic_height;
    // A natural aspect ratio (width / height) that comes WITHOUT natural
    // dimensions: an `<svg>` whose only sizing information is its `viewBox`.
    // One specified dimension derives the other from it, exactly as from
    // decoded pixels. With neither specified the element has a shape and no
    // size, and CSS 2.1 §10.3.2 gives it the width a block would take: all of
    // the containing block (Chrome: `<svg viewBox="0 0 14 12">` in a 600px
    // block is 600 x 514.29). Where there is no containing block to fill (an
    // intrinsic measurement) it keeps `default_width`.
    std::optional<float> intrinsic_ratio;
    // Containing-block content width/height, used as the reference length when a
    // dimension is a percentage (story 8.5.1). Absent means INDEFINITE — there
    // is no reference, which is what an intrinsic-measurement pass reports.
    // A percentage then behaves as: auto for height, its bare magnitude for
    // width (see resolve_length), and NOT AT ALL for min/max (resolve_constraint).
    std::optional<float> containing_block_width;
    std::optional<float> containing_block_height;
    // The basis for percentage PADDING, which is a different question from the
    // one above and gets a different answer at zero.
    //
    // `containing_block_width` deliberately reads a collapsed container as
    // INDEFINITE, because `max-width: 100%` against a zero basis clamps the
    // image to nothing and it disappears -- and a collapsed container is what a
    // broken page is made of, so that turns one layout bug into a page with no
    // images (InlineImageIgnoresAZeroWidthContainingBlock). A percentage
    // PADDING has no such failure mode: a percentage of zero is zero, and
    // substituting some other width for it resolves against the wrong box.
    std::optional<float> percent_padding_basis;
};

inline std::optional<float> find_attribute_dimension(const DOM::Element& element, std::string_view name) {
    if (const auto value = DOM::find_attribute_value(element, name)) {
        return Core::Utils::parse_float(*value, Core::Utils::NumberParseMode::AllowTrailing);
    }
    return std::nullopt;
}

// A percentage needs a definite containing block to resolve against; without one
// it is indefinite, and resolving it anyway is what produced the shrink-to-fit
// ballooning bug (T-LAYOUT-SHRINK-TO-FIT-1).
//
// This used to ALSO test `*percent_basis < 20000`, because an intrinsic pass
// handed it the 100000px measurement probe as though it were a real containing
// block, and the threshold was the only way to tell them apart. Callers now pass
// no basis at all during such a pass (SizeConstraint), so the optional says
// exactly what it always meant and the magic number is gone.
inline bool has_definite_percentage_basis(std::optional<float> percent_basis) {
    return percent_basis.has_value();
}

// Resolve a computed length to pixels. With a definite `percent_basis` (the
// containing block's content extent) a percentage resolves against it, matching
// CSS — this is what keeps a `width:100%`/`2rem` icon from ballooning to its
// intrinsic size (story 8.5.1). With no basis, or a basis that is really an
// intrinsic-measurement probe, a percentage is taken as its bare magnitude (the
// pre-unification behavior): small and non-ballooning, so neither the inline path
// (no containing block plumbed) nor the measurement probe regresses.
inline float resolve_length(const Css::ComputedStyle::LengthValue& value, std::optional<float> percent_basis) {
    if (has_definite_percentage_basis(percent_basis)) {
        return value.resolve(*percent_basis);
    }
    return value.has_percent ? value.percent : value.px;
}

// Resolve a min/max CONSTRAINT, which is a different question from resolving a
// length: a constraint can decline to apply. A percentage with no basis is
// indefinite, and an indefinite maximum is `none` while an indefinite minimum is
// zero — either way it does not constrain, so the answer is "no constraint"
// rather than a number.
//
// `resolve_length`'s bare-magnitude fallback is wrong for this question, and it
// was silently used for it: `max-width: 100%` became `max-width: 100px` and
// clamped a 1024px image to a hundredth of the screen
// (T-LAYOUT-REPLACED-MINMAX-1b). Same shape as
// T-LAYOUT-INTRINSIC-SIZE-CONSTRAINT-1 and the percentage table width — a
// percentage token used as a pixel count, three times now, which is why the
// distinction is a named function and not an `if` at each call site.
inline std::optional<float> resolve_constraint(const std::optional<Css::ComputedStyle::LengthValue>& value,
                                               std::optional<float> percent_basis) {
    if (!value.has_value()) {
        return std::nullopt;
    }
    if (value->has_percent && !has_definite_percentage_basis(percent_basis)) {
        return std::nullopt;
    }
    return resolve_length(*value, percent_basis);
}

inline float resolve_dimension(const DOM::Element& element, const Css::ComputedStyle* style, std::string_view name,
                               float default_value, std::optional<float> intrinsic_value,
                               const std::optional<Css::ComputedStyle::LengthValue>& style_value,
                               std::optional<float> percent_basis) {
    if (style) {
        if (style_value.has_value()) {
            return std::max(0.0f, resolve_length(*style_value, percent_basis));
        }
    } else if (auto attr = find_attribute_dimension(element, name)) {
        // Unstyled render objects do not have the presentational-hint pass that
        // maps HTML width/height attributes into ComputedStyle. Keep the raw
        // attribute fallback only for that defensive path. Once a computed
        // style exists it is authoritative: re-reading an attribute here would
        // resurrect a hint that author CSS (for example height:auto) overrode.
        return std::max(0.0f, *attr);
    }
    if (intrinsic_value.has_value()) {
        return std::max(0.0f, *intrinsic_value);
    }
    return default_value;
}

inline LayoutSize compute_layout_size(const DOM::Element& element, const Css::ComputedStyle* style,
                                      const SizeOptions& options) {
    // A replaced element's padding counts towards its outer size like anyone
    // else's, and a percentage one resolves against the same containing-block
    // width the percentage DIMENSIONS below use. Without this an image with
    // `padding-left: 50%` was its bare content width.
    Metrics::Insets insets = options.percent_padding_basis
                                 ? Metrics::compute_insets(style, *options.percent_padding_basis)
                                 : Metrics::compute_insets(style);
    using LV = Css::ComputedStyle::LengthValue;
    // Percentages resolve against the containing block: horizontal dimensions
    // (width, min/max-width) against its content width, vertical against its
    // height. An absent horizontal basis uses the bounded inline-measure fallback;
    // an absent vertical basis makes a percentage height auto below.
    const std::optional<float> w_basis = options.containing_block_width;
    const std::optional<float> h_basis = options.containing_block_height;
    // CSS percentage heights compute to auto when the containing block's height
    // is indefinite. Seznam's picture wrapper uses width:100%; height:100% inside
    // an auto-height block; treating the token magnitude as 100px stretches every
    // image. Keep the declaration out of sizing so the intrinsic ratio can
    // determine the auto height below. A future definite-height propagation path
    // supplies h_basis and naturally takes the regular percentage branch.
    const bool height_percentage_is_auto =
        style && style->height.has_value() && style->height->has_percent && !has_definite_percentage_basis(h_basis);
    float content_width =
        resolve_dimension(element, style, Hummingbird::Html::AttributeNames::Width, options.default_width,
                          options.intrinsic_width, style ? style->width : std::optional<LV>{}, w_basis);
    float content_height =
        height_percentage_is_auto
            ? std::max(0.0f, options.intrinsic_height.value_or(options.default_height))
            : resolve_dimension(element, style, Hummingbird::Html::AttributeNames::Height, options.default_height,
                                options.intrinsic_height, style ? style->height : std::optional<LV>{}, h_basis);

    // Intrinsic aspect ratio: when exactly one dimension is specified (by CSS or
    // an HTML attribute) and the other is auto, derive the auto one from the
    // media's natural ratio instead of using its raw intrinsic size. This is why
    // `<img style="width:100%">` in a square cell stays square rather than
    // rendering full-height. Both-specified keeps both; neither-specified keeps
    // the natural size.
    const bool width_specified =
        style ? style->width.has_value()
              : find_attribute_dimension(element, Hummingbird::Html::AttributeNames::Width).has_value();
    const bool height_specified =
        style ? (style->height.has_value() && !height_percentage_is_auto)
              : find_attribute_dimension(element, Hummingbird::Html::AttributeNames::Height).has_value();
    const bool has_pixel_ratio = options.intrinsic_width.has_value() && options.intrinsic_height.has_value() &&
                                 *options.intrinsic_width > 0.0f && *options.intrinsic_height > 0.0f;
    const bool has_natural_ratio = options.intrinsic_ratio.has_value() && *options.intrinsic_ratio > 0.0f;
    const bool has_intrinsic_ratio = has_pixel_ratio || has_natural_ratio;

    // Before the pixels arrive there is no intrinsic ratio, and the box used to
    // fall back to the 150px placeholder height. So `<img width="4096"
    // height="2304" style="width:100%">` — the pattern essentially every modern
    // page uses, attributes for the RATIO and CSS for the FIT — laid out 800x150
    // and then became 800x450 the moment it decoded, shoving everything below it
    // down by 300px (T-LAYOUT-IMAGE-RESERVES-SPACE-1).
    //
    // The content attributes supply a DEFAULT aspect ratio for exactly this gap.
    // Note what changes and what does not: the height attribute stops being a
    // HEIGHT and becomes half of a ratio, so CSS `height: auto` still overrides
    // it as a length — which is what `CssAutoHeightOverridesHtmlPresentationalHint`
    // pins, and this is the change that could have quietly undone it.
    //
    // One attribute is not a ratio. Guessing from a single number would invent a
    // shape the page never described, so the placeholder stands.
    const auto attribute_ratio = [&]() -> std::optional<float> {
        if (has_intrinsic_ratio) {
            return std::nullopt;
        }
        const auto attr_width = find_attribute_dimension(element, Hummingbird::Html::AttributeNames::Width);
        const auto attr_height = find_attribute_dimension(element, Hummingbird::Html::AttributeNames::Height);
        if (!attr_width || !attr_height || *attr_width <= 0.0f || *attr_height <= 0.0f) {
            return std::nullopt;
        }
        return *attr_width / *attr_height;
    }();

    // The decoded pixels always win: the attributes were only ever a stand-in
    // for a measurement that had not happened yet, and a page whose attributes
    // disagree with the image it served must end up matching the image.
    const bool has_ratio = has_intrinsic_ratio || attribute_ratio.has_value();
    const float ratio = has_pixel_ratio     ? *options.intrinsic_width / *options.intrinsic_height
                        : has_natural_ratio ? *options.intrinsic_ratio
                                            : attribute_ratio.value_or(1.0f);
    if (has_ratio) {
        if (width_specified && !height_specified) {
            content_height = content_width / ratio;
        } else if (!width_specified && height_specified) {
            content_width = content_height * ratio;
        } else if (!width_specified && !height_specified && has_natural_ratio && !has_pixel_ratio) {
            // A shape and no size: fill the containing block as a block would
            // (see `SizeOptions::intrinsic_ratio`). The height follows below,
            // after the width's own min/max.
            if (has_definite_percentage_basis(w_basis)) {
                const float margins = style ? (style->margin_left_auto ? 0.0f : style->margin.left) +
                                                  (style->margin_right_auto ? 0.0f : style->margin.right)
                                            : 0.0f;
                content_width = std::max(0.0f, *w_basis - insets.left - insets.right - margins);
            }
            content_height = content_width / ratio;
        }
    }

    float total_width = content_width + insets.left + insets.right;
    float total_height = content_height + insets.top + insets.bottom;

    if (style && style->box_sizing == Css::ComputedStyle::BoxSizing::BorderBox) {
        if (style->width.has_value()) {
            total_width = Metrics::resolve_border_box_width(style, resolve_length(*style->width, w_basis), insets);
            content_width = Metrics::content_width(total_width, insets);
        }
        if (style->height.has_value() && !height_percentage_is_auto) {
            total_height = Metrics::resolve_border_box_height(style, resolve_length(*style->height, h_basis), insets);
            content_height = std::max(0.0f, total_height - insets.top - insets.bottom);
        }
    }

    // CSS 2.1 §10.4, and the ORDER is the rule rather than an implementation
    // detail: the maximum clamps the tentative size, then the minimum clamps
    // THAT result, so the minimum wins a conflict. This ran min-then-max and
    // handed the conflict to max: `min-width: 200px; max-width: 100px` returned
    // 100 where the spec says 200 (T-LAYOUT-REPLACED-MINMAX-1a). Identical to
    // the half of T-LAYOUT-EXPLICIT-WIDTH-CLAMP-1 fixed in `compute_box_metrics`,
    // in the one path that fix did not reach — see the same comment there.
    const auto clamp_total_width = [&](float value) {
        const auto max = resolve_constraint(style ? style->max_width : std::optional<LV>{}, w_basis);
        if (max.has_value()) {
            value = std::min(value, Metrics::resolve_border_box_width(style, *max, insets));
        }
        const auto min = resolve_constraint(style ? style->min_width : std::optional<LV>{}, w_basis);
        if (min.has_value()) {
            value = std::max(value, Metrics::resolve_border_box_width(style, *min, insets));
        }
        return value;
    };
    const auto clamp_total_height = [&](float value) {
        const auto max = resolve_constraint(style ? style->max_height : std::optional<LV>{}, h_basis);
        if (max.has_value()) {
            value = std::min(value, Metrics::resolve_border_box_height(style, *max, insets));
        }
        const auto min = resolve_constraint(style ? style->min_height : std::optional<LV>{}, h_basis);
        if (min.has_value()) {
            value = std::max(value, Metrics::resolve_border_box_height(style, *min, insets));
        }
        return value;
    };

    total_width = clamp_total_width(total_width);
    total_height = clamp_total_height(total_height);

    // Re-derive the auto axis AFTER box-sizing/min-max: clamping one axis (the
    // ubiquitous `img { max-width:100% }`) must pull the other along the intrinsic
    // ratio, or a 1000x500 image in a 300px container renders 300x500 instead of
    // 300x150 (CSS2 §10.4). Only an axis the author did not specify follows, and
    // the derived value re-applies that axis's own min/max once; the doubly-
    // constrained corner cases of the spec's resolution table are out of MVP scope.
    if (has_ratio) {
        if (!height_specified) {
            const float final_content_width = Metrics::content_width(total_width, insets);
            total_height = clamp_total_height(final_content_width / ratio + insets.top + insets.bottom);
        } else if (!width_specified) {
            const float final_content_height = std::max(0.0f, total_height - insets.top - insets.bottom);
            total_width = clamp_total_width(final_content_height * ratio + insets.left + insets.right);
        }
    }

    return {total_width, total_height};
}

}  // namespace Hummingbird::Layout::ReplacedElementUtils
