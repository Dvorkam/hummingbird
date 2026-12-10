#include "platform/net/StubNetwork.h"

#include <gtest/gtest.h>

#include <future>
#include <string>
#include <string_view>
#include <vector>

using Hummingbird::NetworkResponse;

namespace {

std::string fetch_body(const std::string& url) {
    Hummingbird::Platform::StubNetwork net;
    std::promise<std::string> p;
    auto fut = p.get_future();
    net.get(url, [&](NetworkResponse response) { p.set_value(std::move(response.body)); });
    return fut.get();
}

}  // namespace

TEST(StubNetworkTest, ReturnsExampleBody) {
    auto body = fetch_body("http://example.dev");
    // Landing page: hero, flex layout, and links to every per-milestone demo page.
    EXPECT_NE(body.find("Hummingbird Browser Engine"), std::string::npos);
    EXPECT_NE(body.find("<style>"), std::string::npos);
    EXPECT_NE(body.find("display: flex"), std::string::npos);
    EXPECT_NE(body.find("class=\"hero\""), std::string::npos);
    EXPECT_NE(body.find("https://example.dev/m1"), std::string::npos);
    EXPECT_NE(body.find("https://example.dev/m2"), std::string::npos);
    EXPECT_NE(body.find("https://example.dev/m3"), std::string::npos);
    EXPECT_NE(body.find("https://example.dev/m4"), std::string::npos);
    EXPECT_NE(body.find("https://example.dev/m5"), std::string::npos);
    EXPECT_NE(body.find("https://example.dev/m6"), std::string::npos);
    EXPECT_NE(body.find("https://example.dev/m8"), std::string::npos);
    EXPECT_NE(body.find("https://example.dev/search"), std::string::npos);
}

TEST(StubNetworkTest, ServesMilestoneSubpages) {
    auto m6 = fetch_body("https://example.dev/m6");
    EXPECT_NE(m6.find("The Layouter"), std::string::npos);
    EXPECT_NE(m6.find("justify-content"), std::string::npos);

    auto m4 = fetch_body("https://example.dev/m4");
    EXPECT_NE(m4.find("The Brain"), std::string::npos);
    EXPECT_NE(m4.find("js-demo"), std::string::npos);

    auto js = fetch_body("https://example.dev/js");
    EXPECT_NE(js.find("JS Quick Check"), std::string::npos);

    // The localStorage demo (8.2.2) is a static asset page.
    auto storage = fetch_body("https://example.dev/storage");
    EXPECT_NE(storage.find("localStorage"), std::string::npos);
    EXPECT_NE(storage.find("hb_loads"), std::string::npos);

    // The sessionStorage demo (8.2.3) is served the same way.
    auto session = fetch_body("https://example.dev/session");
    EXPECT_NE(session.find("sessionStorage"), std::string::npos);
    EXPECT_NE(session.find("hb_tab_loads"), std::string::npos);
}

TEST(StubNetworkTest, UnknownPageFallsBack) {
    auto body = fetch_body("https://example.dev/no-such-page");
    EXPECT_NE(body.find("Failed to load"), std::string::npos);
}

TEST(StubNetworkTest, NonDemoHostReturnsEmptySoTheErrorPageCanRender) {
    // The stub is the built-in demo backend; for a real host it has nothing, so it
    // returns an empty body and ResourceLoader renders the 8.3.2 error page instead
    // of masking the failure with a stub page.
    EXPECT_TRUE(fetch_body("https://news.ycombinator.com/").empty());
    EXPECT_TRUE(fetch_body("https://offline.invalid/").empty());
}

// --- cookie demo (8.1.1) -----------------------------------------------------
// The /cookies route is the one stub page that reads its request, so it can show
// the jar working through the real engine path rather than through a fake.

TEST(StubNetworkTest, CookieDemoEchoesTheCookieHeaderItReceived) {
    Hummingbird::Platform::StubNetwork net;
    Hummingbird::NetworkRequestOptions options;
    options.headers.add("Cookie", "hb_visits=4; hb_session=live");

    std::promise<NetworkResponse> p;
    auto fut = p.get_future();
    net.get("https://example.dev/cookies", [&](NetworkResponse r) { p.set_value(std::move(r)); }, options);
    NetworkResponse response = fut.get();

    EXPECT_NE(response.body.find("hb_visits=4; hb_session=live"), std::string::npos) << response.body;
}

