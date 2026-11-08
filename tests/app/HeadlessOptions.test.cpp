#include "app/HeadlessOptions.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

using Hummingbird::App::HeadlessOptions;
using Hummingbird::App::parse_headless_command_line;

namespace {
using Args = std::vector<std::string_view>;
}

TEST(HeadlessOptionsTest, WithoutHeadlessTheBrowserStartsNormally) {
    EXPECT_FALSE(parse_headless_command_line({}).headless);
    const auto result = parse_headless_command_line(Args{"--screenshot=a.png", "https://example.dev/"});
    EXPECT_FALSE(result.headless) << "--screenshot alone must not turn the window off";
    EXPECT_FALSE(result.options.has_value());
}

TEST(HeadlessOptionsTest, TheChromeCommandLineParsesToTheSameRequest) {
    const auto result = parse_headless_command_line(
        Args{"--headless", "--hide-scrollbars", "--force-device-scale-factor=1", "--disable-gpu",
             "--screenshot=out/page.png", "--window-size=1280,800", "--timeout=5000", "https://example.dev/m10"});
    ASSERT_TRUE(result.headless);
    ASSERT_TRUE(result.options.has_value()) << result.error;
    EXPECT_EQ(result.options->url, "https://example.dev/m10");
    EXPECT_EQ(result.options->screenshot_path, "out/page.png");
    EXPECT_EQ(result.options->width, 1280);
    EXPECT_EQ(result.options->height, 800);
    EXPECT_EQ(result.options->timeout_ms, 5000);
    EXPECT_FALSE(result.options->full_page);
    EXPECT_TRUE(result.options->hide_scrollbars_requested) << "recorded so the result can say it is not honoured";
}

TEST(HeadlessOptionsTest, DefaultsMatchChromeHeadless) {
    const auto result = parse_headless_command_line(Args{"--headless=new", "--screenshot", "https://a.test/"});
    ASSERT_TRUE(result.options.has_value()) << result.error;
    EXPECT_EQ(result.options->screenshot_path, "screenshot.png");
    EXPECT_EQ(result.options->width, HeadlessOptions::kDefaultWidth);
    EXPECT_EQ(result.options->height, HeadlessOptions::kDefaultHeight);
    EXPECT_EQ(result.options->width, 800);
    EXPECT_EQ(result.options->height, 600);
    EXPECT_EQ(result.options->timeout_ms, HeadlessOptions::kDefaultTimeoutMs);
}

TEST(HeadlessOptionsTest, AcceptsTheHummingbirdSpellings) {
    const auto result = parse_headless_command_line(
        Args{"https://a.test/", "--headless", "--window-size=320x200", "--full-page", "--timeout-ms=250"});
    ASSERT_TRUE(result.options.has_value()) << result.error;
    EXPECT_EQ(result.options->width, 320);
    EXPECT_EQ(result.options->height, 200);
    EXPECT_TRUE(result.options->full_page);
    EXPECT_EQ(result.options->timeout_ms, 250);
    EXPECT_EQ(result.options->url, "https://a.test/") << "the URL may come before the flags";
}

TEST(HeadlessOptionsTest, RejectsWhatWouldSilentlyProduceTheWrongScreenshot) {
    const auto expect_error = [](Args args, std::string_view fragment) {
        const auto result = parse_headless_command_line(args);
        EXPECT_TRUE(result.headless);
        EXPECT_FALSE(result.options.has_value());
        EXPECT_NE(result.error.find(fragment), std::string::npos) << "error was: " << result.error;
    };
    expect_error({"--headless"}, "no URL");
    expect_error({"--headless", "--screenshoot=a.png", "https://a.test/"}, "unknown option '--screenshoot=a.png'");
    expect_error({"--headless", "--window-size=1280", "https://a.test/"}, "--window-size");
    expect_error({"--headless", "--window-size=0,600", "https://a.test/"}, "--window-size");
    expect_error({"--headless", "--window-size=99999,600", "https://a.test/"}, "--window-size");
    expect_error({"--headless", "--window-size=12a,600", "https://a.test/"}, "--window-size");
    expect_error({"--headless", "--timeout=soon", "https://a.test/"}, "--timeout");
    expect_error({"--headless", "--timeout=0", "https://a.test/"}, "--timeout");
    expect_error({"--headless", "--force-device-scale-factor=2", "https://a.test/"}, "only 1");
    expect_error({"--headless", "--screenshot=", "https://a.test/"}, "file name");
    expect_error({"--headless", "https://a.test/", "https://b.test/"}, "more than one URL");
}
