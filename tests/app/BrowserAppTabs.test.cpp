#include <gtest/gtest.h>

#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include "app/BrowserApp.h"
#include "app/BrowserChrome.h"
#include "core/dom/Element.h"
#include "core/net/StorageManager.h"
#include "core/platform_api/IWindow.h"
#include "core/utils/PathEncoding.h"
#include "engine/tab/Tab.h"
#include "layout/RenderObject.h"
#include "layout/geometry/GeometryUtils.h"
#include "layout/paint/StackingContext.h"
#include "test_utils/ScopedEnv.h"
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

namespace {
// The real app on https://example.dev/<name>, a page that writes down every key and
// text event it hears. The stub web serves the page from a temporary asset root, so
// nothing between the window's queue and the page's script is a double.
//
// The record is kept in localStorage and starts with "load;" for every document, so
// what a page heard just before a navigation replaced it still counts.
class EavesdroppingPage {
public:
    explicit EavesdroppingPage(const std::string& name)
        : root_(std::filesystem::temp_directory_path() / ("hummingbird-" + name)),
          url_("https://example.dev/" + name),
          asset_root_("HB_ASSET_ROOT", Hummingbird::Core::Utils::path_to_utf8(root_)) {
        std::filesystem::create_directories(root_ / "assets/stub/pages");
        std::ofstream(root_ / "assets/stub/pages" / (name + ".html"))
            << "<html><body><form action='/stolen'><input name='q' autofocus></form><script>"
               "var store = 'heard-"
            << name
            << "';"
               "function note(what) {"
               "  localStorage.setItem(store, (localStorage.getItem(store) || '') + what + ';');"
               "  document.documentElement.className = localStorage.getItem(store);"
               "}"
               "note('load');"
               "['keydown', 'keypress', 'keyup', 'beforeinput', 'input', 'change'].forEach(function (type) {"
               "  document.addEventListener(type, function (e) { note(type + ':' + e.key); });"
               "});"
               "</script></body></html>";
        auto owned = std::make_unique<QueuedWindow>();
        window = owned.get();
        window->open();
        app = std::make_unique<Hummingbird::App::BrowserApp>(std::move(owned));
        app->start();  // which gives the keyboard to the address bar
        app->active_tab().navigate(url_);
    }
    ~EavesdroppingPage() {
        app.reset();  // which saves the record; a repeated run must not start with it
        std::error_code ec;
        std::filesystem::remove_all(Hummingbird::Core::StorageManager::default_dir(), ec);
        std::filesystem::remove_all(root_, ec);
    }
    EavesdroppingPage(const EavesdroppingPage&) = delete;
    EavesdroppingPage& operator=(const EavesdroppingPage&) = delete;

    const std::string& url() const { return url_; }

    // What the document in the active tab has written down.
    std::string heard() {
        const auto* root = app->active_tab().render_root();
        const auto* document = root ? root->get_dom_node() : nullptr;
        while (document && document->get_parent()) document = document->get_parent();
        if (!document) return {};
        for (const auto& child : document->get_children()) {
            const auto* html = dynamic_cast<const Hummingbird::DOM::Element*>(child.get());
            const auto* text = html ? html->find_attribute("class") : nullptr;
            if (text) return std::string(*text);
        }
        return {};
    }

    // Until `count` documents have loaded. The stub web answers on a thread pool, so
    // this waits on the clock.
    bool wait_for_loads(int count) {
        const auto loaded = [&] {
            const std::string text = heard();
            int loads = 0;
            for (auto at = text.find("load;"); at != std::string::npos; at = text.find("load;", at + 1)) ++loads;
            return loads >= count;
        };
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!loaded() && std::chrono::steady_clock::now() < deadline) {
            app->tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return loaded();
    }

    // As the platform sends them: the press, the text it makes, the release.
    void press(Hummingbird::InputEvent key, const char* text = nullptr) {
        window->push_event(key);
        if (text) window->push_event(make_text_input(text));
        release(key);
    }
    void release(Hummingbird::InputEvent key) {
        key.type = Hummingbird::EventType::KeyUp;
        window->push_event(key);
        app->tick();
    }

private:
    std::filesystem::path root_;
    std::string url_;
    Hummingbird::Test::EnvVarGuard asset_root_;

public:
    QueuedWindow* window = nullptr;
    std::unique_ptr<Hummingbird::App::BrowserApp> app;
};
}  // namespace

