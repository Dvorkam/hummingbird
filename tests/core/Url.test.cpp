#include "core/utils/Url.h"

#include <gtest/gtest.h>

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

TEST(UrlTest, ParseAbsoluteUrlRefusesUserinfo) {
    // `user:pass@host` already failed (its "port" did not parse); `user@host`
    // used to parse with the '@' inside the host. Both are refused now, so no
    // layer ever sees a host that is not the one the transport would contact.
    EXPECT_FALSE(Hummingbird::Core::parse_absolute_url("https://bank.example@evil.example/").has_value());
    EXPECT_FALSE(Hummingbird::Core::parse_absolute_url("https://user:pass@evil.example/").has_value());
    // An '@' after the authority is ordinary path or query data.
    auto in_path = Hummingbird::Core::parse_absolute_url("https://example.com/@user?mail=a@b.c");
    ASSERT_TRUE(in_path.has_value());
    EXPECT_EQ(in_path->host, "example.com");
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
