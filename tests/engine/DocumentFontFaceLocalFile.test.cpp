// T-SEC-FONT-FACE-LOCAL-FILE-1 (part of the T-SEC-LOCAL-ASSET-PROBE-1 release
// stop): a remote page's @font-face src must never be opened from the local
// disk. Before the fix, every src without `://` was registered as a bundled
// asset path and opened at paint through resolve_asset_path_string, so
// `src: url("C:/Windows/Fonts/comic.ttf")` painted in Comic Sans and
// `url("assets/fonts/RobotoMono-Regular.ttf")` in Roboto Mono on any website
// (seen live by Hermes, S029#1). Chrome falls back for both.
//
// "Reads no local file" is asserted on what the engine would open: the
// registry entry (which becomes ComputedStyle::font_src and is opened at
// paint) must be empty, and anything handed to the loader must be an http(s)
// or data URL, never a path.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/utils/AssetPath.h"
#include "core/utils/DataUrl.h"
#include "core/utils/PathEncoding.h"
#include "core/utils/Url.h"
#include "engine/document/DocumentModel.h"
#include "engine/document/DocumentResources.h"
#include "engine/resources/ResourceStore.h"
#include "layout/flow/TextStyleUtils.h"
#include "platform/graphics/Blend2DFontCache.h"
#include "style/compute/Stylesheet.h"
#include "test_utils/NonAsciiNames.h"
#include "test_utils/ScopedEnv.h"

using Hummingbird::Engine::DocumentModel;
using Hummingbird::Engine::DocumentResources;
using Hummingbird::Engine::ResourceStore;
using Hummingbird::Engine::ResourceType;

namespace {

constexpr std::string_view kRemotePage = "http://127.0.0.1:8000/page.html";
constexpr std::string_view kDemoPage = "https://example.dev/m6";

Hummingbird::Css::FontFaceRule face(std::string family, std::string src) {
    Hummingbird::Css::FontFaceRule rule;
    rule.family = std::move(family);
    rule.sources.push_back({std::move(src), "truetype"});
    return rule;
}

// Every shape a page can use to name a file on this machine, spelled as the
// CSS parser hands it over (escapes already decoded). The absolute path of the
// real bundled font is the strongest one: that file exists.
std::vector<std::string> local_file_shapes() {
    return {
        "C:/Windows/Fonts/comic.ttf",
        "C:\\Windows\\Fonts\\comic.ttf",
        "c:Windows/Fonts/comic.ttf",
        "\\\\server\\share\\comic.ttf",
        "file:///C:/Windows/Fonts/comic.ttf",
        "file://localhost/C:/Windows/Fonts/comic.ttf",
        "file:assets/fonts/RobotoMono-Regular.ttf",
        "../assets/fonts/RobotoMono-Regular.ttf",
        "..\\assets\\fonts\\RobotoMono-Regular.ttf",
        "assets/fonts/../config/cookies.tsv",
        "assets/config/cookies.tsv",
        "fonts/RobotoMono-Regular.ttf",
        Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/RobotoMono-Regular.ttf"),
    };
}

bool is_web_or_data_url(std::string_view url) {
    return Hummingbird::Core::is_fetchable_web_url(url) || Hummingbird::Core::Utils::is_data_url(url);
}

const Hummingbird::DOM::Element* find_element(const Hummingbird::DOM::Node* node, std::string_view tag) {
    if (auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node);
        element && element->get_tag_name() == tag) {
        return element;
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = find_element(child.get(), tag)) return found;
    }
    return nullptr;
}

// The font file the painter would open for the <p> of a page whose stylesheet
// is |css|, styled as the document at |document_url|.
std::string painted_font_path(const std::string& css, std::string_view document_url,
                              std::vector<std::string>* requests = nullptr) {
    ResourceStore store;
    DocumentResources resources(&store, nullptr, nullptr);
    DocumentModel model;
    EXPECT_TRUE(model.parse_html("<html><body><p>Hello</p></body></html>").ok);
    model.apply_styles(css, {}, &resources, document_url);
    if (requests) *requests = model.font_requests();
    const auto* paragraph = find_element(model.dom_root(), "p");
    if (!paragraph || !paragraph->get_computed_style()) {
        ADD_FAILURE() << "no styled <p>";
        return {};
    }
    return Hummingbird::Layout::TextStyleUtils::resolve_text_font_path(paragraph->get_computed_style().get());
}

std::string default_font_path() {
    return Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/Roboto-Regular.ttf");
}

}  // namespace

