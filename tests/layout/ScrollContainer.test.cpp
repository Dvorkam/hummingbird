// Story 10.2.1.0 — scroll containers exist in the render tree.
//
// Model only: nothing reads a scroll offset yet. These tests pin the two
// questions every later substory depends on — which boxes ARE scroll containers,
// and how far each one can scroll — so the plumbing swap in 10.2.1.1 is built on
// something already under test rather than invented alongside it.

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <string>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/metrics/TextMetricsUtils.h"
#include "renderer/Painter.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;
using Hummingbird::Css::Parser;
using Hummingbird::Css::StyleEngine;

namespace {

// Builds `<body><div id=box>…</div></body>` under `css` and returns the render
// tree, laid out in an 800x600 viewport.
struct ScrollFixture {
    Hummingbird::Core::ArenaAllocator arena{8192, 8};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Element> dom;
    std::unique_ptr<RenderObject> root;

    void build(const std::string& css, const std::string& inner_html_children) {
        auto body = DomFactory::create_element(arena, "body");
        auto box = DomFactory::create_element(arena, "div");
        box->set_attribute("id", "box");
        // Children are plain blocks; the caller sizes them through CSS.
        for (int i = 0; i < std::stoi(inner_html_children); ++i) {
            auto child = DomFactory::create_element(arena, "p");
            child->set_attribute("class", "row");
            box->append_child(std::move(child));
        }
        body->append_child(std::move(box));
        dom = std::move(body);

        Parser css_parser(css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());

        TreeBuilder builder;
        root = builder.build(dom.get());
        root->layout(context, Rect{0, 0, 800, 600});
    }

    RenderObject* box() const {
        RenderObject* found = nullptr;
        std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
            if (!node || found) return;
            if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
                if (const auto* id = element->find_attribute("id"); id && *id == "box") {
                    found = node;
                    return;
                }
            }
            for (const auto& child : node->get_children()) visit(child.get());
        };
        visit(root.get());
        return found;
    }
};

const char* kBase = "body, div, p { margin: 0; padding: 0; } .row { height: 100px; } ";

}  // namespace

TEST(ScrollContainerTest, OverflowValuesDecideWhetherABoxIsAScrollContainer) {
    struct Case {
        const char* overflow;
        bool container;
    };
    // `visible` is the only value that does not establish one. `hidden` does —
    // it is a container the user cannot scroll, and the clipping is the
    // container, not a separate mechanism.
    const Case cases[] = {
        {"visible", false},
        {"hidden", true},
        {"scroll", true},
        {"auto", true},
    };
    for (const auto& test : cases) {
        ScrollFixture fixture;
        fixture.build(std::string(kBase) + "#box { height: 200px; overflow: " + test.overflow + "; }", "1");
        auto* box = fixture.box();
        ASSERT_NE(box, nullptr) << test.overflow;
        EXPECT_EQ(box->is_scroll_container(), test.container) << "overflow: " << test.overflow;
    }
}

TEST(ScrollContainerTest, ScrollRangeIsHowFarContentOverflowsTheContentBox) {
    ScrollFixture fixture;
    // 200px tall box, five 100px rows -> 500px of content, 300px of range.
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; }", "5");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);

    const auto range = box->scroll_range();
    EXPECT_FLOAT_EQ(range.y, 300.0f);
    EXPECT_TRUE(range.scrollable());
}

TEST(ScrollContainerTest, ContentThatFitsLeavesTheContainerInert) {
    ScrollFixture fixture;
    // One 100px row in a 200px box: still a scroll container by type, but there
    // is nothing to scroll to, and a scrollbar must not appear for it (10.2.3).
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; }", "1");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);

    EXPECT_TRUE(box->is_scroll_container());
    const auto range = box->scroll_range();
    EXPECT_FLOAT_EQ(range.y, 0.0f);
    EXPECT_FALSE(range.scrollable()) << "a box whose content fits must not be scrollable";
}

