#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/BrowserApp.h"
#include "app/CrashHandler.h"
#include "app/HeadlessOptions.h"
#include "app/HeadlessScreenshot.h"
#include "core/platform_api/IWindow.h"
#include "core/platform_api/WindowFactory.h"
#include "core/utils/Log.h"

int main(int argc, char* argv[]) {
    // Tee this session's log to a timestamped file before anything else runs.
    // Console scrollback has a fixed size, so a long browsing session — exactly
    // the kind worth logging — loses its own beginning. Started here rather than
    // inside a library so test binaries never leave log files behind.
    const std::string log_path = Hummingbird::Core::Log::start_file_logging();
    // Immediately after the log exists and before anything can fault: a crash
    // that says nothing has twice cost this project a full debugging session.
    Hummingbird::App::install_crash_handler();
    if (!log_path.empty()) {
        HB_LOG_INFO("[log] session log: " << log_path);
    }

    // `--headless` turns the process into a one-shot screenshot tool with no
    // window at all (see HeadlessOptions.h). Without it, arguments are not
    // read, as before.
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    const auto command_line = Hummingbird::App::parse_headless_command_line(args);
    if (command_line.headless) {
        int exit_code = static_cast<int>(Hummingbird::App::HeadlessExit::Usage);
        if (command_line.options) {
            exit_code = Hummingbird::App::run_headless(*command_line.options);
        } else {
            std::cerr << "[headless] " << command_line.error << "\n" << Hummingbird::App::headless_usage() << std::endl;
        }
        Hummingbird::Core::Log::stop_file_logging();
        return exit_code;
    }
    if (!args.empty()) {
        HB_LOG_WARN("[app] command-line arguments are only read with --headless; ignoring " << args.size());
    }

    auto window = Hummingbird::create_window();
    window->open();

    if (!window->is_open()) {
        Hummingbird::Core::Log::stop_file_logging();
        Hummingbird::Core::Log::announce_file_on_exit();
        return 1;
    }

    Hummingbird::App::BrowserApp app(std::move(window));
    app.start();  // initial navigation + initial UI focus

    while (app.tick()) {  // one “frame”
        // nothing here
    }

    Hummingbird::Core::Log::stop_file_logging();
    // Last word on the console: which file this session went into. The startup
    // announcement is long gone from the scrollback by now.
    Hummingbird::Core::Log::announce_file_on_exit();
    return 0;
}
