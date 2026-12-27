#include "engine/document/DocumentPipeline.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "core/dom/DomDepthLimit.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/dom/Text.h"
#include "core/platform_api/IGraphicsContext.h"
#include "core/platform_api/InputEvent.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "core/platform_api/ScriptEngineFactory.h"
#include "engine/document/DocumentModel.h"
#include "engine/document/DocumentScripting.h"
#include "engine/resources/ResourceStore.h"
#include "layout/RenderObject.h"
#include "layout/flow/TextStyleUtils.h"
#include "layout/geometry/Geometry.h"
#include "test_utils/TestGraphicsContext.h"

namespace {
using Hummingbird::ImageBitmap;
using Hummingbird::PixelFormat;
using Hummingbird::Engine::DocumentPipeline;
using Hummingbird::Engine::ResourceStore;
using Hummingbird::Engine::ResourceType;
using Hummingbird::Layout::Point;
using Hummingbird::Layout::Rect;
using Hummingbird::Test::TestGraphicsContext;

class RecordingGraphicsContext : public Hummingbird::IGraphicsContext {
public:
    void set_resource_resolver(const Hummingbird::IResourceResolver* resolver) override { resolver_ = resolver; }
    const Hummingbird::IResourceResolver* resource_resolver() const override { return resolver_; }
    const Hummingbird::IResourceResolver* resolver_ = nullptr;

    void set_viewport(const Hummingbird::Layout::Rect& /*viewport*/) override {}
    void clear(const Hummingbird::Color& /*color*/) override {}
    void present() override {}
    void fill_rect(const Hummingbird::Layout::Rect& /*rect*/, const Hummingbird::Color& /*color*/) override {}
    // Resolves before counting, exactly as the real context does. Counting the
    // COMMAND instead would report a draw for a handle that no longer resolves,
    // which is precisely the distinction these tests exist to make.
    void draw_image(Hummingbird::ResourceRef image, const Hummingbird::Layout::Rect& /*dest*/) override {
        if (resolver_ && resolver_->resolve_image(image)) {
            ++image_calls;
        }
    }
    void draw_image(const ImageBitmap& /*image*/, const Hummingbird::Layout::Rect& /*dest*/) override { ++image_calls; }

    Hummingbird::TextMetrics measure_text(const std::string& text, const Hummingbird::TextStyle& style) override {
        const float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
        const float average_char_width = font_size * 0.5f;
        Hummingbird::TextMetrics metrics;
        metrics.width = static_cast<float>(text.size()) * average_char_width;
        metrics.height = font_size;
        metrics.ascent = font_size * 0.8f;
        metrics.descent = font_size * 0.2f;
        metrics.underline_position = -metrics.descent * 0.5f;
        metrics.underline_thickness = 1.0f;
        return metrics;
    }

    void draw_text(const std::string& text, float /*x*/, float /*y*/,
                   const Hummingbird::TextStyle& /*style*/) override {
        drawn_texts.push_back(text);
    }

    int image_calls = 0;
    std::vector<std::string> drawn_texts;
};

// Absolute-space center of the first render box whose element carries `token`.
std::optional<Point> center_by_class(const Hummingbird::Layout::RenderObject* node, std::string_view token,
                                     float ox = 0.0f, float oy = 0.0f) {
    if (!node) return std::nullopt;
    Rect r = node->get_rect();
    r.x += ox;
    r.y += oy;
    const auto* el = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node());
    if (el) {
        const auto* attr = el->find_attribute("class");
        if (attr) {
            std::string_view classes(*attr);
            size_t pos = 0;
            while (pos < classes.size()) {
                size_t end = classes.find(' ', pos);
                if (end == std::string_view::npos) end = classes.size();
                if (classes.substr(pos, end - pos) == token) {
                    return Point{r.x + r.width * 0.5f, r.y + r.height * 0.5f};
                }
                pos = end + 1;
            }
        }
    }
    for (const auto& child : node->get_children()) {
        if (auto p = center_by_class(child.get(), token, r.x, r.y)) return p;
    }
    return std::nullopt;
}
}  // namespace

TEST(DocumentPipelineTest, DepthBoundarySurvivesStyleLayoutPaintAndTeardown) {
    std::string html = "<html><body>";
    for (size_t i = 0; i < Hummingbird::DOM::kMaxDomDepth - 4; ++i) html += "<div>";
    html += "deepest-visible";  // text node sits exactly at the budget
    for (size_t i = 0; i < Hummingbird::DOM::kMaxDomDepth - 4; ++i) html += "</div>";
    html += "<p>after-deep-tree</p></body></html>";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 400, 300};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.paint(graphics, {viewport, false, 0.0f});
    EXPECT_NE(std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), "deepest-visible"),
              graphics.drawn_texts.end());
    EXPECT_NE(std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), "after-deep-tree"),
              graphics.drawn_texts.end());
    pipeline.reset();
}

TEST(DocumentPipelineTest, DispatchesLoadHandler) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      body { margin: 0; padding: 0; }
    </style>
  </head>
  <body onload="const target = document.getElementById('status'); if (target) { target.textContent = 'loaded'; }">
    <p id="status">idle</p>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    auto result = pipeline.dispatch_load();
    EXPECT_TRUE(result.handled);
    EXPECT_TRUE(result.mutated);
}

TEST(DocumentPipelineTest, ClassToggleRestylesElementHidden) {
    // A JS class toggle must feed selector re-match: adding `.hidden`
    // (display:none) removes the element from the rendered output (7.1.2).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      body { margin: 0; padding: 0; }
      .hidden { display: none; }
    </style>
  </head>
  <body onload="document.getElementById('x').classList.add('hidden');">
    <p id="x">visibletext</p>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.paint(graphics, {viewport, false, 0.0f});
    const auto contains_text = [&] {
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), "visibletext") !=
               graphics.drawn_texts.end();
    };
    EXPECT_TRUE(contains_text());  // visible before the toggle

    auto load = pipeline.dispatch_load();
    ASSERT_TRUE(load.handled);
    ASSERT_TRUE(load.mutated);

    graphics.drawn_texts.clear();
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.paint(graphics, {viewport, false, 0.0f});
    EXPECT_FALSE(contains_text());  // .hidden { display:none } restyled it away
}

TEST(DocumentModelTest, MarksAnchorsVisitedByResolvedHref) {
    using Hummingbird::DOM::Element;
    using Hummingbird::DOM::Node;
    using Hummingbird::Engine::DocumentModel;

    DocumentModel model;
    ASSERT_TRUE(model.parse_html("<html><body><a href=\"/next\">n</a><a href=\"/other\">o</a></body></html>").ok);

    std::unordered_set<std::string> visited{"https://example.dev/next"};
    model.mark_visited_links(visited, "https://example.dev/page");

    std::vector<Element*> anchors;
    std::function<void(Node*)> walk = [&](Node* node) {
        if (auto* element = dynamic_cast<Element*>(node)) {
            if (element->get_tag_name() == "a") anchors.push_back(element);
        }
        for (const auto& child : node->get_children()) walk(child.get());
    };
    walk(model.dom_root());

    ASSERT_EQ(anchors.size(), 2u);
    // /next resolves to the visited URL; /other does not.
    EXPECT_TRUE(anchors[0]->has_pseudo_state(Element::PseudoState::Visited));
    EXPECT_FALSE(anchors[1]->has_pseudo_state(Element::PseudoState::Visited));
}

TEST(DocumentModelTest, FlushesCountedCompatibilitySummary) {
    using Hummingbird::DOM::Element;
    using Hummingbird::DOM::Node;
    using Hummingbird::Engine::DocumentModel;

    DocumentModel model;
    ASSERT_TRUE(model.parse_html("<html><body><p>hello</p></body></html>").ok);
    model.apply_styles("p { font-family: montserrat; }");

    Element* paragraph = nullptr;
    std::function<void(Node*)> find_paragraph = [&](Node* node) {
        if (auto* element = dynamic_cast<Element*>(node); element && element->get_tag_name() == "p") {
            paragraph = element;
            return;
        }
        for (const auto& child : node->get_children()) {
            if (!paragraph) find_paragraph(child.get());
        }
    };
    find_paragraph(model.dom_root());
    ASSERT_NE(paragraph, nullptr);
    ASSERT_TRUE(paragraph->get_computed_style());

    std::stringstream buffer;
    auto* old = std::cerr.rdbuf(buffer.rdbuf());
    (void)Hummingbird::Layout::TextStyleUtils::resolve_text_font_path(paragraph->get_computed_style().get());
    (void)Hummingbird::Layout::TextStyleUtils::resolve_text_font_path(paragraph->get_computed_style().get());
    (void)Hummingbird::Layout::TextStyleUtils::resolve_text_font_path(paragraph->get_computed_style().get());
    model.flush_compatibility_warnings("https://example.dev/fonts");
    model.flush_compatibility_warnings("https://example.dev/fonts");
    std::cerr.rdbuf(old);

#if HB_LOG_LEVEL >= 2
    const std::string output = buffer.str();
    EXPECT_NE(output.find("[style] Unsupported font family list 'montserrat'"), std::string::npos);
    EXPECT_NE(output.find("[compat-summary] https://example.dev/fonts: 3 occurrences, 1 unique, 2 suppressed"),
              std::string::npos);
    EXPECT_NE(output.find("[compat-summary] 3x [style] Unsupported font family list 'montserrat'"), std::string::npos);
#else
    EXPECT_TRUE(buffer.str().empty());
#endif
}

TEST(DocumentModelTest, BudgetExhaustionShowsErrorPage) {
    using Hummingbird::DOM::Element;
    using Hummingbird::DOM::Node;
    using Hummingbird::Engine::DocumentModel;

    // A tiny single-block arena: big enough for the built-in error page, far too
    // small for a large document.
    DocumentModel model(8192, 1);
    std::string big = "<html><body>";
    for (int i = 0; i < 4000; ++i) {
        big += "<div>x</div>";
    }
    big += "</body></html>";

    auto result = model.parse_html(big);
    // The over-budget parse recovers into the error page rather than a blank tab.
    EXPECT_TRUE(result.ok);
    EXPECT_FALSE(result.arena_failed);
    ASSERT_NE(model.dom_root(), nullptr);

    // The rendered DOM is the built-in "too large" page: locate its <h1>.
    std::function<Element*(Node*)> find_h1 = [&](Node* node) -> Element* {
        if (auto* element = dynamic_cast<Element*>(node)) {
            if (element->get_tag_name() == "h1") return element;
        }
        for (const auto& child : node->get_children()) {
            if (auto* found = find_h1(child.get())) return found;
        }
        return nullptr;
    };
    EXPECT_NE(find_h1(model.dom_root()), nullptr);
}

TEST(DocumentPipelineTest, DetectsMediaBreakpointCrossOnResize) {
    // DDG gates its desktop layout behind (min-width: 864px)-style rules;
    // resizing across such a bound must trigger a restyle (T-MEDIA-RESIZE-1).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      body { margin: 0; }
      @media (min-width: 864px) {
        body { margin: 8px; }
      }
    </style>
  </head>
  <body><p>hi</p></body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    Rect narrow{0, 0, 800, 600};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, narrow, "https://example.dev");

    // Same side of the breakpoint: relayout is enough.
    EXPECT_FALSE(pipeline.needs_restyle_for_viewport({0, 0, 820, 600}));
    // Crossing 864px flips the rule: restyle required.
    EXPECT_TRUE(pipeline.needs_restyle_for_viewport({0, 0, 1024, 768}));

    // After restyling at the wide viewport, staying wide needs no restyle
    // but shrinking back across the bound does.
    pipeline.apply_styles_and_layout(graphics, {0, 0, 1024, 768}, "https://example.dev");
    EXPECT_FALSE(pipeline.needs_restyle_for_viewport({0, 0, 900, 700}));
    EXPECT_TRUE(pipeline.needs_restyle_for_viewport(narrow));
}

