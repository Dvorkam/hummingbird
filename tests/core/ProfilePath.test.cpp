#include "core/utils/ProfilePath.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <system_error>

#include "core/BookmarkStore.h"
#include "core/net/CookieJar.h"
#include "core/net/IdentityPolicyStore.h"
#include "core/net/Origin.h"
#include "core/net/StorageManager.h"
#include "core/utils/PathEncoding.h"
#include "test_utils/NonAsciiNames.h"
#include "test_utils/ScopedEnv.h"
#include "test_utils/TestProfile.h"

// T-USER-PROFILE-DIR-1: cookies, bookmarks, identity choices and site storage
// live in a per-user profile folder, not in `assets/config` inside the install
// tree (which the demo site serves from).

namespace {
using Hummingbird::Core::BookmarkStore;
using Hummingbird::Core::CookieJar;
using Hummingbird::Core::IdentityPolicyStore;
using Hummingbird::Core::Origin;
using Hummingbird::Core::StorageManager;
using Hummingbird::Core::Utils::profile_directory;
using Hummingbird::Core::Utils::profile_path;
using Hummingbird::Core::Utils::ProfileEnvironment;
using Hummingbird::Core::Utils::ProfileLayout;
using Hummingbird::Core::Utils::resolve_profile_directory;
using Hummingbird::Test::EnvVarGuard;

std::filesystem::path fresh_profile(const std::string& tag) {
    auto path = Hummingbird::Test::suite_profile_directory() / ("nested-" + tag);
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    return path;
}
}  // namespace

// --- resolution, both layouts on every platform ------------------------------

TEST(ProfilePathTest, WindowsUsesLocalAppDataNotRoaming) {
    ProfileEnvironment env;
    env.local_app_data = "C:\\Users\\me\\AppData\\Local";
    env.home = "C:\\Users\\me";
    EXPECT_EQ(resolve_profile_directory(ProfileLayout::Windows, env),
              std::filesystem::path("C:\\Users\\me\\AppData\\Local") / "Hummingbird");
}

TEST(ProfilePathTest, WindowsAcceptsAUncLocalAppData) {
    ProfileEnvironment env;
    env.local_app_data = "\\\\server\\profiles\\me\\Local";
    EXPECT_EQ(resolve_profile_directory(ProfileLayout::Windows, env),
              std::filesystem::path("\\\\server\\profiles\\me\\Local") / "Hummingbird");
}

TEST(ProfilePathTest, WindowsWithoutAnAbsoluteLocalAppDataHasNoProfile) {
    // Unset, empty, relative and drive-relative all count as missing, and the
    // XDG variables are never consulted on Windows: no guessing, and in
    // particular never the working directory.
    for (const char* value : {"", "AppData\\Local", "C:AppData\\Local", "\\AppData\\Local"}) {
        ProfileEnvironment env;
        env.local_app_data = value;
        env.xdg_data_home = "/home/me/.local/share";
        env.home = "/home/me";
        EXPECT_TRUE(resolve_profile_directory(ProfileLayout::Windows, env).empty()) << "LOCALAPPDATA=" << value;
    }
}

TEST(ProfilePathTest, XdgUsesXdgDataHome) {
    ProfileEnvironment env;
    env.xdg_data_home = "/data/me";
    env.home = "/home/me";
    EXPECT_EQ(resolve_profile_directory(ProfileLayout::Xdg, env), std::filesystem::path("/data/me") / "hummingbird");
}

TEST(ProfilePathTest, XdgIgnoresARelativeXdgDataHomeAndFallsBackToHome) {
    // The XDG Base Directory spec: a relative path in XDG_DATA_HOME is invalid
    // and must be ignored.
    for (const char* value : {"", "relative/share"}) {
        ProfileEnvironment env;
        env.xdg_data_home = value;
        env.home = "/home/me";
        EXPECT_EQ(resolve_profile_directory(ProfileLayout::Xdg, env),
                  std::filesystem::path("/home/me") / ".local/share" / "hummingbird")
            << "XDG_DATA_HOME=" << value;
    }
}

TEST(ProfilePathTest, XdgWithoutAnAbsoluteHomeHasNoProfile) {
    for (const char* home : {"", "me"}) {
        ProfileEnvironment env;
        env.home = home;
        env.local_app_data = "C:\\Users\\me\\AppData\\Local";
        EXPECT_TRUE(resolve_profile_directory(ProfileLayout::Xdg, env).empty()) << "HOME=" << home;
    }
}

TEST(ProfilePathTest, HbProfileDirWinsOnBothLayoutsAndIsUsedAsGiven) {
    // Portable use: a relative override is taken as given (it resolves against
    // the working directory, like every other HB_* path).
    for (const auto layout : {ProfileLayout::Windows, ProfileLayout::Xdg}) {
        ProfileEnvironment env;
        env.profile_override = "portable-profile";
        env.local_app_data = "C:\\Users\\me\\AppData\\Local";
        env.xdg_data_home = "/data/me";
        env.home = "/home/me";
        EXPECT_EQ(resolve_profile_directory(layout, env), std::filesystem::path("portable-profile"));
    }
}

