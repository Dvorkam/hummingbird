#include "core/utils/AssetPath.h"

#include <filesystem>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/utils/PathEncoding.h"

namespace Hummingbird::Core::Utils {

namespace {

constexpr std::string_view kAssetPrefix = "assets/";

// The files without which a page renders with no UA defaults and no text.
constexpr std::string_view kRequiredAssets[] = {
    "assets/ua.css",
    "assets/fonts/Roboto-Regular.ttf",
    "assets/fonts/Roboto-Bold.ttf",
    "assets/fonts/Roboto-Italic.ttf",
    "assets/fonts/Roboto-BoldItalic.ttf",
    "assets/fonts/RobotoMono-Regular.ttf",
    "assets/fonts/RobotoMono-Bold.ttf",
    "assets/fonts/RobotoMono-Italic.ttf",
    "assets/fonts/RobotoMono-BoldItalic.ttf",
};

struct CachedAssetPath {
    std::filesystem::path path;
    std::string string;
};

// One lock for the cache and the executable directory, so a resolution never
// sees a half-updated root list.
std::mutex& state_mutex() {
    static std::mutex mutex;
    return mutex;
}

std::map<std::string, CachedAssetPath>& cache() {
    static std::map<std::string, CachedAssetPath> entries;
    return entries;
}

std::filesystem::path& executable_directory() {
    static std::filesystem::path directory;
    return directory;
}

std::vector<std::filesystem::path> search_roots_locked() {
    std::vector<std::filesystem::path> roots;
    if (const std::string asset_root = environment_variable("HB_ASSET_ROOT"); !asset_root.empty()) {
        roots.push_back(path_from_utf8(asset_root));
    }
    if (const std::string appdir = environment_variable("APPDIR"); !appdir.empty()) {
        roots.push_back(path_from_utf8(appdir) / "usr/share/hummingbird");
        roots.push_back(path_from_utf8(appdir));
    }
    if (!executable_directory().empty()) {
        roots.push_back(executable_directory());
    }
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    if (!ec) {
        roots.push_back(std::move(cwd));
    }
    return roots;
}

// Returns the first existing root/id, or nothing.
std::optional<std::filesystem::path> find_under_roots(const std::filesystem::path& id,
                                                      const std::vector<std::filesystem::path>& roots) {
    for (const auto& root : roots) {
        auto candidate = root / id;
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            return candidate.lexically_normal();
        }
    }
    return std::nullopt;
}

// True when `path` lies inside `tree`, compared component by component on the
// lexical form (no filesystem access, so a refused path never touches a share).
bool is_inside(const std::filesystem::path& path, const std::filesystem::path& tree) {
    const auto normal_tree = tree.lexically_normal();
    auto tree_it = normal_tree.begin();
    auto path_it = path.begin();
    for (; tree_it != normal_tree.end(); ++tree_it, ++path_it) {
        if (tree_it->empty() && std::next(tree_it) == normal_tree.end()) break;  // trailing separator
        if (path_it == path.end() || *path_it != *tree_it) return false;
    }
    return path_it != path.end();
}

// A path that is not relative (absolute, drive-relative "C:x", rooted "/x" or
// "\\host\share") is accepted only when it already points into the asset tree
// of one of the roots, which is what resolve_asset_path itself hands out (the
// text renderer resolves a font path that layout already resolved), or into
// the engine's downloaded-font cache. Anything else -- a page's
// `src:url("C:/Windows/Fonts/comic.ttf")`, a UNC share -- is refused.
bool is_trusted_non_relative_path(const std::filesystem::path& path, const std::vector<std::filesystem::path>& roots) {
    if (!path.is_absolute()) return false;  // "C:x" and "/x" on Windows: relative to an unknown directory
    for (const auto& part : path) {
        if (part == "..") return false;
    }
    if (is_inside(path, downloaded_font_directory())) return true;
    for (const auto& root : roots) {
        if (is_inside(path, root / "assets")) return true;
    }
    return false;
}

// The string half of every result is UTF-8 (PathEncoding.h): it is handed to
// Blend2D and SDL, which read file names as UTF-8, and comes back in here when
// the text renderer resolves an already-resolved font path.
CachedAssetPath resolve_uncached_locked(std::string_view asset_id) {
    std::filesystem::path id = path_from_utf8(asset_id);
    if (id.has_root_name() || id.has_root_directory()) {
        if (is_trusted_non_relative_path(id, search_roots_locked())) {
            return {id, path_to_utf8(id)};
        }
        return {};
    }
    if (!is_asset_id(asset_id)) {
        return {};
    }
    if (auto found = find_under_roots(id, search_roots_locked())) {
        return {*found, path_to_utf8(*found)};
    }
    return {id, path_to_utf8(id)};
}

}  // namespace

bool is_asset_id(std::string_view path) {
    if (path.size() <= kAssetPrefix.size() || path.substr(0, kAssetPrefix.size()) != kAssetPrefix) {
        return false;
    }
    // A colon would be a drive ("C:") or an NTFS stream; a backslash a second
    // separator that the "/"-based checks below cannot see.
    if (path.find_first_of(":\\") != std::string_view::npos) {
        return false;
    }
    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find('/', start);
        if (end == std::string_view::npos) end = path.size();
        if (path.substr(start, end - start) == "..") {
            return false;
        }
        start = end + 1;
    }
    return true;
}

namespace {

const CachedAssetPath& resolve_cached(std::string_view asset_id) {
    std::lock_guard<std::mutex> lock(state_mutex());
    auto [it, inserted] = cache().try_emplace(std::string(asset_id));
    if (inserted) {
        it->second = resolve_uncached_locked(asset_id);
    }
    return it->second;
}

}  // namespace

std::filesystem::path resolve_asset_path(std::string_view asset_id) {
    return resolve_cached(asset_id).path;
}

const std::string& resolve_asset_path_string(std::string_view asset_id) {
    return resolve_cached(asset_id).string;
}

void set_executable_directory(const std::filesystem::path& directory) {
    std::lock_guard<std::mutex> lock(state_mutex());
    executable_directory() = directory;
    // Re-resolve in place rather than clearing: callers hold references to the
    // cached strings (resolve_asset_path_string returns one), and assigning to
    // an entry keeps its address.
    for (auto& [id, entry] : cache()) {
        entry = resolve_uncached_locked(id);
    }
}

std::filesystem::path downloaded_font_directory() {
    std::error_code ec;
    auto temp = std::filesystem::temp_directory_path(ec);
    if (ec) return {};
    return temp / "hummingbird" / "fonts";
}

std::vector<std::filesystem::path> asset_search_roots() {
    std::lock_guard<std::mutex> lock(state_mutex());
    return search_roots_locked();
}

std::vector<std::string> missing_required_assets() {
    std::lock_guard<std::mutex> lock(state_mutex());
    const auto roots = search_roots_locked();
    std::vector<std::string> missing;
    for (std::string_view id : kRequiredAssets) {
        if (!find_under_roots(std::filesystem::path(id), roots)) {
            missing.emplace_back(id);
        }
    }
    return missing;
}

}  // namespace Hummingbird::Core::Utils
