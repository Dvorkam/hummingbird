#pragma once

#include "core/platform_api/IGraphicsContext.h"
#include "engine/document/DocumentInputController.h"
#include "layout/geometry/Geometry.h"
#include "renderer/DisplayList.h"
#include "renderer/Painter.h"

namespace Hummingbird::Layout {
class RenderObject;
}

namespace Hummingbird::Engine {

class DocumentPainter {
public:
    void paint(const Layout::RenderObject* render_tree, IGraphicsContext& graphics, const Layout::Rect& viewport,
               bool debug_outlines, const DocumentInputController& input_controller);
    void invalidate_display_list();
    size_t display_list_generation() const { return display_list_generation_; }
    // Whether overlay scroll thumbs are painted (default true). A setting, not
    // a per-paint option: a change drops the retained list, so the reuse key
    // does not need to carry it.
    void set_scroll_indicators_visible(bool visible);
    bool scroll_indicators_visible() const { return scroll_indicators_visible_; }

private:
    bool can_reuse_display_list(const Layout::RenderObject* render_tree, const Layout::Rect& viewport,
                                bool debug_outlines, const Layout::Point& scroll_offset) const;

    Renderer::Painter painter_;
    Renderer::DisplayList display_list_;
    bool display_list_valid_ = false;
    const Layout::RenderObject* display_list_owner_ = nullptr;
    Layout::Rect display_list_viewport_{0, 0, 0, 0};
    Layout::Point display_list_scroll_offset_{0.0f, 0.0f};
    bool display_list_debug_outlines_ = false;
    bool scroll_indicators_visible_ = true;
    size_t display_list_generation_ = 0;
    size_t reuse_log_counter_ = 0;
};

}  // namespace Hummingbird::Engine
