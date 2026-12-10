#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include "style/compute/Stylesheet.h"

namespace Hummingbird::Css::StyleValueUtils {

// What a relative length resolves against besides the element's own font size:
// the root element's font size (`rem`) and the viewport (`vw`, `vh`, `vmin`,
// `vmax`). The cascade builds one per element.
struct LengthBasis {
    float root_font_size = 16.0f;
    // The zero default means "no viewport known" (tests, headless callers that
    // pass none): a viewport unit then resolves to 0, as a media query with a
    // min-* condition fails.
    MediaContext viewport;
    // Set whenever a viewport unit is resolved, so the caller learns that this
    // style depends on the viewport's size and a resize must restyle. Null when
    // nobody is asking.
    bool* viewport_used = nullptr;
};

struct LengthResolutionContext {
    float font_size = 16.0f;
    LengthBasis basis;
};

// THE place a CSS length becomes px (T-CSS-LENGTH-RESOLVER-1): px, em, rem,
// the viewport units and the physical units. A percentage needs a box to resolve against and is not
// resolved here; nor is an unknown unit. Both answer nullopt.
std::optional<float> length_to_px(float value, Unit unit, const LengthResolutionContext& context);
inline std::optional<float> length_to_px(const Length& length, const LengthResolutionContext& context) {
    return length_to_px(length.value, length.unit, context);
}

// Whether `length_to_px` resolves this unit: every length unit but `%`.
bool is_resolvable_length_unit(Unit unit);

// A calc() value's px part with its relative terms resolved; its percentage
// part is left to whoever owns the reference box.
float calc_px(const Value::Calc& calc, const LengthResolutionContext& context);

float value_to_length(const Value& value, float fallback, const LengthResolutionContext& context);

// A length written as text ("12px", "1.5rem", "100vw", "50%"), for the value
// grammars that keep their source text. Percentages come back as the bare
// number; anything that is not a number followed by a known unit is nullopt.
std::optional<float> parse_length_token(std::string_view token, const LengthResolutionContext& context);
std::optional<float> parse_length_or_number(std::string_view token, const LengthResolutionContext& context);

// The unit a unit name spells (`px`, `vw`, `%`, ...), case-insensitively, and
// the canonical name of a unit (empty for `Unknown`). One table serves both.
std::optional<Unit> parse_unit_token(std::string_view token);
std::string_view unit_name(Unit unit);

std::vector<std::string_view> split_tokens(std::string_view text);

}  // namespace Hummingbird::Css::StyleValueUtils
