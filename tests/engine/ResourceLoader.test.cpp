#include "engine/resources/ResourceLoader.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "core/platform_api/ResourceProviderFactory.h"
#include "engine/resources/NetworkErrorPage.h"
#include "engine/resources/ResourceRequestPlanner.h"
#include "engine/resources/ResourceSecurityPolicy.h"
#include "engine/resources/ResourceUrl.h"
#include "platform/decoders/CompositeImageDecoder.h"
#include "platform/net/StubNetwork.h"
#include "test_utils/TestFakes.h"

namespace {
using Hummingbird::NetworkError;
using Hummingbird::NetworkRequestOptions;
using Hummingbird::NetworkResponse;
using Hummingbird::Engine::resolve_resource_url;
using Hummingbird::Engine::ResourceLoader;
using Hummingbird::Engine::ResourceType;
using Hummingbird::Platform::CompositeImageDecoder;

class FakeResourceProvider final : public Hummingbird::IResourceProvider {
public:
    std::optional<std::string> load_text(std::string_view resource_id) override {
        queried.emplace_back(resource_id);
        auto it = text_.find(std::string(resource_id));
        if (it == text_.end()) return std::nullopt;
        return it->second;
    }

    std::optional<std::string> load_bytes(std::string_view resource_id) override {
        queried.emplace_back(resource_id);
        auto it = bytes_.find(std::string(resource_id));
        if (it == bytes_.end()) return std::nullopt;
        return it->second;
    }

    std::unordered_map<std::string, std::string> text_;
    std::unordered_map<std::string, std::string> bytes_;
    std::vector<std::string> queried;
};

class CapturingNetwork final : public Hummingbird::INetwork {
public:
    void get(const std::string& url, std::function<void(NetworkResponse)> callback,
             const NetworkRequestOptions& options = {}) override {
        requests.emplace_back(Request{url, "GET", {}, options});
        NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        response.body = body;
        response.status = status;
        response.error = error;
        response.headers = response_headers;
        if (callback) callback(std::move(response));
    }

    void post(const std::string& url, std::string_view body_data, std::function<void(NetworkResponse)> callback,
              const NetworkRequestOptions& options = {}) override {
        requests.emplace_back(Request{url, "POST", std::string(body_data), options});
        NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        response.body = body;
        response.status = status;
        response.error = error;
        response.headers = response_headers;
        if (callback) callback(std::move(response));
    }

    void shutdown() override {}

    struct Request {
        std::string url;
        std::string method;
        std::string body;
        NetworkRequestOptions options;
    };

    std::vector<Request> requests;
    std::string body;
    // A real server always sends a status; a double that sent none (0) would
    // be a response no transport produces (T-NET-SUBRESOURCE-HTTP-STATUS-1).
    long status = 200;
    Hummingbird::Core::HttpHeaders response_headers;
    NetworkError error = NetworkError::None;
};

class AnimatedImageDecoder final : public Hummingbird::IImageDecoder {
public:
    std::optional<Hummingbird::AnimatedImage> decode_animation(std::string_view bytes) override {
        if (bytes.empty()) {
            return std::nullopt;
        }
        Hummingbird::AnimatedImage animation;
        Hummingbird::ImageBitmap first{};
        first.width = 1;
        first.height = 1;
        first.stride = 4;
        first.format = Hummingbird::PixelFormat::BGRA32;
        first.pixels = {0, 0, 0, 255};
        Hummingbird::ImageBitmap second = first;
        second.pixels = {1, 0, 0, 255};
        animation.frames.push_back(first);
        animation.frames.push_back(second);
        animation.delays_ms = {100, 100};
        return animation;
    }

    std::optional<Hummingbird::ImageBitmap> decode(std::string_view) override { return std::nullopt; }
};
}  // namespace

TEST(ResourceTypeTableTest, EveryTypeHasAConsistentDescriptor) {
    // The descriptor table is what makes adding a resource type a one-entry
    // change (T-RESOURCE-TYPE-TABLE-1): the loader's request path and the
    // update processor's ready path both dispatch off it, so every enum value
    // must have a well-formed entry.
    using Hummingbird::Engine::kResourceTypeCount;
    using Hummingbird::Engine::ResourceRequestPlanning::request_options_for;

    for (size_t i = 0; i < kResourceTypeCount; ++i) {
        const auto type = static_cast<ResourceType>(i);
        const auto& options = request_options_for(type);
        EXPECT_EQ(options.type, type) << "table entry " << i << " maps to the wrong type";
        EXPECT_FALSE(options.type_label.empty()) << "table entry " << i << " needs a label";
        EXPECT_FALSE(options.attr_label.empty()) << "table entry " << i << " needs an attr label";
    }
}

TEST(ResourceLoaderTest, StylesheetAssetsMarkReadyWithoutNetwork) {
    auto provider = std::make_unique<FakeResourceProvider>();
    // A demo-site page naming a public bundled file: the one case the local
    // asset lookup still serves (T-SEC-LOCAL-ASSET-PROBE-1).
    provider->text_["assets/stub.css"] = "body { color: #111; }";

    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), std::move(provider), nullptr);

    const std::string base_url = "https://example.dev/page.html";
    loader.request_stylesheets({"assets/stub.css"}, base_url);

    auto resolved = resolve_resource_url(base_url, "assets/stub.css");
    auto view = loader.view(resolved.key, ResourceType::Stylesheet);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(view->body, "body { color: #111; }");
    EXPECT_TRUE(network_ptr->requests.empty());

    auto batch = loader.consume_pending_updates();
    EXPECT_EQ(batch.pending_count, 0u);
}

TEST(ResourceLoaderTest, AboutBookmarksServesBuiltInPageWithoutNetwork) {
    // 7.6.2: about:bookmarks is a built-in page rendered from the bookmark store,
    // served synchronously — no network request.
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);

    loader.navigate("about:bookmarks");
    (void)loader.consume_pending_updates();  // marks the synchronously-enqueued document ready

    auto view = loader.view("about:bookmarks", ResourceType::Document);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_NE(view->body.find("<h1>Bookmarks</h1>"), std::string::npos) << view->body;
    EXPECT_TRUE(network_ptr->requests.empty()) << "about:bookmarks must not hit the network";
}

TEST(ResourceLoaderTest, NeverProbesProviderForOriginRelativeUrls) {
    // The local asset provider must never be probed with page-controlled paths
    // that belong to the document's origin: root-relative ("/x"), protocol-
    // relative ("//host/x"), UNC ("\\host\x"), or absolute-URL links. Feeding
    // such a path to the filesystem is what caused the DDG UNC/SMB stall.
    auto provider = std::make_unique<FakeResourceProvider>();
    auto* provider_ptr = provider.get();

    ResourceLoader loader(std::make_unique<CapturingNetwork>(), std::make_unique<CapturingNetwork>(),
                          std::move(provider), nullptr);

    const std::string base_url = "https://example.dev/page.html";
    loader.request_stylesheets({"//evil.example/x.css", "/rooted.css", "https://evil.example/y.css"}, base_url);
    // Also exercise a base that does not parse as absolute, so a protocol-relative
    // link survives resolution unchanged (the exact UNC-shaped case).
    loader.request_stylesheets({"//evil.example/z.css"}, "");

    for (const auto& id : provider_ptr->queried) {
        ASSERT_FALSE(id.empty());
        EXPECT_NE(id.front(), '/') << "provider probed with origin path: " << id;
        EXPECT_NE(id.front(), '\\') << "provider probed with UNC path: " << id;
        EXPECT_EQ(id.find("://"), std::string::npos) << "provider probed with absolute URL: " << id;
    }
}

