#pragma once

#include <filesystem>

#include "core/platform_api/IResourceProvider.h"

namespace Hummingbird {

ResourceProviderPtr create_resource_provider();

// The directory holding the running executable, or an empty path when the
// platform cannot say. main() hands it to Core::Utils::set_executable_directory
// so bundled assets are found next to the binary wherever it is started from
// (T-APP-ASSET-ROOT-1).
std::filesystem::path executable_directory();

}  // namespace Hummingbird