// --- the process's own profile ----------------------------------------------

TEST(ProfilePathTest, PerStoreOverrideWinsOverTheProfileFolder) {
    const auto profile = fresh_profile("override");
    EnvVarGuard profile_dir("HB_PROFILE_DIR", profile.string());
    const auto elsewhere = (profile / "elsewhere.tsv").string();
    {
        EnvVarGuard cookies("HB_COOKIES_FILE", elsewhere);
        EXPECT_EQ(profile_path("cookies.tsv", "HB_COOKIES_FILE"), std::filesystem::path(elsewhere));
    }
    EXPECT_EQ(profile_path("cookies.tsv", "HB_COOKIES_FILE"), profile / "cookies.tsv");
}

TEST(ProfilePathTest, EveryStoreLivesInTheProfileFolder) {
    // The regression: each of these was `assets/config/...` under the asset
    // root, i.e. inside the install tree.
    const auto profile = fresh_profile("stores");
    EnvVarGuard profile_dir("HB_PROFILE_DIR", profile.string());
    EXPECT_EQ(CookieJar::default_path(), profile / "cookies.tsv");
    EXPECT_EQ(BookmarkStore::default_path(), profile / "bookmarks.tsv");
    EXPECT_EQ(IdentityPolicyStore::default_path(), profile / "identity.tsv");
    EXPECT_EQ(StorageManager::default_dir(), profile / "storage");
}

TEST(ProfilePathTest, ReadingDoesNotCreateTheFolderAndTheFirstWriteDoes) {
    const auto profile = fresh_profile("first-write");
    EnvVarGuard profile_dir("HB_PROFILE_DIR", profile.string());

    // Every store's read path, as the app runs them at startup and on first use.
    BookmarkStore bookmarks;
    CookieJar jar;
    const auto now = Hummingbird::Core::CookieTime{} + std::chrono::hours{24 * 365 * 50};
    jar.load_from(CookieJar::default_path(), now);
    IdentityPolicyStore identity;
    identity.load_from(IdentityPolicyStore::default_path());
    StorageManager storage;
    const auto origin = Origin::parse("https://example.dev/");
    ASSERT_TRUE(origin.has_value());
    storage.area_for(*origin);
    EXPECT_FALSE(std::filesystem::exists(profile)) << "reading created the profile folder";

    ASSERT_TRUE(jar.store_from_header("https://example.dev/", "kept=1; Max-Age=86400", now));
    EXPECT_EQ(jar.save_to(CookieJar::default_path(), now), 1u);
    EXPECT_TRUE(std::filesystem::exists(profile / "cookies.tsv"));
}

TEST(ProfilePathTest, WithNoProfileStorageNeverTouchesTheWorkingDirectory) {
    // An empty storage directory used to mean "the working directory": path_for
    // is dir / "<origin>.tsv", so a profile-less session would have read and
    // written site storage next to wherever the browser was started.
    EnvVarGuard profile_dir("HB_PROFILE_DIR", std::nullopt);
    EnvVarGuard local_app_data("LOCALAPPDATA", std::nullopt);
    EnvVarGuard xdg_data_home("XDG_DATA_HOME", std::nullopt);
    EnvVarGuard home("HOME", std::nullopt);
    ASSERT_TRUE(profile_directory().empty());
    ASSERT_TRUE(StorageManager::default_dir().empty());
    EXPECT_TRUE(CookieJar::default_path().empty());

    const auto origin = Origin::parse("https://hb-no-profile-test.invalid/");
    ASSERT_TRUE(origin.has_value());
    const auto stray = std::filesystem::current_path() / (origin->key() + ".tsv");
    {
        // A planted file where the old code would have looked.
        std::ofstream planted(stray, std::ios::binary | std::ios::trunc);
        planted << "HBSTORAGE\t1\nplanted\tvalue\n";
    }

    StorageManager storage;
    auto& area = storage.area_for(*origin);
    EXPECT_EQ(area.length(), 0u) << "read site storage from the working directory";
    EXPECT_TRUE(area.set_item("k", "v"));
    std::error_code ec;
    std::filesystem::remove(stray, ec);
    storage.save_origin(*origin);
    EXPECT_EQ(storage.save_all(), 0u);
    EXPECT_FALSE(std::filesystem::exists(stray)) << "wrote site storage into the working directory";
    std::filesystem::remove(stray, ec);
}

// --- non-ASCII folders (T-PROFILE-PATH-WIDE-ENV-1) ---------------------------
//
// On Windows `getenv` converts to the ANSI code page with best-fit
// substitution: LOCALAPPDATA under a user folder spelled with an r-caron came
// back spelled with a plain r, which is another directory -- nothing was
// saved, or it was saved under somebody else's name.

namespace {
using Hummingbird::Core::Utils::path_from_utf8;
using Hummingbird::Core::Utils::path_to_utf8;

const std::string kNonAsciiNames[] = {Hummingbird::Test::kLatin1Name, Hummingbird::Test::kCzechName,
                                      Hummingbird::Test::kNonBmpName};
}  // namespace

