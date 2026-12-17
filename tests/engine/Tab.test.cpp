#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/platform_api/IScriptEngine.h"
#include "core/platform_api/ImageDecoderFactory.h"
#include "core/platform_api/InputEvent.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "layout/geometry/ScrollContainer.h"
#include "layout/replaced/RenderSvg.h"
#include "test_utils/HeadlessTabHarness.h"
#include "test_utils/SvgLocalFileProbe.h"
#include "test_utils/TestFakes.h"

namespace {
using Hummingbird::NetworkResponse;
using Hummingbird::Test::DeferredNetwork;
using Hummingbird::Test::HeadlessTabHarness;
using Hummingbird::Test::InlineImageDecoder;
using Hummingbird::Test::InlineNetwork;
using Hummingbird::Test::RoutingNetwork;

class TlsFailureNetwork final : public Hummingbird::INetwork {
public:
    explicit TlsFailureNetwork(std::string body) : body_(std::move(body)) {}

    void get(const std::string& url, std::function<void(NetworkResponse)> callback,
             const Hummingbird::NetworkRequestOptions& options = {}) override {
        NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        last_allow_insecure_ = options.allow_insecure;
        if (options.allow_insecure) {
            response.status = 200;
            response.body = body_;
        } else {
            response.error = Hummingbird::NetworkError::TlsVerificationFailed;
        }
        if (callback) callback(std::move(response));
    }

    void post(const std::string& url, std::string_view body, std::function<void(NetworkResponse)> callback,
              const Hummingbird::NetworkRequestOptions& options = {}) override {
        (void)body;
        get(url, std::move(callback), options);
    }

    void shutdown() override {}

    bool last_allow_insecure() const { return last_allow_insecure_; }

private:
    std::string body_;
    bool last_allow_insecure_ = false;
};
}  // namespace

TEST(EngineTabTest, NavigateAndBuildsDocument) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <meta charset="utf-8">
    <title>Tab Test</title>
    <style>
      body { margin: 10px; }
      p { color: #333; }
    </style>
  </head>
  <body>
    <p>Hello from Tab</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);

    harness.navigate("https://example.dev");

    EXPECT_TRUE(harness.tick());
    harness.paint(false);

    EXPECT_FALSE(harness.tick());
    EXPECT_EQ(harness.tab().requested_url(), "https://example.dev");
}

TEST(EngineTabTest, FetchesLinkedStylesheet) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <link rel="stylesheet" href="styles/main.css">
  </head>
  <body>
    <p>Styled text</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://acme.test", html);
    network->set_response("https://acme.test/styles/main.css", "p { color: #cc0000; }");

    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    harness.navigate("https://acme.test");
    harness.tick();
    harness.tick();

    auto view =
        harness.resource_view("https://acme.test/styles/main.css", Hummingbird::Engine::ResourceType::Stylesheet);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(view->body, "p { color: #cc0000; }");

    EXPECT_NE(std::find(network_ptr->requested().begin(), network_ptr->requested().end(),
                        "https://acme.test/styles/main.css"),
              network_ptr->requested().end());
}

TEST(EngineTabTest, FetchesLinkedImage) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <img SRC="images/logo.png" alt="logo">
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://acme.test", html);
    network->set_response("https://acme.test/images/logo.png", "PNGDATA");

    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider),
                               std::make_unique<InlineImageDecoder>());

    harness.navigate("https://acme.test");
    harness.tick();
    harness.tick();

    auto view = harness.resource_view("https://acme.test/images/logo.png", Hummingbird::Engine::ResourceType::Image);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(view->body, "PNGDATA");
    ASSERT_NE(view->image, nullptr);
    EXPECT_EQ(view->image->width, 2);
    EXPECT_EQ(view->image->height, 2);

    EXPECT_NE(std::find(network_ptr->requested().begin(), network_ptr->requested().end(),
                        "https://acme.test/images/logo.png"),
              network_ptr->requested().end());
}

TEST(EngineTabTest, RebuildsWhenStylesheetArrives) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <link rel="stylesheet" href="styles/main.css">
  </head>
  <body>
    <p>Styled text</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<DeferredNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://acme.test", html);
    network->defer_response("https://acme.test/styles/main.css", "p { color: blue; }");

    auto fallback = std::make_unique<DeferredNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    harness.navigate("https://acme.test");
    EXPECT_TRUE(harness.tick());
    EXPECT_FALSE(harness.tick());

    auto view =
        harness.resource_view("https://acme.test/styles/main.css", Hummingbird::Engine::ResourceType::Stylesheet);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Loading);

    network_ptr->complete("https://acme.test/styles/main.css");
    EXPECT_TRUE(harness.tick());
}

TEST(EngineTabTest, ExtensionCssInjectionUpdatesStylePipeline) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p>Styled by extension</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test", html);
    network->set_response("https://acme.test/ext.png", "PNGDATA");
    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider),
                               std::make_unique<InlineImageDecoder>());

    harness.navigate("https://acme.test");
    ASSERT_TRUE(harness.tick());

    EXPECT_TRUE(harness.tab().insert_extension_css("body { background-image: url('/ext.png'); }"));
    EXPECT_TRUE(harness.tick());
    EXPECT_TRUE(harness.tick());

    auto view = harness.resource_view("https://acme.test/ext.png", Hummingbird::Engine::ResourceType::Image);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
}

TEST(EngineTabTest, ExtensionCssInsertedBeforeNavigateAppliesOnDocumentBuild) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p>Styled by extension</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test", html);
    network->set_response("https://acme.test/ext-before-nav.png", "PNGDATA");
    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider),
                               std::make_unique<InlineImageDecoder>());

    EXPECT_TRUE(harness.tab().insert_extension_css("body { background-image: url('/ext-before-nav.png'); }"));
    harness.navigate("https://acme.test");
    EXPECT_TRUE(harness.tick());
    EXPECT_TRUE(harness.tick());

    auto view = harness.resource_view("https://acme.test/ext-before-nav.png", Hummingbird::Engine::ResourceType::Image);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
}

TEST(EngineTabTest, ExtensionCssInjectionInvalidatesOnceWithoutResourceFollowups) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p>Styled by extension</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test", html);
    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    harness.navigate("https://acme.test");
    ASSERT_TRUE(harness.tick());

    EXPECT_TRUE(harness.tab().insert_extension_css("p { color: #111111; }"));
    EXPECT_TRUE(harness.tick());
    EXPECT_FALSE(harness.tick());
}

TEST(EngineTabTest, ExtensionCssInjectedBeforeNavigationDoesNotDoubleRebuildOnCommit) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p>Commit budget test</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test", html);
    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    EXPECT_TRUE(harness.tab().insert_extension_css("p { color: #222222; }"));
    harness.navigate("https://acme.test");
    EXPECT_TRUE(harness.tick());
    EXPECT_FALSE(harness.tick());
}

TEST(EngineTabTest, DuplicateExtensionCssDoesNotTriggerExtraInvalidation) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p>Duplicate CSS budget test</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test", html);
    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    harness.navigate("https://acme.test");
    ASSERT_TRUE(harness.tick());

    EXPECT_TRUE(harness.tab().insert_extension_css("p { color: #333333; }"));
    EXPECT_TRUE(harness.tick());
    EXPECT_FALSE(harness.tick());

    EXPECT_TRUE(harness.tab().insert_extension_css("p { color: #333333; }"));
    EXPECT_FALSE(harness.tick());
}

TEST(EngineTabTest, NavigationCommitUrlIsExposedOncePerCommittedDocument) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p>Commit test</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<DeferredNetwork>();
    auto* network_ptr = network.get();
    network->defer_response("https://acme.test", html);
    auto fallback = std::make_unique<DeferredNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    harness.navigate("https://acme.test");
    EXPECT_TRUE(harness.tick());
    EXPECT_FALSE(harness.tab().consume_navigation_commit_url().has_value());
    EXPECT_FALSE(harness.tick());
    EXPECT_FALSE(harness.tab().consume_navigation_commit_url().has_value());

    network_ptr->complete("https://acme.test");
    EXPECT_TRUE(harness.tick());

    auto first = harness.tab().consume_navigation_commit_url();
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(*first, "https://acme.test");
    EXPECT_FALSE(harness.tab().consume_navigation_commit_url().has_value());
}

TEST(EngineTabTest, HitTestResolvesLink) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <a HREF="/next">Next</a>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 200, 200});

    harness.navigate("https://example.dev");
    EXPECT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{10.0f, 12.0f};
    auto link = harness.tab().hit_test_link(point, harness.viewport());
    ASSERT_TRUE(link.has_value());
    EXPECT_EQ(*link, "https://example.dev/next");
}

TEST(EngineTabTest, InspectAtDescribesElementUnderPoint) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>body { margin: 0; } #box { display: block; width: 100px; height: 40px; margin: 10px; padding: 5px; }</style></head>
  <body>
    <div id="box" class="panel">hi</div>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 200, 200});
    harness.navigate("https://example.dev");
    EXPECT_TRUE(harness.tick());

    // A point inside the #box border area (origin ~10,10; 110x50 border box).
    auto info = harness.tab().inspect_at({30.0f, 30.0f}, harness.viewport());
    ASSERT_TRUE(info.has_value());
    EXPECT_NE(info->find("<div>"), std::string::npos);
    EXPECT_NE(info->find("#box"), std::string::npos);
    EXPECT_NE(info->find("panel"), std::string::npos);
    EXPECT_NE(info->find("display=block"), std::string::npos);
    EXPECT_NE(info->find("rect="), std::string::npos);

    // A point outside any element returns nothing.
    EXPECT_FALSE(harness.tab().inspect_at({190.0f, 190.0f}, harness.viewport()).has_value());
}

// The inspector reports the box the CLICK lands on, which is the deepest one —
// and that is often not the box that put it there.
//
// This is seznam.cz's headline, in shape: a `<button>` inside a wrapper `<div>`
// inside a `<span>`. Chasing why those headlines had grown by 18px, four rounds
// of clicking produced the button and the chevron inside it and could never
// produce the wrapper, because a wrapper is never the topmost thing at a point.
// The question an inspector is really being asked is "why is this here", and
// that is an ancestor question.
TEST(EngineTabTest, InspectorReportsTheAncestorChain) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    body, h3, a, span, div, button { margin: 0; padding: 0; }
    .pos-rel { position: relative; }
    .wrapper { display: block; }
    .badge { display: block; width: 70px; }
  </style></head>
  <body>
    <h3><a class="title">Headline</a><span class="pos-rel">&nbsp;<div class="wrapper"><button
      class="badge">Summary</button></div></span></h3>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 300});
    harness.navigate("https://example.dev");
    EXPECT_TRUE(harness.tick());

    // Find the button by sweeping, because its exact y depends on font metrics
    // and the point of the test is the CHAIN, not the coordinate.
    std::optional<std::string> info;
    for (float y = 1.0f; y < 120.0f && !info.has_value(); y += 2.0f) {
        auto hit = harness.tab().inspect_at({10.0f, y}, harness.viewport());
        if (hit && hit->find("<button>") != std::string::npos) {
            info = hit;
        }
    }
    ASSERT_TRUE(info.has_value()) << "never hit the button";

    // The wrapper is the box that explains the button's position, and it is the
    // one a click can never select.
    EXPECT_NE(info->find("wrapper"), std::string::npos) << "the chain does not name the wrapper: " << *info;
    // Each ancestor carries the three declarations that decide where a box ends
    // up — display, position, width. That triple is the whole point: reading
    // `div.wrapper[block,static,…]` off one click is what turned a seznam.cz
    // investigation from four rounds of guessing into an answer.
    EXPECT_NE(info->find("div.wrapper[block,static,"), std::string::npos)
        << "the chain omits the declarations that decide layout: " << *info;

    // The `<span class="pos-rel">` is deliberately NOT in this chain, and its
    // absence is itself correct: CSS 2.1 §9.2.1.1 splits the span around the
    // block-level wrapper and hoists the wrapper to the nearest block container,
    // so the wrapper's parent really is the `<h3>`. The chain reports the tree
    // as it is, which is the only way it could have shown that the hoist
    // happened.
    const size_t wrapper_at = info->find("div.wrapper");
    const size_t h3_at = info->find("< h3[");
    ASSERT_NE(h3_at, std::string::npos) << "the chain does not reach the block container: " << *info;
    EXPECT_LT(wrapper_at, h3_at) << "the wrapper is not the h3's child; the hoist did not happen: " << *info;
}

