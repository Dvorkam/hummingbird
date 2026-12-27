#include "platform/net/CurlNetwork.h"

#include <gtest/gtest.h>

#include <curl/curl.h>

#include <atomic>
#include <chrono>
#include <string>
#include <string_view>
#include <thread>

#include "core/utils/Url.h"
#include "platform/net/NetworkThreadPool.h"

namespace {
// libcurl's own URL parser with the flags CURLOPT_URL parses with: the check
// that refused DuckDuckGo's challenge action ("URL using bad/illegal format").
bool libcurl_accepts(const std::string& url) {
    CURLU* handle = curl_url();
    const CURLUcode code = curl_url_set(handle, CURLUPART_URL, url.c_str(), CURLU_NON_SUPPORT_SCHEME);
    curl_url_cleanup(handle);
    return code == CURLUE_OK;
}
}  // namespace

// Whatever a page writes into an href, src, action or Location, the URL the
// engine resolves from it and hands to the transport is one libcurl parses
// (T-URL-PERCENT-ENCODE-1). Each input is a shape libcurl refuses raw.
TEST(CurlNetworkTest, EveryResolvedPageUrlIsOneLibcurlAccepts) {
    const std::string_view base = "https://html.duckduckgo.com/html/";
    const std::string_view written[] = {
        // DuckDuckGo's challenge action after a two-word Czech search
        // (S080#1), shortened to the part that matters.
        "//duckduckgo.com/anomaly.js?sv=html&q=kachna \xC5\xBElut\xC3\xA1 a+b&c&o=AA%2FA%0A&r=euw",
        "/a path/with spaces.png",
        "/q?x=\"quoted\"&y=<angle>",
        "/fragment?q=1#with a space",
        "https://us er:pa ss@example.com/x",
        "/\x01"
        "control",
    };
    for (const auto raw : written) {
        const std::string resolved = Hummingbird::Core::resolve_url(base, raw);
        EXPECT_TRUE(libcurl_accepts(Hummingbird::Platform::CurlNetwork::transport_url(resolved)))
            << raw << " -> " << resolved;
    }
    // The control: the action as it used to reach the transport is refused.
    EXPECT_FALSE(libcurl_accepts("https://duckduckgo.com/anomaly.js?sv=html&q=kachna \xC5\xBElut\xC3\xA1 a+b&c"));
}

// The fragment and credentials never reach libcurl.
TEST(CurlNetworkTest, TheTransportUrlHasNoFragmentAndNoCredentials) {
    EXPECT_EQ(Hummingbird::Platform::CurlNetwork::transport_url("https://u:p@example.com/a?b=1#c d"),
              "https://example.com/a?b=1");
}

TEST(CurlNetworkTest, AcceptEncodingIsEmptyForAutoDecompression) {
    EXPECT_STREQ(Hummingbird::Platform::CurlNetwork::accept_encoding(), "");
}

// libcurl writes each header line onto the wire verbatim, so a CR or LF inside
// a field is a second header nobody approved. The engine refuses those first;
// this is the transport's own last check.
TEST(CurlNetworkTest, HeaderLinesNeverCarryALineBreak) {
    Hummingbird::Core::HttpHeaders headers;
    headers.add("Accept", "text/plain\r\nX-Injected: 1");
    headers.add("Bad Name", "1");
    headers.add("X-Fine", "yes");
    const auto lines = Hummingbird::Platform::CurlNetwork::request_header_lines("", headers);
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "X-Fine: yes");
}

// A fetch() that names its own Content-Type also hands it to the transport as
// the request's content type. Emitting both sent two Content-Type lines.
TEST(CurlNetworkTest, ContentTypeIsSentOnce) {
    Hummingbird::Core::HttpHeaders headers;
    headers.add("Content-Type", "application/json");
    const auto lines = Hummingbird::Platform::CurlNetwork::request_header_lines("application/json", headers);
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "Content-Type: application/json");

    // A navigation's form POST carries it only as the transport field.
    const auto form = Hummingbird::Platform::CurlNetwork::request_header_lines("application/x-www-form-urlencoded", {});
    ASSERT_EQ(form.size(), 1u);
    EXPECT_EQ(form[0], "Content-Type: application/x-www-form-urlencoded");
}

// Closing the browser must not wait for the network.
//
// `shutdown()` JOINS its workers, which is correct — nothing may still be
// touching engine state afterwards. The bug was that a worker parked inside
// curl had no way to learn it should stop, so the join lasted until the request
// hit its own deadline. Live symptom: a page with nine webfonts on an
// unreachable host hung the window on close, then reported every request at
// once as the deadlines expired together.
//
// This is the property the curl progress callback restores, expressed without
// curl: a task that polls `stopping()` is released promptly, and the flag is
// observable from inside a running task rather than only between tasks.
TEST(NetworkThreadPoolTest, ShutdownReleasesATaskThatIsStillRunning) {
    Hummingbird::Platform::NetworkThreadPool pool;

    std::atomic<bool> started{false};
    std::atomic<bool> observed_stop{false};

    // Stands in for a transfer: it runs until told to stop, exactly as the curl
    // progress callback now polls the same flag.
    const auto* stopping = pool.stopping_flag();
    pool.submit([&started, &observed_stop, stopping] {
        started.store(true);
        while (!stopping->load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        observed_stop.store(true);
    });

    while (!started.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    const auto begin = std::chrono::steady_clock::now();
    pool.shutdown();
    const auto elapsed = std::chrono::steady_clock::now() - begin;

    EXPECT_TRUE(observed_stop.load()) << "the running task must be able to see the stop flag";
    // Generous by two orders of magnitude against the 15s request budget that
    // used to bound this, so the assertion means "promptly" rather than "fast".
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 2000)
        << "shutdown waited for the task instead of releasing it";
}

TEST(NetworkThreadPoolTest, TheStopFlagIsSetBeforeWorkersAreJoined) {
    Hummingbird::Platform::NetworkThreadPool pool;
    EXPECT_FALSE(pool.stopping());
    EXPECT_FALSE(pool.stopping_flag()->load());

    pool.shutdown();

    // Ordering is the whole mechanism: if the flag were set after the join, a
    // running transfer could never observe it and the join would hang first.
    EXPECT_TRUE(pool.stopping());
    EXPECT_TRUE(pool.stopping_flag()->load());
}
