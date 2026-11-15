#include "core/utils/AssetLoader.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {
using Hummingbird::Core::Utils::load_asset_bytes;
using Hummingbird::Core::Utils::load_asset_text;
}  // namespace

TEST(AssetLoaderTest, LoadsTextAssets) {
    auto text = load_asset_text("assets/stub.css", true);
    ASSERT_TRUE(text.has_value());
    EXPECT_NE(text->find("background-color"), std::string::npos);
}

TEST(AssetLoaderTest, LoadsBinaryAssets) {
    auto bytes = load_asset_bytes("assets/icons/page_security/secure.png", true);
    ASSERT_TRUE(bytes.has_value());
    EXPECT_GT(bytes->size(), 0u);
}

TEST(AssetLoaderTest, RejectsEmptyAndUrlIds) {
    EXPECT_FALSE(load_asset_text("", false).has_value());
    EXPECT_FALSE(load_asset_text("https://example.dev/style.css", false).has_value());
}

TEST(AssetLoaderTest, RejectsNonRelativePaths) {
    // Page-controlled URLs must never reach the filesystem as absolute, UNC/SMB,
    // drive, or traversal paths (T-SEC-URL-1).
    EXPECT_FALSE(load_asset_bytes("//evil.example/share/x", false).has_value());      // protocol-relative / UNC
    EXPECT_FALSE(load_asset_bytes("\\\\evil.example\\share\\x", false).has_value());  // Windows UNC
    EXPECT_FALSE(load_asset_bytes("/etc/passwd", false).has_value());                 // absolute
    EXPECT_FALSE(load_asset_bytes("C:\\Windows\\win.ini", false).has_value());        // drive-absolute
    EXPECT_FALSE(load_asset_bytes("../../secret.key", false).has_value());            // parent traversal
    EXPECT_FALSE(load_asset_text("assets/../../secret", false).has_value());          // embedded traversal
}

TEST(AssetLoaderTest, MissingAssetReturnsNullopt) {
    EXPECT_FALSE(load_asset_bytes("assets/does_not_exist.bin", false).has_value());
}

// T-SEC-LOCAL-ASSET-PROBE-1: a remote page's relative image URL used to be
// looked up from the working directory and up to six of its parents before the
// network was tried. With a real file at that path, the loader still refuses.
TEST(AssetLoaderTest, PageRelativePathsOutsideAssetsAreRefusedEvenWhenTheFileExists) {
    namespace fs = std::filesystem;
    const fs::path previous_cwd = fs::current_path();
    const fs::path root = fs::temp_directory_path() / "hb-assetloader-probe";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "Pictures");
    std::ofstream(root / "Pictures/x.png") << "local bytes";
    fs::current_path(root);

    const bool loaded = load_asset_bytes("Pictures/x.png", false).has_value();

    fs::current_path(previous_cwd);
    fs::remove_all(root, ec);
    EXPECT_FALSE(loaded);
}