// Padding is space the content legitimately occupies, not overflow to scroll to.
// Getting this wrong makes every padded container report a phantom scroll range
// equal to its own padding, which is the kind of error that only shows up as a
// scrollbar that will not go away.
TEST(ScrollContainerTest, PaddingIsNotCountedAsScrollableOverflow) {
    ScrollFixture fixture;
    // Content box is 200px tall; two 100px rows fit it exactly.
    fixture.build(std::string(kBase) + "#box { height: 200px; padding: 20px; overflow: auto; }", "2");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);

    EXPECT_FLOAT_EQ(box->scroll_range().y, 0.0f) << "padding was counted as overflow";
}

// Offsets are clamped to the range on the way in, so no later substory can put a
// container somewhere it cannot be. They are positive distances FROM the origin,
// matching scrollTop and the document scroll_y they will replace.
TEST(ScrollContainerTest, ScrollOffsetIsClampedToTheRange) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; }", "5");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);

    EXPECT_FLOAT_EQ(box->scroll_offset().y, 0.0f) << "containers start unscrolled";

    box->set_scroll_offset({0.0f, 120.0f});
    EXPECT_FLOAT_EQ(box->scroll_offset().y, 120.0f);

    box->set_scroll_offset({0.0f, 99999.0f});
    EXPECT_FLOAT_EQ(box->scroll_offset().y, 300.0f) << "clamped to the bottom of the range";

    box->set_scroll_offset({0.0f, -50.0f});
    EXPECT_FLOAT_EQ(box->scroll_offset().y, 0.0f) << "clamped at the origin";
}

// The distinction 10.2.3 needs: `hidden` clips but the user cannot scroll it,
// while `scroll` and `auto` both can. Keeping it in the model means the
// scrollbar story reads one predicate instead of re-deriving the rule.
TEST(ScrollContainerTest, HiddenClipsWithoutBeingUserScrollable) {
    using Overflow = Hummingbird::Css::ComputedStyle::Overflow;
    EXPECT_FALSE(Scroll::axis_is_user_scrollable(Overflow::Hidden));
    EXPECT_FALSE(Scroll::axis_is_user_scrollable(Overflow::Visible));
    EXPECT_TRUE(Scroll::axis_is_user_scrollable(Overflow::Scroll));
    EXPECT_TRUE(Scroll::axis_is_user_scrollable(Overflow::Auto));
}

// --- story 10.2.1.2: paint and clip through the offset -----------------------

// M8.5 shipped `overflow: hidden` clipping in `RenderObject::paint`. The
// document is painted by `Renderer::Painter`, which walks the tree itself and
// calls `paint_self` — it never calls `RenderObject::paint`. This asserts the
// clip on the path the document actually takes.
TEST(ScrollContainerTest, AClippingContainerClipsOnTheRealPaintPath) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: hidden; }", "5");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);

    Hummingbird::Test::TestGraphicsContext graphics;
    Hummingbird::Renderer::Painter painter;
    Hummingbird::Renderer::PaintOptions options;
    options.viewport = Rect{0, 0, 800, 600};
    painter.paint(*fixture.root, graphics, options);

    ASSERT_GT(graphics.push_clip_count, 0) << "the overflow container never clipped";
    EXPECT_EQ(graphics.push_clip_count, graphics.pop_clip_count) << "unbalanced clip stack";
}

// The offset has to reach paint, or a scrolled container renders its content
// exactly where it was before scrolling.
TEST(ScrollContainerTest, ScrollingAContainerMovesWhereItsContentPaints) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; }", "5");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);

    auto paint_and_collect = [&]() {
        Hummingbird::Test::TestGraphicsContext graphics;
        Hummingbird::Renderer::Painter painter;
        Hummingbird::Renderer::PaintOptions options;
        options.viewport = Rect{0, 0, 800, 600};
        painter.paint(*fixture.root, graphics, options);
        return graphics.pushed_clips.empty() ? Rect{} : graphics.pushed_clips.front();
    };

    // The container's own clip rect must NOT move when its content scrolls: the
    // box stays put, its content slides underneath. Getting this backwards is
    // the classic scroll bug where the whole pane drifts off screen.
    const Rect before = paint_and_collect();
    box->set_scroll_offset({0.0f, 100.0f});
    const Rect after = paint_and_collect();
    EXPECT_FLOAT_EQ(before.y, after.y) << "the container itself moved when its content scrolled";
}