TEST(ResourceLoaderTest, CoalescesMultipleArrivalsIntoOneBatch) {
    // Several resources arriving before a tick must drain in a single
    // consume_pending_updates() with one aggregate ready flag, so the tab does
    // one restyle/relayout instead of one per resource (T-PERF-5).
    auto fallback = std::make_unique<CapturingNetwork>();
    fallback->body = "PNGDATA";

    ResourceLoader loader(nullptr, std::move(fallback), nullptr,
                          std::make_unique<Hummingbird::Test::InlineImageDecoder>());
    loader.allow_insecure_host("example.dev");

    const std::string base_url = "https://example.dev/index.html";
    loader.request_images({"/img/a.png", "/img/b.png", "/img/c.png"}, base_url);

    // All three network callbacks fired synchronously and enqueued; a single
    // consume drains them together.
    auto batch = loader.consume_pending_updates();
    EXPECT_EQ(batch.pending_count, 3u);
    EXPECT_TRUE(batch.is_ready(ResourceType::Image));

    // The queue is now empty: no second rebuild is triggered.
    auto empty = loader.consume_pending_updates();
    EXPECT_EQ(empty.pending_count, 0u);
    EXPECT_FALSE(empty.is_ready(ResourceType::Image));
}

TEST(ResourceLoaderTest, ImageUsesFallbackNetworkAndDecoder) {
    auto fallback = std::make_unique<CapturingNetwork>();
    auto* fallback_ptr = fallback.get();
    fallback_ptr->body = "PNGDATA";

    ResourceLoader loader(nullptr, std::move(fallback), nullptr,
                          std::make_unique<Hummingbird::Test::InlineImageDecoder>());
    loader.allow_insecure_host("example.dev");

    const std::string base_url = "https://example.dev/index.html";
    loader.request_images({"/img/logo.png"}, base_url);

    ASSERT_EQ(fallback_ptr->requests.size(), 1u);
    EXPECT_TRUE(fallback_ptr->requests[0].options.allow_insecure);

    auto batch = loader.consume_pending_updates();
    EXPECT_TRUE(batch.is_ready(ResourceType::Image));

    auto resolved = resolve_resource_url(base_url, "/img/logo.png");
    auto view = loader.view(resolved.key, ResourceType::Image);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(view->body, "PNGDATA");
    ASSERT_NE(view->image, nullptr);
    EXPECT_EQ(view->image->width, 2);
    EXPECT_EQ(view->image->height, 2);
}

TEST(ResourceLoaderTest, SvgImagesDecodeThroughCompositeDecoder) {
    auto fallback = std::make_unique<CapturingNetwork>();
    auto* fallback_ptr = fallback.get();
    fallback_ptr->body =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"12\">"
        "<rect width=\"24\" height=\"12\" fill=\"#000\"/>"
        "</svg>";

    ResourceLoader loader(nullptr, std::move(fallback), nullptr, std::make_unique<CompositeImageDecoder>());

    const std::string base_url = "https://example.dev/index.html";
    loader.request_images({"/img/logo.svg"}, base_url);

    auto batch = loader.consume_pending_updates();
    EXPECT_TRUE(batch.is_ready(ResourceType::Image));

    auto resolved = resolve_resource_url(base_url, "/img/logo.svg");
    auto view = loader.view(resolved.key, ResourceType::Image);
    ASSERT_TRUE(view.has_value());
    ASSERT_NE(view->image, nullptr);
    EXPECT_GT(view->image->width, 0);
    EXPECT_GT(view->image->height, 0);
}

TEST(ResourceLoaderTest, ScriptFetchMarksBatchScriptReady) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "var loaded = true;";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);

    // NOT example.dev: that is the built-in demo host, which every request path
    // routes to the fallback transport (the stub has no DNS behind it). This test
    // is about a script being fetched and marked ready, so it uses a neutral host
    // rather than silently depending on which transport serves the demo site.
    const std::string base_url = "https://example.test/index.html";
    loader.request_scripts({"js/app.js"}, base_url);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].url, "https://example.test/js/app.js");

    auto batch = loader.consume_pending_updates();
    EXPECT_TRUE(batch.is_ready(ResourceType::Script));

    auto view = loader.view("https://example.test/js/app.js", ResourceType::Script);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(view->body, "var loaded = true;");
}

TEST(ResourceLoaderTest, ScriptAssetsMarkReadyWithoutNetwork) {
    auto provider = std::make_unique<FakeResourceProvider>();
    provider->text_["assets/stub/pages/app.js"] = "var fromAsset = true;";

    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), std::move(provider), nullptr);

    const std::string base_url = "https://example.dev/page.html";
    loader.request_scripts({"assets/stub/pages/app.js"}, base_url);

    auto resolved = resolve_resource_url(base_url, "assets/stub/pages/app.js");
    auto view = loader.view(resolved.key, ResourceType::Script);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(view->body, "var fromAsset = true;");
    EXPECT_TRUE(network_ptr->requests.empty());
}

TEST(ResourceLoaderTest, DemoSubpagesRouteToFallbackNetworkDirectly) {
    // example.dev and all its subpages are the built-in demo site: they must go
    // straight to the stub network instead of failing a real DNS lookup first.
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    auto fallback = std::make_unique<CapturingNetwork>();
    auto* fallback_ptr = fallback.get();
    fallback_ptr->body = "<html><body>demo</body></html>";

    ResourceLoader loader(std::move(network), std::move(fallback), nullptr, nullptr);
    loader.navigate("https://example.dev/m7");

    EXPECT_TRUE(network_ptr->requests.empty());
    ASSERT_EQ(fallback_ptr->requests.size(), 1u);
    EXPECT_EQ(fallback_ptr->requests[0].url, "https://example.dev/m7");

    auto batch = loader.consume_pending_updates();
    EXPECT_TRUE(batch.is_ready(ResourceType::Document));
}

TEST(ResourceLoaderTest, NavigatePostUsesNetworkPostWithBodyAndContentType) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html><body>posted</body></html>";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    ResourceLoader::DocumentRequest request{};
    request.method = ResourceLoader::DocumentRequest::Method::Post;
    request.body = "q=duck%20duck%20go";
    request.content_type = "application/x-www-form-urlencoded";

    loader.navigate("https://acme.test/html/", request);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].method, "POST");
    EXPECT_EQ(network_ptr->requests[0].url, "https://acme.test/html/");
    EXPECT_EQ(network_ptr->requests[0].body, "q=duck%20duck%20go");
    EXPECT_EQ(network_ptr->requests[0].options.content_type, "application/x-www-form-urlencoded");

    auto batch = loader.consume_pending_updates();
    EXPECT_TRUE(batch.is_ready(ResourceType::Document));
    EXPECT_EQ(batch.document_url, "https://acme.test/html/");
}

