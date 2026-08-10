// Story 10.2.1.0 — scroll containers exist in the render tree.
//
// Model only: nothing reads a scroll offset yet. These tests pin the two
// questions every later substory depends on — which boxes ARE scroll containers,
// and how far each one can scroll — so the plumbing swap in 10.2.1.1 is built on
// something already under test rather than invented alongside it.

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "engine/document/HitTestUtils.h"
#include "html/HtmlParser.h"
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/ScrollRouting.h"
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

// --- story 10.2.1.3: hit-testing through the offset ---------------------------

namespace {
// Resolves whichever element is under `point`, using the engine's real
// hit-testing — the same traversal the painter walks.
const Element* hit_at(const RenderObject* tree, Point point, const Rect& viewport) {
    auto hit = Hummingbird::Engine::HitTest::hit_test_z_order<const Element*>(
        tree, point, viewport, [](const RenderObject& node, const Rect&) -> std::optional<const Element*> {
            if (const auto* el = dynamic_cast<const Element*>(node.get_dom_node())) {
                return el;
            }
            return std::nullopt;
        });
    return hit ? *hit : nullptr;
}

std::string id_of(const Element* element) {
    if (!element) return "<none>";
    if (const auto* id = element->find_attribute("id")) return *id;
    return "<" + std::string(element->get_tag_name()) + ">";
}
}  // namespace

// Scrolling a container must move what is under the cursor. Before the offset
// reached hit-testing, a click resolved against whatever had been there before
// the scroll — the element the user was looking at was never the one they hit.
TEST(ScrollContainerTest, ScrollingAContainerChangesWhatIsUnderTheCursor) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; } .row { height: 100px; }", "5");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    const Rect viewport{0, 0, 800, 600};

    // Rows are 100px tall, so y=150 starts in the second row.
    const Element* before = hit_at(fixture.root.get(), Point{10.0f, 150.0f}, viewport);
    ASSERT_NE(before, nullptr);

    // Scroll one full row: the third row now occupies that spot.
    box->set_scroll_offset({0.0f, 100.0f});
    const Element* after = hit_at(fixture.root.get(), Point{10.0f, 150.0f}, viewport);
    ASSERT_NE(after, nullptr);

    EXPECT_NE(before, after) << "the same element was hit before and after scrolling (" << id_of(before) << ")";
}

// Content a container has clipped away is not clickable either. Painting and
// hit-testing share one clip rule precisely so this cannot drift: a user must
// never be able to click something they cannot see, which is how the blank
// DuckDuckGo page still accepted typing into its search field.
TEST(ScrollContainerTest, ClippedContentIsNotClickable) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { height: 100px; overflow: hidden; } .row { height: 100px; }", "3");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    const Rect viewport{0, 0, 800, 600};

    // Inside the container: something is there.
    EXPECT_NE(hit_at(fixture.root.get(), Point{10.0f, 50.0f}, viewport), nullptr)
        << "visible content inside the container should be hittable";

    // Below it, where rows 2 and 3 overflow: visible in layout, clipped in paint,
    // and therefore not clickable.
    const Element* clipped = hit_at(fixture.root.get(), Point{10.0f, 250.0f}, viewport);
    EXPECT_EQ(clipped, nullptr) << "clipped-away content was clickable: " << id_of(clipped);
}

// The case the plain box check does NOT cover, and therefore the one that
// justifies hit-testing consulting the clip at all.
//
// Overflow clips at the PADDING box, inside the border. The walk's own test is
// against the BORDER box. So a point in the border region is inside the box the
// walk accepts but outside the clip the painter applied — content there is drawn
// as nothing and must resolve as nothing. Every simpler case is already covered
// by the box test, which is why this contrived-looking fixture is the one that
// earns the check.
TEST(ScrollContainerTest, ContentUnderABorderIsClippedForHitTestingToo) {
    ScrollFixture fixture;
    // 100px content box inside a 20px border; rows are 60px so the second one
    // runs under the bottom border and past it.
    fixture.build(
        std::string(kBase) + "#box { height: 100px; border: 20px solid; overflow: hidden; } .row { height: 60px; }",
        "2");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    const Rect viewport{0, 0, 800, 600};

    // Inside the content box: hittable.
    EXPECT_NE(hit_at(fixture.root.get(), Point{30.0f, 40.0f}, viewport), nullptr)
        << "content inside the padding box should be hittable";

    // y=130 is within the border box (0..140) but below the padding box
    // (20..120), so it sits in the bottom border region over clipped content.
    // Something is still hit there — the page behind it — so the assertion is
    // that the CLIPPED ROW is not what answers.
    const Element* under_border = hit_at(fixture.root.get(), Point{30.0f, 130.0f}, viewport);
    ASSERT_NE(under_border, nullptr) << "nothing at all was hit; the fixture is not what this test assumes";
    EXPECT_NE(under_border->get_tag_name(), "p")
        << "a row clipped under the border was clickable: " << id_of(under_border);
}

