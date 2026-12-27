#pragma once

#include <stdint.h>

#include <algorithm>
#include <cstddef>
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

// One code point read from UTF-8 text.
struct Utf8Decoded {
    char32_t code_point = 0;  // the decoded value; for an invalid byte, the byte itself
    std::size_t length = 0;   // bytes consumed: 1-4 when valid, always 1 when invalid, 0 at the end
    bool valid = false;
};

// Decodes the code point that starts at `text[pos]`.
//
// Strict UTF-8 (RFC 3629): overlong forms, surrogate halves, values past
// U+10FFFF, stray continuation bytes and truncated sequences are all INVALID,
// and an invalid result always has length 1. A caller that copies
// `text.substr(pos, length)` for an invalid result therefore reproduces the
// input byte for byte and resynchronises on the next byte, which is what a
// text transform needs: bad bytes pass through, nothing is dropped and nothing
// is replaced behind the caller's back.
inline Utf8Decoded decode_utf8(std::string_view text, std::size_t pos) {
    if (pos >= text.size()) return {0, 0, false};
    const auto byte_at = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char lead = byte_at(pos);
    if (lead < 0x80) return {lead, 1, true};

    std::size_t length = 0;
    char32_t value = 0;
    char32_t min_value = 0;
    if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
        value = lead & 0x1F;
        min_value = 0x80;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        value = lead & 0x0F;
        min_value = 0x800;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        value = lead & 0x07;
        min_value = 0x10000;
    } else {
        return {lead, 1, false};  // continuation byte, C0/C1 overlong lead, or F5..FF
    }
    if (text.size() - pos < length) return {lead, 1, false};
    for (std::size_t i = 1; i < length; ++i) {
        const unsigned char next = byte_at(pos + i);
        if ((next & 0xC0) != 0x80) return {lead, 1, false};
        value = (value << 6) | (next & 0x3F);
    }
    if (value < min_value || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        return {lead, 1, false};
    }
    return {value, length, true};
}

}  // namespace Hummingbird::Core::Utils
