#include "engine/document/DocumentPainter.h"

#include "core/utils/Log.h"
#include "layout/RenderObject.h"

namespace Hummingbird::Engine {

namespace {
bool rect_equals(const Layout::Rect& a, const Layout::Rect& b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}
}  // namespace

void DocumentPainter::paint(const Layout::RenderObject* render_tree, IGraphicsContext& graphics,
                            const Layout::Rect& viewport, bool debug_outlines,
                            const DocumentInputController& input_controller) {
    if (!render_tree) return;
    // The document's scroll position is a property of the tree since story
    // 10.2.1.1; the display list is still keyed on it, because a list recorded at
    // one offset cannot be replayed at another.
    const Layout::Point scroll_offset = render_tree->scroll_offset();

    graphics.set_viewport(viewport);

    const bool can_reuse = can_reuse_display_list(render_tree, viewport, debug_outlines, scroll_offset);
    if (!can_reuse) {
        display_list_.clear();
        reuse_log_counter_ = 0;

        Renderer::PaintOptions opts;
        opts.debug_outlines = debug_outlines;
        opts.viewport = viewport;
        opts.scroll_indicators = scroll_indicators_visible_;

        Renderer::DisplayListRecorder recorder(display_list_, graphics);
        painter_.paint(*render_tree, recorder, opts);

        display_list_valid_ = true;
        ++display_list_generation_;
        display_list_owner_ = render_tree;
        display_list_viewport_ = viewport;
        display_list_scroll_offset_ = scroll_offset;
        display_list_debug_outlines_ = debug_outlines;
    } else {
        ++reuse_log_counter_;
        // Reuse can happen every frame (for example animated images); throttle logs
        // so debug sessions stay readable and do not look like a stuck load.
        if (reuse_log_counter_ <= 3 || (reuse_log_counter_ % 120) == 0) {
            HB_LOG_DEBUG("[perf] display list reused commands=" << display_list_.size()
                                                                << " count=" << reuse_log_counter_);
        }
    }

    display_list_.replay(graphics);
    input_controller.paint_controls(render_tree, graphics, viewport, scroll_offset.y, false);
}

void DocumentPainter::set_scroll_indicators_visible(bool visible) {
    if (visible == scroll_indicators_visible_) return;
    scroll_indicators_visible_ = visible;
    invalidate_display_list();
}

void DocumentPainter::invalidate_display_list() {
    display_list_valid_ = false;
    display_list_owner_ = nullptr;
    reuse_log_counter_ = 0;
}

bool DocumentPainter::can_reuse_display_list(const Layout::RenderObject* render_tree, const Layout::Rect& viewport,
                                             bool debug_outlines, const Layout::Point& scroll_offset) const {
    if (!display_list_valid_) {
        return false;
    }
    if (display_list_owner_ != render_tree) {
        return false;
    }
    if (!rect_equals(display_list_viewport_, viewport)) {
        return false;
    }
    if (display_list_scroll_offset_.x != scroll_offset.x || display_list_scroll_offset_.y != scroll_offset.y) {
        return false;
    }
    if (display_list_debug_outlines_ != debug_outlines) {
        return false;
    }
    return true;
}

}  // namespace Hummingbird::Engine
