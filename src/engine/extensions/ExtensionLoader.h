#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/extensions/ExtensionManifest.h"

namespace Hummingbird::Engine {

struct ExtensionLoadError {
    std::string message;
    std::filesystem::path path;
};

struct LoadedExtension {
    ExtensionManifest manifest;
    std::filesystem::path root_dir;
    std::filesystem::path manifest_path;
    std::filesystem::path background_entry_path;
};

// Uses `HB_EXTENSIONS_DIR` if set, otherwise resolves `assets/extensions` via AssetPath.
std::filesystem::path default_extensions_root();

// Resolves a file a manifest names (`relative`, the value of manifest field
// `field`) inside the extension's `root_dir`. nullopt when it is empty,
// rooted, escapes the root, or is not an existing regular file; the reason is
// appended to `errors` when given. EVERY manifest-named path goes through this:
// rule_resources once skipped it and could read any file on disk.
std::optional<std::filesystem::path> resolve_extension_file(const std::filesystem::path& root_dir,
                                                            const std::string& relative, std::string_view field,
                                                            std::vector<ExtensionLoadError>* errors);

// The whole file as bytes, or nullopt when it cannot be opened.
std::optional<std::string> read_extension_file(const std::filesystem::path& path);

// Discovers extensions as subdirectories under `root_dir` and loads their manifest.
// Returns only successfully loaded extensions; errors (if requested) are appended to `errors`.
std::vector<LoadedExtension> load_extensions_from_root(const std::filesystem::path& root_dir,
                                                       std::vector<ExtensionLoadError>* errors);

}  // namespace Hummingbird::Engine
