#include "style/parser/StylesheetUrls.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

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
