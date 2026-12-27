// The headless screenshot: the settle policy on a synthetic clock, then the
// whole capture through a real Tab, the real offscreen software renderer and
// the real PNG encoder, asserting on the colours of the file it wrote. Only
// the network is a double, so the page is known and nothing leaves the box.

#include "app/HeadlessScreenshot.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "core/platform_api/IImageDecoder.h"
#include "core/platform_api/INetwork.h"
#include "core/platform_api/ImageDecoderFactory.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "core/platform_api/ScriptEngineFactory.h"
#include "engine/tab/Tab.h"
#include "test_utils/TestFakes.h"

using Hummingbird::App::HeadlessExit;
using Hummingbird::App::HeadlessOptions;
using Hummingbird::App::SettleTracker;
using Hummingbird::Engine::Tab;

namespace {

using Clock = Hummingbird::Core::Clock;

Clock::time_point at(int ms) {
    return Clock::time_point{} + std::chrono::milliseconds(ms);
}

Tab::LoadProgress idle_progress() {
    Tab::LoadProgress progress;
    progress.document_ready = true;
    progress.load_event_dispatched = true;
    return progress;
}

}  // namespace

TEST(SettleTrackerTest, SettlesOnlyAfterAQuietWindowOfIdleness) {
    SettleTracker tracker(at(0), 5000, 200);
    Tab::LoadProgress loading;
    loading.resources_in_flight = 1;
    EXPECT_EQ(tracker.observe(at(16), loading, {1, 100}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(32), idle_progress(), {1, 100}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(200), idle_progress(), {1, 100}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(232), idle_progress(), {1, 100}), SettleTracker::State::Settled)
        << "200ms after the page first went idle";
}

TEST(SettleTrackerTest, ALayoutChangeRestartsTheQuietWindow) {
    SettleTracker tracker(at(0), 5000, 200);
    EXPECT_EQ(tracker.observe(at(0), idle_progress(), {1, 100}), SettleTracker::State::Waiting);
    // A setTimeout(0) rendered something: a style pass and a taller page.
    EXPECT_EQ(tracker.observe(at(150), idle_progress(), {2, 400}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(250), idle_progress(), {2, 400}), SettleTracker::State::Waiting)
        << "the window restarted at 150";
    EXPECT_EQ(tracker.observe(at(350), idle_progress(), {2, 400}), SettleTracker::State::Settled);
}

TEST(SettleTrackerTest, AnImageThatOnlyChangesHeightAlsoCountsAsActivity) {
    SettleTracker tracker(at(0), 5000, 100);
    EXPECT_EQ(tracker.observe(at(0), idle_progress(), {3, 100}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(90), idle_progress(), {3, 180}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(150), idle_progress(), {3, 180}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(190), idle_progress(), {3, 180}), SettleTracker::State::Settled);
}

TEST(SettleTrackerTest, GoingBusyAgainRestartsTheWindow) {
    SettleTracker tracker(at(0), 5000, 100);
    EXPECT_EQ(tracker.observe(at(0), idle_progress(), {1, 100}), SettleTracker::State::Waiting);
    auto fetching = idle_progress();
    fetching.script_fetches_in_flight = 1;
    EXPECT_EQ(tracker.observe(at(50), fetching, {1, 100}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(120), idle_progress(), {1, 100}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(220), idle_progress(), {1, 100}), SettleTracker::State::Settled);
}

TEST(SettleTrackerTest, TimesOutAndSaysWhatItWasWaitingFor) {
    SettleTracker tracker(at(0), 300, 100);
    auto busy = idle_progress();
    busy.resources_in_flight = 2;
    busy.script_fetches_in_flight = 1;
    EXPECT_EQ(tracker.observe(at(100), busy, {1, 100}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(300), busy, {1, 100}), SettleTracker::State::TimedOut);
    EXPECT_EQ(tracker.waiting_for(), "2 resource(s) in flight, 1 fetch() call(s)");

    SettleTracker no_document(at(0), 10, 100);
    EXPECT_EQ(no_document.observe(at(20), Tab::LoadProgress{}, {}), SettleTracker::State::TimedOut);
    EXPECT_EQ(no_document.waiting_for(), "the document");
}