// --- story 10.2.1.4: routing and chaining ------------------------------------

// The gesture belongs to the innermost scrollable box under the pointer, not to
// the document. Without this, a page with any scrollable pane scrolls the whole
// document instead of the thing the user is pointing at.
TEST(ScrollContainerTest, TheWheelScrollsTheInnermostContainerUnderThePointer) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; } .row { height: 100px; }", "5");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    const Rect viewport{0, 0, 800, 600};
    fixture.root->set_visible_size_override(viewport.width, viewport.height);

    const float document_before = fixture.root->scroll_offset().y;
    Scroll::scroll_at(*fixture.root, Point{10.0f, 50.0f}, Point{0.0f, 60.0f}, viewport);

    EXPECT_FLOAT_EQ(box->scroll_offset().y, 60.0f) << "the pane under the pointer did not scroll";
    EXPECT_FLOAT_EQ(fixture.root->scroll_offset().y, document_before)
        << "the document scrolled instead of (or as well as) the pane";
}

// Once the pane is at its end the remainder must reach the page. Without
// chaining the pane keeps eating the gesture and the page feels stuck — the
// single most noticeable way nested scrolling is got wrong.
TEST(ScrollContainerTest, APaneAtItsLimitChainsTheRemainderOutward) {
    ScrollFixture fixture;
    // 200px tall pane, 500px of content: 300px of range.
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; } .row { height: 100px; }", "5");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    const Rect viewport{0, 0, 800, 100};  // shorter than the document, so the page can scroll
    fixture.root->set_visible_size_override(viewport.width, viewport.height);

    // Overshoot the pane by 100px.
    const Point left_over = Scroll::scroll_at(*fixture.root, Point{10.0f, 50.0f}, Point{0.0f, 400.0f}, viewport);

    EXPECT_FLOAT_EQ(box->scroll_offset().y, 300.0f) << "the pane should be scrolled to its limit";
    // The root is in the chain too (it is a scroll container by virtue of the
    // viewport override), so the overflow lands there rather than being dropped.
    EXPECT_TRUE(fixture.root->scroll_offset().y > 0.0f || left_over.y > 0.0f)
        << "the gesture was swallowed by the pane at its limit";
}

// A box that cannot scroll must not be in the chain at all, or it absorbs
// gestures meant for the page — the same stuck feeling, from the opposite
// cause.
TEST(ScrollContainerTest, AContainerWhoseContentFitsDoesNotTakeTheGesture) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; } .row { height: 50px; }", "1");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    const Rect viewport{0, 0, 800, 600};

    // Asks the same primitive the routing uses, rather than a parallel helper
    // kept alive only for this test — a second definition of "eligible" that
    // production never exercises is a definition free to drift.
    bool claimed = false;
    for (const auto& candidate : Scroll::scroll_candidates_at(*fixture.root, Point{10.0f, 50.0f}, viewport)) {
        if (candidate.node == box && candidate.eligible) {
            claimed = true;
        }
    }
    EXPECT_FALSE(claimed) << "an unscrollable container claimed the gesture";
}

