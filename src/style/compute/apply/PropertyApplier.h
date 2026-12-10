#pragma once

#include "style/compute/StyleDefaults.h"
#include "style/compute/StyleValueUtils.h"
#include "style/compute/Stylesheet.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird {
namespace DOM {
class Element;
}  // namespace DOM
}  // namespace Hummingbird

namespace Hummingbird::Css::Apply {

struct Context {
    float parent_font_size = 0.0f;
    // `rem` and the viewport units resolve against this (see `LengthBasis`).
    StyleValueUtils::LengthBasis basis;
    const ComputedStyle* parent_style = nullptr;
    bool* display_set = nullptr;
    // DIAGNOSTICS ONLY — never read to decide a computed value. A declaration's
    // meaning cannot depend on which element it lands on, and an applier that
    // reached for this would be reintroducing exactly the tag-specific special
    // cases the cascade exists to replace.
    //
    // It is here because a warning that names a value but not the element is
    // half a diagnostic: "unsupported display value: inline-flex" was true,
    // deduplicated, and still left the question of WHICH box had it — which
    // cost another browsing round on the seznam.cz investigation.
    const DOM::Element* element = nullptr;
};

// The resolution context for a length on `style`: its own font size for `em`,
// the context's basis for the rest. One spelling for every applier.
inline StyleValueUtils::LengthResolutionContext length_context(const ComputedStyle& style, const Context& context) {
    return {style.font_size, context.basis};
}

void apply_property(Property property, const Value& value, ComputedStyle& style,
                    StyleDefaults::StyleOverrides& overrides, Context& context);

}  // namespace Hummingbird::Css::Apply