// --- Referer header (T-NET-REFERRER-1) ---------------------------------------
// The policy itself is covered by Referrer.test.cpp; these prove the loader
// actually attaches it to real requests from the initiating document's URL.

TEST(ResourceLoaderTest, SameOriginFormPostCarriesFullReferer) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "ok";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    ResourceLoader::DocumentRequest request{};
    request.method = ResourceLoader::DocumentRequest::Method::Post;
    request.body = "text=hi";
    request.content_type = "application/x-www-form-urlencoded";
    request.initiator_url = "https://news.ycombinator.com/item?id=42";

    loader.navigate("https://news.ycombinator.com/comment", request);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Referer"),
              "https://news.ycombinator.com/item?id=42");
    // A form POST also carries Origin (initiating document's origin, no path) —
    // the header HN's write-endpoint CSRF check requires.
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Origin"),
              "https://news.ycombinator.com");
}

// --- browser identity (T-NET-IDENTITY-1) -------------------------------------

TEST(ResourceLoaderTest, DefaultIdentityIsHonestUserAgent) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "ok";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    loader.navigate("https://news.ycombinator.com/");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    const auto ua = network_ptr->requests[0].options.headers.get("User-Agent");
    EXPECT_NE(ua.find("Hummingbird"), std::string::npos);
    EXPECT_EQ(ua.find("Chrome/"), std::string::npos);
    // Sec-CH-UA rides the https request and names Hummingbird truthfully.
    EXPECT_NE(network_ptr->requests[0].options.headers.get("Sec-CH-UA").find("Hummingbird"), std::string::npos);
}

TEST(ResourceLoaderTest, CompatibilityModeSitePresentsChromeUserAgent) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "ok";

    auto identity = std::make_shared<Hummingbird::Core::IdentityPolicyStore>();
    identity->set_mode(*Hummingbird::Core::Origin::parse("https://news.ycombinator.com/"),
                       Hummingbird::Core::IdentityMode::Compatibility);
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr,
                          /*cookie_jar=*/nullptr, identity);

    loader.navigate("https://news.ycombinator.com/comment");
    ASSERT_EQ(network_ptr->requests.size(), 1u);
    const auto ua = network_ptr->requests[0].options.headers.get("User-Agent");
    EXPECT_NE(ua.find("Chrome/120"), std::string::npos);
    EXPECT_EQ(ua.find("Hummingbird"), std::string::npos) << "canonical UA carries no Hummingbird token";
    // A different origin still gets the honest default.
    loader.navigate("https://example.test/");
    ASSERT_EQ(network_ptr->requests.size(), 2u);
    EXPECT_NE(network_ptr->requests[1].options.headers.get("User-Agent").find("Hummingbird"), std::string::npos);
}

TEST(ResourceLoaderTest, GetNavigationSendsNoOriginHeader) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "ok";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    ResourceLoader::DocumentRequest request{};
    request.initiator_url = "https://example.test/from";  // a link click (GET)

    loader.navigate("https://example.test/to", request);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    // Origin is a non-GET header: a plain navigation must not carry it.
    EXPECT_TRUE(network_ptr->requests[0].options.headers.get("Origin").empty());
}

TEST(ResourceLoaderTest, CrossOriginNavigationSendsOriginOnlyReferer) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "ok";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    ResourceLoader::DocumentRequest request{};
    request.initiator_url = "https://example.test/secret/page";  // a link click to another site

    loader.navigate("https://other.test/landing", request);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Referer"), "https://example.test/");
}

TEST(ResourceLoaderTest, UserInitiatedNavigationSendsNoReferer) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "ok";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    // No initiator_url: address-bar / bookmark / history navigation.
    loader.navigate("https://example.test/");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_TRUE(network_ptr->requests[0].options.headers.get("Referer").empty());
}

TEST(ResourceLoaderTest, SubresourceCarriesDocumentReferer) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "body { color: red; }";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    loader.request_stylesheets({"/style.css"}, "https://example.test/page.html");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Referer"),
              "https://example.test/page.html");
}

// --- credentials embedded in URLs (T-URL-CREDENTIALS-1) ----------------------
// `https://user:pass@host/` loads, with the credentials removed before anything
// is sent: no Authorization header, nothing in the URL the transport is handed
// (libcurl turns userinfo into Basic auth), nothing in a Referer.

static bool mentions_secret(const CapturingNetwork::Request& request) {
    if (request.url.find("secret") != std::string::npos) return true;
    for (const auto& field : request.options.headers.fields()) {
        if (field.value.find("secret") != std::string::npos) return true;
    }
    return false;
}

TEST(ResourceLoaderTest, ANavigationToACredentialedUrlLoadsWithoutThem) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html>loaded</html>";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    loader.navigate("https://user:secret@example.test/page");
    auto batch = loader.consume_pending_updates();

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].url, "https://example.test/page");
    EXPECT_FALSE(mentions_secret(network_ptr->requests[0]));
    EXPECT_TRUE(network_ptr->requests[0].options.headers.get("Authorization").empty());

    ASSERT_TRUE(batch.is_ready(ResourceType::Document));
    // Where the tab says it landed: the address bar and history show this.
    EXPECT_EQ(batch.effective_url, "https://example.test/page");
    auto view = loader.view(batch.document_url, ResourceType::Document);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->body, "<html>loaded</html>");
}

TEST(ResourceLoaderTest, ACredentialedSubresourceNeverReachesTheNetworkWithThem) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "IMG";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    loader.request_images({"https://user:secret@cdn.test/a.png", "//secret@cdn.test/b.png"},
                          "https://example.test/page.html");

    ASSERT_EQ(network_ptr->requests.size(), 2u);
    EXPECT_EQ(network_ptr->requests[0].url, "https://cdn.test/a.png");
    EXPECT_EQ(network_ptr->requests[1].url, "https://cdn.test/b.png");
    for (const auto& request : network_ptr->requests) {
        EXPECT_FALSE(mentions_secret(request)) << request.url;
    }
}

TEST(ResourceLoaderTest, ARefererNeverCarriesCredentials) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "body { color: red; }";

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);
    loader.request_stylesheets({"/style.css"}, "https://user:secret@example.test/page.html");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].url, "https://example.test/style.css");
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Referer"), "https://example.test/page.html");
    EXPECT_FALSE(mentions_secret(network_ptr->requests[0]));
}

