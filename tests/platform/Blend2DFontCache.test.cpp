#include "platform/graphics/Blend2DFontCache.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/utils/AssetPath.h"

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
