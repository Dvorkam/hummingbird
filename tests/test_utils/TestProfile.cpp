#include "test_utils/TestProfile.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <random>
#include <sstream>
#include <string>

#include "core/BookmarkStore.h"
#include "core/net/CookieJar.h"
#include "core/net/IdentityPolicyStore.h"
#include "core/net/StorageManager.h"
#include "core/utils/PathEncoding.h"
#include "core/utils/ProfilePath.h"
#include "test_utils/ScopedEnv.h"

namespace Hummingbird::Test {

namespace {

constexpr const char* kPerStoreOverrides[] = {
    "HB_COOKIES_FILE",
    "HB_BOOKMARKS_FILE",
    "HB_IDENTITY_FILE",
    "HB_STORAGE_DIR",
};

std::filesystem::path unique_profile_directory() {
    std::random_device device;
    std::ostringstream name;
    name << "hummingbird-test-profile-" << std::hex << device() << device();
    std::error_code ec;
    return std::filesystem::temp_directory_path(ec) / name.str();
}

class SuiteProfile {
public:
    SuiteProfile() : directory_(unique_profile_directory()) {
        set_env_var("HB_PROFILE_DIR", Core::Utils::path_to_utf8(directory_));
        for (const char* name : kPerStoreOverrides) {
            unset_env_var(name);
        }
    }

    ~SuiteProfile() {
        std::error_code ec;
        std::filesystem::remove_all(directory_, ec);
    }

    SuiteProfile(const SuiteProfile&) = delete;
    SuiteProfile& operator=(const SuiteProfile&) = delete;

    const std::filesystem::path& directory() const { return directory_; }

private:
    std::filesystem::path directory_;
};

SuiteProfile& suite_profile() {
    static SuiteProfile profile;
    return profile;
}

// Installs the profile during static initialisation, before main() and so
// before any test (or anything a test constructs) can resolve a profile path.
[[maybe_unused]] const bool kSuiteProfileInstalled = (suite_profile(), true);

}  // namespace

const std::filesystem::path& suite_profile_directory() {
    return suite_profile().directory();
}

}  // namespace Hummingbird::Test

// Compiled into every test binary, so each one fails on its own if any store
// would read or write outside the throwaway profile.
TEST(SuiteProfileTest, EveryStoreResolvesIntoTheSuitesThrowawayProfile) {
    namespace Core = Hummingbird::Core;
    namespace Utils = Hummingbird::Core::Utils;
    const auto& suite = Hummingbird::Test::suite_profile_directory();
    ASSERT_FALSE(suite.empty());
    EXPECT_EQ(Utils::profile_directory(), suite);

    const std::filesystem::path store_paths[] = {
        Core::CookieJar::default_path(),
        Core::BookmarkStore::default_path(),
        Core::IdentityPolicyStore::default_path(),
        Core::StorageManager::default_dir(),
    };
    for (const auto& path : store_paths) {
        EXPECT_EQ(path.parent_path(), suite) << path.string() << " is outside the suite's profile";
    }

    // And the suite's folder is not the user's real profile.
    auto environment = Utils::current_profile_environment();
    environment.profile_override.clear();
    const auto real = Utils::resolve_profile_directory(Utils::native_profile_layout(), environment);
    EXPECT_NE(real, suite);
}
