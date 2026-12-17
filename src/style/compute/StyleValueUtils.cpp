#include "style/compute/StyleValueUtils.h"

#include <algorithm>
#include <iterator>
#include <string>

#include "core/utils/ParseUtils.h"
#include "core/utils/StringUtils.h"
#include "style/registry/CssValueNames.h"

namespace Hummingbird::Css::StyleValueUtils {

namespace {

struct UnitName {
    std::string_view name;
    Unit unit;
};

// The one table of unit spellings. `parse_unit_token` reads it one way and
// `unit_name` the other (first spelling wins), so the parser and the
// serializer cannot disagree about which units exist.
//
// The small, large and dynamic viewport units (css-values-4 §6.1.2.1) differ
// only where browser UI expands and retracts over the page. A desktop window
// has no such UI, so all three ARE the plain viewport unit here, exactly.
constexpr UnitName kUnitNames[] = {
    {ValueNames::Px, Unit::Px},
    {ValueNames::Em, Unit::Em},
    {ValueNames::Rem, Unit::Rem},
    {ValueNames::Vw, Unit::Vw},
    {ValueNames::Vh, Unit::Vh},
    {ValueNames::Vmin, Unit::Vmin},
    {ValueNames::Vmax, Unit::Vmax},
    {"svw", Unit::Vw},
    {"lvw", Unit::Vw},
    {"dvw", Unit::Vw},
    {"svh", Unit::Vh},
    {"lvh", Unit::Vh},
    {"dvh", Unit::Vh},
    {"svmin", Unit::Vmin},
    {"lvmin", Unit::Vmin},
    {"dvmin", Unit::Vmin},
    {"svmax", Unit::Vmax},
    {"lvmax", Unit::Vmax},
    {"dvmax", Unit::Vmax},
    {"cm", Unit::Cm},
    {"mm", Unit::Mm},
    {"q", Unit::Q},
    {"in", Unit::In},
    {"pt", Unit::Pt},
    {"pc", Unit::Pc},
    {"%", Unit::Percent},
    // Valid CSS units that are not lengths: kept, never resolved to px.
    {"deg", Unit::Other},
    {"grad", Unit::Other},
    {"rad", Unit::Other},
    {"turn", Unit::Other},
    {"s", Unit::Other},
    {"ms", Unit::Other},
    {"hz", Unit::Other},
    {"khz", Unit::Other},
    {"dpi", Unit::Other},
    {"dpcm", Unit::Other},
    {"dppx", Unit::Other},
    {"x", Unit::Other},
    {"fr", Unit::Other},
};

// css-values-4 §6.2: 1in = 2.54cm = 96px.
constexpr float kPxPerInch = 96.0f;
constexpr float kPxPerCm = kPxPerInch / 2.54f;

// 1vw is 1% of the viewport's width (css-values-4 §6.1.2).
std::optional<float> viewport_unit_basis(Unit unit, const MediaContext& viewport) {
    switch (unit) {
        case Unit::Vw:
            return viewport.viewport_width;
        case Unit::Vh:
            return viewport.viewport_height;
        case Unit::Vmin:
            return std::min(viewport.viewport_width, viewport.viewport_height);
        case Unit::Vmax:
            return std::max(viewport.viewport_width, viewport.viewport_height);
        default:
            return std::nullopt;
    }
}

}  // namespace

std::optional<float> length_to_px(float value, Unit unit, const LengthResolutionContext& context) {
    switch (unit) {
        case Unit::Px:
            return value;
        case Unit::Em:
            return value * context.font_size;
        case Unit::Rem:
            return value * context.basis.root_font_size;
        case Unit::Vw:
        case Unit::Vh:
        case Unit::Vmin:
        case Unit::Vmax:
            if (context.basis.viewport_used) {
                *context.basis.viewport_used = true;
            }
            return value / 100.0f * *viewport_unit_basis(unit, context.basis.viewport);
        case Unit::Cm:
            return value * kPxPerCm;
        case Unit::Mm:
            return value * kPxPerCm / 10.0f;
        case Unit::Q:
            return value * kPxPerCm / 40.0f;
        case Unit::In:
            return value * kPxPerInch;
        case Unit::Pt:
            return value * kPxPerInch / 72.0f;
        case Unit::Pc:
            return value * kPxPerInch / 6.0f;
        case Unit::Percent:
        case Unit::Other:
        case Unit::Unknown:
            return std::nullopt;
    }
    return std::nullopt;
}

bool is_resolvable_length_unit(Unit unit) {
    return unit != Unit::Percent && unit != Unit::Other && unit != Unit::Unknown;
}

float calc_px(const Value::Calc& calc, const LengthResolutionContext& context) {
    float px = calc.px;
    for (std::size_t i = 0; i < kUnitCount; ++i) {
        if (calc.relative[i] != 0.0f) {
            px += length_to_px(calc.relative[i], static_cast<Unit>(i), context).value_or(0.0f);
        }
    }
    return px;
}

float value_to_length(const Value& value, float fallback, const LengthResolutionContext& context) {
    // A unitless number is a valid length only for 0, but treat any unitless
    // value as px (lenient, matches apply_optional_length). Without this,
    // `padding: 0` — a unitless Number — returned the fallback (the current
    // value), so it silently failed to override a UA default.
    if (value.type == Value::Type::Number) {
        return value.number;
    }
    if (value.type != Value::Type::Length) {
        return fallback;
    }
    return length_to_px(value.length, context).value_or(fallback);
}

std::optional<float> parse_length_token(std::string_view token, const LengthResolutionContext& context) {
    token = Core::Utils::trim_ascii_whitespace(token);
    // The number is the longest prefix of sign, digits and one dot; the rest
    // must be a unit name. Matching suffixes instead made `rem` depend on being
    // tested before `em`.
    std::size_t split = 0;
    if (split < token.size() && (token[split] == '+' || token[split] == '-')) {
        ++split;
    }
    while (split < token.size() && ((token[split] >= '0' && token[split] <= '9') || token[split] == '.')) {
        ++split;
    }
    if (split == 0 || split == token.size()) {
        return std::nullopt;
    }
    const auto number = Core::Utils::parse_float(token.substr(0, split));
    const auto unit = parse_unit_token(token.substr(split));
    if (!number || !unit) {
        return std::nullopt;
    }
    if (*unit == Unit::Percent) {
        return *number;
    }
    return length_to_px(*number, *unit, context);
}

std::optional<float> parse_length_or_number(std::string_view token, const LengthResolutionContext& context) {
    if (auto length = parse_length_token(token, context)) {
        return *length;
    }
    if (auto value = Core::Utils::parse_float(token)) {
        return *value;
    }
    return std::nullopt;
}

std::optional<Unit> parse_unit_token(std::string_view token) {
    const auto* match = std::find_if(std::begin(kUnitNames), std::end(kUnitNames), [&](const UnitName& entry) {
        return Core::Utils::equals_ignore_case(entry.name, token);
    });
    if (match == std::end(kUnitNames)) {
        return std::nullopt;
    }
    return match->unit;
}

std::string_view unit_name(Unit unit) {
    if (unit == Unit::Other) {
        return {};  // several spellings; the value does not record which
    }
    const auto* match = std::find_if(std::begin(kUnitNames), std::end(kUnitNames),
                                     [&](const UnitName& entry) { return entry.unit == unit; });
    return match == std::end(kUnitNames) ? std::string_view{} : match->name;
}

std::vector<std::string_view> split_tokens(std::string_view text) {
    std::vector<std::string_view> tokens;
    size_t start = 0;
    while (start < text.size()) {
        start = text.find_first_not_of(" \t\r\n", start);
        if (start == std::string_view::npos) {
            break;
        }
        size_t end = text.find_first_of(" \t\r\n", start);
        if (end == std::string_view::npos) {
            tokens.push_back(text.substr(start));
            break;
        }
        tokens.push_back(text.substr(start, end - start));
        start = end;
    }
    return tokens;
}

}  // namespace Hummingbird::Css::StyleValueUtils