// An address is typed to the browser, not to the page that happens to be open: a
// script that listens for keys could otherwise read it as it is typed. The page has
// a focused field of its own, so text that leaked would have somewhere to go.
TEST(BrowserAppTabsTest, NoKeyEventLeavesTheAddressBar) {
    using Hummingbird::Key;
    EavesdroppingPage page("keylog");
    ASSERT_TRUE(page.wait_for_loads(1));
    ASSERT_TRUE(page.app->active_tab().has_focused_input());

    // The bar holds "https://example.dev"; this completes it to the page's address.
    page.press(make_plain_key(Key::Slash), "/");
    page.press(make_plain_key(Key::K), "k");
    page.press(make_plain_key(Key::E), "e");
    page.press(make_plain_key(Key::Y), "y");
    page.press(make_plain_key(Key::L), "l");
    page.press(make_plain_key(Key::O), "o");
    page.press(make_plain_key(Key::G), "g");
    page.press(make_plain_key(Key::Space), " ");
    // Unknown is what the platform sends for Shift, Up, Down and the like.
    for (const Key key : {Key::Backspace, Key::Left, Key::Right, Key::Home, Key::End, Key::PageUp, Key::PageDown,
                          Key::Tab, Key::Unknown}) {
        page.press(make_plain_key(key));
    }
    page.press(make_ctrl_key(Key::V));  // with nothing to paste
    EXPECT_EQ(page.heard(), "load;");
    EXPECT_EQ(page.app->active_tab().focused_input_value().value_or("(none)"), "");

    // Escape and Enter take the keyboard from the bar while they are still down.
    page.press(make_plain_key(Key::Escape));
    EXPECT_EQ(page.heard(), "load;");

    // The listeners do work: with the bar out of the way the page hears everything.
    page.press(make_plain_key(Key::S), "s");
    const std::string typed_on_the_page = page.heard();
    EXPECT_EQ(typed_on_the_page, "load;keydown:s;input:;keyup:s;");

    page.press(make_ctrl_key(Key::L));
    page.press(make_plain_key(Key::Enter));
    ASSERT_TRUE(page.wait_for_loads(2)) << "Enter did not open the address; heard: " << page.heard();
    EXPECT_EQ(page.app->active_tab().requested_url(), page.url());
    // `change` is the page's own field losing the caret, edited, to Ctrl+L.
    EXPECT_EQ(page.heard(), typed_on_the_page + "change:;load;");
}

// A key that went down on the page and comes up after the bar was clicked: the page
// must hear the release, or it takes the key for held from then on.
TEST(BrowserAppTabsTest, AKeyHeldWhileTheBarIsClickedIsReleasedOnThePage) {
    EavesdroppingPage page("heldkey");
    ASSERT_TRUE(page.wait_for_loads(1));
    page.press(make_plain_key(Hummingbird::Key::Escape));  // out of the bar

    auto key = make_plain_key(Hummingbird::Key::W);
    page.window->push_event(key);
    page.window->push_event(make_mouse_down(300, 10));  // the bar
    key.key.repeat = true;
    page.window->push_event(key);
    page.release(key);
    EXPECT_EQ(page.heard(), "load;keydown:w;keyup:w;");
}

// The release belongs to the page that saw the press, not to the one in front now.
TEST(BrowserAppTabsTest, AKeyHeldAcrossATabSwitchIsNotReleasedOnTheOtherPage) {
    EavesdroppingPage page("tabkey");
    ASSERT_TRUE(page.wait_for_loads(1));
    page.press(make_ctrl_key(Hummingbird::Key::T));
    page.app->active_tab().navigate(page.url());
    ASSERT_TRUE(page.wait_for_loads(2));
    page.press(make_plain_key(Hummingbird::Key::Escape));  // out of the bar

    auto key = make_plain_key(Hummingbird::Key::W);
    page.window->push_event(key);
    page.app->tick();
    EXPECT_EQ(page.heard(), "load;load;keydown:w;") << "the second tab, in front, is told of the press";
    page.window->push_event(make_ctrl_key(Hummingbird::Key::Right));  // to the first tab
    key.key.repeat = true;
    page.window->push_event(key);
    page.release(key);
    EXPECT_EQ(page.heard(), "load;");
}

