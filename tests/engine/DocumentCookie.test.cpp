// Story 8.1.5: document.cookie. Driven through a real Tab + real QuickJS engine
// against a real jar, so the binding, the HttpOnly filter, and the shared parse
// path are exercised together.
//
// The jar doubles as the observation channel: a script reports what it saw by
// writing a flag cookie, which is more robust than parsing painted text (inline
// text paints as per-word runs).
#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "core/net/CookieJar.h"
#include "core/platform_api/INetwork.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "engine/tab/NavigationSource.h"
#include "test_utils/HeadlessTabHarness.h"
#include "test_utils/TestFakes.h"

using Hummingbird::Core::CookieClock;
using Hummingbird::Core::CookieJar;
using Hummingbird::Test::HeadlessTabHarness;
using Hummingbird::Test::InlineNetwork;

namespace {
void run_script(const std::shared_ptr<CookieJar>& jar, const std::string& script) {
    const std::string html = "<!doctype html><html><body><script>" + script + "</script></body></html>";
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               Hummingbird::create_resource_provider(), nullptr, nullptr, jar);
    harness.set_viewport({0, 0, 800, 600});
    harness.navigate("https://example.test/page");
    harness.tick();
    harness.tick();
}

// Value of `name` in the jar for the test document, or "" when absent.
std::string stored(const std::shared_ptr<CookieJar>& jar, const std::string& name) {
    for (const auto& cookie : jar->entries()) {
        if (cookie.name == name) return cookie.value;
    }
    return {};
}
}  // namespace

TEST(DocumentCookieTest, ScriptReadsCookiesForItsOwnDocument) {
    auto jar = std::make_shared<CookieJar>();
    jar->store_from_header("https://example.test/", "theme=dark", CookieClock::now());

    run_script(jar, "document.cookie = 'saw=' + (document.cookie === 'theme=dark' ? 'exact' : 'other');");
    EXPECT_EQ(stored(jar, "saw"), "exact");
}

// The reason HttpOnly exists: an XSS payload reading document.cookie must not
// find the session token.
TEST(DocumentCookieTest, HttpOnlyCookiesAreInvisibleToScript) {
    auto jar = std::make_shared<CookieJar>();
    const auto when = CookieClock::now();
    jar->store_from_header("https://example.test/", "session=secret; HttpOnly", when);
    jar->store_from_header("https://example.test/", "theme=dark", when);

    run_script(jar, "document.cookie = 'leaked=' + (document.cookie.indexOf('secret') >= 0 ? 'yes' : 'no');");
    EXPECT_EQ(stored(jar, "leaked"), "no");
    // ...while the network still carries it: HttpOnly hides it from JS, not HTTP.
    EXPECT_NE(jar->cookie_header_for("https://example.test/", when).find("session=secret"), std::string::npos);
}

TEST(DocumentCookieTest, ScriptCanSetACookieAndReadItBack) {
    auto jar = std::make_shared<CookieJar>();
    run_script(jar, "document.cookie = 'a=1'; document.cookie = 'echo=' + (document.cookie.indexOf('a=1') >= 0 ? "
                    "'yes' : 'no');");
    EXPECT_EQ(stored(jar, "a"), "1");
    EXPECT_EQ(stored(jar, "echo"), "yes");
}

// Assignment sets ONE cookie; it does not replace the jar. This is the classic
// document.cookie surprise, so it is worth pinning.
TEST(DocumentCookieTest, AssignmentAddsRatherThanReplaces) {
    auto jar = std::make_shared<CookieJar>();
    jar->store_from_header("https://example.test/", "existing=1", CookieClock::now());

    run_script(jar, "document.cookie = 'added=2';");
    EXPECT_EQ(stored(jar, "existing"), "1");
    EXPECT_EQ(stored(jar, "added"), "2");
}

TEST(DocumentCookieTest, ScriptWritesGoThroughTheSameAttributeParsingAsAServer) {
    auto jar = std::make_shared<CookieJar>();
    run_script(jar, "document.cookie = 'scoped=1; Path=/deep; Max-Age=600';");

    ASSERT_EQ(jar->size(), 1u);
    const auto& cookie = jar->entries()[0];
    EXPECT_EQ(cookie.path, "/deep");
    EXPECT_FALSE(cookie.is_session()) << "Max-Age must be honored from script too";
}

