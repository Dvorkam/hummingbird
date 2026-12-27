#include "style/parser/StylesheetUrls.h"

#include <cstddef>

#include "core/utils/Log.h"
#include "core/utils/StringUtils.h"
#include "core/utils/Url.h"
#include "style/parser/CssTokenizer.h"

namespace Hummingbird::Css {

namespace {
// How much longer a sheet may get. Real ones grow by kilobytes; one made of
// `url(a)` and served from a very long address would grow several hundredfold.
constexpr std::size_t kMaxGrowth = 4 * 1024 * 1024;

bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool continues_name(char c) {
    return is_letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '\\' ||
           static_cast<unsigned char>(c) >= 0x80;
}

bool is_newline(char c) {
    return c == '\n' || c == '\r' || c == '\f';
}

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\v' || is_newline(c);
}

bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

std::size_t after_spaces(std::string_view css, std::size_t at) {
    while (at < css.size() && is_space(css[at])) ++at;
    return at;
}

// Behind the escape whose backslash is at `at`. In a string an escaped CR LF is
// one newline, and the whitespace that ends a hex escape belongs to it.
std::size_t after_escape(std::string_view css, std::size_t at) {
    ++at;
    if (css.substr(at, 2) == "\r\n") return at + 2;
    std::size_t digits = 0;
    while (digits < 6 && at + digits < css.size() && is_hex_digit(css[at + digits])) ++digits;
    if (digits == 0) return at + 1;
    at += digits;
    return at < css.size() && is_space(css[at]) ? at + 1 : at;
}

// Behind the string that begins at `at`, ending where the tokenizer ends it: one
// that is not closed ends with its line.
std::size_t after_string(std::string_view css, std::size_t at) {
    const char quote = css[at++];
    while (at < css.size() && !is_newline(css[at])) {
        if (css[at] == quote) return at + 1;
        at = css[at] == '\\' ? after_escape(css, at) : at + 1;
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
    std::size_t end = 1;
    while (end < url.size() && (is_letter(url[end]) || (url[end] >= '0' && url[end] <= '9') || url[end] == '+' ||
                                url[end] == '-' || url[end] == '.')) {
        ++end;
    }
    return end < url.size() && url[end] == ':';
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
            if (at + 1 < text.size() && is_newline(text[at + 1])) {
                ++at;
                continue;
            }
            // An escape is part of a name, and so is what follows: `b\'url(x)` has no URL.
            at = after_escape(text, at);
            while (at < text.size() && text[at] != '\\' && continues_name(text[at])) ++at;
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
            std::size_t close = 0;
            if (quoted) {
                const std::size_t end = after_string(text, contents);
                close = after_spaces(text, end);
                if (close >= text.size() || text[close] != ')') {
                    at = end;  // Not a URL (say, one that is not closed): go on behind the string.
                    continue;
                }
            } else {
                close = text.find(')', contents);
                if (close == std::string_view::npos) break;
            }
            const std::string_view source = text.substr(at, close + 1 - at);
            // Most of the bytes of some sheets are in their data: URLs.
            if (!has_scheme(text.substr(contents, close - contents).substr(quoted ? 1 : 0, 32))) {
                out.append(text.substr(copied, at - copied));
                out += absolute(source, sheet_url);
                copied = close + 1;
                if (out.size() > copied + kMaxGrowth) {
                    HB_LOG_WARN("[css] relative URLs left as they are, the stylesheet would grow by more than "
                                << kMaxGrowth << " bytes: " << sheet_url.substr(0, 200));
                    return css;
                }
            }
            at = close + 1;
        }
    }
    if (copied == 0) return css;
    out.append(text.substr(copied));
    return out;
}

}  // namespace Hummingbird::Css
