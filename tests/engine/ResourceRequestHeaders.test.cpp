// The request headers each kind of request carries (S073, unit 1): Accept per
// destination, Accept-Language, and the Fetch Metadata set. Every case drives
// the real ResourceLoader — and through it the real request planner — against
// a transport that records exactly what it was handed, and asserts the WHOLE
// header set, so a header that appears or disappears fails a test by name.
#include <gtest/gtest.h>

#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/dom/Element.h"
#include "core/net/BrowserIdentity.h"
#include "core/net/HttpHeaders.h"
#include "core/net/Referrer.h"
#include "core/platform_api/INetwork.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "core/platform_api/ScriptFetch.h"
#include "engine/resources/ResourceLoader.h"
#include "engine/tab/NavigationSource.h"
#include "layout/RenderObject.h"
#include "test_utils/HeadlessTabHarness.h"

namespace {
using Hummingbird::NetworkRequestOptions;
using Hummingbird::NetworkResponse;
using Hummingbird::ScriptFetchRequest;
using Hummingbird::ScriptFetchResponse;
using Hummingbird::Engine::ResourceLoader;

using HeaderSet = std::map<std::string, std::string>;

constexpr const char* kDocumentAccept = "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8";

// Records every request and answers from a small script: 200 "ok" unless a URL
// was given a redirect or response headers.
class RecordingNetwork final : public Hummingbird::INetwork {
public:
    struct Request {
        std::string url;
        std::string method;
        HeaderSet headers;
    };

    void redirect(const std::string& from, const std::string& to, long status = 302) {
        redirects_[from] = {to, status};
    }
    void set_response_headers(Hummingbird::Core::HttpHeaders headers) { response_headers_ = std::move(headers); }
    // Headers one URL answers with, in place of the shared ones.
    void set_response_headers_for(const std::string& url, Hummingbird::Core::HttpHeaders headers) {
        headers_for_[url] = std::move(headers);
    }
    // The body one URL answers with, in place of "ok".
    void set_body_for(const std::string& url, std::string body) { bodies_[url] = std::move(body); }
    // From now on the transport cannot reach this URL at all.
    void fail(const std::string& url) { unreachable_.insert(url); }

    void get(const std::string& url, std::function<void(NetworkResponse)> callback,
             const NetworkRequestOptions& options = {}) override {
        request(url, "GET", {}, std::move(callback), options);
    }
    void post(const std::string& url, std::string_view body, std::function<void(NetworkResponse)> callback,
              const NetworkRequestOptions& options = {}) override {
        request(url, "POST", body, std::move(callback), options);
    }
    void request(const std::string& url, std::string_view method, std::string_view,
                 std::function<void(NetworkResponse)> callback, const NetworkRequestOptions& options = {}) override {
        Request seen{url, std::string(method), {}};
        for (const auto& field : options.headers.fields()) {
            // A duplicate would be silently merged by the map; make it loud.
            EXPECT_EQ(seen.headers.count(field.name), 0u) << "duplicate request header " << field.name;
            seen.headers[field.name] = field.value;
        }
        requests.push_back(std::move(seen));

        NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        if (unreachable_.count(url) != 0) {
            response.error = Hummingbird::NetworkError::CurlError;
            if (callback) callback(std::move(response));
            return;
        }
        const auto own = headers_for_.find(url);
        response.headers = own != headers_for_.end() ? own->second : response_headers_;
        if (auto hop = redirects_.find(url); hop != redirects_.end()) {
            response.status = hop->second.second;
            response.headers.add("Location", hop->second.first);
        } else {
            response.status = 200;
            const auto body = bodies_.find(url);
            response.body = body != bodies_.end() ? body->second : "ok";
        }
        if (callback) callback(std::move(response));
    }
    void shutdown() override {}

    std::vector<Request> requests;

private:
    std::unordered_map<std::string, std::pair<std::string, long>> redirects_;
    Hummingbird::Core::HttpHeaders response_headers_;
    std::unordered_map<std::string, Hummingbird::Core::HttpHeaders> headers_for_;
    std::unordered_map<std::string, std::string> bodies_;
    std::unordered_set<std::string> unreachable_;
};

Hummingbird::Core::HttpHeaders referrer_policy(std::string_view value) {
    Hummingbird::Core::HttpHeaders headers;
    headers.add("Referrer-Policy", value);
    return headers;
}

struct Fixture {
    RecordingNetwork* network = nullptr;
    std::unique_ptr<ResourceLoader> loader;

