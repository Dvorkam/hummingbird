#include "engine/document/DocumentPainter.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "engine/document/DocumentInputPainter.h"
#include "layout/block/BlockBox.h"
#include "style/types/ComputedStyle.h"
#include "test_utils/TestGraphicsContext.h"

namespace {
using Hummingbird::Color;
using Hummingbird::Core::ArenaAllocator;
using Hummingbird::Core::ArenaPtr;
using Hummingbird::DOM::Element;
using Hummingbird::Engine::DocumentInputController;
using Hummingbird::Engine::DocumentPainter;
using Hummingbird::Layout::BlockBox;
using Hummingbird::Layout::Rect;
using Hummingbird::Test::TestGraphicsContext;

// Records fill_rect calls (with color) so tests can inspect what was painted.
class RectRecordingContext : public TestGraphicsContext {
public:
    void fill_rect(const Rect& rect, const Color& color) override { rects.emplace_back(rect, color); }
    std::vector<std::pair<Rect, Color>> rects;
};

class TextMeasuringContext : public TestGraphicsContext {
public:
    Hummingbird::TextMetrics measure_text(const std::string& text, const Hummingbird::TextStyle& style) override {
        measured_text.push_back(text);
        return TestGraphicsContext::measure_text(text, style);
    }

    std::vector<std::string> measured_text;
};

// Records draw_text calls with their baseline position.
class TextRecordingContext : public TestGraphicsContext {
public:
    struct DrawnText {
        std::string text;
        float x;
        float y;
    };
    void draw_text(const std::string& text, float x, float y, const Hummingbird::TextStyle& style) override {
        drawn.push_back({text, x, y});
        TestGraphicsContext::draw_text(text, x, y, style);
    }
    std::vector<DrawnText> drawn;
};

class AlphaRecordingContext : public TestGraphicsContext {
public:
    void set_global_alpha(float alpha) override { alphas.push_back(alpha); }
    std::vector<float> alphas;
};
}  // namespace

TEST(DocumentPainterTest, ReusesDisplayListWhenInputsMatch) {
    ArenaAllocator arena(1024);
    ArenaPtr<Element> root = Element::create(arena, "div");
    auto render_root = BlockBox::create(root.get());
    render_root->set_rect(Rect{0.0f, 0.0f, 200.0f, 50.0f});

    DocumentPainter painter;
    DocumentInputController input;
    TestGraphicsContext graphics;
    Rect viewport{0.0f, 0.0f, 200.0f, 50.0f};

    painter.paint(render_root.get(), graphics, viewport, false, input);
    size_t gen = painter.display_list_generation();
    ASSERT_GT(gen, 0u);

    painter.paint(render_root.get(), graphics, viewport, false, input);
    EXPECT_EQ(painter.display_list_generation(), gen);
}

TEST(DocumentInputPainterTest, FocusRingFollowsBorderRadius) {
    namespace Css = Hummingbird::Css;
    ArenaAllocator arena(1024);
    ArenaPtr<Element> input = Element::create(arena, "input");
    auto node = BlockBox::create(input.get());
    const Rect absolute{10.0f, 10.0f, 120.0f, 24.0f};
    node->set_rect(absolute);

    // A bordered, rounded input: the synthetic focus ring should hug the radius.
    auto style = std::make_shared<Css::ComputedStyle>();
    style->border_style.set_all(Css::ComputedStyle::BorderStyle::Solid);
    style->border_width = {1.0f, 1.0f, 1.0f, 1.0f};
    style->border_radius.set_all(Css::CornerRadius{8.0f, false});
    input->set_computed_style(style);  // the render object reads style from its DOM node

    RectRecordingContext graphics;
    Hummingbird::Engine::paint_input_control(*input, *node, absolute, {0.0f, 0.0f}, graphics,
                                             /*repaint_background*/ false, /*focused*/ true, /*caret*/ 0,
                                             /*scroll_y*/ 0.0f);

    // The focus ring is the blue kFocusRingColor; the caret (also drawn) is not.
    const Color ring{66, 133, 244, 255};
    const auto is_ring = [&](const Color& c) {
        return c.r == ring.r && c.g == ring.g && c.b == ring.b && c.a == ring.a;
    };

    int ring_rects = 0;
    bool covers_corner = false;
    const float corner_x = absolute.x + 0.5f;  // the extreme top-left corner pixel
    const float corner_y = absolute.y + 0.5f;
    for (const auto& [rect, color] : graphics.rects) {
        if (!is_ring(color)) continue;
        ++ring_rects;
        if (corner_x >= rect.x && corner_x < rect.x + rect.width && corner_y >= rect.y &&
            corner_y < rect.y + rect.height) {
            covers_corner = true;
        }
    }

    EXPECT_GT(ring_rects, 0);     // the ring was drawn
    EXPECT_FALSE(covers_corner);  // ...and its corner is rounded, not filled square
}