TEST(StubNetworkTest, CookieDemoIncrementsTheVisitCounterItIsSent) {
    Hummingbird::Platform::StubNetwork net;
    Hummingbird::NetworkRequestOptions options;
    options.headers.add("Cookie", "hb_visits=4");

    std::promise<NetworkResponse> p;
    auto fut = p.get_future();
    net.get("https://example.dev/cookies", [&](NetworkResponse r) { p.set_value(std::move(r)); }, options);
    NetworkResponse response = fut.get();

    const auto set_cookies = response.headers.get_all("Set-Cookie");
    ASSERT_FALSE(set_cookies.empty());
    bool counter_advanced = false;
    bool session_cookie_present = false;
    for (std::string_view value : set_cookies) {
        if (value.find("hb_visits=5") != std::string_view::npos) counter_advanced = true;
        // A session cookie carries neither Max-Age nor Expires.
        if (value.find("hb_session=") != std::string_view::npos && value.find("Max-Age") == std::string_view::npos) {
            session_cookie_present = true;
        }
    }
    EXPECT_TRUE(counter_advanced);
    EXPECT_TRUE(session_cookie_present);
}

TEST(StubNetworkTest, CookieDemoStartsAtOneWithNoCookieHeader) {
    Hummingbird::Platform::StubNetwork net;
    std::promise<NetworkResponse> p;
    auto fut = p.get_future();
    net.get("https://example.dev/cookies", [&](NetworkResponse r) { p.set_value(std::move(r)); });
    NetworkResponse response = fut.get();

    bool starts_at_one = false;
    for (std::string_view value : response.headers.get_all("Set-Cookie")) {
        if (value.find("hb_visits=1") != std::string_view::npos) starts_at_one = true;
    }
    EXPECT_TRUE(starts_at_one);
}

TEST(StubNetworkTest, ScopedCookieRouteSetsAPathRestrictedCookie) {
    Hummingbird::Platform::StubNetwork net;
    std::promise<NetworkResponse> p;
    auto fut = p.get_future();
    net.get("https://example.dev/cookies/private", [&](NetworkResponse r) { p.set_value(std::move(r)); });
    NetworkResponse response = fut.get();

    const auto set_cookies = response.headers.get_all("Set-Cookie");
    ASSERT_EQ(set_cookies.size(), 1u);
    EXPECT_NE(set_cookies[0].find("Path=/cookies/private"), std::string_view::npos);
}

TEST(StubNetworkTest, CookieDemoShowsTheHttpOnlySideBySide) {
    // The page sets an HttpOnly cookie and asks document.cookie what it can see;
    // the demo is only meaningful if both halves are actually on the page.
    Hummingbird::Platform::StubNetwork net;
    std::promise<NetworkResponse> p;
    auto fut = p.get_future();
    net.get("https://example.dev/cookies", [&](NetworkResponse r) { p.set_value(std::move(r)); });
    NetworkResponse response = fut.get();

    bool sets_httponly = false;
    for (std::string_view value : response.headers.get_all("Set-Cookie")) {
        if (value.find("hb_secret") != std::string_view::npos &&
            value.find("HttpOnly") != std::string_view::npos) {
            sets_httponly = true;
        }
    }
    EXPECT_TRUE(sets_httponly);
    // The element the script fills in, and the script that reads document.cookie.
    EXPECT_NE(response.body.find("js-cookies"), std::string::npos);
    EXPECT_NE(response.body.find("document.cookie"), std::string::npos);
}

// Story 9.6.1. A pushState URL is a REAL url: the moment the user reloads it,
// shares it, or walks forward onto it from another document, the server is asked
// for it directly. Every host of a pushState app therefore has to answer
// sub-paths with the app's own document — the "SPA fallback" — or a route the
// browser handled perfectly shows "failed to load".
TEST(StubNetworkTest, ServesTheAppDocumentForClientSideSubRoutes) {
    const auto direct = fetch_body("https://example.dev/m9");
    ASSERT_NE(direct.find("THE FETCHER"), std::string::npos);

    // A deep link into a client-side route gets the same document back.
    const auto routed = fetch_body("https://example.dev/m9/detail/42");
    EXPECT_EQ(routed, direct) << "a sub-route must serve the app document, not a 404 page";

    const auto deeper = fetch_body("https://example.dev/m9/detail/42/comments");
    EXPECT_EQ(deeper, direct);

    // A query string on a sub-route is still the same document.
    const auto with_query = fetch_body("https://example.dev/m9/detail/42?sort=new");
    EXPECT_EQ(with_query, direct);
}

