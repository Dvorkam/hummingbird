#include "core/utils/AssetPath.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

#include "core/utils/PathEncoding.h"
#include "test_utils/NonAsciiNames.h"
#include "test_utils/ScopedEnv.h"

using Hummingbird::Test::EnvVarGuard;

TEST(AssetPathTest, ResolvesFontFromRepoRoot) {
    auto path = Hummingbird::Core::Utils::resolve_asset_path("assets/fonts/Roboto-Regular.ttf");
    EXPECT_TRUE(std::filesystem::exists(path));
}

TEST(AssetPathTest, RespectsAssetRootEnv) {
    std::filesystem::path root = std::filesystem::temp_directory_path() / "hummingbird-asset-test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "assets/fonts");

    std::filesystem::path font_path = root / "assets/fonts/Dummy.ttf";
    std::ofstream(font_path.string()) << "dummy";

    EnvVarGuard guard("HB_ASSET_ROOT", root.string());

    auto resolved = Hummingbird::Core::Utils::resolve_asset_path("assets/fonts/Dummy.ttf");
    EXPECT_TRUE(std::filesystem::exists(resolved));
    EXPECT_TRUE(std::filesystem::equivalent(resolved, font_path));

    std::filesystem::remove_all(root, ec);
}

namespace {
namespace fs = std::filesystem;
using Hummingbird::Core::Utils::is_asset_id;
using Hummingbird::Core::Utils::missing_required_assets;
using Hummingbird::Core::Utils::resolve_asset_path;
using Hummingbird::Core::Utils::set_executable_directory;

// Runs the test from another directory and comes back.
class CwdGuard {
public:
    explicit CwdGuard(const fs::path& dir) : previous_(fs::current_path()) { fs::current_path(dir); }
    ~CwdGuard() { fs::current_path(previous_); }

private:
    fs::path previous_;
};

class ExecutableDirectoryGuard {
public:
    explicit ExecutableDirectoryGuard(const fs::path& dir) { set_executable_directory(dir); }
    ~ExecutableDirectoryGuard() { set_executable_directory({}); }
};

// A fresh scratch tree under the temp directory, removed afterwards.
class ScratchTree {
public:
    explicit ScratchTree(const std::string& name) : root_(fs::temp_directory_path() / ("hb-assetpath-" + name)) {
        std::error_code ec;
        fs::remove_all(root_, ec);
        fs::create_directories(root_);
    }
    ~ScratchTree() {
        std::error_code ec;
        fs::remove_all(root_, ec);
    }
    const fs::path& root() const { return root_; }
    fs::path touch(const fs::path& relative) const {
        fs::create_directories((root_ / relative).parent_path());
        std::ofstream(root_ / relative) << "x";
        return root_ / relative;
    }

private:
    fs::path root_;
};
}  // namespace

// T-SEC-LOCAL-ASSET-PROBE-1: the resolver used to try the working directory
// and up to five of its parents, so run from C:/Users/<you>/repos/hummingbird
// it could reach C:/Users/<you>/Pictures. Only the working directory itself is
// a root now.
TEST(AssetPathTest, ParentDirectoriesOfTheWorkingDirectoryAreNotSearched) {
    ScratchTree tree("no-walk");
    tree.touch("assets/no-walk-marker.txt");
    fs::create_directories(tree.root() / "a/b");
    CwdGuard cwd(tree.root() / "a/b");

    auto resolved = resolve_asset_path("assets/no-walk-marker.txt");
    EXPECT_FALSE(fs::exists(resolved)) << "found by walking up: " << resolved.string();
}

TEST(AssetPathTest, ResolvesFromTheExecutableDirectoryWhereverItRuns) {
    ScratchTree exe("exe-dir");
    const fs::path marker = exe.touch("assets/exe-dir-marker.txt");
    ScratchTree elsewhere("exe-dir-cwd");
    // Guard order matters: the working directory is restored before the
    // executable directory is reset, so the reset re-resolves the cache from
    // the repository root and later tests see the paths they always saw.
    ExecutableDirectoryGuard exe_dir(exe.root());
    CwdGuard cwd(elsewhere.root());

    auto resolved = resolve_asset_path("assets/exe-dir-marker.txt");
    ASSERT_TRUE(fs::exists(resolved));
    EXPECT_TRUE(fs::equivalent(resolved, marker));
}