TEST(SettleTrackerTest, AFailedNavigationWithNoPageSettlesAtOnce) {
    SettleTracker tracker(at(0), 5000, 200);
    Tab::LoadProgress failed;
    failed.document_failed = true;
    EXPECT_EQ(tracker.observe(at(16), failed, {}), SettleTracker::State::Settled)
        << "no document will ever arrive, so there is nothing to wait for";

    // An error page IS a document: it settles like any other page.
    SettleTracker error_page(at(0), 5000, 200);
    auto shown = idle_progress();
    shown.document_failed = true;
    EXPECT_EQ(error_page.observe(at(16), shown, {1, 100}), SettleTracker::State::Waiting);
}

TEST(SettleTrackerTest, SettledWinsOverATimeoutDueInTheSameObservation) {
    SettleTracker tracker(at(0), 300, 100);
    EXPECT_EQ(tracker.observe(at(200), idle_progress(), {1, 100}), SettleTracker::State::Waiting);
    EXPECT_EQ(tracker.observe(at(300), idle_progress(), {1, 100}), SettleTracker::State::Settled);
}

// --- end to end ------------------------------------------------------------

namespace {

struct Rgb {
    int r, g, b;
};

class FailingNetwork final : public Hummingbird::INetwork {
public:
    void get(const std::string& url, std::function<void(Hummingbird::NetworkResponse)> callback,
             const Hummingbird::NetworkRequestOptions& /*options*/ = {}) override {
        Hummingbird::NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        response.error = Hummingbird::NetworkError::CurlError;
        if (callback) callback(std::move(response));
    }
    void post(const std::string& url, std::string_view /*body*/,
              std::function<void(Hummingbird::NetworkResponse)> callback,
              const Hummingbird::NetworkRequestOptions& options = {}) override {
        get(url, std::move(callback), options);
    }
    void shutdown() override {}
};

std::unique_ptr<Tab> make_tab(Hummingbird::NetworkPtr network) {
    return std::make_unique<Tab>(std::move(network), std::make_unique<Hummingbird::Test::DeferredNetwork>(),
                                 Hummingbird::create_resource_provider(), Hummingbird::create_image_decoder(),
                                 Hummingbird::create_script_engine());
}

class HeadlessCaptureTest : public testing::Test {
protected:
    void SetUp() override {
        const auto* info = testing::UnitTest::GetInstance()->current_test_info();
        path_ = std::filesystem::temp_directory_path() / (std::string("hummingbird-headless-") + info->name() + ".png");
        std::filesystem::remove(path_);
    }
    void TearDown() override { std::filesystem::remove(path_); }

    HeadlessOptions options(int width, int height) const {
        HeadlessOptions options;
        options.url = "https://capture.test/";
        options.screenshot_path = path_.string();
        options.width = width;
        options.height = height;
        options.timeout_ms = 5000;
        return options;
    }

    // Decodes the PNG the capture wrote, through the browser's own decoder.
    bool load_png() {
        std::ifstream file(path_, std::ios::binary);
        if (!file) return false;
        const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        auto decoded = Hummingbird::create_image_decoder()->decode(bytes);
        if (!decoded) return false;
        png_ = std::move(*decoded);
        return true;
    }

    Rgb pixel(int x, int y) const {
        const std::size_t offset = static_cast<std::size_t>(y) * png_.stride + static_cast<std::size_t>(x) * 4;
        return {png_.pixels[offset + 2], png_.pixels[offset + 1], png_.pixels[offset + 0]};
    }

    void expect_pixel(int x, int y, Rgb expected, const char* why = "") const {
        const Rgb actual = pixel(x, y);
        EXPECT_TRUE(actual.r == expected.r && actual.g == expected.g && actual.b == expected.b)
            << "at " << x << "," << y << ": got " << actual.r << "," << actual.g << "," << actual.b << " expected "
            << expected.r << "," << expected.g << "," << expected.b << " " << why;
    }

    std::filesystem::path path_;
    Hummingbird::ImageBitmap png_;
};

constexpr const char* kBlocksPage = R"(<!doctype html><html><head><style>
  html, body { margin: 0; padding: 0; background: #ffffff; }
  #red  { position: absolute; left: 0;    top: 0;    width: 50px; height: 40px; background: rgb(255, 0, 0); }
  #blue { position: absolute; left: 100px; top: 60px; width: 30px; height: 30px; background: rgb(0, 0, 255); }
  </style></head><body><div id="red"></div><div id="blue"></div></body></html>)";

}  // namespace

