#include "style/parser/CssValueUtils.h"

#include "core/utils/ColorUtils.h"
#include "style/compute/StyleValueUtils.h"

namespace Hummingbird::Css {

std::string value_to_text(const Value& value) {
    if (value.type == Value::Type::Identifier) {
        return value.ident;
    }
    if (value.type == Value::Type::Color) {
        return Core::Utils::color_to_hex(value.color);
    }
    if (value.type == Value::Type::Length) {
        // The unit's name from the one unit table: a unit missing here used
        // to serialise as a bare number, which a text-keeping grammar then
        // read back as px (`1vw` became `1`).
        std::string out = std::to_string(value.length.value);
        out += StyleValueUtils::unit_name(value.length.unit);
        return out;
    }
    if (value.type == Value::Type::Number) {
        return std::to_string(value.number);
    }
    if (value.type == Value::Type::Shadow) {
        return "";
    }
    return "";
}

std::string join_value_list(const std::vector<Value>& list) {
    std::string out;
    for (const auto& value : list) {
        // The `/` separator marker (see parse_value_list) is structural, not text.
        if (value.type == Value::Type::Identifier && value.ident == "/") {
            continue;
        }
        std::string piece = value_to_text(value);
        if (piece.empty()) {
            continue;
        }
        if (!out.empty()) {
            out.push_back(' ');
        }
        out += piece;
    }
    return out;
}

}  // namespace Hummingbird::Css