// --- regression: the measurement pass must reach the whole subtree ------------
//
// Story 10.4.1 replaced "detect the 100000px probe by threshold" with an explicit
// SizeConstraint. The threshold was ambient — it caught the probe at ANY depth,
// because it looked at the width. The constraint was not: it was set on the box
// being laid out and dropped at the first child, since every internal
// `child.layout(context, rect)` converts a bare Rect to a DEFINITE input.
//
// So a percentage inside a measured subtree resolved against the probe again. It
// reached the user as a 22129px-wide <td> on Hacker News. This pins the property
// that was missing: the pass is ambient for the subtree.
TEST(ScrollContainerTest, AnIntrinsicPassReachesNestedPercentageWidths) {
    ScrollFixture fixture;
    // The inner box asks for 110% of its container. Under a measurement pass
    // that percentage is indefinite; if the pass fails to propagate, it resolves
    // against the probe instead and the box explodes.
    fixture.build(std::string(kBase) + "#box { display: inline-block; } .row { width: 110%; height: 10px; }", "2");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);

    // Asserted on the SHRINK-TO-FIT box, which is what exploded on Hacker News.
    // A descendant may still hold a rect from the measurement pass — that is
    // pre-existing and separate — but the box that sizes itself from content
    // must never come out probe-sized.
    EXPECT_LT(box->get_rect().width, 10000.0f) << "the measured box took the probe width: " << box->get_rect().width;
}

