#pragma once

#include <cstddef>
#include <string>

#include "app/HeadlessOptions.h"
#include "core/utils/Timing.h"
#include "engine/tab/Tab.h"

namespace Hummingbird::App {

// Decides when a headless page is finished. Pure policy over facts the tab
// reports, fed an explicit clock, so it can be tested without a page.
//
// A page is SETTLED when it has been idle (Tab::LoadProgress::idle: document
// built, `load` dispatched, nothing on the wire, no fetch() awaiting its
// answer) and its layout has not changed for `quiet_ms`. The quiet window is
// what catches the work that follows `load` by a beat — a setTimeout(0) that
// renders a list, a fetch whose continuation adds a section — without trying
// to predict it. Pending timers and animation frames are deliberately NOT a
// condition: a carousel's setInterval or a requestAnimationFrame loop never
// ends, and Chrome's screenshot does not wait for them either.
class SettleTracker {
public:
    static constexpr int kDefaultQuietMs = 200;

    // What "layout changed" is measured on: a style/layout pass, or the
    // document growing or shrinking (an image arriving relayouts without a
    // style pass).
    struct Activity {
        size_t layout_passes = 0;
        float content_height = 0.0f;
        bool operator==(const Activity& other) const {
            return layout_passes == other.layout_passes && content_height == other.content_height;
        }
    };

    enum class State { Waiting, Settled, TimedOut };

    SettleTracker(Core::Clock::time_point start, int timeout_ms, int quiet_ms = kDefaultQuietMs);

    // Call once per tick, after Tab::tick. Settled wins over a timeout that
    // expires in the same observation.
    State observe(Core::Clock::time_point now, const Engine::Tab::LoadProgress& progress, const Activity& activity);

    // What the last observation was still waiting for, for the timeout
    // message ("2 resource(s) in flight"); "nothing" once settled.
    std::string waiting_for() const;
    double elapsed_ms(Core::Clock::time_point now) const { return Core::duration_ms(start_, now); }

private:
    Core::Clock::time_point start_;
    int timeout_ms_;
    int quiet_ms_;
    bool quiet_started_ = false;
    Core::Clock::time_point quiet_since_{};
    Activity last_activity_{};
    Engine::Tab::LoadProgress last_progress_{};
};

enum class HeadlessExit : int {
    Ok = 0,
    Failure = 1,  // no PNG: the canvas or the file could not be made
    Usage = 2,
    Timeout = 3,           // PNG written of whatever was there when time ran out
    NavigationFailed = 4,  // PNG written of the engine's error page
    AssetsMissing = 5,     // no PNG: ua.css or a default font was not found (main.cpp)
};

struct HeadlessResult {
    HeadlessExit exit = HeadlessExit::Failure;
    // One line for the console, saying what happened and where the PNG went.
    std::string message;
    int png_width = 0;
    int png_height = 0;
};

// Navigates `tab` (fresh, not yet navigated) to options.url, ticks it until it
// settles or the timeout passes, paints the content viewport into an offscreen
// canvas — no browser chrome, nothing time-varying — and writes the PNG.
HeadlessResult capture_screenshot(Engine::Tab& tab, const HeadlessOptions& options,
                                  int quiet_ms = SettleTracker::kDefaultQuietMs);

// The `--headless` entry point: builds a tab on the real network stack with a
// fresh, in-memory profile (no cookies, storage or extensions from the user's
// profile, and nothing written back to it — like Chrome's headless default),
// runs capture_screenshot and prints its message. Returns the exit code.
int run_headless(const HeadlessOptions& options);

}  // namespace Hummingbird::App
