// A url() in a stylesheet is relative to the STYLESHEET, not to the page that
// uses it (CSS Values 4, "Relative URLs"). Driven through a Tab, and asserted on
// what the server was asked for.
#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

#include "core/platform_api/INetwork.h"
#include "core/platform_api/ImageDecoderFactory.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "engine/resources/ResourceStore.h"
#include "platform/net/StubNetwork.h"
#include "test_utils/HeadlessTabHarness.h"

namespace {
using Hummingbird::NetworkRequestOptions;
using Hummingbird::NetworkResponse;
using Hummingbird::Test::HeadlessTabHarness;

// Answers what it knows, 404s the rest, and records every URL asked for.
class SiteNetwork final : public Hummingbird::INetwork {
public:
    std::unordered_map<std::string, std::string> bodies;
    std::unordered_map<std::string, std::string> redirects;
    std::set<std::string> requested;

    void get(const std::string& url, std::function<void(NetworkResponse)> callback,
             const NetworkRequestOptions& = {}) override {
        requested.insert(url);
        NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        response.status = 404;
        if (auto body = bodies.find(url); body != bodies.end()) {
            response.status = 200;
            response.body = body->second;
        } else if (auto target = redirects.find(url); target != redirects.end()) {
            response.status = 302;
            response.headers.add("Location", target->second);
        }
        if (callback) callback(std::move(response));
    }
    void post(const std::string& url, std::string_view, std::function<void(NetworkResponse)> callback,
              const NetworkRequestOptions& options = {}) override {
        get(url, std::move(callback), options);
    }
    void shutdown() override {}
};

constexpr const char* kPage = "https://site.test/a/b/page.html";

// What the server was asked for besides the page and its sheets.
std::set<std::string> requests_of(const std::string& html, std::unordered_map<std::string, std::string> sheets,
                                  std::unordered_map<std::string, std::string> redirects = {}) {
    auto owned = std::make_unique<SiteNetwork>();
    SiteNetwork* network = owned.get();
    network->bodies = sheets;
    network->bodies[kPage] = html;
    network->redirects = redirects;
    HeadlessTabHarness tab(std::move(owned), nullptr, Hummingbird::create_resource_provider());
    tab.navigate(kPage);
    for (int i = 0; i < 6; ++i) tab.tick();

    std::set<std::string> out = network->requested;
    out.erase(kPage);
    for (const auto& [url, body] : sheets) {
        EXPECT_EQ(out.erase(url), 1u) << "the sheet was not asked for: " << url;
    }
    for (const auto& [url, target] : redirects) out.erase(url);
    return out;
}

using Urls = std::set<std::string>;
}  // namespace

TEST(StylesheetRelativeUrlTest, ABackgroundImageIsRelativeToItsSheet) {
    EXPECT_EQ(requests_of("<html><head><link rel='stylesheet' href='/css/main.css'></head>"
                          "<body><p>one</p><div>two</div></body></html>",
                          {{"https://site.test/css/main.css",
                            "p{background-image:url(img/bg.png)} div{background:url('../shared/two.png') no-repeat}"}}),
              (Urls{"https://site.test/css/img/bg.png", "https://site.test/shared/two.png"}));
}

TEST(StylesheetRelativeUrlTest, AFontFaceSourceIsRelativeToItsSheet) {
    EXPECT_EQ(requests_of("<html><head><link rel='stylesheet' href='/css/main.css'></head>"
                          "<body><p>one</p></body></html>",
                          {{"https://site.test/css/main.css",
                            "@font-face{font-family:probe;src:url(fonts/probe.ttf) format('truetype')}"
                            " p{font-family:probe}"}}),
              (Urls{"https://site.test/css/fonts/probe.ttf"}));
}

// The commonest way to write one: a file beside the sheet, more CSS behind it.
TEST(StylesheetRelativeUrlTest, ABareFileNameFollowedByMoreCssIsRelativeToItsSheet) {
    const std::string html =
        "<html><head><link rel='stylesheet' href='/css/main.css'></head><body><p>one</p><div>two</div></body></html>";
    const std::string sheet = "https://site.test/css/main.css";
    for (const char* css : {"p{background:url(bg.png);color:red}", "p{background:url(\"bg.png\") no-repeat;width:20px}",
                            "p{background:url(bg.png)}\ndiv{color:red}"}) {
        EXPECT_EQ(requests_of(html, {{sheet, css}}), (Urls{"https://site.test/css/bg.png"})) << css;
    }
    EXPECT_EQ(requests_of(html, {{sheet, "@font-face{font-family:f;src:url(f.ttf);font-weight:400} p{font-family:f}"}}),
              (Urls{"https://site.test/css/f.ttf"}));
}

// The sheet's URL is where it was found in the end, not where it was asked for.
TEST(StylesheetRelativeUrlTest, ARedirectedSheetIsWhereItWasRedirectedTo) {
    EXPECT_EQ(requests_of("<html><head><link rel='stylesheet' href='/css/main.css'></head>"
                          "<body><p>one</p></body></html>",
                          {{"https://cdn.test/v2/main.css",
                            "@font-face{font-family:probe;src:url(probe.ttf) format('truetype')}"
                            " p{font-family:probe;background-image:url(img/bg.png)}"}},
                          {{"https://site.test/css/main.css", "https://cdn.test/v2/main.css"}}),
              (Urls{"https://cdn.test/v2/img/bg.png", "https://cdn.test/v2/probe.ttf"}));
}

// Each keeps its own base when both are on one page.
TEST(StylesheetRelativeUrlTest, AStyleElementAndAStyleAttributeAreRelativeToThePage) {
    EXPECT_EQ(requests_of("<html><head><link rel='stylesheet' href='/css/main.css'><style>"
                          "@font-face{font-family:probe;src:url(probe.ttf) format('truetype')}"
                          "p{font-family:probe;background-image:url(inline.png)}</style></head>"
                          "<body><p>one</p><div>two</div><span style='background-image:url(attr.png)'>x</span>"
                          "</body></html>",
                          {{"https://site.test/css/main.css", "div{background-image:url(sheet.png)}"}}),
              (Urls{"https://site.test/a/b/attr.png", "https://site.test/a/b/inline.png",
                    "https://site.test/a/b/probe.ttf", "https://site.test/css/sheet.png"}));
}

// The shipped demo card on /m10: its picture is named by a sheet in another folder.
TEST(StylesheetRelativeUrlTest, TheDemoPageGetsThePictureOfItsStylesheet) {
    using Hummingbird::Engine::ResourceState;
    using Hummingbird::Engine::ResourceType;
    HeadlessTabHarness tab(std::make_unique<SiteNetwork>(), std::make_unique<Hummingbird::Platform::StubNetwork>(),
                           Hummingbird::create_resource_provider(), Hummingbird::create_image_decoder());
    tab.navigate("https://example.dev/m10");
    const auto ready = [&] {
        const auto view =
            tab.resource_view("https://example.dev/assets/stub/sheet-demo/img/tick.svg", ResourceType::Image);
        return view && view->state == ResourceState::Ready;
    };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!ready() && std::chrono::steady_clock::now() < deadline) {
        tab.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_TRUE(ready());
    EXPECT_FALSE(tab.resource_view("https://example.dev/img/tick.svg", ResourceType::Image));
}