TEST(EngineTabTest, HitTestSkipsPointerEventsNone) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>a { pointer-events: none; }</style></head>
  <body>
    <a HREF="/next">Next</a>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 200, 200});
    harness.navigate("https://example.dev");
    EXPECT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{10.0f, 12.0f};
    // The anchor is transparent to hit-testing, so the click falls through.
    EXPECT_FALSE(harness.tab().hit_test_link(point, harness.viewport()).has_value());
}

TEST(EngineTabTest, HitTestSkipsVisibilityHidden) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>a { visibility: hidden; }</style></head>
  <body>
    <a HREF="/next">Next</a>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 200, 200});
    harness.navigate("https://example.dev");
    EXPECT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{10.0f, 12.0f};
    EXPECT_FALSE(harness.tab().hit_test_link(point, harness.viewport()).has_value());
}

TEST(EngineTabTest, HitTestSkipsEmptyClipRect) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>a { position: absolute; top: 0; left: 0; clip: rect(0 0 0 0); }</style></head>
  <body>
    <a HREF="/next">Next</a>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 200, 200});
    harness.navigate("https://example.dev");
    EXPECT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{4.0f, 6.0f};
    // The clipped-away anchor is hidden from hit-testing.
    EXPECT_FALSE(harness.tab().hit_test_link(point, harness.viewport()).has_value());
}

TEST(EngineTabTest, FocusesInputAndEditsValue) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <input value="hi">
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    EXPECT_TRUE(harness.tab().focus_input_at(point, harness.viewport()));
    EXPECT_TRUE(harness.tab().has_focused_input());

    EXPECT_TRUE(harness.tab().handle_text_input("!"));
    auto value = harness.tab().focused_input_value();
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(*value, "hi!");

    Hummingbird::InputEvent backspace_event;
    backspace_event.type = Hummingbird::EventType::KeyDown;
    backspace_event.key.key = Hummingbird::Key::Backspace;
    auto backspace_result = harness.tab().handle_key_down(backspace_event);
    EXPECT_TRUE(backspace_result.handled);
    value = harness.tab().focused_input_value();
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(*value, "hi");
}

TEST(EngineTabTest, FocusPrefersTextInputOverOverlappingSubmitInput) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form>
      <input id="search" type="text" value="">
      <input id="submit" type="submit" value="Search">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    ASSERT_TRUE(harness.tab().focus_input_at(point, harness.viewport()));
    ASSERT_TRUE(harness.tab().handle_text_input("duck"));

    auto value = harness.tab().focused_input_value();
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(*value, "duck");
}

TEST(EngineTabTest, AutofocusInputIsFocusedAfterDocumentLoad) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form>
      <input id="search" name="q" autofocus>
      <input id="submit" type="submit" value="Search">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    EXPECT_TRUE(harness.tab().has_focused_input());
    EXPECT_TRUE(harness.tab().handle_text_input("hello"));
    auto value = harness.tab().focused_input_value();
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(*value, "hello");
}

TEST(EngineTabTest, SubmitsFocusedFormAsGet) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form action="/search" method="GET">
      <input name="q">
      <input name="lang" value="en">
      <button>Search</button>
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    EXPECT_TRUE(harness.tab().focus_input_at(point, harness.viewport()));
    EXPECT_TRUE(harness.tab().handle_text_input("hello world"));

    Hummingbird::InputEvent enter_event;
    enter_event.type = Hummingbird::EventType::KeyDown;
    enter_event.key.key = Hummingbird::Key::Enter;
    auto result = harness.tab().handle_key_down(enter_event);
    EXPECT_TRUE(result.handled);
    ASSERT_TRUE(result.submitted_form.has_value());
    EXPECT_EQ(result.submitted_form->url, "https://example.dev/search?q=hello+world&lang=en");
    EXPECT_EQ(result.submitted_form->method, Hummingbird::Engine::FormSubmitMethod::Get);
}

TEST(EngineTabTest, FormWithEmptyMethodSubmitsAsGet) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form action="/search" method="">
      <input name="q" value="test">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    EXPECT_TRUE(harness.tab().focus_input_at(point, harness.viewport()));

    Hummingbird::InputEvent enter_event;
    enter_event.type = Hummingbird::EventType::KeyDown;
    enter_event.key.key = Hummingbird::Key::Enter;
    auto result = harness.tab().handle_key_down(enter_event);
    EXPECT_TRUE(result.handled);
    ASSERT_TRUE(result.submitted_form.has_value());
    EXPECT_EQ(result.submitted_form->url, "https://example.dev/search?q=test");
    EXPECT_EQ(result.submitted_form->method, Hummingbird::Engine::FormSubmitMethod::Get);
}

TEST(EngineTabTest, SubmitsInputSubmitControlByClick) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form action="/search" method="get">
      <input id="submit" type="submit" value="Search">
      <input name="q" value="saturn">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    auto submitted = harness.tab().submit_form_at(point, harness.viewport());
    ASSERT_TRUE(submitted.has_value());
    EXPECT_EQ(submitted->url, "https://example.dev/search?q=saturn");
    EXPECT_EQ(submitted->method, Hummingbird::Engine::FormSubmitMethod::Get);
}

// DDG-shaped regression: an absolutely-positioned submit button must only
// capture clicks inside its own box. Nodes kept in the hit-test walk to reach
// absolute descendants must not resolve for points outside themselves.
TEST(EngineTabTest, AbsoluteSubmitButtonDoesNotCaptureClicksOutsideItsBox) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      form { position: relative; width: 280px; height: 40px; }
      #submit { position: absolute; top: 0; right: 0; width: 40px; height: 40px; }
    </style>
  </head>
  <body>
    <form action="/search" method="get">
      <input name="q" value="saturn">
      <input id="submit" type="submit" value="S">
    </form>
    <p>plain page text far below the form</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    // Clicking empty space well below the form must not submit anything.
    Hummingbird::Layout::Point outside{150.0f, 180.0f};
    EXPECT_FALSE(harness.tab().submit_form_at(outside, harness.viewport()).has_value());

    // Clicking the absolute button itself still submits.
    Hummingbird::Layout::Point on_button{260.0f, 20.0f};
    auto submitted = harness.tab().submit_form_at(on_button, harness.viewport());
    ASSERT_TRUE(submitted.has_value());
    EXPECT_EQ(submitted->url, "https://example.dev/search?q=saturn");
}

TEST(EngineTabTest, SubmitsInputSubmitControlWithFormAttribute) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <input id="submit" type="submit" form="search-form" value="Search">
    <form id="search-form" action="/search" method="get">
      <input name="q" value="venus">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    auto submitted = harness.tab().submit_form_at(point, harness.viewport());
    ASSERT_TRUE(submitted.has_value());
    EXPECT_EQ(submitted->url, "https://example.dev/search?q=venus");
    EXPECT_EQ(submitted->method, Hummingbird::Engine::FormSubmitMethod::Get);
}

TEST(EngineTabTest, EnterSubmitsFormWithInputSubmitControl) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form action="/search" method="get">
      <input name="q">
      <input type="submit" value="Search">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    EXPECT_TRUE(harness.tab().focus_input_at(point, harness.viewport()));
    EXPECT_TRUE(harness.tab().handle_text_input("pluto"));

    Hummingbird::InputEvent enter_event;
    enter_event.type = Hummingbird::EventType::KeyDown;
    enter_event.key.key = Hummingbird::Key::Enter;
    auto result = harness.tab().handle_key_down(enter_event);
    EXPECT_TRUE(result.handled);
    ASSERT_TRUE(result.submitted_form.has_value());
    EXPECT_EQ(result.submitted_form->url, "https://example.dev/search?q=pluto");
    EXPECT_EQ(result.submitted_form->method, Hummingbird::Engine::FormSubmitMethod::Get);
}

TEST(EngineTabTest, EnterSubmitsPostFormWithEncodedBody) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form action="/html/" method="post">
      <input name="q">
      <input type="submit" value="Search">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    EXPECT_TRUE(harness.tab().focus_input_at(point, harness.viewport()));
    EXPECT_TRUE(harness.tab().handle_text_input("duck duck go"));

    Hummingbird::InputEvent enter_event;
    enter_event.type = Hummingbird::EventType::KeyDown;
    enter_event.key.key = Hummingbird::Key::Enter;
    auto result = harness.tab().handle_key_down(enter_event);
    EXPECT_TRUE(result.handled);
    ASSERT_TRUE(result.submitted_form.has_value());
    EXPECT_EQ(result.submitted_form->url, "https://example.dev/html/");
    EXPECT_EQ(result.submitted_form->method, Hummingbird::Engine::FormSubmitMethod::Post);
    EXPECT_EQ(result.submitted_form->body, "q=duck+duck+go");
    EXPECT_EQ(result.submitted_form->content_type, "application/x-www-form-urlencoded");
}

TEST(EngineTabTest, TextareaNewlineStaysInFormPayloadUntilSubmitControlIsClicked) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      textarea { width: 200px; height: 64px; }
      input[type=submit] { width: 80px; position: absolute; left: 220px; top: 0; }
    </style>
  </head>
  <body>
    <form action="/comment" method="post">
      <textarea name="text" rows="3"></textarea><input type="submit" value="add comment">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 400, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point textarea_point{12.0f, 12.0f};
    EXPECT_TRUE(harness.tab().focus_input_at(textarea_point, harness.viewport()));
    EXPECT_TRUE(harness.tab().handle_text_input("first line"));

    Hummingbird::InputEvent enter_event;
    enter_event.type = Hummingbird::EventType::KeyDown;
    enter_event.key.key = Hummingbird::Key::Enter;
    auto enter_result = harness.tab().handle_key_down(enter_event);
    EXPECT_TRUE(enter_result.handled);
    EXPECT_FALSE(enter_result.submitted_form.has_value());

    EXPECT_TRUE(harness.tab().handle_text_input("second line"));
    auto submitted = harness.tab().submit_form_at({230.0f, 12.0f}, harness.viewport());
    ASSERT_TRUE(submitted.has_value());
    EXPECT_EQ(submitted->url, "https://example.dev/comment");
    EXPECT_EQ(submitted->method, Hummingbird::Engine::FormSubmitMethod::Post);
    // A line break is submitted as CRLF (HTML "create an entry").
    EXPECT_EQ(submitted->body, "text=first+line%0D%0Asecond+line");
}

