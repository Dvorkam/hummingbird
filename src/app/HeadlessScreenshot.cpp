#include "app/HeadlessScreenshot.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include "core/net/CookieJar.h"
#include "core/net/HttpCache.h"
#include "core/net/IdentityPolicyStore.h"
#include "core/net/StorageManager.h"
#include "core/platform_api/IGraphicsContext.h"
#include "core/platform_api/IImageDecoder.h"
#include "core/platform_api/ImageDecoderFactory.h"
#include "core/platform_api/NetworkFactory.h"
#include "core/platform_api/OffscreenGraphicsFactory.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "core/platform_api/ScriptEngineFactory.h"
#include "layout/geometry/Geometry.h"

namespace Hummingbird::App {

namespace {

constexpr Color kCanvasColor{255, 255, 255, 255};
// One frame at 60Hz: the cadence BrowserApp ticks at, so timers and animation
// frames advance the way they do in the window.
constexpr auto kTickInterval = std::chrono::milliseconds(16);
// Same ceiling the option parser applies to --window-size; a full-page capture
// of a longer document is cut there, and the message says so.
constexpr int kMaxCaptureHeight = 16384;

SettleTracker::Activity activity_of(const Engine::Tab& tab) {
    return {tab.style_layout_pass_count(), tab.content_height()};
}

// Ticks until the layout stops moving at the new viewport. A full-page
// viewport can change the content height it was sized from (`vh` units, a
// fixed footer), so this is the one place a resize may need a second pass.
void settle_layout(Engine::Tab& tab, IGraphicsContext& graphics, const Layout::Rect& viewport) {
    for (int i = 0; i < 4; ++i) {
        const auto before = activity_of(tab);
        (void)tab.tick(graphics, viewport);
        if (activity_of(tab) == before) return;
    }
}

}  // namespace

SettleTracker::SettleTracker(Core::Clock::time_point start, int timeout_ms, int quiet_ms)
    : start_(start), timeout_ms_(timeout_ms), quiet_ms_(quiet_ms) {}

SettleTracker::State SettleTracker::observe(Core::Clock::time_point now, const Engine::Tab::LoadProgress& progress,
                                            const Activity& activity) {
    last_progress_ = progress;
    // A navigation that failed with no page will never become idle: nothing
    // more is coming, so waiting out the timeout would only delay exit code 4.
    if (progress.document_failed && !progress.document_ready) return State::Settled;
    if (!progress.idle() || (quiet_started_ && !(activity == last_activity_))) {
        quiet_started_ = false;
    }
    if (progress.idle() && !quiet_started_) {
        quiet_started_ = true;
        quiet_since_ = now;
    }
    last_activity_ = activity;

    if (quiet_started_ && Core::duration_ms(quiet_since_, now) >= quiet_ms_) return State::Settled;
    if (Core::duration_ms(start_, now) >= timeout_ms_) return State::TimedOut;
    return State::Waiting;
}

std::string SettleTracker::waiting_for() const {
    const auto& p = last_progress_;
    std::ostringstream out;
    auto add = [&out](const std::string& part) {
        if (out.tellp() > 0) out << ", ";
        out << part;
    };
    if (!p.document_ready) add("the document");
    if (p.document_ready && !p.load_event_dispatched) add("the load event (external scripts)");
    if (p.resources_in_flight > 0) add(std::to_string(p.resources_in_flight) + " resource(s) in flight");
    if (p.script_fetches_in_flight > 0) add(std::to_string(p.script_fetches_in_flight) + " fetch() call(s)");
    if (out.tellp() == 0) add(p.idle() ? "layout to stop changing" : "nothing");
    return out.str();
}

HeadlessResult capture_screenshot(Engine::Tab& tab, const HeadlessOptions& options, int quiet_ms) {
    HeadlessResult result;
    auto graphics = create_offscreen_graphics_context(options.width, options.height);
    if (!graphics) {
        result.message = "could not create a " + std::to_string(options.width) + "x" + std::to_string(options.height) +
                         " offscreen canvas";
        return result;
    }
    // Content viewport only: it starts at (0,0) because there is no URL bar or
    // tab strip above it, which is exactly the region a reference browser's
    // headless screenshot covers.
    Layout::Rect viewport{0.0f, 0.0f, static_cast<float>(options.width), static_cast<float>(options.height)};

    tab.set_scroll_indicators_visible(!options.hide_scrollbars);
    const auto start = Core::Clock::now();
    SettleTracker tracker(start, options.timeout_ms, quiet_ms);
    tab.navigate(options.url);
    auto state = SettleTracker::State::Waiting;
    while (state == SettleTracker::State::Waiting) {
        (void)tab.tick(*graphics, viewport);
        state = tracker.observe(Core::Clock::now(), tab.load_progress(), activity_of(tab));
        if (state == SettleTracker::State::Waiting) std::this_thread::sleep_for(kTickInterval);
    }
    const double elapsed = tracker.elapsed_ms(Core::Clock::now());

    std::string note;
    if (options.full_page) {
        const int document_height = static_cast<int>(std::ceil(tab.content_height()));
        int height = std::max(options.height, document_height);
        if (height > kMaxCaptureHeight) {
            note =
                "; full page cut at " + std::to_string(kMaxCaptureHeight) + "px of " + std::to_string(document_height);
            height = kMaxCaptureHeight;
        }
        if (height != options.height) {
            graphics = create_offscreen_graphics_context(options.width, height);
            if (!graphics) {
                result.message = "could not create a " + std::to_string(options.width) + "x" + std::to_string(height) +
                                 " full-page canvas";
                return result;
            }
            viewport.height = static_cast<float>(height);
            settle_layout(tab, *graphics, viewport);
        }
    }

    const Layout::Rect canvas{0.0f, 0.0f, viewport.width, viewport.height};
    graphics->set_viewport(canvas);
    graphics->clear(kCanvasColor);
    tab.paint(*graphics, viewport, false);

    ImageBitmap pixels;
    if (!graphics->read_pixels(pixels)) {
        result.message = "could not read back the rendered pixels";
        return result;
    }
    if (const auto error = write_png_file(pixels, options.screenshot_path); !error.empty()) {
        result.message = "could not write " + options.screenshot_path + ": " + error;
        return result;
    }
    result.png_width = pixels.width;
    result.png_height = pixels.height;

    const auto progress = tab.load_progress();
    std::ostringstream message;
    if (state == SettleTracker::State::TimedOut) {
        result.exit = HeadlessExit::Timeout;
        message << "TIMEOUT after " << static_cast<long long>(elapsed) << " ms still waiting for "
                << tracker.waiting_for();
    } else if (progress.document_failed) {
        result.exit = HeadlessExit::NavigationFailed;
        message << "NAVIGATION FAILED for " << options.url
                << (progress.document_ready ? " (the PNG shows the error page)"
                                            : " (no page to show, the PNG is blank)");
    } else {
        result.exit = HeadlessExit::Ok;
        message << "settled in " << static_cast<long long>(elapsed) << " ms";
    }
    message << "; wrote " << options.screenshot_path << " (" << pixels.width << "x" << pixels.height
            << ", document height " << static_cast<long long>(std::ceil(tab.content_height())) << ")" << note;
    result.message = message.str();
    return result;
}

int run_headless(const HeadlessOptions& options) {
    // A profile that starts empty and is never saved. Nothing ever calls
    // StorageManager::save_all here, so this directory is never written and
    // lazy localStorage loads from it find nothing.
    // The error_code overload: the other one throws when the OS has no temp
    // directory to offer. Without one the directory is empty, which
    // StorageManager treats as "no storage" (it never falls back to the
    // working directory).
    std::error_code temp_error;
    const auto temp = std::filesystem::temp_directory_path(temp_error);
    const auto unused_storage_dir = temp_error ? std::filesystem::path() : temp / "hummingbird-headless-empty-profile";
    Engine::Tab tab(create_network(NetworkBackend::Curl), create_network(NetworkBackend::Stub),
                    create_resource_provider(), create_image_decoder(), create_script_engine(),
                    std::make_shared<Core::CookieJar>(), std::make_shared<Core::StorageManager>(unused_storage_dir),
                    std::make_shared<Core::IdentityPolicyStore>(), std::make_shared<Core::HttpCache>());

    const auto result = capture_screenshot(tab, options);
    tab.shutdown();
    auto& stream = result.exit == HeadlessExit::Ok ? std::cout : std::cerr;
    stream << "[headless] " << result.message << std::endl;
    return static_cast<int>(result.exit);
}

}  // namespace Hummingbird::App