TEST(DocumentPipelineTest, DispatchesClickHandler) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      body { margin: 0; padding: 0; }
      button { display: block; }
    </style>
  </head>
  <body>
    <button onclick="const target = document.getElementById('status'); if (target) { target.textContent = 'clicked'; }">
      Click
    </button>
    <p id="status">idle</p>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    DocumentPipeline::HitTestContext context{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f};
    auto result = pipeline.dispatch_click(context);
    EXPECT_TRUE(result.handled);
    EXPECT_TRUE(result.mutated);
}

TEST(DocumentPipelineTest, ClickDelegationAndDblclickThroughDispatch) {
    // A click listener on the container fires for a click on its child (bubbling),
    // and a double-click routes a dblclick event (7.2.4.1).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    body { margin: 0; padding: 0; }
    div, button, p { display: block; }
  </style></head>
  <body>
    <div id="list"><button id="btn">X</button></div>
    <p id="status">idle</p>
    <script>
      document.getElementById('list').addEventListener('click', function() {
        document.getElementById('status').textContent = 'clickeddelegated';
      });
      document.getElementById('list').addEventListener('dblclick', function() {
        document.getElementById('status').textContent = 'doubleclicked';
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();  // registers the delegated listeners (no DOM mutation, so ignore the flag)

    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
        pipeline.paint(graphics, {viewport, false, 0.0f});
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), text) != graphics.drawn_texts.end();
    };

    // Single click over the button (top-left) bubbles up to #list.
    DocumentPipeline::HitTestContext single{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    auto r1 = pipeline.dispatch_click(single);
    EXPECT_TRUE(r1.mutated);
    EXPECT_TRUE(painted_has("clickeddelegated"));

    // Double click additionally fires dblclick.
    DocumentPipeline::HitTestContext dbl{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 2};
    auto r2 = pipeline.dispatch_click(dbl);
    EXPECT_TRUE(r2.mutated);
    EXPECT_TRUE(painted_has("doubleclicked"));
}

TEST(DocumentPipelineTest, ClickPreventDefaultIsReported) {
    // A click listener that calls preventDefault is reported so the caller can
    // suppress the default action (link navigation).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    body { margin: 0; padding: 0; }
    a { display: block; }
  </style></head>
  <body>
    <a id="lnk" href="/next">Link</a>
    <script>
      document.getElementById('lnk').addEventListener('click', function(e) { e.preventDefault(); });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    DocumentPipeline::HitTestContext ctx{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    auto result = pipeline.dispatch_click(ctx);
    EXPECT_TRUE(result.default_prevented);
}

TEST(DocumentPipelineTest, KeydownAndKeyupRouteToDocumentWithKeyFields) {
    // A document keydown/keyup listener sees the key value and can mutate the DOM
    // (7.2.4.2).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } p { display: block; } </style></head>
  <body>
    <p id="status">idle</p>
    <script>
      document.addEventListener('keydown', function(e) {
        document.getElementById('status').textContent = 'down:' + e.key;
      });
      document.addEventListener('keyup', function(e) {
        document.getElementById('status').textContent = 'up:' + e.key;
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
        pipeline.paint(graphics, {viewport, false, 0.0f});
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), text) != graphics.drawn_texts.end();
    };

    Hummingbird::InputEvent enter{};
    enter.type = Hummingbird::EventType::KeyDown;
    enter.key.key = Hummingbird::Key::Enter;
    auto down = pipeline.handle_key_down(enter, "https://example.dev");
    EXPECT_TRUE(down.mutated);
    EXPECT_TRUE(painted_has("down:Enter"));

    Hummingbird::InputEvent up{};
    up.type = Hummingbird::EventType::KeyUp;
    up.key.key = Hummingbird::Key::A;
    auto keyup = pipeline.handle_key_up(up);
    EXPECT_TRUE(keyup.mutated);
    EXPECT_TRUE(painted_has("up:a"));
}

// `handled` means the document CLAIMED the key, and only `preventDefault()`
// (or a focused field's own editing) does that. A listener that mirrors every
// keystroke into a status line mutates the DOM on every key, and folding that
// into `handled` stopped PageDown scrolling on any such page; review finding.
TEST(DocumentPipelineTest, AKeydownMutationDoesNotClaimTheKeyButPreventDefaultDoes) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p id="status">idle</p>
    <script>
      document.addEventListener('keydown', function(e) {
        document.getElementById('status').textContent = 'saw:' + e.key;
        if (e.key === 'PageUp') { e.preventDefault(); }
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};
    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    Hummingbird::InputEvent page_down{};
    page_down.type = Hummingbird::EventType::KeyDown;
    page_down.key.key = Hummingbird::Key::PageDown;
    auto mirrored = pipeline.handle_key_down(page_down, "https://example.dev");
    EXPECT_TRUE(mirrored.mutated) << "the listener wrote the key into the status line";
    EXPECT_FALSE(mirrored.handled) << "a mutation is not a claim: the default scroll must still follow";

    Hummingbird::InputEvent page_up{};
    page_up.type = Hummingbird::EventType::KeyDown;
    page_up.key.key = Hummingbird::Key::PageUp;
    auto cancelled = pipeline.handle_key_down(page_up, "https://example.dev");
    EXPECT_TRUE(cancelled.mutated);
    EXPECT_TRUE(cancelled.handled) << "preventDefault() is the claim";
}

TEST(DocumentPipelineTest, KeydownCarriesKeyCodeForDigitsSpaceAndPunctuation) {
    // Digits, space, and punctuation carry real key/code values, not key: ""
    // (T-KEY-FIELDS-COVERAGE-1, 7.7.4). `key` is the unshifted character; `code`
    // uses the UI Events code names.
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } p { display: block; } </style></head>
  <body>
    <p id="status">idle</p>
    <script>
      document.addEventListener('keydown', function(e) {
        // The painter uses whitespace as the run separator, so a raw space in
        // e.key is unobservable via painted text; map it to a sentinel (which
        // also confirms e.key === ' ') and use '_' as the separator.
        var k = e.key === ' ' ? 'SPACE' : e.key;
        document.getElementById('status').textContent = k + '_' + e.code;
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
        pipeline.paint(graphics, {viewport, false, 0.0f});
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), text) != graphics.drawn_texts.end();
    };

    const auto press = [&](Hummingbird::Key key) {
        Hummingbird::InputEvent event{};
        event.type = Hummingbird::EventType::KeyDown;
        event.key.key = key;
        pipeline.handle_key_down(event, "https://example.dev");
    };

    press(Hummingbird::Key::Num1);
    EXPECT_TRUE(painted_has("1_Digit1"));
    press(Hummingbird::Key::Num0);
    EXPECT_TRUE(painted_has("0_Digit0"));
    press(Hummingbird::Key::Space);  // e.key === ' ' → sentinel, code "Space"
    EXPECT_TRUE(painted_has("SPACE_Space"));
    press(Hummingbird::Key::Minus);
    EXPECT_TRUE(painted_has("-_Minus"));
    press(Hummingbird::Key::Period);
    EXPECT_TRUE(painted_has("._Period"));
    press(Hummingbird::Key::Slash);
    EXPECT_TRUE(painted_has("/_Slash"));
}