// The acceptance's two examples, each with a REAL file where the old resolver
// would have found it, so a refusal is not just "the file was not there".
TEST(AssetPathTest, PathsOutsideTheAssetTreeNeverReachTheDisk) {
    ScratchTree tree("refuse");
    tree.touch("Pictures/x.png");
    tree.touch("assets/inside.txt");
    CwdGuard cwd(tree.root() / "assets");  // so "../Pictures/x.png" would exist too

    for (const char* id :
         {"Pictures/x.png", "./Pictures/x.png", "../Pictures/x.png", "assets/../Pictures/x.png",
          "assets/x/../../Pictures/x.png", "assets\\..\\Pictures\\x.png", "assets/C:x.png", "assets/", "assets", ""}) {
        EXPECT_FALSE(is_asset_id(id)) << id;
        EXPECT_TRUE(resolve_asset_path(id).empty()) << id;
    }
    EXPECT_TRUE(is_asset_id("assets/config/cookies.tsv"));
    EXPECT_TRUE(is_asset_id("assets/fonts/a..b.ttf"));  // ".." only as a whole component
}

// Hermes, live (S029): a remote page's `@font-face src:url("C:/Windows/Fonts/
// comic.ttf")` reached here as an absolute path and painted Comic Sans. A
// non-relative path is accepted only inside the asset tree (our own output,
// resolved a second time by the text renderer) or the downloaded-font cache.
TEST(AssetPathTest, NonRelativePathsOutsideTheAssetTreeAreRefused) {
    ScratchTree outside("absolute-outside");
    const fs::path stray = outside.touch("font.ttf");
    for (const std::string& id : {stray.string(), stray.generic_string(), std::string("C:/Windows/Fonts/comic.ttf"),
                                  std::string("C:Windows/Fonts/comic.ttf"), std::string("//evil.example/share/x.ttf"),
                                  std::string("\\\\evil.example\\share\\x.ttf"), std::string("/etc/passwd")}) {
        EXPECT_TRUE(resolve_asset_path(id).empty()) << id;
    }
}

TEST(AssetPathTest, NonRelativePathsInsideTheAssetTreeOrFontCacheAreAccepted) {
    // The repository root is a root (the suite runs from it): what resolve_asset_path
    // returns for an asset id must resolve to itself.
    const fs::path font = resolve_asset_path("assets/fonts/Roboto-Regular.ttf");
    ASSERT_TRUE(font.is_absolute()) << font.string();
    EXPECT_EQ(resolve_asset_path(font.string()), font);

    // ".." inside an otherwise trusted prefix is still refused.
    const fs::path escape = fs::current_path() / "assets" / ".." / "CMakeLists.txt";
    EXPECT_TRUE(resolve_asset_path(escape.string()).empty()) << escape.string();

    const fs::path cached = Hummingbird::Core::Utils::downloaded_font_directory() / "hb-test-0123.ttf";
    EXPECT_EQ(resolve_asset_path(cached.string()), cached);
}

// T-APP-ASSET-ROOT-1: run where no root holds the assets, the startup check
// names every required file; run from the repository root, it names none.
TEST(AssetPathTest, MissingRequiredAssetsNamesWhatIsMissing) {
    const fs::path repo_root = fs::current_path();
    {
        ScratchTree empty("missing");
        CwdGuard cwd(empty.root());
        if (std::getenv("HB_ASSET_ROOT") || std::getenv("APPDIR")) GTEST_SKIP() << "asset root set by environment";
        auto missing = missing_required_assets();
        EXPECT_NE(std::find(missing.begin(), missing.end(), "assets/ua.css"), missing.end());
        EXPECT_NE(std::find(missing.begin(), missing.end(), "assets/fonts/Roboto-Regular.ttf"), missing.end());
    }
    EXPECT_TRUE(missing_required_assets().empty()) << "run the suite from the repository root";
}

// From Gutenberg's review (S032#2, N1). The backslash refusal is the one check
// that stops a real traversal on Windows: `\..\` is not a "/"-separated ".."
// component, so without it this id passed and resolved to a real file outside
// `assets/`. The earlier `assets\..\` case could not see that, because it
// already fails the "assets/" prefix.
TEST(AssetPathTest, BackslashTraversalAfterTheAssetsPrefixIsRefused) {
    ScratchTree tree("backslash");
    tree.touch("Pictures/x.png");
    tree.touch("assets/a/inside.txt");
    CwdGuard cwd(tree.root());
    const char* id = R"(assets/a\..\..\Pictures\x.png)";
    EXPECT_FALSE(is_asset_id(id));
    const auto resolved = resolve_asset_path(id);
    EXPECT_FALSE(!resolved.empty() && fs::exists(resolved)) << "reached " << resolved.string();
}

// A string-prefix containment test would accept `<tree>-evil`; only a
// component-wise comparison refuses it.
TEST(AssetPathTest, SiblingsOfTrustedTreesAreRefused) {
    const fs::path font_sibling =
        fs::path(Hummingbird::Core::Utils::downloaded_font_directory().string() + "-evil") / "x.ttf";
    EXPECT_TRUE(resolve_asset_path(font_sibling.string()).empty()) << font_sibling.string();
    const fs::path asset_sibling = fs::current_path() / "assets-evil" / "x.ttf";
    EXPECT_TRUE(resolve_asset_path(asset_sibling.string()).empty()) << asset_sibling.string();
}

