#include "style/selector/NthPattern.h"

#include <cctype>
#include <string>

#include "core/utils/StringUtils.h"

namespace Hummingbird::Css {

namespace {

// A stylesheet is untrusted input, so the digit reader saturates rather than
// overflowing. Anything past a million behaves the same as a million for
// selector purposes — no document has that many siblings — and the alternative
// is signed overflow, which is undefined.
constexpr int kMaxCount = 1000000;

bool read_digits(std::string_view text, size_t& pos, int& out) {
    const size_t start = pos;
    long long value = 0;
    while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) {
        if (value <= kMaxCount) {
            value = value * 10 + (text[pos] - '0');
        }
        ++pos;
    }
    if (pos == start) {
        return false;
    }
    out = static_cast<int>(value > kMaxCount ? kMaxCount : value);
    return true;
}

void skip_spaces(std::string_view text, size_t& pos) {
    while (pos < text.size() && text[pos] == ' ') {
        ++pos;
    }
}

}  // namespace

std::optional<NthPattern> parse_an_plus_b(std::string_view text) {
    const std::string lowered = Core::Utils::to_lower(std::string(Core::Utils::trim_ascii_whitespace(text)));
    if (lowered.empty()) {
        return std::nullopt;
    }
    // The two keyword forms. They are not shorthands the rest of the grammar
    // could produce, so they are matched before it rather than rewritten into it.
    if (lowered == "odd") {
        return NthPattern{2, 1};
    }
    if (lowered == "even") {
        return NthPattern{2, 0};
    }

    const std::string_view input(lowered);
    size_t pos = 0;
    int sign = 1;
    if (input[pos] == '+' || input[pos] == '-') {
        sign = input[pos] == '-' ? -1 : 1;
        ++pos;
    }
    int leading = 0;
    const bool has_leading = read_digits(input, pos, leading);

    // No 'n' means the argument is a bare index: `:nth-child(3)`, a step of zero.
    if (pos >= input.size() || input[pos] != 'n') {
        if (!has_leading || pos != input.size()) {
            return std::nullopt;
        }
        return NthPattern{0, sign * leading};
    }
    ++pos;

    // `n` and `-n` carry an implicit step of 1, which is why the digits are
    // optional here and required above.
    NthPattern pattern{sign * (has_leading ? leading : 1), 0};
    skip_spaces(input, pos);
    if (pos == input.size()) {
        return pattern;
    }

    const char offset_sign = input[pos];
    if (offset_sign != '+' && offset_sign != '-') {
        return std::nullopt;
    }
    ++pos;
    skip_spaces(input, pos);
    int offset = 0;
    if (!read_digits(input, pos, offset) || pos != input.size()) {
        return std::nullopt;
    }
    pattern.b = (offset_sign == '-' ? -1 : 1) * offset;
    return pattern;
}

}  // namespace Hummingbird::Css