TEST(DocumentPipelineTest, KeydownPreventDefaultSuppressesTextEdit) {
    // preventDefault in a keydown listener stops the default text-edit action
    // (here: Backspace does not delete a character).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } input { display: block; } </style></head>
  <body>
    <input id="in" value="ab">
    <script>
      document.getElementById('in').addEventListener('keydown', function(e) {
        if (e.key === 'Backspace') { e.preventDefault(); }
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    // Focus the input (top-left), then press Backspace.
    DocumentPipeline::HitTestContext focus{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    ASSERT_TRUE(pipeline.focus_input_at(focus));

    Hummingbird::InputEvent backspace{};
    backspace.type = Hummingbird::EventType::KeyDown;
    backspace.key.key = Hummingbird::Key::Backspace;
    pipeline.handle_key_down(backspace, "https://example.dev");

    // preventDefault stopped the delete: the value is untouched.
    auto value = pipeline.focused_input_value();
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(*value, "ab");
}

TEST(DocumentPipelineTest, FormInputLifecycleEvents) {
    // input on edit, change + blur on commit, focus on gain (7.2.4.3).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } input, p { display: block; } </style></head>
  <body>
    <input id="in" value="">
    <p id="log">start</p>
    <script>
      var el = document.getElementById('in');
      var log = document.getElementById('log');
      el.addEventListener('focus', function() { log.textContent = 'focus'; });
      el.addEventListener('input', function(e) { log.textContent = 'input:' + e.target.value; });
      el.addEventListener('change', function() { log.textContent = 'change'; });
      el.addEventListener('blur', function() { log.textContent = log.textContent + '+blur'; });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
        pipeline.paint(graphics, {viewport, false, 0.0f});
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), text) != graphics.drawn_texts.end();
    };

    // Focus fires on gain.
    DocumentPipeline::HitTestContext focus{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    ASSERT_TRUE(pipeline.focus_input_at(focus));
    EXPECT_TRUE(painted_has("focus"));

    // Typing fires input with the new value.
    pipeline.handle_text_input("hi");
    EXPECT_TRUE(painted_has("input:hi"));

    // Blurring a changed field fires change then blur.
    ASSERT_TRUE(pipeline.clear_input_focus());
    EXPECT_TRUE(painted_has("change+blur"));
}

TEST(DocumentPipelineTest, SubmitEventPreventDefaultReported) {
    // A submit listener that calls preventDefault is reported so the caller can
    // suppress the navigation (7.2.4.4).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } form, input, button { display: block; } </style></head>
  <body>
    <form id="f" action="/submit">
      <button id="go" type="submit">Go</button>
      <input id="q" value="hello">
    </form>
    <script>
      document.getElementById('f').addEventListener('submit', function(e) {
        e.preventDefault();
        document.getElementById('q').setAttribute('data-submitted', '1');
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    // A click on the submit button produces a FormSubmission carrying the form.
    DocumentPipeline::HitTestContext click{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    auto submission = pipeline.submit_form_at(click);
    ASSERT_TRUE(submission.has_value());
    ASSERT_NE(submission->form_element, nullptr);

    // Firing the submit event: the listener cancels it.
    auto result = pipeline.dispatch_submit(submission->form_element);
    EXPECT_TRUE(result.default_prevented);
    EXPECT_TRUE(result.mutated);  // the handler also set an attribute
}

// HTML "mutate action URL": a GET submission REPLACES the action's query with
// the form data and keeps the fragment. It used to append to an existing query
// (`?x=1&q=...`, which no browser sends) and wrote the query after a fragment,
// where the server never sees it.
TEST(DocumentPipelineTest, GetSubmissionReplacesTheActionQueryAndKeepsTheFragment) {
    const std::string html = R"HTML(
<html><body>
  <form action="/search?stale=1&amp;x=2"><input id="replace" name="q" value="saturn v"></form>
  <form action="/page#results"><input id="fragment" name="q" value="moon"></form>
  <form action="/find?old=1#top"><input id="both" name="q" value="mars"></form>
  <form action="/empty?old=1"><input id="nameless" value="dropped"></form>
</body></html>
)HTML";
    Hummingbird::Engine::DocumentModel model;
    ASSERT_TRUE(model.parse_html(html).ok);

    std::function<const Hummingbird::DOM::Element*(const Hummingbird::DOM::Node*, std::string_view)> by_id =
        [&](const Hummingbird::DOM::Node* node, std::string_view id) -> const Hummingbird::DOM::Element* {
        if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node)) {
            if (const auto* value = element->find_attribute("id"); value && *value == id) return element;
        }
        for (const auto& child : node->get_children()) {
            if (const auto* found = by_id(child.get(), id)) return found;
        }
        return nullptr;
    };
    const auto submit = [&](std::string_view id) {
        const auto* input = by_id(model.dom_root(), id);
        EXPECT_NE(input, nullptr) << id;
        auto submission = input ? model.build_form_submission(*input, "https://example.dev/start?from=here")
                                : std::optional<Hummingbird::Engine::FormSubmission>{};
        return submission ? submission->url : std::string("<none>");
    };

    EXPECT_EQ(submit("replace"), "https://example.dev/search?q=saturn+v");
    EXPECT_EQ(submit("fragment"), "https://example.dev/page?q=moon#results");
    EXPECT_EQ(submit("both"), "https://example.dev/find?q=mars#top");
    // No successful controls still replaces the query — with an empty one.
    EXPECT_EQ(submit("nameless"), "https://example.dev/empty?");
}

// seznam.cz's search, as Hummingbird receives it (fetched 2026-11-15). Both
// forms are verbatim from https://www.seznam.cz/, in page order: the sticky
// header's form first (inside its wrappers, the outer one `display:none`
// inline, as served), then the main one; each has a `q` field, three hidden
// inputs and a nameless `<button type="submit">` wrapping an SVG. The CSS is the
// page's own rules for the main form (static-variable-default-skin.min.css),
// verbatim except that the colour-only rules are left out. The placeholder's
// "á" is spelled as bytes (`\xC3\xA1`) so the literal is UTF-8 on every
// compiler. T-SEZNAM-SEARCH-E2E-1.
const std::string& seznam_search_page() {
    static const std::string html =
        R"HTML(<!DOCTYPE html>
<html lang="cs"><head><meta charSet="utf-8"/><style>
.blind{position:absolute;left:-312.5rem;top:auto;width:.0625rem;height:.0625rem;overflow:hidden}
.szn-input-with-suggest-list__suggest-list-container{position:absolute;bottom:-.25rem;z-index:200;width:calc(100% - 6rem);height:0;text-align:left}
.sticky-header-search__form .szn-input-with-suggest-list__suggest-list-container{width:calc(100% - 4rem)}
.ogm-search{width:100%;max-width:41.125rem}
.ogm-search .ogm-search__wrapper{margin-bottom:1.5rem}
.ogm-search .ogm-search__wrapper form{position:relative;height:3.25rem}
.ogm-search .ogm-search-form__button{position:absolute;left:auto;right:0;top:0;border-radius:0 28px 28px 0;width:6rem;height:3.25rem;font-size:1rem;line-height:1.25rem}
.ogm-search .search-form__input{position:relative;left:0;top:0;border-right:none;border-radius:28px 0 0 28px;padding:0 1.5rem;width:100%;height:100%;font-size:1.125rem;line-height:1.5rem;outline:none;caret-color:var(--primary-1-2)}
.ogm-search .search-form__input-wrap{display:block;position:static;margin:0 6rem 0 0;height:100%}
.d-flex{display:-ms-flexbox;display:flex}
.justify-content-center{-ms-flex-pack:center;justify-content:center}
.align-items-center{-ms-flex-align:center;align-items:center}
.w-6{width:1.5rem}
.h-6{height:1.5rem}
</style></head><body><div class="position-absolute ogm-sticky-header__search-wrapper" style="display:none"><div class="sticky-header-search ogm-sticky-header__search">)HTML"
        R"HTML(<form class="sticky-header-search__form" action="https://search.seznam.cz/" data-dot="search-form-ribbon"><label><span class="blind">Hledej v internetu:</span><input class="szn-input-with-suggest-list sticky-header-search__input input" enterKeyHint="search" name="q" value="" placeholder="Najdu tam, co nezn)HTML"
        "\xC3\xA1"
        R"HTML(m" autoComplete="off" aria-label="Vyhledat"/></label><input type="hidden" name="oq" value=""/><input type="hidden" name="aq" value="-1"/><input type="hidden" name="sourceid" value="szn-HP"/><div class="szn-input-with-suggest-list__suggest-list-container ph-no-capture"></div><button type="submit" data-dot="search-button-ribbon" class="sticky-header-search__button button button--submit button--with-input" title="Vyhledat" ga-action="search" ga-input-type="sticky"><svg class="w-6 h-6 color-neutral-6-2" viewBox="0 0 24 24"><path d="M9.387 16.325c-1.901 0-3.514-.662-4.838-1.987-1.324-1.324-1.987-2.937-1.987-4.838 0-1.902.663-3.515 1.987-4.839 1.324-1.324 2.937-1.986 4.838-1.986 1.902 0 3.515.662 4.839 1.986 1.324 1.324 1.986 2.937 1.986 4.839 0 .752-.107 1.446-.321 2.082a5.894 5.894 0 0 1-.866 1.675l5.487 5.502c.25.258.375.57.375.933 0 .363-.13.67-.389.919-.249.249-.558.374-.926.374s-.677-.125-.926-.374l-5.473-5.473c-.49.362-1.058.65-1.704.865a6.56 6.56 0 0 1-2.082.322Zm0-2.65c1.166 0 2.153-.405 2.962-1.214.809-.809 1.213-1.796 1.213-2.961 0-1.165-.404-2.153-1.213-2.962-.81-.809-1.796-1.213-2.962-1.213-1.165 0-2.152.404-2.961 1.213-.809.81-1.213 1.797-1.213 2.962 0 1.165.404 2.152 1.213 2.961.81.81 1.796 1.214 2.961 1.214Z" fill="currentColor"></path></svg></button></form></div></div>)HTML"
        R"HTML(<div class="ogm-search"><div class="ogm-search__wrapper"><form action="https://search.seznam.cz/" data-dot="search-form" class="ogm-search__form"><div class="search-form__input-wrap"><label><span class="blind">Hledej v internetu:</span><input class="szn-input-with-suggest-list search-form__input input" enterKeyHint="search" name="q" value="" placeholder="Najdu tam, co nezn)HTML"
        "\xC3\xA1"
        R"HTML(m" autoComplete="off" aria-label="Vyhledat"/></label><input type="hidden" name="oq" value=""/><input type="hidden" name="aq" value="-1"/><input type="hidden" name="sourceid" value="szn-HP"/><div class="szn-input-with-suggest-list__suggest-list-container ph-no-capture"></div></div><button class="ogm-search-form__button button button--submit button--with-input d-flex align-items-center justify-content-center" type="submit" ga-action="search" ga-input-type="header" data-dot="search-button"><svg class="w-6 h-6 color-neutral-6-2" viewBox="0 0 24 24"><path d="M9.387 16.325c-1.901 0-3.514-.662-4.838-1.987-1.324-1.324-1.987-2.937-1.987-4.838 0-1.902.663-3.515 1.987-4.839 1.324-1.324 2.937-1.986 4.838-1.986 1.902 0 3.515.662 4.839 1.986 1.324 1.324 1.986 2.937 1.986 4.839 0 .752-.107 1.446-.321 2.082a5.894 5.894 0 0 1-.866 1.675l5.487 5.502c.25.258.375.57.375.933 0 .363-.13.67-.389.919-.249.249-.558.374-.926.374s-.677-.125-.926-.374l-5.473-5.473c-.49.362-1.058.65-1.704.865a6.56 6.56 0 0 1-2.082.322Zm0-2.65c1.166 0 2.153-.405 2.962-1.214.809-.809 1.213-1.796 1.213-2.961 0-1.165-.404-2.153-1.213-2.962-.81-.809-1.796-1.213-2.962-1.213-1.165 0-2.152.404-2.961 1.213-.809.81-1.213 1.797-1.213 2.962 0 1.165.404 2.152 1.213 2.961.81.81 1.796 1.214 2.961 1.214Z" fill="currentColor"></path></svg></button></form></div></div></body></html>)HTML";
    return html;
}

// "počasí praha", as the UTF-8 bytes a keyboard's text event delivers. Split
// after each escape: `\x8Das` would otherwise read as one hex escape.
constexpr const char* kSeznamQuery = "po\xC4\x8D"
                                     "as\xC3\xAD praha";

// What Chrome requests for that form (derived from HTML's form submission
// algorithm, not captured from Chrome): GET (no `method`), the action's URL
// with its query replaced by the form data set in tree order: q, then the three
// hidden inputs; the nameless button contributes nothing. The document is UTF-8,
// so the query is UTF-8 percent-encoded with `+` for the space.
constexpr const char* kSeznamResultsUrl =
    "https://search.seznam.cz/?q=po%C4%8Das%C3%AD+praha&oq=&aq=-1&sourceid=szn-HP";

TEST(DocumentPipelineTest, SeznamSearchSubmitsTheTypedCzechQueryOnEnter) {
    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    DocumentPipeline pipeline(&store, provider.get(), nullptr, Hummingbird::create_script_engine());
    RecordingGraphicsContext graphics;
    const Rect viewport{0, 0, 1280, 800};
    const std::string base = "https://www.seznam.cz/";

    ASSERT_TRUE(pipeline.parse_html(seznam_search_page()));
    pipeline.apply_styles_and_layout(graphics, viewport, base);
    pipeline.run_scripts();

    // Click the main field where it is laid out, then type.
    const auto field = center_by_class(pipeline.render_root(), "search-form__input");
    ASSERT_TRUE(field.has_value());
    ASSERT_TRUE(pipeline.focus_input_at({*field, viewport, base, 0.0f, 1}));
    pipeline.handle_text_input(kSeznamQuery);
    ASSERT_EQ(pipeline.focused_input_value().value_or("<none>"), kSeznamQuery);

    // Enter in a single-line field submits its form (implicit submission).
    Hummingbird::InputEvent enter{};
    enter.type = Hummingbird::EventType::KeyDown;
    enter.key.key = Hummingbird::Key::Enter;
    auto result = pipeline.handle_key_down(enter, base);
    ASSERT_TRUE(result.submitted_form.has_value());
    EXPECT_EQ(result.submitted_form->method, Hummingbird::Engine::FormSubmitMethod::Get);
    EXPECT_EQ(result.submitted_form->url, kSeznamResultsUrl);
    // The main form, not the sticky header's twin that comes first in the page.
    ASSERT_NE(result.submitted_form->form_element, nullptr);
    EXPECT_EQ(*result.submitted_form->form_element->find_attribute("data-dot"), "search-form");
}

TEST(DocumentPipelineTest, SeznamSearchButtonSubmitsTheTypedCzechQuery) {
    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    DocumentPipeline pipeline(&store, provider.get(), nullptr, Hummingbird::create_script_engine());
    RecordingGraphicsContext graphics;
    const Rect viewport{0, 0, 1280, 800};
    const std::string base = "https://www.seznam.cz/";

    ASSERT_TRUE(pipeline.parse_html(seznam_search_page()));
    pipeline.apply_styles_and_layout(graphics, viewport, base);
    pipeline.run_scripts();

    const auto field = center_by_class(pipeline.render_root(), "search-form__input");
    ASSERT_TRUE(field.has_value());
    ASSERT_TRUE(pipeline.focus_input_at({*field, viewport, base, 0.0f, 1}));
    pipeline.handle_text_input(kSeznamQuery);

    // A click at the button's centre, where the magnifier SVG sits (the hit
    // test resolves the button whichever of the two it reaches first). The app
    // clears focus before it looks for a submit control, so do the same: the
    // commit must not lose the typed value.
    const auto button = center_by_class(pipeline.render_root(), "ogm-search-form__button");
    ASSERT_TRUE(button.has_value());
    ASSERT_TRUE(pipeline.clear_input_focus());
    auto submission = pipeline.submit_form_at({*button, viewport, base, 0.0f, 1});
    ASSERT_TRUE(submission.has_value());
    EXPECT_EQ(submission->method, Hummingbird::Engine::FormSubmitMethod::Get);
    EXPECT_EQ(submission->url, kSeznamResultsUrl);
}