// A page must not plant a cookie on someone else's domain, whether the string
// arrives from a server or from script.
TEST(DocumentCookieTest, ScriptCannotSetACookieForAnotherDomain) {
    auto jar = std::make_shared<CookieJar>();
    run_script(jar, "document.cookie = 'evil=1; Domain=attacker.test';");
    EXPECT_TRUE(jar->empty());
}

TEST(DocumentCookieTest, ReadingWithNoCookiesYieldsAnEmptyString) {
    auto jar = std::make_shared<CookieJar>();
    run_script(jar, "document.cookie = 'was=' + (document.cookie === '' ? 'empty' : 'nonempty');");
    EXPECT_EQ(stored(jar, "was"), "empty");
}

// Most unit tests construct a Tab with no jar at all; document.cookie must read
// as empty there rather than crashing.
TEST(DocumentCookieTest, WithoutAJarDocumentCookieIsSimplyEmptyAndWritesAreDropped) {
    run_script(nullptr, "document.cookie = 'a=1'; var unused = document.cookie;");
    SUCCEED() << "no jar wired up must not crash the script host";
}

// --- what a page EMBEDS may set (RFC 6265bis §5.7, the same-site flag) --------

namespace {
using Hummingbird::NetworkRequestOptions;
using Hummingbird::NetworkResponse;

// Serves pages by URL. Everything under `/set/<label>` answers with four
// cookies, one per SameSite spelling, named after the label.
class CookieSettingNetwork final : public Hummingbird::INetwork {
public:
    std::unordered_map<std::string, std::string> bodies;
    std::unordered_map<std::string, std::string> redirects;
    std::set<std::string> requested;

    void get(const std::string& url, std::function<void(NetworkResponse)> callback,
             const NetworkRequestOptions& options = {}) override {
        requested.insert(url);
        NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        response.status = 200;
        response.body = "/**/";
        if (auto body = bodies.find(url); body != bodies.end()) response.body = body->second;
        if (auto target = redirects.find(url); target != redirects.end()) {
            response.status = 302;
            response.headers.add("Location", target->second);
        }
        if (const auto at = url.find("/set/"); at != std::string::npos) {
            const std::string label = url.substr(at + 5);
            response.headers.add("Set-Cookie", label + "-strict=1; Path=/; Secure; SameSite=Strict");
            response.headers.add("Set-Cookie", label + "-lax=1; Path=/; Secure; SameSite=Lax");
            response.headers.add("Set-Cookie", label + "-unsaid=1; Path=/; Secure");
            response.headers.add("Set-Cookie", label + "-none=1; Path=/; Secure; SameSite=None");
        }
        if (const auto origin = options.headers.get("Origin"); !origin.empty()) {
            response.headers.add("Access-Control-Allow-Origin", std::string(origin));
            response.headers.add("Access-Control-Allow-Credentials", "true");
        }
        if (callback) callback(std::move(response));
    }
    void post(const std::string& url, std::string_view, std::function<void(NetworkResponse)> callback,
              const NetworkRequestOptions& options = {}) override {
        get(url, std::move(callback), options);
    }
    void shutdown() override {}
};

struct CookieBrowser {
    std::shared_ptr<CookieJar> jar = std::make_shared<CookieJar>();
    CookieSettingNetwork* network = nullptr;
    std::unique_ptr<HeadlessTabHarness> tab;

    CookieBrowser() {
        auto owned = std::make_unique<CookieSettingNetwork>();
        network = owned.get();
        tab = std::make_unique<HeadlessTabHarness>(std::move(owned), nullptr, Hummingbird::create_resource_provider(),
                                                   nullptr, nullptr, jar);
    }

    void load(const std::string& url) {
        tab->navigate(url);
        for (int i = 0; i < 6; ++i) tab->tick();
    }

