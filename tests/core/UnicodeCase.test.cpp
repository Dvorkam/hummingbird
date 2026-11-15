#include "core/utils/UnicodeCase.h"

#include <gtest/gtest.h>

#include <ios>
#include <string>
#include <string_view>

#include "core/utils/UnicodeCaseData.h"
#include "core/utils/Utf8Utils.h"

// UTF-8 is spelled as byte escapes on purpose (see the codebase gotcha about
// narrow literals): a test comparing two mangled literals would pass. Adjacent
// literals are split ("\xC4\x9B" "t") so a following hex letter is not read as
// part of the escape.

namespace {
using Hummingbird::Core::Utils::append_case_mapped;
using Hummingbird::Core::Utils::CaseMapping;
using Hummingbird::Core::Utils::decode_utf8;
using Hummingbird::Core::Utils::map_case;
using Hummingbird::Core::Utils::to_lower_utf8;
using Hummingbird::Core::Utils::to_upper_utf8;

// ě š č ř ž ý á í é ů ú ť ď ň
constexpr std::string_view kCzechLower =
    "\xC4\x9B\xC5\xA1\xC4\x8D\xC5\x99\xC5\xBE\xC3\xBD\xC3\xA1\xC3\xAD\xC3\xA9\xC5\xAF\xC3\xBA\xC5\xA5\xC4\x8F\xC5\x88";
// Ě Š Č Ř Ž Ý Á Í É Ů Ú Ť Ď Ň
constexpr std::string_view kCzechUpper =
    "\xC4\x9A\xC5\xA0\xC4\x8C\xC5\x98\xC5\xBD\xC3\x9D\xC3\x81\xC3\x8D\xC3\x89\xC5\xAE\xC3\x9A\xC5\xA4\xC4\x8E\xC5\x87";

std::string title_of(std::string_view text) {
    std::string out;
    append_case_mapped(out, text, 0, CaseMapping::Title);
    return out;
}
}  // namespace

// --- decode_utf8 ---

TEST(Utf8DecodeTest, DecodesEachSequenceLength) {
    const std::string_view text = "A\xC4\x9B\xE2\x82\xAC\xF0\x9F\x98\x8A";  // A ě € 😊
    auto a = decode_utf8(text, 0);
    EXPECT_TRUE(a.valid);
    EXPECT_EQ(a.code_point, U'A');
    EXPECT_EQ(a.length, 1u);
    auto e = decode_utf8(text, 1);
    EXPECT_TRUE(e.valid);
    EXPECT_EQ(e.code_point, char32_t{0x011B});
    EXPECT_EQ(e.length, 2u);
    auto euro = decode_utf8(text, 3);
    EXPECT_TRUE(euro.valid);
    EXPECT_EQ(euro.code_point, char32_t{0x20AC});
    EXPECT_EQ(euro.length, 3u);
    auto smile = decode_utf8(text, 6);
    EXPECT_TRUE(smile.valid);
    EXPECT_EQ(smile.code_point, char32_t{0x1F60A});
    EXPECT_EQ(smile.length, 4u);
    EXPECT_EQ(decode_utf8(text, text.size()).length, 0u);
}

TEST(Utf8DecodeTest, EveryMalformedFormIsInvalidAndConsumesOneByte) {
    const std::string_view cases[] = {
        "\x80",              // stray continuation byte
        "\xC0\xAF",          // overlong '/', C0 lead
        "\xE0\x80\xAF",      // overlong '/', three bytes
        "\xF0\x80\x80\xAF",  // overlong '/', four bytes
        "\xED\xA0\x80",      // UTF-16 surrogate half U+D800
        "\xF4\x90\x80\x80",  // U+110000, past the Unicode maximum
        "\xF5\x80\x80\x80",  // lead byte that can never appear
        "\xC4",              // truncated at end of text
        "\xC4" "A",          // lead followed by a non-continuation byte
        "\xE2\x82",          // truncated three-byte sequence
    };
    for (std::string_view text : cases) {
        auto decoded = decode_utf8(text, 0);
        EXPECT_FALSE(decoded.valid) << "first byte 0x" << std::hex << int(static_cast<unsigned char>(text[0]));
        EXPECT_EQ(decoded.length, 1u);
    }
}