TEST(DocumentPipelineTest, TodoDemoAssetsDriveTheFullFlow) {
    // End-to-end check of the shipped interactive demo (assets/stub/pages/todo.*):
    // the external script builds the seeded list, and Enter adds a new todo.
    const auto read_file = [](const std::string& path) {
        std::ifstream file(path, std::ios::binary);
        std::stringstream ss;
        ss << file.rdbuf();
        return ss.str();
    };
    const std::string html = read_file("assets/stub/pages/todo.html");
    const std::string js = read_file("assets/stub/pages/todo.js");
    ASSERT_FALSE(html.empty()) << "todo.html not found (run tests from the repo root)";
    ASSERT_FALSE(js.empty()) << "todo.js not found";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 800, 600};
    const std::string base = "https://example.dev/todo";

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, base);
    // Provide the external todo.js body the way the resource pipeline would.
    pipeline.run_scripts([&](std::string_view src) -> Hummingbird::Engine::ExternalScriptSource {
        Hummingbird::Engine::ExternalScriptSource source;
        if (src == "assets/stub/pages/todo.js") source.body = std::string_view(js);
        return source;
    });

    // Searches the painted text as a STREAM rather than looking for one draw
    // call that happens to contain the whole phrase.
    //
    // The engine already emits one `draw_text` per word — this page paints
    // `[Tick] [ ] [the] [ ] [checkbox] ...` throughout — and this assertion
    // passed only because the todo label was an inline `<span>`, the one
    // remaining shape that drew its run whole. Blockifying flex items moved it
    // onto the same path as everything else and the exact-match broke, though
    // the text still painted, in the right place, in the right order.
    //
    // The question this test is asking is "did the seeded todo reach the
    // screen", not "in how many calls", so it should not have been able to fail
    // for that reason. Joining is deliberate rather than lax: the runs are
    // concatenated in paint order, so the phrase only appears if those words
    // were painted, adjacent, in sequence.
    //
    // The per-call granularity is its own defect — it breaks shaping and
    // kerning across a run and multiplies draw calls — and is filed as
    // T-RENDER-TEXT-RUN-PER-WORD-1 rather than absorbed here.
    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, base);
        pipeline.paint(graphics, {viewport, false, 0.0f});
        std::string painted;
        for (const auto& run : graphics.drawn_texts) painted += run;
        return painted.find(text) != std::string::npos;
    };

    // The external script seeded two todos via createElement/appendChild.
    EXPECT_TRUE(painted_has("Tick the checkbox to complete a task"));
    EXPECT_TRUE(painted_has("This one starts completed"));

    // The input autofocuses; type a task and press Enter to add it.
    ASSERT_TRUE(pipeline.focus_autofocus_input());
    pipeline.handle_text_input("Buy milk");

    Hummingbird::InputEvent enter{};
    enter.type = Hummingbird::EventType::KeyDown;
    enter.key.key = Hummingbird::Key::Enter;
    auto result = pipeline.handle_key_down(enter, base);
    EXPECT_TRUE(result.mutated);  // the keydown listener added a todo

    EXPECT_TRUE(painted_has("Buy milk"));

    // The hash-routed filter: switching to #/active hides the completed seed and
    // keeps the active tasks (7.2.5 hashchange re-filters in place).
    pipeline.set_location(base);
    auto frag = pipeline.navigate_fragment(base + "#/active");
    EXPECT_TRUE(frag.hash_changed);
    EXPECT_TRUE(painted_has("Buy milk"));                    // active → shown
    EXPECT_FALSE(painted_has("This one starts completed"));  // completed → hidden
}

TEST(DocumentPipelineTest, JsFocusMakesInputTheCaretTarget) {
    // element.focus() from JS makes an editable input the live caret target, so
    // subsequent typing lands in it (7.2.6).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } </style></head>
  <body>
    <input id="field">
    <script> document.getElementById('field').focus(); </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();  // runs the inline focus() call

    // The JS focus() routed to the input controller: the field is the caret target.
    EXPECT_TRUE(pipeline.has_focused_input());
    pipeline.handle_text_input("hello");
    auto value = pipeline.focused_input_value();
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(*value, "hello");
}

TEST(DocumentPipelineTest, JsFocusBlurDispatchFocusEvents) {
    // element.focus()/blur() from JS fire focus/blur (and change when the value
    // was edited), matching user-driven transitions (T-FOCUS-EVENTS-FROM-JS-1,
    // 7.7.2). The blur is triggered from a click handler, so it dispatches
    // re-entrantly while the click dispatch is still on the stack (7.7.1).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } input, p { display: block; } </style></head>
  <body>
    <input id="in" value="">
    <p id="log">start</p>
    <script>
      var el = document.getElementById('in');
      var log = document.getElementById('log');
      el.addEventListener('focus', function() { log.textContent = 'focus'; });
      el.addEventListener('input', function(e) { log.textContent = 'input:' + e.target.value; });
      el.addEventListener('change', function() { log.textContent = 'change'; });
      el.addEventListener('blur', function() { log.textContent = log.textContent + '+blur'; });
      document.addEventListener('click', function() { el.blur(); });
      el.focus();
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();  // registers listeners and calls el.focus()

    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
        pipeline.paint(graphics, {viewport, false, 0.0f});
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), text) != graphics.drawn_texts.end();
    };

    // The inline el.focus() made the field the caret target and fired `focus`.
    EXPECT_TRUE(pipeline.has_focused_input());
    EXPECT_TRUE(painted_has("focus"));

    // Type into the (JS-)focused field: `input` fires with the new value.
    pipeline.handle_text_input("hi");
    EXPECT_TRUE(painted_has("input:hi"));

    // A click runs the document listener, which calls el.blur() while the click
    // dispatch is on the stack. The edited field fires change then blur.
    DocumentPipeline::HitTestContext click{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    pipeline.dispatch_click(click);
    EXPECT_FALSE(pipeline.has_focused_input());
    EXPECT_TRUE(painted_has("change+blur"));
}

// The demo at example.dev/m9, driven through the real pipeline: a click handler
// queues a promise continuation and calls focus(), which re-enters the engine as
// a nested focus dispatch. The continuation must run after the click handler
// returns, not when the nested dispatch does (9.0.1). The platform-level test
// exercises the engine directly; this one proves the same holds across the real
// focus-sink round trip through DocumentPipeline.
TEST(DocumentPipelineTest, PromiseContinuationRunsAfterAReentrantFocusDispatch) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } input, p { display: block; } </style></head>
  <body>
    <p id="log"></p>
    <input id="field" value="">
    <script>
      var log = document.getElementById('log');
      function add(c) { log.textContent = log.textContent + c; }
      document.getElementById('field').addEventListener('focus', function() { add('2'); });
      document.addEventListener('click', function() {
        add('1');
        Promise.resolve().then(function() { add('4'); });
        document.getElementById('field').focus();
        add('3');
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    DocumentPipeline::HitTestContext click{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    pipeline.dispatch_click(click);

    graphics.drawn_texts.clear();
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.paint(graphics, {viewport, false, 0.0f});
    EXPECT_NE(std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), "1234"), graphics.drawn_texts.end());
}

TEST(DocumentPipelineTest, FragmentNavigationFiresHashchangeWithoutTeardown) {
    // navigate_fragment fires hashchange in place; the listener (and DOM) survive,
    // so a second fragment change fires again (7.2.5).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } p { display: block; } </style></head>
  <body>
    <p id="status">start</p>
    <script>
      window.addEventListener('hashchange', function() {
        document.getElementById('status').textContent = 'route:' + location.hash;
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};
    const std::string base = "https://example.dev/todo";

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, base);
    pipeline.set_location(base);
    pipeline.run_scripts();  // registers the hashchange listener

    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, base);
        pipeline.paint(graphics, {viewport, false, 0.0f});
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), text) != graphics.drawn_texts.end();
    };

    auto r1 = pipeline.navigate_fragment(base + "#/active");
    EXPECT_TRUE(r1.hash_changed);
    EXPECT_TRUE(r1.mutated);
    EXPECT_TRUE(painted_has("route:#/active"));

    // The listener survived (no document teardown): a second change fires again.
    auto r2 = pipeline.navigate_fragment(base + "#/completed");
    EXPECT_TRUE(r2.hash_changed);
    EXPECT_TRUE(painted_has("route:#/completed"));

    // Navigating to the same fragment reports no change.
    auto r3 = pipeline.navigate_fragment(base + "#/completed");
    EXPECT_FALSE(r3.hash_changed);
}

TEST(DocumentPipelineTest, CheckboxClickTogglesAndFiresChange) {
    // Clicking a checkbox toggles its checkedness (default action) and fires a
    // change event whose handler sees the new value (7.2.6).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } p { display: block; } </style></head>
  <body>
    <input type="checkbox" id="cb">
    <p id="status">start</p>
    <script>
      document.getElementById('cb').addEventListener('change', function(e) {
        document.getElementById('status').textContent = 'changed:' + e.target.checked;
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
        pipeline.paint(graphics, {viewport, false, 0.0f});
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), text) != graphics.drawn_texts.end();
    };

    // Click the checkbox (top-left 13x13 box): toggles on, change fires true.
    DocumentPipeline::HitTestContext click{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    auto r1 = pipeline.dispatch_click(click);
    EXPECT_TRUE(r1.mutated);
    EXPECT_TRUE(painted_has("changed:true"));

    // Clicking again toggles back off.
    auto r2 = pipeline.dispatch_click(click);
    EXPECT_TRUE(r2.mutated);
    EXPECT_TRUE(painted_has("changed:false"));
}

