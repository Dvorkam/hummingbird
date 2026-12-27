#include "style/parser/StylesheetUrls.h"

#include <cstddef>

#include "core/utils/StringUtils.h"
#include "core/utils/Url.h"
#include "style/parser/CssTokenizer.h"

namespace Hummingbird::Css {

namespace {
bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool continues_name(char c) {
    return is_letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '\\' ||
           static_cast<unsigned char>(c) >= 0x80;
}

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::size_t after_spaces(std::string_view css, std::size_t at) {
    while (at < css.size() && is_space(css[at])) ++at;
    return at;
}

// Behind the string that begins at `at`. One that is not closed ends with its line.
std::size_t after_string(std::string_view css, std::size_t at) {
    const char quote = css[at++];
    while (at < css.size() && css[at] != '\n') {
        if (css[at] == quote) return at + 1;
        at += css[at] == '\\' ? 2 : 1;
    }
    return at < css.size() ? at : css.size();
}

// Where what is between the parentheses begins, if a `url(` is at `at`; else 0.
std::size_t url_contents(std::string_view css, std::size_t at) {
    if (at > 0 && continues_name(css[at - 1])) return 0;
    if (css.size() - at < 4 || !Core::Utils::equals_ignore_case(css.substr(at, 3), "url")) return 0;
    const std::size_t open = after_spaces(css, at + 3);
    return open < css.size() && css[open] == '(' ? after_spaces(css, open + 1) : 0;
}

bool has_scheme(std::string_view url) {
    if (url.empty() || !is_letter(url.front())) return false;
    const std::size_t end = url.find_first_of(":/?#");
    return end != std::string_view::npos && url[end] == ':';
}

// `source` is one whole `url(...)`.
std::string absolute(std::string_view source, std::string_view sheet_url) {
    const TokenStream stream = Tokenizer(source).tokenize();
    if (!stream.tokens.empty() && stream.tokens.front().type == TokenType::Url) {
        const std::string_view url = stream.tokens.front().lexeme;
        if (!url.empty() && url.front() != '#' && !has_scheme(url)) {
            const std::string resolved = Core::resolve_url(sheet_url, url);
            std::string out;
            if (!resolved.empty()) append_source_text(out, {TokenType::Url, resolved});
            if (!out.empty()) return out;
        }
    }
    return std::string(source);
}
}  // namespace

std::string with_absolute_urls(std::string css, std::string_view sheet_url) {
    if (!Core::is_fetchable_web_url(sheet_url)) return css;
    const std::string_view text = css;
    std::string out;
    std::size_t copied = 0;
    std::size_t at = 0;
    while ((at = text.find_first_of("uU/\"'\\", at)) != std::string_view::npos) {
        const char c = text[at];
        if (c == '"' || c == '\'') {
            at = after_string(text, at);
        } else if (c == '\\') {
            at += 2;
        } else if (c == '/') {
            if (text.substr(at, 2) != "/*") {
                ++at;
                continue;
            }
            const std::size_t end = text.find("*/", at + 2);
            if (end == std::string_view::npos) break;
            at = end + 2;
        } else if (const std::size_t contents = url_contents(text, at); contents == 0 || contents >= text.size()) {
            ++at;
        } else {
            const bool quoted = text[contents] == '"' || text[contents] == '\'';
            const std::size_t close = text.find(')', quoted ? after_string(text, contents) : contents);
            if (close == std::string_view::npos) break;
            const std::string_view source = text.substr(at, close + 1 - at);
            // Most of the bytes of some sheets are in their data: URLs.
            if (!has_scheme(text.substr(contents + (quoted ? 1 : 0), 32))) {
                out.append(text.substr(copied, at - copied));
                out += absolute(source, sheet_url);
                copied = close + 1;
            }
            at = close + 1;
        }
    }
    if (copied == 0) return css;
    out.append(text.substr(copied));
    return out;
}

}  // namespace Hummingbird::Css