// An edit form arrives with the draft already in the textarea's content. It must
// render, be editable, and round-trip through submission — the case that made
// the value live in the `value` attribute rather than in a child text node.
TEST(EngineTabTest, PrefilledTextareaSubmitsItsParsedContent) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      textarea { width: 200px; height: 64px; }
      input[type=submit] { width: 80px; position: absolute; left: 220px; top: 0; }
    </style>
  </head>
  <body>
    <form action="/comment" method="post">
      <textarea name="text" rows="3">saved &amp; draft</textarea><input type="submit" value="update">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 400, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    // Focusing puts the caret at the end of the existing draft, so typing appends.
    Hummingbird::Layout::Point textarea_point{12.0f, 12.0f};
    EXPECT_TRUE(harness.tab().focus_input_at(textarea_point, harness.viewport()));
    EXPECT_TRUE(harness.tab().handle_text_input("!"));

    auto submitted = harness.tab().submit_form_at({230.0f, 12.0f}, harness.viewport());
    ASSERT_TRUE(submitted.has_value());
    EXPECT_EQ(submitted->body, "text=saved+%26+draft%21");
}

// End-to-end regression on the pinned DuckDuckGo HTML homepage snapshot
// (tests/fixtures/ddg): drive the real focus -> type -> submit -> navigate flow
// through the tab. Guards the exact DDG form contract (POST to /html/, the
// autofocused name="q" search box) so a regression in autofocus, text editing,
// or form submission fails CI.
TEST(EngineTabTest, DdgHomepageSnapshotFocusTypeSubmitFlow) {
    std::ifstream file(std::string(HB_TEST_FIXTURE_DIR) + "/ddg/ddg_home.html", std::ios::binary);
    ASSERT_TRUE(file) << "missing fixture ddg/ddg_home.html";
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const std::string html = buffer.str();
    ASSERT_FALSE(html.empty());

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 1024, 768});
    harness.navigate("https://html.duckduckgo.com/html/");
    ASSERT_TRUE(harness.tick());

    // The search box carries `autofocus`, so typing lands there with no click.
    ASSERT_TRUE(harness.tab().has_focused_input());
    EXPECT_TRUE(harness.tab().handle_text_input("hummingbird browser"));
    auto typed = harness.tab().focused_input_value();
    ASSERT_TRUE(typed.has_value());
    EXPECT_EQ(*typed, "hummingbird browser");

    // Enter submits the form as a POST to the resolved action with the query.
    Hummingbird::InputEvent enter_event;
    enter_event.type = Hummingbird::EventType::KeyDown;
    enter_event.key.key = Hummingbird::Key::Enter;
    auto result = harness.tab().handle_key_down(enter_event);
    EXPECT_TRUE(result.handled);
    ASSERT_TRUE(result.submitted_form.has_value());
    EXPECT_EQ(result.submitted_form->url, "https://html.duckduckgo.com/html/");
    EXPECT_EQ(result.submitted_form->method, Hummingbird::Engine::FormSubmitMethod::Post);
    EXPECT_NE(result.submitted_form->body.find("q=hummingbird+browser"), std::string::npos)
        << "form body was: " << result.submitted_form->body;
}

TEST(EngineTabTest, ClickSubmitReturnsPostFormSubmission) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form action="/html/" method="post">
      <input type="submit" value="Search">
      <input name="q" value="venus">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    auto submitted = harness.tab().submit_form_at(point, harness.viewport());
    ASSERT_TRUE(submitted.has_value());
    EXPECT_EQ(submitted->url, "https://example.dev/html/");
    EXPECT_EQ(submitted->method, Hummingbird::Engine::FormSubmitMethod::Post);
    EXPECT_EQ(submitted->body, "q=venus");
    EXPECT_EQ(submitted->content_type, "application/x-www-form-urlencoded");
}

TEST(EngineTabTest, SubmitsButtonWithFormAttribute) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <button form="search-form">Search</button>
    <form id="search-form" action="/search" method="get">
      <input name="q" value="moon">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    auto submitted = harness.tab().submit_form_at(point, harness.viewport());
    ASSERT_TRUE(submitted.has_value());
    EXPECT_EQ(submitted->url, "https://example.dev/search?q=moon");
    EXPECT_EQ(submitted->method, Hummingbird::Engine::FormSubmitMethod::Get);
}

TEST(EngineTabTest, ButtonWithEmptyTypeDefaultsToSubmit) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <form action="/search" method="get">
      <button type="">Search</button>
      <input name="q" value="mars">
    </form>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.set_viewport({0, 0, 300, 200});
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());

    Hummingbird::Layout::Point point{12.0f, 12.0f};
    auto submitted = harness.tab().submit_form_at(point, harness.viewport());
    ASSERT_TRUE(submitted.has_value());
    EXPECT_EQ(submitted->url, "https://example.dev/search?q=mars");
    EXPECT_EQ(submitted->method, Hummingbird::Engine::FormSubmitMethod::Get);
}

TEST(EngineTabTest, UpdatesRequestedUrlFromEffectiveUrl) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p>Redirected</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    const std::string effective_url = "https://www.acme.com/software/thttpd/";
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html, effective_url),
                               std::make_unique<InlineNetwork>(html, effective_url), std::move(provider), nullptr);
    harness.set_viewport({0, 0, 200, 200});

    harness.navigate("http://acme.com/software/thttpd");
    EXPECT_TRUE(harness.tick());

    EXPECT_EQ(harness.tab().requested_url(), effective_url);
}

TEST(EngineTabTest, ResolvesRelativeResourcesFromNormalizedUrl) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <link rel="stylesheet" href="styles/site.css">
  </head>
  <body>
    <img src="../img/logo.png" alt="logo">
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://acme.test/dir/page.html", html);
    network->set_response("https://acme.test/dir/styles/site.css", "body { color: red; }");
    network->set_response("https://acme.test/img/logo.png", "PNGDATA");

    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider),
                               std::make_unique<InlineImageDecoder>());

    harness.navigate("acme.test/dir/page.html");
    EXPECT_TRUE(harness.tick());
    EXPECT_TRUE(harness.tick());

    const auto& requested = network_ptr->requested();
    EXPECT_NE(std::find(requested.begin(), requested.end(), "https://acme.test/dir/page.html"), requested.end());
    EXPECT_NE(std::find(requested.begin(), requested.end(), "https://acme.test/dir/styles/site.css"), requested.end());
    EXPECT_NE(std::find(requested.begin(), requested.end(), "https://acme.test/img/logo.png"), requested.end());
    EXPECT_EQ(harness.tab().requested_url(), "https://acme.test/dir/page.html");
}

TEST(EngineTabTest, MarksResourcesFailedWhenFetchReturnsEmpty) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <img src="missing.png" alt="missing">
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test/page.html", html);
    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    harness.navigate("https://acme.test/page.html");
    EXPECT_TRUE(harness.tick());

    auto view = harness.resource_view("https://acme.test/missing.png", Hummingbird::Engine::ResourceType::Image);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Loading);

    EXPECT_FALSE(harness.tick());
    view = harness.resource_view("https://acme.test/missing.png", Hummingbird::Engine::ResourceType::Image);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Failed);
}

TEST(EngineTabTest, ClearsResourcesOnNavigationSwap) {
    const std::string html_first = R"HTML(
<!doctype html>
<html>
  <body>
    <img src="first.png" alt="first">
  </body>
</html>
)HTML";

    const std::string html_second = R"HTML(
<!doctype html>
<html>
  <body>
    <img src="second.png" alt="second">
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test/first.html", html_first);
    network->set_response("https://acme.test/second.html", html_second);
    network->set_response("https://acme.test/first.png", "FIRSTPNG");
    network->set_response("https://acme.test/second.png", "SECONDPING");

    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider),
                               std::make_unique<InlineImageDecoder>());

    harness.navigate("https://acme.test/first.html");
    EXPECT_TRUE(harness.tick());
    EXPECT_TRUE(harness.tick());

    auto first_view = harness.resource_view("https://acme.test/first.png", Hummingbird::Engine::ResourceType::Image);
    ASSERT_TRUE(first_view.has_value());
    EXPECT_EQ(first_view->state, Hummingbird::Engine::ResourceState::Ready);

    harness.navigate("https://acme.test/second.html");
    EXPECT_TRUE(harness.tick());

    first_view = harness.resource_view("https://acme.test/first.png", Hummingbird::Engine::ResourceType::Image);
    EXPECT_FALSE(first_view.has_value());

    EXPECT_TRUE(harness.tick());
    auto second_view = harness.resource_view("https://acme.test/second.png", Hummingbird::Engine::ResourceType::Image);
    ASSERT_TRUE(second_view.has_value());
    EXPECT_EQ(second_view->state, Hummingbird::Engine::ResourceState::Ready);
}

TEST(EngineTabTest, RequestsStylesheetsInDocumentOrder) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <link rel="stylesheet" href="a.css">
    <link rel="stylesheet" href="b.css">
  </head>
  <body>
    <p>Order</p>
  </body>
</html>
)HTML";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<RoutingNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://acme.test/page.html", html);
    network->set_response("https://acme.test/a.css", "p { color: red; }");
    network->set_response("https://acme.test/b.css", "p { color: blue; }");

    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    harness.navigate("https://acme.test/page.html");
    EXPECT_TRUE(harness.tick());

    const auto& requested = network_ptr->requested();
    auto it_a = std::find(requested.begin(), requested.end(), "https://acme.test/a.css");
    auto it_b = std::find(requested.begin(), requested.end(), "https://acme.test/b.css");
    ASSERT_NE(it_a, requested.end());
    ASSERT_NE(it_b, requested.end());
    EXPECT_LT(std::distance(requested.begin(), it_a), std::distance(requested.begin(), it_b));
}

TEST(EngineTabTest, ShowsTlsWarningPageOnVerificationFailure) {
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<TlsFailureNetwork>("<html><body>ok</body></html>");
    auto* network_ptr = network.get();
    auto fallback = std::make_unique<InlineNetwork>("<html><body>fallback</body></html>");

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);
    harness.navigate("https://badcert.test");
    EXPECT_TRUE(harness.tick());

    auto view = harness.resource_view("https://badcert.test", Hummingbird::Engine::ResourceType::Document);
    ASSERT_TRUE(view.has_value());
    EXPECT_NE(view->body.find("Secure connection failed"), std::string::npos);
    EXPECT_NE(view->body.find("https://badcert.test"), std::string::npos);
    EXPECT_EQ(harness.tab().security_state(), Hummingbird::SecurityState::InsecureTls);
    EXPECT_FALSE(network_ptr->last_allow_insecure());
}

TEST(EngineTabTest, AllowsInsecureReloadForCurrentHost) {
    const std::string html = "<html><body>ok</body></html>";
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    auto network = std::make_unique<TlsFailureNetwork>(html);
    auto* network_ptr = network.get();
    auto fallback = std::make_unique<InlineNetwork>("<html><body>fallback</body></html>");

    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);
    harness.navigate("https://badcert.test");
    EXPECT_TRUE(harness.tick());

    EXPECT_TRUE(harness.tab().allow_insecure_for_current_host());
    harness.tab().navigate(harness.tab().requested_url());
    EXPECT_TRUE(harness.tick());

    auto view = harness.resource_view("https://badcert.test", Hummingbird::Engine::ResourceType::Document);
    ASSERT_TRUE(view.has_value());
    EXPECT_NE(view->body.find("ok"), std::string::npos);
    EXPECT_TRUE(network_ptr->last_allow_insecure());
    EXPECT_EQ(harness.tab().security_state(), Hummingbird::SecurityState::InsecureTls);
}

