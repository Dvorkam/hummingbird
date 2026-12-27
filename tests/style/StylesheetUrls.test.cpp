#include "style/parser/StylesheetUrls.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <random>
#include <string>
#include <string_view>

#include "core/utils/Url.h"
#include "style/parser/CssTokenizer.h"

using Hummingbird::Css::with_absolute_urls;

namespace {
constexpr std::string_view kSheet = "https://cdn.test/css/v2/app.css?x=1";
std::string absolute(std::string_view css) {
    return with_absolute_urls(std::string(css), kSheet);
}
}  // namespace

TEST(StylesheetUrlsTest, ARelativeUrlIsRelativeToTheSheet) {
    EXPECT_EQ(absolute("a{background:url(one.png)}"), "a{background:url(\"https://cdn.test/css/v2/one.png\")}");
    EXPECT_EQ(absolute("a{background:URL( '../two.png' ) red}"),
              "a{background:url(\"https://cdn.test/css/two.png\") red}");
    EXPECT_EQ(absolute("url(/three.png),url(//other.test/4.png),url(?five)"),
              "url(\"https://cdn.test/three.png\"),url(\"https://other.test/4.png\"),"
              "url(\"https://cdn.test/css/v2/app.css?five\")");
    EXPECT_EQ(absolute(":root{--u:url(six.png)}"), ":root{--u:url(\"https://cdn.test/css/v2/six.png\")}");
    EXPECT_EQ(absolute("url(\"a)b.png\")"), "url(\"https://cdn.test/css/v2/a)b.png\")");
    EXPECT_EQ(absolute("url('a\\'b.png')"), "url(\"https://cdn.test/css/v2/a'b.png\")") << "escapes are read";
}

TEST(StylesheetUrlsTest, WhatIsNotARelativeUrlStaysAsItIs) {
    for (std::string_view css : {
             "a{fill:url(#gradient)}",
             "a{background:url(data:image/png;base64,AAAA)}",
             "a{background:url(\"data:image/svg+xml;utf8,<svg fill='url(x)'></svg>\")}",
             "a{background:url(HTTPS://other.test/a.png)}",
             "a{background:url()}",
             "a::before{content:'url(x.png)'}",
             "/* url(x.png) */ a{color:red}",
             "a{background:my-url(x.png)}",
             "a{background:curl(x.png)}",
             ".\\url(x.png)",
             "b\\'url(x.png)",
             "\\31 url(x.png)",
             "a{background:url(x.png",
             "a{background:url('x.png'",
             "/* url(x.png)",
             "a{content:'",
             "a{content:'\\",
             "\\",
             "u",
             "url",
             "url(",
             "",
         }) {
        EXPECT_EQ(absolute(css), css);
    }
    EXPECT_EQ(with_absolute_urls("url(x.png)", "data:text/css,a"), "url(x.png)") << "nothing to be relative to";
}

// An apostrophe in a comment or a string that its line ends must not hide the rest.
TEST(StylesheetUrlsTest, IsNotLedAstray) {
    EXPECT_EQ(absolute("/* don't */ url(x)"), "/* don't */ url(\"https://cdn.test/css/v2/x\")");
    EXPECT_EQ(absolute("a{content:'open\n} url(x)"), "a{content:'open\n} url(\"https://cdn.test/css/v2/x\")");
    EXPECT_EQ(absolute("a{content:'/*'} url(x)"), "a{content:'/*'} url(\"https://cdn.test/css/v2/x\")");
}

// The ordinary case: a file beside the sheet, and more CSS right behind it, whose
// `:` is not the one of a scheme.
TEST(StylesheetUrlsTest, ABareFileNameIsNotASchemeBecauseOfWhatFollows) {
    EXPECT_EQ(absolute("p{background:url(bg.png);color:red}"),
              "p{background:url(\"https://cdn.test/css/v2/bg.png\");color:red}");
    EXPECT_EQ(absolute("p{background:url(\"bg.png\") no-repeat;width:20px}"),
              "p{background:url(\"https://cdn.test/css/v2/bg.png\") no-repeat;width:20px}");
    EXPECT_EQ(absolute("p{background:url( 'bg.png' );color:red}"),
              "p{background:url(\"https://cdn.test/css/v2/bg.png\");color:red}");
    EXPECT_EQ(absolute("p{background:url(bg.png)}\ndiv{color:red}"),
              "p{background:url(\"https://cdn.test/css/v2/bg.png\")}\ndiv{color:red}");
    EXPECT_EQ(absolute("@font-face{font-family:f;src:url(f.ttf);font-weight:400}"),
              "@font-face{font-family:f;src:url(\"https://cdn.test/css/v2/f.ttf\");font-weight:400}");
}

