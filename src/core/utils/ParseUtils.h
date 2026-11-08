#pragma once

#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#include "core/utils/StringUtils.h"

namespace Hummingbird::Core::Utils {

enum class NumberParseMode {
    Strict,
    AllowTrailing,
};

// Length of the longest prefix of `text` that is a plain decimal number:
// sign? digits* ('.' digits*)? (('e'|'E') sign? digits+)?, with at least one
// mantissa digit. Zero when there is none.
//
// This is the grammar every caller means (HTML dimension attributes, CSS
// numbers). `strtof` accepts more -- `inf`, `infinity`, `nan` and hex floats
// such as `0x1p4` -- and handing it the raw text let `<td width="nan">` and
// `width="infinity"` reach layout as non-finite lengths, and `width="0x40"`
// parse as 64 where a browser reads 0.
inline size_t decimal_number_prefix_length(std::string_view text) {
    const auto is_digit = [&](size_t at) {
        return at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])) != 0;
    };
    size_t i = 0;
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
        ++i;
    }
    size_t digits = 0;
    while (is_digit(i)) {
        ++i;
        ++digits;
    }
    if (i < text.size() && text[i] == '.') {
        size_t fraction_end = i + 1;
        while (is_digit(fraction_end)) {
            ++fraction_end;
            ++digits;
        }
        i = fraction_end;
    }
    if (digits == 0) {
        return 0;
    }
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        size_t exponent = i + 1;
        if (exponent < text.size() && (text[exponent] == '+' || text[exponent] == '-')) {
            ++exponent;
        }
        if (is_digit(exponent)) {
            while (is_digit(exponent)) {
                ++exponent;
            }
            i = exponent;
        }
    }
    return i;
}

// Parses a decimal number (see decimal_number_prefix_length). `Strict` wants
// the whole trimmed input to be the number; `AllowTrailing` takes the number
// at its start and ignores the rest. Never returns a non-finite value: a
// magnitude past float's range is not a usable length, so it is a failure
// rather than an infinity.
inline std::optional<float> parse_float(std::string_view input, NumberParseMode mode = NumberParseMode::Strict) {
    const std::string_view trimmed = trim_ascii_whitespace(input);
    const size_t length = decimal_number_prefix_length(trimmed);
    if (length == 0) {
        return std::nullopt;
    }
    if (mode == NumberParseMode::Strict && length != trimmed.size()) {
        return std::nullopt;
    }

    const std::string number(trimmed.substr(0, length));
    const float parsed = std::strtof(number.c_str(), nullptr);
    if (!std::isfinite(parsed)) {
        return std::nullopt;
    }
    return parsed;
}

inline std::optional<long> parse_long(std::string_view input, NumberParseMode mode = NumberParseMode::Strict) {
    std::string_view trimmed = trim_ascii_whitespace(input);
    if (trimmed.empty()) {
        return std::nullopt;
    }

    std::string temp(trimmed);
    char* end = nullptr;
    long parsed = std::strtol(temp.c_str(), &end, 10);
    if (end == temp.c_str()) {
        return std::nullopt;
    }
    if (mode == NumberParseMode::Strict) {
        while (end && *end != '\0' && std::isspace(static_cast<unsigned char>(*end))) {
            ++end;
        }
        if (end && *end != '\0') {
            return std::nullopt;
        }
    }
    return parsed;
}

}  // namespace Hummingbird::Core::Utils
