#include "platform/graphics/Blend2DFontCache.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "core/utils/AssetPath.h"
#include "core/utils/PathEncoding.h"
#include "test_utils/NonAsciiNames.h"

namespace {
using Hummingbird::Platform::Blend2DFontCache;
}  // namespace

TEST(Blend2DFontCacheTest, EvictsLeastRecentlyUsedWhenOverLimit) {
    auto& cache = Blend2DFontCache::instance();
    cache.set_max_entries(1);

    const std::string regular = Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/Roboto-Regular.ttf");
    const std::string bold = Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/Roboto-Bold.ttf");

    ASSERT_NE(cache.get_or_load(regular, 12.0f), nullptr);
    EXPECT_TRUE(cache.has_entry(regular, 12.0f));

    ASSERT_NE(cache.get_or_load(bold, 12.0f), nullptr);
    EXPECT_EQ(cache.entry_count(), 1u);
    EXPECT_TRUE(cache.has_entry(bold, 12.0f));
    EXPECT_FALSE(cache.has_entry(regular, 12.0f));

    cache.set_max_entries(32);
}

// A file that is not a font is remembered as failed, so a page with one broken
// web font does not retry (and log) on every text run, but it is tried again
// once the file changes: the font cache rewrites the same path when the same
// URL is fetched again with good bytes.
TEST(Blend2DFontCacheTest, AFailedFontIsRememberedUntilTheFileChanges) {
    namespace fs = std::filesystem;
    auto& cache = Blend2DFontCache::instance();
    const fs::path dir = fs::temp_directory_path() / "hummingbird" / "fonts";
    fs::create_directories(dir);
    const fs::path path = dir / "brunel-cache-retry.font";
    std::error_code ec;
    fs::remove(path, ec);
    std::ofstream(path, std::ios::binary) << "<html>404</html>";
    const std::string key = path.string();

    EXPECT_EQ(cache.get_or_load(key, 13.0f), nullptr);
    EXPECT_TRUE(cache.has_failed(key));
    EXPECT_EQ(cache.get_or_load(key, 13.0f), nullptr);

    const std::string good = Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/Roboto-Regular.ttf");
    fs::copy_file(good, path, fs::copy_options::overwrite_existing);
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(5));
    EXPECT_NE(cache.get_or_load(key, 13.0f), nullptr) << "a rewritten file must be tried again";
    EXPECT_FALSE(cache.has_failed(key));
    fs::remove(path, ec);
}

// The blocker: unzipped into a folder named with a non-ASCII character, the
// browser died with an uncaught C++ exception on the first text it measured.
// The resolved font path came out in the ANSI code page (or `path.string()`
// threw outright for a character outside it) and modification_time() built a
// path from it as UTF-8, which throws on such bytes. The path is UTF-8 from
// AssetPath to Blend2D now, and this loads a real font through both.
TEST(Blend2DFontCacheTest, LoadsAFontFromANonAsciiInstallFolder) {
    namespace fs = std::filesystem;
    using Hummingbird::Core::Utils::path_from_utf8;
    using Hummingbird::Core::Utils::path_to_utf8;
    auto& cache = Blend2DFontCache::instance();
    const fs::path source = Hummingbird::Core::Utils::resolve_asset_path("assets/fonts/Roboto-Regular.ttf");
    std::error_code ec;
    const fs::path scratch = fs::temp_directory_path(ec) / "hb-fontcache-non-ascii";
    fs::remove_all(scratch, ec);

    for (const std::string& name :
         {Hummingbird::Test::kLatin1Name, Hummingbird::Test::kCzechName, Hummingbird::Test::kNonBmpName}) {
        const fs::path install = scratch / path_from_utf8(name);
        const fs::path font = install / "assets" / "fonts" / "Roboto-Regular.ttf";
        ASSERT_TRUE(fs::create_directories(font.parent_path(), ec)) << ec.message();
        ASSERT_TRUE(fs::copy_file(source, font, ec)) << ec.message();

        Hummingbird::Core::Utils::set_executable_directory(install);
        const std::string key = Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/Roboto-Regular.ttf");
        Hummingbird::Core::Utils::set_executable_directory({});

        EXPECT_EQ(key, path_to_utf8(font));
        const auto* setup = cache.get_or_load(key, 15.0f);
        ASSERT_NE(setup, nullptr) << "font under a non-ASCII folder did not load";
        EXPECT_GT(setup->metrics.ascent, 0.0f);
        EXPECT_FALSE(cache.has_failed(key));
    }
    fs::remove_all(scratch, ec);
}

// A file that is missing under such a folder fails quietly and is remembered,
// like any other (the failure path stats the file too).
TEST(Blend2DFontCacheTest, AMissingFontUnderANonAsciiFolderFailsWithoutThrowing) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path missing = fs::temp_directory_path(ec) / "hummingbird" / "fonts" /
                             Hummingbird::Core::Utils::path_from_utf8(Hummingbird::Test::kNonAsciiName) / "absent.font";
    const std::string key = Hummingbird::Core::Utils::path_to_utf8(missing);
    auto& cache = Blend2DFontCache::instance();
    EXPECT_EQ(cache.get_or_load(key, 13.0f), nullptr);
    EXPECT_TRUE(cache.has_failed(key));
    EXPECT_EQ(cache.get_or_load(key, 13.0f), nullptr);
    // Code-page bytes, as the old producers handed over: not UTF-8, still no throw.
    EXPECT_EQ(cache.get_or_load("C:/caf\xE9/absent.font", 13.0f), nullptr);
}
