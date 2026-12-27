#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "html/HtmlParser.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::DOM;

// CSS identifier escapes (T-CSS-IDENT-ESCAPES-1).
//
// The tokenizer used to drop `\` as an unknown character, so `.hover\:bg-black`
// read as the class `hover` followed by a pseudo-class `bg-black` — unknown, so
// since story 10.5.1 the whole rule was correctly dropped. Every Tailwind
// variant class is written that way, which is why ~500 of the 555 distinct
// "unsupported selector" names in the 2026-08-07 browsing sweep were not
// selectors at all but utility class names.
namespace {

// The class name the parser ends up with for a one-rule sheet, or "" if the
// rule was dropped. This is the whole question for most of these cases.
std::string parsed_class(std::string_view css) {
    Parser parser(std::string(css) + " { color: red }");
    auto sheet = parser.parse();
    if (sheet.rules.empty() || sheet.rules[0].selectors.empty()) {
        return "";
    }
    // The FIRST part: one case here deliberately produces two, to show that an
    // escape's terminating whitespace was consumed but a second space was not.
    const auto& part = sheet.rules[0].selectors[0].parts.front();
    if (part.classes.empty()) {
        return "";
    }
    return part.classes[0];
}

// End to end: does a rule written with escapes actually reach an element whose
// class attribute contains the unescaped text? Goes through the real HTML
// parser because the attribute value is half of the comparison.
bool styles_element(std::string_view css, std::string_view body_html) {
    Hummingbird::Core::ArenaAllocator arena(16384);
    // The document text must outlive the parser: `Html::Parser` holds a
    // `string_view`, so passing a temporary here reads freed memory during
    // `parse()`. It did, for an hour, through 1254 green tests — AddressSanitizer
    // caught it on its first run (T-CI-ASAN-LEG-1).
    const std::string document = "<html><body>" + std::string(body_html) + "</body></html>";
    Hummingbird::Html::Parser html_parser(arena, document);
    auto parsed = html_parser.parse();
    EXPECT_TRUE(parsed.dom != nullptr);

    const std::string css_text(css);
    Parser css_parser(css_text);
    auto sheet = css_parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    bool found = false;
    // `background` rather than `color`, because colour inherits and would report
    // an ancestor's match as this element's.
    std::function<void(const Node*)> visit = [&](const Node* node) {
        if (const auto* element = dynamic_cast<const Element*>(node)) {
            if (element->find_attribute("id") != nullptr) {
                const auto style = element->get_computed_style();
                found = style && style->background.has_value();
            }
        }
        for (const auto& child : node->get_children()) {
            visit(child.get());
        }
    };
    visit(parsed.dom.get());
    return found;
}

}  // namespace

TEST(CssEscapeTest, ASimpleEscapePutsItsCharacterInTheIdentifier) {
    // The reported case. `.hover\:bg-black` is ONE class whose name contains a
    // colon — not a class plus a pseudo-class.
    EXPECT_EQ(parsed_class(".hover\\:bg-black"), "hover:bg-black");
    EXPECT_EQ(parsed_class(".md\\:flex"), "md:flex");
    EXPECT_EQ(parsed_class(".group-hover\\:opacity-100"), "group-hover:opacity-100");
    // Arbitrary values escape brackets, slashes and dots the same way.
    EXPECT_EQ(parsed_class(".w-\\[32px\\]"), "w-[32px]");
    EXPECT_EQ(parsed_class(".top-1\\/2"), "top-1/2");
    EXPECT_EQ(parsed_class(".p-1\\.5"), "p-1.5");
}

TEST(CssEscapeTest, AHexEscapeDecodesToItsCodePoint) {
    // `\32` is '2'. This is how a class is allowed to start with a digit at all,
    // and Tailwind's `2xl:` breakpoint depends on it.
    EXPECT_EQ(parsed_class(".\\32 xl\\:flex"), "2xl:flex");
    EXPECT_EQ(parsed_class(".\\41 bc"), "Abc");
    // Above ASCII, so the result is multi-byte UTF-8 rather than one char.
    EXPECT_EQ(parsed_class(".caf\\e9"), "caf\xC3\xA9");
    EXPECT_EQ(parsed_class(".\\2603"), "\xE2\x98\x83");  // U+2603 SNOWMAN
}

