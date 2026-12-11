#include "core/net/Referrer.h"

#include <gtest/gtest.h>

#include <initializer_list>
#include <string>

#include "core/net/HttpHeaders.h"

using Hummingbird::Core::compute_origin_header;
using Hummingbird::Core::compute_referrer_header;

// Same origin: the full URL, minus the fragment. This is the case HN's comment
// POST depends on — item page and /comment share an origin.
TEST(ReferrerTest, SameOriginSendsFullUrlWithoutFragment) {
    auto referer = compute_referrer_header("https://news.ycombinator.com/item?id=42#c1",
                                           "https://news.ycombinator.com/comment");
    ASSERT_TRUE(referer.has_value());
    EXPECT_EQ(*referer, "https://news.ycombinator.com/item?id=42");
}

// Same origin includes the query string (only the fragment is stripped).
TEST(ReferrerTest, SameOriginKeepsQuery) {
    auto referer = compute_referrer_header("https://example.dev/a?x=1", "https://example.dev/b");
    ASSERT_TRUE(referer.has_value());
    EXPECT_EQ(*referer, "https://example.dev/a?x=1");
}

// Cross origin: origin only, no path — the strict-origin-when-cross-origin
// default. The path of the source page is not leaked to another site.
TEST(ReferrerTest, CrossOriginSendsOriginOnly) {
    auto referer = compute_referrer_header("https://example.dev/secret/path", "https://other.dev/x");
    ASSERT_TRUE(referer.has_value());
    EXPECT_EQ(*referer, "https://example.dev/");
}

// A different port is a different origin, so it degrades to origin-only too, and
// the port is preserved in the emitted origin.
TEST(ReferrerTest, DifferentPortIsCrossOrigin) {
    auto referer = compute_referrer_header("https://example.dev:8443/page", "https://example.dev/x");
    ASSERT_TRUE(referer.has_value());
    EXPECT_EQ(*referer, "https://example.dev:8443/");
}

// TLS downgrade: a secure page must never reveal even its origin to an insecure
// destination.
TEST(ReferrerTest, HttpsToHttpSendsNothing) {
    EXPECT_FALSE(compute_referrer_header("https://example.dev/page", "http://example.dev/x").has_value());
}

// http -> https is not a downgrade; it degrades to origin-only (cross origin by
// scheme) but is still sent.
TEST(ReferrerTest, HttpToHttpsSendsOrigin) {
    auto referer = compute_referrer_header("http://example.dev/page", "https://example.dev/x");
    ASSERT_TRUE(referer.has_value());
    EXPECT_EQ(*referer, "http://example.dev/");
}

// A user-initiated navigation (address bar / bookmark / history) has no
// initiating document, so it carries no referrer.
TEST(ReferrerTest, EmptySourceSendsNothing) {
    EXPECT_FALSE(compute_referrer_header("", "https://example.dev/x").has_value());
}

// A source with no tuple origin (non-web scheme) cannot be a referrer.
TEST(ReferrerTest, NonWebSourceSendsNothing) {
    EXPECT_FALSE(compute_referrer_header("about:bookmarks", "https://example.dev/x").has_value());
    EXPECT_FALSE(compute_referrer_header("file:///C:/secret.txt", "https://example.dev/x").has_value());
}

// Origin is the serialized origin with NO trailing slash (unlike a cross-origin
// Referer), and it carries no path regardless of the source URL's path.
TEST(OriginHeaderTest, SerializesOriginWithoutTrailingSlashOrPath) {
    auto origin = compute_origin_header("https://news.ycombinator.com/item?id=42");
    ASSERT_TRUE(origin.has_value());
    EXPECT_EQ(*origin, "https://news.ycombinator.com");
}

TEST(OriginHeaderTest, KeepsNonDefaultPort) {
    auto origin = compute_origin_header("http://example.dev:8080/page");
    ASSERT_TRUE(origin.has_value());
    EXPECT_EQ(*origin, "http://example.dev:8080");
}

TEST(OriginHeaderTest, NoTupleOriginYieldsNothing) {
    EXPECT_FALSE(compute_origin_header("").has_value());
    EXPECT_FALSE(compute_origin_header("about:bookmarks").has_value());
}