TEST(ResourceLoaderTest, StoresAnimatedImagesWhenDecoderProvidesFrames) {
    auto fallback = std::make_unique<CapturingNetwork>();
    auto* fallback_ptr = fallback.get();
    fallback_ptr->body = "ANIMDATA";

    ResourceLoader loader(nullptr, std::move(fallback), nullptr, std::make_unique<AnimatedImageDecoder>());
    const std::string base_url = "https://example.dev/index.html";
    loader.request_images({"/img/anim.gif"}, base_url);

    auto batch = loader.consume_pending_updates();
    EXPECT_TRUE(batch.is_ready(ResourceType::Image));

    auto resolved = resolve_resource_url(base_url, "/img/anim.gif");
    auto first = loader.view(resolved.key, ResourceType::Image);
    ASSERT_TRUE(first.has_value());
    ASSERT_NE(first->image, nullptr);
    EXPECT_EQ(first->image->pixels[0], 0);

    EXPECT_TRUE(loader.store().tick_animations(110));
    auto second = loader.view(resolved.key, ResourceType::Image);
    ASSERT_TRUE(second.has_value());
    ASSERT_NE(second->image, nullptr);
    EXPECT_EQ(second->image->pixels[0], 1);
}

// --- cookie wiring (8.1.1) ---------------------------------------------------
// The jar itself is covered by CookieJar.test.cpp; these prove it is actually
// attached to real requests, which is the half a jar-only test cannot show.

TEST(ResourceLoaderTest, ServerSetCookieComesBackOnTheNextRequest) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html><body>ok</body></html>";
    network_ptr->response_headers.add("Set-Cookie", "session=abc; Path=/");

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);

    loader.navigate("https://example.test/login");
    ASSERT_EQ(jar->size(), 1u);
    // The first request could not have carried it yet.
    EXPECT_TRUE(network_ptr->requests[0].options.headers.get("Cookie").empty());

    loader.navigate("https://example.test/account");
    ASSERT_EQ(network_ptr->requests.size(), 2u);
    EXPECT_EQ(network_ptr->requests[1].options.headers.get("Cookie"), "session=abc");
}

TEST(ResourceLoaderTest, CookiesAttachToSubresourceRequestsToo) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "body";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    jar->store_from_header("https://example.test/", "session=abc", Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    loader.request_stylesheets({"https://example.test/site.css"}, "https://example.test/");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Cookie"), "session=abc");
}

TEST(ResourceLoaderTest, CookiesAttachToFormPostsToo) {
    // The login POST is exactly the request the North Star depends on.
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html>ok</html>";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    jar->store_from_header("https://example.test/", "csrf=t0ken", Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    ResourceLoader::DocumentRequest request{};
    request.method = ResourceLoader::DocumentRequest::Method::Post;
    request.body = "user=me&pw=secret";
    request.content_type = "application/x-www-form-urlencoded";
    loader.navigate("https://example.test/login", request);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].method, "POST");
    EXPECT_EQ(network_ptr->requests[0].body, "user=me&pw=secret");
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Cookie"), "csrf=t0ken");
}

TEST(ResourceLoaderTest, CookiesAreNotSentToADifferentSite) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "body";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    jar->store_from_header("https://example.test/", "session=abc", Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    loader.request_stylesheets({"https://cdn.other-site.test/x.css"}, "https://example.test/");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_TRUE(network_ptr->requests[0].options.headers.get("Cookie").empty());
}

TEST(ResourceLoaderTest, WithoutAJarNoCookieHeaderIsEverAdded) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "body";
    network_ptr->response_headers.add("Set-Cookie", "session=abc");

    // Null jar: cookies disabled, and a Set-Cookie response must not crash.
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, nullptr);
    loader.navigate("https://example.test/login");
    loader.navigate("https://example.test/account");

    ASSERT_EQ(network_ptr->requests.size(), 2u);
    EXPECT_TRUE(network_ptr->requests[1].options.headers.get("Cookie").empty());
}

// The composition the GUI demo actually exercises: the real StubNetwork route,
// the real jar, and the real loader. The tests above use fakes on one side or
// the other; this one has none, so it is what proves example.dev/cookies works.
TEST(ResourceLoaderTest, CookieDemoCounterAdvancesAcrossRealNavigations) {
    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    ResourceLoader loader(std::make_unique<CapturingNetwork>(), std::make_unique<Hummingbird::Platform::StubNetwork>(),
                          nullptr, nullptr, jar);

    // StubNetwork answers on a worker thread, so wait for the document to land.
    const auto navigate_and_read = [&](const char* url) {
        loader.navigate(url);
        for (int attempt = 0; attempt < 200; ++attempt) {
            auto batch = loader.consume_pending_updates();
            if (batch.is_ready(ResourceType::Document)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        auto view = loader.view(url, ResourceType::Document);
        return view ? std::string(view->body) : std::string{};
    };

    const std::string first = navigate_and_read("https://example.dev/cookies");
    EXPECT_NE(first.find("count\">1<"), std::string::npos) << first;
    // The jar took the counter off the response...
    EXPECT_FALSE(jar->cookie_header_for("https://example.dev/cookies", Hummingbird::Core::CookieClock::now()).empty());

    const std::string second = navigate_and_read("https://example.dev/cookies");
    // ...and sent it back, so the stub could count a second visit.
    EXPECT_NE(second.find("count\">2<"), std::string::npos) << second;
    EXPECT_NE(second.find("hb_visits=1"), std::string::npos) << "the echoed Cookie header should show what was sent";
}

// 8.1.2 at the wiring level: the jar knows the rule, but only ResourceLoader
// knows who initiated a request, so this is where SameSite actually bites.
TEST(ResourceLoaderTest, LaxCookiesAreWithheldFromCrossSiteSubresources) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "body";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    // Lax by default.
    jar->store_from_header("https://tracker.test/", "session=abc", Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    // A page on example.test pulling a stylesheet from tracker.test: the cookie
    // domain-matches the request, but the initiator makes it cross-site.
    loader.request_stylesheets({"https://tracker.test/t.css"}, "https://example.test/page");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_TRUE(network_ptr->requests[0].options.headers.get("Cookie").empty());
}

TEST(ResourceLoaderTest, SameSiteSubresourcesStillCarryCookies) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "body";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    jar->store_from_header("https://example.test/", "session=abc", Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    loader.request_stylesheets({"https://example.test/site.css"}, "https://example.test/page");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Cookie"), "session=abc");
}

TEST(ResourceLoaderTest, StrictCookiesStillRideTopLevelNavigation) {
    // The address-bar case: no initiating document, so nothing is cross-site and
    // the session survives a reload. This is the North Star's path.
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html></html>";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    jar->store_from_header("https://example.test/", "s=1; SameSite=Strict", Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    loader.navigate("https://example.test/account");

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Cookie"), "s=1");
}

// --- navigation initiator / CSRF (T-COOKIE-NAV-INITIATOR-1) -------------------
// SameSite's whole purpose is refusing to authenticate a request another site
// caused. That only works if the loader is told who caused it.

TEST(ResourceLoaderTest, CrossSiteFormPostDoesNotCarryLaxCookies) {
    // The classic CSRF vector: attacker.test auto-submits a form POSTing to
    // example.test. The session cookie must NOT ride along.
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html></html>";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    jar->store_from_header("https://example.test/", "session=abc", Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    ResourceLoader::DocumentRequest request{};
    request.method = ResourceLoader::DocumentRequest::Method::Post;
    request.body = "amount=1000&to=attacker";
    request.initiator_host = "attacker.test";
    loader.navigate("https://example.test/transfer", request);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_TRUE(network_ptr->requests[0].options.headers.get("Cookie").empty())
        << "a cross-site POST must not be authenticated";
}

TEST(ResourceLoaderTest, SameSiteFormPostStillCarriesCookies) {
    // The legitimate case the rule must not break: the site's own login form.
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html></html>";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    jar->store_from_header("https://example.test/", "session=abc", Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    ResourceLoader::DocumentRequest request{};
    request.method = ResourceLoader::DocumentRequest::Method::Post;
    request.body = "user=me";
    request.initiator_host = "example.test";
    loader.navigate("https://example.test/login", request);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Cookie"), "session=abc");
}

TEST(ResourceLoaderTest, CrossSiteLinkClickCarriesLaxButNotStrict) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html></html>";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    const auto when = Hummingbird::Core::CookieClock::now();
    jar->store_from_header("https://example.test/", "lax=1", when);
    jar->store_from_header("https://example.test/", "strict=2; SameSite=Strict", when);

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    ResourceLoader::DocumentRequest request{};
    request.initiator_host = "other-site.test";  // a cross-site link click
    loader.navigate("https://example.test/article", request);

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Cookie"), "lax=1");
}

TEST(ResourceLoaderTest, UserInitiatedNavigationCarriesEverything) {
    // Address bar / bookmark / history: no initiating document, nothing is
    // cross-site, so even Strict rides along. This is the North Star's path.
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    network_ptr->body = "<html></html>";

    auto jar = std::make_shared<Hummingbird::Core::CookieJar>();
    jar->store_from_header("https://example.test/", "strict=2; SameSite=Strict",
                           Hummingbird::Core::CookieClock::now());

    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr, jar);
    loader.navigate("https://example.test/account");  // no initiator set

    ASSERT_EQ(network_ptr->requests.size(), 1u);
    EXPECT_EQ(network_ptr->requests[0].options.headers.get("Cookie"), "strict=2");
}

