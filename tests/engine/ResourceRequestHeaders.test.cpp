// The request headers each kind of request carries (S073, unit 1): Accept per
// destination, Accept-Language, and the Fetch Metadata set. Every case drives
// the real ResourceLoader — and through it the real request planner — against
// a transport that records exactly what it was handed, and asserts the WHOLE
// header set, so a header that appears or disappears fails a test by name.
#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/net/BrowserIdentity.h"
#include "core/net/HttpHeaders.h"
#include "core/platform_api/INetwork.h"
#include "core/platform_api/ScriptFetch.h"
#include "engine/resources/ResourceLoader.h"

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
        response.headers = response_headers_;
        if (auto hop = redirects_.find(url); hop != redirects_.end()) {
            response.status = hop->second.second;
            response.headers.add("Location", hop->second.first);
        } else {
            response.status = 200;
            response.body = "ok";
        }
        if (callback) callback(std::move(response));
    }
    void shutdown() override {}

    std::vector<Request> requests;

private:
    std::unordered_map<std::string, std::pair<std::string, long>> redirects_;
    Hummingbird::Core::HttpHeaders response_headers_;
};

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