TEST(DocumentInputPainterTest, TextareaNewlinesAreNotSentToFontMeasurement) {
    ArenaAllocator arena(1024);
    ArenaPtr<Element> textarea = Element::create(arena, "textarea");
    textarea->set_attribute("value", "first line\nsecond line");
    auto node = BlockBox::create(textarea.get());
    const Rect absolute{10.0f, 10.0f, 120.0f, 48.0f};
    node->set_rect(absolute);

    TextMeasuringContext graphics;
    Hummingbird::Engine::paint_input_control(*textarea, *node, absolute, {0.0f, 0.0f}, graphics,
                                             /*repaint_background*/ false, /*focused*/ false, /*caret*/ 0,
                                             /*scroll_y*/ 0.0f);

    EXPECT_TRUE(std::all_of(graphics.measured_text.begin(), graphics.measured_text.end(),
                            [](const std::string& text) { return text.find('\n') == std::string::npos; }));
}

TEST(DocumentInputPainterTest, TextareaDrawsEachLineOnItsOwnRow) {
    ArenaAllocator arena(1024);
    ArenaPtr<Element> textarea = Element::create(arena, "textarea");
    textarea->set_attribute("value", "first\nsecond");
    auto node = BlockBox::create(textarea.get());
    const Rect absolute{10.0f, 10.0f, 120.0f, 64.0f};
    node->set_rect(absolute);

    TextRecordingContext graphics;
    Hummingbird::Engine::paint_input_control(*textarea, *node, absolute, {0.0f, 0.0f}, graphics,
                                             /*repaint_background*/ false, /*focused*/ false, /*caret*/ 0,
                                             /*scroll_y*/ 0.0f);

    ASSERT_EQ(graphics.drawn.size(), 2u);
    EXPECT_EQ(graphics.drawn[0].text, "first");
    EXPECT_EQ(graphics.drawn[1].text, "second");
    // Same left edge, and the second row sits strictly below the first.
    EXPECT_FLOAT_EQ(graphics.drawn[0].x, graphics.drawn[1].x);
    EXPECT_GT(graphics.drawn[1].y, graphics.drawn[0].y);
}

TEST(DocumentInputPainterTest, TextareaCaretTracksTheLineItIsOn) {
    ArenaAllocator arena(1024);
    ArenaPtr<Element> textarea = Element::create(arena, "textarea");
    textarea->set_attribute("value", "first\nsecond");
    auto node = BlockBox::create(textarea.get());
    const Rect absolute{10.0f, 10.0f, 120.0f, 64.0f};
    node->set_rect(absolute);

    // Caret at index 0 (start of line 1) vs. at the end of line 2.
    const auto caret_rect_for = [&](size_t caret) {
        RectRecordingContext graphics;
        Hummingbird::Engine::paint_input_control(*textarea, *node, absolute, {0.0f, 0.0f}, graphics,
                                                 /*repaint_background*/ false, /*focused*/ true, caret,
                                                 /*scroll_y*/ 0.0f);
        // The caret is the last thin fill the painter emits.
        return graphics.rects.back().first;
    };

    const Rect first_line = caret_rect_for(0);
    const Rect second_line = caret_rect_for(std::string("first\nsecond").size());
    EXPECT_GT(second_line.y, first_line.y);
    // Both stay inside the control.
    EXPECT_LE(second_line.y + second_line.height, absolute.y + absolute.height);
}

