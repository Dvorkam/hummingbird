#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "core/utils/UnicodeCase.h"
#include "core/utils/Utf8Utils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout::TextLayoutUtils {

// Collapse runs of whitespace to a single space; convert newlines/tabs to spaces.
inline std::string collapse_whitespace(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool in_space = false;
    for (char c : text) {
        bool is_space = c == ' ' || c == '\n' || c == '\r' || c == '\t';
        if (is_space) {
            if (!in_space) {
                out.push_back(' ');
            }
            in_space = true;
        } else {
            out.push_back(c);
            in_space = false;
        }
    }
    return out;
}

inline std::vector<std::string> tokenize_text(std::string_view text) {
    std::vector<std::string> tokens;
    std::string current;
    for (char c : text) {
        if (c == ' ') {
            if (!current.empty()) {
                tokens.push_back(current);
                current.clear();
            }
            tokens.emplace_back(" ");
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) {
        tokens.push_back(current);
    }
    if (tokens.empty()) {
        tokens.emplace_back(" ");
    }
    return tokens;
}

// Does `cp` belong INSIDE a word, for `text-transform: capitalize`?
//
// CSS Text 3 §2.1 leaves the word boundary to the UA. The target is what
// Chrome does NOW (checked against Chrome 157 in the S035 review), which is
// close to UAX #29 but not the same: it ends a word at `.` and `:` ("E.G.",
// "Hello.World", "X:Y") and keeps `_` inside one ("Foo_bar"). This engine has
// no Unicode property table, so the rule is block-based:
//   * ASCII letters, ASCII digits and `_` are word characters (digits: "3d"
//     is one word, so its `d` stays lowercase);
//   * every other non-ASCII code point is a word character EXCEPT the blocks
//     that are punctuation, symbols or spaces (Latin-1 punctuation, General
//     Punctuation, Supplemental Punctuation, CJK symbols), so uncased letters
//     and combining marks continue a word rather than start a new one;
//   * ASCII punctuation, symbols and whitespace separate words.
// The byte-level version this replaces treated every UTF-8 byte of "ě" as a
// separator, so "neděle" came out "NeděLe".
inline bool is_word_character(char32_t cp) {
    if (cp < 0x80) {
        return (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp == '_';
    }
    if (cp <= 0xBF) {
        // Latin-1 punctuation and symbols, NBSP included; ª µ º are letters.
        return cp == 0xAA || cp == 0xB5 || cp == 0xBA;
    }
    if (cp == 0xD7 || cp == 0xF7) {
        return false;  // × and ÷
    }
    if ((cp >= 0x2000 && cp <= 0x206F) || (cp >= 0x2E00 && cp <= 0x2E7F) || (cp >= 0x3000 && cp <= 0x303F)) {
        return false;
    }
    return true;
}

// An apostrophe (straight or U+2019) or a middle dot BETWEEN two word
// characters does not end the word: "don't" is one word, so it is not "Don'T",
// and "a·b" stays "A·b", as in Chrome. Before a non-word character, or at a
// word's start, it separates. `.` and `:` are deliberately NOT here: UAX #29
// would join them, Chrome does not.
inline bool joins_word_characters(char32_t cp) {
    return cp == '\'' || cp == 0x2019 || cp == 0x00B7;
}

// `text-transform: capitalize`: the first code point of each word is mapped to
// TITLECASE and every other character is left exactly as it was. Never
// lowercases: "iPhone" becomes "IPhone", not "Iphone" (CSS Text 3 §2.1: the
// first letter goes to titlecase "if lowercase", "other characters are
// unaffected").
//
// The word state starts fresh for every call, so a word split across two text
// nodes (`<b>wor</b>ld`) has its second half capitalized too; this function
// does not see the text before it.
inline std::string capitalize_utf8(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool in_word = false;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto decoded = Core::Utils::decode_utf8(text, pos);
        bool word_char = decoded.valid && is_word_character(decoded.code_point);
        if (!word_char && in_word && decoded.valid && joins_word_characters(decoded.code_point)) {
            const auto next = Core::Utils::decode_utf8(text, pos + decoded.length);
            word_char = next.valid && is_word_character(next.code_point);
        }
        if (word_char && !in_word) {
            pos += Core::Utils::append_case_mapped(out, text, pos, Core::Utils::CaseMapping::Title);
        } else {
            out.append(text.substr(pos, decoded.length));
            pos += decoded.length;
        }
        in_word = word_char;
    }
    return out;
}

// The text a box DRAWS: whitespace processed, then `text-transform` applied.
//
// The result may be longer or shorter than the source, by whitespace collapse
// already and now by case mapping too ("ß" uppercases to "SS", "ﬁ" to "FI").
// Nothing maps an offset in it back to the DOM text: lines, inline runs and
// fragments are all cut from this string, and selection and caret offsets
// exist only for form-control values, which are not transformed.
inline std::string build_rendered_text(std::string_view text, const Css::ComputedStyle* style) {
    std::string rendered;
    if (style && style->whitespace == Css::ComputedStyle::WhiteSpace::Preserve) {
        rendered = std::string(text);
    } else {
        rendered = collapse_whitespace(text);
    }

    if (!style) {
        return rendered;
    }

    // Full Unicode case mapping (CSS Text 3 §2.1), not a byte at a time:
    // `std::toupper` left "svět" as "SVěT" and "magazín" as "MAGAZíN".
    switch (style->text_transform) {
        case Css::ComputedStyle::TextTransform::Uppercase:
            return Core::Utils::to_upper_utf8(rendered);
        case Css::ComputedStyle::TextTransform::Lowercase:
            return Core::Utils::to_lower_utf8(rendered);
        case Css::ComputedStyle::TextTransform::Capitalize:
            return capitalize_utf8(rendered);
        case Css::ComputedStyle::TextTransform::None:
            break;
    }

    return rendered;
}

}  // namespace Hummingbird::Layout::TextLayoutUtils