    Fixture() {
        auto owned = std::make_unique<RecordingNetwork>();
        network = owned.get();
        loader = std::make_unique<ResourceLoader>(std::move(owned), nullptr, nullptr, nullptr);
        // Pinned: the process default follows HB_ACCEPT_LANGUAGE, and these
        // tests are about which requests carry the value, not what it is.
        loader->set_accept_language("cs,en;q=0.9");
    }
};

// The identity headers an https request carries, read from their owner rather
// than repeated here: these tests must not start failing on a version bump.
HeaderSet with_identity(HeaderSet headers) {
    for (const auto& header :
         Hummingbird::Core::identity_headers(Hummingbird::Core::IdentityMode::Transparent, /*secure*/ true)) {
        headers[header.name] = header.value;
    }
    return headers;
}

HeaderSet with_insecure_identity(HeaderSet headers) {
    for (const auto& header :
         Hummingbird::Core::identity_headers(Hummingbird::Core::IdentityMode::Transparent, /*secure*/ false)) {
        headers[header.name] = header.value;
    }
    return headers;
}
}  // namespace

// --- navigations --------------------------------------------------------------

TEST(ResourceRequestHeadersTest, AnAddressBarNavigationIsADocumentRequestFromNoSite) {
    Fixture fx;
    fx.loader->navigate("https://html.duckduckgo.com/html/");

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", kDocumentAccept},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Sec-Fetch-Dest", "document"},
                                                   {"Sec-Fetch-Mode", "navigate"},
                                                   {"Sec-Fetch-Site", "none"},
                                                   {"Sec-Fetch-User", "?1"},
                                               }));
}

// The reported request: the search form on https://html.duckduckgo.com/html/
// POSTed back to the same URL by pressing Enter.
TEST(ResourceRequestHeadersTest, ASameOriginFormPostByTheUserSaysSo) {
    Fixture fx;
    ResourceLoader::DocumentRequest request{};
    request.method = ResourceLoader::DocumentRequest::Method::Post;
    request.body = "q=kachna+%C5%BElut%C3%A1+a%2Bb%26c&b=";
    request.content_type = "application/x-www-form-urlencoded";
    request.initiator_host = "html.duckduckgo.com";
    request.initiator_url = "https://html.duckduckgo.com/html/";
    request.user_activated = true;
    fx.loader->navigate("https://html.duckduckgo.com/html/", request);

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].method, "POST");
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", kDocumentAccept},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Origin", "https://html.duckduckgo.com"},
                                                   {"Referer", "https://html.duckduckgo.com/html/"},
                                                   {"Sec-Fetch-Dest", "document"},
                                                   {"Sec-Fetch-Mode", "navigate"},
                                                   {"Sec-Fetch-Site", "same-origin"},
                                                   {"Sec-Fetch-User", "?1"},
                                               }));
}

TEST(ResourceRequestHeadersTest, ANavigationWithoutAUserGestureDoesNotClaimOne) {
    Fixture fx;
    ResourceLoader::DocumentRequest request{};
    request.initiator_host = "example.test";
    request.initiator_url = "https://example.test/page";
    // user_activated left at its default: false.
    fx.loader->navigate("https://other.test/landing", request);

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", kDocumentAccept},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Referer", "https://example.test/"},
                                                   {"Sec-Fetch-Dest", "document"},
                                                   {"Sec-Fetch-Mode", "navigate"},
                                                   {"Sec-Fetch-Site", "cross-site"},
                                               }));
}

TEST(ResourceRequestHeadersTest, ALinkToASiblingHostIsSameSite) {
    Fixture fx;
    ResourceLoader::DocumentRequest request{};
    request.initiator_host = "www.example.test";
    request.initiator_url = "https://www.example.test/";
    request.user_activated = true;
    fx.loader->navigate("https://news.example.test/", request);

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Sec-Fetch-Site"), "same-site");
    EXPECT_EQ(fx.network->requests[0].headers.at("Sec-Fetch-User"), "?1");
}

// A bookmark clicked on about:bookmarks: the initiator is the browser's own
// page, so there is no site to report — the path the reported search started on.
TEST(ResourceRequestHeadersTest, AClickOnTheBookmarksPageComesFromNoSite) {
    Fixture fx;
    ResourceLoader::DocumentRequest request{};
    request.initiator_url = "about:bookmarks";
    request.user_activated = true;
    fx.loader->navigate("https://html.duckduckgo.com/html/", request);

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", kDocumentAccept},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Sec-Fetch-Dest", "document"},
                                                   {"Sec-Fetch-Mode", "navigate"},
                                                   {"Sec-Fetch-Site", "none"},
                                                   {"Sec-Fetch-User", "?1"},
                                               }));
}

