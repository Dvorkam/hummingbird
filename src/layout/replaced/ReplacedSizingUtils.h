#pragma once

#include <optional>

#include "layout/geometry/metrics/ReplacedElementUtils.h"

namespace Hummingbird {
namespace DOM {
class Element;
}  // namespace DOM
namespace Css {
struct ComputedStyle;
}  // namespace Css
}  // namespace Hummingbird

namespace Hummingbird::Layout {
struct LayoutInput;
struct InlineMeasureContext;
}  // namespace Hummingbird::Layout

namespace Hummingbird::Layout::ReplacedSizing {

struct IntrinsicSize {
    float width = 0.0f;
    float height = 0.0f;
    bool has_width = false;
    bool has_height = false;
    // A natural aspect ratio (width / height) the element has WITHOUT natural
    // dimensions: an `<svg>` with a `viewBox` and no `width`/`height`.
    std::optional<float> ratio;
};

// What a replaced element's percentages resolve against in one pass: the
// containing block's content width (for `width`, `min-width`, `max-width`) and
// height, and the basis for percentage padding. Absent means indefinite. The
// block path (`layout_impl`) and the inline path (`measure_inline`) of every
// replaced box ask here, so an image cannot size differently by `display`.
struct PercentBases {
    std::optional<float> width;
    std::optional<float> height;
    std::optional<float> padding;
};

PercentBases percent_bases(const Css::ComputedStyle* style, const LayoutInput& input);
PercentBases percent_bases(const Css::ComputedStyle* style, const InlineMeasureContext& measure);

// `cb_width`/`cb_height` are the containing block's content extents, used to
// resolve percentage dimensions (story 8.5.1). std::nullopt means indefinite: a
// percentage width then falls back to its bare magnitude (see
// `ReplacedElementUtils::resolve_length`).
ReplacedElementUtils::LayoutSize compute_layout_size(const DOM::Element& element, const Css::ComputedStyle* style,
                                                     float default_width, float default_height,
                                                     const IntrinsicSize& intrinsic,
                                                     std::optional<float> cb_width = std::nullopt,
                                                     std::optional<float> cb_height = std::nullopt,
                                                     std::optional<float> padding_basis = std::nullopt);

inline ReplacedElementUtils::LayoutSize compute_layout_size(const DOM::Element& element,
                                                            const Css::ComputedStyle* style, float default_width,
                                                            float default_height, const IntrinsicSize& intrinsic,
                                                            const PercentBases& bases) {
    return compute_layout_size(element, style, default_width, default_height, intrinsic, bases.width, bases.height,
                               bases.padding);
}

}  // namespace Hummingbird::Layout::ReplacedSizing