TEST(EngineTabTest, DefersScriptExecutionAndLoadUntilExternalScriptArrives) {
    // 7.0.1: with an external <script src> still in flight, no script (and no
    // load event) runs; once the fetch completes, scripts run in document
    // order and their DOM writes reach layout. Observable via content height:
    // the script fills #out with enough text to wrap into multiple lines.
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p id="out">x</p>
    <script src="app.js"></script>
  </body>
</html>
)HTML";

    std::string filler;
    for (int i = 0; i < 60; ++i) filler += "wrapped words grow the layout ";
    const std::string script = "document.getElementById('out').textContent = '" + filler + "';";

    auto network = std::make_unique<DeferredNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://acme.test", html);
    network->defer_response("https://acme.test/app.js", script);

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    HeadlessTabHarness harness(std::move(network), std::make_unique<DeferredNetwork>(), std::move(provider), nullptr);

    harness.navigate("https://acme.test");
    harness.tick();  // document ready: parse, request script, defer execution
    harness.tick();  // nothing new: script still in flight

    auto pending = harness.resource_view("https://acme.test/app.js", Hummingbird::Engine::ResourceType::Script);
    ASSERT_TRUE(pending.has_value());
    EXPECT_NE(pending->state, Hummingbird::Engine::ResourceState::Ready);
    const float height_before = harness.tab().content_height();

    network_ptr->complete("https://acme.test/app.js");
    harness.tick();  // script batch: run deferred scripts, rebuild, dispatch load

    auto ready = harness.resource_view("https://acme.test/app.js", Hummingbird::Engine::ResourceType::Script);
    ASSERT_TRUE(ready.has_value());
    EXPECT_EQ(ready->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_GT(harness.tab().content_height(), height_before);
}

TEST(EngineTabTest, ManyMutationsInOneHandlerProduceExactlyOnePass) {
    // 7.4.1 invalidation budget: a click handler that makes 100 DOM mutations
    // must produce exactly one style+layout pass, not one per mutation.
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p id="hit">click me</p>
    <ul id="list"></ul>
    <script>
      // Delegate on document so any bubbling click triggers it (7.4.1 test).
      document.addEventListener('click', function () {
        var list = document.getElementById('list');
        for (var i = 0; i < 100; i++) {
          var li = document.createElement('li');
          li.textContent = 'n' + i;
          list.appendChild(li);
        }
      });
    </script>
  </body>
</html>
)HTML";

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test", html);
    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), Hummingbird::create_resource_provider(),
                               nullptr);
    harness.navigate("https://acme.test");
    ASSERT_TRUE(harness.tick());  // build + run scripts (registers the handler)

    // Baseline after load; the click's 100 mutations should add exactly one pass.
    const size_t passes_before = harness.tab().style_layout_pass_count();
    auto result = harness.dispatch_click({12.0f, 12.0f});  // over the top-left "click me" text
    EXPECT_TRUE(result.mutated);                           // the handler ran and changed the DOM
    EXPECT_EQ(harness.tab().style_layout_pass_count(), passes_before + 1);
}

TEST(EngineTabTest, ScriptPaneScrollRequestsARepaintOnTheNextFrame) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    #pane { width: 100px; height: 100px; overflow: auto; }
    #tall { height: 900px; }
  </style></head>
  <body>
    <p id="hit" onclick="document.getElementById('pane').scrollTop = 300">click me</p>
    <div id="pane"><div id="tall"></div></div>
  </body>
</html>
)HTML";

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://scroll.test/", html);
    auto fallback = std::make_unique<RoutingNetwork>();
    HeadlessTabHarness harness(std::move(network), std::move(fallback), Hummingbird::create_resource_provider(),
                               nullptr);
    harness.navigate("https://scroll.test/");
    ASSERT_TRUE(harness.tick());
    EXPECT_FALSE(harness.tick()) << "the fixture must be idle before the scripted scroll";
    harness.paint(false);  // establish a retained display list at scrollTop == 0

    ASSERT_TRUE(harness.dispatch_click({12.0f, 12.0f}).handled);
    EXPECT_TRUE(harness.tick()) << "a moved inner pane must invalidate retained paint and request a frame";
}

TEST(EngineTabTest, BackForwardNavigatesFullPageHistory) {
    // 7.6.1: navigating A -> B, then back returns to A and forward returns to B;
    // a fresh navigation from a mid-history point truncates the forward entries.
    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://a.test/", "<html><body><p>PageA</p></body></html>");
    network->set_response("https://b.test/", "<html><body><p>PageB</p></body></html>");
    network->set_response("https://c.test/", "<html><body><p>PageC</p></body></html>");
    auto fallback = std::make_unique<RoutingNetwork>();
    HeadlessTabHarness harness(std::move(network), std::move(fallback), Hummingbird::create_resource_provider(),
                               nullptr);

    harness.navigate("https://a.test/");
    harness.tick();
    EXPECT_FALSE(harness.tab().can_go_back());
    EXPECT_FALSE(harness.tab().can_go_forward());

    harness.navigate("https://b.test/");
    harness.tick();
    EXPECT_TRUE(harness.tab().can_go_back());
    EXPECT_FALSE(harness.tab().can_go_forward());

    EXPECT_TRUE(harness.go_back());
    harness.tick();
    EXPECT_EQ(harness.tab().requested_url(), "https://a.test/");
    EXPECT_TRUE(harness.tab().can_go_forward());

    EXPECT_TRUE(harness.go_forward());
    harness.tick();
    EXPECT_EQ(harness.tab().requested_url(), "https://b.test/");

    // Go back to A, then navigate C: the forward entry (B) is discarded.
    EXPECT_TRUE(harness.go_back());
    harness.tick();
    EXPECT_EQ(harness.tab().requested_url(), "https://a.test/");
    harness.navigate("https://c.test/");
    harness.tick();
    EXPECT_FALSE(harness.tab().can_go_forward());  // B was truncated
    EXPECT_TRUE(harness.tab().can_go_back());
    EXPECT_TRUE(harness.go_back());
    harness.tick();
    EXPECT_EQ(harness.tab().requested_url(), "https://a.test/");
    EXPECT_FALSE(harness.tab().can_go_back());  // A is the start
}

TEST(EngineTabTest, BackForwardWalksFragmentRoutes) {
    // 7.6.1 + 7.2.5: fragment navigations are history entries, so back walks the
    // hash routes in place (no reload).
    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://spa.test/", "<html><body><p>App</p></body></html>");
    auto fallback = std::make_unique<RoutingNetwork>();
    HeadlessTabHarness harness(std::move(network), std::move(fallback), Hummingbird::create_resource_provider(),
                               nullptr);

    harness.navigate("https://spa.test/");
    harness.tick();
    harness.navigate_fragment("https://spa.test/#/active");
    harness.navigate_fragment("https://spa.test/#/completed");
    EXPECT_EQ(harness.tab().requested_url(), "https://spa.test/#/completed");

    EXPECT_TRUE(harness.go_back());
    EXPECT_EQ(harness.tab().requested_url(), "https://spa.test/#/active");
    EXPECT_TRUE(harness.go_back());
    EXPECT_EQ(harness.tab().requested_url(), "https://spa.test/");
    EXPECT_FALSE(harness.tab().can_go_back());

    EXPECT_TRUE(harness.go_forward());
    EXPECT_EQ(harness.tab().requested_url(), "https://spa.test/#/active");
}

TEST(EngineTabTest, BackVisitsEverySynchronousPushStateEntry) {
    const std::string html = R"HTML(
<!doctype html>
<html><body><script>
history.pushState({ step: 1 }, "", "/one");
history.pushState({ step: 2 }, "", "/two");
</script><p>App</p></body></html>
)HTML";

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://spa.test/app", html);
    auto fallback = std::make_unique<RoutingNetwork>();
    HeadlessTabHarness harness(std::move(network), std::move(fallback), Hummingbird::create_resource_provider(),
                               nullptr);

    harness.navigate("https://spa.test/app");
    harness.tick();
    EXPECT_EQ(harness.tab().requested_url(), "https://spa.test/two");

    ASSERT_TRUE(harness.go_back());
    EXPECT_EQ(harness.tab().requested_url(), "https://spa.test/one");
    ASSERT_TRUE(harness.go_back());
    EXPECT_EQ(harness.tab().requested_url(), "https://spa.test/app");
}

TEST(EngineTabTest, CrossOriginPushStateCannotChangeTheTabsAuthority) {
    const std::string html = R"HTML(
<!doctype html>
<html><body><p id="result">unset</p><script>
try {
  history.pushState({ stolen: true }, "", "https://victim.test/private");
  document.getElementById("result").textContent = "missing exception";
} catch (error) {
  document.getElementById("result").textContent = error.name;
}
</script></body></html>
)HTML";

    auto network = std::make_unique<RoutingNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://page.test/app", html);
    auto fallback = std::make_unique<RoutingNetwork>();
    HeadlessTabHarness harness(std::move(network), std::move(fallback), Hummingbird::create_resource_provider(),
                               nullptr);

    harness.navigate("https://page.test/app");
    ASSERT_TRUE(harness.tick());
    harness.paint();

    EXPECT_EQ(harness.tab().requested_url(), "https://page.test/app");
    EXPECT_EQ(harness.tab().security_state(), Hummingbird::SecurityState::Secure);
    EXPECT_FALSE(harness.tab().can_go_back()) << "a rejected push must not add a history entry";
    EXPECT_EQ(
        std::count(network_ptr->requested().begin(), network_ptr->requested().end(), "https://victim.test/private"), 0);
    EXPECT_NE(std::find(harness.context().drawn_texts.begin(), harness.context().drawn_texts.end(), "SecurityError"),
              harness.context().drawn_texts.end());
}

TEST(EngineTabTest, ScriptLocationHashSyncsTabUrlAndQueuesUrlBarUpdate) {
    // 7.7.3: a script assigning location.hash must update the tab's requested URL
    // in place and queue a URL-bar update for the app (no reload).
    const std::string html = R"HTML(
<!doctype html>
<html><body onload="location.hash = '#/active';"><p>hi</p></body></html>
)HTML";

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://todomvc.test/", html);
    auto fallback = std::make_unique<RoutingNetwork>();

    HeadlessTabHarness harness(std::move(network), std::move(fallback), Hummingbird::create_resource_provider(),
                               nullptr);
    harness.navigate("https://todomvc.test/");
    harness.tick();
    harness.tick();  // ensure the onload + script-URL poll have both run

    // The tab's requested URL now carries the script-set fragment.
    EXPECT_NE(std::string(harness.tab().requested_url()).find("#/active"), std::string::npos)
        << "requested_url=" << harness.tab().requested_url();

    // ...and the URL-bar update is queued exactly once.
    auto update = harness.tab().consume_url_bar_update();
    ASSERT_TRUE(update.has_value());
    EXPECT_NE(update->find("#/active"), std::string::npos);
    EXPECT_FALSE(harness.tab().consume_url_bar_update().has_value());  // consumed once
}

TEST(EngineTabTest, M7DemoPageLoadsExternalScriptFromAssets) {
    // Guards the shipped example.dev/m7 demo: its <script src> must resolve
    // through the bundled-asset probe and register Ready so the page's
    // document-order sequence actually runs in the app.
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto html = provider->load_text("assets/stub/pages/m7.html");
    ASSERT_TRUE(html.has_value()) << "demo page asset missing";

    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(*html), std::make_unique<InlineNetwork>(*html),
                               Hummingbird::create_resource_provider(), nullptr);

    harness.navigate("https://example.dev/m7");
    harness.tick();
    harness.tick();

    auto script =
        harness.resource_view("https://example.dev/assets/stub/pages/m7.js", Hummingbird::Engine::ResourceType::Script);
    ASSERT_TRUE(script.has_value()) << "external demo script was never requested";
    EXPECT_EQ(script->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_NE(script->body.find("step-external"), std::string::npos);
}

