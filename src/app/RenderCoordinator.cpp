#include "app/RenderCoordinator.h"

#include "app/BrowserChrome.h"
#include "app/TabController.h"
#include "core/platform_api/IWindow.h"
#include "core/utils/EnvFlags.h"
#include "core/utils/Log.h"
#include "engine/tab/Tab.h"

namespace Hummingbird::App {

namespace {
constexpr Color kClearColor{255, 255, 255, 255};

bool render_loop_debug_enabled() {
    return Core::Utils::env_truthy("HB_DEBUG_RENDER_LOOP");
}
}  // namespace

void RenderCoordinator::render_if_needed() {
    if (!graphics_ || !window_ || (!document_dirty_ && !chrome_dirty_ && !controls_dirty_)) return;

    if (render_loop_debug_enabled()) {
        static int render_log_count = 0;
        ++render_log_count;
        if (render_log_count <= 30 || (render_log_count % 120) == 0) {
            HB_LOG_INFO("[render-debug] frame count=" << render_log_count << " document_dirty=" << document_dirty_
                                                      << " chrome_dirty=" << chrome_dirty_ << " controls_dirty="
                                                      << controls_dirty_ << " cache_valid=" << document_cache_valid_);
        }
    }

    auto [win_w, win_h] = window_->get_size();
    auto& active_tab = tabs_.ensure_active_tab();

    Hummingbird::Layout::Rect full{0, 0, static_cast<float>(win_w), static_cast<float>(win_h)};
    graphics_->set_viewport(full);
    const auto viewport = chrome_.content_viewport(win_w, win_h);
    if (!document_cache_valid_) {
        document_dirty_ = true;
    }
    if (document_dirty_) {
        document_cache_valid_ = false;
        if (graphics_->begin_document_cache(full)) {
            active_tab.paint(*graphics_, viewport, debug_outlines_);
            graphics_->end_document_cache();
            document_cache_valid_ = true;
        } else {
            graphics_->clear(kClearColor);
            graphics_->set_text_cache_owner(0);
            chrome_.url_bar().draw(*graphics_, win_w);
            chrome_.draw_tab_strip(*graphics_, win_w, chrome_.url_bar().height(), tabs_.manager());
            active_tab.paint(*graphics_, viewport, debug_outlines_);
            graphics_->present();
            document_dirty_ = false;
            chrome_dirty_ = false;
            controls_dirty_ = false;
            return;
        }
    }

    graphics_->clear(kClearColor);
    if (document_cache_valid_) {
        graphics_->draw_document_cache();
    }
    graphics_->set_viewport(full);
    graphics_->set_text_cache_owner(0);
    chrome_.url_bar().draw(*graphics_, win_w);
    chrome_.draw_tab_strip(*graphics_, win_w, chrome_.url_bar().height(), tabs_.manager());
    if (!document_dirty_ && controls_dirty_) {
        active_tab.paint_controls(*graphics_, viewport);
    }

    graphics_->present();
    document_dirty_ = false;
    chrome_dirty_ = false;
    controls_dirty_ = false;
}

}  // namespace Hummingbird::App