// --- network error pages (8.3.2) ---------------------------------------------

TEST(NetworkErrorPageTest, NamesTheUrlAndOffersRetry) {
    auto page = Hummingbird::Engine::NetworkErrorPage::build("https://offline.invalid/x",
                                                             Hummingbird::NetworkError::CurlError);
    EXPECT_NE(page.find("offline.invalid/x"), std::string::npos);
    EXPECT_NE(page.find("href=\"https://offline.invalid/x\""), std::string::npos) << "retry link back to the url";
    EXPECT_NE(page.find("Try again"), std::string::npos);
}

TEST(NetworkErrorPageTest, EscapesTheUrlSoItCannotInjectMarkup) {
    auto page = Hummingbird::Engine::NetworkErrorPage::build("https://x/\"><script>evil()</script>",
                                                             Hummingbird::NetworkError::CurlError);
    EXPECT_EQ(page.find("<script>evil"), std::string::npos) << "the url must be escaped";
}

// The TLS-failure page is the same kind of document -- it renders as the failed
// URL -- but built elsewhere, and it pasted the URL in raw. A link to any https
// host with a bad certificate could then run script in that host's origin.
TEST(NetworkErrorPageTest, TheTlsFailurePageEscapesTheUrlToo) {
    auto page = Hummingbird::Engine::ResourceSecurityPolicy::build_tls_error_body(
        "https://self-signed.intranet.test/?<script>evil()</script>");
    EXPECT_EQ(page.find("<script>evil"), std::string::npos) << "the url must be escaped";
    EXPECT_NE(page.find("self-signed.intranet.test/?&lt;script&gt;"), std::string::npos)
        << "the url is still shown, escaped";
}

TEST(NetworkErrorPageTest, DistinguishesRedirectFailuresFromUnreachable) {
    auto loop = Hummingbird::Engine::NetworkErrorPage::build("https://x/", Hummingbird::NetworkError::TooManyRedirects);
    auto down = Hummingbird::Engine::NetworkErrorPage::build("https://x/", Hummingbird::NetworkError::CurlError);
    EXPECT_NE(loop.find("redirect"), std::string::npos);
    EXPECT_NE(down.find("offline"), std::string::npos);
    EXPECT_NE(loop, down);
}

TEST(ResourceLoaderTest, UnreachableDocumentRendersTheErrorPage) {
    // The real backend reaches nothing (empty body) and there is no stub to serve
    // a demo page: this is a genuine failure, so the navigation must land on the
    // internal error page rather than a blank document.
    auto network = std::make_unique<CapturingNetwork>();  // default body is empty
    ResourceLoader loader(std::move(network), /*fallback=*/nullptr, nullptr, nullptr);

    loader.navigate("https://offline.invalid/");
    auto batch = loader.consume_pending_updates();
    ASSERT_TRUE(batch.is_ready(ResourceType::Document));
    EXPECT_EQ(batch.document_error, Hummingbird::NetworkError::CurlError);

    auto view = loader.view("https://offline.invalid/", ResourceType::Document);
    ASSERT_TRUE(view.has_value());
    EXPECT_NE(std::string(view->body).find("Try again"), std::string::npos);
    EXPECT_NE(std::string(view->body).find("offline.invalid"), std::string::npos);
}

// T-NET-DATA-URL-1. The acceptance criterion is negative and can only be
// checked from the transport side: a `data:` URL must be decoded in the loader
// and NEVER reach INetwork. It used to fall through to curl, which failed it as
// a network error, so every inline SVG cost a request and rendered nothing.
TEST(ResourceLoaderTest, DataUrlImagesAreDecodedWithoutTouchingTheNetwork) {
    auto provider = std::make_unique<FakeResourceProvider>();
    auto* provider_ptr = provider.get();
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();

    // A decoder is required: images take the decode path, so "Ready" here means
    // the bytes came out of the URL AND survived to a bitmap.
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), std::move(provider),
                          std::make_unique<Hummingbird::Test::InlineImageDecoder>());

    // The shape from the live log: percent-encoded SVG with a charset parameter.
    const std::string svg_url =
        "data:image/svg+xml;charset=utf-8,%3Csvg xmlns='http://www.w3.org/2000/svg'%3E%3C/svg%3E";
    const std::string base64_url = "data:text/plain;base64,SGVsbG8=";
    loader.request_images({svg_url, base64_url}, "https://example.dev/page.html");
    (void)loader.consume_pending_updates();

    EXPECT_TRUE(network_ptr->requests.empty()) << "a data: URL must never reach the transport";
    // Nor the asset provider: a data URL is not a bundled file, and probing the
    // filesystem with page-controlled bytes is the T-SEC-URL-1 hazard.
    for (const auto& queried : provider_ptr->queried) {
        EXPECT_EQ(queried.rfind("data:", 0), std::string::npos) << "probed the provider with " << queried;
    }

    auto svg = loader.view(svg_url, ResourceType::Image);
    ASSERT_TRUE(svg.has_value());
    EXPECT_EQ(svg->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(svg->body, "<svg xmlns='http://www.w3.org/2000/svg'></svg>");
    EXPECT_NE(svg->image, nullptr) << "the decoded bytes must reach the decoder";

    auto text = loader.view(base64_url, ResourceType::Image);
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(text->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(text->body, "Hello");
}

// The seam is shared, so stylesheets and fonts get the same treatment for free.
// Worth pinning: a data-URL stylesheet reaching the network would fail the whole
// page's styling, not one icon.
TEST(ResourceLoaderTest, DataUrlStylesheetsAreDecodedWithoutTouchingTheNetwork) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr, nullptr);

    const std::string css_url = "data:text/css,body%20%7B%20color%3A%20red%3B%20%7D";
    loader.request_stylesheets({css_url}, "https://example.dev/page.html");
    (void)loader.consume_pending_updates();

    EXPECT_TRUE(network_ptr->requests.empty());
    auto view = loader.view(css_url, ResourceType::Stylesheet);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Ready);
    EXPECT_EQ(view->body, "body { color: red; }");
}