// Keyboard scrolling lands on an ABSOLUTE position, clamped to the content --
// the move behind Home and End. Asserted against the geometry rather than a
// number: End is "the last screen", which is content height less the viewport,
// whatever either happens to be.
TEST(EngineTabTest, ScrollToClampsToTheContentAtBothEnds) {
    std::string body;
    for (int i = 0; i < 80; ++i) {
        body += "<p>Paragraph " + std::to_string(i) + " keeps the page well past one screen.</p>\n";
    }
    const std::string html = "<!doctype html><html><body>" + body + "</body></html>";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());
    harness.paint(false);

    const float viewport_height = harness.viewport().height;
    auto& tab = harness.tab();
    // The guard that keeps the rest from passing on a short page: a document
    // that fits its viewport has nowhere to scroll and would satisfy every
    // assertion below with zeros.
    ASSERT_GT(tab.content_height(), viewport_height * 2.0f) << "the fixture must be taller than two screens";

    EXPECT_TRUE(tab.scroll_page_to(1.0e9f, viewport_height));
    EXPECT_FLOAT_EQ(tab.scroll_y(), tab.content_height() - viewport_height)
        << "End must land on the last screen, not past it";

    EXPECT_TRUE(tab.scroll_page_to(0.0f, viewport_height));
    EXPECT_FLOAT_EQ(tab.scroll_y(), 0.0f) << "Home must land on the first screen";

    EXPECT_TRUE(tab.scroll_page_to(-500.0f, viewport_height));
    EXPECT_FLOAT_EQ(tab.scroll_y(), 0.0f) << "a negative request clamps to the top rather than going above it";
}

// A page pinned with `overflow: hidden` on `html` — a modal's backdrop, a
// fullscreen app — refuses the keyboard exactly as it refuses the wheel. The
// first cut of the keys went straight to `scroll_by` and moved a pinned page
// the wheel would not; review finding.
TEST(EngineTabTest, KeyboardPageScrollsRefuseAPinnedViewport) {
    std::string body;
    for (int i = 0; i < 80; ++i) {
        body += "<p>Paragraph " + std::to_string(i) + " keeps the page well past one screen.</p>\n";
    }
    const std::string html =
        "<!doctype html><html><head><style>html { overflow: hidden; }</style></head><body>" + body + "</body></html>";

    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               std::move(provider), nullptr);
    harness.navigate("https://example.dev");
    ASSERT_TRUE(harness.tick());
    harness.paint(false);

    const float viewport_height = harness.viewport().height;
    auto& tab = harness.tab();
    ASSERT_GT(tab.content_height(), viewport_height * 2.0f) << "the fixture must be taller than two screens";
    ASSERT_FALSE(tab.page_may_scroll()) << "`overflow: hidden` on html must pin the viewport";

    EXPECT_FALSE(tab.scroll_page_to(1.0e9f, viewport_height)) << "End must report that it did not move";
    EXPECT_FLOAT_EQ(tab.scroll_y(), 0.0f) << "End moved a pinned page";
    EXPECT_FALSE(tab.scroll_page_by(-500.0f, viewport_height)) << "PageDown must report that it did not move";
    EXPECT_FLOAT_EQ(tab.scroll_y(), 0.0f) << "PageDown moved a pinned page";

    // A script scroll is not the user's, and `overflow: hidden` does not stop it.
    tab.scroll_by(-500.0f, viewport_height);
    EXPECT_FLOAT_EQ(tab.scroll_y(), 500.0f) << "a programmatic scroll must still move a pinned page";
}

namespace {
class ViewportTextContext : public Hummingbird::Test::TestGraphicsContext {
public:
    struct Text {
        std::string value;
        Hummingbird::Layout::Point position;
    };
    void draw_text(const std::string& text, float x, float y, const Hummingbird::TextStyle& style) override {
        texts.push_back({text, {x, y}});
        TestGraphicsContext::draw_text(text, x, y, style);
    }
    std::optional<Hummingbird::Layout::Point> position(std::string_view text) const {
        for (const auto& entry : texts) {
            if (entry.value == text) return entry.position;
        }
        return std::nullopt;
    }
    std::vector<Text> texts;
};

constexpr std::string_view kTwoAxisPage = R"HTML(
<!doctype html><html><head><style>
body { margin: 0; width: 1600px; height: 1200px; }
button { position: fixed; top: 10px; width: 70px; height: 30px; }
#left { left: 10px; } #top { left: 90px; } #by { left: 170px; }
#read { left: 250px; } #rebuild { left: 330px; }
#target { position: absolute; left: 200px; top: 100px; width: 80px; height: 30px; }
#fixed { position: fixed; left: 20px; top: 220px; }
#status { position: fixed; left: 20px; top: 260px; }
</style></head><body>
<button id="left" onclick="window.scrollTo({left:120})">Left</button>
<button id="top" onclick="window.scrollTo({top:80})">Top</button>
<button id="by" onclick="window.scrollBy({left:30,top:20})">By</button>
<button id="read" onclick="document.getElementById('status').textContent = window.scrollX + ',' + window.pageXOffset + ',' + window.scrollY + ',' + window.pageYOffset">Read</button>
<button id="rebuild" onclick="document.body.setAttribute('data-rebuilt','yes')">Rebuild</button>
<a id="target" href="/hit">TARGET</a><span id="fixed">FIXED</span><span id="status">Ready</span>
</body></html>)HTML";

void load_two_axis_page(HeadlessTabHarness& harness) {
    harness.set_viewport({0.0f, 0.0f, 400.0f, 300.0f});
    harness.navigate("https://scroll.test/");
    ASSERT_TRUE(harness.tick());
}

// Fixed-time driver for T-M10-REVIEW-SCHEDULED-SCROLL-1. Two 140px panes with
// 500px content, a page larger than the viewport, and one counting `scroll`
// listener per target. Ticks take an explicit time so timers fire on exact
// frames.
class ScheduledScrollTabTest : public testing::Test {
protected:
    void SetUp() override {
        const std::string html = R"HTML(<!doctype html><html><head><style>
          body { margin:0; padding:0; width:1600px; height:1200px; }
          .pane { position:absolute; top:100px; width:140px; height:140px; overflow:auto; }
          #a { left:10px; } #b { left:200px; }
          .content { position:relative; width:500px; height:500px; }
          .marker { position:absolute; left:90px; top:90px; }
          #rootMarker { position:absolute; left:500px; top:350px; }
          </style></head><body>
          <div id="a" class="pane"><div class="content"><span class="marker">PANE_A</span></div></div>
          <div id="b" class="pane"><div class="content"><span class="marker">PANE_B</span></div></div>
          <span id="rootMarker">ROOT_MARKER</span>
          <script>
            var a=document.getElementById('a'), b=document.getElementById('b');
            var aEvents=0, bEvents=0, rootEvents=0;
            a.addEventListener('scroll',function(){aEvents++;});
            b.addEventListener('scroll',function(){bEvents++;});
            document.addEventListener('scroll',function(){rootEvents++;});
          </script></body></html>)HTML";
        auto script = Hummingbird::create_script_engine();
        script_ = script.get();
        harness_ = std::make_unique<HeadlessTabHarness>(
            std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
            Hummingbird::create_resource_provider(), nullptr, std::move(script));
        harness_->navigate("https://scroll.test/");
        ASSERT_TRUE(tick(0));
        ASSERT_FALSE(tick(0));
        paint();  // Establish the retained display list before any callback runs.
    }

    bool tick(int milliseconds) {
        return harness_->tab().tick(graphics_, harness_->viewport(),
                                    Hummingbird::Core::Clock::time_point{} + std::chrono::milliseconds(milliseconds));
    }
    void eval(std::string_view script) {
        const auto result = script_->eval(script, "scheduled-scroll-test");
        ASSERT_TRUE(result.ok) << result.error;
    }
    void paint() {
        graphics_.texts.clear();
        harness_->tab().paint(graphics_, harness_->viewport(), false);
    }
    void expect_move(std::string_view marker, Hummingbird::Layout::Point before, Hummingbird::Layout::Point offset) {
        const auto after = graphics_.position(marker);
        ASSERT_TRUE(after) << marker;
        EXPECT_FLOAT_EQ(after->x, before.x - offset.x);
        EXPECT_FLOAT_EQ(after->y, before.y - offset.y);
    }

    std::unique_ptr<HeadlessTabHarness> harness_;
    Hummingbird::IScriptEngine* script_ = nullptr;
    ViewportTextContext graphics_;
};
}  // namespace

// A callback's scroll write paints in the tick the callback ran in; its
// `scroll` event fires at the next tick's flush (HTML runs the scroll steps
// before the animation-frame callbacks).
TEST_F(ScheduledScrollTabTest, TimerPaneScrollPaintsInCurrentTick) {
    const auto before = graphics_.position("PANE_A");
    ASSERT_TRUE(before);
    const auto passes = harness_->tab().style_layout_pass_count();
    eval("setTimeout(function(){a.scrollTop=40; a.scrollTop=50; a.scrollLeft=60;},10)");
    EXPECT_FALSE(tick(9));
    EXPECT_TRUE(tick(10)) << "the scroll-only timer must request paint immediately";
    EXPECT_EQ(harness_->tab().style_layout_pass_count(), passes) << "scrolling must not need a DOM rebuild";
    paint();
    expect_move("PANE_A", *before, {60, 50});
    eval("if(aEvents!==0) throw new Error('the timer scroll event must wait for the next flush')");
    (void)tick(11);
    eval("if(aEvents!==1 || bEvents!==0 || rootEvents!==0) throw new Error('wrong next-frame event count')");
    EXPECT_FALSE(tick(12));
    eval("if(aEvents!==1) throw new Error('duplicate scroll event')");
}

TEST_F(ScheduledScrollTabTest, AnimationFramePaneScrollPaintsInCurrentTick) {
    const auto before = graphics_.position("PANE_A");
    ASSERT_TRUE(before);
    const auto passes = harness_->tab().style_layout_pass_count();
    eval("requestAnimationFrame(function(){a.scrollTo(60,50);})");
    EXPECT_TRUE(tick(16)) << "the scroll-only animation callback must request paint immediately";
    EXPECT_EQ(harness_->tab().style_layout_pass_count(), passes);
    paint();
    expect_move("PANE_A", *before, {60, 50});
    eval("if(aEvents!==0) throw new Error('the frame scroll event must wait for the next flush')");
    (void)tick(32);
    eval("if(aEvents!==1 || bEvents!==0 || rootEvents!==0) throw new Error('wrong next-frame event count')");
    EXPECT_FALSE(tick(48));
}

TEST_F(ScheduledScrollTabTest, ListenerScrollsPaintNowAndDispatchOncePerContainerNextTick) {
    const auto before_a = graphics_.position("PANE_A");
    const auto before_b = graphics_.position("PANE_B");
    ASSERT_TRUE(before_a);
    ASSERT_TRUE(before_b);
    eval(R"JS(
      a.addEventListener('scroll',function(){
        if(aEvents===1){a.scrollTo(60,50); b.scrollTo(30,20);}
      });
      requestAnimationFrame(function(){a.scrollTo(20,20); b.scrollTo(10,10);});
    )JS");
    EXPECT_TRUE(tick(16));
    paint();
    expect_move("PANE_A", *before_a, {20, 20});
    expect_move("PANE_B", *before_b, {10, 10});
    eval("if(aEvents!==0 || bEvents!==0) throw new Error('frame moves dispatched before the next flush')");
    EXPECT_TRUE(tick(32)) << "the listener's moves must paint in the flush's tick";
    paint();
    expect_move("PANE_A", *before_a, {60, 50});
    expect_move("PANE_B", *before_b, {30, 20});
    eval("if(aEvents!==1 || bEvents!==1) throw new Error('container dispatched twice in one frame')");
    (void)tick(48);
    eval("if(aEvents!==2 || bEvents!==2) throw new Error('listener moves lost their next-frame event')");
    EXPECT_FALSE(tick(64));
}