TEST(DocumentPipelineTest, InnerHtmlInChangeHandlerDoesNotCorruptDispatch) {
    // Regression: a checkbox `change` handler that rebuilds an ancestor via
    // innerHTML destroys the event target's own subtree mid-dispatch. The click's
    // trailing hit-test (and the stale render tree) must not then dereference a
    // freed node. innerHTML detaches the old subtree (keeps it alive) rather than
    // destroying it, so the dispatch completes and the container rebuilds cleanly.
    // This is the hazard the pinned TodoMVC harness surfaced (render() re-emits the
    // list on every change).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style> body { margin: 0; padding: 0; } </style></head>
  <body>
    <div id="box"><input type="checkbox" id="cb"></div>
    <p id="status">start</p>
    <script>
      document.getElementById('cb').addEventListener('change', function() {
        document.getElementById('status').textContent = 'changed';
        document.getElementById('box').innerHTML = '<span>rebuilt</span>';
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.run_scripts();

    const auto painted_has = [&](const char* text) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
        pipeline.paint(graphics, {viewport, false, 0.0f});
        return std::find(graphics.drawn_texts.begin(), graphics.drawn_texts.end(), text) != graphics.drawn_texts.end();
    };

    // Click the checkbox (top-left 13x13 box): change fires, the handler wipes and
    // rebuilds #box while #cb (the event target) is inside it.
    DocumentPipeline::HitTestContext click{Point{5.0f, 5.0f}, viewport, "https://example.dev", 0.0f, 1};
    auto r = pipeline.dispatch_click(click);
    EXPECT_TRUE(r.mutated);
    EXPECT_TRUE(painted_has("changed"));  // status updated (no crash)
    EXPECT_TRUE(painted_has("rebuilt"));  // #box rebuilt from innerHTML
}

TEST(DocumentPipelineTest, HackerNewsStyleCommentCollapse) {
    // Secondary proof (M7): reproduces Hacker News' hn.js comment-collapse exactly
    // — a document-delegated click handler that does `new URL(el.href, location)`
    // (needs the URL polyfill), routes a `.togg` click to a class-based collapse
    // (add `coll`, hide the `.comment` + child rows via `.noshow`, flip the toggle
    // label), then calls preventDefault. This exercises the two fixes that make
    // the real page work: the URL polyfill (so the handler doesn't throw before
    // collapsing) and preventDefault reporting (so the `javascript:void(0)` href
    // doesn't navigate).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    body { margin: 0; padding: 0; }
    .noshow { display: none; }
    .nosee { visibility: hidden; }
  </style></head>
  <body>
    <table><tbody>
      <tr class="athing comtr" id="c1"><td>
        <span class="ind" indent="0"></span>
        <a class="togg clicky" id="c1" n="1" href="javascript:void(0)">[-]</a>
        <div class="comment">Parent comment body</div>
      </td></tr>
      <tr class="athing comtr" id="c2"><td>
        <span class="ind" indent="1"></span>
        <a class="togg clicky" id="c2" n="1" href="javascript:void(0)">[-]</a>
        <div class="comment">Child comment body</div>
      </td></tr>
    </tbody></table>
    <script>
      function $(id){return document.getElementById(id);}
      function byClass(el,cl){return el?el.getElementsByClassName(cl):[];}
      function hasClass(el,cl){return el&&el.className?((' '+el.className+' ').indexOf(' '+cl+' ')>=0):false;}
      function addClass(el,cl){if(el&&!hasClass(el,cl))el.className=((el.className||'')+' '+cl).replace(/^ /,'');}
      function remClass(el,cl){if(el)el.className=(' '+(el.className||'')+' ').split(' '+cl+' ').join(' ').replace(/^ +| +$/g,'');}
      function upclass(el,cl){while(el){if(el.getAttribute&&hasClass(el,cl))return el;el=el.parentNode;}return null;}
      function vis(el,on){if(el){(on?remClass:addClass)(el,'nosee');}}
      function setshow(el,on){(on?remClass:addClass)(el,'noshow');}
      function nextcomm(el){while(el=el.nextElementSibling){if(hasClass(el,'comtr'))return el;}return null;}
      function ind(tr){var e=byClass(tr,'ind')[0];return e?parseInt(e.getAttribute('indent'),10):0;}
      function collstate(tr,coll){
        (coll?addClass:remClass)(tr,'coll');
        vis(byClass(tr,'votelinks')[0],!coll);
        setshow(byClass(tr,'comment')[0],!coll);
        var el=byClass(tr,'togg')[0];
        el.innerHTML=coll?('['+el.getAttribute('n')+' more]'):'[-]';
      }
      function kids(tr,show){var n=ind(tr);while((tr=nextcomm(tr))&&ind(tr)>n){setshow(tr,show);}}
      function toggleCollapse(id){var tr=$(id),coll=!hasClass(tr,'coll');collstate(tr,coll);kids(tr,!coll);}
      function onclick(ev){
        var el=upclass(ev.target,'clicky');
        if(el){
          var u=new URL(el.href,location);
          if(u.pathname=='/vote'){}
          else if(hasClass(el,'togg')){toggleCollapse(el.getAttribute('id'));}
          ev.preventDefault();
        }
      }
      document.addEventListener('click',onclick);
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    const Rect viewport{0, 0, 800, 600};
    const std::string base = "https://news.ycombinator.com/item?id=1";

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.set_location(base);
    pipeline.apply_styles_and_layout(graphics, viewport, base);
    pipeline.run_scripts();

    const auto painted = [&](const char* needle) {
        graphics.drawn_texts.clear();
        pipeline.apply_styles_and_layout(graphics, viewport, base);
        pipeline.paint(graphics, {viewport, false, 0.0f});
        std::string joined;
        for (const auto& t : graphics.drawn_texts) joined += t;
        return joined.find(needle) != std::string::npos;
    };

    // Before collapse: both comments visible.
    EXPECT_TRUE(painted("Parent comment body"));
    EXPECT_TRUE(painted("Child comment body"));

    // Click the parent's [-] toggle.
    pipeline.apply_styles_and_layout(graphics, viewport, base);
    auto toggle = center_by_class(pipeline.render_root(), "togg");
    ASSERT_TRUE(toggle.has_value()) << "collapse toggle not found";
    auto result = pipeline.dispatch_click({*toggle, viewport, base, 0.0f, 1});

    // The handler ran the collapse and called preventDefault, so the bogus
    // javascript:void(0) navigation is suppressed.
    EXPECT_TRUE(result.mutated);
    EXPECT_TRUE(result.default_prevented)
        << "preventDefault not reported — the page would navigate to javascript:void(0)";

    // After collapse: the parent's body and the child row are hidden; the toggle
    // label flips to the collapsed count.
    EXPECT_FALSE(painted("Parent comment body"));
    EXPECT_FALSE(painted("Child comment body"));
    EXPECT_TRUE(painted("1 more"));
}

TEST(DocumentPipelineTest, CollectsBackgroundImageLinksFromStyles) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      div { background-image: url(/img/background.png); }
    </style>
  </head>
  <body>
    <div>Box</div>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    const auto& links = pipeline.background_image_links();
    ASSERT_EQ(links.size(), 1u);
    EXPECT_EQ(links[0], "/img/background.png");
}

TEST(DocumentPipelineTest, PaintsBackgroundImagesFromResources) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      div { width: 10px; height: 10px; background-image: url(/img/background.png); }
    </style>
  </head>
  <body>
    <div>Box</div>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    ImageBitmap bitmap;
    bitmap.width = 1;
    bitmap.height = 1;
    bitmap.stride = 4;
    bitmap.format = PixelFormat::BGRA32;
    bitmap.pixels = {0, 0, 0, 255};
    const std::string image_url = "https://example.dev/img/background.png";
    ASSERT_TRUE(store.begin_request(image_url, ResourceType::Image));
    ASSERT_TRUE(store.mark_ready(image_url, ResourceType::Image, {}));
    ASSERT_TRUE(store.set_image(image_url, ResourceType::Image, std::move(bitmap)));

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    DocumentPipeline::PaintContext context{viewport, false, 0.0f};
    pipeline.paint(graphics, context);

    EXPECT_GT(graphics.image_calls, 0);
}

TEST(DocumentPipelineTest, PaintsFocusedInputTextWhenContentBoxCollapses) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head>
    <style>
      input { width: 280px; height: 10px; padding: 5px 7px; border: 1px solid #666; }
    </style>
  </head>
  <body>
    <input id="q" type="text" />
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 400, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    DocumentPipeline::HitTestContext hit{Point{12.0f, 12.0f}, viewport, "https://example.dev", 0.0f};
    ASSERT_TRUE(pipeline.focus_input_at(hit));

    auto edit = pipeline.handle_text_input("hello");
    ASSERT_TRUE(edit.handled);

    DocumentPipeline::PaintContext paint{viewport, false, 0.0f};
    pipeline.paint(graphics, paint);

    bool saw_typed_text = false;
    for (const auto& text : graphics.drawn_texts) {
        if (text == "hello") {
            saw_typed_text = true;
            break;
        }
    }
    EXPECT_TRUE(saw_typed_text);
}

TEST(DocumentPipelineTest, ContentHeightIncludesDescendantsBeyondRootHeightClamp) {
    std::string rows;
    rows.reserve(2048);
    for (int i = 0; i < 80; ++i) {
        rows += "<div>row</div>";
    }

    const std::string html =
        "<!doctype html><html><head><style>"
        "body{margin:0;padding:0;max-height:50%;}"
        "div{margin:0;padding:0;}"
        "</style></head><body>" +
        rows + "</body></html>";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    Rect viewport{0, 0, 800, 600};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    EXPECT_GT(pipeline.content_height(), 300.0f);
}

namespace {
using Hummingbird::Engine::DocumentModel;
using Hummingbird::Engine::DocumentScripting;

// Concatenated text of the element with the given id, or empty when absent.
std::string element_text_by_id(Hummingbird::DOM::Node* root, std::string_view id) {
    using Hummingbird::DOM::Element;
    using Hummingbird::DOM::Node;
    using Hummingbird::DOM::Text;

    std::function<Element*(Node*)> find = [&](Node* node) -> Element* {
        if (auto* element = dynamic_cast<Element*>(node)) {
            const auto* attr = element->find_attribute("id");
            if (attr && *attr == id) return element;
        }
        for (const auto& child : node->get_children()) {
            if (auto* found = find(child.get())) return found;
        }
        return nullptr;
    };
    Element* element = root ? find(root) : nullptr;
    if (!element) return {};

    std::string text;
    std::function<void(Node*)> collect = [&](Node* node) {
        if (auto* text_node = dynamic_cast<Text*>(node)) {
            text += text_node->get_text();
        }
        for (const auto& child : node->get_children()) collect(child.get());
    };
    collect(element);
    return text;
}
}  // namespace

TEST(DocumentScriptingTest, RunsInlineAndExternalScriptsInDocumentOrder) {
    // Three <script>s — inline, external, inline — each overwriting the same
    // element; the surviving value proves document-order execution (7.0.1).
    const std::string html = R"HTML(
<!doctype html>
<html>
  <body>
    <p id="out">initial</p>
    <script>document.getElementById('out').textContent = 'first-inline';</script>
    <script src="app.js"></script>
    <script>document.getElementById('out').textContent = 'second-inline';</script>
  </body>
</html>
)HTML";

    DocumentModel model;
    ASSERT_TRUE(model.parse_html(html).ok);
    ASSERT_EQ(model.document_scripts().size(), 3u);
    EXPECT_FALSE(model.document_scripts()[0].is_external());
    EXPECT_TRUE(model.document_scripts()[1].is_external());
    EXPECT_EQ(model.document_scripts()[1].src, "app.js");

    std::vector<std::string> looked_up;
    DocumentScripting scripting(Hummingbird::create_script_engine());
    const bool mutated = scripting.run_document_scripts(model, [&](std::string_view src) {
        looked_up.emplace_back(src);
        Hummingbird::Engine::ExternalScriptSource source;
        source.body = std::string_view("document.getElementById('out').textContent = 'external';");
        return source;
    });

    EXPECT_TRUE(mutated);
    ASSERT_EQ(looked_up.size(), 1u);
    EXPECT_EQ(looked_up[0], "app.js");
    // The last script in document order wins; if the external script had run
    // first or last the value would differ.
    EXPECT_EQ(element_text_by_id(model.dom_root(), "out"), "second-inline");
}

TEST(DocumentScriptingTest, ExternalScriptRunsBetweenInlineScripts) {
    const std::string html = R"HTML(
<html><body>
  <p id="out">initial</p>
  <script>document.getElementById('out').textContent = 'inline';</script>
  <script src="late.js"></script>
</body></html>
)HTML";

    DocumentModel model;
    ASSERT_TRUE(model.parse_html(html).ok);

    DocumentScripting scripting(Hummingbird::create_script_engine());
    (void)scripting.run_document_scripts(model, [&](std::string_view) {
        Hummingbird::Engine::ExternalScriptSource source;
        source.body = std::string_view("document.getElementById('out').textContent = 'external';");
        return source;
    });

    // The external script is last in document order, so its write survives.
    EXPECT_EQ(element_text_by_id(model.dom_root(), "out"), "external");
}

TEST(DocumentScriptingTest, MissingExternalScriptIsSkippedButInlineStillRuns) {
    // Fail-soft: a script whose fetch failed is skipped with a warning; the
    // rest of the document's scripts must still execute.
    const std::string html = R"HTML(
<html><body>
  <p id="out">initial</p>
  <script src="gone.js"></script>
  <script>document.getElementById('out').textContent = 'inline-ran';</script>
</body></html>
)HTML";

    DocumentModel model;
    ASSERT_TRUE(model.parse_html(html).ok);

    DocumentScripting scripting(Hummingbird::create_script_engine());
    const bool mutated = scripting.run_document_scripts(
        model, [&](std::string_view) { return Hummingbird::Engine::ExternalScriptSource{}; });

    EXPECT_TRUE(mutated);
    EXPECT_EQ(element_text_by_id(model.dom_root(), "out"), "inline-ran");
}

