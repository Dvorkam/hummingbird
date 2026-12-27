#include "core/utils/ParseUtils.h"

#include <gtest/gtest.h>

#include <optional>

using Hummingbird::Core::Utils::NumberParseMode;
using Hummingbird::Core::Utils::parse_float;

TEST(ParseUtilsTest, ParsesPlainDecimalNumbers) {
    EXPECT_EQ(parse_float("12"), std::optional<float>(12.0f));
    EXPECT_EQ(parse_float("  -3.5  "), std::optional<float>(-3.5f));
    EXPECT_EQ(parse_float("+.25"), std::optional<float>(0.25f));
    EXPECT_EQ(parse_float("1."), std::optional<float>(1.0f));
    EXPECT_EQ(parse_float("2e3"), std::optional<float>(2000.0f));
    EXPECT_EQ(parse_float("2E-1"), std::optional<float>(0.2f));
}

TEST(ParseUtilsTest, StrictRejectsTrailingTextAndAllowTrailingKeepsTheNumber) {
    EXPECT_FALSE(parse_float("12px"));
    EXPECT_FALSE(parse_float("1e"));
    EXPECT_EQ(parse_float("12px", NumberParseMode::AllowTrailing), std::optional<float>(12.0f));
    EXPECT_EQ(parse_float("85%", NumberParseMode::AllowTrailing), std::optional<float>(85.0f));
    EXPECT_EQ(parse_float("3e+", NumberParseMode::AllowTrailing), std::optional<float>(3.0f));
}

TEST(ParseUtilsTest, RejectsInputWithNoDigits) {
    EXPECT_FALSE(parse_float(""));
    EXPECT_FALSE(parse_float("   "));
    EXPECT_FALSE(parse_float("."));
    EXPECT_FALSE(parse_float("-", NumberParseMode::AllowTrailing));
    EXPECT_FALSE(parse_float("px", NumberParseMode::AllowTrailing));
}

// strtof's own grammar is wider than any HTML or CSS number: it reads `inf`,
// `infinity` and `nan`, so `<td width="nan">` and `<table width="infinity">`
// reached layout as non-finite lengths.
TEST(ParseUtilsTest, NeverProducesANonFiniteValue) {
    for (const auto mode : {NumberParseMode::Strict, NumberParseMode::AllowTrailing}) {
        EXPECT_FALSE(parse_float("nan", mode));
        EXPECT_FALSE(parse_float("NaN", mode));
        EXPECT_FALSE(parse_float("inf", mode));
        EXPECT_FALSE(parse_float("-Infinity", mode));
        // A magnitude past float's range is not a usable length either.
        EXPECT_FALSE(parse_float("1e999", mode));
    }
}

// ...and hex floats: `width="0x40"` came out as 64. A browser reads the
// leading "0" and stops at the "x".
TEST(ParseUtilsTest, ReadsHexLookalikesAsTheirLeadingDecimal) {
    EXPECT_FALSE(parse_float("0x40"));
    EXPECT_EQ(parse_float("0x40", NumberParseMode::AllowTrailing), std::optional<float>(0.0f));
    EXPECT_EQ(parse_float("0x1p4", NumberParseMode::AllowTrailing), std::optional<float>(0.0f));
}
