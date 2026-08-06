#include <gtest/gtest.h>

#include <deque>
#include <memory>
#include <optional>
#include <string>

#include "app/BrowserApp.h"
#include "core/platform_api/IWindow.h"
#include "engine/tab/Tab.h"
#include "test_utils/TestGraphicsContext.h"

namespace {
class CountingGraphicsContext final : public Hummingbird::IGraphicsContext {
public:
    void set_viewport(const Hummingbird::Layout::Rect& /*viewport*/) override {}
    void clear(const Hummingbird::Color& /*color*/) override { ++clear_calls; }
    void present() override { ++present_calls; }
    void fill_rect(const Hummingbird::Layout::Rect& /*rect*/, const Hummingbird::Color& /*color*/) override {}
    void draw_image(Hummingbird::ResourceRef /*image*/, const Hummingbird::Layout::Rect& /*dest*/) override {}
    void draw_image(const Hummingbird::ImageBitmap& /*image*/, const Hummingbird::Layout::Rect& /*dest*/) override {}
    Hummingbird::TextMetrics measure_text(const std::string& text, const Hummingbird::TextStyle& style) override {
        Hummingbird::TextMetrics metrics;
        const float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
        metrics.width = static_cast<float>(text.size()) * font_size * 0.5f;
        metrics.height = font_size;
        metrics.ascent = font_size * 0.8f;
        metrics.descent = font_size * 0.2f;
        return metrics;
    }
    void draw_text(const std::string& /*text*/, float /*x*/, float /*y*/,
                   const Hummingbird::TextStyle& /*style*/) override {}

    bool begin_document_cache(const Hummingbird::Layout::Rect& /*viewport*/) override {
        ++begin_document_cache_calls;
        return true;
    }
    void end_document_cache() override { ++end_document_cache_calls; }
    void draw_document_cache() override { ++draw_document_cache_calls; }

    int clear_calls = 0;
    int present_calls = 0;
    int begin_document_cache_calls = 0;
    int end_document_cache_calls = 0;
    int draw_document_cache_calls = 0;

    // Shutdown ordering (T-CRASH-SHUTDOWN-ACCESS-VIOLATION-1). On SDL,
    // destroying the renderer also destroys every texture made from it, so the
    // context must hand its GPU resources back BEFORE the window closes.
    void release_gpu_resources() override { released_before_window_close = !window_closed; }
    bool released_before_window_close = false;
    bool window_closed = false;
};

class QueuedWindow final : public Hummingbird::IWindow {
public:
    void open() override { is_open_ = true; }
    void update() override {}
    void close() override {
        is_open_ = false;
        if (graphics_context_) graphics_context_->window_closed = true;
    }
    bool is_open() const override { return is_open_; }

    std::unique_ptr<Hummingbird::IGraphicsContext> get_graphics_context() override {
        auto ctx = std::make_unique<CountingGraphicsContext>();
        graphics_context_ = ctx.get();
        return ctx;
    }

    std::pair<int, int> get_size() const override { return {1024, 768}; }

    bool wait_event(Hummingbird::InputEvent& out, int /*timeout_ms*/) override { return pop_event(out); }
    bool poll_event(Hummingbird::InputEvent& out) override { return pop_event(out); }

    void start_text_input() override {}
    void stop_text_input() override {}
    std::string get_clipboard_text() const override { return {}; }

    void push_event(Hummingbird::InputEvent event) { events_.push_back(std::move(event)); }
    CountingGraphicsContext* graphics_context() const { return graphics_context_; }

private:
    bool pop_event(Hummingbird::InputEvent& out) {
        if (events_.empty()) return false;
        out = std::move(events_.front());
        events_.pop_front();
        return true;
    }

    bool is_open_{false};
    std::deque<Hummingbird::InputEvent> events_;

public:
    CountingGraphicsContext* graphics_context_ = nullptr;

private:
};

Hummingbird::InputEvent make_ctrl_key(Hummingbird::Key key, bool shift = false) {
    Hummingbird::InputEvent event;
    event.type = Hummingbird::EventType::KeyDown;
    event.mods.ctrl = true;
    event.mods.shift = shift;
    event.key.key = key;
    return event;
}

Hummingbird::InputEvent make_plain_key(Hummingbird::Key key) {
    Hummingbird::InputEvent event;
    event.type = Hummingbird::EventType::KeyDown;
    event.key.key = key;
    return event;
}

Hummingbird::InputEvent make_text_input(std::string text) {
    Hummingbird::InputEvent event;
    event.type = Hummingbird::EventType::TextInput;
    event.text.text = std::move(text);
    return event;
}
}  // namespace

