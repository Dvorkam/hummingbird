#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Hummingbird::App {

// Command line of a headless screenshot run. The flag names are Chrome's, on
// purpose: a reference-diff script passes ONE argument list to both browsers,
// so every flag here means what it means to `chrome --headless`:
//
//   Hummingbird --headless --screenshot=out.png --window-size=1280,800 [--full-page] [--timeout=30000] <url>
//
// Chrome flags that are already true of us (`--force-device-scale-factor=1`:
// we paint at scale 1; `--disable-gpu`: the capture is software-rendered; the
// profile and sandbox flags) are accepted and ignored. `--hide-scrollbars` is
// accepted but NOT yet honoured — the overlay scroll thumbs are still painted —
// and the result line says so rather than pretending otherwise. Anything else
// is an error rather than being silently ignored the way Chrome does, because
// a misspelt `--screenshot` that quietly produces no file is the worst
// possible outcome for a test.
struct HeadlessOptions {
    // Chrome's default headless window, so a run without --window-size
    // matches a reference run without it.
    static constexpr int kDefaultWidth = 800;
    static constexpr int kDefaultHeight = 600;
    static constexpr int kDefaultTimeoutMs = 30000;

    std::string url;
    // Chrome writes `screenshot.png` in the working directory for a bare
    // `--screenshot`; so do we.
    std::string screenshot_path = "screenshot.png";
    int width = kDefaultWidth;
    int height = kDefaultHeight;
    // Capture the whole document height instead of the viewport (Hummingbird
    // only: Chrome's command line has no equivalent; ref_diff.ps1 gets the same
    // effect by sizing Chrome's window to the height we report).
    bool full_page = false;
    int timeout_ms = kDefaultTimeoutMs;
    // `--hide-scrollbars` was passed. Recorded only so the result can say it
    // was not honoured; see the comment above.
    bool hide_scrollbars_requested = false;
};

struct HeadlessCommandLine {
    // True when `--headless` was given at all; false means "start the normal
    // windowed browser", and nothing else in this struct is meaningful.
    bool headless = false;
    // Set when `headless` is true and the arguments were valid.
    std::optional<HeadlessOptions> options;
    // Set when `headless` is true and the arguments were not.
    std::string error;
};

// `args` excludes argv[0].
HeadlessCommandLine parse_headless_command_line(const std::vector<std::string_view>& args);

// One-paragraph usage text for an argument error.
std::string headless_usage();

}  // namespace Hummingbird::App
