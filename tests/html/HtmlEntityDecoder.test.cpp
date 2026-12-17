#include "html/HtmlEntityDecoder.h"

#include <gtest/gtest.h>

#include <set>
#include <string>

#include "html/HtmlEntityData.h"

using Hummingbird::Html::Utils::decode_named_entities;
using Hummingbird::Html::Utils::EntityContext;
namespace EntityData = Hummingbird::Html::EntityData;

// The full named character reference table (story 10.0.2). The engine shipped 32
// hand-picked names against HTML's 2231, so every accented Latin name rendered as
// its own source text: `caf&eacute;` instead of `café`. English pages mostly got
// away with it; French, Czech, German and Spanish content did not.
namespace {

std::string text(std::string_view input) {
    return decode_named_entities(input, EntityContext::Text);
}

std::string attribute(std::string_view input) {
    return decode_named_entities(input, EntityContext::AttributeValue);
}

}  // namespace

TEST(HtmlEntityDecoderTest, EveryEntryInTheTableDecodesToItsOwnReplacement) {
    // Data-driven over all 2231 entries. Not circular: the table is DATA and
    // this exercises the lookup — the binary search, the length bound, and the
    // longest-match walk — against every name in it at once. A sorting mistake
    // or an off-by-one in the candidate window shows up here and nowhere else.
    ASSERT_GE(EntityData::kNamedEntityCount, 2000u);
    for (size_t i = 0; i < EntityData::kNamedEntityCount; ++i) {
        const auto& entry = EntityData::kNamedEntities[i];
        const std::string reference = "&" + std::string(entry.name);
        EXPECT_EQ(text(reference), std::string(entry.utf8)) << "entity " << reference;
    }
}

TEST(HtmlEntityDecoderTest, TheTableIsSortedAndFreeOfDuplicates) {
    // The binary search assumes both. Asserted here rather than trusted,
    // because the file is generated and a generator change could break it
    // silently — every individual lookup would still find *something*.
    std::set<std::string_view> seen;
    for (size_t i = 1; i < EntityData::kNamedEntityCount; ++i) {
        EXPECT_LT(EntityData::kNamedEntities[i - 1].name, EntityData::kNamedEntities[i].name)
            << "table is not in byte order at index " << i;
    }
    for (size_t i = 0; i < EntityData::kNamedEntityCount; ++i) {
        EXPECT_TRUE(seen.insert(EntityData::kNamedEntities[i].name).second)
            << "duplicate name " << EntityData::kNamedEntities[i].name;
    }
}

TEST(HtmlEntityDecoderTest, AccentedLatinNamesDecode) {
    // The motivating case, and the reason the 32-name table was a language bias
    // rather than a rounding error.
    EXPECT_EQ(text("caf&eacute;"), "caf\xC3\xA9");
    EXPECT_EQ(text("&aacute;&agrave;&acirc;&auml;&atilde;"), "\xC3\xA1\xC3\xA0\xC3\xA2\xC3\xA4\xC3\xA3");
    EXPECT_EQ(text("&uuml;&ntilde;&ccedil;"), "\xC3\xBC\xC3\xB1\xC3\xA7");
    // Czech, which is on the browsing rotation.
    EXPECT_EQ(text("&scaron;&zcaron;&ccaron;&rcaron;"), "\xC5\xA1\xC5\xBE\xC4\x8D\xC5\x99");
}

TEST(HtmlEntityDecoderTest, NamesAreCaseSensitive) {
    // `&Aacute;` and `&aacute;` are different characters, which is why the table
    // is sorted in BYTE order and looked up case-sensitively.
    EXPECT_EQ(text("&Aacute;"), "\xC3\x81");
    EXPECT_EQ(text("&aacute;"), "\xC3\xA1");
    EXPECT_NE(text("&Aacute;"), text("&aacute;"));
    // Upstream contains both of these and they are not the same arrow.
    EXPECT_NE(text("&DownArrow;"), text("&Downarrow;"));
}

TEST(HtmlEntityDecoderTest, TheLongestMatchWins) {
    // `&not` is a name and so is `&notin;`. Reading up to the next semicolon
    // would find neither reliably; matching shortest-first would turn `&notin;`
    // into `¬in;`. The spec takes the longest.
    EXPECT_EQ(text("&notin;"), "\xE2\x88\x89");
    EXPECT_EQ(text("&not;"), "\xC2\xAC");
    // No `in;` name exists, so this is `&not` (semicolon-less) plus literal text
    // — the classic worked example from the HTML standard.
    EXPECT_EQ(text("&notit;"), "\xC2\xACit;");
}

TEST(HtmlEntityDecoderTest, SemicolonLessLegacyNamesDecodeInText) {
    // 106 of the 2231 have no trailing semicolon. They are frozen, and pages
    // written before anyone was careful still use them.
    EXPECT_EQ(text("A &amp B"), "A & B");
    EXPECT_EQ(text("&copy 2026"), "\xC2\xA9 2026");
    EXPECT_EQ(text("&lt&gt"), "<>");
    EXPECT_EQ(text("&nbsp"), "\xC2\xA0");
}

