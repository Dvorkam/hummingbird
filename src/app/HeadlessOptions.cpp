#include "app/HeadlessOptions.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Hummingbird::App {

namespace {

// Larger than any real window and small enough that width * height * 4 bytes
// cannot overflow or exhaust memory by accident.
constexpr int kMaxDimension = 16384;

// Chrome flags a reference-diff script passes to both browsers that change
// nothing for us. Matched on the name before any `=`. `--hide-scrollbars` is
// handled separately: it changes what is painted.
constexpr std::array<std::string_view, 8> kIgnoredChromeFlags{
    "force-device-scale-factor", "disable-gpu",        "no-sandbox", "no-first-run",
    "no-default-browser-check",  "disable-extensions", "mute-audio", "run-all-compositor-stages-before-draw",
};

std::optional<int> parse_int(std::string_view text) {
    int value = 0;
    const char* first = text.data();
    const char* last = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(first, last, value);
    if (ec != std::errc{} || ptr != last) return std::nullopt;
    return value;
}

// "1280,800" (Chrome's form) or "1280x800".
bool parse_window_size(std::string_view text, int& width, int& height) {
    const size_t split = text.find_first_of(",x");
    if (split == std::string_view::npos) return false;
    const auto w = parse_int(text.substr(0, split));
    const auto h = parse_int(text.substr(split + 1));
    if (!w || !h || *w <= 0 || *h <= 0 || *w > kMaxDimension || *h > kMaxDimension) return false;
    width = *w;
    height = *h;
    return true;
}

bool is_ignored_chrome_flag(std::string_view name) {
    for (const auto flag : kIgnoredChromeFlags) {
        if (flag == name) return true;
    }
    return false;
}

}  // namespace

HeadlessCommandLine parse_headless_command_line(const std::vector<std::string_view>& args) {
    HeadlessCommandLine result;
    for (const auto arg : args) {
        // `--headless=new` is how Chrome 112-131 selected the current headless
        // mode; later versions accept and ignore the value.
        if (arg == "--headless" || arg.rfind("--headless=", 0) == 0) result.headless = true;
    }
    if (!result.headless) return result;

    HeadlessOptions options;
    std::optional<std::string_view> url;
    auto fail = [&](std::string message) {
        result.error = std::move(message);
        return result;
    };

    for (const auto arg : args) {
        if (arg.rfind("--", 0) != 0) {
            if (url) return fail("more than one URL: '" + std::string(*url) + "' and '" + std::string(arg) + "'");
            url = arg;
            continue;
        }
        const std::string_view body = arg.substr(2);
        const size_t eq = body.find('=');
        const std::string_view name = body.substr(0, eq);
        const bool has_value = eq != std::string_view::npos;
        const std::string_view value = has_value ? body.substr(eq + 1) : std::string_view{};

        if (name == "headless") continue;
        if (name == "screenshot") {
            if (has_value) {
                if (value.empty()) return fail("--screenshot= needs a file name");
                options.screenshot_path = std::string(value);
            }
            continue;
        }
        if (name == "window-size") {
            if (!parse_window_size(value, options.width, options.height)) {
                return fail("--window-size expects WIDTH,HEIGHT between 1 and " + std::to_string(kMaxDimension) +
                            ", got '" + std::string(value) + "'");
            }
            continue;
        }
        if (name == "hide-scrollbars") {
            options.hide_scrollbars = true;
            continue;
        }
        if (name == "full-page") {
            if (has_value) return fail("--full-page takes no value");
            options.full_page = true;
            continue;
        }
        // Chrome's flag is `--timeout` (milliseconds); `--timeout-ms` says the
        // unit out loud and means the same.
        if (name == "timeout" || name == "timeout-ms") {
            const auto ms = parse_int(value);
            if (!ms || *ms <= 0) return fail("--" + std::string(name) + " expects milliseconds > 0");
            options.timeout_ms = *ms;
            continue;
        }
        if (name == "force-device-scale-factor" && has_value && value != "1") {
            // Accepting it would promise a scaled screenshot we do not take.
            return fail("--force-device-scale-factor: only 1 is supported");
        }
        if (is_ignored_chrome_flag(name)) continue;
        return fail("unknown option '" + std::string(arg) + "'");
    }

    if (!url || url->empty()) return fail("no URL given");
    options.url = std::string(*url);
    result.options = std::move(options);
    return result;
}

std::string headless_usage() {
    return "usage: Hummingbird --headless [--screenshot[=out.png]] [--window-size=W,H] [--full-page]\n"
           "                   [--timeout=MS] <url>\n"
           "Loads <url> with no window, waits until the page settles (or the timeout passes)\n"
           "and writes the content viewport as PNG. Exit codes: 0 settled, 1 failure,\n"
           "2 bad arguments, 3 timed out (PNG still written), 4 navigation failed (PNG of\n"
           "the error page, or a blank one, still written), 5 bundled assets (ua.css,\n"
           "fonts) not found next to the executable or in the working directory.\n"
           "--hide-scrollbars leaves out the overlay scroll thumbs. Chrome's --disable-gpu and\n"
           "--force-device-scale-factor=1 are accepted and ignored.";
}

}  // namespace Hummingbird::App
