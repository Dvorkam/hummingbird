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
#include "core/platform_api/ResourceProviderFactory.h"
#include "core/platform_api/WindowFactory.h"
#include "core/utils/AssetPath.h"
#include "core/utils/Log.h"
#include "core/utils/PathEncoding.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// shellapi must follow windows.h.
#include <shellapi.h>
#endif

namespace {

// Bundled assets are found next to the executable, then from the working
// directory (AssetPath.h). Without `ua.css` and the fonts a page still "loads"
// and a headless capture used to exit 0 with no text on it, so a missing file
// stops the process here instead, saying what is missing and where it looked
// (T-APP-ASSET-ROOT-1). Written to stderr directly: it is the reason the
// process exits, and must not depend on the compiled-in log level.
bool bundled_assets_present() {
    Hummingbird::Core::Utils::set_executable_directory(Hummingbird::executable_directory());
    const auto missing = Hummingbird::Core::Utils::missing_required_assets();
    if (missing.empty()) {
        return true;
    }
    std::cerr << "[error] [assets] cannot start: missing bundled file(s):";
    for (const auto& id : missing) std::cerr << " " << id;
    std::cerr << "\n[error] [assets] searched, in order:";
    for (const auto& root : Hummingbird::Core::Utils::asset_search_roots()) {
        std::cerr << " " << Hummingbird::Core::Utils::path_to_utf8(root) << ";";
    }
    std::cerr << "\n[error] [assets] keep the assets folder next to the executable, set HB_ASSET_ROOT, or run a "
                 "development build from the repository root."
              << std::endl;
    return false;
}

// The arguments after the program name, as UTF-8.
//
// On Windows `argv` is the command line converted to the ANSI code page with
// best-fit substitution, so `--screenshot=C:/Users/<name with r-caron>/x.png`
// arrived naming another folder, and a name with an e-acute arrived as a byte
// that is not UTF-8 and the PNG writer (which takes UTF-8) could not open. The
// wide command line is the one the OS actually holds. Elsewhere `argv` is the
// bytes the launcher passed and is used as it is.
std::vector<std::string> command_line_arguments(int argc, char* argv[]) {
    std::vector<std::string> arguments;
#ifdef _WIN32
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i) {
            arguments.push_back(Hummingbird::Core::Utils::wide_to_utf8(wide[i]));
        }
        LocalFree(wide);
        return arguments;
    }
#endif
    for (int i = 1; i < argc; ++i) arguments.emplace_back(argv[i]);
    return arguments;
}

}  // namespace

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
    const std::vector<std::string> arguments = command_line_arguments(argc, argv);
    const std::vector<std::string_view> args(arguments.begin(), arguments.end());
    const auto command_line = Hummingbird::App::parse_headless_command_line(args);
    // A usage error needs no assets, so it is answered before the asset check:
    // asking for the usage text in a directory without assets prints it rather
    // than exiting 5.
    if (command_line.headless && !command_line.options) {
        std::cerr << "[headless] " << command_line.error << "\n" << Hummingbird::App::headless_usage() << std::endl;
        Hummingbird::Core::Log::stop_file_logging();
        return static_cast<int>(Hummingbird::App::HeadlessExit::Usage);
    }
    if (!bundled_assets_present()) {
        Hummingbird::Core::Log::stop_file_logging();
        return static_cast<int>(Hummingbird::App::HeadlessExit::AssetsMissing);
    }
    if (command_line.headless) {
        const int exit_code = Hummingbird::App::run_headless(*command_line.options);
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
