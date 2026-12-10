#include "core/platform_api/ResourceProviderFactory.h"

#include <SDL_filesystem.h>
#include <SDL_stdinc.h>

#include <memory>
#include <string>

#include "core/utils/PathEncoding.h"
#include "platform/resources/FileResourceProvider.h"

namespace Hummingbird {

ResourceProviderPtr create_resource_provider() {
    return std::make_unique<Hummingbird::Platform::FileResourceProvider>();
}

std::filesystem::path executable_directory() {
    // SDL_GetBasePath needs no SDL_Init and answers from the OS
    // (GetModuleFileNameW, /proc/self/exe, the bundle path) rather than from
    // argv[0], which is whatever the launcher typed. UTF-8, with a trailing
    // separator.
    char* base = SDL_GetBasePath();
    if (!base) {
        return {};
    }
    std::filesystem::path directory = Core::Utils::path_from_utf8(base);
    SDL_free(base);
    if (!directory.has_filename()) {
        directory = directory.parent_path();  // drop the trailing separator
    }
    return directory;
}

}  // namespace Hummingbird