TEST(CssEscapeTest, ExactlyOneWhitespaceTerminatesAHexEscape) {
    // The space in `\32 xl` is punctuation — it ends the hex digits and is eaten
    // with them, so the name is `2xl` and not `2 xl`. Get this wrong and every
    // Tailwind breakpoint class is off by a space.
    EXPECT_EQ(parsed_class(".\\32 xl"), "2xl");
    // A SECOND space is real whitespace again, so the identifier ends there and
    // `xl` becomes a separate (descendant) part of the selector.
    EXPECT_EQ(parsed_class(".\\32  xl"), "2");
    // Six digits is the maximum, so a seventh character ends the escape without
    // needing a space.
    EXPECT_EQ(parsed_class(".\\000041bc"), "Abc");
}

TEST(CssEscapeTest, AnUnencodableEscapeBecomesTheReplacementCharacter) {
    // Null, a surrogate half, and past the Unicode maximum are all reachable
    // from a stylesheet and all become U+FFFD rather than corrupt bytes.
    // Split literals: `"\xBDb"` would otherwise read as one over-long hex escape.
    EXPECT_EQ(parsed_class(".a\\0 b"),
              "a\xEF\xBF\xBD"
              "b");
    EXPECT_EQ(parsed_class(".a\\d800 b"),
              "a\xEF\xBF\xBD"
              "b");
    EXPECT_EQ(parsed_class(".a\\110000 b"),
              "a\xEF\xBF\xBD"
              "b");
}

TEST(CssEscapeTest, ABackslashThatBeginsNoValidEscapeIsStillSkipped) {
    // Per css-syntax-3 a backslash before a newline is not an escape. The old
    // behaviour — skip the character — remains right for that case, and the
    // rule must not swallow anything extra.
    Parser parser(".a\\\n b { color: red } .after { color: blue }");
    auto sheet = parser.parse();
    bool found_after = false;
    for (const auto& rule : sheet.rules) {
        for (const auto& selector : rule.selectors) {
            for (const auto& part : selector.parts) {
                for (const auto& cls : part.classes) {
                    if (cls == "after") found_after = true;
                }
            }
        }
    }
    EXPECT_TRUE(found_after) << "a stray backslash must not desync the sheet";
}

TEST(CssEscapeTest, ANonAsciiIdentifierNeedsNoEscapeAtAll) {
    // css-syntax-3 §4.2 makes every code point at or above U+0080 an ident code
    // point. `isalnum` is false for all of them in the C locale, so `.položka`
    // used to tokenize as the class `polo` — the name ended at the first byte of
    // `ž`. Relevant because two of the sites in the validation set are Czech.
    EXPECT_EQ(parsed_class(".polo\xC5\xBEka"), "polo\xC5\xBEka");
    EXPECT_EQ(parsed_class(".caf\xC3\xA9-menu"), "caf\xC3\xA9-menu");
}

TEST(CssEscapeTest, AnEscapedRuleActuallyStylesTheElementThatCarriesTheClass) {
    // The end the whole thing exists for: the HTML says `class="hover:bg-black"`
    // with a literal colon, the CSS says `.hover\:bg-black`, and they have to
    // meet. Everything above is a means to this.
    EXPECT_TRUE(styles_element(".hover\\:bg-black { background: red }", "<div id='t' class='hover:bg-black'>x</div>"));
    EXPECT_TRUE(styles_element(".\\32 xl\\:flex { background: red }", "<div id='t' class='2xl:flex'>x</div>"));
    EXPECT_TRUE(styles_element(".w-\\[32px\\] { background: red }", "<div id='t' class='w-[32px]'>x</div>"));
    // And it must not match the un-escaped prefix, which is exactly what the
    // broken tokenizer would have produced.
    EXPECT_FALSE(styles_element(".hover\\:bg-black { background: red }", "<div id='t' class='hover'>x</div>"));
}

TEST(CssEscapeTest, TheRuleIsNoLongerDroppedAsAnUnsupportedSelector) {
    // The observable symptom: before the fix this sheet parsed to ZERO rules,
    // because `bg-black` looked like an unknown pseudo-class and story 10.5.1
    // correctly drops a rule it cannot evaluate. A Tailwind build is mostly
    // rules of this shape.
    Parser parser(
        ".hover\\:bg-black { background: black } "
        ".md\\:flex { display: flex } "
        ".focus\\:ring-2 { border-width: 2px } "
        ".\\32 xl\\:hidden { display: none }");
    auto sheet = parser.parse();
    EXPECT_EQ(sheet.rules.size(), 4u);
}