// Strings end where the tokenizer ends them.
TEST(StylesheetUrlsTest, AnEscapedNewlineInAStringHidesNothing) {
    for (std::string_view newline : {"\n", "\r\n", "\r", "\f"}) {
        const std::string start = "a{content:\"x\\" + std::string(newline) + "y\";background:";
        EXPECT_EQ(absolute(start + "url(i.png);b:url(k.png)} url(l.png)"),
                  start + "url(\"https://cdn.test/css/v2/i.png\");b:url(\"https://cdn.test/css/v2/k.png\")} "
                          "url(\"https://cdn.test/css/v2/l.png\")");
    }
}

TEST(StylesheetUrlsTest, AnUnclosedUrlDoesNotHideTheNextOne) {
    for (std::string_view newline : {"\n", "\r\n", "\r", "\f"}) {
        const std::string start = "a{background:url(\"i.png" + std::string(newline) + "} b{background:";
        EXPECT_EQ(absolute(start + "url(j.png)}"), start + "url(\"https://cdn.test/css/v2/j.png\")}");
    }
    EXPECT_EQ(absolute("a{b:url('i.png' x);c:url(j.png)}"),
              "a{b:url('i.png' x);c:url(\"https://cdn.test/css/v2/j.png\")}");
}

// A sheet of nothing but short URLs, from a long address, grows many hundredfold.
TEST(StylesheetUrlsTest, ASheetThatWouldGrowOutOfHandStaysAsItIs) {
    const std::string base = "https://cdn.test/" + std::string(2000, 'x') + "/a.css";
    std::string css;
    for (int i = 0; i < 10000; ++i) css += "url(a)";
    EXPECT_TRUE(with_absolute_urls(css, base) == css);
    EXPECT_NE(with_absolute_urls("url(a)", base), "url(a)") << "a long address alone is no reason";
}

// The scanner is a second reader of CSS beside the tokenizer. Whatever the input,
// the tokenizer has to find the same tokens after it as before, and every URL absolute.
TEST(StylesheetUrlsTest, AgreesWithTheTokenizerOnRandomInput) {
    using Hummingbird::Css::Tokenizer;
    using Hummingbird::Css::TokenType;
    constexpr std::array<std::string_view, 36> kParts = {
        "url(", "URL(", "url (", ")",  "\"",   "'",      "\\",  "/*",   "*/",   "/",     "a.png",  "../b",
        " ",    "\n",   "\r\n",  "\r", "\f",   "data:x", "#id", "//h/x", "{",   "}",     ";",      ":",
        "-",    "my",   "\\)",   "\\'", "\\\"", "\\\n",   "\\\r\n", "\\41", "u", "?q",   "content", "color:red"};
    std::mt19937 random(12345);
    for (int round = 0; round < 50000; ++round) {
        std::string css;
        for (std::size_t left = 1 + random() % 12; left > 0; --left) css += kParts[random() % kParts.size()];
        const std::string out = absolute(css);
        const auto before = Tokenizer(css).tokenize();
        const auto after = Tokenizer(out).tokenize();
        ASSERT_EQ(before.tokens.size(), after.tokens.size()) << css << "\n==>\n" << out;
        for (std::size_t i = 0; i < before.tokens.size(); ++i) {
            const auto& was = before.tokens[i];
            ASSERT_EQ(was.type, after.tokens[i].type) << css << "\n==>\n" << out;
            std::string expected(was.lexeme);
            // `my:x` has a scheme (RFC 3986: a letter, then these), `1:x` and `;a:x` do not.
            const std::size_t end = expected.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.");
            const bool has_scheme = end != std::string::npos && expected[end] == ':' &&
                                    std::string_view(":0123456789+-.").find(expected.front()) == std::string_view::npos;
            if (was.type == TokenType::Url && !expected.empty() && expected.front() != '#' && !has_scheme) {
                const std::string resolved = Hummingbird::Core::resolve_url(kSheet, expected);
                if (!resolved.empty()) expected = resolved;
            }
            ASSERT_EQ(after.tokens[i].lexeme, expected) << css << "\n==>\n" << out;
        }
    }
}