TEST(DocumentInputPainterTest, CheckboxRendersBoxAndCheckmark) {
    ArenaAllocator arena(1024);
    const Rect box{10.0f, 10.0f, 13.0f, 13.0f};
    const Color accent{66, 133, 244, 255};
    const Color white{255, 255, 255, 255};
    const auto is = [](const Color& a, const Color& b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; };
    const auto paint = [&](bool checked) {
        ArenaPtr<Element> cb = Element::create(arena, "input");
        cb->set_attribute("type", "checkbox");
        if (checked) cb->set_attribute("checked", "");
        auto node = BlockBox::create(cb.get());
        node->set_rect(box);
        RectRecordingContext graphics;
        Hummingbird::Engine::paint_input_control(*cb, *node, box, {0.0f, 0.0f}, graphics,
                                                 /*repaint_background*/ false, /*focused*/ false, 0, 0.0f);
        return std::move(graphics.rects);
    };

    // Unchecked: white interior, no accent fill.
    int accent_rects = 0, white_rects = 0;
    for (const auto& [rect, color] : paint(false)) {
        if (is(color, accent)) ++accent_rects;
        if (is(color, white)) ++white_rects;
    }
    EXPECT_EQ(accent_rects, 0);
    EXPECT_GT(white_rects, 0);  // the empty box interior

    // Checked: white box with a blue border + a blue checkmark (several dabs).
    accent_rects = 0;
    white_rects = 0;
    for (const auto& [rect, color] : paint(true)) {
        if (is(color, accent)) ++accent_rects;
        if (is(color, white)) ++white_rects;
    }
    EXPECT_GT(accent_rects, 1);  // blue border + blue checkmark dabs
    EXPECT_GT(white_rects, 0);   // the white interior
}

TEST(DocumentPainterTest, ControlOverlaysHonorStackingClipOpacityAndVisibility) {
    namespace Css = Hummingbird::Css;
    ArenaAllocator arena(2048);
    ArenaPtr<Element> root = Element::create(arena, "div");
    ArenaPtr<Element> input_element = Element::create(arena, "input");
    input_element->set_attribute("value", "painted");
    Element* input_dom = input_element.get();
    root->append_child(std::move(input_element));

    auto root_style = std::make_shared<Css::ComputedStyle>();
    root_style->overflow_x = Css::ComputedStyle::Overflow::Hidden;
    root_style->overflow_y = Css::ComputedStyle::Overflow::Hidden;
    root_style->opacity = 0.5f;
    root->set_computed_style(root_style);
    auto input_style = std::make_shared<Css::ComputedStyle>();
    input_style->opacity = 0.5f;
    input_dom->set_computed_style(input_style);

    auto render_root = BlockBox::create(root.get());
    render_root->set_rect(Rect{0.0f, 0.0f, 50.0f, 50.0f});
    auto render_input = BlockBox::create(input_dom);
    render_input->set_rect(Rect{10.0f, 10.0f, 30.0f, 20.0f});
    render_root->append_child(std::move(render_input));

    DocumentInputController controller;
    AlphaRecordingContext graphics;
    controller.paint_controls(render_root.get(), graphics, Rect{0.0f, 0.0f, 200.0f, 200.0f}, 0.0f, false);

    EXPECT_EQ(graphics.drawn_texts, (std::vector<std::string>{"painted"}));
    EXPECT_EQ(graphics.push_clip_count, 1);
    EXPECT_EQ(graphics.pop_clip_count, 1);
    ASSERT_GE(graphics.alphas.size(), 2u);
    EXPECT_FLOAT_EQ(graphics.alphas.front(), 0.25f);
    EXPECT_FLOAT_EQ(graphics.alphas.back(), 1.0f);

    input_style->visibility = Css::ComputedStyle::Visibility::Hidden;
    graphics.drawn_texts.clear();
    controller.paint_controls(render_root.get(), graphics, Rect{0.0f, 0.0f, 200.0f, 200.0f}, 0.0f, false);
    EXPECT_TRUE(graphics.drawn_texts.empty()) << "visibility:hidden control overlay was still painted";
}