TEST(DocumentModelTest, ScriptCollectionFiltersNonJsTypesAndPrefersSrc) {
    const std::string html = R"HTML(
<html><body>
  <script type="application/json">{"data": 1}</script>
  <script type="module">import x from 'y';</script>
  <script type="text/javascript" src="a.js">ignored inline fallback</script>
  <script>var inline1 = true;</script>
</body></html>
)HTML";

    DocumentModel model;
    ASSERT_TRUE(model.parse_html(html).ok);

    const auto& scripts = model.document_scripts();
    ASSERT_EQ(scripts.size(), 2u);
    // JSON data block and module are skipped; src wins over inline body.
    EXPECT_TRUE(scripts[0].is_external());
    EXPECT_EQ(scripts[0].src, "a.js");
    EXPECT_TRUE(scripts[0].text.empty());
    EXPECT_FALSE(scripts[1].is_external());
    EXPECT_NE(scripts[1].text.find("inline1"), std::string::npos);
}

// T-DOM-DOCUMENT-BODY-1, the JS-visible half: the idiom that was broken is
// `document.body.appendChild(...)`, so the test is that idiom rendering — not
// that the property is merely non-undefined.
TEST(DocumentPipelineTest, DocumentBodyAppendChildRendersTheNewElement) {
    const std::string html = R"HTML(
<html>
  <head><style>body { margin: 0; } p { display: block; }</style></head>
  <body>
    <p id="existing">before</p>
    <script>
      var added = document.createElement('p');
      added.textContent = 'appended-to-body';
      document.body.appendChild(added);
      // The other two entry points, reported through the DOM so C++ can see them.
      var report = document.createElement('p');
      report.textContent = 'root:' + document.documentElement.tagName
        + ' head:' + (document.head ? document.head.tagName : 'MISSING')
        + ' same:' + (document.getElementById('existing').parentNode === document.body);
      document.body.appendChild(report);
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 400, 400};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    EXPECT_TRUE(pipeline.run_scripts()) << "appending to document.body is a DOM mutation";

    graphics.drawn_texts.clear();
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    pipeline.paint(graphics, {viewport, false, 0.0f});
    std::string joined;
    for (const auto& text : graphics.drawn_texts) joined += text;

    EXPECT_NE(joined.find("appended-to-body"), std::string::npos)
        << "the appended element must reach the screen, not just the DOM";
    EXPECT_NE(joined.find("before"), std::string::npos) << "and it must not replace what was already there";
    // `same:true` is the identity check: document.body is the same object the
    // rest of the DOM API hands out, not a fresh wrapper each read.
    EXPECT_NE(joined.find("root:HTML head:HEAD same:true"), std::string::npos) << "painted: " << joined;
}

// Story 9.5.2: the missing-API telemetry must reach a consumer. Before this,
// `IScriptEngine::missing_apis()` had no caller in src/ and the list was
// cleared on every navigation, so the data M12's scope is meant to come from
// was recorded and thrown away. The assertion is on the pipeline-level
// accessor, which is what the document-end log reads.
TEST(DocumentPipelineTest, MissingApiTelemetryIsReadableAtDocumentEnd) {
    const std::string html = R"HTML(
<html><body>
  <script>
    var x = new XMLHttpRequest();
    matchMedia('(min-width: 100px)');
    matchMedia('(min-width: 200px)');
  </script>
</body></html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.set_location("https://telemetry.test/page");
    pipeline.apply_styles_and_layout(graphics, viewport, "https://telemetry.test/page");
    pipeline.run_scripts();

    auto touched = pipeline.missing_apis();
    // Deduped per document: matchMedia was called twice and is reported once.
    EXPECT_EQ(touched, (std::vector<std::string>{"XMLHttpRequest", "matchMedia"}));
}

// This test used to pin the counters' BLIND SPOT — the fail-soft prelude stubs
// globals that get CALLED, so a missing *property* read as undefined and threw
// at the use site with nothing reported. Its failure message said: "if this ever
// reports something, property-level telemetry has been added and 9.5.2's 'lower
// bound' caveat can be relaxed."
//
// Story 10.0.4 added it, and this test failed exactly as instructed. Inverted
// rather than deleted, because the capability is worth pinning in the same place
// the gap was: a sentinel at the END of each watched object's prototype chain
// reports reads that missed everything real. Four gaps of this shape
// (document.body, window.console, location.pathname, a.href) were each found by
// hand-reading logs before it existed.
TEST(DocumentPipelineTest, MissingApiTelemetrySeesAbsentProperties) {
    const std::string html = R"HTML(
<html><body>
  <script>
    // A property this engine does not implement, read off `document` and off an
    // ordinary element. Both are now named rather than silently undefined.
    if (typeof document.hbNotARealProperty === 'undefined') { var noted = true; }
    var el = document.createElement('div');
    var w = el.hbAlsoNotReal;
  </script>
</body></html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    auto engine = Hummingbird::create_script_engine();
    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://telemetry.test/props");
    pipeline.run_scripts();

    const auto touched = pipeline.missing_apis();
    EXPECT_NE(std::find(touched.begin(), touched.end(), "document.hbNotARealProperty (undefined property read)"),
              touched.end())
        << "a missing document property must be named";
    EXPECT_NE(std::find(touched.begin(), touched.end(), "Element.hbAlsoNotReal (undefined property read)"),
              touched.end())
        << "a missing element property must be named";
}

// T-RESOURCE-REF-1 / T-CRASH-IMAGE-HEAVY-PAGE-1: the regression test for the
// crash. The browser died on seznam.cz because the render tree and the retained
// display list both cached raw pointers into ResourceStore memory, and the store
// frees decoded payloads at four points with no invalidation. Any paint between
// a free and the next re-point drew freed memory — which the log proved, by
// printing "image dimensions" that decoded to the engine's own log strings.
//
// This mutates the store underneath a live document in every way that used to
// free a payload, painting after each one. It cannot assert "no use-after-free"
// directly; what it asserts is the property that makes one impossible — nothing
// outside the store holds the pixels, so every path either draws current content
// or draws nothing.
TEST(DocumentPipelineTest, StoreMutationsUnderALiveDocumentNeverDrawFreedPixels) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    body { margin: 0; }
    #hero { width: 50px; height: 50px; background-image: url(bg.png); }
    img { width: 40px; height: 40px; }
  </style></head>
  <body>
    <div id="hero"></div>
    <img src="photo.png">
  </body>
</html>
)HTML";

    const std::string page = "https://example.dev";
    const std::string background_url = "https://example.dev/bg.png";
    const std::string photo_url = "https://example.dev/photo.png";

    const auto make_bitmap = [](std::uint8_t marker) {
        Hummingbird::ImageBitmap bitmap;
        bitmap.width = 4;
        bitmap.height = 4;
        bitmap.stride = 16;
        bitmap.pixels.assign(static_cast<size_t>(bitmap.stride) * bitmap.height, marker);
        return bitmap;
    };

    ResourceStore store;
    for (const auto& url : {background_url, photo_url}) {
        ASSERT_TRUE(store.begin_request(url, ResourceType::Image));
        ASSERT_TRUE(store.mark_ready(url, ResourceType::Image, "PNGDATA"));
        ASSERT_TRUE(store.set_image(url, ResourceType::Image, make_bitmap(1)));
    }

    auto provider = Hummingbird::create_resource_provider();
    auto engine = Hummingbird::create_script_engine();
    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, page);

    const auto paint_once = [&] {
        graphics.image_calls = 0;
        DocumentPipeline::PaintContext context{viewport, false, 0.0f};
        pipeline.paint(graphics, context);
        return graphics.image_calls;
    };

    // Baseline: both images draw, so the assertions below are about the payload
    // changing rather than about nothing being there in the first place.
    EXPECT_GT(paint_once(), 0) << "the document should draw its images to begin with";

    // 1. Replacement. set_image frees the bitmap it supersedes — the case that
    //    used to leave RenderImage::m_image pointing at freed memory.
    ASSERT_TRUE(store.set_image(photo_url, ResourceType::Image, make_bitmap(2)));
    EXPECT_GT(paint_once(), 0) << "a replaced payload must still paint, via the same handle";

    // 2. Becoming animated. set_animation drops the still image outright.
    Hummingbird::AnimatedImage animation;
    animation.frames.push_back(make_bitmap(3));
    animation.frames.push_back(make_bitmap(4));
    animation.delays_ms = {40, 40};
    ASSERT_TRUE(store.set_animation(photo_url, ResourceType::Image, std::move(animation)));
    EXPECT_GT(paint_once(), 0);

    // 3. The animation advancing, with nothing re-pointing the render tree. This
    //    is the case the reporter hit ("animation glyphs which kept rotating"):
    //    the tick used to re-point every image in the tree, and painting in the
    //    window between a frame change and that re-point drew a freed frame.
    ASSERT_TRUE(store.tick_animations(50));
    EXPECT_GT(paint_once(), 0) << "an advanced frame paints without any re-point";

    // 4. Failure. mark_failed drops both payloads.
    ASSERT_TRUE(store.mark_failed(photo_url, ResourceType::Image));
    EXPECT_NO_FATAL_FAILURE(paint_once()) << "a failed resource draws nothing, it does not fault";

    // 5. Navigation, with the previous document's tree and display list still
    //    alive. Every handle they hold is retired; none may resolve.
    store.clear();
    EXPECT_EQ(paint_once(), 0) << "after the store is cleared nothing resolves, so nothing is drawn";

    // 6. And a new document reusing the same slot indices must not be visible
    //    through the old tree's handles.
    ASSERT_TRUE(store.begin_request(photo_url, ResourceType::Image));
    ASSERT_TRUE(store.mark_ready(photo_url, ResourceType::Image, "PNGDATA"));
    ASSERT_TRUE(store.set_image(photo_url, ResourceType::Image, make_bitmap(9)));
    // The next document binding its own images is what REUSES the slot indices
    // the old tree's handles refer to. Without this the old handles are merely
    // out of range and the generation is never exercised — the step would pass
    // while testing nothing.
    const auto rebound = store.ref_for(photo_url, ResourceType::Image);
    EXPECT_EQ(rebound.index, 1u) << "the slot really was reused, so this is a real test";
    EXPECT_EQ(paint_once(), 0) << "a stale handle must not pick up the next document's image";
}

namespace {
// First render object whose element carries `id`.
const Hummingbird::Layout::RenderObject* find_render_by_id(const Hummingbird::Layout::RenderObject* node,
                                                           std::string_view id) {
    if (!node) return nullptr;
    if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node())) {
        if (const auto* value = element->find_attribute("id"); value && *value == id) {
            return node;
        }
    }
    for (const auto& child : node->get_children()) {
        if (const auto* found = find_render_by_id(child.get(), id)) return found;
    }
    return nullptr;
}
}  // namespace

// A replaced element takes its size from the pixels, and after T-RESOURCE-REF-1
// those pixels are reached through a handle resolved during LAYOUT rather than
// through a pointer the engine pushed in beforehand. If that resolve ever failed
// the box would collapse, the image would reserve no vertical space, and the
// content after it would ride up over where it is drawn — so this pins the size
// the layout actually gives it.
TEST(DocumentPipelineTest, AnImageReservesItsIntrinsicSizeDuringLayout) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>body { margin: 0; } p { margin: 0; }</style></head>
  <body>
    <img id="hero" src="hero.png">
    <p id="after">text below the image</p>
  </body>
