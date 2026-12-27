// The offscreen graphics context and PNG writer behind the headless screenshot.
// Real adapters throughout — SDL's software renderer, Blend2D text, SDL_image's
// PNG encoder and decoder — because the thing under test is exactly the pixels
// those produce, and a double would certify whatever it was told to.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#include "core/GraphicsTypes.h"
#include "core/platform_api/IImageDecoder.h"
#include "core/platform_api/ImageDecoderFactory.h"
#include "core/platform_api/OffscreenGraphicsFactory.h"
#include "core/utils/AssetPath.h"

namespace {

using Hummingbird::Color;
using Hummingbird::ImageBitmap;

struct Rgb {
    int r, g, b;
};

// BGRA32 (and PRGB32, which is premultiplied BGRA: identical for the opaque
// pixels these tests read).
Rgb pixel_at(const ImageBitmap& image, int x, int y) {
    const std::size_t offset = static_cast<std::size_t>(y) * image.stride + static_cast<std::size_t>(x) * 4;
    return {image.pixels[offset + 2], image.pixels[offset + 1], image.pixels[offset + 0]};
}

void expect_rgb(const ImageBitmap& image, int x, int y, Rgb expected) {
    const Rgb actual = pixel_at(image, x, y);
    EXPECT_EQ(actual.r, expected.r) << "at " << x << "," << y;
    EXPECT_EQ(actual.g, expected.g) << "at " << x << "," << y;
    EXPECT_EQ(actual.b, expected.b) << "at " << x << "," << y;
}

}  // namespace

TEST(OffscreenGraphicsTest, ReadsBackWhatWasDrawnAtTheRequestedSize) {
    auto graphics = Hummingbird::create_offscreen_graphics_context(40, 30);
    ASSERT_NE(graphics, nullptr);
    graphics->set_viewport({0, 0, 40, 30});
    graphics->clear(Color{255, 255, 255, 255});
    graphics->fill_rect({10, 5, 10, 10}, Color{255, 0, 0, 255});

    ImageBitmap pixels;
    ASSERT_TRUE(graphics->read_pixels(pixels));
    EXPECT_EQ(pixels.width, 40);
    EXPECT_EQ(pixels.height, 30);
    EXPECT_EQ(pixels.format, Hummingbird::PixelFormat::BGRA32);
    expect_rgb(pixels, 12, 8, {255, 0, 0});
    expect_rgb(pixels, 2, 2, {255, 255, 255});
    expect_rgb(pixels, 39, 29, {255, 255, 255});
    EXPECT_EQ(pixels.pixels[3], 255) << "an opaque canvas reads back opaque";
}

TEST(OffscreenGraphicsTest, ReadBackIsTheWholeCanvasNotTheLastClip) {
    auto graphics = Hummingbird::create_offscreen_graphics_context(20, 20);
    ASSERT_NE(graphics, nullptr);
    graphics->set_viewport({0, 0, 20, 20});
    graphics->clear(Color{0, 0, 255, 255});
    graphics->set_viewport({0, 0, 5, 5});  // a narrow clip left behind by painting

    ImageBitmap pixels;
    ASSERT_TRUE(graphics->read_pixels(pixels));
    EXPECT_EQ(pixels.width, 20);
    EXPECT_EQ(pixels.height, 20);
    expect_rgb(pixels, 19, 19, {0, 0, 255});
}

TEST(OffscreenGraphicsTest, DrawsTextThroughTheSameFontPathAsTheWindow) {
    auto graphics = Hummingbird::create_offscreen_graphics_context(120, 40);
    ASSERT_NE(graphics, nullptr);
    graphics->set_viewport({0, 0, 120, 40});
    graphics->clear(Color{255, 255, 255, 255});
    Hummingbird::TextStyle style;
    style.font_path = Hummingbird::Core::Utils::resolve_asset_path_string("assets/fonts/Roboto-Regular.ttf");
    style.font_size = 24.0f;
    style.color = Color{0, 0, 0, 255};
    graphics->draw_text("HHH", 4.0f, 4.0f, style);

    ImageBitmap pixels;
    ASSERT_TRUE(graphics->read_pixels(pixels));
    int dark = 0;
    for (int y = 0; y < pixels.height; ++y) {
        for (int x = 0; x < pixels.width; ++x) {
            if (pixel_at(pixels, x, y).r < 64) ++dark;
        }
    }
    EXPECT_GT(dark, 50) << "the glyphs reached the offscreen canvas";
}