TEST(ProfilePathTest, EnvironmentValuesAreUtf8OnBothLayouts) {
    for (const std::string& name : kNonAsciiNames) {
        ProfileEnvironment windows;
        windows.local_app_data = "C:\\Users\\" + name + "\\AppData\\Local";
        EXPECT_EQ(resolve_profile_directory(ProfileLayout::Windows, windows),
                  path_from_utf8(windows.local_app_data) / "Hummingbird");

        ProfileEnvironment xdg;
        xdg.home = "/home/" + name;
        EXPECT_EQ(resolve_profile_directory(ProfileLayout::Xdg, xdg),
                  path_from_utf8(xdg.home) / ".local/share" / "hummingbird");

        ProfileEnvironment override_only;
        override_only.profile_override = "portable-" + name;
        const auto directory = resolve_profile_directory(ProfileLayout::Windows, override_only);
        EXPECT_EQ(path_to_utf8(directory), override_only.profile_override);
    }
}

TEST(ProfilePathTest, ANonAsciiProfileVariableIsReadExactly) {
    for (const std::string& name : kNonAsciiNames) {
        const auto profile = fresh_profile("non-ascii-env") / path_from_utf8(name);
        EnvVarGuard profile_dir("HB_PROFILE_DIR", path_to_utf8(profile));
        EXPECT_EQ(profile_directory(), profile);
        EXPECT_EQ(CookieJar::default_path(), profile / "cookies.tsv");

        // The per-store overrides are read the same way.
        const auto elsewhere = profile / path_from_utf8(name + ".tsv");
        EnvVarGuard cookies("HB_COOKIES_FILE", path_to_utf8(elsewhere));
        EXPECT_EQ(CookieJar::default_path(), elsewhere);
    }
}

// The platform's own variable, which is the one a real user's name is in.
TEST(ProfilePathTest, ANonAsciiPlatformFolderIsReadExactly) {
    const bool windows = Hummingbird::Core::Utils::native_profile_layout() == ProfileLayout::Windows;
    for (const std::string& name : kNonAsciiNames) {
        const auto base = fresh_profile("non-ascii-platform") / path_from_utf8(name);
        EnvVarGuard profile_dir("HB_PROFILE_DIR", std::nullopt);
        EnvVarGuard platform(windows ? "LOCALAPPDATA" : "XDG_DATA_HOME", path_to_utf8(base));
        EXPECT_EQ(profile_directory(), base / (windows ? "Hummingbird" : "hummingbird"));
    }
}

// End to end on the real filesystem: the stores create the folder that was
// named, with that name, and write into it.
TEST(ProfilePathTest, AProfileUnderANonAsciiFolderIsCreatedAndWritten) {
    const auto parent = fresh_profile("non-ascii-write");
    const auto profile = parent / path_from_utf8(Hummingbird::Test::kNonAsciiName);
    EnvVarGuard profile_dir("HB_PROFILE_DIR", path_to_utf8(profile));

    CookieJar jar;
    const auto now = Hummingbird::Core::CookieTime{} + std::chrono::hours{24 * 365 * 50};
    ASSERT_TRUE(jar.store_from_header("https://example.dev/", "kept=1; Max-Age=86400", now));
    EXPECT_EQ(jar.save_to(CookieJar::default_path(), now), 1u);

    BookmarkStore bookmarks;
    bookmarks.add("https://example.dev/", "Example");
    bookmarks.save();

    std::error_code ec;
    EXPECT_TRUE(std::filesystem::exists(profile / "cookies.tsv", ec));
    EXPECT_TRUE(std::filesystem::exists(profile / "bookmarks.tsv", ec));

    // Exactly one folder was created, and a directory listing spells it as asked
    // (a best-fitted or mojibake sibling would be a second, differently named one).
    int folders = 0;
    for (const auto& entry : std::filesystem::directory_iterator(parent, ec)) {
        ++folders;
        EXPECT_EQ(path_to_utf8(entry.path().filename()), Hummingbird::Test::kNonAsciiName);
    }
    EXPECT_EQ(folders, 1);

    BookmarkStore reloaded;
    ASSERT_FALSE(reloaded.entries().empty());
    EXPECT_EQ(reloaded.entries().back().url, "https://example.dev/");
}

// T-PROFILE-NO-PROFILE-GUARDS-1: with no profile there is no bookmarks file,
// and saving is a silent no-op rather than a failed open of "" on every change.
TEST(ProfilePathTest, WithNoProfileSavingBookmarksDoesNothing) {
    EnvVarGuard profile_dir("HB_PROFILE_DIR", std::nullopt);
    EnvVarGuard local_app_data("LOCALAPPDATA", std::nullopt);
    EnvVarGuard xdg_data_home("XDG_DATA_HOME", std::nullopt);
    EnvVarGuard home("HOME", std::nullopt);
    ASSERT_TRUE(BookmarkStore::default_path().empty());

    testing::internal::CaptureStderr();
    BookmarkStore bookmarks;
    bookmarks.add("https://example.dev/", "Example");
    bookmarks.save();
    const std::string log = testing::internal::GetCapturedStderr();
    EXPECT_EQ(log.find("could not write"), std::string::npos) << log;
}
