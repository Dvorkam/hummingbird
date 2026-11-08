#pragma once

#include "layout/geometry/Geometry.h"

namespace Hummingbird::Engine {

// What one paint call needs to know: the viewport it paints into and the
// per-frame options. DocumentPipeline and DocumentRenderer both expose it as
// their `PaintContext`; it lives in its own header so DocumentPipeline.h can
// name it without pulling in the renderer. Settings that hold for a whole
// session rather than a frame (whether scroll thumbs are drawn) are not here:
// they are set once on the pipeline and survive navigation.
struct DocumentPaintContext {
    Layout::Rect viewport;
    bool debug_outlines = false;
    float scroll_y = 0.0f;
};

}  // namespace Hummingbird::Engine
