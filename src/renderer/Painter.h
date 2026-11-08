#pragma once

#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/geometry/Geometry.h"

namespace Hummingbird {
class IGraphicsContext;
namespace Layout {
class RenderObject;
}  // namespace Layout
}  // namespace Hummingbird

namespace Hummingbird::Renderer {

struct PaintOptions {
    bool debug_outlines = false;
    Layout::Rect viewport{0, 0, 0, 0};
    // Story 10.2.3's overlay scroll thumbs. Off for a headless capture with
    // `--hide-scrollbars`, so the shot compares with a reference browser's.
    bool scroll_indicators = true;
};

class Painter {
public:
    void paint(const Layout::RenderObject& root, IGraphicsContext& context,
               const PaintOptions& options = PaintOptions{});
};

}  // namespace Hummingbird::Renderer