TEST_F(ScheduledScrollTabTest, ListenerMovingAnUnqueuedPaneDefersItsEvent) {
    const auto before_b = graphics_.position("PANE_B");
    ASSERT_TRUE(before_b);
    eval(R"JS(
      a.addEventListener('scroll',function(){b.scrollTo(30,20);});
      setTimeout(function(){a.scrollTop=20;},10);
    )JS");
    EXPECT_TRUE(tick(10));
    eval("if(aEvents!==0 || bEvents!==0) throw new Error('timer move dispatched before the next flush')");
    EXPECT_TRUE(tick(20));
    paint();
    expect_move("PANE_B", *before_b, {30, 20});
    eval("if(aEvents!==1 || bEvents!==0) throw new Error('listener move dispatched in the same frame')");
    (void)tick(30);
    eval("if(aEvents!==1 || bEvents!==1) throw new Error('missing deferred pane event')");
    EXPECT_FALSE(tick(40));
}

// Guard, not a repaint regression: the DOM mutation rebuilds and repaints on
// its own. It pins that a rebuild keeps both the frame's and the listener's
// scroll offsets and that the event timing holds across rebuilds.
TEST_F(ScheduledScrollTabTest, CallbackAndListenerMutationsPreserveScrollAcrossRebuilds) {
    const auto before = graphics_.position("PANE_A");
    ASSERT_TRUE(before);
    const auto passes = harness_->tab().style_layout_pass_count();
    eval(R"JS(
      a.addEventListener('scroll',function(){
        if(aEvents===1){a.scrollTo(60,50); a.setAttribute('data-listener','yes');}
      });
      requestAnimationFrame(function(){a.scrollTo(20,20); a.setAttribute('data-frame','yes');});
    )JS");
    EXPECT_TRUE(tick(16));
    EXPECT_EQ(harness_->tab().style_layout_pass_count(), passes + 1);
    paint();
    expect_move("PANE_A", *before, {20, 20});
    eval("if(aEvents!==0 || a.scrollLeft!==20 || a.scrollTop!==20) throw new Error('rebuild lost the frame scroll')");
    EXPECT_TRUE(tick(32));
    EXPECT_EQ(harness_->tab().style_layout_pass_count(), passes + 2);
    paint();
    expect_move("PANE_A", *before, {60, 50});
    eval(
        "if(aEvents!==1 || a.scrollLeft!==60 || a.scrollTop!==50) throw new Error('rebuild lost the listener scroll')");
    (void)tick(48);
    eval("if(aEvents!==2) throw new Error('rebuild lost deferred event')");
    EXPECT_FALSE(tick(64));
}

// Guard, not a repaint regression: a page scroll write already repaints
// through the viewport scroll sink. It pins both axes through the root alias and
// one `scroll` event at the next flush.
TEST_F(ScheduledScrollTabTest, ScheduledRootAliasScrollPaintsBothAxesAndDispatchesOnce) {
    const auto before = graphics_.position("ROOT_MARKER");
    ASSERT_TRUE(before);
    eval(R"JS(
      requestAnimationFrame(function(){document.scrollingElement.scrollLeft=120;});
      setTimeout(function(){document.scrollingElement.scrollTop=80;},10);
    )JS");
    EXPECT_TRUE(tick(16));
    EXPECT_FLOAT_EQ(harness_->tab().scroll_x(), 120);
    EXPECT_FLOAT_EQ(harness_->tab().scroll_y(), 80);
    paint();
    expect_move("ROOT_MARKER", *before, {120, 80});
    eval("if(rootEvents!==0) throw new Error('root scroll dispatched before the next flush')");
    (void)tick(32);
    eval("if(rootEvents!==1 || aEvents!==0 || bEvents!==0) throw new Error('root alias dispatched twice')");
    EXPECT_FALSE(tick(48));
}

// Gutenberg's S007#2 probes. HTML's "update the rendering" runs the scroll
// steps before the animation-frame callbacks, so the MDN throttling pattern
// `scroll -> requestAnimationFrame(update)` must run `update` in the same tick
// as the wheel turn. Running callbacks before the flush (21c1d32) delays it a
// tick, which makes scroll-linked effects trail the content by one frame.
TEST_F(ScheduledScrollTabTest, PaneWheelScrollListenerRafRunsInTheSameTick) {
    eval("var frames=0; a.addEventListener('scroll',function(){requestAnimationFrame(function(){frames++;});});");
    harness_->tab().scroll_at({50, 150}, -30, harness_->viewport());
    (void)tick(16);
    eval("if(aEvents!==1 || frames!==1) throw new Error('aEvents='+aEvents+' frames='+frames)");
}

TEST_F(ScheduledScrollTabTest, PageWheelScrollListenerRafRunsInTheSameTick) {
    eval(
        "var frames=0; document.addEventListener('scroll',function(){requestAnimationFrame(function(){frames++;});});");
    harness_->tab().scroll_at({700, 500}, -30, harness_->viewport());
    (void)tick(16);
    eval("if(rootEvents!==1 || frames!==1) throw new Error('rootEvents='+rootEvents+' frames='+frames)");
}

TEST(EngineTabTest, HorizontalViewportScrollMovesPaintAndHitTestingTogether) {
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(std::string(kTwoAxisPage)),
                               std::make_unique<InlineNetwork>(std::string(kTwoAxisPage)),
                               Hummingbird::create_resource_provider());
    load_two_axis_page(harness);
    ViewportTextContext graphics;
    harness.tab().paint(graphics, harness.viewport(), false);
    const auto before = graphics.position("TARGET");
    const auto fixed_before = graphics.position("FIXED");
    ASSERT_TRUE(before);
    ASSERT_TRUE(fixed_before);
    EXPECT_FALSE(harness.tab().hit_test_link({85.0f, 105.0f}, harness.viewport()));

    // No mutation or tick here: the cached display list itself must notice X.
    ASSERT_TRUE(harness.dispatch_click({15.0f, 15.0f}).handled);
    ASSERT_FLOAT_EQ(harness.tab().scroll_x(), 120.0f);
    graphics.texts.clear();
    harness.tab().paint(graphics, harness.viewport(), false);
    const auto after = graphics.position("TARGET");
    const auto fixed_after = graphics.position("FIXED");
    ASSERT_TRUE(after);
    ASSERT_TRUE(fixed_after);
    EXPECT_FLOAT_EQ(after->x, before->x - 120.0f);
    EXPECT_FLOAT_EQ(after->y, before->y);
    EXPECT_FLOAT_EQ(fixed_after->x, fixed_before->x);
    EXPECT_FLOAT_EQ(fixed_after->y, fixed_before->y);
    EXPECT_EQ(harness.tab().hit_test_link({85.0f, 105.0f}, harness.viewport()), "https://scroll.test/hit");
    EXPECT_FALSE(harness.tab().hit_test_link({205.0f, 105.0f}, harness.viewport()));
}

TEST(EngineTabTest, ViewportScriptReadsBothAxesAndVerticalInputPreservesHorizontalScroll) {
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(std::string(kTwoAxisPage)),
                               std::make_unique<InlineNetwork>(std::string(kTwoAxisPage)),
                               Hummingbird::create_resource_provider());
    load_two_axis_page(harness);
    ASSERT_TRUE(harness.dispatch_click({15.0f, 15.0f}).handled);
    ASSERT_TRUE(harness.dispatch_click({95.0f, 15.0f}).handled);
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 120.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 80.0f);
    ASSERT_TRUE(harness.dispatch_click({175.0f, 15.0f}).handled);
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 150.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 100.0f);
    ASSERT_TRUE(harness.dispatch_click({255.0f, 15.0f}).mutated);
    harness.context().drawn_texts.clear();
    harness.paint();
    EXPECT_NE(std::find(harness.context().drawn_texts.begin(), harness.context().drawn_texts.end(), "150,150,100,100"),
              harness.context().drawn_texts.end());

    // A real rebuild follows the readout mutation; both axes must survive it.
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 150.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 100.0f);
    harness.tab().scroll_at({390.0f, 290.0f}, -40.0f, harness.viewport());
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 150.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 140.0f);
    ASSERT_TRUE(harness.tab().scroll_page_to(0.0f, harness.viewport().height));
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 150.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 0.0f);
    ASSERT_TRUE(harness.tab().scroll_page_by(-60.0f, harness.viewport().height));
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 150.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 60.0f);
}

TEST(EngineTabTest, ViewportScrollClampsAfterContentShrinkAndResize) {
    const std::string html = R"HTML(<!doctype html><html><head><style>
      body { margin: 0; padding: 0; } #extent { width: 1600px; height: 1200px; }
      button { position: fixed; top: 10px; left: 10px; width: 80px; height: 30px; }
      #shrink { left: 100px; }
      </style></head><body><div id="extent"></div>
      <button onclick="window.scrollTo(1e9,1e9)">End</button>
      <button id="shrink" onclick="document.getElementById('extent').setAttribute('style','width:600px;height:500px')">Shrink</button>
      </body></html>)HTML";
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               Hummingbird::create_resource_provider());
    load_two_axis_page(harness);
    ASSERT_TRUE(harness.dispatch_click({15.0f, 15.0f}).handled);
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 1200.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 900.0f);
    ASSERT_TRUE(harness.dispatch_click({105.0f, 15.0f}).mutated);
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 200.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 200.0f);
    harness.set_viewport({0.0f, 0.0f, 550.0f, 450.0f});
    ASSERT_TRUE(harness.tick());
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 50.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 50.0f);
    harness.set_viewport({0.0f, 0.0f, 900.0f, 700.0f});
    ASSERT_TRUE(harness.tick());
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 0.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 0.0f);
}

TEST(EngineTabTest, FragmentAndScrollIntoViewReachHorizontalViewportOverflow) {
    const std::string html = R"HTML(<!doctype html><html><head><style>
      body { margin: 0; width: 1600px; height: 1200px; }
      #target { position: absolute; left: 700px; top: 500px; width: 80px; height: 30px; }
      button { position: fixed; left: 10px; top: 100px; width: 80px; height: 30px; }
      </style></head><body><a id="target" href="/found">FOUND</a>
      <button onclick="document.getElementById('target').scrollIntoView()">Find</button>
      </body></html>)HTML";
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               Hummingbird::create_resource_provider());
    load_two_axis_page(harness);
    ASSERT_TRUE(harness.navigate_fragment("https://scroll.test/#target").hash_changed);
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 700.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 500.0f);
    EXPECT_EQ(harness.tab().hit_test_link({5.0f, 5.0f}, harness.viewport()), "https://scroll.test/found");
    // A second document resets Tab state; this pass exercises the JS path.
    harness.navigate("https://scroll.test/");
    ASSERT_TRUE(harness.tick());
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 0.0f);
    ASSERT_TRUE(harness.dispatch_click({15.0f, 105.0f}).handled);
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 700.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 500.0f);
    harness.paint();
    EXPECT_NE(std::find(harness.context().drawn_texts.begin(), harness.context().drawn_texts.end(), "FOUND"),
              harness.context().drawn_texts.end());
}