// Fetch Metadata is only sent to potentially trustworthy URLs; Accept and
// Accept-Language are not secrets and go everywhere.
TEST(ResourceRequestHeadersTest, APlainHttpNavigationCarriesNoFetchMetadata) {
    Fixture fx;
    fx.loader->navigate("http://example.test/");

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_insecure_identity({
                                                   {"Accept", kDocumentAccept},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                               }));
}

TEST(ResourceRequestHeadersTest, LoopbackHttpIsTrustworthy) {
    Fixture fx;
    fx.loader->navigate("http://127.0.0.1:8766/html/");

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_insecure_identity({
                                                   {"Accept", kDocumentAccept},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Sec-Fetch-Dest", "document"},
                                                   {"Sec-Fetch-Mode", "navigate"},
                                                   {"Sec-Fetch-Site", "none"},
                                                   {"Sec-Fetch-User", "?1"},
                                               }));
}

// --- redirects ----------------------------------------------------------------

TEST(ResourceRequestHeadersTest, AChainThatLeavesTheSiteStaysCrossSiteWhenItReturns) {
    Fixture fx;
    fx.network->redirect("https://example.test/out", "https://tracker.test/bounce");
    fx.network->redirect("https://tracker.test/bounce", "https://example.test/landed");
    ResourceLoader::DocumentRequest request{};
    request.initiator_host = "example.test";
    request.initiator_url = "https://example.test/page";
    request.user_activated = true;
    fx.loader->navigate("https://example.test/out", request);

    ASSERT_EQ(fx.network->requests.size(), 3u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Sec-Fetch-Site"), "same-origin");
    EXPECT_EQ(fx.network->requests[1].headers.at("Sec-Fetch-Site"), "cross-site");
    EXPECT_EQ(fx.network->requests[2].url, "https://example.test/landed");
    EXPECT_EQ(fx.network->requests[2].headers.at("Sec-Fetch-Site"), "cross-site");
    EXPECT_EQ(fx.network->requests[2].headers.at("Sec-Fetch-User"), "?1");
}

TEST(ResourceRequestHeadersTest, AUserNavigationStaysFromNoSiteAcrossARedirect) {
    Fixture fx;
    fx.network->redirect("https://duckduckgo.com/html", "https://html.duckduckgo.com/html/", 301);
    fx.loader->navigate("https://duckduckgo.com/html");

    ASSERT_EQ(fx.network->requests.size(), 2u);
    EXPECT_EQ(fx.network->requests[1].headers.at("Sec-Fetch-Site"), "none");
}

TEST(ResourceRequestHeadersTest, ADowngradeRedirectDropsTheFetchMetadataOfTheFirstHop) {
    Fixture fx;
    fx.network->redirect("https://example.test/", "http://example.test/plain");
    fx.loader->navigate("https://example.test/");

    ASSERT_EQ(fx.network->requests.size(), 2u);
    EXPECT_EQ(fx.network->requests[0].headers.count("Sec-Fetch-Site"), 1u);
    EXPECT_EQ(fx.network->requests[1].headers, with_insecure_identity({
                                                   {"Accept", kDocumentAccept},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                               }));
}

// --- subresources, through the real request planner -----------------------------

TEST(ResourceRequestHeadersTest, AStylesheetAsksForCss) {
    Fixture fx;
    fx.loader->request_stylesheets({"/dist/h.css"}, "https://html.duckduckgo.com/html/");

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", "text/css,*/*;q=0.1"},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Referer", "https://html.duckduckgo.com/html/"},
                                                   {"Sec-Fetch-Dest", "style"},
                                                   {"Sec-Fetch-Mode", "no-cors"},
                                                   {"Sec-Fetch-Site", "same-origin"},
                                               }));
}

TEST(ResourceRequestHeadersTest, AnImageFromASiblingHostAsksForImages) {
    Fixture fx;
    fx.loader->request_images({"https://duckduckgo.com/assets/logo_homepage.normal.v109.svg"},
                              "https://html.duckduckgo.com/html/");

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", "image/png,image/svg+xml,image/*;q=0.8,*/*;q=0.5"},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Referer", "https://html.duckduckgo.com/"},
                                                   {"Sec-Fetch-Dest", "image"},
                                                   {"Sec-Fetch-Mode", "no-cors"},
                                                   {"Sec-Fetch-Site", "same-site"},
                                               }));
}

