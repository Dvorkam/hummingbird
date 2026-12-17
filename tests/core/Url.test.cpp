#include "core/utils/Url.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

TEST(UrlTest, NormalizeAddsHttpsForBareHost) {
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("example.com"), "https://example.com");
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("  example.com/path  "), "https://example.com/path");
}

TEST(UrlTest, NormalizeKeepsExistingScheme) {
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("http://example.com"), "http://example.com");
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("https://example.com"), "https://example.com");
}

TEST(UrlTest, NormalizeHandlesSchemeRelative) {
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("//duckduckgo.com/"), "https://duckduckgo.com/");
}

TEST(UrlTest, ParseAbsoluteUrlSplitsParts) {
    auto parsed = Hummingbird::Core::parse_absolute_url("https://Example.com:8080/path");
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->scheme, "https");
    EXPECT_EQ(parsed->host, "example.com");
    ASSERT_TRUE(parsed->port.has_value());
    EXPECT_EQ(parsed->port.value(), 8080u);
    EXPECT_EQ(parsed->path, "/path");
}

TEST(UrlTest, ResolveUrlHandlesRelativePaths) {
    std::string_view base = "https://example.com/dir/page.html";
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "styles/main.css"), "https://example.com/dir/styles/main.css");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "../img/logo.png"), "https://example.com/img/logo.png");
}

TEST(UrlTest, ResolveUrlHandlesSpecialForms) {
    std::string_view base = "https://example.com:8080/dir/page.html";
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "//cdn.example.com/a.css"), "https://cdn.example.com/a.css");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "/styles/main.css"), "https://example.com:8080/styles/main.css");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "/html/"), "https://example.com:8080/html/");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "subdir/"), "https://example.com:8080/dir/subdir/");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "?q=1"), "https://example.com:8080/dir/page.html?q=1");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "#top"), "https://example.com:8080/dir/page.html#top");
}

TEST(UrlTest, ResolveUrlReplacesExistingFragmentAndQuery) {
    // A relative reference must not inherit the base's fragment (RFC 3986 §5.3):
    // a #frag reference replaces the fragment, it does not append. Regression for
    // the todo filters producing "todo#/active#/completed" (T-URL-FRAGMENT-REPLACE-1).
    std::string_view fragged = "https://example.dev/todo#/active";
    EXPECT_EQ(Hummingbird::Core::resolve_url(fragged, "#/completed"), "https://example.dev/todo#/completed");
    EXPECT_EQ(Hummingbird::Core::resolve_url(fragged, "#/all"), "https://example.dev/todo#/all");

    // #frag keeps the base query but swaps the fragment; ?query drops both.
    std::string_view queried = "https://example.dev/todo?x=1#/active";
    EXPECT_EQ(Hummingbird::Core::resolve_url(queried, "#/done"), "https://example.dev/todo?x=1#/done");
    EXPECT_EQ(Hummingbird::Core::resolve_url(queried, "?y=2"), "https://example.dev/todo?y=2");

    // A path reference also drops the base's query and fragment.
    EXPECT_EQ(Hummingbird::Core::resolve_url(queried, "other.html"), "https://example.dev/other.html");
}

TEST(UrlTest, ResolveUrlPreservesOpaquePseudoSchemes) {
    // Opaque pseudo-schemes carry no path to join against the base, so they are
    // returned verbatim instead of being mangled into "https://base/javascript:..."
    // (the Hacker News `[-]` toggle bug).
    std::string_view base = "https://news.ycombinator.com/item?id=1";
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "javascript:void(0)"), "javascript:void(0)");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "JavaScript:foo()"), "JavaScript:foo()");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "mailto:a@b.com"), "mailto:a@b.com");
    // A bare host:port href is ambiguous and left to the normal logic (unchanged).
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "vote?id=9"), "https://news.ycombinator.com/vote?id=9");
}

TEST(UrlTest, IsJavascriptUrl) {
    EXPECT_TRUE(Hummingbird::Core::is_javascript_url("javascript:void(0)"));
    EXPECT_TRUE(Hummingbird::Core::is_javascript_url("JavaScript:doThing()"));
    EXPECT_TRUE(Hummingbird::Core::is_javascript_url("  javascript:x"));  // leading space trimmed
    EXPECT_FALSE(Hummingbird::Core::is_javascript_url("https://example.com/javascript:x"));
    EXPECT_FALSE(Hummingbird::Core::is_javascript_url("mailto:a@b.com"));
    EXPECT_FALSE(Hummingbird::Core::is_javascript_url(""));
}