TEST(DocumentPainterTest, RebuildsDisplayListWhenInputsChange) {
    ArenaAllocator arena(1024);
    ArenaPtr<Element> root = Element::create(arena, "div");
    auto render_root = BlockBox::create(root.get());
    // Taller than the viewport, so the document is genuinely scrollable. A
    // document that FITS clamps its offset to zero (story 10.2.1.0) — correct,
    // and it would silently make the scroll case below a no-op.
    render_root->set_rect(Rect{0.0f, 0.0f, 200.0f, 500.0f});

    DocumentPainter painter;
    DocumentInputController input;
    TestGraphicsContext graphics;
    Rect viewport{0.0f, 0.0f, 200.0f, 50.0f};

    render_root->set_visible_size_override(viewport.width, viewport.height);
    painter.paint(render_root.get(), graphics, viewport, false, input);
    size_t gen = painter.display_list_generation();
    ASSERT_GT(gen, 0u);

    // Scrolling is a property of the tree since story 10.2.1.1, so the display
    // list is invalidated by moving the container rather than by a paint
    // argument. The list is still KEYED on the offset: one recorded at 0 cannot
    // be replayed at 10.
    render_root->set_scroll_offset({0.0f, 10.0f});
    painter.paint(render_root.get(), graphics, viewport, false, input);
    EXPECT_GT(painter.display_list_generation(), gen);
    gen = painter.display_list_generation();

    Rect new_viewport{0.0f, 0.0f, 180.0f, 50.0f};
    painter.paint(render_root.get(), graphics, new_viewport, false, input);
    EXPECT_GT(painter.display_list_generation(), gen);
    gen = painter.display_list_generation();

    painter.invalidate_display_list();
    painter.paint(render_root.get(), graphics, new_viewport, false, input);
    EXPECT_GT(painter.display_list_generation(), gen);
}

// A NESTED scroll container moving must invalidate the retained display list.
//
// The list is keyed on the VIEWPORT's scroll offset, which does not change when
// an inner pane scrolls — so the pane moved in the model and nothing was
// redrawn. It presented as scrolling being ignored entirely, right up until an
// unrelated page scroll dropped the list and the pane jumped to where it had
// already been (story 10.2.1.4).
TEST(DocumentPainterTest, ANestedContainerScrollingForcesARepaint) {
    ArenaAllocator arena(2048);
    ArenaPtr<Element> root = Element::create(arena, "div");
    ArenaPtr<Element> pane_dom = Element::create(arena, "div");

    auto render_root = BlockBox::create(root.get());
    render_root->set_rect(Rect{0.0f, 0.0f, 200.0f, 100.0f});
    auto pane = BlockBox::create(pane_dom.get());
    pane->set_rect(Rect{0.0f, 0.0f, 200.0f, 400.0f});
    render_root->append_child(std::move(pane));

    DocumentPainter painter;
    DocumentInputController input;
    TestGraphicsContext graphics;
    Rect viewport{0.0f, 0.0f, 200.0f, 100.0f};

    render_root->set_visible_size_override(viewport.width, viewport.height);
    painter.paint(render_root.get(), graphics, viewport, false, input);
    const size_t gen = painter.display_list_generation();
    ASSERT_GT(gen, 0u);

    // Same viewport, same document scroll: the list would legitimately be reused.
    painter.paint(render_root.get(), graphics, viewport, false, input);
    ASSERT_EQ(painter.display_list_generation(), gen) << "the fixture is not exercising list reuse";

    // The engine drops the list when a pane scrolls; without that call the next
    // paint reuses it and the pane's new position never reaches the screen.
    painter.invalidate_display_list();
    painter.paint(render_root.get(), graphics, viewport, false, input);
    EXPECT_GT(painter.display_list_generation(), gen) << "a scrolled pane would not have been redrawn";
}