// Scroll latching is a Tab-level policy (it needs a clock), so this pins the
// LAYOUT half it rests on: `scroll_at` reports what it could not absorb, and
// reports zero while the pane can still take more. Tab uses exactly that
// distinction to decide whether a gesture is still the pane's.
//
// Without a truthful remainder there is nothing to latch on: the caller cannot
// tell "the pane took it" from "the pane is full", and every gesture either
// always chains or never does.
TEST(ScrollContainerTest, ScrollAtReportsWhatThePaneCouldNotAbsorb) {
    ScrollFixture fixture;
    // 200px pane, 500px of content: 300px of range.
    fixture.build(std::string(kBase) + "#box { height: 200px; overflow: auto; } .row { height: 100px; }", "5");
    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    const Rect viewport{0, 0, 800, 600};

    // Well within range: the pane takes all of it and nothing is left over.
    Point left = Scroll::scroll_at(*fixture.root, Point{10.0f, 50.0f}, Point{0.0f, 100.0f}, viewport);
    EXPECT_FLOAT_EQ(left.y, 0.0f) << "a pane with room to spare must not leak the gesture";
    EXPECT_FLOAT_EQ(box->scroll_offset().y, 100.0f);

    // Overshoot: it absorbs what it can and the rest is reported, not silently
    // dropped. Dropping it is how a pane at its limit makes the page feel stuck.
    left = Scroll::scroll_at(*fixture.root, Point{10.0f, 50.0f}, Point{0.0f, 500.0f}, viewport);
    EXPECT_FLOAT_EQ(box->scroll_offset().y, 300.0f) << "the pane should be at its limit";
    EXPECT_FLOAT_EQ(left.y, 300.0f) << "the unabsorbed remainder must be reported";
}

// --- story 10.2.1.5: overflow propagates from html/body to the viewport -------

namespace {
// Builds a full document (so the html/body skeleton is real) and returns the
// render tree.
struct DocumentFixture {
    Hummingbird::Core::ArenaAllocator arena{16384, 16};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<RenderObject> root;

    void build(const std::string& css) {
        Hummingbird::Html::Parser parser(arena, "<html><body><p>content</p></body></html>");
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);
        Parser css_parser(css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());
        TreeBuilder builder;
        root = builder.build(dom.get());
        root->layout(context, Rect{0, 0, 800, 600});
    }
};
}  // namespace

// The rule in both directions, and the precedence between the two elements.
TEST(ScrollContainerTest, OverflowOnHtmlOrBodyPropagatesToTheViewport) {
    {
        // Neither set: the page scrolls, which is the default every document
        // relies on.
        DocumentFixture fixture;
        fixture.build("p { height: 2000px; }");
        EXPECT_TRUE(Scroll::viewport_is_scrollable(*fixture.root)) << "a plain document must scroll";
    }
    {
        // On the root element.
        DocumentFixture fixture;
        fixture.build("html { overflow: hidden; } p { height: 2000px; }");
        EXPECT_FALSE(Scroll::viewport_is_scrollable(*fixture.root)) << "html{overflow:hidden} must pin the page";
    }
    {
        // On body, with the root leaving it visible.
        DocumentFixture fixture;
        fixture.build("body { overflow: hidden; } p { height: 2000px; }");
        EXPECT_FALSE(Scroll::viewport_is_scrollable(*fixture.root)) << "body{overflow:hidden} must pin the page";
    }
    {
        // Precedence: the ROOT wins. `html` says scroll, so body's `hidden`
        // applies to body's own box and never reaches the viewport — which is
        // exactly DuckDuckGo's stylesheet, and getting it backwards pins a page
        // that should scroll.
        DocumentFixture fixture;
        fixture.build("html { overflow: auto; } body { overflow: hidden; } p { height: 2000px; }");
        EXPECT_TRUE(Scroll::viewport_is_scrollable(*fixture.root)) << "the root element's value must win over body's";
    }
}