TEST(UrlTest, ParseAbsoluteUrlEndsAuthorityAtQueryAndFragment) {
    // RFC 3986 §3.2: the authority ends at the first '/', '?' or '#'. Ending it
    // only at '/' gave `evil.example?.bank.example` as the host, which
    // domain-matches `bank.example` and so collected bank's cookies for a
    // request the transport sends to evil.example.
    auto query = Hummingbird::Core::parse_absolute_url("https://evil.example?.bank.example");
    ASSERT_TRUE(query.has_value());
    EXPECT_EQ(query->host, "evil.example");
    EXPECT_EQ(query->path, "/?.bank.example");

    auto fragment = Hummingbird::Core::parse_absolute_url("https://evil.example#.bank.example");
    ASSERT_TRUE(fragment.has_value());
    EXPECT_EQ(fragment->host, "evil.example");
    EXPECT_EQ(fragment->path, "/#.bank.example");

    auto with_port = Hummingbird::Core::parse_absolute_url("http://evil.example:8080?x=1");
    ASSERT_TRUE(with_port.has_value());
    EXPECT_EQ(with_port->host, "evil.example");
    ASSERT_TRUE(with_port->port.has_value());
    EXPECT_EQ(*with_port->port, 8080u);
    EXPECT_EQ(with_port->path, "/?x=1");
}

TEST(UrlTest, ParseAbsoluteUrlSkipsUserinfo) {
    // Credentials are accepted and ignored: the host is what follows the LAST
    // '@' of the authority (WHATWG), which is the host the transport contacts.
    // `user@host` used to parse with the '@' inside the host, which then
    // domain-matched nothing the cookie jar or the origin checks expected.
    auto both = Hummingbird::Core::parse_absolute_url("https://user:pass@example.com:8080/p?q#f");
    ASSERT_TRUE(both.has_value());
    EXPECT_EQ(both->host, "example.com");
    ASSERT_TRUE(both->port.has_value());
    EXPECT_EQ(*both->port, 8080);
    EXPECT_EQ(both->path, "/p?q#f");

    auto user_only = Hummingbird::Core::parse_absolute_url("https://bank.example@evil.example/");
    ASSERT_TRUE(user_only.has_value());
    EXPECT_EQ(user_only->host, "evil.example");

    auto two_ats = Hummingbird::Core::parse_absolute_url("https://a@b@example.com/");
    ASSERT_TRUE(two_ats.has_value());
    EXPECT_EQ(two_ats->host, "example.com");

    // Credentials and nothing to send them to.
    EXPECT_FALSE(Hummingbird::Core::parse_absolute_url("https://user:pass@/").has_value());

    // An '@' after the authority is ordinary path or query data, and the
    // authority still ends at '?' (1186b0d): this host is evil.test, not b.
    auto in_path = Hummingbird::Core::parse_absolute_url("https://example.com/@user?mail=a@b.c");
    ASSERT_TRUE(in_path.has_value());
    EXPECT_EQ(in_path->host, "example.com");
    auto in_query = Hummingbird::Core::parse_absolute_url("https://evil.test?x@bank.example/");
    ASSERT_TRUE(in_query.has_value());
    EXPECT_EQ(in_query->host, "evil.test");
}

TEST(UrlTest, StripUrlCredentialsRemovesOnlyTheUserinfo) {
    using Hummingbird::Core::strip_url_credentials;
    EXPECT_EQ(strip_url_credentials("https://user:pass@example.com:8080/a@b?c=d@e#f@g"),
              "https://example.com:8080/a@b?c=d@e#f@g");
    EXPECT_EQ(strip_url_credentials("https://user@example.com"), "https://example.com");
    EXPECT_EQ(strip_url_credentials("https://a@b@example.com/"), "https://example.com/");
    EXPECT_EQ(strip_url_credentials("https://@example.com/"), "https://example.com/");
    // Nothing to strip: returned unchanged.
    EXPECT_EQ(strip_url_credentials("https://example.com/@user"), "https://example.com/@user");
    EXPECT_EQ(strip_url_credentials("https://evil.test?x@bank.example/"), "https://evil.test?x@bank.example/");
    EXPECT_EQ(strip_url_credentials("mailto:someone@example.com"), "mailto:someone@example.com");
    EXPECT_EQ(strip_url_credentials("/relative@path"), "/relative@path");
}

TEST(UrlTest, NormalizeInputUrlDropsCredentials) {
    // The address bar keeps what a browser displays: the URL without them.
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("https://user:pass@example.com/x"), "https://example.com/x");
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("user:pass@example.com/x"), "https://example.com/x");
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("//user@example.com/"), "https://example.com/");
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("mailto:someone@example.com"), "mailto:someone@example.com");
}

