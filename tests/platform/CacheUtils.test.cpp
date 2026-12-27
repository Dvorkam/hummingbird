#include "platform/graphics/CacheUtils.h"

#include <SDL_error.h>
#include <SDL_pixels.h>
#include <SDL_render.h>
#include <SDL_surface.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <unordered_map>

#include "core/ResourceRef.h"
#include "core/platform_api/IImageDecoder.h"
#include "platform/graphics/SDLGraphicsContext.h"

namespace {

struct Entry {
    size_t last_used = 0;
};

}  // namespace

TEST(CacheUtilsTest, FindsOldestEntryByLastUsed) {
    std::unordered_map<int, Entry> entries;
    entries[1] = Entry{5};
    entries[2] = Entry{3};
    entries[3] = Entry{7};

    auto it =
        Hummingbird::Platform::CacheUtils::find_lru_entry(entries, [](const Entry& entry) { return entry.last_used; });
    ASSERT_NE(it, entries.end());
    EXPECT_EQ(it->first, 2);
}

TEST(CacheUtilsTest, ReturnsEndForEmptyMap) {
    std::unordered_map<int, Entry> entries;
    auto it =
        Hummingbird::Platform::CacheUtils::find_lru_entry(entries, [](const Entry& entry) { return entry.last_used; });
    EXPECT_EQ(it, entries.end());
}

// --- SDLGraphicsContext's texture cache -------------------------------------
//
// Driven through SDL's software renderer into a plain surface, so the REAL
// cache and the real upload run and the assertion is on the pixels that came
// out, not on a recording double that has no cache to get wrong.

namespace {

constexpr int kSide = 4;

// Resolves every handle to whichever bitmap `current` points at, the way the
// resource store resolves an animated image's ref to its current frame.
class SwitchableResolver final : public Hummingbird::IResourceResolver {
public:
    const Hummingbird::ImageBitmap* resolve_image(Hummingbird::ResourceRef /*ref*/) const override { return current; }
    const Hummingbird::ImageBitmap* current = nullptr;
};

Hummingbird::ImageBitmap solid_bitmap(std::uint8_t blue, std::uint8_t green, std::uint8_t red) {
    Hummingbird::ImageBitmap bitmap;
    bitmap.width = kSide;
    bitmap.height = kSide;
    bitmap.stride = kSide * 4;
    bitmap.format = Hummingbird::PixelFormat::BGRA32;
    for (int i = 0; i < kSide * kSide; ++i) {
        bitmap.pixels.insert(bitmap.pixels.end(), {blue, green, red, 255});
    }
    return bitmap;
}

class SoftwareTarget {
public:
    SoftwareTarget()
        : surface_(SDL_CreateRGBSurfaceWithFormat(0, kSide, kSide, 32, SDL_PIXELFORMAT_BGRA32)),
          renderer_(surface_ ? SDL_CreateSoftwareRenderer(surface_) : nullptr) {}
    ~SoftwareTarget() {
        if (renderer_) SDL_DestroyRenderer(renderer_);
        if (surface_) SDL_FreeSurface(surface_);
    }
    SoftwareTarget(const SoftwareTarget&) = delete;
    SoftwareTarget& operator=(const SoftwareTarget&) = delete;

    SDL_Renderer* renderer() const { return renderer_; }

    // BGRA of the centre pixel, read back through the renderer so any batched
    // draws are flushed first.
    std::array<std::uint8_t, 4> centre_pixel() const {
        std::array<std::uint8_t, kSide * kSide * 4> pixels{};
        SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_BGRA32, pixels.data(), kSide * 4);
        const size_t offset = (static_cast<size_t>(kSide / 2) * kSide + kSide / 2) * 4;
        return {pixels[offset], pixels[offset + 1], pixels[offset + 2], pixels[offset + 3]};
    }

private:
    SDL_Surface* surface_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
};

}  // namespace

// An animated image is ONE resource whose ref resolves to a different frame
// on every advance, and every frame has the same size. Keying the texture
// cache on the ref and the size alone served the first frame's texture for
// every later frame: every animated GIF froze on screen, while the store,
// the display list and the repaint all did their jobs.
TEST(SDLGraphicsContextImageCacheTest, AnimatedFramesUnderOneRefDrawTheirOwnPixels) {
    SoftwareTarget target;
    ASSERT_NE(target.renderer(), nullptr) << SDL_GetError();

    const auto red_frame = solid_bitmap(0, 0, 255);
    const auto blue_frame = solid_bitmap(255, 0, 0);
    SwitchableResolver resolver;
    Hummingbird::Platform::SDLGraphicsContext context(target.renderer());
    context.set_resource_resolver(&resolver);
    context.set_text_cache_owner(1);  // owner 0 never caches; a tab paints as non-zero
    const Hummingbird::ResourceRef animation{1, 1};
    const Hummingbird::Layout::Rect dest{0.0f, 0.0f, static_cast<float>(kSide), static_cast<float>(kSide)};

    resolver.current = &red_frame;
    context.draw_image(animation, dest);
    EXPECT_EQ(target.centre_pixel(), (std::array<std::uint8_t, 4>{0, 0, 255, 255}));

    resolver.current = &blue_frame;
    context.draw_image(animation, dest);
    EXPECT_EQ(target.centre_pixel(), (std::array<std::uint8_t, 4>{255, 0, 0, 255}))
        << "the second frame drew the first frame's cached texture";

    context.release_gpu_resources();
}

// The repeat draw of an unchanged frame goes through the cached texture and
// still paints that frame.
TEST(SDLGraphicsContextImageCacheTest, SameFrameUnderOneRefStillDraws) {
    SoftwareTarget target;
    ASSERT_NE(target.renderer(), nullptr) << SDL_GetError();

    const auto green_frame = solid_bitmap(0, 255, 0);
    SwitchableResolver resolver;
    resolver.current = &green_frame;
    Hummingbird::Platform::SDLGraphicsContext context(target.renderer());
    context.set_resource_resolver(&resolver);
    context.set_text_cache_owner(1);
    const Hummingbird::Layout::Rect dest{0.0f, 0.0f, static_cast<float>(kSide), static_cast<float>(kSide)};

    context.draw_image(Hummingbird::ResourceRef{1, 1}, dest);
    context.draw_image(Hummingbird::ResourceRef{1, 1}, dest);
    EXPECT_EQ(target.centre_pixel(), (std::array<std::uint8_t, 4>{0, 255, 0, 255}));

    context.release_gpu_resources();
}