// --- Referrer-Policy (S073, unit 2) -------------------------------------------

namespace {
using Hummingbird::Core::compute_request_origin_header;
using Hummingbird::Core::HttpHeaders;
using Hummingbird::Core::parse_meta_referrer_content;
using Hummingbird::Core::parse_referrer_policy_header;
using Hummingbird::Core::ReferrerPolicy;

constexpr const char* kSource = "https://html.duckduckgo.com/html/?q=secret#results";
constexpr const char* kFull = "https://html.duckduckgo.com/html/?q=secret";
constexpr const char* kOriginOnly = "https://html.duckduckgo.com/";
constexpr const char* kSameOrigin = "https://html.duckduckgo.com/html/";
constexpr const char* kCrossOrigin = "https://example.dev/landing";
constexpr const char* kDowngrade = "http://example.dev/landing";

std::string referer(const char* target, ReferrerPolicy policy) {
    return compute_referrer_header(kSource, target, policy).value_or("(none)");
}
}  // namespace

// Referrer Policy §8.3, one row per policy: same-origin, cross-origin, downgrade.
TEST(ReferrerPolicyTest, EachPolicyRevealsExactlyWhatItSays) {
    struct Row {
        ReferrerPolicy policy;
        const char* same_origin;
        const char* cross_origin;
        const char* downgrade;
    };
    const Row rows[] = {
        {ReferrerPolicy::NoReferrer, "(none)", "(none)", "(none)"},
        {ReferrerPolicy::NoReferrerWhenDowngrade, kFull, kFull, "(none)"},
        {ReferrerPolicy::SameOrigin, kFull, "(none)", "(none)"},
        {ReferrerPolicy::Origin, kOriginOnly, kOriginOnly, kOriginOnly},
        {ReferrerPolicy::StrictOrigin, kOriginOnly, kOriginOnly, "(none)"},
        {ReferrerPolicy::OriginWhenCrossOrigin, kFull, kOriginOnly, kOriginOnly},
        {ReferrerPolicy::StrictOriginWhenCrossOrigin, kFull, kOriginOnly, "(none)"},
        {ReferrerPolicy::UnsafeUrl, kFull, kFull, kFull},
    };
    for (const Row& row : rows) {
        const auto name = Hummingbird::Core::to_string(row.policy);
        EXPECT_EQ(referer(kSameOrigin, row.policy), row.same_origin) << name;
        EXPECT_EQ(referer(kCrossOrigin, row.policy), row.cross_origin) << name;
        EXPECT_EQ(referer(kDowngrade, row.policy), row.downgrade) << name;
    }
}

TEST(ReferrerPolicyTest, TheDefaultIsStrictOriginWhenCrossOrigin) {
    EXPECT_EQ(Hummingbird::Core::kDefaultReferrerPolicy, ReferrerPolicy::StrictOriginWhenCrossOrigin);
    EXPECT_EQ(compute_referrer_header(kSource, kCrossOrigin).value_or("(none)"), kOriginOnly);
    EXPECT_EQ(compute_referrer_header(kSource, kDowngrade).value_or("(none)"), "(none)");
}

// No policy turns a user-initiated navigation or an opaque source into a referrer.
TEST(ReferrerPolicyTest, UnsafeUrlStillHasNothingToSayWithoutASource) {
    EXPECT_FALSE(compute_referrer_header("", kCrossOrigin, ReferrerPolicy::UnsafeUrl).has_value());
    EXPECT_FALSE(compute_referrer_header("about:bookmarks", kCrossOrigin, ReferrerPolicy::UnsafeUrl).has_value());
}

TEST(ReferrerPolicyTest, AnOverlongUrlIsReducedToItsOrigin) {
    const std::string source = "https://example.dev/p?" + std::string(5000, 'a');
    EXPECT_EQ(compute_referrer_header(source, "https://example.dev/x", ReferrerPolicy::UnsafeUrl).value_or(""),
              "https://example.dev/");
}