TEST(OffscreenGraphicsTest, PngRoundTripsThroughTheRealDecoder) {
    auto graphics = Hummingbird::create_offscreen_graphics_context(16, 8);
    ASSERT_NE(graphics, nullptr);
    graphics->set_viewport({0, 0, 16, 8});
    graphics->clear(Color{255, 255, 255, 255});
    graphics->fill_rect({0, 0, 8, 8}, Color{0, 128, 0, 255});
    ImageBitmap pixels;
    ASSERT_TRUE(graphics->read_pixels(pixels));

    const auto path = std::filesystem::temp_directory_path() / "hummingbird-offscreen-roundtrip.png";
    std::filesystem::remove(path);
    ASSERT_EQ(Hummingbird::write_png_file(pixels, path.string()), "");

    std::ifstream file(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    std::filesystem::remove(path);
    ASSERT_GT(bytes.size(), 8u);
    EXPECT_EQ(bytes.substr(1, 3), "PNG");

    auto decoder = Hummingbird::create_image_decoder();
    ASSERT_NE(decoder, nullptr);
    const auto decoded = decoder->decode(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->width, 16);
    EXPECT_EQ(decoded->height, 8);
    expect_rgb(*decoded, 3, 3, {0, 128, 0});
    expect_rgb(*decoded, 12, 3, {255, 255, 255});
}

TEST(OffscreenGraphicsTest, RefusesAnEmptyCanvasAndAMalformedBitmap) {
    EXPECT_EQ(Hummingbird::create_offscreen_graphics_context(0, 10), nullptr);
    ImageBitmap empty;
    EXPECT_NE(Hummingbird::write_png_file(empty, "unused.png"), "");
}

namespace {

// A "font" that is really an HTML error page, written where the engine keeps
// downloaded web fonts: the shape of a remote @font-face whose server
// answered 404 (S036).
std::string write_junk_font(const std::string& name) {
    const auto dir = std::filesystem::temp_directory_path() / "hummingbird" / "fonts";
    std::filesystem::create_directories(dir);
    const auto path = dir / name;
    std::ofstream(path, std::ios::binary) << "<html><body><h1>404 Not Found</h1></body></html>";
    return path.string();
}

int count_dark_pixels(const ImageBitmap& pixels) {
    int dark = 0;
    for (int y = 0; y < pixels.height; ++y) {
        for (int x = 0; x < pixels.width; ++x) {
            if (pixel_at(pixels, x, y).r < 64) ++dark;
        }
    }
    return dark;
}

}  // namespace

// T-FONT-FAILED-LOAD-FALLBACK-1: text whose font cannot be loaded used to
// measure zero wide and paint nothing. Chrome draws it in a fallback face; so
// do we, in the bundled default, and measuring agrees with painting.
TEST(OffscreenGraphicsTest, TextWhoseFontCannotLoadIsDrawnInTheDefaultFace) {
    const std::string unusable[] = {write_junk_font("brunel-fallback-junk.font"),
                                    std::string("assets/fonts/does-not-exist.ttf"), std::string()};
    Hummingbird::TextStyle reference;
    reference.font_path = Hummingbird::Core::Utils::resolve_asset_path_string(Hummingbird::kDefaultSansFont);
    reference.font_size = 24.0f;
    auto graphics = Hummingbird::create_offscreen_graphics_context(160, 40);
    ASSERT_NE(graphics, nullptr);
    const float expected_width = graphics->measure_text("Hello", reference).width;
    ASSERT_GT(expected_width, 0.0f);

    for (const std::string& font_path : unusable) {
        Hummingbird::TextStyle style = reference;
        style.font_path = font_path;
        style.color = Color{0, 0, 0, 255};
        EXPECT_FLOAT_EQ(graphics->measure_text("Hello", style).width, expected_width) << "'" << font_path << "'";

        graphics->set_viewport({0, 0, 160, 40});
        graphics->clear(Color{255, 255, 255, 255});
        graphics->draw_text("Hello", 4.0f, 4.0f, style);
        ImageBitmap pixels;
        ASSERT_TRUE(graphics->read_pixels(pixels));
        EXPECT_GT(count_dark_pixels(pixels), 50) << "no text painted for '" << font_path << "'";
    }
}

// Monospace text falls back to the monospace default, so a code block keeps
// its column widths.
TEST(OffscreenGraphicsTest, MonospaceTextFallsBackToTheMonospaceDefault) {
    auto graphics = Hummingbird::create_offscreen_graphics_context(40, 20);
    ASSERT_NE(graphics, nullptr);
    Hummingbird::TextStyle mono;
    mono.font_path = Hummingbird::Core::Utils::resolve_asset_path_string(Hummingbird::kDefaultMonospaceFont);
    mono.font_size = 20.0f;
    mono.monospace = true;
    Hummingbird::TextStyle broken = mono;
    broken.font_path = write_junk_font("brunel-fallback-junk-mono.font");

    const float mono_width = graphics->measure_text("iiii", mono).width;
    EXPECT_FLOAT_EQ(graphics->measure_text("iiii", broken).width, mono_width);
    Hummingbird::TextStyle sans = mono;
    sans.font_path = Hummingbird::Core::Utils::resolve_asset_path_string(Hummingbird::kDefaultSansFont);
    EXPECT_NE(graphics->measure_text("iiii", sans).width, mono_width) << "the check could not tell the faces apart";
}
