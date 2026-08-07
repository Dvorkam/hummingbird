#pragma once

#include <stdint.h>

#include <algorithm>
#include <string>
#include <string_view>

namespace Hummingbird::Core::Utils {

inline std::string_view::size_type clamp_caret(std::string_view::size_type caret, std::string_view text) {
    return std::min(caret, text.size());
}

inline std::string_view::size_type prev_codepoint(std::string_view text, std::string_view::size_type caret) {
    caret = clamp_caret(caret, text);
    if (caret == 0) return 0;
    std::string_view::size_type i = caret - 1;
    while (i > 0 && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) {
        --i;
    }
    return i;
}

inline std::string_view::size_type next_codepoint(std::string_view text, std::string_view::size_type caret) {
    caret = clamp_caret(caret, text);
    if (caret >= text.size()) return text.size();
    std::string_view::size_type i = caret + 1;
    while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) {
        ++i;
    }
    return i;
}

// Appends one Unicode code point to `out` as UTF-8.
//
// A code point that cannot be encoded — zero, a surrogate half, or one past the
// Unicode maximum — becomes U+FFFD rather than being dropped or written as
// garbage. Both callers reach this from untrusted input (an HTML numeric entity,
// a CSS hex escape) where all three are reachable, and both specs prescribe
// exactly this substitution. It lived in `HtmlEntityDecoder.cpp` until the CSS
// tokenizer needed the second copy.
inline void append_utf8(std::string& out, uint32_t codepoint) {
    if (codepoint == 0 || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
        out.append("\xEF\xBF\xBD");  // U+FFFD replacement character
        return;
    }
    if (codepoint < 0x80) {
        out.push_back(static_cast<char>(codepoint));
    } else if (codepoint < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

}  // namespace Hummingbird::Core::Utils
