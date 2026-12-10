#pragma once

#include <cstdlib>
#include <string_view>

#include "core/utils/StringUtils.h"

namespace Hummingbird::Core::Utils {

// True when environment variable `name` is set to 1, true, yes or on (any
// case). Unset, empty or anything else is false -- so `HB_HEADLESS=0` really
// means off, unlike the `getenv(...) != nullptr` presence checks some debug
// flags use.
inline bool env_truthy(const char* name) {
    const char* value = std::getenv(name);
    if (!value || !value[0]) {
        return false;
    }
    const std::string_view view(value);
    return equals_ignore_case(view, "1") || equals_ignore_case(view, "true") || equals_ignore_case(view, "yes") ||
           equals_ignore_case(view, "on");
}

}  // namespace Hummingbird::Core::Utils
