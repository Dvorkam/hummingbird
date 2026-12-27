// The offscreen half of the graphics port: an SDLGraphicsContext whose
// renderer draws into a memory surface rather than a window, plus the PNG
// writer the headless screenshot hands its read-back to.
//
// It reuses SDLGraphicsContext unchanged, so a screenshot goes through the
// exact text, image and clip code the window does. The only difference is the
// target: SDL's software renderer over an SDL_Surface, which needs no video
// subsystem, no window and no desktop, and is not capped at the screen size.

#include <SDL_error.h>
#include <SDL_hints.h>
#include <SDL_image.h>
#include <SDL_pixels.h>
#include <SDL_render.h>
#include <SDL_surface.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <ostream>
#include <string>

#include "core/platform_api/OffscreenGraphicsFactory.h"
#include "core/utils/Log.h"
#include "platform/graphics/SDLGraphicsContext.h"

namespace Hummingbird::Platform {
namespace {

class SDLOffscreenGraphicsContext final : public SDLGraphicsContext {
public:
    SDLOffscreenGraphicsContext(SDL_Surface* surface, SDL_Renderer* renderer)
        : SDLGraphicsContext(renderer), surface_(surface), renderer_(renderer) {}

    ~SDLOffscreenGraphicsContext() override {
        // Textures first, while the renderer that owns them still exists — the
        // order BrowserApp::shutdown keeps for the window, for the same reason.
        release_gpu_resources();
        SDL_DestroyRenderer(renderer_);
        SDL_FreeSurface(surface_);
    }

    SDLOffscreenGraphicsContext(const SDLOffscreenGraphicsContext&) = delete;
    SDLOffscreenGraphicsContext& operator=(const SDLOffscreenGraphicsContext&) = delete;

private:
    SDL_Surface* surface_;
    SDL_Renderer* renderer_;
};

}  // namespace
}  // namespace Hummingbird::Platform

namespace Hummingbird {

std::unique_ptr<IGraphicsContext> create_offscreen_graphics_context(int width, int height) {
    if (width <= 0 || height <= 0) return nullptr;
    // XRGB rather than ARGB: a page is composited onto an opaque canvas, and a
    // target without alpha makes read-back report 255 instead of whatever the
    // last blend left in the alpha byte.
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_RGB888);
    if (!surface) {
        HB_LOG_ERROR("[platform] offscreen surface " << width << "x" << height << " failed: " << SDL_GetError());
        return nullptr;
    }
    // Same filtering the window sets before creating its renderer, so an
    // upscaled image smooths identically in a screenshot and on screen.
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(surface);
    if (!renderer) {
        HB_LOG_ERROR("[platform] offscreen software renderer failed: " << SDL_GetError());
        SDL_FreeSurface(surface);
        return nullptr;
    }
    return std::make_unique<Platform::SDLOffscreenGraphicsContext>(surface, renderer);
}

std::string write_png_file(const ImageBitmap& image, const std::string& path) {
    if (image.width <= 0 || image.height <= 0 || image.format != PixelFormat::BGRA32 ||
        image.pixels.size() < static_cast<size_t>(image.stride) * static_cast<size_t>(image.height)) {
        return "not a BGRA32 bitmap";
    }
    // Wraps the caller's pixels without copying; SDL never writes through it.
    SDL_Surface* surface =
        SDL_CreateRGBSurfaceWithFormatFrom(const_cast<std::uint8_t*>(image.pixels.data()), image.width, image.height,
                                           32, image.stride, SDL_PIXELFORMAT_BGRA32);
    if (!surface) return std::string("SDL_CreateRGBSurfaceWithFormatFrom: ") + SDL_GetError();
    const int result = IMG_SavePNG(surface, path.c_str());
    SDL_FreeSurface(surface);
    if (result != 0) return std::string("IMG_SavePNG: ") + SDL_GetError();
    return {};
}

}  // namespace Hummingbird