TEST(EngineTabTest, ScrollingElementSharesBothViewportAxesAndSurvivesRebuilds) {
    const std::string html = R"HTML(<!doctype html><html><head><style>
      body { margin:0; padding:0; width:1600px; height:1200px; }
      button { position:fixed; top:10px; width:80px; height:30px; }
      #write { left:10px; } #by { left:100px; } #window { left:190px; } #read { left:280px; }
      #status { position:fixed; left:20px; top:220px; }
      </style></head><body>
      <button id="write" onclick="document.scrollingElement.scrollLeft=120; document.scrollingElement.scrollTo({top:80}); document.documentElement.scrollTop=90">Write</button>
      <button id="by" onclick="document.scrollingElement.scrollBy(30,10)">By</button>
      <button id="window" onclick="window.scrollTo(200,160)">Window</button>
      <button id="read" onclick="var r=document.scrollingElement; document.getElementById('status').textContent=[r===document.documentElement,r.scrollLeft,window.scrollX,r.scrollTop,window.scrollY,r.clientWidth,r.clientHeight,r.scrollWidth,r.scrollHeight].join(',')">Read</button>
      <span id="status">Ready</span></body></html>)HTML";
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(html), std::make_unique<InlineNetwork>(html),
                               Hummingbird::create_resource_provider());
    load_two_axis_page(harness);
    ASSERT_TRUE(harness.dispatch_click({15.0f, 15.0f}).handled);
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 120.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 90.0f);
    ASSERT_TRUE(harness.dispatch_click({105.0f, 15.0f}).handled);
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 150.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 100.0f);
    ASSERT_TRUE(harness.dispatch_click({285.0f, 15.0f}).mutated);
    harness.paint();
    EXPECT_NE(std::find(harness.context().drawn_texts.begin(), harness.context().drawn_texts.end(),
                        "true,150,150,100,100,400,300,1600,1200"),
              harness.context().drawn_texts.end());
    EXPECT_FLOAT_EQ(harness.tab().scroll_x(), 150.0f);
    EXPECT_FLOAT_EQ(harness.tab().scroll_y(), 100.0f);
    // Window writes are visible through the same live alias after its rebuild.
    ASSERT_TRUE(harness.dispatch_click({195.0f, 15.0f}).handled);
    ASSERT_TRUE(harness.dispatch_click({285.0f, 15.0f}).mutated);
    harness.context().drawn_texts.clear();
    harness.paint();
    EXPECT_NE(std::find(harness.context().drawn_texts.begin(), harness.context().drawn_texts.end(),
                        "true,200,200,160,160,400,300,1600,1200"),
              harness.context().drawn_texts.end());
}

// --- load_progress: the facts the headless screenshot settles on -----------

TEST(TabLoadProgressTest, NothingIsReadyBeforeTheFirstResponse) {
    auto network = std::make_unique<DeferredNetwork>();
    auto* network_ptr = network.get();
    network->defer_response("https://progress.test/", "<html><body><p>hi</p></body></html>");
    HeadlessTabHarness harness(std::move(network), std::make_unique<DeferredNetwork>(),
                               Hummingbird::create_resource_provider(), nullptr);
    harness.navigate("https://progress.test/");
    (void)harness.tick();

    auto progress = harness.tab().load_progress();
    EXPECT_FALSE(progress.document_ready);
    EXPECT_FALSE(progress.load_event_dispatched);
    EXPECT_EQ(progress.resources_in_flight, 1u) << "the document itself is on the wire";
    EXPECT_FALSE(progress.idle());

    network_ptr->complete("https://progress.test/");
    (void)harness.tick();
    progress = harness.tab().load_progress();
    EXPECT_TRUE(progress.document_ready);
    EXPECT_TRUE(progress.load_event_dispatched);
    EXPECT_EQ(progress.resources_in_flight, 0u);
    EXPECT_FALSE(progress.document_failed);
    EXPECT_TRUE(progress.idle());
}

TEST(TabLoadProgressTest, AnImageOnTheWireKeepsThePageBusyUntilItLands) {
    const std::string html =
        R"(<html><body><img src="https://progress.test/a.png" width="10" height="10"></body></html>)";
    auto network = std::make_unique<DeferredNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://progress.test/", html);
    network->defer_response("https://progress.test/a.png", "png-bytes");
    HeadlessTabHarness harness(std::move(network), std::make_unique<DeferredNetwork>(),
                               Hummingbird::create_resource_provider(), std::make_unique<InlineImageDecoder>());
    harness.navigate("https://progress.test/");
    (void)harness.tick();

    auto progress = harness.tab().load_progress();
    EXPECT_TRUE(progress.document_ready);
    EXPECT_TRUE(progress.load_event_dispatched);
    EXPECT_EQ(progress.resources_in_flight, 1u);
    EXPECT_FALSE(progress.idle());

    network_ptr->complete("https://progress.test/a.png");
    (void)harness.tick();
    progress = harness.tab().load_progress();
    EXPECT_EQ(progress.resources_in_flight, 0u);
    EXPECT_TRUE(progress.idle());
}

namespace {
// Records fills so a test can find the overlay scroll thumb: the page's thumb
// is the only thing painted in the 6px strip 2px in from the right edge.
class FillRecordingContext final : public Hummingbird::Test::TestGraphicsContext {
public:
    void fill_rect(const Hummingbird::Layout::Rect& rect, const Hummingbird::Color& /*color*/) override {
        fills.push_back(rect);
    }
    int thumb_fills(const Hummingbird::Layout::Rect& viewport) const {
        using Metrics = Hummingbird::Layout::Scroll::ThumbMetrics;
        const float left = viewport.x + viewport.width - Metrics::kThickness - Metrics::kMargin;
        const float right = viewport.x + viewport.width - Metrics::kMargin;
        int count = 0;
        for (const auto& rect : fills) {
            if (rect.x >= left - 0.5f && rect.x + rect.width <= right + 0.5f && rect.width > 0.0f) ++count;
        }
        return count;
    }
    std::vector<Hummingbird::Layout::Rect> fills;
};
}  // namespace

// S009#3: hiding the scroll thumbs is a setting of the TAB, not of the
// document, so it must survive navigation; and changing it must drop the
// retained display list, or a page already painted keeps its old thumbs.
TEST(EngineTabTest, HiddenScrollIndicatorsStayHiddenAcrossNavigation) {
    const std::string page =
        "<!doctype html><html><body style='margin:0'><div style='height:3000px'></div></body></html>";
    HeadlessTabHarness harness(std::make_unique<InlineNetwork>(page), std::make_unique<InlineNetwork>(page),
                               Hummingbird::create_resource_provider());
    auto paint_thumbs = [&harness]() {
        FillRecordingContext graphics;
        harness.tab().paint(graphics, harness.viewport(), false);
        return graphics.thumb_fills(harness.viewport());
    };
    auto load = [&harness](std::string_view url) {
        harness.navigate(url);
        for (int i = 0; i < 8 && harness.tick(); ++i) {
        }
    };

    load("https://thumbs.test/a");
    EXPECT_GT(paint_thumbs(), 0) << "control: a tall page paints its thumb by default";

    harness.tab().set_scroll_indicators_visible(false);
    EXPECT_EQ(paint_thumbs(), 0) << "the retained list must be dropped when the setting changes";

    load("https://thumbs.test/b");
    EXPECT_EQ(paint_thumbs(), 0) << "the setting must survive navigation";

    harness.tab().set_scroll_indicators_visible(true);
    EXPECT_GT(paint_thumbs(), 0);
}

TEST(TabLoadProgressTest, LoadWaitsForAnExternalScript) {
    const std::string html =
        R"(<html><body><script src="https://progress.test/app.js"></script><p>x</p></body></html>)";
    auto network = std::make_unique<DeferredNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://progress.test/", html);
    network->defer_response("https://progress.test/app.js", "var loaded = true;");
    HeadlessTabHarness harness(std::move(network), std::make_unique<DeferredNetwork>(),
                               Hummingbird::create_resource_provider(), nullptr);
    harness.navigate("https://progress.test/");
    (void)harness.tick();

    auto progress = harness.tab().load_progress();
    EXPECT_TRUE(progress.document_ready);
    EXPECT_FALSE(progress.load_event_dispatched) << "load must wait for the external script";
    EXPECT_FALSE(progress.idle());

    network_ptr->complete("https://progress.test/app.js");
    (void)harness.tick();
    progress = harness.tab().load_progress();
    EXPECT_TRUE(progress.load_event_dispatched);
    EXPECT_TRUE(progress.idle());
}

TEST(TabLoadProgressTest, AFetchAwaitingItsAnswerKeepsThePageBusy) {
    const std::string html = R"(<html><body><p id="out">waiting</p><script>
        fetch('https://progress.test/api').then(function (r) { return r.text(); })
          .then(function (t) { document.getElementById('out').textContent = t; });
        </script></body></html>)";
    auto network = std::make_unique<DeferredNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://progress.test/", html);
    network->defer_response("https://progress.test/api", "answered");
    HeadlessTabHarness harness(std::move(network), std::make_unique<DeferredNetwork>(),
                               Hummingbird::create_resource_provider(), nullptr);
    harness.navigate("https://progress.test/");
    (void)harness.tick();

    auto progress = harness.tab().load_progress();
    EXPECT_TRUE(progress.load_event_dispatched);
    EXPECT_EQ(progress.script_fetches_in_flight, 1u);
    EXPECT_FALSE(progress.idle());

    network_ptr->complete("https://progress.test/api");
    (void)harness.tick();
    progress = harness.tab().load_progress();
    EXPECT_EQ(progress.script_fetches_in_flight, 0u);
    EXPECT_TRUE(progress.idle());
}

TEST(TabLoadProgressTest, ATransportFailureIsReportedAndANewNavigationClearsIt) {
    auto network = std::make_unique<TlsFailureNetwork>("<html><body>ok</body></html>");
    HeadlessTabHarness harness(std::move(network), std::make_unique<InlineNetwork>("<html><body>x</body></html>"),
                               Hummingbird::create_resource_provider(), nullptr);
    harness.navigate("https://badcert.test");
    (void)harness.tick();
    auto progress = harness.tab().load_progress();
    EXPECT_TRUE(progress.document_ready) << "the error page is a document";
    EXPECT_TRUE(progress.document_failed);

    harness.navigate("https://example.dev/");
    progress = harness.tab().load_progress();
    EXPECT_FALSE(progress.document_failed);
    EXPECT_FALSE(progress.load_event_dispatched);
    EXPECT_FALSE(progress.document_ready);
}

// T-COOKIE-SCRIPT-HTTPONLY-1. `document.cookie = ...` is RFC 6265bis's
// "non-HTTP API": it may not overwrite, delete or plant an HttpOnly cookie. Each
// page re-sends the HttpOnly session cookie on a real response, then its script
// makes one attack; the jar is checked after each, and the final observable is
// the Cookie header the Tab sends on its next navigation.
TEST(EngineTabTest, DocumentCookieCannotOverwriteDeleteOrShadowAnHttpOnlyCookie) {
    struct Attack {
        const char* path;
        const char* write;
    };
    const Attack attacks[] = {
        {"/overwrite", "sid=evil; Path=/"},
        {"/delete", "sid=; Max-Age=0; Path=/"},
        // A domain cookie of the same name and path, which would otherwise sit
        // beside (or replace) the host-only session cookie.
        {"/shadow", "sid=evil; Domain=app.test; Path=/"},
        {"/plant", "planted=1; HttpOnly; Path=/"},
        {"/theme", "theme=dark; Path=/"},
    };

    auto network = std::make_unique<RoutingNetwork>();
    auto* routes = network.get();
    for (const auto& attack : attacks) {
        const std::string url = std::string("https://app.test") + attack.path;
        routes->set_response(url, std::string("<!doctype html><html><body><script>document.cookie = '") + attack.write +
                                      "';</script></body></html>");
        Hummingbird::Core::HttpHeaders served;
        served.add("Set-Cookie", "sid=real; HttpOnly; Path=/");
        routes->set_response_headers(url, std::move(served));
    }
    routes->set_response("https://app.test/next", "<!doctype html><html><body>next</body></html>");

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    HeadlessTabHarness harness(std::move(network), std::make_unique<RoutingNetwork>(),
                               Hummingbird::create_resource_provider(), nullptr, nullptr, jar);
    auto load = [&](const std::string& url) {
        harness.navigate(url);
        for (int i = 0; i < 8 && harness.tick(); ++i) {
        }
    };

    for (const auto& attack : attacks) {
        SCOPED_TRACE(attack.write);
        load(std::string("https://app.test") + attack.path);
        int sid_count = 0;
        for (const auto& cookie : jar->entries()) {
            if (cookie.name == "sid") {
                ++sid_count;
                EXPECT_EQ(cookie.value, "real");
                EXPECT_TRUE(cookie.http_only);
            }
            EXPECT_NE(cookie.name, "planted") << "a script may not create an HttpOnly cookie";
        }
        EXPECT_EQ(sid_count, 1) << "the HttpOnly session cookie must survive, alone";
    }

    // A non-HttpOnly cookie is still the script's to set, and the server sees
    // its own session cookie unchanged.
    load("https://app.test/next");
    const auto& requested = routes->requested();
    const auto next = std::find(requested.begin(), requested.end(), "https://app.test/next");
    ASSERT_NE(next, requested.end());
    EXPECT_EQ(routes->sent_headers()[static_cast<size_t>(next - requested.begin())].get("Cookie"),
              "sid=real; theme=dark");
}

