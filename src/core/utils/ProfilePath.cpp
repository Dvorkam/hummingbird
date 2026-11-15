#include "core/utils/ProfilePath.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace Hummingbird::Core::Utils {

namespace {

constexpr const char* kProfileOverrideVariable = "HB_PROFILE_DIR";
constexpr std::string_view kWindowsFolderName = "Hummingbird";
constexpr std::string_view kXdgFolderName = "hummingbird";
constexpr std::string_view kXdgDataHomeDefault = ".local/share";

std::string env_or_empty(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

bool is_separator(char c) {
    return c == '/' || c == '\\';
}

// Decided on the string, per layout, rather than with path::is_absolute(),
// which answers for the platform the binary runs on: "/home/me" is not
// absolute to a Windows build and "C:\Users" is not to a Linux one, and the
// tests resolve both layouts on both.
bool is_absolute_for(ProfileLayout layout, std::string_view value) {
    if (layout == ProfileLayout::Xdg) {
        return !value.empty() && value.front() == '/';
    }
    const bool drive_rooted = value.size() >= 3 &&
                              ((value[0] >= 'A' && value[0] <= 'Z') || (value[0] >= 'a' && value[0] <= 'z')) &&
                              value[1] == ':' && is_separator(value[2]);
    const bool unc = value.size() >= 2 && is_separator(value[0]) && is_separator(value[1]);
    return drive_rooted || unc;
}

}  // namespace

std::filesystem::path resolve_profile_directory(ProfileLayout layout, const ProfileEnvironment& environment) {
    if (!environment.profile_override.empty()) {
        return std::filesystem::path(environment.profile_override);
    }
    if (layout == ProfileLayout::Windows) {
        if (is_absolute_for(layout, environment.local_app_data)) {
            return std::filesystem::path(environment.local_app_data) / kWindowsFolderName;
        }
        return {};
    }
    if (is_absolute_for(layout, environment.xdg_data_home)) {
        return std::filesystem::path(environment.xdg_data_home) / kXdgFolderName;
    }
    if (is_absolute_for(layout, environment.home)) {
        return std::filesystem::path(environment.home) / kXdgDataHomeDefault / kXdgFolderName;
    }
    return {};
}

ProfileLayout native_profile_layout() {
#ifdef _WIN32
    return ProfileLayout::Windows;
#else
    return ProfileLayout::Xdg;
#endif
}

ProfileEnvironment current_profile_environment() {
    ProfileEnvironment environment;
    environment.profile_override = env_or_empty(kProfileOverrideVariable);
    environment.local_app_data = env_or_empty("LOCALAPPDATA");
    environment.xdg_data_home = env_or_empty("XDG_DATA_HOME");
    environment.home = env_or_empty("HOME");
    return environment;
}

std::filesystem::path profile_directory() {
    return resolve_profile_directory(native_profile_layout(), current_profile_environment());
}

std::filesystem::path profile_path(std::string_view name, const char* override_variable) {
    if (override_variable) {
        if (std::string configured = env_or_empty(override_variable); !configured.empty()) {
            return std::filesystem::path(configured);
        }
    }
    auto directory = profile_directory();
    if (directory.empty()) {
        return {};
    }
    return directory / name;
}

}  // namespace Hummingbird::Core::Utils
