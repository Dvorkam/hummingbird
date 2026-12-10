#include "style/parser/CssValueUtils.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#include "core/utils/ColorUtils.h"
#include "core/utils/StringUtils.h"
#include "style/compute/StyleValueUtils.h"
#include "style/parser/CssTokenizer.h"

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

std::string excerpt_for_log(std::string_view text, std::size_t max_bytes) {
    if (text.size() <= max_bytes) {
        return std::string(text);
    }
    // Back up over UTF-8 continuation bytes, so a character is kept whole or
    // not at all.
    std::size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return std::string(text.substr(0, cut)) + "...";
}

ContentValue parse_content_value(std::string_view text) {
    using Content = ComputedStyle::Content;
    Tokenizer tokenizer(text);
    const TokenStream stream = tokenizer.tokenize();

    // The tokenizer has already done the string work: a `String` token's
    // lexeme is its decoded contents, escapes included.
    std::string strings;
    size_t string_count = 0;
    size_t other_count = 0;
    std::string_view keyword;
    bool in_alt_text = false;
    for (const Token& token : stream.tokens) {
        switch (token.type) {
            case TokenType::Whitespace:
            case TokenType::End:
                break;
            case TokenType::String:
                ++string_count;
                if (!in_alt_text) {
                    strings.append(token.lexeme);
                }
                break;
            case TokenType::Slash:
                // Only `<content-list> / <alt>`; a slash with nothing before
                // it is not a content value.
                if (string_count == 0 || in_alt_text) {
                    ++other_count;
                }
                in_alt_text = true;
                break;
            case TokenType::Identifier:
                keyword = token.lexeme;
                ++other_count;
                break;
            default:
                ++other_count;
                break;
        }
    }

    if (string_count > 0 && other_count == 0) {
        if (strings.empty()) {
            return {Content::EmptyString, {}};
        }
        return {Content::String, std::move(strings)};
    }
    if (string_count == 0 && other_count == 1 && !keyword.empty()) {
        const std::string lowered = Core::Utils::to_lower(keyword);
        if (lowered == "none") {
            return {Content::None, {}};
        }
        if (lowered == "normal" || lowered == "initial" || lowered == "unset" || lowered == "inherit") {
            return {Content::Normal, {}};
        }
    }
    return {Content::Unsupported, {}};
}

}  // namespace Hummingbird::Css
