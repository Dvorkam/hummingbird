#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace Hummingbird::Core::Utils {

// THE RULE: every narrow string in this codebase that names a file or holds an
// environment value is UTF-8, on every platform. A `std::filesystem::path`
// becomes such a string, and such a string becomes a path, ONLY through the
// two functions below, and the process environment is read ONLY through
// environment_variable(). Use the `std::error_code` overloads of every
// `std::filesystem` call.
//
// Why a rule and not a habit. On Windows the standard library's narrow
// conversions use the ANSI code page, not UTF-8:
//   - `path.string()` THROWS for a character the code page lacks, and returns
//     code-page bytes otherwise ("caf\xE9"), which SDL and Blend2D, who take
//     UTF-8, cannot open;
//   - `std::filesystem::path(std::string)` reads its argument in the code page,
//     so a UTF-8 "café" names a different file;
//   - `path(std::u8string)` and `path.u8string()` THROW on ill-formed input;
//   - `std::getenv` hands back a best-fit conversion: a profile under
//     `C:/Users/Dvořák` is read as `C:/Users/Dvorak`, another directory.
// Each of those was live at once in M10: the browser died with an uncaught
// exception when unzipped into a folder named `café`, and when %TEMP% held
// such a character and a page used a web font. The project builds without
// exception handling in mind (constitution 5.1), so a throwing conversion is a
// crash, and none of the functions here throws for any input.
//
// On POSIX a path is bytes and so is the environment: both functions copy the
// bytes unchanged and nothing is validated or converted.
//
// Path literals that are plain ASCII (`path / "assets"`) need no helper.

// The path named by UTF-8 `text`. Windows: ill-formed UTF-8 becomes U+FFFD
// (one per rejected byte), which names a file that does not exist rather than
// some other file.
std::filesystem::path path_from_utf8(std::string_view text);

// `path` as UTF-8, with the path's own separators. Windows: an unpaired
// surrogate (legal in an NTFS name, not in UTF-8) becomes U+FFFD.
std::string path_to_utf8(const std::filesystem::path& path);

// The value of environment variable `name` as UTF-8; empty when it is unset
// (or set to nothing, which Windows cannot tell apart). Read now, not cached.
// Windows reads the wide environment, so nothing is lost to the code page.
std::string environment_variable(const char* name);

// The two conversions the Windows half is made of, exposed because they are
// pure functions and therefore testable on every platform. Lossless for
// well-formed input; ill-formed input becomes U+FFFD as described above.
std::u16string utf8_to_utf16(std::string_view text);
std::string utf16_to_utf8(std::u16string_view text);

#ifdef _WIN32
// The same two for `wchar_t` text, which is UTF-16 on Windows only: for the
// few places that hold a string the OS handed over wide (the command line).
std::wstring utf8_to_wide(std::string_view text);
std::string wide_to_utf8(std::wstring_view text);
#endif

}  // namespace Hummingbird::Core::Utils
