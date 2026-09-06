#include <gtest/gtest.h>

#include <chrono>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include "app/BrowserApp.h"
#include "app/BrowserChrome.h"
#include "core/dom/Element.h"
#include "core/platform_api/IWindow.h"
#include "engine/tab/Tab.h"
#include "layout/RenderObject.h"
#include "layout/geometry/GeometryUtils.h"
#include "layout/paint/StackingContext.h"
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

Hummingbird::InputEvent make_mouse_down(int x, int y) {
    Hummingbird::InputEvent event;
    event.type = Hummingbird::EventType::MouseDown;
    event.mouse_button.x = x;
    event.mouse_button.y = y;
    event.mouse_button.button = Hummingbird::MouseButton::Left;
    return event;
}

// The window-space centre of the first `<input>` visible in `viewport`, found
// through the same paint order the hit-tester walks, so the click lands where
// the engine believes the box is rather than where a hand-computed offset
// chain puts it.
std::optional<Hummingbird::Layout::Point> visible_text_field_centre(const Hummingbird::Layout::RenderObject& root,
                                                                    const Hummingbird::Layout::Rect& viewport) {
    for (const auto& entry : Hummingbird::Layout::Stacking::build_paint_order(root, &viewport)) {
        const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(entry.node->get_dom_node());
        if (!element || element->get_tag_name() != "input") continue;
        const auto& box = entry.absolute;
        const Hummingbird::Layout::Point centre{box.x + box.width * 0.5f, box.y + box.height * 0.5f};
        if (!Hummingbird::Layout::rect_contains_point(viewport, centre)) continue;
        if (entry.clip && !Hummingbird::Layout::rect_contains_point(*entry.clip, centre)) continue;
        return centre;
    }
    return std::nullopt;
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

// Home, End, PageDown and PageUp move the document when nothing is editing.
//
// Driven through the real window event queue and the real router, because the
// interesting decision is not the arithmetic but WHO gets the key: a focused
// text field takes Home/End for its caret and the page must not move, and an
// unfocused page must. The wheel was the only way to move a long page before
// this; a 40000px portal is a great many notches.
TEST(BrowserAppTabsTest, NavigationKeysScrollTheDocumentWhenNothingIsEditing) {
    auto window = std::make_unique<QueuedWindow>();
    ASSERT_NE(window, nullptr);
    window->open();
    auto* window_ptr = window.get();

    Hummingbird::App::BrowserApp app(std::move(window));
    app.start();
    // The start page fits the window, which the guard below caught on the first
    // run: a page that fits has nowhere to scroll and every assertion here
    // would hold with zeros. m10.html is the longest page the stub web serves.
    //
    // Navigated the way a person does — the bar is focused at start with the
    // caret after `https://example.dev`, so type the path and submit — because
    // Enter is what blurs the URL bar. A programmatic navigation left it
    // focused, and End then rightly went to its caret and never to the page.
    window_ptr->push_event(make_text_input("/m10"));
    ASSERT_TRUE(app.tick());
    window_ptr->push_event(make_plain_key(Hummingbird::Key::Enter));
    ASSERT_TRUE(app.tick());
    ASSERT_EQ(app.active_tab().requested_url(), "https://example.dev/m10");
    // The stub web answers on a thread pool, so this waits on the clock rather
    // than on a tick count: forty ticks took 7ms and the page was not in yet.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (app.active_tab().content_height() <= 768.0f && std::chrono::steady_clock::now() < deadline) {
        ASSERT_TRUE(app.tick());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    auto& tab = app.active_tab();
    ASSERT_GT(tab.content_height(), 768.0f)
        << "the page must be taller than the window for this to test anything; it is " << tab.content_height() << "px";
    ASSERT_FLOAT_EQ(tab.scroll_y(), 0.0f);

    window_ptr->push_event(make_plain_key(Hummingbird::Key::End));
    ASSERT_TRUE(app.tick());
    const float at_end = tab.scroll_y();
    EXPECT_GT(at_end, 0.0f) << "End did not move the page";
    EXPECT_LT(at_end, tab.content_height()) << "End scrolled past the content";

    window_ptr->push_event(make_plain_key(Hummingbird::Key::Home));
    ASSERT_TRUE(app.tick());
    EXPECT_FLOAT_EQ(tab.scroll_y(), 0.0f) << "Home did not return to the top";

    window_ptr->push_event(make_plain_key(Hummingbird::Key::PageDown));
    ASSERT_TRUE(app.tick());
    const float after_page_down = tab.scroll_y();
    EXPECT_GT(after_page_down, 0.0f) << "PageDown did not move the page";
    EXPECT_LT(after_page_down, at_end) << "one PageDown must not reach what End reaches";

    window_ptr->push_event(make_plain_key(Hummingbird::Key::PageUp));
    ASSERT_TRUE(app.tick());
    EXPECT_FLOAT_EQ(tab.scroll_y(), 0.0f) << "PageUp after one PageDown must be back at the top";

    // The first conflict case: a text field IN THE PAGE. Its caret takes
    // Home/End and the page must stay put — the document router's decision,
    // since the chrome never sees a key bound for the page. The demo card at
    // the foot of the page carries such a field, so End brings it on screen.
    window_ptr->push_event(make_plain_key(Hummingbird::Key::End));
    ASSERT_TRUE(app.tick());
    const float scrolled_to_end = tab.scroll_y();
    ASSERT_GT(scrolled_to_end, 0.0f);
    ASSERT_NE(tab.render_root(), nullptr);
    const auto viewport = Hummingbird::App::BrowserChrome{}.content_viewport(1024, 768);
    const auto field = visible_text_field_centre(*tab.render_root(), viewport);
    ASSERT_TRUE(field.has_value()) << "the keyboard card on m10.html must carry a text field, visible at End";
    window_ptr->push_event(make_mouse_down(static_cast<int>(field->x), static_cast<int>(field->y)));
    ASSERT_TRUE(app.tick());
    ASSERT_TRUE(tab.has_focused_input()) << "the click did not focus the page's text field";
    window_ptr->push_event(make_plain_key(Hummingbird::Key::Home));
    ASSERT_TRUE(app.tick());
    EXPECT_FLOAT_EQ(tab.scroll_y(), scrolled_to_end)
        << "Home while a page field is editing moved the page instead of the caret";

    // The second: with the URL bar editing, the same keys belong to its caret.
    window_ptr->push_event(make_ctrl_key(Hummingbird::Key::L));  // focus the URL bar
    ASSERT_TRUE(app.tick());
    const float before_caret_key = tab.scroll_y();
    window_ptr->push_event(make_plain_key(Hummingbird::Key::Home));
    ASSERT_TRUE(app.tick());
    EXPECT_FLOAT_EQ(tab.scroll_y(), before_caret_key)
        << "Home while the URL bar is editing moved the page instead of the caret";
}
