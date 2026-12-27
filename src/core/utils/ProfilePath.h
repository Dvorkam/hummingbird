#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace Hummingbird::Core::Utils {

// Where the browser keeps what it learns about its user: cookies, bookmarks,
// site storage and per-site identity choices (T-USER-PROFILE-DIR-1). These are
// the user's data, not the program's, so they live in a per-user folder that
// the operating system already restricts to that user, never in the install
// tree or the folder the demo site is served from (which is where
// `assets/config` put them).
//
// The profile directory is, first usable entry wins:
//   1. $HB_PROFILE_DIR, used as given (a relative value resolves against the
//      working directory, like every other HB_* path). For tests and portable
//      use.
//   2. Windows: %LOCALAPPDATA%\Hummingbird.
//      Elsewhere: $XDG_DATA_HOME/hummingbird, else $HOME/.local/share/hummingbird.
// A platform variable that is unset, empty or not absolute counts as missing
// (the XDG spec says to ignore a relative XDG_DATA_HOME). With nothing usable
// the result is EMPTY: there is no profile and nothing is persisted. It never
// falls back to the working directory or the asset tree, because a silent
// fallback is how user data ended up in `assets/config` in the first place.
//
// Resolution reads the environment and never touches the disk. The folder is
// created by whichever store first writes a file into it, not by reading.
enum class ProfileLayout { Windows, Xdg };

// The environment values resolution depends on, as read from the process (or
// supplied by a test, so both layouts are testable on either platform). UTF-8
// (PathEncoding.h): on Windows they are read from the wide environment, because
// `getenv` best-fits to the code page and a profile under a user folder
// spelled with an r-caron came back spelled with a plain r, a different folder
// (T-PROFILE-PATH-WIDE-ENV-1).
struct ProfileEnvironment {
    std::string profile_override;  // HB_PROFILE_DIR
    std::string local_app_data;    // LOCALAPPDATA (Windows layout)
    std::string xdg_data_home;     // XDG_DATA_HOME (XDG layout)
    std::string home;              // HOME (XDG layout fallback)
};

std::filesystem::path resolve_profile_directory(ProfileLayout layout, const ProfileEnvironment& environment);

// The layout of the platform this binary was built for.
ProfileLayout native_profile_layout();

// The current process's environment, read now (not cached, so a test that
// sets HB_PROFILE_DIR sees it).
ProfileEnvironment current_profile_environment();

// The running process's profile directory, or empty when there is none.
std::filesystem::path profile_directory();

// `name` (a relative path such as "cookies.tsv" or "storage") inside the
// profile. When `override_variable` names a set, non-empty environment
// variable, its value is returned instead: the per-store overrides
// (HB_COOKIES_FILE, HB_BOOKMARKS_FILE, HB_IDENTITY_FILE, HB_STORAGE_DIR)
// predate the profile folder and stay, being more specific than
// HB_PROFILE_DIR. Empty when there is no override and no profile.
std::filesystem::path profile_path(std::string_view name, const char* override_variable);

}  // namespace Hummingbird::Core::Utils