TEST(UrlTest, SchemeMustBeValidBeforeTheSeparator) {
    // RFC 3986 §3.1. A relative reference carrying an absolute URL in its
    // query is still relative: Google's result links are `/url?q=https://...`.
    std::string_view base = "https://www.example.com/search?q=x";
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "/url?q=https://target.example/"),
              "https://www.example.com/url?q=https://target.example/");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "go?to=http://target.example/"),
              "https://www.example.com/go?to=http://target.example/");
    EXPECT_FALSE(Hummingbird::Core::parse_absolute_url("/url?q=https://target.example/").has_value());
    // Only the path is dot-segment-normalized; the query is data.
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "/a/../find?path=x/../y//z"),
              "https://www.example.com/find?path=x/../y//z");
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "./?x=1"), "https://www.example.com/?x=1");
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("example.com/?next=https://a.example"),
              "https://example.com/?next=https://a.example");
    // Valid scheme characters still parse.
    auto plus = Hummingbird::Core::parse_absolute_url("view-source+x.y://example.com/");
    ASSERT_TRUE(plus.has_value());
    EXPECT_EQ(plus->scheme, "view-source+x.y");
}

// --- Percent-encoding on parse (URL Standard 1.3, T-URL-PERCENT-ENCODE-1) ---
// The expected strings are the shapes of the WHATWG URL test data
// (urltestdata.json): a URL from a page is percent-encoded per component when
// it is parsed, so what reaches the transport never holds a space, a raw
// non-ASCII byte or a character its component forbids.

namespace {
std::string resolve(std::string_view href) {
    return Hummingbird::Core::resolve_url("http://example.com/dir/page.html", href);
}
}  // namespace

TEST(UrlPercentEncodeTest, ThePathEncodesItsSet) {
    EXPECT_EQ(resolve("/foo bar"), "http://example.com/foo%20bar");
    EXPECT_EQ(resolve("/\"quoted\"<a>"), "http://example.com/%22quoted%22%3Ca%3E");
    EXPECT_EQ(resolve("/a`b{c}d^e"), "http://example.com/a%60b%7Bc%7Dd%5Ee");
    // What the path set leaves alone: sub-delims, ':' '@' '\'' '|' '[' ']'.
    EXPECT_EQ(resolve("/!$&'()*+,;=:@|[]~"), "http://example.com/!$&'()*+,;=:@|[]~");
    // A relative path is encoded as well as an absolute one.
    EXPECT_EQ(resolve("sub dir/x y.css"), "http://example.com/dir/sub%20dir/x%20y.css");
}

TEST(UrlPercentEncodeTest, NonAsciiIsItsUtf8Bytes) {
    // "你好" and "žlutá", spelled as UTF-8 bytes so the literal is the same on
    // every compiler.
    EXPECT_EQ(resolve("/\xE4\xBD\xA0\xE5\xA5\xBD"), "http://example.com/%E4%BD%A0%E5%A5%BD");
    EXPECT_EQ(resolve("/?q=\xC5\xBElut\xC3\xA1"), "http://example.com/?q=%C5%BElut%C3%A1");
}

TEST(UrlPercentEncodeTest, ExistingAndInvalidPercentSequencesAreKept) {
    EXPECT_EQ(resolve("/a%20b%2Fc"), "http://example.com/a%20b%2Fc");
    EXPECT_EQ(resolve("/foo%"), "http://example.com/foo%");
    EXPECT_EQ(resolve("/foo%2"), "http://example.com/foo%2");
    EXPECT_EQ(resolve("/foo%zz?x=%%41"), "http://example.com/foo%zz?x=%%41");
    // "%2Ä": the invalid sequence stays, the letter after it is encoded.
    EXPECT_EQ(resolve("/foo%2\xC3\x84"), "http://example.com/foo%2%C3%84");
}

TEST(UrlPercentEncodeTest, TheQueryEncodesItsSetAndAQuoteOnlyForSpecialSchemes) {
    EXPECT_EQ(resolve("/s?q=a b&x=\"<>\""), "http://example.com/s?q=a%20b&x=%22%3C%3E%22");
    // Kept in a query, though the path encodes them: ? ` { } ^ and '/'.
    EXPECT_EQ(resolve("/s?a=?`{}^/"), "http://example.com/s?a=?`{}^/");
    // The special-query set adds the apostrophe for http(s), ws(s), ftp, file.
    EXPECT_EQ(resolve("/s?q='x'"), "http://example.com/s?q=%27x%27");
    EXPECT_EQ(Hummingbird::Core::resolve_url("sc://host/", "/p?q='x'"), "sc://host/p?q='x'");
    // '+' is data in a URL query; only form serialisation turns spaces into it.
    EXPECT_EQ(resolve("/s?q=a+b"), "http://example.com/s?q=a+b");
}

TEST(UrlPercentEncodeTest, UserinfoEncodesItsSet) {
    EXPECT_EQ(resolve("http://us er:pa ss@host/"), "http://us%20er:pa%20ss@host/");
    // The host follows the LAST '@'; an earlier one is data.
    EXPECT_EQ(resolve("http://a@b:c:d@host/"), "http://a%40b:c%3Ad@host/");
}