// The two rules of the live fixture, through the real CSS parser and style
// engine, asserted on the file the painter opens.
TEST(FontFaceLocalFileTest, TheReportedRulesFallBackOnARemotePage) {
    for (const char* src : {"C:/Windows/Fonts/comic.ttf", "assets/fonts/RobotoMono-Regular.ttf"}) {
        const std::string css =
            std::string("@font-face{font-family:probe;src:url(\"") + src + "\")} p{font-family:probe}";
        std::vector<std::string> requests;
        EXPECT_EQ(painted_font_path(css, kRemotePage, &requests), default_font_path()) << src;
        for (const auto& request : requests) {
            EXPECT_TRUE(is_web_or_data_url(request)) << src << " requested as " << request;
        }
    }
}

TEST(FontFaceLocalFileTest, ARemotePageNeverRegistersALocalFont) {
    for (const auto& src : local_file_shapes()) {
        ResourceStore store;
        DocumentResources resources(&store, nullptr, nullptr);
        std::vector<std::string> pending;
        auto registry = resources.resolve_font_faces(kRemotePage, {face("probe", src)}, pending);
        EXPECT_TRUE(registry.resolve("probe").empty()) << src << " registered as " << registry.resolve("probe");
        for (const auto& request : pending) {
            EXPECT_TRUE(is_web_or_data_url(request)) << src << " requested as " << request;
        }
    }
}

