#pragma once

// Shared fixture for T-SVG-IMAGE-LOCAL-FILE-1: a real PNG on the local disk
// that an SVG `<image href>` must NOT be able to paint, and the same image as a
// `data:` URL that it still must. The PNG is one opaque red pixel, so "the
// local file was read" and "any pixel is opaque" are the same observation.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "core/platform_api/IImageDecoder.h"

namespace Hummingbird::Test {

inline constexpr unsigned char kRedPixelPng[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
    0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
    0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0x00, 0x05, 0x00, 0x01, 0xff,
    0x89, 0x99, 0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

// kRedPixelPng, base64.
inline constexpr std::string_view kRedPixelPngDataUrl =
    "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/"
    "iZk9HQAAAABJRU5ErkJggg==";

// Writes kRedPixelPng to `path` for the probe's lifetime.
class LocalPngProbe {
public:
    explicit LocalPngProbe(std::filesystem::path path) : m_path(std::move(path)) {
        std::ofstream out(m_path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(kRedPixelPng), sizeof(kRedPixelPng));
        m_written = static_cast<bool>(out);
    }
    ~LocalPngProbe() {
        std::error_code ec;
        std::filesystem::remove(m_path, ec);
    }
    LocalPngProbe(const LocalPngProbe&) = delete;
    LocalPngProbe& operator=(const LocalPngProbe&) = delete;

    bool written() const { return m_written; }
    const std::filesystem::path& path() const { return m_path; }

private:
    std::filesystem::path m_path;
    bool m_written = false;
};

// A 4x4 SVG whose only content is an `<image>` covering it. `href_attribute`
// is the full attribute text, e.g. `href="C:/x.png"`, so tests can vary the
// name, spacing and quoting as well as the value.
inline std::string svg_with_image(std::string_view href_attribute) {
    std::string svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
        "width=\"4\" height=\"4\"><image x=\"0\" y=\"0\" width=\"4\" height=\"4\" ";
    svg.append(href_attribute);
    svg.append("/></svg>");
    return svg;
}

inline bool has_opaque_pixel(const ImageBitmap& bitmap) {
    for (int y = 0; y < bitmap.height; ++y) {
        for (int x = 0; x < bitmap.width; ++x) {
            const size_t alpha =
                static_cast<size_t>(y) * static_cast<size_t>(bitmap.stride) + static_cast<size_t>(x) * 4 + 3;
            if (alpha < bitmap.pixels.size() && bitmap.pixels[alpha] != 0) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace Hummingbird::Test