TEST(ResourceRequestHeadersTest, AThirdPartyScriptIsCrossSite) {
    Fixture fx;
    fx.loader->request_scripts({"https://cdn.other.test/app.js"}, "https://example.test/index.html");

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", "*/*"},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Referer", "https://example.test/"},
                                                   {"Sec-Fetch-Dest", "script"},
                                                   {"Sec-Fetch-Mode", "no-cors"},
                                                   {"Sec-Fetch-Site", "cross-site"},
                                               }));
}

// `no-cors` is what the loader does with a font today, not what CSS Fonts asks
// for (T-NET-FONT-CORS-1). This test changes with the behaviour, not before it.
TEST(ResourceRequestHeadersTest, AFontReportsTheModeItIsActuallyLoadedIn) {
    Fixture fx;
    fx.loader->request_fonts({"/fonts/body.woff2"}, "https://example.test/index.html");

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", "*/*"},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Referer", "https://example.test/index.html"},
                                                   {"Sec-Fetch-Dest", "font"},
                                                   {"Sec-Fetch-Mode", "no-cors"},
                                                   {"Sec-Fetch-Site", "same-origin"},
                                               }));
}

// --- fetch() ------------------------------------------------------------------

TEST(ResourceRequestHeadersTest, AScriptFetchHasTheEmptyDestinationInCorsMode) {
    Fixture fx;
    ScriptFetchRequest request;
    request.url = "https://example.test/api/news";
    fx.loader->fetch_for_script(request, "https://example.test/index.html", [](ScriptFetchResponse) {});

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", "*/*"},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Referer", "https://example.test/index.html"},
                                                   {"Sec-Fetch-Dest", "empty"},
                                                   {"Sec-Fetch-Mode", "cors"},
                                                   {"Sec-Fetch-Site", "same-origin"},
                                               }));
}

// Accept and Accept-Language are CORS-safelisted: a page may set them on its
// own request, and the engine's defaults must not replace what it chose. The
// Sec-Fetch set is not the page's to write.
TEST(ResourceRequestHeadersTest, AScriptFetchKeepsTheAcceptHeadersThePageSet) {
    Fixture fx;
    ScriptFetchRequest request;
    request.url = "https://example.test/api/news";
    request.headers.add("Accept", "application/json");
    request.headers.add("Accept-Language", "de");
    request.headers.add("Sec-Fetch-Site", "none");
    request.headers.add("Sec-Fetch-User", "?1");
    fx.loader->fetch_for_script(request, "https://example.test/index.html", [](ScriptFetchResponse) {});

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", "application/json"},
                                                   {"Accept-Language", "de"},
                                                   {"Referer", "https://example.test/index.html"},
                                                   {"Sec-Fetch-Dest", "empty"},
                                                   {"Sec-Fetch-Mode", "cors"},
                                                   {"Sec-Fetch-Site", "same-origin"},
                                               }));
}

TEST(ResourceRequestHeadersTest, ACrossOriginScriptFetchIsCrossSiteAndItsPreflightSaysTheSame) {
    Fixture fx;
    Hummingbird::Core::HttpHeaders allow;
    allow.add("Access-Control-Allow-Origin", "https://example.test");
    allow.add("Access-Control-Allow-Methods", "DELETE");
    fx.network->set_response_headers(allow);

    ScriptFetchRequest request;
    request.url = "https://api.other.test/items/1";
    request.method = "DELETE";
    fx.loader->fetch_for_script(request, "https://example.test/index.html", [](ScriptFetchResponse) {});

    ASSERT_EQ(fx.network->requests.size(), 2u);
    EXPECT_EQ(fx.network->requests[0].method, "OPTIONS");
    EXPECT_EQ(fx.network->requests[0].headers, with_identity({
                                                   {"Accept", "*/*"},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Access-Control-Request-Method", "DELETE"},
                                                   {"Origin", "https://example.test"},
                                                   {"Referer", "https://example.test/"},
                                                   {"Sec-Fetch-Dest", "empty"},
                                                   {"Sec-Fetch-Mode", "cors"},
                                                   {"Sec-Fetch-Site", "cross-site"},
                                               }));
    EXPECT_EQ(fx.network->requests[1].method, "DELETE");
    EXPECT_EQ(fx.network->requests[1].headers, with_identity({
                                                   {"Accept", "*/*"},
                                                   {"Accept-Language", "cs,en;q=0.9"},
                                                   {"Origin", "https://example.test"},
                                                   {"Referer", "https://example.test/"},
                                                   {"Sec-Fetch-Dest", "empty"},
                                                   {"Sec-Fetch-Mode", "cors"},
                                                   {"Sec-Fetch-Site", "cross-site"},
                                               }));
}

// --- the Accept-Language setting -------------------------------------------------