// A relative src is a subresource of the page: requested from the page's
// origin under the key the loader stores it by, and painted from the fetched
// bytes once they arrive, never from a same-named bundled file.
TEST(FontFaceLocalFileTest, ARelativeSrcIsFetchedFromThePagesOrigin) {
    ResourceStore store;
    DocumentResources resources(&store, nullptr, nullptr);
    std::vector<std::string> pending;
    auto registry =
        resources.resolve_font_faces(kRemotePage, {face("probe", "assets/fonts/RobotoMono-Regular.ttf")}, pending);
    EXPECT_TRUE(registry.resolve("probe").empty());
    ASSERT_EQ(pending.size(), 1u);
    EXPECT_EQ(pending[0], "http://127.0.0.1:8000/assets/fonts/RobotoMono-Regular.ttf");

    const std::string bytes("\x00\x01\x02ORIGIN-FONT", 14);
    store.begin_request(pending[0], ResourceType::Font);
    store.mark_ready(pending[0], ResourceType::Font, bytes);
    pending.clear();
    registry =
        resources.resolve_font_faces(kRemotePage, {face("probe", "assets/fonts/RobotoMono-Regular.ttf")}, pending);
    EXPECT_TRUE(pending.empty());
    const std::string cached = registry.resolve("probe");
    ASSERT_FALSE(cached.empty());
    std::ifstream in(std::filesystem::path(cached), std::ios::binary);
    const std::string written((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(written, bytes) << "painted from " << cached;
    in.close();
    std::error_code ec;
    std::filesystem::remove(cached, ec);
}

// file: and other non-web schemes are not handed to the transport at all: the
// page falls back, as in Chrome. (A scheme-relative `file:x` is resolved as a
// path on the page's origin today, T-URL-WHATWG-PARSER-1; it is covered by the
// shape lists above, which only require it to stay a web URL.)
TEST(FontFaceLocalFileTest, FileUrlsAreNeverRequested) {
    for (const char* src :
         {"file:///C:/Windows/Fonts/comic.ttf", "file://localhost/C:/Windows/Fonts/comic.ttf", "ftp://host/font.ttf"}) {
        for (std::string_view document : {kRemotePage, kDemoPage}) {
            ResourceStore store;
            DocumentResources resources(&store, nullptr, nullptr);
            std::vector<std::string> pending;
            auto registry = resources.resolve_font_faces(document, {face("probe", src)}, pending);
            EXPECT_TRUE(pending.empty()) << src << " on " << document << " requested as " << pending.front();
            EXPECT_TRUE(registry.resolve("probe").empty()) << src << " on " << document;
        }
    }
}

// The demo site keeps its bundled fonts (m6's "Webfont Demo" card), resolved
// immediately and opened from the bundle.
TEST(FontFaceLocalFileTest, TheDemoSiteStillGetsItsBundledFont) {
    const std::string css =
        "@font-face{font-family:\"Webfont Demo\";src:url(assets/fonts/RobotoMono-Regular.ttf) format(\"truetype\")}"
        " p{font-family:\"Webfont Demo\"}";
    std::vector<std::string> requests;
    const std::string path = painted_font_path(css, kDemoPage, &requests);
    EXPECT_TRUE(requests.empty());
    EXPECT_EQ(path, Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/RobotoMono-Regular.ttf"));
    EXPECT_TRUE(std::filesystem::exists(path)) << path;
}

// Being the demo site is not enough: only a public bundled reference is opened
// from disk there, so one injected rule cannot reach outside assets/fonts and
// friends.
TEST(FontFaceLocalFileTest, TheDemoSiteGetsOnlyPublicBundledFonts) {
    for (const auto& src : local_file_shapes()) {
        ResourceStore store;
        DocumentResources resources(&store, nullptr, nullptr);
        std::vector<std::string> pending;
        auto registry = resources.resolve_font_faces(kDemoPage, {face("probe", src)}, pending);
        EXPECT_TRUE(registry.resolve("probe").empty()) << src << " registered as " << registry.resolve("probe");
        for (const auto& request : pending) {
            EXPECT_TRUE(is_web_or_data_url(request)) << src << " requested as " << request;
        }
    }
}

// Failed and Blocked are terminal answers: resolve_font_faces runs on every
// style resolve, so a font that is re-requested after either would be fetched
// again for as long as the page is open (Hermes's fault B in S036#2). Every
// 404 font becomes Failed once the loader reads HTTP status.
TEST(FontFaceLocalFileTest, AFailedOrBlockedFontIsNotRequestedAgain) {
    for (bool blocked : {false, true}) {
        ResourceStore store;
        const std::string key = "http://127.0.0.1:8000/fonts/gone.ttf";
        store.begin_request(key, ResourceType::Font);
        if (blocked) {
            store.mark_blocked(key, ResourceType::Font);
        } else {
            store.mark_failed(key, ResourceType::Font);
        }
        DocumentResources resources(&store, nullptr, nullptr);
        std::vector<std::string> pending;
        auto registry = resources.resolve_font_faces(kRemotePage, {face("probe", "fonts/gone.ttf")}, pending);
        EXPECT_TRUE(pending.empty()) << (blocked ? "blocked" : "failed") << " font requested again";
        EXPECT_TRUE(registry.resolve("probe").empty());
    }
}

// A user whose name has a non-ASCII character has it in %TEMP%, where fetched
// fonts are written. The cache file's path used to leave here as
// `path.string()` (ANSI code page on Windows; throws outside it) and the font
// cache then read it as UTF-8, which threw on the first text measured: an
// uncaught exception, exit 127. Followed here from the fetched bytes to the
// loaded face, across AssetPath and the platform font cache.
TEST(FontFaceLocalFileTest, AFetchedFontUnderANonAsciiTempDirectoryIsLoaded) {
    namespace fs = std::filesystem;
    using Hummingbird::Core::Utils::path_from_utf8;
    using Hummingbird::Core::Utils::path_to_utf8;
#ifdef _WIN32
    const char* const kTempVariable = "TMP";
#else
    const char* const kTempVariable = "TMPDIR";
#endif
    std::ifstream source(Hummingbird::Core::Utils::resolve_asset_path("assets/fonts/Roboto-Regular.ttf"),
                         std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
    ASSERT_FALSE(bytes.empty());
    std::error_code ec;
    const fs::path scratch = fs::temp_directory_path(ec) / "hb-fontface-non-ascii-temp";
    fs::remove_all(scratch, ec);

    for (const std::string& name :
         {Hummingbird::Test::kLatin1Name, Hummingbird::Test::kCzechName, Hummingbird::Test::kNonBmpName}) {
        const fs::path temp = scratch / path_from_utf8(name);
        ASSERT_TRUE(fs::create_directories(temp, ec)) << ec.message();
        Hummingbird::Test::EnvVarGuard guard(kTempVariable, path_to_utf8(temp));

        ResourceStore store;
        DocumentResources resources(&store, nullptr, nullptr);
        std::vector<std::string> pending;
        resources.resolve_font_faces(kRemotePage, {face("probe", "f.ttf")}, pending);
        ASSERT_EQ(pending.size(), 1u);
        store.begin_request(pending[0], ResourceType::Font);
        store.mark_ready(pending[0], ResourceType::Font, bytes);
        pending.clear();
        const std::string cached =
            resources.resolve_font_faces(kRemotePage, {face("probe", "f.ttf")}, pending).resolve("probe");
        ASSERT_FALSE(cached.empty());

        const fs::path cached_path = path_from_utf8(cached);
        EXPECT_EQ(cached_path.parent_path(), temp / "hummingbird" / "fonts") << cached;
        EXPECT_TRUE(fs::exists(cached_path, ec)) << cached;

        // What the painter does with it.
        const std::string resolved = Hummingbird::Core::Utils::resolve_asset_path_string(cached);
        EXPECT_EQ(resolved, cached) << "the font cache file was refused or re-encoded";
        EXPECT_NE(Hummingbird::Platform::Blend2DFontCache::instance().get_or_load(resolved, 16.0f), nullptr);
    }
    fs::remove_all(scratch, ec);
}