// A malformed data URL must fail as a resource, not as a network error, and
// still must not be retried over the wire.
TEST(ResourceLoaderTest, MalformedDataUrlFailsLocallyRatherThanOnTheNetwork) {
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr,
                          std::make_unique<Hummingbird::Test::InlineImageDecoder>());

    const std::string broken = "data:image/png;base64";  // no comma: no payload boundary
    loader.request_images({broken}, "https://example.dev/page.html");
    (void)loader.consume_pending_updates();

    EXPECT_TRUE(network_ptr->requests.empty());
    auto view = loader.view(broken, ResourceType::Image);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->state, Hummingbird::Engine::ResourceState::Failed);
}

// --- T-SEC-LOCAL-ASSET-PROBE-1 ----------------------------------------------
//
// Every relative subresource of every page used to be looked up in the local
// asset tree first, and the asset path resolver walks up from the working
// directory and accepts absolute paths. So a remote page's
// `<img src="assets/config/cookies.tsv">`, `<img src="Pictures/x.png">` or
// `<img src="C:/Users/me/x.png">` read the user's disk, and onload/onerror told
// the page whether the file existed. Two guards now stand in front of the
// lookup (ResourceRequestPlanner.h): the DOCUMENT must be a demo-site page, and
// the REFERENCE must name a public bundled file. Each test below fails with
// one of the two removed.

namespace {

using Hummingbird::Engine::ResourceState;
namespace Planning = Hummingbird::Engine::ResourceRequestPlanning;

// Answers EVERY id with bytes, the way a disk that holds the file would. A
// provider that only knew the expected names would hide a probe of an
// unexpected one, which is exactly the probe these tests are about.
class LocalDiskSpy final : public Hummingbird::IResourceProvider {
public:
    std::optional<std::string> load_text(std::string_view resource_id) override {
        queried.emplace_back(resource_id);
        return "LOCAL:" + std::string(resource_id);
    }
    std::optional<std::string> load_bytes(std::string_view resource_id) override {
        queried.emplace_back(resource_id);
        return "LOCAL:" + std::string(resource_id);
    }
    std::vector<std::string> queried;
};

// The attacker shapes: the two from the story, a public bundled file (which a
// remote page must not get either), traversal, absolute Windows paths in both
// separators, file: URLs, UNC, percent-encoded separators and dots, and mixed
// separators.
const std::vector<std::string>& attacker_references() {
    static const std::vector<std::string> refs = {
        "assets/config/cookies.tsv",
        "Pictures/x.png",
        "assets/icons/hummingbird-256.png",
        "../../.ssh/id_rsa",
        "..\\..\\.ssh\\id_rsa",
        "assets/icons/../config/cookies.tsv",
        "assets/icons/../../../Pictures/x.png",
        "assets/icons/./../config/cookies.tsv",
        "C:/Users/me/Pictures/x.png",
        "C:\\Users\\me\\Pictures\\x.png",
        "c:assets/icons/hummingbird-256.png",
        "file:///C:/Users/me/Pictures/x.png",
        "file://localhost/C:/Windows/win.ini",
        "file:assets/config/cookies.tsv",
        "\\\\attacker.test\\share\\x.png",
        "assets\\config\\cookies.tsv",
        "assets/icons\\..\\config\\cookies.tsv",
        "assets%2Fconfig%2Fcookies.tsv",
        "assets/icons/%2e%2e/config/cookies.tsv",
        "assets/icons/..%2Fconfig%2Fcookies.tsv",
        "assets/icons/%2E%2E%5Cconfig%5Ccookies.tsv",
        "assets/icons//hummingbird-256.png",
        "assets/icons/.hidden",
        "assets/icons/hummingbird-256.png?x=1",
        "assets/icons/hummingbird-256.png#frag",
        "assets/icons/hummingbird 256.png",
        "assets/extensions/demo/manifest.json",
        "assets/ua.css",
        "assets/icons/",
    };
    return refs;
}

// Requests |refs| as every subresource type the loader serves, so both the
// text and the binary lookup are covered.
void request_as_every_type(ResourceLoader& loader, const std::vector<std::string>& refs, const std::string& base) {
    loader.request_stylesheets(refs, base);
    loader.request_images(refs, base);
    loader.request_scripts(refs, base);
    loader.request_fonts(refs, base);
}

std::string joined(const std::vector<std::string>& ids) {
    std::string out;
    for (const auto& id : ids) out += "\n  " + id;
    return out;
}

}  // namespace

TEST(LocalAssetProbeTest, ARemotePageNeverReadsLocalFilesWhateverTheReferenceLooksLike) {
    auto disk = std::make_unique<LocalDiskSpy>();
    auto* disk_ptr = disk.get();
    auto network = std::make_unique<CapturingNetwork>();
    auto* network_ptr = network.get();
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), std::move(disk),
                          std::make_unique<Hummingbird::Test::InlineImageDecoder>());

    const std::string page = "https://attacker.test/blog/post.html";
    request_as_every_type(loader, attacker_references(), page);
    (void)loader.consume_pending_updates();

    EXPECT_TRUE(disk_ptr->queried.empty()) << "a remote page read local files:" << joined(disk_ptr->queried);

    // The story's two references go where any browser sends them: to the page's
    // own origin.
    bool asked_origin_for_cookies = false;
    bool asked_origin_for_pictures = false;
    for (const auto& request : network_ptr->requests) {
        asked_origin_for_cookies |= request.url == "https://attacker.test/blog/assets/config/cookies.tsv";
        asked_origin_for_pictures |= request.url == "https://attacker.test/blog/Pictures/x.png";
    }
    EXPECT_TRUE(asked_origin_for_cookies);
    EXPECT_TRUE(asked_origin_for_pictures);

    for (const auto& ref : attacker_references()) {
        const auto key = resolve_resource_url(page, ref).key;
        for (auto type : {ResourceType::Stylesheet, ResourceType::Image, ResourceType::Script, ResourceType::Font}) {
            auto view = loader.view(key, type);
            if (!view) continue;
            EXPECT_EQ(std::string(view->body).rfind("LOCAL:", 0), std::string::npos)
                << ref << " was answered with local bytes";
        }
    }

    // And each shape on its own, since the shared loader above dedupes the
    // shapes that resolve to the same URL before the guard sees them.
    for (const auto& ref : attacker_references()) {
        auto own_disk = std::make_unique<LocalDiskSpy>();
        auto* own_disk_ptr = own_disk.get();
        ResourceLoader own(std::make_unique<CapturingNetwork>(), std::make_unique<CapturingNetwork>(),
                           std::move(own_disk), std::make_unique<Hummingbird::Test::InlineImageDecoder>());
        request_as_every_type(own, {ref}, page);
        EXPECT_TRUE(own_disk_ptr->queried.empty()) << "a remote page read " << ref;
    }
}