TEST(ResourceRequestHeadersTest, AnEmptyLanguageSettingSendsNoHeader) {
    Fixture fx;
    fx.loader->set_accept_language("");
    fx.loader->navigate("https://example.test/");

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers.count("Accept-Language"), 0u);
}

TEST(ResourceRequestHeadersTest, ALoaderStartsWithTheProcessDefaultLanguage) {
    auto owned = std::make_unique<RecordingNetwork>();
    auto* network = owned.get();
    ResourceLoader loader(std::move(owned), nullptr, nullptr, nullptr);
    loader.navigate("https://example.test/");

    ASSERT_EQ(network->requests.size(), 1u);
    EXPECT_EQ(network->requests[0].headers.at("Accept-Language"), Hummingbird::Core::default_accept_language());
    EXPECT_FALSE(Hummingbird::Core::default_accept_language().empty());
}

// --- Referrer-Policy (S073, unit 2) ---------------------------------------------
//
// The reported page: https://html.duckduckgo.com/html/ answers with
// `Referrer-Policy: origin`. Every request that document then initiates may
// name its origin and nothing more — including a same-origin one, which under
// the default policy would carry the full URL.

namespace {
constexpr const char* kDdg = "https://html.duckduckgo.com/html/";

// Loads the DuckDuckGo page with the policy header it really sends.
void load_ddg(Fixture& fx) {
    fx.network->set_response_headers_for(kDdg, referrer_policy("origin"));
    fx.loader->navigate(kDdg);
    fx.network->requests.clear();
}

ResourceLoader::DocumentRequest search_post() {
    ResourceLoader::DocumentRequest request{};
    request.method = ResourceLoader::DocumentRequest::Method::Post;
    request.body = "q=kachna+%C5%BElut%C3%A1+a%2Bb%26c&b=";
    request.content_type = "application/x-www-form-urlencoded";
    request.initiator_host = "html.duckduckgo.com";
    request.initiator_url = kDdg;
    request.user_activated = true;
    return request;
}
}  // namespace

TEST(ReferrerPolicyLoaderTest, TheSearchPostFromAnOriginPolicyPageNamesOnlyTheOrigin) {
    Fixture fx;
    load_ddg(fx);
    fx.loader->navigate(kDdg, search_post());

    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].method, "POST");
    EXPECT_EQ(fx.network->requests[0].headers.at("Referer"), "https://html.duckduckgo.com/");
    EXPECT_EQ(fx.network->requests[0].headers.at("Origin"), "https://html.duckduckgo.com");
}

TEST(ReferrerPolicyLoaderTest, SubresourcesAndFetchesOfThatPageFollowItsPolicy) {
    Fixture fx;
    load_ddg(fx);
    fx.loader->request_stylesheets({"/dist/h.css"}, kDdg);
    fx.loader->request_images({"https://duckduckgo.com/assets/loupe_white.png"}, kDdg);
    ScriptFetchRequest request;
    request.url = "https://html.duckduckgo.com/api";
    fx.loader->fetch_for_script(request, kDdg, [](ScriptFetchResponse) {});

    ASSERT_EQ(fx.network->requests.size(), 3u);
    for (const auto& sent : fx.network->requests) {
        EXPECT_EQ(sent.headers.at("Referer"), "https://html.duckduckgo.com/") << sent.url;
    }
}

// The policy is the DOCUMENT's: the next page, which states none, is back on
// the default and its same-origin requests carry the full URL again.
TEST(ReferrerPolicyLoaderTest, ThePolicyDoesNotOutliveItsDocument) {
    Fixture fx;
    load_ddg(fx);
    fx.loader->navigate("https://example.test/plain");
    fx.network->requests.clear();

    fx.loader->request_stylesheets({"/style.css"}, "https://example.test/plain");
    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Referer"), "https://example.test/plain");
}