// Shift, Up, Down, a letter with an accent: `Key` has one name, Unknown, for all of
// them, and two are often down at once (Shift+Down, or "ri" with accents typed fast).
TEST(BrowserAppTabsTest, KeysWithoutANameAreEachReleasedOnThePage) {
    EavesdroppingPage page("namelesskeys");
    ASSERT_TRUE(page.wait_for_loads(1));
    page.press(make_plain_key(Hummingbird::Key::Escape));  // out of the bar

    auto shift = make_plain_key(Hummingbird::Key::Unknown);
    shift.key.scancode = 225;
    auto down = make_plain_key(Hummingbird::Key::Unknown);
    down.key.scancode = 81;
    page.window->push_event(shift);
    page.window->push_event(down);
    page.release(down);
    EXPECT_EQ(page.heard(), "load;keydown:;keydown:;keyup:;");
    page.release(shift);
    EXPECT_EQ(page.heard(), "load;keydown:;keydown:;keyup:;keyup:;");
}

// Enter held a moment too long repeats after the bar has let go. The page it opened
// did not get that key press, and must not submit its form for it.
TEST(BrowserAppTabsTest, EnterHeldInTheBarDoesNotSubmitThePageItOpens) {
    using Hummingbird::Key;
    EavesdroppingPage page("p");
    ASSERT_TRUE(page.wait_for_loads(1));
    page.press(make_plain_key(Key::Slash), "/");
    page.press(make_plain_key(Key::P), "p");
    auto enter = make_plain_key(Key::Enter);
    page.window->push_event(enter);
    ASSERT_TRUE(page.wait_for_loads(2));
    ASSERT_TRUE(page.app->active_tab().has_focused_input());
    enter.key.repeat = true;
    page.window->push_event(enter);
    page.app->tick();
    EXPECT_EQ(page.app->active_tab().requested_url(), page.url());
    page.release(enter);
    EXPECT_EQ(page.heard(), "load;load;");

    // A press of its own does submit: the form above was there to be submitted.
    page.press(make_plain_key(Key::Enter));
    EXPECT_EQ(page.app->active_tab().requested_url(), "https://example.dev/stolen?q=");
}

// The same for a key that is down in the bar while the page is clicked.
TEST(BrowserAppTabsTest, AKeyHeldInTheBarWhileThePageIsClickedStaysInTheBar) {
    EavesdroppingPage page("barkey");
    ASSERT_TRUE(page.wait_for_loads(1));
    auto key = make_plain_key(Hummingbird::Key::K);
    page.window->push_event(key);
    page.window->push_event(make_mouse_down(500, 500));  // the page
    key.key.repeat = true;
    page.window->push_event(key);
    page.release(key);
    EXPECT_EQ(page.heard(), "load;");
    page.press(make_plain_key(Hummingbird::Key::K));
    EXPECT_EQ(page.heard(), "load;keydown:k;keyup:k;") << "the click did give the page the keyboard";
}

// A release that never arrived must not make a later press in the bar look like the
// page's: the page would hear that one go up.
TEST(BrowserAppTabsTest, APressInTheBarForgetsAnOlderOneOnThePage) {
    using Hummingbird::Key;
    EavesdroppingPage page("lostrelease");
    ASSERT_TRUE(page.wait_for_loads(1));
    page.press(make_plain_key(Key::Escape));          // out of the bar
    page.window->push_event(make_plain_key(Key::W));  // and its release is lost
    page.press(make_ctrl_key(Key::L));
    page.press(make_plain_key(Key::W));
    EXPECT_EQ(page.heard(), "load;keydown:w;");
}
