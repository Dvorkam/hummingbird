#include "core/utils/AssetLoader.h"

#include <fstream>
#include <iterator>

#include "core/utils/AssetPath.h"
#include "core/utils/Log.h"
#include "core/utils/PathEncoding.h"

namespace Hummingbird::Core::Utils {

namespace {
std::optional<std::string> load_asset_file(std::string_view resource_id, const char* label, bool log_missing) {
    // An asset id is always "assets/..." with no traversal, drive, colon or
    // backslash (is_asset_id). Anything else -- an absolute or drive path, a
    // UNC/SMB share ("//host", "\\host"), a full URL, "../", a bare relative
    // page path such as "Pictures/x.png" -- is refused before the filesystem is
    // consulted, so a page-controlled URL can never reach an arbitrary or
    // networked file. (T-SEC-URL-1: a page "//host/..." path probed as a local
    // file became a UNC/SMB request to an attacker-chosen host, causing a ~21s
    // stall on Windows. T-SEC-LOCAL-ASSET-PROBE-1: any other relative path was
    // looked up from the working directory and up to six of its parents.)
    if (!is_asset_id(resource_id)) {
        return std::nullopt;
    }

    auto path = resolve_asset_path(resource_id);
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file) {
        if (log_missing && label) {
            HB_LOG_WARN("[resource] missing " << label << " file: " << path_to_utf8(path));
        }
        return std::nullopt;
    }

    std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return contents;
}
}  // namespace

std::optional<std::string> load_asset_text(std::string_view resource_id, bool log_missing) {
    return load_asset_file(resource_id, "text", log_missing);
}

std::optional<std::string> load_asset_bytes(std::string_view resource_id, bool log_missing) {
    return load_asset_file(resource_id, "asset", log_missing);
}

}  // namespace Hummingbird::Core::Utils