// The fallback keys off the FIRST segment only, so it cannot resurrect a page
// that does not exist, and it must not shadow the stub's API endpoints.
TEST(StubNetworkTest, SubRouteFallbackDoesNotInventPagesOrShadowApis) {
    const auto unknown = fetch_body("https://example.dev/no-such-page/detail/1");
    EXPECT_NE(unknown.find("Failed to load"), std::string::npos)
        << "an unknown first segment is still unknown, however many segments follow";

    // /api/... is served by the API routes above this fallback; there is no
    // api.html, so the fallback could not claim it even if ordering changed.
    const auto api = fetch_body("https://example.dev/api/news");
    EXPECT_NE(api.find("\"points\""), std::string::npos) << "the JSON API must still answer JSON";

    // Directory traversal stays refused.
    const auto traversal = fetch_body("https://example.dev/../secrets/x");
    EXPECT_NE(traversal.find("Failed to load"), std::string::npos);
}

// T-SEC-LOCAL-ASSET-PROBE-1: the demo site is the one origin whose pages may
// read bundled assets, so any request bytes it echoes must come back as text.
// Any website can link or post to example.dev/search; unescaped, its query
// would be markup running on the privileged origin.
TEST(StubNetworkTest, EchoedRequestBytesNeverBecomeMarkup) {
    const std::string payload = "<img src=\"assets/config/cookies.tsv\" onerror=\"x()\">";

    auto search = fetch_body("https://example.dev/search?q=" + payload);
    EXPECT_EQ(search.find("<img"), std::string::npos) << search;
    EXPECT_NE(search.find("&lt;img"), std::string::npos) << search;

    Hummingbird::Platform::StubNetwork net;
    std::promise<std::string> posted;
    auto posted_body = posted.get_future();
    net.post("https://example.dev/search", "q=" + payload,
             [&](NetworkResponse response) { posted.set_value(std::move(response.body)); });
    const std::string post = posted_body.get();
    EXPECT_EQ(post.find("<img"), std::string::npos) << post;

    auto missing = fetch_body("https://example.dev/no-such-page/" + payload);
    EXPECT_EQ(missing.find("<img"), std::string::npos) << missing;
    EXPECT_NE(missing.find("Failed to load"), std::string::npos) << missing;
}

// --- T-SEC-STUB-SERVES-CONFIG-1 ---------------------------------------------
//
// The stub answers https://example.dev/assets/... from the user's install, and
// any website can request that URL: an <img>, a fetch, or a <script src>, which
// is how Brunel ran a fake cookie jar as JavaScript inside a remote page. It
// now serves exactly the public subtrees (Core::is_public_asset_reference, the
// same rule the loader uses), and every other path gets a bodiless 404.

namespace {

NetworkResponse fetch_response(const std::string& url) {
    Hummingbird::Platform::StubNetwork net;
    std::promise<NetworkResponse> p;
    auto fut = p.get_future();
    net.get(url, [&](NetworkResponse response) { p.set_value(std::move(response)); });
    return fut.get();
}

}  // namespace

