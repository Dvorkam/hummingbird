#include "core/utils/PathEncoding.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#include "core/utils/Utf8Utils.h"

namespace Hummingbird::Core::Utils {

namespace {

constexpr char16_t kReplacement = 0xFFFD;

bool is_high_surrogate(char16_t unit) {
    return unit >= 0xD800 && unit <= 0xDBFF;
}

bool is_low_surrogate(char16_t unit) {
    return unit >= 0xDC00 && unit <= 0xDFFF;
}

}  // namespace

#ifdef _WIN32
// wchar_t is a UTF-16 code unit on Windows; the copies below change the type,
// not the value.
std::wstring utf8_to_wide(std::string_view text) {
    const std::u16string units = utf8_to_utf16(text);
    return std::wstring(units.begin(), units.end());
}

std::string wide_to_utf8(std::wstring_view text) {
    return utf16_to_utf8(std::u16string(text.begin(), text.end()));
}
#endif

std::u16string utf8_to_utf16(std::string_view text) {
    std::u16string out;
    out.reserve(text.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        const Utf8Decoded decoded = decode_utf8(text, pos);
        pos += decoded.length;
        if (!decoded.valid) {
            out.push_back(kReplacement);
        } else if (decoded.code_point < 0x10000) {
            out.push_back(static_cast<char16_t>(decoded.code_point));
        } else {
            const std::uint32_t offset = static_cast<std::uint32_t>(decoded.code_point) - 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (offset >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (offset & 0x3FF)));
        }
    }
    return out;
}

std::string utf16_to_utf8(std::u16string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char16_t unit = text[i];
        if (is_high_surrogate(unit) && i + 1 < text.size() && is_low_surrogate(text[i + 1])) {
            const std::uint32_t high = static_cast<std::uint32_t>(unit) - 0xD800;
            const std::uint32_t low = static_cast<std::uint32_t>(text[i + 1]) - 0xDC00;
            append_utf8(out, 0x10000 + (high << 10) + low);
            ++i;
        } else if (unit == 0) {
            out.push_back('\0');  // append_utf8 would replace it; a NUL is itself in both encodings
        } else {
            append_utf8(out, unit);  // an unpaired surrogate comes out as U+FFFD
        }
    }
    return out;
}

std::filesystem::path path_from_utf8(std::string_view text) {
#ifdef _WIN32
    return std::filesystem::path(utf8_to_wide(text));  // native encoding: no conversion, nothing to throw
#else
    return std::filesystem::path(std::string(text));
#endif
}

std::string path_to_utf8(const std::filesystem::path& path) {
#ifdef _WIN32
    return wide_to_utf8(path.native());
#else
    return path.native();
#endif
}

std::string environment_variable(const char* name) {
    if (!name || !*name) return {};
#ifdef _WIN32
    // _wdupenv_s rather than _wgetenv: it hands back an allocation we own, so
    // another thread's _putenv cannot move the value under us.
    wchar_t* value = nullptr;
    std::size_t size = 0;
    if (_wdupenv_s(&value, &size, utf8_to_wide(name).c_str()) != 0 || !value) {
        return {};
    }
    std::string result = wide_to_utf8(value);
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
#endif
}

}  // namespace Hummingbird::Core::Utils