TEST(UrlPercentEncodeTest, TabsAndNewlinesAreRemovedFromTheInput) {
    EXPECT_EQ(resolve("/fo\to\nba\r\nr"), "http://example.com/foobar");
    EXPECT_EQ(resolve("\n  /x?y=\t1  "), "http://example.com/x?y=1");
}

TEST(UrlPercentEncodeTest, TheFragmentIsLeftAsWritten) {
    // Narrowed: the fragment set is not applied yet, because the element-id
    // lookup does not percent-decode (T-URL-FRAGMENT-ENCODE-1). The transport
    // never sees a fragment (CurlNetwork::transport_url).
    EXPECT_EQ(resolve("/p?q=a b#x y"), "http://example.com/p?q=a%20b#x y");
}

TEST(UrlPercentEncodeTest, ParsingASerialisedUrlChangesNothing) {
    const std::string once = resolve("/a b/\xC5\xBE?q=\"x y\"&'#f");
    EXPECT_EQ(once, "http://example.com/a%20b/%C5%BE?q=%22x%20y%22&%27#f");
    EXPECT_EQ(Hummingbird::Core::resolve_url("http://other.example/", once), once);
    EXPECT_EQ(Hummingbird::Core::normalize_input_url(once), once);
}

TEST(UrlPercentEncodeTest, OpaqueUrlsAreNotTouched) {
    EXPECT_EQ(resolve("javascript:void(0)"), "javascript:void(0)");
    EXPECT_EQ(resolve("mailto:a b@example.com"), "mailto:a b@example.com");
    EXPECT_EQ(resolve("data:text/plain,a b"), "data:text/plain,a b");
}

TEST(UrlPercentEncodeTest, AddressBarInputIsEncodedToo) {
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("example.com/a b?q=\xC5\xBE"),
              "https://example.com/a%20b?q=%C5%BE");
    EXPECT_EQ(Hummingbird::Core::normalize_input_url("http://example.com/x y"), "http://example.com/x%20y");
}

// DuckDuckGo's bot-check form, captured 2026-12-11 (Gutenberg, S080#1;
// `tests/fixtures/ddg/ddg_challenge.html` on his branch): its action embeds the
// search "kachna žlutá a+b&c" raw. The value below is the attribute as the
// HTML parser hands it over (`&amp;c` already `&c`), verbatim otherwise. Before
// this, the action resolved with its spaces and libcurl refused it ("URL using
// bad/illegal format"), so a search of more than one word could never answer
// the challenge.
TEST(UrlPercentEncodeTest, TheCapturedChallengeActionResolvesToAUrlLibcurlTakes) {
    const std::string_view action =
        "//duckduckgo.com/anomaly.js?sv=html&cc=sre&st=1796991071&gk=0123456789abcdef0123456789abcdef"
        "&p=80dbb8e3c60214dd0db866219aa08550-b264fb3be3d9c41eb2f49e653a8b27e7-cd8ac6dd01bdd22b87d4e618760ca9a4-"
        "2c621ac4c59ac39d8f377f65cbafd221-ff52c2d2cf8c0e166879e2805506e2c9-e976163e46bde46a152eafea79e7fb2d-"
        "c50431538d8e386decb93c02558b3a15-c94c5a99095c2864785429ecefd23668-26d6dc152174a62dd26ffb51ca66a3dc"
        "&q=kachna \xC5\xBElut\xC3\xA1 a+b&c"
        "&o=AAAAAAAAAAAAAAAA%2FAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA%2BAA%0AAAAAAAAAAA%3D%3D%0A&r=euw";
    EXPECT_EQ(Hummingbird::Core::resolve_url("https://html.duckduckgo.com/html/", action),
              "https://duckduckgo.com/anomaly.js?sv=html&cc=sre&st=1796991071&gk=0123456789abcdef0123456789abcdef"
              "&p=80dbb8e3c60214dd0db866219aa08550-b264fb3be3d9c41eb2f49e653a8b27e7-cd8ac6dd01bdd22b87d4e618760ca9a4-"
              "2c621ac4c59ac39d8f377f65cbafd221-ff52c2d2cf8c0e166879e2805506e2c9-e976163e46bde46a152eafea79e7fb2d-"
              "c50431538d8e386decb93c02558b3a15-c94c5a99095c2864785429ecefd23668-26d6dc152174a62dd26ffb51ca66a3dc"
              "&q=kachna%20%C5%BElut%C3%A1%20a+b&c"
              "&o=AAAAAAAAAAAAAAAA%2FAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA%2BAA%0AAAAAAAAAAA%3D%3D%0A"
              "&r=euw");
}