// --- non-ASCII roots ---------------------------------------------------------
//
// The string form of a resolved path is UTF-8 on every platform. It was
// `path.string()`: on Windows that is the ANSI code page, and it THROWS for a
// character outside it, so the browser died at startup when unzipped into a
// folder named with one (the exe-directory root makes that the zip layout).

namespace {
using Hummingbird::Core::Utils::path_from_utf8;
using Hummingbird::Core::Utils::path_to_utf8;
using Hummingbird::Core::Utils::resolve_asset_path_string;

const std::string kNonAsciiNames[] = {Hummingbird::Test::kLatin1Name, Hummingbird::Test::kCzechName,
                                      Hummingbird::Test::kNonBmpName};
}  // namespace

TEST(AssetPathTest, ANonAsciiExecutableDirectoryResolvesToAUtf8String) {
    ScratchTree tree("exe-non-ascii");
    for (const std::string& name : kNonAsciiNames) {
        const fs::path root = tree.root() / path_from_utf8(name);
        fs::create_directories(root / "assets/fonts");
        const fs::path file = (root / "assets/fonts/NonAsciiProbe.ttf").make_preferred();  // as resolved
        { std::ofstream(file, std::ios::binary) << "x"; }
        ExecutableDirectoryGuard exe_dir(root);

        EXPECT_EQ(resolve_asset_path("assets/fonts/NonAsciiProbe.ttf"), file);
        const std::string text = resolve_asset_path_string("assets/fonts/NonAsciiProbe.ttf");
        EXPECT_EQ(text, path_to_utf8(file));
        EXPECT_NE(text.find(name), std::string::npos) << "the folder name is not in the string as UTF-8";
        // The text renderer resolves the resolved string a second time.
        EXPECT_EQ(resolve_asset_path_string(text), text);
        EXPECT_EQ(resolve_asset_path(text), file);
    }
}

// `getenv` best-fits to the code page on Windows: an HB_ASSET_ROOT under a
// folder spelled with an r-caron was read back spelled with a plain r, and
// startup failed with "missing bundled file(s)" (exit 5).
TEST(AssetPathTest, ANonAsciiAssetRootVariableIsReadExactly) {
    ScratchTree tree("env-non-ascii");
    int index = 0;
    for (const std::string& name : kNonAsciiNames) {
        const fs::path root = tree.root() / path_from_utf8(name);
        // A fresh id each time: a resolution is cached per id.
        const std::string id = "assets/fonts/NonAsciiEnvProbe" + std::to_string(index++) + ".ttf";
        fs::create_directories(root / "assets/fonts");
        const fs::path file = (root / path_from_utf8(id)).make_preferred();  // as resolved
        { std::ofstream(file, std::ios::binary) << "x"; }
        EnvVarGuard guard("HB_ASSET_ROOT", path_to_utf8(root));

        const auto roots = Hummingbird::Core::Utils::asset_search_roots();
        ASSERT_FALSE(roots.empty());
        EXPECT_EQ(roots.front(), root);
        EXPECT_EQ(resolve_asset_path(id), file);
        EXPECT_EQ(resolve_asset_path_string(id), path_to_utf8(file));
    }
}

// A user whose name has such a character has it in %TEMP%, which is where
// downloaded web fonts are written. DocumentResources hands the file's path
// over as UTF-8 and it must be recognised as inside the font cache.
TEST(AssetPathTest, ADownloadedFontUnderANonAsciiTempDirectoryIsAccepted) {
#ifdef _WIN32
    const char* const kTempVariable = "TMP";
#else
    const char* const kTempVariable = "TMPDIR";
#endif
    // Built before the variable changes: ScratchTree itself lives in the temp directory.
    ScratchTree tree("temp-non-ascii");
    for (const std::string& name : kNonAsciiNames) {
        const fs::path temp = tree.root() / path_from_utf8(name);
        fs::create_directories(temp);
        EnvVarGuard guard(kTempVariable, path_to_utf8(temp));

        const fs::path fonts = Hummingbird::Core::Utils::downloaded_font_directory();
        ASSERT_EQ(fonts, temp / "hummingbird" / "fonts");
        const fs::path cached = fonts / "0123456789abcdef.font";
        const std::string text = path_to_utf8(cached);
        EXPECT_EQ(resolve_asset_path_string(text), text) << "refused as outside the font cache";
        EXPECT_EQ(resolve_asset_path(text), cached);
    }
}