</html>
)HTML";

    const std::string page = "https://example.dev";
    const std::string image_url = "https://example.dev/hero.png";

    Hummingbird::ImageBitmap bitmap;
    bitmap.width = 120;
    bitmap.height = 90;
    bitmap.stride = 480;
    bitmap.pixels.assign(static_cast<size_t>(bitmap.stride) * bitmap.height, 0);

    ResourceStore store;
    ASSERT_TRUE(store.begin_request(image_url, ResourceType::Image));
    ASSERT_TRUE(store.mark_ready(image_url, ResourceType::Image, "PNGDATA"));
    ASSERT_TRUE(store.set_image(image_url, ResourceType::Image, std::move(bitmap)));

    auto provider = Hummingbird::create_resource_provider();
    auto engine = Hummingbird::create_script_engine();
    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 400, 400};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, page);

    const auto* hero = find_render_by_id(pipeline.render_root(), "hero");
    ASSERT_NE(hero, nullptr) << "the image should be in the render tree";
    EXPECT_FLOAT_EQ(hero->get_rect().width, 120.0f);
    EXPECT_FLOAT_EQ(hero->get_rect().height, 90.0f) << "a collapsed height is what puts text over the image";

    // The real symptom is about what comes AFTER: the paragraph must start below
    // the image, not on top of it.
    const auto* after = find_render_by_id(pipeline.render_root(), "after");
    ASSERT_NE(after, nullptr);
    EXPECT_GE(after->get_rect().y, hero->get_rect().y + hero->get_rect().height)
        << "content after an image must clear it";
}

// --- the scroll event and its throttle (story 10.2.2) ------------------------
//
// The throttle is the load-bearing part. An unthrottled scroll event on a
// whole-document-relayout engine is a hang, not a feature: a single wheel
// gesture produces many offset changes, and firing a listener for each would
// run the page's handler dozens of times per gesture.
//
// It is enforced by DIFFING scroll positions once per frame rather than by
// counting events at each place a scroll can originate, so these tests drive
// the offset directly and then ask how many events came out.
TEST(DocumentPipelineTest, ScrollEventFiresOncePerFrameNotOncePerMove) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    body { margin: 0; padding: 0; }
    #pane { width: 100px; height: 100px; overflow: auto; }
    #tall { height: 900px; }
  </style></head>
  <body>
    <div id="pane"><div id="tall"></div></div>
    <p id="count">0</p>
    <script>
      window.__scrolls = 0;
      document.getElementById('pane').addEventListener('scroll', function () {
        window.__scrolls += 1;
        document.getElementById('count').textContent = String(window.__scrolls);
      });
    </script>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    // run_scripts reports whether the DOM MUTATED, and registering a listener
    // does not — so its return value says nothing here.
    (void)pipeline.run_scripts();
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    // The listener is registered but nothing has moved: no event.
    EXPECT_FALSE(pipeline.dispatch_scroll_events().handled) << "an unmoved document must not fire scroll";

    // Find the pane and move it SEVERAL times, as one wheel gesture would.
    const auto* root = pipeline.render_root();
    ASSERT_NE(root, nullptr);
    std::function<Hummingbird::Layout::RenderObject*(const Hummingbird::Layout::RenderObject*)> find_pane =
        [&](const Hummingbird::Layout::RenderObject* node) -> Hummingbird::Layout::RenderObject* {
        if (!node) return nullptr;
        if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node())) {
            if (const auto* id = element->find_attribute("id"); id && *id == "pane") {
                return const_cast<Hummingbird::Layout::RenderObject*>(node);
            }
        }
        for (const auto& child : node->get_children()) {
            if (auto* found = find_pane(child.get())) return found;
        }
        return nullptr;
    };
    auto* pane = find_pane(root);
    ASSERT_NE(pane, nullptr);

    pane->set_scroll_offset(Point{0.0f, 10.0f});
    pane->set_scroll_offset(Point{0.0f, 20.0f});
    pane->set_scroll_offset(Point{0.0f, 30.0f});

    // Three moves, ONE frame, one event.
    const auto first_frame = pipeline.dispatch_scroll_events();
    EXPECT_TRUE(first_frame.handled);
    EXPECT_TRUE(first_frame.mutated) << "the scroll listener did not update the count";
    ASSERT_NE(pipeline.render_root(), nullptr);
    const auto* count_after_first = find_render_by_id(pipeline.render_root(), "count");
    ASSERT_NE(count_after_first, nullptr);
    const auto read_count = [&]() -> std::string {
        const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(count_after_first->get_dom_node());
        if (!element || element->get_children().empty()) return {};
        const auto* text = dynamic_cast<const Hummingbird::DOM::Text*>(element->get_children().front().get());
        return text ? text->get_text() : std::string{};
    };
    EXPECT_EQ(read_count(), "1");

    // A frame in which nothing moved fires nothing — the throttle must not
    // become "fire every frame once anything has ever scrolled".
    EXPECT_FALSE(pipeline.dispatch_scroll_events().handled) << "a still frame must not fire scroll";

    // Moving again is a new frame and a new event.
    pane->set_scroll_offset(Point{0.0f, 60.0f});
    const auto second_frame = pipeline.dispatch_scroll_events();
    EXPECT_TRUE(second_frame.handled);
    EXPECT_TRUE(second_frame.mutated);
    EXPECT_EQ(read_count(), "2");
}

TEST(DocumentPipelineTest, ANewDocumentDoesNotInheritScrollEventState) {
    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    const Rect viewport{0, 0, 200, 200};
    const std::string tall_document = "<html><body style='margin:0'><div style='height:900px'></div></body></html>";

    ASSERT_TRUE(pipeline.parse_html(tall_document));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev/old");
    pipeline.sync_viewport_scroll(viewport, {0.0f, 120.0f});
    ASSERT_TRUE(pipeline.dispatch_scroll_events().handled);

    pipeline.reset();
    ASSERT_TRUE(pipeline.parse_html("<html><body style='margin:0'>new</body></html>"));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev/new");
    EXPECT_FALSE(pipeline.dispatch_scroll_events().handled)
        << "the new page fired a synthetic scroll event from the old page's position";
}

// has_unflushed_scroll (S007) is the flush's diff WITHOUT the flush. The Tab
// asks it after timers and animation frames run, to repaint a pane a callback
// moved, while the `scroll` event waits for the next frame's flush. So it must
// (1) see every move the flush would see, (2) fire nothing, and (3) leave the
// recorded positions alone, or the next flush would miss the event.
namespace {
constexpr const char* kTwoPanesHtml = R"HTML(
<!doctype html>
<html>
  <head><style>
    body { margin: 0; padding: 0; }
    .pane { width: 100px; height: 100px; overflow: auto; }
    .tall { height: 900px; }
    #page { height: 2000px; }
  </style></head>
  <body>
    <div id="a" class="pane"><div class="tall"></div></div>
    <div id="b" class="pane"><div class="tall"></div></div>
    <p id="count">0</p>
    <div id="page"></div>
    <script>
      window.__scrolls = 0;
      document.getElementById('a').addEventListener('scroll', function () {
        window.__scrolls += 1;
        document.getElementById('count').textContent = String(window.__scrolls);
        // A listener that scrolls another pane: per 10.2.2 that pane's event
        // belongs to the NEXT frame.
        document.getElementById('b').scrollTop = 40;
      });
    </script>
  </body>
</html>
)HTML";

struct TwoPanesFixture {
    ResourceStore store;
    std::unique_ptr<Hummingbird::IResourceProvider> provider = Hummingbird::create_resource_provider();
    std::unique_ptr<DocumentPipeline> pipeline;
    TestGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    bool load() {
        pipeline =
            std::make_unique<DocumentPipeline>(&store, provider.get(), nullptr, Hummingbird::create_script_engine());
        if (!pipeline->parse_html(kTwoPanesHtml)) return false;
        pipeline->apply_styles_and_layout(graphics, viewport, "https://example.dev");
        (void)pipeline->run_scripts();
        pipeline->apply_styles_and_layout(graphics, viewport, "https://example.dev");
        return pipeline->render_root() != nullptr;
    }
    Hummingbird::Layout::RenderObject* box(std::string_view id) const {
        return const_cast<Hummingbird::Layout::RenderObject*>(find_render_by_id(pipeline->render_root(), id));
    }
    // The listener's counter, read from the DOM (not the render tree, which a
    // mutation would make stale).
    std::string scroll_count() const {
        const auto* count = box("count");
        const auto* element = count ? dynamic_cast<const Hummingbird::DOM::Element*>(count->get_dom_node()) : nullptr;
        if (!element || element->get_children().empty()) return {};
        const auto* text = dynamic_cast<const Hummingbird::DOM::Text*>(element->get_children().front().get());
        return text ? text->get_text() : std::string{};
    }
};
}  // namespace

TEST(DocumentPipelineTest, HasUnflushedScrollSeesAPaneMoveWithoutFiringItsEvent) {
    TwoPanesFixture page;
    ASSERT_TRUE(page.load());
    auto* pane = page.box("a");
    ASSERT_NE(pane, nullptr);

    EXPECT_FALSE(page.pipeline->has_unflushed_scroll()) << "nothing has moved yet";

    pane->set_scroll_offset(Point{0.0f, 30.0f});
    EXPECT_TRUE(page.pipeline->has_unflushed_scroll());
    EXPECT_TRUE(page.pipeline->has_unflushed_scroll()) << "asking twice must give the same answer";
    EXPECT_EQ(page.scroll_count(), "0") << "the query ran the scroll listener";

    // The query left the recorded positions alone, so the flush still fires.
    const auto flushed = page.pipeline->dispatch_scroll_events();
    EXPECT_TRUE(flushed.handled) << "the query consumed the move the flush should have fired";
    page.pipeline->apply_styles_and_layout(page.graphics, page.viewport, "https://example.dev");
    EXPECT_EQ(page.scroll_count(), "1");
}

TEST(DocumentPipelineTest, HasUnflushedScrollIsFalseAfterAFlushUnlessAListenerMovedSomethingElse) {
    TwoPanesFixture page;
    ASSERT_TRUE(page.load());
    page.box("a")->set_scroll_offset(Point{0.0f, 30.0f});

    // The flush fires a's listener, which writes b.scrollTop. b's move is
    // recorded neither as flushed nor as fired: it is next frame's event, and
    // the query has to report it so the Tab repaints b now.
    ASSERT_TRUE(page.pipeline->dispatch_scroll_events().handled);
    EXPECT_TRUE(page.pipeline->has_unflushed_scroll()) << "b, moved by a's listener, waits for the next flush";

    ASSERT_TRUE(page.pipeline->dispatch_scroll_events().handled);
    EXPECT_FALSE(page.pipeline->has_unflushed_scroll()) << "a still frame after a flush has nothing unflushed";
    EXPECT_FALSE(page.pipeline->dispatch_scroll_events().handled) << "and the flush agrees";
}

TEST(DocumentPipelineTest, HasUnflushedScrollCoversThePageAndEmptyDocuments) {
    TwoPanesFixture page;
    // No document yet: no render tree, nothing to diff.
    page.pipeline = std::make_unique<DocumentPipeline>(&page.store, page.provider.get(), nullptr,
                                                       Hummingbird::create_script_engine());
    EXPECT_FALSE(page.pipeline->has_unflushed_scroll());

    ASSERT_TRUE(page.load());
    // The page itself (the Tab's viewport offset), not only panes.
    page.pipeline->sync_viewport_scroll(page.viewport, {0.0f, 120.0f});
    EXPECT_TRUE(page.pipeline->has_unflushed_scroll()) << "a page scroll is a scroll too";
    ASSERT_TRUE(page.pipeline->dispatch_scroll_events().handled);
    EXPECT_FALSE(page.pipeline->has_unflushed_scroll());

    // A new document starts with nothing unflushed, even though the old one
    // was left scrolled.
    page.pipeline->reset();
    ASSERT_TRUE(page.pipeline->parse_html("<html><body style='margin:0'>new</body></html>"));
    page.pipeline->apply_styles_and_layout(page.graphics, page.viewport, "https://example.dev/new");
    EXPECT_FALSE(page.pipeline->has_unflushed_scroll());
}

