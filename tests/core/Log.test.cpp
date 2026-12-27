#include "core/utils/Log.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "test_utils/ScopedEnv.h"

TEST(LogTest, EmitsWhenEnabled) {
    std::stringstream buffer;
    auto* old = std::cerr.rdbuf(buffer.rdbuf());

    HB_LOG_INFO("hello");
    HB_LOG_WARN("world");

    std::cerr.rdbuf(old);
    auto output = buffer.str();

#if HB_LOG_LEVEL >= 3
    EXPECT_NE(output.find("[info] hello"), std::string::npos);
    EXPECT_NE(output.find("[warn] world"), std::string::npos);
#elif HB_LOG_LEVEL >= 2
    EXPECT_EQ(output.find("[info] hello"), std::string::npos);
    EXPECT_NE(output.find("[warn] world"), std::string::npos);
#elif HB_LOG_LEVEL >= 1
    EXPECT_EQ(output.find("[info] hello"), std::string::npos);
    EXPECT_EQ(output.find("[warn] world"), std::string::npos);
#else
    EXPECT_TRUE(output.empty());
#endif
}

// --- file sink (2026-07-30) -------------------------------------------------
// A console has bounded scrollback, so a long browsing session — the kind worth
// logging — loses its own beginning. These cover the file tee.

namespace {
std::string read_all(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

// File lines are "[   12.483s] [level] [tag] message". Returns the seconds, or
// -1.0 if the line does not carry a stamp at all.
double stamp_seconds(const std::string& line) {
    if (line.empty() || line.front() != '[') return -1.0;
    const auto close = line.find("s] ");
    if (close == std::string::npos) return -1.0;
    const std::string digits = line.substr(1, close - 1);
    // strtod, not stod: the constitution builds without exceptions, so a parse
    // failure must be a return value rather than a throw.
    char* end = nullptr;
    const double seconds = std::strtod(digits.c_str(), &end);
    if (end == digits.c_str()) return -1.0;
    return seconds;
}

std::vector<std::string> read_lines(const std::filesystem::path& path) {
    std::istringstream stream(read_all(path));
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(stream, line)) {
        // The file is opened in text mode, so std::endl became CRLF on Windows
        // and getline leaves the CR behind.
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}
}  // namespace

TEST(LogTest, FileSinkCapturesLinesAndLeavesTheConsoleIntact) {
    const auto path = std::filesystem::temp_directory_path() / "hb_log_sink_test.log";
    std::filesystem::remove(path);
    Hummingbird::Test::set_env_var("HB_LOG_FILE", path.string().c_str());

    // The console must keep receiving everything: this is a tee, not a
    // redirect. Losing console output would trade one problem for another.
    std::stringstream console;
    auto* old = std::cerr.rdbuf(console.rdbuf());

    const std::string started = Hummingbird::Core::Log::start_file_logging();
    HB_LOG_ERROR("to both sinks");
    Hummingbird::Core::Log::stop_file_logging();

    std::cerr.rdbuf(old);
    Hummingbird::Test::unset_env_var("HB_LOG_FILE");

    EXPECT_FALSE(started.empty()) << "the log file should have opened";
    EXPECT_NE(console.str().find("[error] to both sinks"), std::string::npos) << "console output must survive";
    EXPECT_NE(read_all(path).find("[error] to both sinks"), std::string::npos) << "the file must hold the same line";

    // After stop_file_logging the file must stop growing, or a test binary would
    // keep writing into whatever file ran last.
    const auto size_after_stop = read_all(path).size();
    HB_LOG_ERROR("after close");
    EXPECT_EQ(read_all(path).size(), size_after_stop);

    std::filesystem::remove(path);
}

// A log line is built and emitted as one unit. The network thread pool logs from
// its own threads, and the old macro streamed straight at std::cerr with a chain
// of `<<`, which interleaves mid-line when two of them race.
TEST(LogTest, AMultiPartLineIsEmittedWhole) {
    const auto path = std::filesystem::temp_directory_path() / "hb_log_atomic_test.log";
    std::filesystem::remove(path);
    Hummingbird::Test::set_env_var("HB_LOG_FILE", path.string().c_str());

    std::stringstream console;
    auto* old = std::cerr.rdbuf(console.rdbuf());
    Hummingbird::Core::Log::start_file_logging();

    constexpr int kThreads = 8;
    constexpr int kLines = 40;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([t] {
            for (int i = 0; i < kLines; ++i) {
                HB_LOG_ERROR("thread=" << t << " part=" << i << " end");
            }
        });
    }
    for (auto& thread : threads) thread.join();