// --- T-SVG-IMAGE-LOCAL-FILE-1, end to end ------------------------------------
//
// An http page carries an SVG `<image>` pointing at a file on this machine,
// once inline and once as an `<img>` SVG, through the real parser, serializer,
// resource loader and image decoder. The inline markup is the reported fixture
// (`brunel-seznam.html` svg #2: viewBox only, `xlink:href`, explicit
// `</image>`), with the probe file's path in place of the icon's.
namespace {
struct SvgProbeResult {
    bool inline_decoded = false;
    bool inline_painted = false;
    bool img_decoded = false;
    bool img_painted = false;
};

const Hummingbird::Layout::RenderSvg* find_render_svg(const Hummingbird::Layout::RenderObject* node) {
    if (!node) {
        return nullptr;
    }
    if (const auto* svg = dynamic_cast<const Hummingbird::Layout::RenderSvg*>(node)) {
        return svg;
    }
    for (const auto& child : node->get_children()) {
        if (const auto* found = find_render_svg(child.get())) {
            return found;
        }
    }
    return nullptr;
}

SvgProbeResult load_svg_probe_page(const std::string& href) {
    const std::string inline_svg =
        "<svg viewBox=\"0 0 40 40\" xmlns=\"http://www.w3.org/2000/svg\"><image xlink:href=\"" + href +
        "\" width=\"40\" height=\"40\"></image></svg>";
    const std::string html = "<!doctype html><html><body>" + inline_svg +
                             "<img src=\"https://acme.test/probe.svg\" width=\"40\" height=\"40\"></body></html>";

    auto network = std::make_unique<RoutingNetwork>();
    network->set_response("https://acme.test", html);
    network->set_response("https://acme.test/probe.svg",
                          Hummingbird::Test::svg_with_image("xlink:href=\"" + href + "\""));
    HeadlessTabHarness harness(std::move(network), std::make_unique<RoutingNetwork>(),
                               Hummingbird::create_resource_provider(), Hummingbird::create_image_decoder());
    harness.navigate("https://acme.test");
    for (int i = 0; i < 8 && harness.tick(); ++i) {
    }

    SvgProbeResult result;
    if (const auto* svg = find_render_svg(harness.tab().render_root()); svg && svg->image()) {
        result.inline_decoded = true;
        result.inline_painted = Hummingbird::Test::has_opaque_pixel(*svg->image());
    }
    const auto view = harness.resource_view("https://acme.test/probe.svg", Hummingbird::Engine::ResourceType::Image);
    if (view && view->image) {
        result.img_decoded = true;
        result.img_painted = Hummingbird::Test::has_opaque_pixel(*view->image);
    }
    return result;
}
}  // namespace

TEST(EngineTabTest, SvgOnAWebPageCannotPaintALocalFile) {
    const Hummingbird::Test::LocalPngProbe probe(std::filesystem::temp_directory_path() / "hb-svg-tab-probe.png");
    ASSERT_TRUE(probe.written());

    for (const std::string& href : {probe.path().generic_string(), probe.path().string()}) {
        SCOPED_TRACE(href);
        const auto result = load_svg_probe_page(href);
        ASSERT_TRUE(result.inline_decoded) << "the inline SVG must still be rasterized";
        EXPECT_FALSE(result.inline_painted) << "inline <svg><image> painted a local file";
        ASSERT_TRUE(result.img_decoded) << "the <img> SVG must still be decoded";
        EXPECT_FALSE(result.img_painted) << "<img src=*.svg> with <image> painted a local file";
    }
}

// The control that makes the test above mean something: the same page with
// the same pixel as `data:` paints on both paths.
TEST(EngineTabTest, SvgOnAWebPageStillPaintsADataImage) {
    const auto result = load_svg_probe_page(std::string(Hummingbird::Test::kRedPixelPngDataUrl));
    ASSERT_TRUE(result.inline_decoded);
    EXPECT_TRUE(result.inline_painted);
    ASSERT_TRUE(result.img_decoded);
    EXPECT_TRUE(result.img_painted);
}

namespace {
// Counts image draws by handle, so a test can tell whether a frame showed a
// store-owned image. The windowed shell paints as soon as the document is laid
// out, which is before its images arrive; the headless path waits for the page
// to go idle and so never sees this order.
class ImageDrawRecordingContext final : public Hummingbird::Test::TestGraphicsContext {
public:
    void draw_image(Hummingbird::ResourceRef image, const Hummingbird::Layout::Rect& dest) override {
        if (resolver_ && resolver_->resolve_image(image)) draws.push_back(dest);
    }
    std::vector<Hummingbird::Layout::Rect> draws;
};

struct LateImagePaint {
    bool tick_asked_for_repaint = false;
    size_t draws_before_arrival = 0;
    size_t draws_after_arrival = 0;
};

// Mirrors BrowserApp::tick + RenderCoordinator::render_if_needed: paint when
// the tab says it is dirty, with the images still on the wire; then let them
// land and paint the frame the tab asks for.
LateImagePaint paint_before_and_after_images_arrive(const std::string& html, const std::vector<std::string>& images) {
    auto network = std::make_unique<DeferredNetwork>();
    auto* network_ptr = network.get();
    network->set_response("https://late.test/html/", html);
    for (const auto& url : images) network->defer_response(url, "image-bytes");
    HeadlessTabHarness harness(std::move(network), std::make_unique<DeferredNetwork>(),
                               Hummingbird::create_resource_provider(), std::make_unique<InlineImageDecoder>());
    harness.set_viewport({0, 0, 1024, 712});
    harness.navigate("https://late.test/html/");
    (void)harness.tick();

    LateImagePaint result;
    ImageDrawRecordingContext first_frame;
    harness.tab().paint(first_frame, harness.viewport(), false);
    result.draws_before_arrival = first_frame.draws.size();

    for (const auto& url : images) network_ptr->complete(url);
    result.tick_asked_for_repaint = harness.tick();
    ImageDrawRecordingContext second_frame;
    harness.tab().paint(second_frame, harness.viewport(), false);
    result.draws_after_arrival = second_frame.draws.size();
    return result;
}
}  // namespace

// The user's report, 2026-12-11: html.duckduckgo.com in the windowed app shows
// neither the logo nor the search button's magnifier until the search field is
// clicked. Markup is the page's own; the declarations are the ones its
// stylesheet applies to these two elements at a 1024px viewport. Neither image
// can resize a box, so the arrival skips the relayout — and the relayout was
// the only thing dropping the display list recorded while they were missing.
// The field is autofocused, so the button's image is whichever of the two
// loupes the `:focus~` rule leaves it with; both are held back.
TEST(EngineTabTest, BackgroundImagesArrivingAfterTheFirstPaintAreDrawnOnTheNextFrame) {
    const std::string html = R"HTML(<!DOCTYPE html>
<html><head><style>
.logo_homepage{background-position:50% 50%;background-repeat:no-repeat;background-size:100%;color:rgba(0,0,0,0);text-indent:-9999px;font-size:0px}
.logo_homepage{width:205px;height:200px;display:block;position:relative;margin:0 auto;background-image:url("/assets/logo_homepage.normal.v109.svg")}
.search{position:relative;display:block;height:2.8em}
.search__button{width:1em;display:block;cursor:pointer;background:rgba(0,0,0,0);text-align:center;border:none;height:2.45em;line-height:2.45em;position:absolute;top:0;bottom:0;right:2px;left:auto;margin:auto;z-index:2;outline:none}
.search__button--hero,.search__button{min-width:26px;color:#999;font-size:1.25em;padding:0 .64em;height:auto;min-height:1.8em;margin-top:-1px;margin-bottom:-1px;margin-right:-3px;line-height:1.5;background-color:rgba(0,0,0,0);background-position:50% 50%;background-repeat:no-repeat}
.search__button.search__button--html{background-image:url(/assets/loupe_gray.png)}
.search__button.search__button--html:hover,.search__button.search__button--html:focus,.search:hover .search__button.search__button--html,.search:hover .search__button.search__button--html:focus,.search__input:hover~.search__button.search__button--html,.search__input:focus~.search__button.search__button--html{background-image:url(/assets/loupe_white.png)}
</style></head>
<body class="body--home body--html">
  <div id="content_wrapper_homepage" class="content-wrap--home">
  <div id="content_homepage" class="content--home">
    <div class="logo-wrap--home">
    <a title="About DuckDuckGo" class="logo_homepage" href="//duckduckgo.com/about.html">About DuckDuckGo</a>
    </div>
    <div class="search-wrap--home">
        <form name="x" id="search_form_homepage" class="search" action="/html/" method="post">
          <input name="q" autocomplete="off" id="search_form_input_homepage" class="search__input" type="text" autofocus />
          <input name="b" id="search_button_homepage" class="search__button search__button--html" value="" title="Search" alt="Search" type="submit" />
        </form>
    </div>
  </div>
  </div>
</body></html>)HTML";
    const auto result = paint_before_and_after_images_arrive(
        html, {"https://late.test/assets/logo_homepage.normal.v109.svg", "https://late.test/assets/loupe_gray.png",
               "https://late.test/assets/loupe_white.png"});

    EXPECT_EQ(result.draws_before_arrival, 0u) << "control: the first frame is painted before the images exist";
    EXPECT_TRUE(result.tick_asked_for_repaint);
    EXPECT_EQ(result.draws_after_arrival, 2u) << "the logo and the magnifier must both be on the frame after arrival";
}

// The same order for an <img>. This one is a GUARD, not a reproduction: an
// <img>'s first pixels always count as an intrinsic-size change (even here,
// where the box is already the decoder's 2x2), so the arrival relays out and
// the relayout drops the list. It pins that the placeholder recorded on the
// first frame is not what the next frame replays, whichever branch is taken.
TEST(EngineTabTest, ImgArrivingAfterTheFirstPaintIsDrawnOnTheNextFrame) {
    const std::string html =
        R"(<html><body><img src="https://late.test/a.png" width="2" height="2"></body></html>)";
    const auto result = paint_before_and_after_images_arrive(html, {"https://late.test/a.png"});

    EXPECT_EQ(result.draws_before_arrival, 0u) << "control: the first frame is painted before the image exists";
    EXPECT_TRUE(result.tick_asked_for_repaint);
    EXPECT_EQ(result.draws_after_arrival, 1u);
}