// A pane's scroll position must survive a DOM mutation.
//
// Story 10.2.1 moved scroll offsets ONTO the render objects, and the render tree
// is rebuilt wholesale on every DOM mutation — so a fresh tree starts unscrolled.
// The VIEWPORT was re-synced from the Tab afterwards, but nothing did the same
// for per-box offsets, so every pane silently jumped back to the top whenever
// script touched the DOM.
//
// That is not a corner case: it is any page with a scroll handler that updates
// something (a progress bar, a sticky header, a "load more" counter). The symptom
// is violent — the pane resets, which fires another scroll event, whose handler
// mutates again — so it presents as jitter rather than as a lost position.
TEST(DocumentPipelineTest, APanesScrollPositionSurvivesADomMutation) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    body { margin: 0; padding: 0; }
    #pane { width: 100px; height: 100px; overflow: auto; }
    #tall { height: 900px; }
  </style></head>
  <body>
    <div id="pane"><div id="tall"></div></div>
    <p id="log">idle</p>
  </body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    const auto find_pane = [&]() -> Hummingbird::Layout::RenderObject* {
        return const_cast<Hummingbird::Layout::RenderObject*>(find_render_by_id(pipeline.render_root(), "pane"));
    };

    auto* pane = find_pane();
    ASSERT_NE(pane, nullptr);
    ASSERT_GT(pane->scroll_range().y, 0.0f) << "the pane must be scrollable, or the case is vacuous";
    pane->set_scroll_offset(Point{0.0f, 300.0f});
    ASSERT_FLOAT_EQ(pane->scroll_offset().y, 300.0f);

    // A rebuild — which is what every DOM mutation causes.
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    auto* after = find_pane();
    ASSERT_NE(after, nullptr);
    // The render tree really was replaced, or the case is vacuous.
    ASSERT_NE(after, pane) << "the tree must have been rebuilt for this to test anything";
    EXPECT_FLOAT_EQ(after->scroll_offset().y, 300.0f) << "a rebuild must not scroll the pane back to the top";

    // And a rebuild whose content SHRANK past the stored offset re-clamps rather
    // than restoring an impossible position. Mutate the reported input itself:
    // the old 900px child leaves 800px of travel; 150px leaves only 50px.
    const auto* tall_render = find_render_by_id(pipeline.render_root(), "tall");
    ASSERT_NE(tall_render, nullptr);
    auto* tall_element = const_cast<Hummingbird::DOM::Element*>(
        dynamic_cast<const Hummingbird::DOM::Element*>(tall_render->get_dom_node()));
    ASSERT_NE(tall_element, nullptr);
    tall_element->set_attribute("style", "height: 150px");
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    auto* again = find_pane();
    ASSERT_NE(again, nullptr);
    ASSERT_LT(again->scroll_range().y, 300.0f) << "the fixture did not shrink past the stored offset";
    EXPECT_FLOAT_EQ(again->scroll_offset().y, again->scroll_range().y)
        << "the restored offset was not clamped to the new range";
}

// The counterpart: a NEW document starts at the top. Scroll positions belong to
// the document that was scrolled, not to the pipeline that outlives it.
TEST(DocumentPipelineTest, ANewDocumentStartsUnscrolled) {
    const std::string html = R"HTML(
<!doctype html>
<html>
  <head><style>
    body { margin: 0; padding: 0; }
    #pane { width: 100px; height: 100px; overflow: auto; }
    #tall { height: 900px; }
  </style></head>
  <body><div id="pane"><div id="tall"></div></div></body>
</html>
)HTML";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;
    Rect viewport{0, 0, 200, 200};

    const auto find_pane = [&]() -> Hummingbird::Layout::RenderObject* {
        std::function<Hummingbird::Layout::RenderObject*(const Hummingbird::Layout::RenderObject*)> visit =
            [&](const Hummingbird::Layout::RenderObject* node) -> Hummingbird::Layout::RenderObject* {
            if (!node) return nullptr;
            if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node())) {
                if (const auto* id = element->find_attribute("id"); id && *id == "pane") {
                    return const_cast<Hummingbird::Layout::RenderObject*>(node);
                }
            }
            for (const auto& child : node->get_children()) {
                if (auto* found = visit(child.get())) return found;
            }
            return nullptr;
        };
        return visit(pipeline.render_root());
    };

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    auto* pane = find_pane();
    ASSERT_NE(pane, nullptr);
    pane->set_scroll_offset(Point{0.0f, 300.0f});

    // The full navigation sequence: reset THEN parse. `reset` must run while the
    // DOM arena is still alive (see DocumentPipeline::reset), so parsing a second
    // document without it is not a supported shortcut.
    pipeline.reset();
    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");

    auto* fresh = find_pane();
    ASSERT_NE(fresh, nullptr);
    EXPECT_FLOAT_EQ(fresh->scroll_offset().y, 0.0f) << "a new document must start at the top";
}

namespace {
// The laid-out width of the element with `id`, or -1 when it has no box.
float laid_out_width(const DocumentPipeline& pipeline, std::string_view id) {
    std::function<float(const Hummingbird::Layout::RenderObject*)> find =
        [&](const Hummingbird::Layout::RenderObject* box) -> float {
        if (!box) return -1.0f;
        const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(box->get_dom_node());
        if (element) {
            const auto* value = element->find_attribute("id");
            if (value && *value == id) return box->get_rect().width;
        }
        for (const auto& child : box->get_children()) {
            const float width = find(child.get());
            if (width >= 0.0f) return width;
        }
        return -1.0f;
    };
    return find(pipeline.render_root());
}

// What Tab::relayout_if_viewport_changed does with a new window size.
void resize_like_the_tab(DocumentPipeline& pipeline, Hummingbird::IGraphicsContext& graphics, const Rect& viewport) {
    if (pipeline.needs_restyle_for_viewport(viewport)) {
        pipeline.apply_styles_and_layout(graphics, viewport, "https://example.dev");
    } else {
        pipeline.relayout(graphics, viewport);
    }
}
}  // namespace

// T-CSS-VIEWPORT-UNITS-1, the resize half: vw/vh resolve to px in the cascade,
// so a box sized in them keeps its old px after a resize unless the resize
// restyles. Before this, only a crossed @media breakpoint did.
TEST(DocumentPipelineTest, AViewportUnitBoxReresolvesWhenTheWindowIsResized) {
    const std::string html =
        "<html><head><style>body{margin:0} #half{width:50vw;height:10px}</style></head>"
        "<body><div id=\"half\"></div></body></html>";
    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    auto engine = Hummingbird::create_script_engine();
    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, {0, 0, 800, 600}, "https://example.dev");
    ASSERT_FLOAT_EQ(laid_out_width(pipeline, "half"), 400.0f);

    EXPECT_FALSE(pipeline.needs_restyle_for_viewport({0, 0, 800, 600})) << "same size, nothing to re-resolve";
    EXPECT_TRUE(pipeline.needs_restyle_for_viewport({0, 0, 1000, 600}));
    EXPECT_TRUE(pipeline.needs_restyle_for_viewport({0, 0, 800, 700})) << "vh pages depend on the height too";

    resize_like_the_tab(pipeline, graphics, {0, 0, 1000, 600});
    EXPECT_FLOAT_EQ(laid_out_width(pipeline, "half"), 500.0f);
    resize_like_the_tab(pipeline, graphics, {0, 0, 640, 480});
    EXPECT_FLOAT_EQ(laid_out_width(pipeline, "half"), 320.0f);
    pipeline.reset();
}

// The cost side: a page that uses no viewport unit and no @media rule keeps the
// plain relayout on resize. A full restyle per resized frame is real work on a
// large page, so it is only paid where it changes something.
TEST(DocumentPipelineTest, APageWithoutViewportUnitsDoesNotRestyleOnResize) {
    const std::string html =
        "<html><head><style>body{margin:0} #half{width:50%;height:10px}</style></head>"
        "<body><div id=\"half\"></div></body></html>";
    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    auto engine = Hummingbird::create_script_engine();
    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    TestGraphicsContext graphics;

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, {0, 0, 800, 600}, "https://example.dev");
    EXPECT_FALSE(pipeline.needs_restyle_for_viewport({0, 0, 1000, 600}));
    EXPECT_FALSE(pipeline.needs_restyle_for_viewport({0, 0, 800, 700}));
    // And relayout alone gives what a full restyle at the new size gives.
    resize_like_the_tab(pipeline, graphics, {0, 0, 1000, 600});
    DocumentPipeline fresh(&store, provider.get(), nullptr, Hummingbird::create_script_engine());
    ASSERT_TRUE(fresh.parse_html(html));
    fresh.apply_styles_and_layout(graphics, {0, 0, 1000, 600}, "https://example.dev");
    EXPECT_FLOAT_EQ(laid_out_width(pipeline, "half"), laid_out_width(fresh, "half"));
    EXPECT_GT(laid_out_width(pipeline, "half"), 400.0f) << "the percentage box did not follow the window";
    fresh.reset();
    pipeline.reset();
}

// T-HTML-IMPLIED-BODY-1, asserted on what is PAINTED: Albers's page omits
// <html>, <head> and <body>, and its paragraphs were built inside the
// display:none head, so the page painted no text at all. The fixture is the
// reported file verbatim; the UA stylesheet is the real one.
TEST(DocumentPipelineTest, APageWithoutHtmlHeadOrBodyTagsPaintsItsParagraphs) {
    std::ifstream file(std::string(HB_TEST_FIXTURE_DIR) + "/html/implied_body_cap.html", std::ios::binary);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const std::string html = buffer.str();
    ASSERT_FALSE(html.empty()) << "fixture missing";

    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    DocumentPipeline pipeline(&store, provider.get(), nullptr, std::move(engine));
    RecordingGraphicsContext graphics;
    Rect viewport{0, 0, 800, 600};

    ASSERT_TRUE(pipeline.parse_html(html));
    pipeline.apply_styles_and_layout(graphics, viewport, "http://127.0.0.1:8000/cap.html");
    pipeline.paint(graphics, {viewport, false, 0.0f});

    // Compared case-insensitively: the page's own `text-transform: capitalize`
    // decides the case, and that is not what this test is about.
    std::string painted;
    for (const auto& text : graphics.drawn_texts) painted += text + " ";
    std::transform(painted.begin(), painted.end(), painted.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* expected : {"iphone", "hello", "1st", "stop-me", "foo_bar", "co"}) {
        EXPECT_NE(painted.find(expected), std::string::npos) << expected << " not painted; painted: " << painted;
    }
    pipeline.reset();
}

// Hermes's fault in S043#2: the viewport-units flag was made sticky (never
// reset), and the suite still passed. One pipeline that styled a vw page and
// then a page without viewport units must not keep restyling on resize.
TEST(DocumentPipelineTest, TheViewportUnitFlagDoesNotOutliveThePageThatSetIt) {
    const std::string with_vw =
        "<html><head><style>body{margin:0} #half{width:50vw;height:10px}</style></head>"
        "<body><div id=\"half\"></div></body></html>";
    const std::string without_vw =
        "<html><head><style>body{margin:0} #half{width:50%;height:10px}</style></head>"
        "<body><div id=\"half\"></div></body></html>";
    ResourceStore store;
    auto provider = Hummingbird::create_resource_provider();
    DocumentPipeline pipeline(&store, provider.get(), nullptr, Hummingbird::create_script_engine());
    TestGraphicsContext graphics;

    ASSERT_TRUE(pipeline.parse_html(with_vw));
    pipeline.apply_styles_and_layout(graphics, {0, 0, 800, 600}, "https://example.dev");
    ASSERT_TRUE(pipeline.needs_restyle_for_viewport({0, 0, 1000, 600}));

    pipeline.reset();
    ASSERT_TRUE(pipeline.parse_html(without_vw));
    pipeline.apply_styles_and_layout(graphics, {0, 0, 800, 600}, "https://example.dev");
    EXPECT_FALSE(pipeline.needs_restyle_for_viewport({0, 0, 1000, 600}))
        << "the previous page's viewport units still force a restyle";
    pipeline.reset();
}
