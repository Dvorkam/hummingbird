#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Hummingbird::Core::Utils {

// Where Hummingbird's own bundled files (`assets/ua.css`, the fonts, icons, the
// demo site) and its `assets/config` data are found.
//
// An ASSET ID is a relative path that starts with "assets/" and has no ".."
// component, drive, colon or backslash. Anything else is refused: an empty
// path comes back and nothing on disk is consulted. Every internal caller
// passes such an id; a page-supplied path that reaches here (a relative image
// or font URL) is therefore never resolved against the user's files, which is
// the AssetPath half of T-SEC-LOCAL-ASSET-PROBE-1.
//
// An id is looked up under each of these roots in order, first hit wins:
//   1. $HB_ASSET_ROOT (explicit override);
//   2. $APPDIR/usr/share/hummingbird, then $APPDIR (the AppImage layout);
//   3. the executable's directory, once main() has called
//      set_executable_directory() (the Windows zip layout);
//   4. the current working directory, with NO walk up its parents. This is how
//      a development build (exe in build/Release, assets in the source tree)
//      finds its files today, so run it from the repository root.
// An id found under no root comes back unchanged (relative to the working
// directory), so a data file that does not exist yet can still be created.
//
// A path that is not relative (absolute, drive-relative "C:x", rooted, UNC) is
// refused unless it already points into the `assets/` tree of one of the roots
// (resolve_asset_path's own output, which the text renderer resolves a second
// time) or into downloaded_font_directory(), and has no ".." component. So no
// caller can reach outside the asset root, whatever string it is handed: a
// page's `@font-face src:url("C:/Windows/Fonts/comic.ttf")` comes back empty.
//
// Encoding: `asset_id` is UTF-8 and so is the string form of the result, on
// every platform (PathEncoding.h). It used to be `path.string()`, which on
// Windows is the ANSI code page and throws for a character outside it: the
// browser died at startup when unzipped into a folder named with one.
std::filesystem::path resolve_asset_path(std::string_view asset_id);
const std::string& resolve_asset_path_string(std::string_view asset_id);

// True when `path` is an asset id as defined above.
bool is_asset_id(std::string_view path);

// Records the directory holding the running executable (root 3).
//
// Contract: call it once, at startup, BEFORE any other thread runs. It
// re-resolves every cached entry in place, and resolve_asset_path_string
// hands out references to those cached strings; a thread reading one while
// this rewrites it would race. main() is the only production caller and calls
// it before anything is resolved. Tests may call it again while they are the
// only thread.
void set_executable_directory(const std::filesystem::path& directory);

// Where the engine writes web fonts it downloaded (under the OS temp
// directory). The only tree outside the asset root that resolve_asset_path
// accepts. DocumentResources writes there and computes the same path itself
// today; it should call this instead (filed with the stream).
std::filesystem::path downloaded_font_directory();

// The roots searched, in order, for messages that say where nothing was found.
std::vector<std::filesystem::path> asset_search_roots();

// The bundled files the engine cannot render a page without (`ua.css` and the
// default font faces), as asset ids, that resolve to no existing file under any
// root. Empty when all are present. Checked against the filesystem on every
// call, bypassing the cache, because it is the startup check that turns "no
// text, exit 0" into a loud failure (T-APP-ASSET-ROOT-1).
std::vector<std::string> missing_required_assets();

}  // namespace Hummingbird::Core::Utils
