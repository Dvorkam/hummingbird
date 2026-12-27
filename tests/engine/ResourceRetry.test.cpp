// A subresource the server answered 404 is requested once per document (S073,
// unit 3).
//
// Built from the reported page: DuckDuckGo's HTML home page and its stylesheet
// (tests/fixtures/ddg), driven through the real Tab. The stylesheet names
// background images the server does not have; the Tab asks the loader for a
// document's background images again after every rebuild, and the trace from
// the live page showed the second round of requests coming from the rebuild
// that follows a click (`relayout reason=refresh_styles_for_interaction`).
#include <gtest/gtest.h>

#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#include "core/platform_api/INetwork.h"
#include "core/platform_api/ImageDecoderFactory.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "engine/resources/ResourceStore.h"
#include "test_utils/HeadlessTabHarness.h"

namespace {
using Hummingbird::NetworkRequestOptions;
using Hummingbird::NetworkResponse;
using Hummingbird::Test::HeadlessTabHarness;

const std::string kPage = "https://html.duckduckgo.com/html/";
// What the page's `<link rel="stylesheet" href="//duckduckgo.com/dist/…">` resolves to.
const std::string kStylesheet = "https://duckduckgo.com/dist/h.238c80a7d9b754cfcdd5.css";

std::string read_fixture(const std::string& name) {
    std::ifstream file(std::string(HB_TEST_FIXTURE_DIR) + "/" + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

// Serves the page and its stylesheet, answers everything else the way the
// capture server (and DuckDuckGo's own asset host, for these two paths) did:
// 404 with a short text body. Counts every request.
class DdgFixtureNetwork final : public Hummingbird::INetwork {
public:
    void get(const std::string& url, std::function<void(NetworkResponse)> callback,
             const NetworkRequestOptions&) override {
        ++requests[url];
        NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        if (url == kPage) {
            response.status = 200;
            response.headers.add("Content-Type", "text/html; charset=UTF-8");
            response.body = read_fixture("ddg/ddg_home.html");
        } else if (url == kStylesheet) {
            response.status = 200;
            response.headers.add("Content-Type", "text/css");
            response.body = read_fixture("ddg/ddg_home.css");
        } else {
            response.status = 404;
            response.headers.add("Content-Type", "text/plain");
            response.body = "not here";
        }
        if (callback) callback(std::move(response));
    }
    void post(const std::string& url, std::string_view, std::function<void(NetworkResponse)> callback,
              const NetworkRequestOptions& options) override {
        get(url, std::move(callback), options);
    }
    void shutdown() override {}

    std::map<std::string, int> requests;
};

void settle(HeadlessTabHarness& harness) {
    for (int i = 0; i < 8; ++i) harness.tick();
}
}  // namespace

TEST(ResourceRetryTest, AMissingImageIsRequestedOncePerDocumentHoweverOftenThePageRebuilds) {
    auto owned = std::make_unique<DdgFixtureNetwork>();
    auto* network = owned.get();
    HeadlessTabHarness harness(std::move(owned), /*fallback=*/nullptr, Hummingbird::create_resource_provider(),
                               Hummingbird::create_image_decoder());
    harness.set_viewport({0.0f, 0.0f, 1024.0f, 768.0f});

    harness.navigate(kPage);
    settle(harness);
    ASSERT_EQ(network->requests[kPage], 1);
    ASSERT_EQ(network->requests[kStylesheet], 1);

    // The missing images the first layout asked for.
    std::map<std::string, int> missing_after_load;
    for (const auto& [url, count] : network->requests) {
        if (url != kPage && url != kStylesheet) missing_after_load[url] = count;
    }
    ASSERT_FALSE(missing_after_load.empty()) << "the fixture no longer references an image the server lacks";
    bool saw_the_reported_icon = false;
    for (const auto& [url, count] : missing_after_load) {
        EXPECT_EQ(count, 1) << url;
        auto view = harness.resource_view(url, Hummingbird::Engine::ResourceType::Image);
        ASSERT_TRUE(view.has_value()) << url;
        EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Failed) << url;
        if (url.find("/assets/loupe_white.png") != std::string::npos) saw_the_reported_icon = true;
    }
    EXPECT_TRUE(saw_the_reported_icon) << "the reported /assets/loupe_white.png was not among the requests";

    // The rebuilds an interaction causes: the one the trace named, three times.
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(harness.tab().refresh_styles_for_interaction(harness.context(), harness.viewport()));
        settle(harness);
    }

    for (const auto& [url, count] : missing_after_load) {
        EXPECT_EQ(network->requests[url], 1) << url << " was requested again after it had failed";
    }
    EXPECT_EQ(network->requests[kPage], 1);
    EXPECT_EQ(network->requests[kStylesheet], 1);
}

// Retrying is the user's call: a reload starts the document over, and with it
// every resource on it.
TEST(ResourceRetryTest, AReloadAsksForTheMissingImageAgain) {
    auto owned = std::make_unique<DdgFixtureNetwork>();
    auto* network = owned.get();
    HeadlessTabHarness harness(std::move(owned), /*fallback=*/nullptr, Hummingbird::create_resource_provider(),
                               Hummingbird::create_image_decoder());
    harness.set_viewport({0.0f, 0.0f, 1024.0f, 768.0f});

    harness.navigate(kPage);
    settle(harness);
    std::string icon;
    for (const auto& [url, count] : network->requests) {
        if (url.find("/assets/loupe_white.png") != std::string::npos) icon = url;
    }
    ASSERT_FALSE(icon.empty());
    ASSERT_EQ(network->requests[icon], 1);

    harness.tab().reload();
    settle(harness);
    EXPECT_EQ(network->requests[icon], 2);
}
