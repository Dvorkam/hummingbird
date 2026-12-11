#include "core/net/FetchMetadata.h"

#include <gtest/gtest.h>

#include <string>

#include "core/net/HttpHeaders.h"
#include "core/net/RequestFilter.h"

namespace {
using Hummingbird::Core::accept_language_from_setting;
using Hummingbird::Core::apply_request_metadata;
using Hummingbird::Core::fetch_site_for_hop;
using Hummingbird::Core::FetchSite;
using Hummingbird::Core::HttpHeaders;
using Hummingbird::Core::is_potentially_trustworthy_url;
using Hummingbird::Core::RequestDestination;
using Hummingbird::Core::RequestMetadata;
using Hummingbird::Core::widen_fetch_site;
}  // namespace

// Fetch, "fetch" step 13: the default Accept per destination.
TEST(FetchMetadataTest, DefaultAcceptFollowsTheDestination) {
    using Hummingbird::Core::default_accept;
    EXPECT_EQ(default_accept(RequestDestination::Document),
              "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8");
    EXPECT_EQ(default_accept(RequestDestination::Stylesheet), "text/css,*/*;q=0.1");
    EXPECT_EQ(default_accept(RequestDestination::Image), "image/png,image/svg+xml,image/*;q=0.8,*/*;q=0.5");
    EXPECT_EQ(default_accept(RequestDestination::Script), "*/*");
    EXPECT_EQ(default_accept(RequestDestination::Font), "*/*");
    EXPECT_EQ(default_accept(RequestDestination::Fetch), "*/*");
}

TEST(FetchMetadataTest, SiteIsNoneWhenTheUserOrTheBrowsersOwnPageStartedIt) {
    EXPECT_EQ(fetch_site_for_hop("", "https://example.test/"), FetchSite::None);
    // The bookmarks page is browser UI, not a site.
    EXPECT_EQ(fetch_site_for_hop("about:bookmarks", "https://example.test/"), FetchSite::None);
}

TEST(FetchMetadataTest, SiteComparesOriginThenSchemefulRegistrableDomain) {
    EXPECT_EQ(fetch_site_for_hop("https://example.test/a", "https://example.test/b"), FetchSite::SameOrigin);
    EXPECT_EQ(fetch_site_for_hop("https://www.example.test/", "https://img.example.test/x.png"), FetchSite::SameSite);
    // A different port is another origin on the same site.
    EXPECT_EQ(fetch_site_for_hop("https://example.test/", "https://example.test:8443/"), FetchSite::SameSite);
    EXPECT_EQ(fetch_site_for_hop("https://example.test/", "https://other.test/"), FetchSite::CrossSite);
    // Schemeful: the same host over another scheme is cross-site.
    EXPECT_EQ(fetch_site_for_hop("http://example.test/", "https://example.test/"), FetchSite::CrossSite);
    // An initiator with no tuple origin is opaque, and opaque is cross-site.
    EXPECT_EQ(fetch_site_for_hop("data:text/html,x", "https://example.test/"), FetchSite::CrossSite);
}

TEST(FetchMetadataTest, ARedirectChainOnlyEverWidens) {
    EXPECT_EQ(widen_fetch_site(FetchSite::SameOrigin, FetchSite::SameSite), FetchSite::SameSite);
    EXPECT_EQ(widen_fetch_site(FetchSite::SameSite, FetchSite::CrossSite), FetchSite::CrossSite);
    // Leaving and coming back is still cross-site.
    EXPECT_EQ(widen_fetch_site(FetchSite::CrossSite, FetchSite::SameOrigin), FetchSite::CrossSite);
    EXPECT_EQ(widen_fetch_site(FetchSite::None, FetchSite::None), FetchSite::None);
}

TEST(FetchMetadataTest, OnlyHttpsAndLoopbackArePotentiallyTrustworthy) {
    EXPECT_TRUE(is_potentially_trustworthy_url("https://example.test/"));
    EXPECT_TRUE(is_potentially_trustworthy_url("http://127.0.0.1:8766/html/"));
    EXPECT_TRUE(is_potentially_trustworthy_url("http://localhost/"));
    EXPECT_TRUE(is_potentially_trustworthy_url("http://app.localhost:3000/"));
    EXPECT_FALSE(is_potentially_trustworthy_url("http://example.test/"));
    EXPECT_FALSE(is_potentially_trustworthy_url("http://127.example.test/"));
    EXPECT_FALSE(is_potentially_trustworthy_url("http://1270.0.0.1/"));
    EXPECT_FALSE(is_potentially_trustworthy_url("http://notlocalhost/"));
    EXPECT_FALSE(is_potentially_trustworthy_url("about:bookmarks"));
}

TEST(FetchMetadataTest, AcceptLanguageWeightsTagsInOrder) {
    EXPECT_EQ(accept_language_from_setting("en"), "en");
    EXPECT_EQ(accept_language_from_setting("cs-CZ, cs ,en"), "cs-CZ,cs;q=0.9,en;q=0.8");
    // A repeated tag is sent once.
    EXPECT_EQ(accept_language_from_setting("cs,en,cs"), "cs,en;q=0.9");
    // Never q=0, which would mean "not acceptable".
    EXPECT_EQ(accept_language_from_setting("a,b,c,d,e,f,g,h,i,j,k,l"),
              "a,b;q=0.9,c;q=0.8,d;q=0.7,e;q=0.6,f;q=0.5,g;q=0.4,h;q=0.3,i;q=0.2,j;q=0.1,k;q=0.1,l;q=0.1");
}

TEST(FetchMetadataTest, AMalformedLanguageSettingFallsBackToTheDefault) {
    // Nothing from a setting reaches the wire unless it is a list of tags: a
    // CR/LF here would otherwise be a header injection.
    EXPECT_EQ(accept_language_from_setting(""), "en");
    EXPECT_EQ(accept_language_from_setting("cs,"), "en");
    EXPECT_EQ(accept_language_from_setting("cs;q=1"), "en");
    EXPECT_EQ(accept_language_from_setting("en\r\nX-Injected: 1"), "en");
    EXPECT_EQ(accept_language_from_setting("toolongsubtag"), "en");
}

TEST(FetchMetadataTest, AHopThatIsNotTrustworthyLosesTheSecFetchSetButKeepsAccept) {
    HttpHeaders headers;
    RequestMetadata metadata;
    metadata.destination = RequestDestination::Document;
    metadata.url = "https://example.test/";
    metadata.site = FetchSite::None;
    metadata.user_activated = true;
    metadata.accept_language = "en";
    apply_request_metadata(headers, metadata);
    ASSERT_EQ(headers.get("Sec-Fetch-User"), "?1");

    // The same header list reused for the next hop, as a redirect does.
    metadata.url = "http://example.test/";
    apply_request_metadata(headers, metadata);
    EXPECT_FALSE(headers.contains("Sec-Fetch-Dest"));
    EXPECT_FALSE(headers.contains("Sec-Fetch-Mode"));
    EXPECT_FALSE(headers.contains("Sec-Fetch-Site"));
    EXPECT_FALSE(headers.contains("Sec-Fetch-User"));
    EXPECT_EQ(headers.get("Accept"), "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8");
    EXPECT_EQ(headers.get("Accept-Language"), "en");
}
