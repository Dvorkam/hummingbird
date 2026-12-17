#pragma once

#include <sstream>
#include <string>

namespace Hummingbird::Core::Log {

// Writes one already-formatted line to every active sink. `level` is the
// bracketed tag ("[warn] ").
//
// The two sinks are deliberately not identical. The console gets
// `[level] [tag] message`; the file gets a monotonic timestamp in front of it,
// `[   12.483s] [level] [tag] message`, so any two lines in a session log can be
// subtracted to get a duration. A console is read live and its reader already
// knows when a line arrived; a log file read afterwards has no other time axis.
// The absolute time the offsets are relative to is written once, by
// start_file_logging.
//
// The whole line is emitted under one lock, which is why the macros below build
// it into a string first rather than streaming straight at the sink: the
// network thread pool logs from its own threads, and a chain of `<<` calls
// interleaves mid-line when two of them race.
void emit(const char* level, const std::string& message);

// Starts teeing output to a timestamped file and returns its path (empty on
// failure — logging then continues to the console alone, because losing the log
// must never be a reason the browser does not start).
//
// Opt-in, and called only by the application: a library that opened a file just
// because it was linked would litter one per test binary. Overrides, in order:
//   HB_LOG_FILE   exact path to write
//   HB_LOG_DIR    directory to write into (default "logs")
// The default location is relative to the working directory; it should move
// with the rest of the profile data under T-PROFILE-DATA-DIR-1.
std::string start_file_logging();

// Closes the file sink. Console output continues.
void stop_file_logging();

// The path `start_file_logging` opened, or empty if it did not. Survives
// `stop_file_logging`, because the moment it is most worth knowing is after the
// session has ended.
const std::string& file_path();

// Names the log on the console as the LAST thing the process says.
//
// The path is announced at startup too, but that line is the first casualty of
// a long session's scrollback — and a long session is exactly the one worth
// reading back. Written straight to the console rather than through `emit`, so
// it cannot be compiled out with the log level and cannot land in the file it
// is naming after that file has closed. Safe to call when no file was opened;
// it says nothing.
void announce_file_on_exit();

}  // namespace Hummingbird::Core::Log

#ifndef HB_LOG_LEVEL
#define HB_LOG_LEVEL 1  // ERROR
#endif

// Builds the message, then hands the finished line to the sink. The
// do/while(0) makes the macro a statement, so it is safe after a bare `if`.
#define HB_LOG_EMIT(level, msg)                                      \
    do {                                                             \
        std::ostringstream hb_log_stream_;                           \
        hb_log_stream_ << msg;                                       \
        ::Hummingbird::Core::Log::emit(level, hb_log_stream_.str()); \
    } while (0)

// HB_LOG_LEVEL: 0=OFF, 1=ERROR, 2=WARN, 3=INFO, 4=DEBUG
#if HB_LOG_LEVEL >= 3
#define HB_LOG_INFO(msg) HB_LOG_EMIT("[info] ", msg)
#else
#define HB_LOG_INFO(msg) ((void)0)
#endif

#if HB_LOG_LEVEL >= 2
#define HB_LOG_WARN(msg) HB_LOG_EMIT("[warn] ", msg)
#else
#define HB_LOG_WARN(msg) ((void)0)
#endif

#if HB_LOG_LEVEL >= 1
#define HB_LOG_ERROR(msg) HB_LOG_EMIT("[error] ", msg)
#else
#define HB_LOG_ERROR(msg) ((void)0)
#endif

#if HB_LOG_LEVEL >= 4
#define HB_LOG_DEBUG(msg) HB_LOG_EMIT("[debug] ", msg)
#else
#define HB_LOG_DEBUG(msg) ((void)0)
#endif
