#include "style/selector/NthPattern.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace Hummingbird::Css;

namespace {

NthPattern parsed(std::string_view text) {
    auto pattern = parse_an_plus_b(text);
    EXPECT_TRUE(pattern.has_value()) << "expected `" << text << "` to be a valid An+B argument";
    return pattern.value_or(NthPattern{});
}

// The indices in [1, limit] a pattern selects, which is what a test about
// `:nth-child()` actually cares about — comparing {a, b} pairs would pass for
// two patterns that pick different children.
std::vector<int> selected(const NthPattern& pattern, int limit = 8) {
    std::vector<int> indices;
    for (int index = 1; index <= limit; ++index) {
        if (pattern.matches(index)) {
            indices.push_back(index);
        }
    }
    return indices;
}

}  // namespace

TEST(NthPatternTest, ABareIndexSelectsExactlyThatChild) {
    EXPECT_EQ(selected(parsed("1")), (std::vector<int>{1}));
    EXPECT_EQ(selected(parsed("3")), (std::vector<int>{3}));
    EXPECT_EQ(selected(parsed("+3")), (std::vector<int>{3}));
    // A step of zero written the long way. `0n+1` is `:first-child`, NOT every
    // child — it is in the ticket's edge-case list because reading `a == 0` as
    // "no constraint" is the natural mistake.
    EXPECT_EQ(selected(parsed("0n+1")), (std::vector<int>{1}));
}

TEST(NthPatternTest, AnIndexBelowOneSelectsNothing) {
    // CSS counts children from 1, so a negative or zero offset with no step is
    // a pattern that can never match rather than a parse error.
    EXPECT_EQ(selected(parsed("-3")), (std::vector<int>{}));
    EXPECT_EQ(selected(parsed("0")), (std::vector<int>{}));
}

TEST(NthPatternTest, OddAndEvenAreTheirOwnKeywords) {
    EXPECT_EQ(selected(parsed("odd")), (std::vector<int>{1, 3, 5, 7}));
    EXPECT_EQ(selected(parsed("even")), (std::vector<int>{2, 4, 6, 8}));
    EXPECT_EQ(selected(parsed("odd")), selected(parsed("2n+1")));
    EXPECT_EQ(selected(parsed("even")), selected(parsed("2n")));
    // Selectors are case-insensitive; a stylesheet written in caps still works.
    EXPECT_EQ(selected(parsed("ODD")), selected(parsed("odd")));
}

TEST(NthPatternTest, AStepSelectsAnArithmeticProgression) {
    EXPECT_EQ(selected(parsed("2n+1")), (std::vector<int>{1, 3, 5, 7}));
    EXPECT_EQ(selected(parsed("3n")), (std::vector<int>{3, 6}));
    EXPECT_EQ(selected(parsed("3n+1")), (std::vector<int>{1, 4, 7}));
    // The progression runs FORWARD from the offset only: `n+3` is "the third
    // onwards", so 1 and 2 are excluded even though they differ from 3 by a
    // whole number of steps in the negative direction.
    EXPECT_EQ(selected(parsed("n+3")), (std::vector<int>{3, 4, 5, 6, 7, 8}));
    EXPECT_EQ(selected(parsed("n")), (std::vector<int>{1, 2, 3, 4, 5, 6, 7, 8}));
}

TEST(NthPatternTest, ANegativeStepCountsBackToTheOffset) {
    // The `-n+N` idiom — "the first N" — and the reason `matches` tests the
    // multiplier's sign rather than just divisibility.
    EXPECT_EQ(selected(parsed("-n+3")), (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(selected(parsed("-2n+6")), (std::vector<int>{2, 4, 6}));
}

TEST(NthPatternTest, ANegativeOffsetShiftsTheProgression) {
    // `n-1` is ONE identifier to the tokenizer, since '-' is an identifier
    // character — the case that decided An+B is read from text, not tokens.
    EXPECT_EQ(selected(parsed("n-1")), (std::vector<int>{1, 2, 3, 4, 5, 6, 7, 8}));
    EXPECT_EQ(selected(parsed("2n-1")), (std::vector<int>{1, 3, 5, 7}));
    EXPECT_EQ(selected(parsed("-n-1")), (std::vector<int>{}));
}

TEST(NthPatternTest, WhitespaceIsAllowedAroundTheOffsetSign) {
    EXPECT_EQ(selected(parsed("2n + 1")), selected(parsed("2n+1")));
    EXPECT_EQ(selected(parsed("2n - 1")), selected(parsed("2n-1")));
    EXPECT_EQ(selected(parsed("  even  ")), selected(parsed("even")));
}

TEST(NthPatternTest, MalformedArgumentsAreRejectedRatherThanGuessedAt) {
    // Each of these has to fail, because a pattern that is approximately right
    // styles the wrong children — worse than a rule that is dropped.
    for (std::string_view text : {"", "   ", "abc", "2x+1", "n+", "+", "-", "2 n", "2n+1x", "n++1", "2n+-1", "+-3"}) {
        EXPECT_FALSE(parse_an_plus_b(text).has_value()) << "expected `" << text << "` to be rejected";
    }
}