TEST(LocalAssetProbeTest, ADemoPageReadsOnlyPublicBundledFiles) {
    // Every attacker shape except the one legitimate public file, which the
    // second half checks is still served. One loader per reference: several
    // shapes resolve to the same URL (`assets/icons/../config/x` and
    // `assets/config/x`), and a shared loader would dedupe them before the
    // guard ever saw the second one.
    std::vector<std::string> refused;
    for (const auto& ref : attacker_references()) {
        if (ref != "assets/icons/hummingbird-256.png") refused.push_back(ref);
    }
    refused.push_back("/assets/icons/hummingbird-256.png");  // origin-relative: the stub's, not the disk's
    for (const auto& ref : refused) {
        auto disk = std::make_unique<LocalDiskSpy>();
        auto* disk_ptr = disk.get();
        ResourceLoader loader(std::make_unique<CapturingNetwork>(), std::make_unique<CapturingNetwork>(),
                              std::move(disk), std::make_unique<Hummingbird::Test::InlineImageDecoder>());
        request_as_every_type(loader, {ref}, "https://example.dev/m10");
        EXPECT_TRUE(disk_ptr->queried.empty()) << "a demo page read the non-public path " << ref;
        EXPECT_FALSE(Hummingbird::Core::is_public_asset_reference(ref)) << ref;
    }

    // What the demo pages really reference (assets/stub/pages/*.html) still
    // loads from the bundle, without a network round trip.
    const std::vector<std::string> served = {"assets/icons/hummingbird-256.png",
                                             "assets/logos/hummingbird.svg",
                                             "assets/icons/page_security/secure.png",
                                             "assets/stub/pages/m7.js",
                                             "assets/stub.css",
                                             "assets/fonts/RobotoMono-Regular.ttf"};
    auto served_network = std::make_unique<CapturingNetwork>();
    auto* served_network_ptr = served_network.get();
    ResourceLoader served_loader(std::make_unique<CapturingNetwork>(), std::move(served_network),
                                 std::make_unique<LocalDiskSpy>(),
                                 std::make_unique<Hummingbird::Test::InlineImageDecoder>());
    served_loader.request_images(served, "https://example.dev/m10");
    (void)served_loader.consume_pending_updates();
    EXPECT_TRUE(served_network_ptr->requests.empty()) << "a bundled file went to the stub network";
    for (const auto& ref : served) {
        auto view = served_loader.view(resolve_resource_url("https://example.dev/m10", ref).key, ResourceType::Image);
        ASSERT_TRUE(view.has_value()) << ref;
        EXPECT_EQ(view->state, ResourceState::Ready) << ref;
        EXPECT_EQ(view->body, "LOCAL:" + ref);
    }
}

TEST(LocalAssetProbeTest, PagesThatOnlyLookInternalAreNotInternal) {
    const std::vector<std::string> lookalikes = {
        "https://example.dev.evil.test/page.html",
        "https://example.devil.test/page.html",
        "https://example.dev@evil.test/page.html",
        "https://example.dev:secret@evil.test/page.html",
        "https://evil.test/example.dev/page.html",
        "https://evil.test/?next=https://example.dev/",
        "https://evil.test#https://example.dev/",
        "https://EXAMPLE.DEV/page.html",  // routed to the real network, so not ours
        "https://example.dev:8443/page.html",
        "https://example.dev#frag",
        "https://ads.example.net/index.html",  // the demo's THIRD-PARTY origin
        "ftp://example.dev/page.html",
        "example.dev/page.html",
        "//example.dev/page.html",
        "about:bookmarks",
        "about:blank",
        "file:///C:/Users/me/page.html",
        "",
    };
    for (const auto& page : lookalikes) {
        auto disk = std::make_unique<LocalDiskSpy>();
        auto* disk_ptr = disk.get();
        ResourceLoader loader(std::make_unique<CapturingNetwork>(), std::make_unique<CapturingNetwork>(),
                              std::move(disk), std::make_unique<Hummingbird::Test::InlineImageDecoder>());
        request_as_every_type(loader, {"assets/icons/hummingbird-256.png", "assets/stub.css"}, page);
        EXPECT_TRUE(disk_ptr->queried.empty()) << "'" << page << "' was treated as internal";
        EXPECT_FALSE(Planning::may_read_local_assets(page)) << page;
    }

    for (std::string_view page :
         {"https://example.dev", "http://example.dev", "https://example.dev/", "https://example.dev/m10",
          "https://example.dev/m9/detail/42?x=1", "https://example.dev?q=1"}) {
        EXPECT_TRUE(Planning::may_read_local_assets(page)) << page;
    }
}

// The same ids through the REAL provider and the real files under assets/,
// so "nothing was read" is about the disk and not about a fake: the remote
// page gets nothing, and the demo page (the positive control that proves this
// test can see a read at all) gets the PNG.
TEST(LocalAssetProbeTest, TheRealProviderGivesARemotePageNothing) {
    const std::filesystem::path icon = std::filesystem::absolute("assets/icons/hummingbird-256.png");
    ASSERT_TRUE(std::filesystem::exists(icon)) << "run the suite from the repo root";
    const std::string absolute = icon.generic_string();
    const std::string native = icon.string();

    ResourceLoader loader(std::make_unique<CapturingNetwork>(), std::make_unique<CapturingNetwork>(),
                          Hummingbird::create_resource_provider(),
                          std::make_unique<Hummingbird::Test::InlineImageDecoder>());

    const std::string remote = "https://attacker.test/page.html";
    const std::vector<std::string> refs = {"assets/icons/hummingbird-256.png", absolute, native, "file:///" + absolute};
    loader.request_images(refs, remote);
    loader.request_images({"assets/icons/hummingbird-256.png"}, "https://example.dev/m10");
    (void)loader.consume_pending_updates();

    for (const auto& ref : refs) {
        auto view = loader.view(resolve_resource_url(remote, ref).key, ResourceType::Image);
        if (!view) continue;
        EXPECT_NE(view->state, ResourceState::Ready) << ref << " loaded on a remote page";
        EXPECT_TRUE(view->body.empty()) << ref << " delivered " << view->body.size() << " bytes";
    }

    auto demo = loader.view("https://example.dev/assets/icons/hummingbird-256.png", ResourceType::Image);
    ASSERT_TRUE(demo.has_value());
    EXPECT_EQ(demo->state, ResourceState::Ready) << "the demo site lost its bundled icon";
    EXPECT_GT(demo->body.size(), 1000u);
}