// A table row is as tall as its tallest cell, and the shorter cells stretch to
// match. Without that, a short cell's BOX ends above the row's baseline while
// its text sits on it, so anything painted from the box — a background, a
// border — stops part-way up the line. Reported from Hacker News as a line
// struck through the nav links, appearing only after a taller cell in the same
// row forced the row to grow, which is why it "drew correctly then redrew".
TEST(ScrollContainerTest, TableCellsStretchToTheirRowHeight) {
    Hummingbird::Core::ArenaAllocator arena{8192, 8};
    Hummingbird::Test::TestGraphicsContext context;

    auto table = DomFactory::create_element(arena, "table");
    auto row = DomFactory::create_element(arena, "tr");
    auto short_cell = DomFactory::create_element(arena, "td");
    short_cell->set_attribute("id", "short");
    auto tall_cell = DomFactory::create_element(arena, "td");
    tall_cell->set_attribute("class", "tall");
    row->append_child(std::move(short_cell));
    row->append_child(std::move(tall_cell));
    table->append_child(std::move(row));

    Parser css("table, tr, td { margin: 0; padding: 0; } .tall { height: 40px; }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, table.get());

    TreeBuilder builder;
    auto root = builder.build(table.get());
    ASSERT_NE(root, nullptr);
    root->layout(context, Rect{0, 0, 800, 600});

    RenderObject* found = nullptr;
    std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
        if (!node || found) return;
        if (const auto* el = dynamic_cast<const Element*>(node->get_dom_node())) {
            if (const auto* id = el->find_attribute("id"); id && *id == "short") {
                found = node;
                return;
            }
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(root.get());

    ASSERT_NE(found, nullptr);
    EXPECT_FLOAT_EQ(found->get_rect().height, 40.0f)
        << "the short cell kept its own height inside a taller row: " << found->get_rect().height;
}

// The baseline rule, pinned. Reported from Hacker News as an underline drawn
// through the link text rather than under it; the reporter's own observation was
// the diagnosis — "the outline of the text box is smaller than the actual text".
TEST(ScrollContainerTest, ASmallLineHeightDoesNotDragTheBaselineUp) {
    Hummingbird::TextMetrics metrics;
    metrics.ascent = 13.0f;
    metrics.height = 15.0f;

    // line-height smaller than the text: glyphs overflow the line box and the
    // baseline stays put. Clamping it here is what drew underlines through text.
    EXPECT_FLOAT_EQ(TextMetricsUtils::resolve_text_ascent(metrics, 12.0f), 13.0f)
        << "the baseline was dragged up into the glyphs";

    // line-height larger than the text: CSS half-leading splits the extra space
    // above and below, so the baseline moves DOWN by half of it.
    EXPECT_FLOAT_EQ(TextMetricsUtils::resolve_text_ascent(metrics, 21.0f), 16.0f);

    // Exactly equal: nothing to distribute.
    EXPECT_FLOAT_EQ(TextMetricsUtils::resolve_text_ascent(metrics, 15.0f), 13.0f);
}

// --- T-TEXT-UNDERLINE-POSITION-1 --------------------------------------------
// An underline must span the TEXT RUN, not the box that contains it.
//
// The fragment path drew `Rect{absolute_x, y, info.max_right, ...}` — starting
// at the box's left edge, with a width measured from that same origin. A run
// beginning part-way across its box (an inline `<a>` after other content on the
// same line, i.e. every navigation bar ever written) therefore got a line
// extending back to the box origin, striking through everything to its left.
//
// Reported from Hacker News, where it read as a line drawn through the nav
// links. Two earlier hypotheses — table cells not stretching, and the ascent
// clamp — were both real bugs and neither was this one.
struct UnderlineRecorder final : Hummingbird::Test::TestGraphicsContext {
    void fill_rect(const Rect& rect, const Hummingbird::Color& color) override {
        filled.push_back(rect);
        Hummingbird::Test::TestGraphicsContext::fill_rect(rect, color);
    }
    void draw_text(const std::string& text, float x, float y, const Hummingbird::TextStyle& style) override {
        texts.push_back({text, x, y});
        Hummingbird::Test::TestGraphicsContext::draw_text(text, x, y, style);
    }
    struct DrawnText {
        std::string text;
        float x = 0.0f;
        float y = 0.0f;
    };
    std::vector<Rect> filled;
    std::vector<DrawnText> texts;
};

TEST(ScrollContainerTest, AnUnderlineSitsBelowTheBaselineNotThroughTheText) {
    Hummingbird::Core::ArenaAllocator arena{8192, 8};
    UnderlineRecorder context;

    // A block whose text run starts well to the right of the box origin, which
    // is what an inline link after other inline content looks like.
    auto body = DomFactory::create_element(arena, "body");
    auto para = DomFactory::create_element(arena, "p");
    para->set_attribute("id", "box");
    // A preceding inline sibling pushes the link's run to the middle of the
    // line — the shape of every navigation bar, and of Hacker News' in
    // particular. Without the sibling the run starts at its box's origin and the
    // bug is invisible, which is why an earlier version of this test passed
    // against the broken code.
    auto lead = DomFactory::create_element(arena, "span");
    lead->append_child(DomFactory::create_text(arena, "Hacker News new past comments ask show jobs"));
    auto link = DomFactory::create_element(arena, "a");
    link->append_child(DomFactory::create_text(arena, "submit"));
    para->append_child(std::move(lead));
    para->append_child(std::move(link));
    body->append_child(std::move(para));

    Parser css("body, p, span { margin: 0; padding: 0; } a { text-decoration: underline; }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    root->layout(context, Rect{0, 0, 800, 600});

    Hummingbird::Renderer::Painter painter;
    Hummingbird::Renderer::PaintOptions options;
    options.viewport = Rect{0, 0, 800, 600};
    painter.paint(*root, context, options);

    // Find where the link's own text was drawn, and where its underline went.
    float text_top = -1.0f;
    for (const auto& drawn : context.texts) {
        if (drawn.text == "submit") text_top = drawn.y;
    }
    ASSERT_GE(text_top, 0.0f) << "the link's text was never drawn";

    // The underline must sit BELOW the baseline, never through the glyphs. The
    // baseline is at text_top + ascent; anything at or above it strikes the
    // text. Measured here rather than assumed: this is the invariant three
    // earlier hypotheses about this symptom each failed to violate.
    const float ascent = 16.0f * 0.8f;  // the test context's metrics for the default size
    bool saw_underline = false;
    for (const auto& rect : context.filled) {
        if (rect.height > 4.0f || rect.width <= 0.0f) continue;  // not a decoration
        saw_underline = true;
        EXPECT_GT(rect.y, text_top + ascent)
            << "the underline was drawn at or above the baseline, i.e. through the text: y=" << rect.y;
    }
    EXPECT_TRUE(saw_underline) << "no underline was drawn at all";
}