TEST(HtmlEntityDecoderTest, MultiCodePointReplacementsDecodeInFull) {
    // 93 names produce TWO code points. An entry that stored a single scalar
    // would silently drop the combining half.
    EXPECT_EQ(text("&NotEqualTilde;"), "\xE2\x89\x82\xCC\xB8");
    EXPECT_EQ(text("&nvap;"), "\xE2\x89\x8D\xE2\x83\x92");
}

TEST(HtmlEntityDecoderTest, AnAmbiguousAmpersandIsLeftAloneInAttributesOnly) {
    // The rule that keeps legacy query strings working. Before the
    // semicolon-less names existed this was satisfied by ACCIDENT — there was no
    // `;`, so nothing matched — and adding them without the rule would rewrite
    // every such URL in the document.
    EXPECT_EQ(attribute("?page=1&copy=2"), "?page=1&copy=2");
    EXPECT_EQ(attribute("?a=1&amp=2"), "?a=1&amp=2");
    EXPECT_EQ(attribute("?x=1&nbsp9"), "?x=1&nbsp9");
    // The same text in a document is not ambiguous and does decode.
    EXPECT_EQ(text("?page=1&copy=2"), "?page=1\xC2\xA9=2");
    // Only the semicolon-LESS form is protected: an author who wrote the
    // terminated reference meant it, in an attribute as much as in text.
    EXPECT_EQ(attribute("?page=1&copy;=2"), "?page=1\xC2\xA9=2");
    // And a semicolon-less match not followed by `=` or an alphanumeric is a
    // reference even in an attribute.
    EXPECT_EQ(attribute("Sam &amp Max"), "Sam & Max");
}

TEST(HtmlEntityDecoderTest, AnUnknownReferenceSurvivesVerbatim) {
    EXPECT_EQ(text("&bogus;"), "&bogus;");
    EXPECT_EQ(text("&;"), "&;");
    EXPECT_EQ(text("&"), "&");
    EXPECT_EQ(text("a & b"), "a & b");
    // An unmatched run must not swallow a real reference later in it — the
    // reason a failed match advances by ONE character rather than to the next
    // semicolon.
    EXPECT_EQ(text("&bogus; &amp;"), "&bogus; &");
}

TEST(HtmlEntityDecoderTest, NumericReferencesStillWork) {
    EXPECT_EQ(text("&#233;"), "\xC3\xA9");
    EXPECT_EQ(text("&#x2192;"), "\xE2\x86\x92");
    EXPECT_EQ(text("&#8212;"), "\xE2\x80\x94");
    // Malformed ones survive verbatim, and out-of-range becomes U+FFFD.
    EXPECT_EQ(text("&#xZZ;"), "&#xZZ;");
    EXPECT_EQ(text("&#;"), "&#;");
    EXPECT_EQ(text("&#x110000;"), "\xEF\xBF\xBD");
}

TEST(HtmlEntityDecoderTest, TheLongestNameInTheTableIsReachable) {
    // `CounterClockwiseContourIntegral;` is 32 characters and sets
    // `kMaxEntityNameLength`. If the candidate window were one short, this is
    // the only entity that would notice.
    EXPECT_EQ(EntityData::kMaxEntityNameLength, 32u);
    EXPECT_EQ(text("&CounterClockwiseContourIntegral;"), "\xE2\x88\xB3");  // U+2233
    // One character longer than any name: must not match, must not overrun.
    EXPECT_EQ(text("&CounterClockwiseContourIntegralX;"), "&CounterClockwiseContourIntegralX;");
}

// The spec's numeric character reference end state maps 0x80-0x9F through
// Windows-1252, because that is what every page writing `&#146;` meant. These
// used to decode to C1 control characters and render as nothing.
TEST(HtmlEntityDecoderTest, NumericReferencesInTheC1RangeMapThroughWindows1252) {
    EXPECT_EQ(text("don&#146;t"), "don\xE2\x80\x99t");      // U+2019 right single quote
    EXPECT_EQ(text("a &#150; b"), "a \xE2\x80\x93 b");      // U+2013 en dash
    EXPECT_EQ(text("&#151;"), "\xE2\x80\x94");              // U+2014 em dash
    EXPECT_EQ(text("&#x80;5"), "\xE2\x82\xAC" "5");         // U+20AC euro sign
    EXPECT_EQ(text("&#147;q&#148;"), "\xE2\x80\x9Cq\xE2\x80\x9D");
    EXPECT_EQ(text("&#x9F;"), "\xC5\xB8");                  // U+0178, the table's last entry
    // The five unassigned holes keep their own code point.
    EXPECT_EQ(text("&#x81;"), "\xC2\x81");
    EXPECT_EQ(text("&#x9D;"), "\xC2\x9D");
    // Neighbours of the range are untouched.
    EXPECT_EQ(text("&#x7F;"), "\x7F");
    EXPECT_EQ(text("&#xA0;"), "\xC2\xA0");
    // Attribute values go through the same decoder.
    EXPECT_EQ(attribute("&#146;"), "\xE2\x80\x99");
}

TEST(HtmlEntityDecoderTest, TextWithNoAmpersandIsReturnedUnchanged) {
    EXPECT_EQ(text(""), "");
    EXPECT_EQ(text("plain text"), "plain text");
    EXPECT_EQ(text("\xC3\xA9 already decoded"), "\xC3\xA9 already decoded");
}