TEST_F(HeadlessCaptureTest, WritesTheContentViewportAsPng) {
    auto tab = make_tab(std::make_unique<Hummingbird::Test::InlineNetwork>(kBlocksPage));
    const auto result = Hummingbird::App::capture_screenshot(*tab, options(200, 120), 50);
    tab->shutdown();

    EXPECT_EQ(result.exit, HeadlessExit::Ok) << result.message;
    EXPECT_NE(result.message.find("settled"), std::string::npos) << result.message;
    ASSERT_TRUE(load_png()) << result.message;
    EXPECT_EQ(png_.width, 200);
    EXPECT_EQ(png_.height, 120) << "the viewport, with no URL bar or tab strip above it";
    expect_pixel(0, 0, {255, 0, 0}, "content starts at the PNG origin: no chrome");
    expect_pixel(49, 39, {255, 0, 0});
    expect_pixel(50, 39, {255, 255, 255});
    expect_pixel(115, 75, {0, 0, 255});
    expect_pixel(199, 119, {255, 255, 255});
}

TEST_F(HeadlessCaptureTest, ScriptRenderedContentIsInTheShot) {
    const std::string page = R"(<!doctype html><html><head><style>
      html, body { margin: 0; } #late { position: absolute; left: 10px; top: 10px; width: 20px; height: 20px; }
      </style></head><body><div id="late"></div><script>
      setTimeout(function () {
        document.getElementById('late').setAttribute('style', 'background: rgb(0, 128, 0)');
      }, 60);
      </script></body></html>)";
    auto tab = make_tab(std::make_unique<Hummingbird::Test::InlineNetwork>(page));
    const auto result = Hummingbird::App::capture_screenshot(*tab, options(64, 64), 150);
    tab->shutdown();

    EXPECT_EQ(result.exit, HeadlessExit::Ok) << result.message;
    ASSERT_TRUE(load_png());
    expect_pixel(20, 20, {0, 128, 0}, "a timer 60ms after load landed inside the 150ms quiet window");
}

TEST_F(HeadlessCaptureTest, FullPageCapturesTheWholeDocumentHeight) {
    // `padding: 0` as well as `margin: 0`: Hummingbird's UA sheet gives <body>
    // 8px of padding where browsers give it 8px of margin, so margin alone
    // would leave this document 316px tall here and 300px in Chrome.
    const std::string page = R"(<!doctype html><html><head><style>
      html, body { margin: 0; padding: 0; } #tall { height: 300px; position: relative; }
      #foot { position: absolute; left: 0; top: 280px; width: 40px; height: 20px; background: rgb(0, 0, 255); }
      </style></head><body><div id="tall"><div id="foot"></div></div></body></html>)";
    auto tab = make_tab(std::make_unique<Hummingbird::Test::InlineNetwork>(page));
    auto opts = options(100, 120);
    opts.full_page = true;
    const auto result = Hummingbird::App::capture_screenshot(*tab, opts, 50);
    tab->shutdown();

    EXPECT_EQ(result.exit, HeadlessExit::Ok) << result.message;
    ASSERT_TRUE(load_png());
    EXPECT_EQ(png_.width, 100);
    EXPECT_EQ(png_.height, 300) << result.message;
    expect_pixel(10, 290, {0, 0, 255}, "below the 120px viewport, so only a full-page capture has it");
}

TEST_F(HeadlessCaptureTest, ATimeoutStillWritesThePngAndSaysWhy) {
    const std::string page =
        R"(<html><body style="margin:0"><img src="https://capture.test/never.png" width="10" height="10"></body></html>)";
    auto network = std::make_unique<Hummingbird::Test::DeferredNetwork>();
    network->set_response("https://capture.test/", page);
    network->defer_response("https://capture.test/never.png", "never sent");
    auto tab = make_tab(std::move(network));
    auto opts = options(64, 48);
    opts.timeout_ms = 300;
    const auto result = Hummingbird::App::capture_screenshot(*tab, opts, 50);
    tab->shutdown();

    EXPECT_EQ(result.exit, HeadlessExit::Timeout);
    EXPECT_NE(result.message.find("TIMEOUT"), std::string::npos) << result.message;
    EXPECT_NE(result.message.find("1 resource(s) in flight"), std::string::npos) << result.message;
    ASSERT_TRUE(load_png()) << "a timed-out capture still leaves a picture to look at";
    EXPECT_EQ(png_.width, 64);
}

