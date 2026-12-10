#pragma once

#include <filesystem>

namespace Hummingbird::Test {

// The throwaway profile folder this test process uses instead of the user's
// real one (T-USER-PROFILE-DIR-1).
//
// TestProfile.cpp is compiled into every test binary. Before any test runs it
// points HB_PROFILE_DIR at a fresh, not-yet-created folder under the temp
// directory, unique to this process, and unsets the per-store overrides
// (HB_COOKIES_FILE, HB_BOOKMARKS_FILE, HB_IDENTITY_FILE, HB_STORAGE_DIR) so a
// value exported in the developer's shell cannot leak in either. The folder is
// removed when the process exits.
//
// Why it is needed: BrowserApp restores cookies and identity choices at
// construction and saves them at shutdown, and the app tests build a real
// BrowserApp. Before this, that read and REWROTE `assets/config/cookies.tsv`
// in whatever checkout the suite ran in -- for the main checkout, the user's
// real logins. With a per-user profile the same tests would have rewritten
// the real profile from any checkout.
//
// The guarantee is checked loudly: TestProfile.cpp also defines a test, so
// every binary that links it fails if any store resolves outside this folder.
const std::filesystem::path& suite_profile_directory();

}  // namespace Hummingbird::Test
