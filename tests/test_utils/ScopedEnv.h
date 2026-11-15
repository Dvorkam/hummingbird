#pragma once

#include <cstdlib>
#include <optional>
#include <string>

// Setting and restoring process environment variables in tests. One copy:
// AssetPath, Log, ProfilePath and the suite's own profile (TestProfile.cpp) all
// need it, and before this header two of them carried their own.
namespace Hummingbird::Test {

inline void set_env_var(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

// On Windows `_putenv_s(name, "")` removes the variable, so set-to-empty and
// unset are the same thing there; every HB_* reader treats empty as unset.
inline void unset_env_var(const char* name) {
#ifdef _WIN32
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}

// Sets `name` to `value` (or unsets it, for std::nullopt) for its lifetime and
// restores the previous state afterwards.
class EnvVarGuard {
public:
    EnvVarGuard(const char* name, const std::optional<std::string>& value) : name_(name) {
        if (const char* current = std::getenv(name_)) {
            previous_ = current;
        }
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