// --- map_case ---

TEST(UnicodeCaseTest, TablesAreStrictlySortedForBinarySearch) {
    namespace Data = Hummingbird::Core::UnicodeCaseData;
    for (std::size_t i = 1; i < Data::kSimpleCaseCount; ++i) {
        ASSERT_LT(Data::kSimpleCases[i - 1].code_point, Data::kSimpleCases[i].code_point) << "simple row " << i;
    }
    for (std::size_t i = 1; i < Data::kFullCaseCount; ++i) {
        ASSERT_LT(Data::kFullCases[i - 1].code_point, Data::kFullCases[i].code_point) << "full row " << i;
    }
}

TEST(UnicodeCaseTest, CzechLettersMapBothWays) {
    EXPECT_EQ(to_upper_utf8(kCzechLower), kCzechUpper);
    EXPECT_EQ(to_lower_utf8(kCzechUpper), kCzechLower);
    // The seznam.cz cases from the story: "svět" -> "SVĚT", "MAGAZíN" -> "MAGAZÍN".
    EXPECT_EQ(to_upper_utf8("sv\xC4\x9B" "t"), "SV\xC4\x9A" "T");
    EXPECT_EQ(to_upper_utf8("MAGAZ\xC3\xAD" "N"), "MAGAZ\xC3\x8D" "N");
}

TEST(UnicodeCaseTest, SharpSUppercasesToTwoLetters) {
    EXPECT_EQ(to_upper_utf8("Stra\xC3\x9F" "e"), "STRASSE");
    EXPECT_EQ(title_of("\xC3\x9F"), "Ss");
    // Lowercase leaves it alone; the capital sharp s U+1E9E lowercases to it.
    EXPECT_EQ(to_lower_utf8("\xC3\x9F"), "\xC3\x9F");
    EXPECT_EQ(to_lower_utf8("\xE1\xBA\x9E"), "\xC3\x9F");
}

TEST(UnicodeCaseTest, LigatureExpandsUnderUpperAndTitle) {
    EXPECT_EQ(to_upper_utf8("\xEF\xAC\x81"), "FI");  // U+FB01 LATIN SMALL LIGATURE FI
    EXPECT_EQ(title_of("\xEF\xAC\x81"), "Fi");
    EXPECT_EQ(to_lower_utf8("\xEF\xAC\x81"), "\xEF\xAC\x81");
}

TEST(UnicodeCaseTest, FullLowercaseOfDottedCapitalIKeepsTheDot) {
    // U+0130 lowercases to "i" + U+0307 COMBINING DOT ABOVE (unconditional
    // SpecialCasing entry), not to plain "i" as UnicodeData.txt's simple field says.
    EXPECT_EQ(to_lower_utf8("\xC4\xB0"), "i\xCC\x87");
}

TEST(UnicodeCaseTest, DigraphHasADistinctTitlecase) {
    // U+01C6 dž: upper U+01C4 DŽ, title U+01C5 Dž.
    EXPECT_EQ(title_of("\xC7\x86"), "\xC7\x85");
    EXPECT_EQ(to_upper_utf8("\xC7\x86"), "\xC7\x84");
    EXPECT_EQ(to_lower_utf8("\xC7\x85"), "\xC7\x86");
    auto mapped = map_case(0x01C6, CaseMapping::Title);
    ASSERT_EQ(mapped.count, 1u);
    EXPECT_EQ(mapped.code_points[0], char32_t{0x01C5});
}

TEST(UnicodeCaseTest, GreekMapsBothWays) {
    EXPECT_EQ(to_upper_utf8("\xCE\xB1\xCE\xB2\xCE\xB3"), "\xCE\x91\xCE\x92\xCE\x93");  // αβγ -> ΑΒΓ
    EXPECT_EQ(to_lower_utf8("\xCE\x91\xCE\x92\xCE\x93"), "\xCE\xB1\xCE\xB2\xCE\xB3");
    // Final_Sigma is documented as not applied: Σ always lowercases to σ.
    EXPECT_EQ(to_lower_utf8("\xCE\xA3"), "\xCF\x83");
}