    Hummingbird::Core::Log::stop_file_logging();
    std::cerr.rdbuf(old);
    Hummingbird::Test::unset_env_var("HB_LOG_FILE");

    // Every line must be intact: stamp, prefix, all three fields, nothing
    // spliced in.
    int counted = 0;
    for (const auto& line : read_lines(path)) {
        if (line.find("[log] session started") != std::string::npos) continue;
        ++counted;
        EXPECT_GE(stamp_seconds(line), 0.0) << "missing timestamp: " << line;
        EXPECT_NE(line.find("] [error] thread="), std::string::npos) << "spliced line: " << line;
        EXPECT_TRUE(line.size() > 4 && line.compare(line.size() - 4, 4, " end") == 0)
            << "truncated or merged line: " << line;
    }
    EXPECT_EQ(counted, kThreads * kLines);

    std::filesystem::remove(path);
}

// --- timestamps (T-LOG-TIMESTAMPS-1, story 10.0.3) --------------------------
// The log is the primary diagnostic surface for anything involving the running
// app, and a diagnostic surface with no time axis costs a round trip every time
// duration matters. "It hung for a moment" has to be subtractable.

TEST(LogTest, FileLinesCarryAMonotonicTimestampAndTheConsoleStaysTerse) {
    const auto path = std::filesystem::temp_directory_path() / "hb_log_stamp_test.log";
    std::filesystem::remove(path);
    Hummingbird::Test::set_env_var("HB_LOG_FILE", path.string().c_str());

    std::stringstream console;
    auto* old = std::cerr.rdbuf(console.rdbuf());

    Hummingbird::Core::Log::start_file_logging();
    HB_LOG_ERROR("first");
    // A real gap, so the assertion below tests ordering rather than clock
    // resolution. Short enough not to slow the suite noticeably.
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    HB_LOG_ERROR("second");
    Hummingbird::Core::Log::stop_file_logging();

    std::cerr.rdbuf(old);
    Hummingbird::Test::unset_env_var("HB_LOG_FILE");

    const auto lines = read_lines(path);
    ASSERT_GE(lines.size(), 3u) << "expected the session header plus two lines";

    // Any two lines can be subtracted to get a duration — the acceptance
    // criterion, stated directly.
    double previous = -1.0;
    for (const auto& line : lines) {
        const double seconds = stamp_seconds(line);
        EXPECT_GE(seconds, 0.0) << "unstamped line: " << line;
        EXPECT_GE(seconds, previous) << "time went backwards: " << line;
        previous = seconds;
    }
    const double first = stamp_seconds(lines[lines.size() - 2]);
    const double second = stamp_seconds(lines[lines.size() - 1]);
    EXPECT_GE(second - first, 0.010) << "the 15ms gap should be visible in the log";

    // The console is deliberately NOT stamped: it is read live, so its reader
    // already knows when a line arrived, and the columns cost more than they
    // carry. Changing this is a decision, not a detail — hence the assertion.
    EXPECT_NE(console.str().find("[error] first"), std::string::npos);
    EXPECT_EQ(console.str().find("s] [error] first"), std::string::npos) << "the console must stay terse";

    std::filesystem::remove(path);
}

// The per-line stamps are monotonic and therefore say nothing about absolute
// time. Recording the wall clock once is what lets a reader line the log up
// against an external event; without it the offsets are unanchored.
TEST(LogTest, TheSessionHeaderAnchorsTheOffsetsToWallClockTime) {
    const auto path = std::filesystem::temp_directory_path() / "hb_log_header_test.log";
    std::filesystem::remove(path);
    Hummingbird::Test::set_env_var("HB_LOG_FILE", path.string().c_str());

    std::stringstream console;
    auto* old = std::cerr.rdbuf(console.rdbuf());
    Hummingbird::Core::Log::start_file_logging();
    Hummingbird::Core::Log::stop_file_logging();
    std::cerr.rdbuf(old);
    Hummingbird::Test::unset_env_var("HB_LOG_FILE");

    const auto lines = read_lines(path);
    ASSERT_FALSE(lines.empty());
    const std::string& header = lines.front();
    EXPECT_NE(header.find("[log] session started"), std::string::npos);
    EXPECT_NE(header.find("seconds since process start"), std::string::npos);
    // A date the reader can actually use: "YYYY-MM-DD HH:MM:SS".
    EXPECT_NE(header.find("20"), std::string::npos) << "no absolute date in: " << header;

    std::filesystem::remove(path);
}