    // "strict lax unsaid none", those that are in the jar for `label`.
    std::string set_by(const std::string& label) const {
        std::string out;
        for (const char* kind : {"strict", "lax", "unsaid", "none"}) {
            const std::string name = label + "-" + kind;
            const auto& all = jar->entries();
            if (std::none_of(all.begin(), all.end(), [&](const auto& cookie) { return cookie.name == name; })) continue;
            if (!out.empty()) out += ' ';
            out += kind;
        }
        return out;
    }
};
}  // namespace

TEST(EmbeddedCookieTest, WhatIsEmbeddedFromAnotherSiteSetsOnlySameSiteNoneCookies) {
    CookieBrowser browser;
    browser.network->bodies["https://news.test/"] =
        "<html><head><link rel='stylesheet' href='https://tracker.test/set/sheet'></head><body>"
        "<img src='https://tracker.test/set/image'>"
        "<script src='https://tracker.test/set/script'></script>"
        "<script>fetch('https://tracker.test/set/fetch', {credentials: 'include'});</script>"
        "</body></html>";
    browser.load("https://news.test/");

    for (const char* label : {"sheet", "image", "script", "fetch"}) {
        ASSERT_TRUE(browser.network->requested.count(std::string("https://tracker.test/set/") + label)) << label;
        EXPECT_EQ(browser.set_by(label), "none") << label;
    }
}

// The page is who asks, also behind a redirect: a tracker that sends the
// request on to itself is not a same-site page.
TEST(EmbeddedCookieTest, ARedirectDoesNotMakeAnEmbeddedResponseSameSite) {
    CookieBrowser browser;
    browser.network->bodies["https://news.test/"] =
        "<html><body><img src='https://tracker.test/set/first'><img src='/bounce'></body></html>";
    browser.network->redirects["https://tracker.test/set/first"] = "https://tracker.test/set/second";
    browser.network->redirects["https://news.test/bounce"] = "https://tracker.test/set/bounced";
    browser.load("https://news.test/");

    ASSERT_TRUE(browser.network->requested.count("https://tracker.test/set/second"));
    ASSERT_TRUE(browser.network->requested.count("https://tracker.test/set/bounced"));
    EXPECT_EQ(browser.set_by("first"), "none");
    EXPECT_EQ(browser.set_by("second"), "none");
    EXPECT_EQ(browser.set_by("bounced"), "none");
}

// Coming back to the page's own site through another one is still the page's site.
TEST(EmbeddedCookieTest, WhatThePageEmbedsFromItsOwnSiteSetsEveryCookie) {
    CookieBrowser browser;
    browser.network->bodies["https://www.news.test/"] =
        "<html><body><img src='/set/own'><img src='https://img.news.test/set/sibling'>"
        "<img src='https://cdn.test/out'></body></html>";
    browser.network->redirects["https://cdn.test/out"] = "https://img.news.test/set/back";
    browser.load("https://www.news.test/");

    ASSERT_TRUE(browser.network->requested.count("https://img.news.test/set/back"));
    EXPECT_EQ(browser.set_by("own"), "strict lax unsaid none");
    EXPECT_EQ(browser.set_by("sibling"), "strict lax unsaid none");
    EXPECT_EQ(browser.set_by("back"), "strict lax unsaid none");
}

// Following a link, or being redirected while navigating, is a top-level
// navigation: the site one arrives at sets what it likes (signing in needs it).
TEST(EmbeddedCookieTest, ATopLevelNavigationFromAnotherSiteSetsEveryCookie) {
    CookieBrowser browser;
    browser.network->bodies["https://news.test/"] = "<html><body>news</body></html>";
    browser.network->redirects["https://shop.test/set/followed"] = "https://login.test/set/landed";
    browser.load("https://news.test/");
    browser.tab->tab().navigate("https://shop.test/set/followed", Hummingbird::Engine::NavigationSource::Document);
    browser.tab->tick();

    ASSERT_TRUE(browser.network->requested.count("https://login.test/set/landed"));
    EXPECT_EQ(browser.set_by("followed"), "strict lax unsaid none");
    EXPECT_EQ(browser.set_by("landed"), "strict lax unsaid none");
}
