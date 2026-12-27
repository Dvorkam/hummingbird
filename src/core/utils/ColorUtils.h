#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "core/GraphicsTypes.h"
#include "core/utils/StringUtils.h"

namespace Hummingbird::Core::Utils {

// The digits of a CSS hex colour, without the `#`: `rgb`, `rgba`, `rrggbb` or
// `rrggbbaa` (CSS Color 4 §5.2). In the short forms each digit is doubled, the
// alpha digit included: `#0008` is `#00000088`.
//
// The four- and eight-digit forms were not colours here, so a value such as
// `#0000001a` (a 10% black) stayed an identifier and its declaration set
// nothing (T-CSS-HEX-ALPHA-1).
inline std::optional<Color> parse_hex_color(std::string_view hex) {
    auto hex_value = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    const bool short_form = hex.size() == 3 || hex.size() == 4;
    if (!short_form && hex.size() != 6 && hex.size() != 8) {
        return std::nullopt;
    }
    unsigned char channels[4] = {0, 0, 0, 255};
    const size_t digits_per_channel = short_form ? 1 : 2;
    for (size_t i = 0; i < hex.size(); ++i) {
        const int digit = hex_value(hex[i]);
        if (digit < 0) {
            return std::nullopt;
        }
        unsigned char& channel = channels[i / digits_per_channel];
        if (short_form) {
            channel = static_cast<unsigned char>(digit * 17);
        } else if (i % 2 == 0) {
            channel = static_cast<unsigned char>(digit << 4);
        } else {
            channel = static_cast<unsigned char>(channel + digit);
        }
    }
    return Color{channels[0], channels[1], channels[2], channels[3]};
}

// The engine's ONE named-colour table.
//
// There were two: this list, and a private four-entry copy in `CssParser.cpp`
// that author stylesheets went through. They disagreed — `green` was here and
// not there, so `color: green` computed to black — and neither knew
// `transparent`, so `border: 1px solid transparent` left `border_color` at its
// default opaque black and painted a black outline around every element using
// the reserve-space-for-a-hover-border idiom (T-CSS-TRANSPARENT-KEYWORD-1).
//
// Kept separate from `parse_html_color` rather than merged into it, because the
// two questions are different: this one takes an IDENTIFIER, and the other also
// accepts bare hex. Asking the hex parser about an identifier is not harmless —
// `dad` and `beaded` are made entirely of hex digits, so a stylesheet keyword
// would silently become a colour.
//
// The table is CSS Color 4 §6.1, all 148 names. It used to hold five, so
// `color: gray` stayed an identifier, set nothing, and novinky.cz's breadcrumb
// (`.f_hJ{color:gray}`) painted in the link colour it inherited
// (T-CSS-NAMED-COLORS-1). Sorted by name, which `parse_named_color` relies on
// and the `static_assert` below checks.
struct NamedColor {
    std::string_view name;
    unsigned int rgb;  // 0xRRGGBB
};

inline constexpr std::array<NamedColor, 148> kNamedColors = {{
    {"aliceblue", 0xF0F8FF},
    {"antiquewhite", 0xFAEBD7},
    {"aqua", 0x00FFFF},
    {"aquamarine", 0x7FFFD4},
    {"azure", 0xF0FFFF},
    {"beige", 0xF5F5DC},
    {"bisque", 0xFFE4C4},
    {"black", 0x000000},
    {"blanchedalmond", 0xFFEBCD},
    {"blue", 0x0000FF},
    {"blueviolet", 0x8A2BE2},
    {"brown", 0xA52A2A},
    {"burlywood", 0xDEB887},
    {"cadetblue", 0x5F9EA0},
    {"chartreuse", 0x7FFF00},
    {"chocolate", 0xD2691E},
    {"coral", 0xFF7F50},
    {"cornflowerblue", 0x6495ED},
    {"cornsilk", 0xFFF8DC},
    {"crimson", 0xDC143C},
    {"cyan", 0x00FFFF},
    {"darkblue", 0x00008B},
    {"darkcyan", 0x008B8B},
    {"darkgoldenrod", 0xB8860B},
    {"darkgray", 0xA9A9A9},
    {"darkgreen", 0x006400},
    {"darkgrey", 0xA9A9A9},
    {"darkkhaki", 0xBDB76B},
    {"darkmagenta", 0x8B008B},
    {"darkolivegreen", 0x556B2F},
    {"darkorange", 0xFF8C00},
    {"darkorchid", 0x9932CC},
    {"darkred", 0x8B0000},
    {"darksalmon", 0xE9967A},
    {"darkseagreen", 0x8FBC8F},
    {"darkslateblue", 0x483D8B},
    {"darkslategray", 0x2F4F4F},
    {"darkslategrey", 0x2F4F4F},
    {"darkturquoise", 0x00CED1},
    {"darkviolet", 0x9400D3},
    {"deeppink", 0xFF1493},
    {"deepskyblue", 0x00BFFF},
    {"dimgray", 0x696969},
    {"dimgrey", 0x696969},
    {"dodgerblue", 0x1E90FF},
    {"firebrick", 0xB22222},
    {"floralwhite", 0xFFFAF0},
    {"forestgreen", 0x228B22},
    {"fuchsia", 0xFF00FF},
    {"gainsboro", 0xDCDCDC},
    {"ghostwhite", 0xF8F8FF},
    {"gold", 0xFFD700},
    {"goldenrod", 0xDAA520},
    {"gray", 0x808080},
    {"green", 0x008000},
    {"greenyellow", 0xADFF2F},
    {"grey", 0x808080},
    {"honeydew", 0xF0FFF0},
    {"hotpink", 0xFF69B4},
    {"indianred", 0xCD5C5C},
    {"indigo", 0x4B0082},
    {"ivory", 0xFFFFF0},
    {"khaki", 0xF0E68C},
    {"lavender", 0xE6E6FA},
    {"lavenderblush", 0xFFF0F5},
    {"lawngreen", 0x7CFC00},
    {"lemonchiffon", 0xFFFACD},
    {"lightblue", 0xADD8E6},
    {"lightcoral", 0xF08080},
    {"lightcyan", 0xE0FFFF},
    {"lightgoldenrodyellow", 0xFAFAD2},
    {"lightgray", 0xD3D3D3},
    {"lightgreen", 0x90EE90},
    {"lightgrey", 0xD3D3D3},
    {"lightpink", 0xFFB6C1},
    {"lightsalmon", 0xFFA07A},
    {"lightseagreen", 0x20B2AA},
    {"lightskyblue", 0x87CEFA},
    {"lightslategray", 0x778899},
    {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xB0C4DE},
    {"lightyellow", 0xFFFFE0},
    {"lime", 0x00FF00},
    {"limegreen", 0x32CD32},
    {"linen", 0xFAF0E6},
    {"magenta", 0xFF00FF},
    {"maroon", 0x800000},
    {"mediumaquamarine", 0x66CDAA},
    {"mediumblue", 0x0000CD},
    {"mediumorchid", 0xBA55D3},
    {"mediumpurple", 0x9370DB},
    {"mediumseagreen", 0x3CB371},
    {"mediumslateblue", 0x7B68EE},
    {"mediumspringgreen", 0x00FA9A},
    {"mediumturquoise", 0x48D1CC},
    {"mediumvioletred", 0xC71585},
    {"midnightblue", 0x191970},
    {"mintcream", 0xF5FFFA},
    {"mistyrose", 0xFFE4E1},
    {"moccasin", 0xFFE4B5},
    {"navajowhite", 0xFFDEAD},
    {"navy", 0x000080},
    {"oldlace", 0xFDF5E6},
    {"olive", 0x808000},
    {"olivedrab", 0x6B8E23},
    {"orange", 0xFFA500},
    {"orangered", 0xFF4500},
    {"orchid", 0xDA70D6},
    {"palegoldenrod", 0xEEE8AA},
    {"palegreen", 0x98FB98},
    {"paleturquoise", 0xAFEEEE},
    {"palevioletred", 0xDB7093},
    {"papayawhip", 0xFFEFD5},
    {"peachpuff", 0xFFDAB9},
    {"peru", 0xCD853F},
    {"pink", 0xFFC0CB},
    {"plum", 0xDDA0DD},
    {"powderblue", 0xB0E0E6},
    {"purple", 0x800080},
    {"rebeccapurple", 0x663399},
    {"red", 0xFF0000},
    {"rosybrown", 0xBC8F8F},
    {"royalblue", 0x4169E1},
    {"saddlebrown", 0x8B4513},
    {"salmon", 0xFA8072},
    {"sandybrown", 0xF4A460},
    {"seagreen", 0x2E8B57},
    {"seashell", 0xFFF5EE},
    {"sienna", 0xA0522D},
    {"silver", 0xC0C0C0},
    {"skyblue", 0x87CEEB},
    {"slateblue", 0x6A5ACD},
    {"slategray", 0x708090},
    {"slategrey", 0x708090},
    {"snow", 0xFFFAFA},
    {"springgreen", 0x00FF7F},
    {"steelblue", 0x4682B4},
    {"tan", 0xD2B48C},
    {"teal", 0x008080},
    {"thistle", 0xD8BFD8},
    {"tomato", 0xFF6347},
    {"turquoise", 0x40E0D0},
    {"violet", 0xEE82EE},
    {"wheat", 0xF5DEB3},
    {"white", 0xFFFFFF},
    {"whitesmoke", 0xF5F5F5},
    {"yellow", 0xFFFF00},
    {"yellowgreen", 0x9ACD32},
}};

static_assert(std::is_sorted(kNamedColors.begin(), kNamedColors.end(),
                             [](const NamedColor& a, const NamedColor& b) { return a.name < b.name; }),
              "kNamedColors is searched by name and must stay sorted");

// A CSS named colour or `transparent`, ASCII case-insensitively (`Gray`,
// `REBECCAPURPLE`). `currentcolor` is NOT here: it is a keyword that resolves
// against the element's `color`, not a colour, so the caller that can resolve
// it has to recognise it.
inline std::optional<Color> parse_named_color(std::string_view name) {
    const std::string lowered = to_lower(trim_ascii_whitespace(name));
    // Alpha 0. Every fill path blends, so this paints nothing on its own while
    // still occupying its box — which is the whole point of the keyword.
    if (lowered == "transparent") return Color{0, 0, 0, 0};
    const auto found = std::lower_bound(kNamedColors.begin(), kNamedColors.end(), std::string_view(lowered),
                                        [](const NamedColor& entry, std::string_view key) { return entry.name < key; });
    if (found == kNamedColors.end() || found->name != lowered) {
        return std::nullopt;
    }
    return Color{static_cast<unsigned char>((found->rgb >> 16) & 0xFF),
                 static_cast<unsigned char>((found->rgb >> 8) & 0xFF), static_cast<unsigned char>(found->rgb & 0xFF),
                 255};
}

// A colour as HTML presentational attributes spell it (`bgcolor`, `<font
// color>`): `#rrggbb` or `#rgb`, the same without the `#`, or a name. The
// four- and eight-digit forms are CSS only, so they are not colours here.
inline std::optional<Color> parse_html_color(std::string_view value) {
    std::string_view trimmed = trim_ascii_whitespace(value);
    if (trimmed.empty()) {
        return std::nullopt;
    }
    if (trimmed.front() == '#') {
        trimmed.remove_prefix(1);
    }

    if (trimmed.size() == 3 || trimmed.size() == 6) {
        if (auto parsed = parse_hex_color(trimmed)) {
            return parsed;
        }
    }

    return parse_named_color(trimmed);
}

inline std::string color_to_hex(Color color) {
    auto hex_digit = [](int v) { return static_cast<char>(v < 10 ? '0' + v : 'a' + (v - 10)); };
    std::string out;
    out.reserve(7);
    out.push_back('#');
    out.push_back(hex_digit((color.r >> 4) & 0xF));
    out.push_back(hex_digit(color.r & 0xF));
    out.push_back(hex_digit((color.g >> 4) & 0xF));
    out.push_back(hex_digit(color.g & 0xF));
    out.push_back(hex_digit((color.b >> 4) & 0xF));
    out.push_back(hex_digit(color.b & 0xF));
    return out;
}

}  // namespace Hummingbird::Core::Utils
