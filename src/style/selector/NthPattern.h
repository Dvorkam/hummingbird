#pragma once

#include <optional>
#include <string_view>

namespace Hummingbird::Css {

// The `An+B` microsyntax that parameterizes `:nth-child()` and friends
// (css-syntax-3 §9). `a` is the step, `b` the offset, both counted in elements
// and 1-based: `2n+1` is {2, 1} and selects the 1st, 3rd, 5th ... element.
//
// Kept as its own type, away from the CSS parser, because the grammar is
// deceptively fiddly — `odd`, `-n+3`, `0n+1` and `n-1` are all legal and all
// mean different things — and because it is worth testing directly rather than
// only through a stylesheet.
struct NthPattern {
    int a = 0;
    int b = 0;

    // `index` is 1-based, the way CSS counts children.
    //
    // With a step of zero the pattern names one index and nothing else, so
    // `:nth-child(3)` is exactly `{0, 3}`. Otherwise an index matches when it
    // sits on the arithmetic progression b, b+a, b+2a, ... for a NON-NEGATIVE
    // multiplier: that is the whole reason `-n+3` means "the first three" and
    // not "every element at or below 3 forever in both directions".
    bool matches(int index) const {
        if (a == 0) {
            return index == b;
        }
        const int offset = index - b;
        if (offset % a != 0) {
            return false;
        }
        return offset / a >= 0;
    }
};

// Parses one An+B argument. Returns nullopt when the text is not a valid
// pattern, which makes the whole selector invalid rather than approximately
// right — the same contract story 10.5.1 established for unknown selectors.
std::optional<NthPattern> parse_an_plus_b(std::string_view text);

}  // namespace Hummingbird::Css
