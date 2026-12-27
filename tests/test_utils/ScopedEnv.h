#pragma once

#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

#include "core/utils/PathEncoding.h"

// Setting and restoring process environment variables in tests. One copy:
// AssetPath, Log, ProfilePath and the suite's own profile (TestProfile.cpp) all
// need it, and before this header two of them carried their own.
//
// Values are UTF-8, like every environment value the engine reads
// (PathEncoding.h). On Windows they are therefore written to the WIDE
// environment: the narrow `_putenv_s` would read the bytes in the ANSI code
// page and store mojibake.
namespace Hummingbird::Test {

inline void set_env_var(const char* name, const std::string& value) {
#ifdef _WIN32
    _wputenv_s(Core::Utils::utf8_to_wide(name).c_str(), Core::Utils::utf8_to_wide(value).c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

// On Windows `_putenv_s(name, "")` removes the variable, so set-to-empty and
// unset are the same thing there; every HB_* reader treats empty as unset.
inline void unset_env_var(const char* name) {
#ifdef _WIN32
    _wputenv_s(Core::Utils::utf8_to_wide(name).c_str(), L"");
#else
    unsetenv(name);
#endif
}

// Sets `name` to `value` (or unsets it, for std::nullopt) for its lifetime and
// restores the previous state afterwards.
class EnvVarGuard {
public:
    EnvVarGuard(const char* name, const std::optional<std::string>& value) : name_(name) {
#ifdef _WIN32
        // Empty and unset are one state on Windows (see unset_env_var).
        if (std::string current = Core::Utils::environment_variable(name_); !current.empty()) {
            previous_ = std::move(current);
        }
#else
        if (const char* current = std::getenv(name_)) {
            previous_ = current;
        }
#endif
        if (value) {
            set_env_var(name_, *value);
        } else {
            unset_env_var(name_);
        }
    }

    ~EnvVarGuard() {
        if (previous_) {
            set_env_var(name_, *previous_);
        } else {
            unset_env_var(name_);
        }
    }

    EnvVarGuard(const EnvVarGuard&) = delete;
    EnvVarGuard& operator=(const EnvVarGuard&) = delete;

private:
    const char* name_;
    std::optional<std::string> previous_;
};

}  // namespace Hummingbird::Test