TEST(BrowserAppTabsTest, KeyboardShortcutsCreateSwitchAndCloseTabs) {
    auto window = std::make_unique<QueuedWindow>();
    ASSERT_NE(window, nullptr);
    window->open();
    ASSERT_TRUE(window->is_open());

    auto* window_ptr = window.get();
    Hummingbird::App::BrowserApp app(std::move(window));
    app.start();

    ASSERT_EQ(app.tab_count(), 1u);
    const auto first_id = app.active_tab_id();
    ASSERT_TRUE(first_id.has_value());

    window_ptr->push_event(make_ctrl_key(Hummingbird::Key::T));
    ASSERT_TRUE(app.tick());
    ASSERT_EQ(app.tab_count(), 2u);
    const auto second_id = app.active_tab_id();
    ASSERT_TRUE(second_id.has_value());
    EXPECT_NE(*second_id, *first_id);

    window_ptr->push_event(make_ctrl_key(Hummingbird::Key::Right));
    ASSERT_TRUE(app.tick());
    ASSERT_TRUE(app.active_tab_id().has_value());
    EXPECT_EQ(*app.active_tab_id(), *first_id);

    window_ptr->push_event(make_ctrl_key(Hummingbird::Key::Left));
    ASSERT_TRUE(app.tick());
    ASSERT_TRUE(app.active_tab_id().has_value());
    EXPECT_EQ(*app.active_tab_id(), *second_id);

    window_ptr->push_event(make_ctrl_key(Hummingbird::Key::W));
    ASSERT_TRUE(app.tick());
    EXPECT_EQ(app.tab_count(), 1u);
    ASSERT_TRUE(app.active_tab_id().has_value());
}

TEST(BrowserAppTabsTest, UrlBarTypingReusesDocumentCacheAfterWarmup) {
    auto window = std::make_unique<QueuedWindow>();
    ASSERT_NE(window, nullptr);
    window->open();
    auto* window_ptr = window.get();

    Hummingbird::App::BrowserApp app(std::move(window));
    app.start();
    auto* graphics = window_ptr->graphics_context();
    ASSERT_NE(graphics, nullptr);

    int stable_ticks = 0;
    int last_begin_count = graphics->begin_document_cache_calls;
    for (int i = 0; i < 20 && stable_ticks < 3; ++i) {
        ASSERT_TRUE(app.tick());
        if (graphics->begin_document_cache_calls == last_begin_count) {
            ++stable_ticks;
        } else {
            stable_ticks = 0;
            last_begin_count = graphics->begin_document_cache_calls;
        }
    }

    const int begin_before_input = graphics->begin_document_cache_calls;
    const int draw_before_input = graphics->draw_document_cache_calls;
    window_ptr->push_event(make_text_input("x"));
    ASSERT_TRUE(app.tick());

    EXPECT_EQ(graphics->begin_document_cache_calls, begin_before_input);
    EXPECT_GT(graphics->draw_document_cache_calls, draw_before_input);
}

// F5 / Ctrl+R reload the page the tab is actually on, not whatever happens to
// be typed in the URL bar.
TEST(BrowserAppTabsTest, ReloadShortcutsReNavigateToTheCurrentUrl) {
    auto window = std::make_unique<QueuedWindow>();
    window->open();
    auto* window_ptr = window.get();

    Hummingbird::App::BrowserApp app(std::move(window));
    app.start();
    ASSERT_TRUE(app.tick());

    const std::string before(app.active_tab().requested_url());
    ASSERT_FALSE(before.empty());

    window_ptr->push_event(make_plain_key(Hummingbird::Key::F5));
    ASSERT_TRUE(app.tick());
    EXPECT_EQ(app.active_tab().requested_url(), before);

    window_ptr->push_event(make_ctrl_key(Hummingbird::Key::R));
    ASSERT_TRUE(app.tick());
    EXPECT_EQ(app.active_tab().requested_url(), before);
}

// Typing into the URL bar without pressing Enter must not become the reload
// target -- reload means "this page again", not "whatever is half-typed".
TEST(BrowserAppTabsTest, ReloadIgnoresUnsubmittedUrlBarText) {
    auto window = std::make_unique<QueuedWindow>();
    window->open();
    auto* window_ptr = window.get();

    Hummingbird::App::BrowserApp app(std::move(window));
    app.start();
    ASSERT_TRUE(app.tick());
    const std::string before(app.active_tab().requested_url());

    window_ptr->push_event(make_ctrl_key(Hummingbird::Key::L));  // focus the URL bar
    ASSERT_TRUE(app.tick());
    window_ptr->push_event(make_text_input("https://elsewhere.test"));
    ASSERT_TRUE(app.tick());

    window_ptr->push_event(make_plain_key(Hummingbird::Key::F5));
    ASSERT_TRUE(app.tick());
    EXPECT_EQ(app.active_tab().requested_url(), before);
}

// The browser must release its GPU resources BEFORE closing the window.
//
// Destroying an SDL renderer also destroys every texture created from it, so a
// graphics context that frees its cached textures afterwards is freeing
// pointers SDL already reclaimed. That is a use-after-free, and it faulted
// inside SDL_DestroyTexture every time the browser was closed after a
// texture-heavy page — found from a symbolised crash stack, since nothing here
// asserted the order.
TEST(BrowserAppTabsTest, GpuResourcesAreReleasedBeforeTheWindowCloses) {
    auto window = std::make_unique<QueuedWindow>();
    auto* raw_window = window.get();
    Hummingbird::App::BrowserApp app(std::move(window));
    auto* graphics = raw_window->graphics_context_;
    ASSERT_NE(graphics, nullptr);
    raw_window->open();  // shutdown only closes a window that is open

    app.shutdown();

    EXPECT_TRUE(graphics->released_before_window_close)
        << "textures were released after the renderer was destroyed (or not at all)";
    EXPECT_TRUE(graphics->window_closed) << "the window should still be closed during shutdown";
}