TEST(UnicodeCaseTest, AsciiMapsLikeTheCLocaleAndLeavesTheRestAlone) {
    EXPECT_EQ(to_upper_utf8("Hello, World 123 [x]!"), "HELLO, WORLD 123 [X]!");
    EXPECT_EQ(to_lower_utf8("Hello, World 123 [X]!"), "hello, world 123 [x]!");
    EXPECT_EQ(title_of("i"), "I");
    EXPECT_EQ(to_upper_utf8(""), "");
}

TEST(UnicodeCaseTest, InvalidBytesPassThroughUnchanged) {
    // Every malformed form, each between letters that DO map, so a dropped or
    // replaced byte and a lost resynchronisation both show.
    const std::string input = std::string("a\xFF" "b\xC4" "c\xC0\xAF" "d\xED\xA0\x80" "e\xF4\x90\x80\x80" "f\x80" "g\xE2\x82");
    const std::string upper = std::string("A\xFF" "B\xC4" "C\xC0\xAF" "D\xED\xA0\x80" "E\xF4\x90\x80\x80" "F\x80" "G\xE2\x82");
    EXPECT_EQ(to_upper_utf8(input), upper);
    EXPECT_EQ(to_lower_utf8(upper), input);
}

TEST(UnicodeCaseTest, EmbeddedNulIsKept) {
    const std::string input("a\0b", 3);
    EXPECT_EQ(to_upper_utf8(input), std::string("A\0B", 3));
}

TEST(UnicodeCaseTest, AppendReportsBytesConsumedFromTheOriginal) {
    // "ß" (2 bytes) appends "SS" (2 bytes); "ﬁ" (3 bytes) appends "FI" (2
    // bytes). The return value counts INPUT bytes so a caller's loop advances
    // correctly when the output length differs.
    const std::string_view text = "\xEF\xAC\x81x";
    std::string out;
    EXPECT_EQ(append_case_mapped(out, text, 0, CaseMapping::Upper), 3u);
    EXPECT_EQ(out, "FI");
    EXPECT_EQ(append_case_mapped(out, text, 3, CaseMapping::Upper), 1u);
    EXPECT_EQ(out, "FIX");
    EXPECT_EQ(append_case_mapped(out, text, 4, CaseMapping::Upper), 0u);
}

// From Gutenberg's review (S027#2, N1): the rejection tests above cannot see a
// decoder that rejects too MUCH, because a rejected valid character is copied
// unchanged and looks unmapped. These watch the other direction.
TEST(UnicodeCaseTest, MicroSignUppercasesToGreekMu) {
    EXPECT_EQ(to_upper_utf8("\xC2\xB5"), "\xCE\x9C");  // the only C2-lead code point that maps
}

TEST(Utf8DecodeTest, EdgeValuesAreValid) {
    const std::string_view cases[] = {"\xC2\x80", "\xDF\xBF", "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEE\x80\x80",
                                      "\xEF\xBF\xBF", "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF"};
    for (std::string_view text : cases) {
        auto decoded = decode_utf8(text, 0);
        EXPECT_TRUE(decoded.valid) << "first byte 0x" << std::hex << int(static_cast<unsigned char>(text[0]));
        EXPECT_EQ(decoded.length, text.size());
    }
}

TEST(Utf8DecodeTest, TruncationIsJudgedByTheViewNotTheBuffer) {
    const std::string_view full = "\xC4\x9B";  // the byte after the view IS a valid continuation
    auto decoded = decode_utf8(full.substr(0, 1), 0);
    EXPECT_FALSE(decoded.valid);
    EXPECT_EQ(decoded.length, 1u);
    EXPECT_EQ(to_upper_utf8(full.substr(0, 1)), "\xC4");
}

// N2: map_case promises count >= 1 only because no generated row has an empty
// direction; a future generator change that produced one would make
// append_case_mapped drop the character while reporting it consumed.
TEST(UnicodeCaseTest, EveryFullMappingDirectionIsNonEmpty) {
    namespace Data = Hummingbird::Core::UnicodeCaseData;
    for (std::size_t i = 0; i < Data::kFullCaseCount; ++i) {
        const auto& row = Data::kFullCases[i];
        EXPECT_NE(row.lower[0], 0u) << "row " << i;
        EXPECT_NE(row.title[0], 0u) << "row " << i;
        EXPECT_NE(row.upper[0], 0u) << "row " << i;
    }
}