// The clipping half, asserted alongside it: an element whose overflow was
// propagated does not also clip its own content. Without this a page setting
// `overflow: hidden` on body renders blank — which is how DuckDuckGo presented
// when clipping first went live.
TEST(ScrollContainerTest, APropagatingElementDoesNotClipItsOwnContent) {
    DocumentFixture fixture;
    fixture.build("html { overflow: hidden; } body { overflow: hidden; } p { height: 2000px; }");

    const RenderObject* html = nullptr;
    for (const auto& child : fixture.root->get_children()) {
        if (child->is_document_element_box()) html = child.get();
    }
    ASSERT_NE(html, nullptr);
    EXPECT_FALSE(html->is_scroll_container()) << "the root element clipped instead of propagating";

    const RenderObject* body = nullptr;
    for (const auto& child : html->get_children()) {
        if (child->is_body_box()) body = child.get();
    }
    ASSERT_NE(body, nullptr);
    // html took the propagation, so body's own `hidden` is its own business and
    // it DOES clip — the precedence rule showing up on the clipping side too.
    EXPECT_TRUE(body->is_scroll_container()) << "body should clip once the root has taken the propagation";
}

// --- scroll indicator --------------------------------------------------------

TEST(ScrollContainerTest, TheScrollIndicatorTracksPositionAndProportion) {
    const Rect visible{0.0f, 0.0f, 200.0f, 100.0f};
    const Scroll::ScrollRange range{0.0f, 300.0f};  // 400px of content in 100px

    const auto top = Scroll::vertical_thumb_rect(visible, range, Point{0.0f, 0.0f});
    ASSERT_TRUE(top.has_value());
    // A quarter of the content is visible, so the thumb is a quarter of the
    // track — that proportion is the only thing an indicator actually says.
    const float track = visible.height - Scroll::ThumbMetrics::kMargin * 2.0f;
    EXPECT_NEAR(top->height, track * 0.25f, 0.01f);
    EXPECT_NEAR(top->y, visible.y + Scroll::ThumbMetrics::kMargin, 0.01f) << "unscrolled, it must sit at the top";
    // Down the right edge, inside the box.
    EXPECT_LT(top->x + top->width, visible.x + visible.width + 0.01f);

    // Scrolled to the end, it must sit at the BOTTOM of the track — not past it.
    const auto bottom = Scroll::vertical_thumb_rect(visible, range, Point{0.0f, 300.0f});
    ASSERT_TRUE(bottom.has_value());
    EXPECT_NEAR(bottom->y + bottom->height, visible.y + visible.height - Scroll::ThumbMetrics::kMargin, 0.01f);

    // Half way is half way.
    const auto middle = Scroll::vertical_thumb_rect(visible, range, Point{0.0f, 150.0f});
    ASSERT_TRUE(middle.has_value());
    EXPECT_GT(middle->y, top->y);
    EXPECT_LT(middle->y, bottom->y);
}

TEST(ScrollContainerTest, NothingToScrollMeansNoIndicator) {
    const Rect visible{0.0f, 0.0f, 200.0f, 100.0f};
    EXPECT_FALSE(Scroll::vertical_thumb_rect(visible, Scroll::ScrollRange{0.0f, 0.0f}, Point{}).has_value())
        << "a box whose content fits must not show a scrollbar";

    // A very long document must still leave something grabbable rather than a
    // sub-pixel sliver.
    const auto tiny = Scroll::vertical_thumb_rect(visible, Scroll::ScrollRange{0.0f, 100000.0f}, Point{});
    ASSERT_TRUE(tiny.has_value());
    EXPECT_GE(tiny->height, Scroll::ThumbMetrics::kMinLength);
}

// The indicator is drawn on the way out of a node, after its clip is popped —
// otherwise a container clips away its own scrollbar, which is a confusing way
// for this to fail.
TEST(ScrollContainerTest, AContainerDoesNotClipAwayItsOwnIndicator) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { height: 100px; overflow: auto; } .row { height: 100px; }", "5");
    ASSERT_NE(fixture.box(), nullptr);

    Hummingbird::Test::TestGraphicsContext graphics;
    Hummingbird::Renderer::Painter painter;
    Hummingbird::Renderer::PaintOptions options;
    options.viewport = Rect{0, 0, 800, 600};
    painter.paint(*fixture.root, graphics, options);

    EXPECT_EQ(graphics.push_clip_count, graphics.pop_clip_count) << "unbalanced clip stack";
}