// A request naming some other document as its initiator gets the default, not
// the current document's policy: `unsafe-url` on one page must not make
// another page's requests reveal their full URL cross-origin.
TEST(ReferrerPolicyLoaderTest, APolicyAppliesOnlyToRequestsFromItsOwnDocument) {
    Fixture fx;
    fx.network->set_response_headers_for("https://loose.test/page?secret=1", referrer_policy("unsafe-url"));
    fx.loader->navigate("https://loose.test/page?secret=1");
    fx.network->requests.clear();

    fx.loader->request_images({"https://other.test/a.png"}, "https://loose.test/page?secret=1");
    fx.loader->request_images({"https://other.test/b.png"}, "https://elsewhere.test/page?secret=2");
    ASSERT_EQ(fx.network->requests.size(), 2u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Referer"), "https://loose.test/page?secret=1");
    EXPECT_EQ(fx.network->requests[1].headers.at("Referer"), "https://elsewhere.test/");
}

TEST(ReferrerPolicyLoaderTest, ANoReferrerPageSendsNoRefererAndANullOrigin) {
    Fixture fx;
    fx.network->set_response_headers_for("https://private.test/form", referrer_policy("no-referrer"));
    fx.loader->navigate("https://private.test/form");
    fx.network->requests.clear();

    ResourceLoader::DocumentRequest request{};
    request.method = ResourceLoader::DocumentRequest::Method::Post;
    request.body = "a=1";
    request.content_type = "application/x-www-form-urlencoded";
    request.initiator_host = "private.test";
    request.initiator_url = "https://private.test/form";
    // The page's own image first: the POST below replaces the document.
    fx.loader->request_images({"/pixel.png"}, "https://private.test/form");
    fx.loader->navigate("https://other.test/submit", request);

    ASSERT_EQ(fx.network->requests.size(), 2u);
    EXPECT_EQ(fx.network->requests[0].headers.count("Referer"), 0u);
    EXPECT_EQ(fx.network->requests[1].method, "POST");
    EXPECT_EQ(fx.network->requests[1].headers.count("Referer"), 0u);
    EXPECT_EQ(fx.network->requests[1].headers.at("Origin"), "null");
}

// The document a redirect chain ENDS on states the policy, whichever URL the
// navigation started at.
TEST(ReferrerPolicyLoaderTest, ThePolicyOfARedirectedDocumentIsFoundUnderBothUrls) {
    Fixture fx;
    fx.network->redirect("https://duckduckgo.com/html", kDdg, 301);
    fx.network->set_response_headers_for(kDdg, referrer_policy("origin"));
    fx.loader->navigate("https://duckduckgo.com/html");
    fx.network->requests.clear();

    fx.loader->request_stylesheets({"https://html.duckduckgo.com/a.css"}, "https://duckduckgo.com/html");
    fx.loader->request_stylesheets({"https://html.duckduckgo.com/b.css"}, kDdg);
    ASSERT_EQ(fx.network->requests.size(), 2u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Referer"), "https://duckduckgo.com/");
    EXPECT_EQ(fx.network->requests[1].headers.at("Referer"), "https://html.duckduckgo.com/");
}

// Fetch, HTTP-redirect fetch: a redirect response's own Referrer-Policy governs
// the hops after it.
TEST(ReferrerPolicyLoaderTest, ARedirectCanWithdrawTheRefererForTheRestOfTheChain) {
    Fixture fx;
    fx.network->redirect("https://example.test/out", "https://example.test/landed");
    fx.network->set_response_headers_for("https://example.test/out", referrer_policy("no-referrer"));
    ResourceLoader::DocumentRequest request{};
    request.initiator_host = "example.test";
    request.initiator_url = "https://example.test/page";
    fx.loader->navigate("https://example.test/out", request);

    ASSERT_EQ(fx.network->requests.size(), 2u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Referer"), "https://example.test/page");
    EXPECT_EQ(fx.network->requests[1].headers.count("Referer"), 0u);
}

// The seam for `<meta name="referrer">`: the document layer reports what it
// parsed, and it replaces the header's policy for that document only.
TEST(ReferrerPolicyLoaderTest, AMetaPolicyReportedForTheCurrentDocumentApplies) {
    Fixture fx;
    fx.loader->navigate("https://example.test/page");
    fx.network->requests.clear();

    fx.loader->set_document_referrer_policy("https://stale.test/earlier", Hummingbird::Core::ReferrerPolicy::UnsafeUrl);
    EXPECT_EQ(fx.loader->referrer_policy_for("https://example.test/page"), Hummingbird::Core::kDefaultReferrerPolicy);

    fx.loader->set_document_referrer_policy("https://example.test/page#top", Hummingbird::Core::ReferrerPolicy::Origin);
    fx.loader->request_images({"/a.png"}, "https://example.test/page");
    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Referer"), "https://example.test/");
}

// A script's request is a CORS request, and its Origin is how the server
// decides: the referrer policy withholds the Referer, never that.
TEST(ReferrerPolicyLoaderTest, AScriptRequestKeepsItsOriginUnderNoReferrer) {
    Fixture fx;
    fx.network->set_response_headers_for("https://private.test/app", referrer_policy("no-referrer"));
    fx.loader->navigate("https://private.test/app");
    fx.network->requests.clear();

    Hummingbird::Core::HttpHeaders allow;
    allow.add("Access-Control-Allow-Origin", "https://private.test");
    allow.add("Access-Control-Allow-Methods", "DELETE");
    fx.network->set_response_headers(allow);

    ScriptFetchRequest same_origin;
    same_origin.url = "https://private.test/api/items";
    same_origin.method = "POST";
    same_origin.has_body = true;
    same_origin.body = "x";
    fx.loader->fetch_for_script(same_origin, "https://private.test/app", [](ScriptFetchResponse) {});

    ScriptFetchRequest cross_origin;
    cross_origin.url = "https://api.other.test/items/1";
    cross_origin.method = "DELETE";
    fx.loader->fetch_for_script(cross_origin, "https://private.test/app", [](ScriptFetchResponse) {});

    ASSERT_EQ(fx.network->requests.size(), 3u);
    EXPECT_EQ(fx.network->requests[0].method, "POST");
    EXPECT_EQ(fx.network->requests[1].method, "OPTIONS");
    EXPECT_EQ(fx.network->requests[2].method, "DELETE");
    for (const auto& sent : fx.network->requests) {
        EXPECT_EQ(sent.headers.count("Referer"), 0u) << sent.method;
        EXPECT_EQ(sent.headers.at("Origin"), "https://private.test") << sent.method;
    }
}

// Found while giving Origin a second rule: a script POST that a 307 sends to
// another origin is tainted and must present `Origin: null` there (story
// 9.2.3). The form-POST rule ran after the CORS one and put the real origin
// back.
TEST(ReferrerPolicyLoaderTest, ATaintedScriptPostPresentsANullOriginOnTheNextHop) {
    Fixture fx;
    fx.network->redirect("https://example.test/api", "https://other.test/api", 307);
    ScriptFetchRequest request;
    request.url = "https://example.test/api";
    request.method = "POST";
    request.has_body = true;
    request.body = "x";
    request.headers.add("Content-Type", "text/plain");
    fx.loader->fetch_for_script(request, "https://example.test/index.html", [](ScriptFetchResponse) {});

    ASSERT_EQ(fx.network->requests.size(), 2u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Origin"), "https://example.test");
    EXPECT_EQ(fx.network->requests[1].url, "https://other.test/api");
    EXPECT_EQ(fx.network->requests[1].method, "POST");
    EXPECT_EQ(fx.network->requests[1].headers.at("Origin"), "null");
}

// --- the policy follows its document (S076#2) -------------------------------------
//
// Brunel's probe: the repo's single-page fixture served with
// `Referrer-Policy: no-referrer`. The click on "go-detail" calls
// `history.pushState(…, "/spa/detail/2")`; the Tab then names the document by
// that URL, the record was keyed by the URL it was loaded under, and a
// cross-origin link navigation sent `Referer: https://app.test/`.

namespace {
std::string read_fixture(const std::string& name) {
    std::ifstream file(std::string(HB_TEST_FIXTURE_DIR) + "/" + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

std::optional<Hummingbird::Layout::Point> center_of_element(const Hummingbird::Layout::RenderObject* node,
                                                            std::string_view id, float ox = 0.0f, float oy = 0.0f) {
    if (!node) return std::nullopt;
    Hummingbird::Layout::Rect rect = node->get_rect();
    rect.x += ox;
    rect.y += oy;
    if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node())) {
        if (const auto* value = element->find_attribute("id"); value && *value == id) {
            return Hummingbird::Layout::Point{rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f};
        }
    }
    for (const auto& child : node->get_children()) {
        if (auto found = center_of_element(child.get(), id, rect.x, rect.y)) return found;
    }
    return std::nullopt;
}

const RecordingNetwork::Request* last_request_to(const RecordingNetwork& network, std::string_view url) {
    for (auto it = network.requests.rbegin(); it != network.requests.rend(); ++it) {
        if (it->url == url) return &*it;
    }
    return nullptr;
}
}  // namespace

TEST(ReferrerPolicyLoaderTest, ThePolicySurvivesPushStateInARealTab) {
    using Hummingbird::Engine::NavigationSource;
    const std::string spa = "https://app.test/spa";
    auto owned = std::make_unique<RecordingNetwork>();
    auto* network = owned.get();
    network->set_body_for(spa, read_fixture("api_render/spa.html"));
    network->set_response_headers_for(spa, referrer_policy("no-referrer"));
    network->set_body_for("https://app.test/api/news",
                          R"JSON([{"id":2,"title":"A promise that settles","points":95}])JSON");
    Hummingbird::Test::HeadlessTabHarness harness(std::move(owned), /*fallback=*/nullptr,
                                                  Hummingbird::create_resource_provider());
    const auto pump = [&] {
        for (int i = 0; i < 8; ++i) harness.tick();
    };

    harness.navigate(spa);
    pump();
    // The page's own fetch on load: no Referer, as the page asked.
    const auto* api = last_request_to(*network, "https://app.test/api/news");
    ASSERT_NE(api, nullptr);
    EXPECT_EQ(api->headers.count("Referer"), 0u);

    // The route change.
    const auto button = center_of_element(harness.tab().render_root(), "go-detail");
    ASSERT_TRUE(button.has_value());
    (void)harness.dispatch_click(*button);
    pump();
    ASSERT_EQ(std::string(harness.tab().requested_url()), "https://app.test/spa/detail/2");

    // A link to another site, clicked on the pushed route.
    harness.tab().navigate("https://other.test/landing", NavigationSource::Document);
    pump();
    const auto* cross = last_request_to(*network, "https://other.test/landing");
    ASSERT_NE(cross, nullptr);
    EXPECT_EQ(cross->headers.count("Referer"), 0u) << "the page said no-referrer; pushState must not undo that";
}

// The same rule at the loader, for the requests a pushed route makes itself:
// its subresources and its fetches, and for popping back.
TEST(ReferrerPolicyLoaderTest, ASameDocumentUrlChangeKeepsThePolicyForSubresourcesAndFetches) {
    Fixture fx;
    const std::string spa = "https://app.test/spa";
    const std::string route = "https://app.test/spa/detail/2";
    fx.network->set_response_headers_for(spa, referrer_policy("origin"));
    fx.loader->navigate(spa);
    fx.network->requests.clear();

    fx.loader->note_same_document_url(route);
    fx.loader->request_images({"/a.png"}, route);
    ScriptFetchRequest request;
    request.url = "https://app.test/api/item/2";
    fx.loader->fetch_for_script(request, route, [](ScriptFetchResponse) {});
    // popstate back to the URL it was loaded under.
    fx.loader->note_same_document_url(spa);
    fx.loader->request_images({"/b.png"}, spa);

    ASSERT_EQ(fx.network->requests.size(), 3u);
    for (const auto& sent : fx.network->requests) {
        EXPECT_EQ(sent.headers.at("Referer"), "https://app.test/") << sent.url;
    }

    // The next document does not inherit a route of the previous one.
    fx.loader->navigate("https://app.test/other");
    fx.network->requests.clear();
    fx.loader->request_images({"/c.png"}, route);
    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Referer"), route);
}

// A document the engine produced itself has the default policy, and takes the
// record over like any other document: the previous page's policy must not
// stay attached to its URL once that page is gone.
TEST(ReferrerPolicyLoaderTest, TheBookmarksPageReplacesThePreviousDocumentsPolicy) {
    Fixture fx;
    const std::string loose = "https://loose.test/page?secret=1";
    fx.network->set_response_headers_for(loose, referrer_policy("unsafe-url"));
    fx.loader->navigate(loose);
    ASSERT_EQ(fx.loader->referrer_policy_for(loose), Hummingbird::Core::ReferrerPolicy::UnsafeUrl);

    fx.loader->navigate("about:bookmarks");
    EXPECT_EQ(fx.loader->referrer_policy_for(loose), Hummingbird::Core::kDefaultReferrerPolicy);
}

TEST(ReferrerPolicyLoaderTest, AnErrorPageReplacesThePreviousDocumentsPolicy) {
    Fixture fx;
    const std::string loose = "https://loose.test/page?secret=1";
    fx.network->set_response_headers_for(loose, referrer_policy("unsafe-url"));
    fx.loader->navigate(loose);
    ASSERT_EQ(fx.loader->referrer_policy_for(loose), Hummingbird::Core::ReferrerPolicy::UnsafeUrl);

    // Reload, and this time the server is gone: the engine's own error page is
    // now the document at that URL.
    fx.network->fail(loose);
    fx.loader->navigate(loose);
    auto batch = fx.loader->consume_pending_updates();
    ASSERT_NE(batch.document_error, Hummingbird::NetworkError::None);
    EXPECT_EQ(fx.loader->referrer_policy_for(loose), Hummingbird::Core::kDefaultReferrerPolicy);

    // The link on the error page goes cross-origin with the default, not with
    // the full URL the vanished page had allowed.
    fx.network->requests.clear();
    ResourceLoader::DocumentRequest request{};
    request.initiator_host = "loose.test";
    request.initiator_url = loose;
    fx.loader->navigate("https://other.test/", request);
    ASSERT_EQ(fx.network->requests.size(), 1u);
    EXPECT_EQ(fx.network->requests[0].headers.at("Referer"), "https://loose.test/");
}