// The header DuckDuckGo really sends, and the shapes §8.1 has to cope with.
TEST(ReferrerPolicyTest, TheHeaderIsReadAsTheLastKnownToken) {
    const auto parse = [](std::initializer_list<const char*> values) {
        HttpHeaders headers;
        for (const char* value : values) headers.add("Referrer-Policy", value);
        return parse_referrer_policy_header(headers);
    };
    EXPECT_EQ(parse({"origin"}), ReferrerPolicy::Origin);
    EXPECT_EQ(parse({"Origin"}), ReferrerPolicy::Origin);
    // A fallback list: the later token a client understands wins.
    EXPECT_EQ(parse({"no-referrer, strict-origin-when-cross-origin"}), ReferrerPolicy::StrictOriginWhenCrossOrigin);
    // An unknown token is skipped, not treated as "reset to default".
    EXPECT_EQ(parse({"no-referrer, some-future-policy"}), ReferrerPolicy::NoReferrer);
    EXPECT_EQ(parse({"same-origin", "origin"}), ReferrerPolicy::Origin);
    EXPECT_FALSE(parse({"bogus"}).has_value());
    EXPECT_FALSE(parse({""}).has_value());
    EXPECT_FALSE(parse({}).has_value());
}

// DuckDuckGo's `<meta name="referrer" content="origin" />`, and HTML's legacy keywords.
TEST(ReferrerPolicyTest, MetaContentAcceptsPolicyTokensAndTheLegacyKeywords) {
    EXPECT_EQ(parse_meta_referrer_content("origin"), ReferrerPolicy::Origin);
    EXPECT_EQ(parse_meta_referrer_content(" No-Referrer "), ReferrerPolicy::NoReferrer);
    EXPECT_EQ(parse_meta_referrer_content("never"), ReferrerPolicy::NoReferrer);
    EXPECT_EQ(parse_meta_referrer_content("always"), ReferrerPolicy::UnsafeUrl);
    EXPECT_EQ(parse_meta_referrer_content("default"), ReferrerPolicy::StrictOriginWhenCrossOrigin);
    EXPECT_EQ(parse_meta_referrer_content("origin-when-crossorigin"), ReferrerPolicy::OriginWhenCrossOrigin);
    EXPECT_FALSE(parse_meta_referrer_content("").has_value());
    EXPECT_FALSE(parse_meta_referrer_content("origin, no-referrer").has_value());
}

// Fetch, "serializing a request origin": a form POST's Origin is withheld as
// "null" exactly where the policy withholds the referrer altogether.
TEST(ReferrerPolicyTest, AFormPostOriginIsNullWhereThePolicyWithholdsTheReferrer) {
    const auto origin = [](const char* target, ReferrerPolicy policy) {
        return compute_request_origin_header(kSource, target, policy).value_or("(none)");
    };
    const char* kOrigin = "https://html.duckduckgo.com";
    EXPECT_EQ(origin(kSameOrigin, ReferrerPolicy::Origin), kOrigin);
    EXPECT_EQ(origin(kDowngrade, ReferrerPolicy::Origin), kOrigin);
    EXPECT_EQ(origin(kSameOrigin, ReferrerPolicy::NoReferrer), "null");
    EXPECT_EQ(origin(kCrossOrigin, ReferrerPolicy::StrictOriginWhenCrossOrigin), kOrigin);
    EXPECT_EQ(origin(kDowngrade, ReferrerPolicy::StrictOriginWhenCrossOrigin), "null");
    EXPECT_EQ(origin(kDowngrade, ReferrerPolicy::StrictOrigin), "null");
    EXPECT_EQ(origin(kDowngrade, ReferrerPolicy::NoReferrerWhenDowngrade), "null");
    EXPECT_EQ(origin(kSameOrigin, ReferrerPolicy::SameOrigin), kOrigin);
    EXPECT_EQ(origin(kCrossOrigin, ReferrerPolicy::SameOrigin), "null");
    EXPECT_EQ(origin(kDowngrade, ReferrerPolicy::UnsafeUrl), kOrigin);
    EXPECT_FALSE(compute_request_origin_header("about:bookmarks", kSameOrigin, ReferrerPolicy::Origin).has_value());
}
