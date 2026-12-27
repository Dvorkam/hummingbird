#pragma once

#include <memory>
#include <string>

#include "core/platform_api/IGraphicsContext.h"
#include "core/platform_api/IImageDecoder.h"

namespace Hummingbird {

// A graphics context that draws into memory instead of a window: the same
// renderer and text path the browser window uses, software-rasterized into a
// `width` x `height` pixel buffer, readable with IGraphicsContext::read_pixels.
// The headless screenshot draws through it so that no window — hidden or
// otherwise — is ever created, and a full-page capture is not limited by what
// the desktop will let a window be. Returns null if the buffer cannot be made.
std::unique_ptr<IGraphicsContext> create_offscreen_graphics_context(int width, int height);

// Writes a BGRA32 bitmap (the format read_pixels produces) to `path` as PNG.
// Returns an empty string on success, otherwise what went wrong.
std::string write_png_file(const ImageBitmap& image, const std::string& path);

}  // namespace Hummingbird