TEST(StubNetworkTest, ServesNoPrivateOrTraversingAssetPath) {
    // Each one names a file that EXISTS in the repo (browser.ini, ua.css and the
    // extension manifests are tracked), so a stub that read it would answer 200
    // with its bytes; cookies.tsv is the reported case but may not exist here.
    const std::vector<std::string> paths = {
        "assets/config/cookies.tsv",
        "assets/config/browser.ini",
        "assets/config/identity.tsv",
        "assets/config/storage/https_example.com_443.tsv",
        "assets/config/browser.ini?x=1",
        "assets/ua.css",
        "assets/extensions/ad-block-lite/manifest.json",
        "assets/extensions/ad-block-lite/background.js",
        "assets//config/browser.ini",
        "assets/./config/browser.ini",
        "assets/icons/../config/browser.ini",
        "assets/stub/../config/browser.ini",
        "assets/stub/../../assets/config/browser.ini",
        "assets/icons/%2e%2e/config/browser.ini",
        "assets/icons/%2E%2E%2Fconfig%2Fbrowser.ini",
        "assets/icons/..%2Fconfig%2Fbrowser.ini",
        "assets/icons/..%5Cconfig%5Cbrowser.ini",
        "assets/icons\\..\\config\\browser.ini",
        "assets\\config\\browser.ini",
        "assets/stub.css/../config/browser.ini",
        "assets/stub/pages/m7.js::$DATA",
        "assets/icons/hummingbird-256.png:Zone.Identifier",
        "assets/icons/C:/Windows/win.ini",
        "assets/icons/.gitkeep",
        "assets/icons/",
    };
    for (const auto& path : paths) {
        for (std::string_view origin : {"https://example.dev/", "http://example.dev/"}) {
            const std::string url = std::string(origin) + path;
            NetworkResponse response = fetch_response(url);
            // Not a file's bytes, whatever the shape: either the bodiless 404
            // of a refused asset path or, for a path that does not even start
            // with `assets/` (the backslash form), the demo's failure page.
            const bool refused = response.status == 404 && response.body.empty();
            const bool failure_page = response.body.find("Failed to load") != std::string::npos;
            EXPECT_TRUE(refused || failure_page) << url << " served " << response.body.size() << " bytes";
            EXPECT_EQ(response.body.find("Hummingbird runtime settings"), std::string::npos) << url;
            EXPECT_EQ(response.body.find("\"name\""), std::string::npos) << url << " served a manifest";
            if (path.rfind("assets/", 0) == 0) {
                EXPECT_EQ(response.status, 404) << url;
            }
        }
    }
}

TEST(StubNetworkTest, PageNamesFromTheUrlCannotReachOtherFiles) {
    // The page route turns the first path segment into
    // assets/stub/pages/<segment>.html. A segment with a stream colon, an
    // escape or a backslash must not reach the filesystem as a path.
    for (std::string_view url : {"https://example.dev/m10:hidden", "https://example.dev/%2e%2e%5Cconfig",
                                 "https://example.dev/x\\y", "https://example.dev/.m10"}) {
        const std::string body = fetch_body(std::string(url));
        EXPECT_NE(body.find("Failed to load"), std::string::npos) << url;
    }
}

TEST(StubNetworkTest, DemoPagesStillGetTheirBundledAssets) {
    // The positive control: what assets/stub/pages/*.html really references.
    for (std::string_view path : {"assets/icons/hummingbird-256.png", "assets/logos/hummingbird.svg",
                                  "assets/icons/page_security/secure.png", "assets/stub/pages/m7.js",
                                  "assets/stub.css", "assets/fonts/RobotoMono-Regular.ttf"}) {
        NetworkResponse response = fetch_response("https://example.dev/" + std::string(path));
        EXPECT_EQ(response.status, 200) << path;
        EXPECT_GT(response.body.size(), 10u) << path;
    }
    EXPECT_NE(fetch_body("https://example.dev/m10").find("<html"), std::string::npos);
}

// T-NET-SUBRESOURCE-HTTP-STATUS-1: a missing file is a 404, like on any
// server. It used to be the demo "failed to load" HTML with a 200, which the
// loader stored as the stylesheet or script it stood in for.
TEST(StubNetworkTest, MissingFilesAndPagesAnswer404) {
    NetworkResponse asset = fetch_response("https://example.dev/assets/icons/not-a-real-file.png");
    EXPECT_EQ(asset.status, 404);
    EXPECT_TRUE(asset.body.empty());

    // A document still shows the demo's note, but says what it is.
    NetworkResponse page = fetch_response("https://example.dev/no-such-page");
    EXPECT_EQ(page.status, 404);
    EXPECT_NE(page.body.find("Failed to load"), std::string::npos);

    EXPECT_EQ(fetch_response("https://example.dev/m10").status, 200);
    EXPECT_EQ(fetch_response("https://example.dev/assets/stub.css").status, 200);
}