TEST_F(HeadlessCaptureTest, ANavigationFailureWritesTheErrorPageAndReportsIt) {
    auto tab = make_tab(std::make_unique<FailingNetwork>());
    const auto result = Hummingbird::App::capture_screenshot(*tab, options(320, 200), 50);
    tab->shutdown();

    EXPECT_EQ(result.exit, HeadlessExit::NavigationFailed) << result.message;
    ASSERT_TRUE(load_png());
    int non_white = 0;
    for (int y = 0; y < png_.height; ++y) {
        for (int x = 0; x < png_.width; ++x) {
            const Rgb p = pixel(x, y);
            if (p.r != 255 || p.g != 255 || p.b != 255) ++non_white;
        }
    }
    EXPECT_GT(non_white, 0) << "the error page's text is in the PNG";
}

TEST_F(HeadlessCaptureTest, AnUnwritablePathIsAFailureNotACrash) {
    auto tab = make_tab(std::make_unique<Hummingbird::Test::InlineNetwork>(kBlocksPage));
    auto opts = options(32, 32);
    opts.screenshot_path = (std::filesystem::temp_directory_path() / "no-such-dir-hb" / "x" / "out.png").string();
    const auto result = Hummingbird::App::capture_screenshot(*tab, opts, 10);
    tab->shutdown();
    EXPECT_EQ(result.exit, HeadlessExit::Failure);
    EXPECT_NE(result.message.find("could not write"), std::string::npos) << result.message;
}

// `--hide-scrollbars` (S009#3): the page's overlay thumb is a translucent
// 6px bar 2px in from the right edge, so in a 100px-wide shot of a 1000px
// document it covers x 92..97 from y 2. Two captures of the same page: with
// the flag that strip is white, without it the thumb is there.
TEST_F(HeadlessCaptureTest, HideScrollbarsLeavesOutTheScrollThumb) {
    const std::string page = R"(<!doctype html><html><head><style>
      html, body { margin: 0; padding: 0; background: #ffffff; } #tall { height: 1000px; }
      </style></head><body><div id="tall"></div></body></html>)";

    auto shown_tab = make_tab(std::make_unique<Hummingbird::Test::InlineNetwork>(page));
    const auto shown = Hummingbird::App::capture_screenshot(*shown_tab, options(100, 100), 20);
    shown_tab->shutdown();
    EXPECT_EQ(shown.exit, HeadlessExit::Ok) << shown.message;
    ASSERT_TRUE(load_png());
    const Rgb thumb = pixel(95, 12);
    EXPECT_FALSE(thumb.r == 255 && thumb.g == 255 && thumb.b == 255) << "without the flag the thumb is painted";
    expect_pixel(80, 12, {255, 255, 255}, "left of the thumb");

    auto hidden_tab = make_tab(std::make_unique<Hummingbird::Test::InlineNetwork>(page));
    auto opts = options(100, 100);
    opts.hide_scrollbars = true;
    const auto hidden = Hummingbird::App::capture_screenshot(*hidden_tab, opts, 20);
    hidden_tab->shutdown();
    EXPECT_EQ(hidden.exit, HeadlessExit::Ok) << hidden.message;
    EXPECT_EQ(hidden.message.find("not honoured"), std::string::npos) << hidden.message;
    ASSERT_TRUE(load_png());
    for (int y = 2; y < 26; ++y) {
        for (int x = 92; x < 98; ++x) {
            expect_pixel(x, y, {255, 255, 255}, "--hide-scrollbars");
        }
    }
}

// S009#3 nit: a URL the tab refuses to open (`data:` is not a web scheme here)
// used to wait out the whole timeout and exit 3 "waiting for the document".
// Nothing more can arrive for it, so it exits 4 at once with a blank picture.
TEST_F(HeadlessCaptureTest, AUrlTheTabCannotOpenFailsAtOnce) {
    auto tab = make_tab(std::make_unique<Hummingbird::Test::InlineNetwork>(kBlocksPage));
    auto opts = options(40, 30);
    opts.url = "data:text/html,<p>hello</p>";
    opts.timeout_ms = 5000;
    const auto started = std::chrono::steady_clock::now();
    const auto result = Hummingbird::App::capture_screenshot(*tab, opts, 50);
    const auto took = std::chrono::steady_clock::now() - started;
    tab->shutdown();

    EXPECT_EQ(result.exit, HeadlessExit::NavigationFailed) << result.message;
    EXPECT_NE(result.message.find("no page to show"), std::string::npos) << result.message;
    EXPECT_LT(took, std::chrono::milliseconds(2000)) << "must not wait out the 5000 ms timeout";
    ASSERT_TRUE(load_png()) << "a failed capture still leaves a picture";
    expect_pixel(20, 15, {255, 255, 255}, "blank: there is no document");
}