// --- T-NET-SUBRESOURCE-HTTP-STATUS-1 ----------------------------------------
//
// A subresource used to be Ready whenever its body was non-empty, so a 404's
// HTML error page was stored as the stylesheet, run as the script and cached
// as the font. Checked in Chrome (2026-11-15, a server answering 404 WITH a
// valid body): the stylesheet is not applied, the script does not run, the
// font is not used, and the image IS painted. These tests pin that split.

namespace {

struct StatusCase {
    long status;
    NetworkError error;
    const char* body;
};

// Requests one subresource of |type| from a server answering |answer|, and
// returns the resulting store state (and body, through |body_out|).
Hummingbird::Engine::ResourceState load_one(ResourceType type, const StatusCase& answer, std::string* body_out) {
    auto network = std::make_unique<CapturingNetwork>();
    network->status = answer.status;
    network->error = answer.error;
    network->body = answer.body;
    ResourceLoader loader(std::move(network), std::make_unique<CapturingNetwork>(), nullptr,
                          std::make_unique<Hummingbird::Test::InlineImageDecoder>());
    const std::string page = "https://site.test/page.html";
    const std::string url = "https://site.test/sub/resource";
    switch (type) {
        case ResourceType::Stylesheet:
            loader.request_stylesheets({url}, page);
            break;
        case ResourceType::Script:
            loader.request_scripts({url}, page);
            break;
        case ResourceType::Font:
            loader.request_fonts({url}, page);
            break;
        case ResourceType::Image:
            loader.request_images({url}, page);
            break;
        default:
            ADD_FAILURE() << "not a subresource type";
            return Hummingbird::Engine::ResourceState::Failed;
    }
    (void)loader.consume_pending_updates();
    auto view = loader.view(url, type);
    if (!view) {
        ADD_FAILURE() << "no store entry";
        return Hummingbird::Engine::ResourceState::Failed;
    }
    if (body_out) *body_out = std::string(view->body);
    return view->state;
}

const char* type_name(ResourceType type) {
    return Hummingbird::Engine::ResourceRequestPlanning::request_options_for(type).type_label.data();
}

}  // namespace

TEST(SubresourceStatusTest, AnErrorStatusIsAFailedLoadForStylesheetsScriptsAndFonts) {
    const char* error_page = "<html><body><h1>404 Not Found</h1></body></html>";
    const std::vector<StatusCase> failures = {
        {404, NetworkError::None, error_page},
        {500, NetworkError::None, error_page},
        {403, NetworkError::None, "body { color: red }"},
        {410, NetworkError::None, "alert(1)"},
        // A redirect the policy did not follow (no Location) is the final
        // answer, and it is not the resource.
        {301, NetworkError::None, "moved"},
        // 1xx never reaches here from a real server; it is still not "ok".
        {199, NetworkError::None, "x"},
        {300, NetworkError::None, "x"},
        // No HTTP response at all.
        {0, NetworkError::None, "bytes from nowhere"},
        // A transfer that broke off: the bytes are a prefix, not the resource.
        {200, NetworkError::Timeout, "body { col"},
        {200, NetworkError::CurlError, "partial"},
    };
    for (auto type : {ResourceType::Stylesheet, ResourceType::Script, ResourceType::Font}) {
        for (const auto& answer : failures) {
            std::string body;
            EXPECT_EQ(load_one(type, answer, &body), Hummingbird::Engine::ResourceState::Failed)
                << type_name(type) << " answered " << answer.status;
            EXPECT_TRUE(body.empty()) << type_name(type) << " kept the " << answer.status << " body: " << body;
        }
        // The control: every 2xx is a load.
        for (long ok : {200L, 203L, 206L, 299L}) {
            std::string body;
            EXPECT_EQ(load_one(type, {ok, NetworkError::None, "real bytes"}, &body),
                      Hummingbird::Engine::ResourceState::Ready)
                << type_name(type) << " answered " << ok;
            EXPECT_EQ(body, "real bytes");
        }
    }
}

TEST(SubresourceStatusTest, AnImageServedWithAnErrorStatusStillPaintsLikeInBrowsers) {
    // Chrome paints a valid PNG served with 404 (and HTML's image fetch never
    // looks at the status), so the decoder decides, not the status. A 404 HTML
    // page simply fails to decode, as it does in Chrome.
    for (long status : {200L, 404L, 500L}) {
        std::string body;
        EXPECT_EQ(load_one(ResourceType::Image, {status, NetworkError::None, "PNGDATA"}, &body),
                  Hummingbird::Engine::ResourceState::Ready)
            << "image answered " << status;
    }
    // ...but not something that is not an HTTP response, nor a broken transfer.
    EXPECT_EQ(load_one(ResourceType::Image, {0, NetworkError::None, "PNGDATA"}, nullptr),
              Hummingbird::Engine::ResourceState::Failed);
    EXPECT_EQ(load_one(ResourceType::Image, {200, NetworkError::Timeout, "PNG"}, nullptr),
              Hummingbird::Engine::ResourceState::Failed);
}

TEST(SubresourceStatusTest, OnlyImagesAcceptAnErrorStatus) {
    using Hummingbird::Engine::kResourceTypeCount;
    using Hummingbird::Engine::ResourceRequestPlanning::request_options_for;
    for (size_t i = 0; i < kResourceTypeCount; ++i) {
        const auto type = static_cast<ResourceType>(i);
        EXPECT_EQ(request_options_for(type).accepts_error_status, type == ResourceType::Image) << type_name(type);
    }
}

// Through the stub, which is a real transport: a demo page's missing bundled
// file and an unknown demo path are 404s now, so neither becomes a stylesheet.
TEST(SubresourceStatusTest, TheStubsMissingFilesAreFailedLoads) {
    ResourceLoader loader(nullptr, std::make_unique<Hummingbird::Platform::StubNetwork>(), nullptr, nullptr);
    const std::string page = "https://example.dev/m10";
    loader.request_stylesheets({"https://example.dev/assets/stub/no-such.css", "https://example.dev/no-such-page.css"},
                               page);
    for (int i = 0; i < 200; ++i) {
        (void)loader.consume_pending_updates();
        auto a = loader.view("https://example.dev/assets/stub/no-such.css", ResourceType::Stylesheet);
        auto b = loader.view("https://example.dev/no-such-page.css", ResourceType::Stylesheet);
        if (a && b && a->state == Hummingbird::Engine::ResourceState::Failed &&
            b->state == Hummingbird::Engine::ResourceState::Failed) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    auto a = loader.view("https://example.dev/assets/stub/no-such.css", ResourceType::Stylesheet);
    auto b = loader.view("https://example.dev/no-such-page.css", ResourceType::Stylesheet);
    ASSERT_TRUE(a && b);
    EXPECT_EQ(a->state, Hummingbird::Engine::ResourceState::Failed) << a->body;
    EXPECT_EQ(b->state, Hummingbird::Engine::ResourceState::Failed) << b->body;
}