// The farewell line. A session log is only useful if you can find it, and the
// startup announcement is the first thing a long session's scrollback drops -
// which is exactly the session worth reading back.
//
// Asserted on stdout AFTER the sink has closed, because both halves matter: it
// has to survive `stop_file_logging` (the name is most wanted once the session
// is over) and it must not try to write into the file it is naming.
TEST(LogTest, TheLogNamesItselfOnTheConsoleAfterTheSinkCloses) {
    const auto path = std::filesystem::temp_directory_path() / "hb_log_farewell_test.log";
    std::filesystem::remove(path);
    Hummingbird::Test::set_env_var("HB_LOG_FILE", path.string().c_str());

    const std::string started = Hummingbird::Core::Log::start_file_logging();
    ASSERT_FALSE(started.empty());
    Hummingbird::Core::Log::stop_file_logging();

    std::stringstream console;
    auto* old = std::cout.rdbuf(console.rdbuf());
    Hummingbird::Core::Log::announce_file_on_exit();
    std::cout.rdbuf(old);
    Hummingbird::Test::unset_env_var("HB_LOG_FILE");

    EXPECT_NE(console.str().find(started), std::string::npos)
        << "the last console line should name the log file, but said: " << console.str();
    const auto size_after = read_all(path).size();
    Hummingbird::Core::Log::announce_file_on_exit();
    EXPECT_EQ(read_all(path).size(), size_after) << "the farewell wrote into the file it had already closed";

    std::filesystem::remove(path);
}

// Nothing opened, nothing to announce - and in particular not the file from a
// PREVIOUS successful start. The old version of this test allowed either
// outcome depending on what had run before it in the binary, which meant it
// asserted nothing about the behaviour it was named for.
//
// Made deterministic by opening a real log and then failing to open a second
// one, which is the sequence that produced the bug: the sink closed, the new
// open failed, and the farewell still named the closed file.
TEST(LogTest, AFailedRestartAnnouncesNothingRatherThanTheOldFile) {
    const auto path = std::filesystem::temp_directory_path() / "hb_log_restart_test.log";
    std::filesystem::remove(path);
    Hummingbird::Test::set_env_var("HB_LOG_FILE", path.string().c_str());
    const std::string first = Hummingbird::Core::Log::start_file_logging();
    ASSERT_FALSE(first.empty());

    // A directory is not a file, so this open cannot succeed.
    const auto unopenable = std::filesystem::temp_directory_path() / "hb_log_restart_dir";
    std::filesystem::create_directories(unopenable);
    Hummingbird::Test::set_env_var("HB_LOG_FILE", unopenable.string().c_str());

    std::stringstream swallowed;
    auto* old_cerr = std::cerr.rdbuf(swallowed.rdbuf());
    const std::string second = Hummingbird::Core::Log::start_file_logging();
    std::cerr.rdbuf(old_cerr);
    Hummingbird::Test::unset_env_var("HB_LOG_FILE");
    ASSERT_TRUE(second.empty()) << "opening a directory as a log file should have failed";

    std::stringstream console;
    auto* old_cout = std::cout.rdbuf(console.rdbuf());
    Hummingbird::Core::Log::announce_file_on_exit();
    std::cout.rdbuf(old_cout);

    EXPECT_TRUE(console.str().empty()) << "announced a log file after the open failed: " << console.str();
    EXPECT_EQ(console.str().find(first), std::string::npos) << "announced the PREVIOUS session's file";
    EXPECT_TRUE(Hummingbird::Core::Log::file_path().empty());

    std::filesystem::remove(path);
    std::filesystem::remove(unopenable);
}