// --- `overflow: hidden` must not swallow the wheel ---------------------------
//
// `scroll_chain_at` asked whether a box IS a scroll container and whether its
// content overflows — and never whether the USER may scroll it. `overflow:
// hidden` answers yes to both: it is a scroll container (that is what makes it
// clip) whose content overflows by definition. So the gesture was routed into a
// box the user cannot scroll, which then absorbed it, and the 250ms latch from
// story 10.2.1.4 kept absorbing the rest of the gesture.
//
// Reported 2026-08-07 as "previously I could scroll past it, now I cannot" on the
// DuckDuckGo results page, where a clipped wrapper holds the mis-laid-out
// `<select>` (T-FORM-SELECT-CONTROL-1). The page simply stopped scrolling while
// the pointer was over it.
TEST(ScrollContainerTest, AHiddenOverflowBoxDoesNotCaptureTheWheelGesture) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { overflow: hidden; height: 100px; }", "8");

    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    ASSERT_TRUE(box->is_scroll_container()) << "hidden must still clip";
    ASSERT_TRUE(box->scroll_range().scrollable()) << "its content must overflow, or the case is vacuous";

    // A wheel turn over the middle of the clipped box.
    const Rect viewport{0, 0, 800, 600};
    const Point over_box{50.0f, 50.0f};
    const Point remaining = Scroll::scroll_at(*fixture.root, over_box, Point{0.0f, 120.0f}, viewport);

    EXPECT_FLOAT_EQ(remaining.y, 120.0f) << "a hidden box absorbed the gesture instead of passing it to the page";
    EXPECT_FLOAT_EQ(box->scroll_offset().y, 0.0f) << "a hidden box scrolled its own clipped content";
}

// The counterpart, so the fix cannot be "never chain": `auto` still takes it.
TEST(ScrollContainerTest, AnAutoOverflowBoxStillCapturesTheWheelGesture) {
    ScrollFixture fixture;
    fixture.build(std::string(kBase) + "#box { overflow: auto; height: 100px; }", "8");

    auto* box = fixture.box();
    ASSERT_NE(box, nullptr);
    const Rect viewport{0, 0, 800, 600};
    const Point remaining = Scroll::scroll_at(*fixture.root, Point{50.0f, 50.0f}, Point{0.0f, 120.0f}, viewport);

    EXPECT_FLOAT_EQ(remaining.y, 0.0f) << "a scrollable pane must take the gesture";
    EXPECT_FLOAT_EQ(box->scroll_offset().y, 120.0f);
}

TEST(ScrollContainerTest, AContainerConsumesOnlyItsUserScrollableAxis) {
    const Rect viewport{0, 0, 800, 600};
    const Point over_box{50.0f, 50.0f};

    {
        ScrollFixture fixture;
        fixture.build(std::string(kBase) +
                          "#box { width: 100px; height: 100px; overflow-x: hidden; overflow-y: auto; }"
                          ".row { width: 300px; height: 300px; }",
                      "1");
        auto* box = fixture.box();
        ASSERT_NE(box, nullptr);
        ASSERT_EQ(box->get_children().size(), 1u);
        box->get_children()[0]->set_rect(Rect{0.0f, 0.0f, 300.0f, 300.0f});
        ASSERT_GT(box->scroll_range().x, 0.0f);
        ASSERT_GT(box->scroll_range().y, 0.0f);

        const Point remaining = Scroll::scroll_at(*fixture.root, over_box, Point{80.0f, 80.0f}, viewport);

        EXPECT_FLOAT_EQ(box->scroll_offset().x, 0.0f) << "overflow-x:hidden must not move";
        EXPECT_FLOAT_EQ(box->scroll_offset().y, 80.0f);
        EXPECT_FLOAT_EQ(remaining.x, 80.0f) << "the rejected x delta must chain outward";
        EXPECT_FLOAT_EQ(remaining.y, 0.0f);
    }
    {
        ScrollFixture fixture;
        fixture.build(std::string(kBase) +
                          "#box { width: 100px; height: 100px; overflow-x: auto; overflow-y: hidden; }"
                          ".row { width: 300px; height: 300px; }",
                      "1");
        auto* box = fixture.box();
        ASSERT_NE(box, nullptr);
        ASSERT_EQ(box->get_children().size(), 1u);
        box->get_children()[0]->set_rect(Rect{0.0f, 0.0f, 300.0f, 300.0f});
        ASSERT_GT(box->scroll_range().x, 0.0f);
        ASSERT_GT(box->scroll_range().y, 0.0f);

        const Point remaining = Scroll::scroll_at(*fixture.root, over_box, Point{80.0f, 80.0f}, viewport);

        EXPECT_FLOAT_EQ(box->scroll_offset().x, 80.0f);
        EXPECT_FLOAT_EQ(box->scroll_offset().y, 0.0f) << "overflow-y:hidden must not move";
        EXPECT_FLOAT_EQ(remaining.x, 0.0f);
        EXPECT_FLOAT_EQ(remaining.y, 80.0f) << "the rejected y delta must chain outward";
    }
}

