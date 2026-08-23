#include "core/utils/Log.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>

namespace Hummingbird::Core::Log {

namespace {

// One lock guards both sinks. Emission is line-at-a-time, so a log line from
// the network pool can never land inside one from the main thread.
std::mutex& sink_mutex() {
    static std::mutex mutex;
    return mutex;
}

// Remembered past `stop_file_logging`, so the farewell line can still name the
// file after the sink has closed.
std::string& opened_path() {
    static std::string path;
    return path;
}

std::ofstream& file_sink() {
    static std::ofstream file;
    return file;
}

std::string env_or_empty(const char* name) {
#ifdef _MSC_VER
    // getenv is deprecated under MSVC's secure-CRT warnings; _dupenv_s is the
    // sanctioned form and hands back an allocation we own.
    char* value = nullptr;
    size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || !value) {
        return {};
    }
    std::string result(value);
    free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string{};
#endif
}

std::string format_local_time(const char* format) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t as_time = std::chrono::system_clock::to_time_t(now);
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &as_time);
#else
    localtime_r(&as_time, &parts);
#endif
    char buffer[64];
    std::strftime(buffer, sizeof(buffer), format, &parts);
    return std::string(buffer);
}

// log-YYMMDD-HHMMSS.log. Seconds are included deliberately: two runs in the
// same minute are entirely normal while chasing a bug, and the second one
// silently truncating the first is exactly the data loss this file exists to
// prevent.
std::string timestamped_name() {
    return format_local_time("log-%y%m%d-%H%M%S.log");
}

// Monotonic, not wall-clock: the question a log answers is "how long was that
// gap", and a steady clock cannot be walked backwards by an NTP correction or a
// DST boundary mid-session. The absolute time is recorded once in the session
// header instead, which is enough to convert any offset back to wall-clock
// without paying for the field on every line.
std::chrono::steady_clock::time_point session_start() {
    static const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    return start;
}

// Starts the clock at process load rather than at the first log line, so the
// first line's offset is honest about how long startup took to say anything.
[[maybe_unused]] const std::chrono::steady_clock::time_point kSessionStartInit = session_start();

// "[   12.483s] ". Width 9 keeps the column aligned for the first ~28 hours of
// a session, well past any run anyone will read. Built with snprintf rather
// than stream manipulators so it cannot leave formatting state on the sink.
std::string elapsed_stamp() {
    const auto elapsed = std::chrono::steady_clock::now() - session_start();
    const double seconds = std::chrono::duration<double>(elapsed).count();
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "[%9.3fs] ", seconds);
    return std::string(buffer);
}

}  // namespace

void emit(const char* level, const std::string& message) {
    std::lock_guard<std::mutex> lock(sink_mutex());
    std::cerr << level << message << std::endl;
    auto& file = file_sink();
    if (file.is_open()) {
        // Flushed per line rather than buffered: a log whose tail is missing is
        // least useful in the one case it is most needed, which is a crash.
        //
        // The timestamp goes on the file sink only. The console is read live, so
        // its reader already knows when a line arrived and the 13 extra columns
        // cost more than they carry; a log file read afterwards has no other
        // time axis at all (T-LOG-TIMESTAMPS-1).
        file << elapsed_stamp() << level << message << std::endl;
    }
}

std::string start_file_logging() {
    std::lock_guard<std::mutex> lock(sink_mutex());
    // Forget the previous session's path before trying to open a new one. If
    // the open below fails there is no file, and the farewell line has to say
    // nothing rather than name the file from the last successful start — which
    // is worse than silence, because it points a reader at a file that does not
    // contain the session they are looking for.
    opened_path().clear();
    auto& file = file_sink();
    if (file.is_open()) {
        file.close();
    }

    std::filesystem::path path;
    if (const std::string explicit_path = env_or_empty("HB_LOG_FILE"); !explicit_path.empty()) {
        path = explicit_path;
    } else {
        const std::string dir = env_or_empty("HB_LOG_DIR");
        path = std::filesystem::path(dir.empty() ? "logs" : dir) / timestamped_name();
    }

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        // A failure here is not fatal — the open below will fail too, and the
        // caller falls back to console-only.
    }

    file.open(path, std::ios::out | std::ios::trunc);
    if (!file.is_open()) {
        std::cerr << "[warn] [log] could not open log file " << path.string() << "; console only" << std::endl;
        return {};
    }

    // Every line carries a monotonic offset; this one line carries the absolute
    // time those offsets are relative to. Recording it once is what lets a
    // reader correlate the log with an external event (a crash report, a server
    // log) without spending the field on all several-thousand other lines.
    file << elapsed_stamp() << "[info] [log] session started " << format_local_time("%Y-%m-%d %H:%M:%S")
         << " local; line times are seconds since process start" << std::endl;

    opened_path() = std::filesystem::absolute(path, ec).string();
    return opened_path();
}

void stop_file_logging() {
    std::lock_guard<std::mutex> lock(sink_mutex());
    auto& file = file_sink();
    if (file.is_open()) {
        file.close();
    }
}

const std::string& file_path() {
    return opened_path();
}

void announce_file_on_exit() {
    if (opened_path().empty()) {
        return;
    }
    std::cout << "[log] session log: " << opened_path() << std::endl;
}

}  // namespace Hummingbird::Core::Log