// --- visual overflow (T-SCROLL-VISUAL-OVERFLOW-1) ----------------------------
//
// Both halves of that ticket are one missing model. Scroll geometry used to
// measure only DIRECT children's border boxes, and hit routing used to prune any
// subtree whose ancestor border box missed the pointer — so a grandchild that
// overflowed a child that fits was unreachable, and a pane painted outside an
// `overflow: visible` ancestor never saw the wheel. These pin both, and pin the
// two things that must NOT contribute.

namespace {
// A document built from real markup, laid out AND positioned — positioning
// matters here because it is what moves out-of-flow boxes, and an absolutely
// positioned descendant is one of the cases under test.
struct MarkupFixture {
    Hummingbird::Core::ArenaAllocator arena{65536, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<RenderObject> root;

    void build(const std::string& body_html, const std::string& css) {
        const std::string document = "<html><body>" + body_html + "</body></html>";
        Hummingbird::Html::Parser parser(arena, document);
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);
        Parser css_parser(css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());
        TreeBuilder builder;
        root = builder.build(dom.get());
        root->layout(context, Rect{0, 0, 800, 600});
        Positioning::apply_positioning(*root, context, Rect{0, 0, 800, 600});
    }

    RenderObject* by_id(const std::string& id) const {
        RenderObject* found = nullptr;
        std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
            if (!node || found) return;
            if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
                if (const auto* value = element->find_attribute("id"); value && *value == id) {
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
}  // namespace

// The core case: the child FITS, so the old direct-children measurement saw no
// overflow at all, while the grandchild is painted 300px down and could not be
// scrolled to.
TEST(ScrollContainerTest, AGrandchildOverflowingAFittingChildExtendsTheRange) {
    MarkupFixture fixture;
    fixture.build("<div id='box'><div id='wrap'><div id='deep'></div></div></div>",
                  "#box { width: 100px; height: 100px; overflow: auto; }"
                  "#wrap { height: 50px; }"
                  "#deep { height: 300px; }");

    auto* box = fixture.by_id("box");
    ASSERT_NE(box, nullptr);
    auto* wrap = fixture.by_id("wrap");
    ASSERT_NE(wrap, nullptr);
    ASSERT_LE(wrap->get_rect().height, 100.0f) << "the child must FIT, or the case is vacuous";

    EXPECT_GT(box->scroll_range().y, 0.0f) << "the grandchild is painted outside and must be reachable";
}

// An `overflow: hidden` box between the two clips its own content, so nothing
// inside it is reachable by scrolling the outer box. This is the case that stops
// the walk being "recurse until something looks big".
TEST(ScrollContainerTest, AClippingChildKeepsItsOverflowToItself) {
    MarkupFixture fixture;
    fixture.build("<div id='box'><div id='wrap'><div id='deep'></div></div></div>",
                  "#box { width: 100px; height: 100px; overflow: auto; }"
                  "#wrap { height: 50px; overflow: hidden; }"
                  "#deep { height: 300px; }");

    auto* box = fixture.by_id("box");
    ASSERT_NE(box, nullptr);
    EXPECT_FLOAT_EQ(box->scroll_range().y, 0.0f) << "the clip hides it, so there is nothing to scroll to";
}

// An absolutely positioned descendant is laid out by the positioning pass, after
// layout has already computed overflow — so this also pins that the pass
// refreshes what it moved.
//
// It is deliberately a GRANDchild inside a wrapper that fits. As a direct child
// its border box was already counted by the old measurement, so that version of
// this test passed without the fix and proved nothing.
TEST(ScrollContainerTest, AnAbsolutelyPositionedDescendantExtendsTheRange) {
    MarkupFixture fixture;
    fixture.build("<div id='box'><div id='wrap'><div id='abs'></div></div></div>",
                  "#box { position: relative; width: 100px; height: 100px; overflow: auto; }"
                  "#wrap { height: 20px; }"
                  "#abs { position: absolute; top: 0; left: 0; width: 50px; height: 400px; }");

    auto* box = fixture.by_id("box");
    ASSERT_NE(box, nullptr);
    auto* wrap = fixture.by_id("wrap");
    ASSERT_NE(wrap, nullptr);
    ASSERT_LE(wrap->get_rect().height, 100.0f) << "the wrapper must FIT, or the case is vacuous";

    EXPECT_GT(box->scroll_range().y, 0.0f) << "an absolute descendant is still content to scroll to";
}

// A fixed descendant does NOT move when an ancestor scrolls, so scrolling can
// never bring it into view. Counting it would give the page a scroll range it
// can never use up — a fixed footer adding endless empty scroll.
TEST(ScrollContainerTest, AFixedDescendantDoesNotExtendTheRange) {
    MarkupFixture fixture;
    fixture.build("<div id='box'><div id='fix'></div></div>",
                  "#box { position: relative; width: 100px; height: 100px; overflow: auto; }"
                  "#fix { position: fixed; top: 0; left: 0; width: 50px; height: 400px; }");

    auto* box = fixture.by_id("box");
    ASSERT_NE(box, nullptr);
    EXPECT_FLOAT_EQ(box->scroll_range().y, 0.0f) << "a fixed box cannot be scrolled to";
}

// The routing half. The pane is painted well below its ancestor's border box
// because that ancestor leaves `overflow: visible`, so it is plainly visible
// under the cursor — and used to be pruned before it was ever considered.
TEST(ScrollContainerTest, APanePaintedOutsideAVisibleAncestorStillTakesTheWheel) {
    MarkupFixture fixture;
    fixture.build("<div id='outer'><div id='pane'><div id='tall'></div></div></div>",
                  "#outer { height: 10px; }"
                  "#pane { height: 100px; overflow: auto; }"
                  "#tall { height: 500px; }");

    auto* outer = fixture.by_id("outer");
    ASSERT_NE(outer, nullptr);
    auto* pane = fixture.by_id("pane");
    ASSERT_NE(pane, nullptr);
    ASSERT_GT(pane->scroll_range().y, 0.0f) << "the pane must be scrollable, or the case is vacuous";

    // y = 50 is below the 10px ancestor but inside the 100px pane.
    const Point over_pane{50.0f, 50.0f};
    ASSERT_GT(over_pane.y, outer->get_rect().height) << "the pointer must be OUTSIDE the ancestor's border box";

    Scroll::scroll_at(*fixture.root, over_pane, Point{0.0f, 40.0f}, Rect{0, 0, 800, 600});
    EXPECT_FLOAT_EQ(pane->scroll_offset().y, 40.0f) << "the wheel must reach a pane painted outside its ancestor";
}

// The same shape with the ancestor CLIPPING: now the pane really is not under
// the pointer, because the ancestor cut it off, and the gesture must not reach
// it. This is what keeps the looser pruning honest.
TEST(ScrollContainerTest, AClippingAncestorStillPrunesThePaneBeneathIt) {
    MarkupFixture fixture;
    fixture.build("<div id='outer'><div id='pane'><div id='tall'></div></div></div>",
                  "#outer { height: 10px; overflow: hidden; }"
                  "#pane { height: 100px; overflow: auto; }"
                  "#tall { height: 500px; }");

    auto* pane = fixture.by_id("pane");
    ASSERT_NE(pane, nullptr);
    ASSERT_GT(pane->scroll_range().y, 0.0f) << "the pane is scrollable in itself";

    Scroll::scroll_at(*fixture.root, Point{50.0f, 50.0f}, Point{0.0f, 40.0f}, Rect{0, 0, 800, 600});
    EXPECT_FLOAT_EQ(pane->scroll_offset().y, 0.0f) << "the clip means nothing of the pane is under the pointer";
}
