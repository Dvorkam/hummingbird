// Story 10.1.1 — `position: fixed` and `position: sticky`.
//
// Both were parsed and then discarded before this: `apply_position_value` knew
// three identifiers, so `position: fixed` computed to `static` and a fixed
// header was laid out in flow, taking up space and scrolling away with the page.
//
// The two are opposites in every respect that matters, which is why they share a
// file: fixed leaves the flow but keeps its screen position; sticky keeps its
// flow position but leaves its screen position. Only one of them is settled by
// layout — a sticky box's offset depends on how far its container has scrolled,
// so it is recomputed every frame and cannot be pinned by a layout test alone.

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <limits>
#include <optional>
#include <string>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "engine/document/HitTestUtils.h"
#include "html/HtmlParser.h"
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/paint/StackingContext.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using Hummingbird::Css::Parser;
using Hummingbird::Css::StyleEngine;
using Hummingbird::DOM::Element;

namespace {

// A real, scrollable document, set up the way the engine sets one up: the root
// is a scroll container whose visible size is the window rather than its own box.
struct ScrollingPageFixture {
    Hummingbird::Core::ArenaAllocator arena{32768, 16};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, 800, 600};

    void build(const std::string& body_html, const std::string& css) {
        const std::string html = "<html><body>" + body_html + "</body></html>";
        Hummingbird::Html::Parser parser(arena, html);
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);

        Parser css_parser("html, body, div, p { margin: 0; padding: 0; } " + css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());

        TreeBuilder builder;
        root = builder.build(dom.get());
        root->layout(context, viewport);
        root->set_visible_size_override(viewport.width, viewport.height);
        Positioning::apply_positioning(*root, context, viewport);
    }

    void scroll_to(float y) { root->set_scroll_offset(Point{0.0f, y}); }

    RenderObject* find(const std::string& id) const {
        RenderObject* found = nullptr;
        std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
            if (!node || found) return;
            if (const auto* el = dynamic_cast<const Element*>(node->get_dom_node())) {
                if (const auto* attr = el->find_attribute("id"); attr && *attr == id) {
                    found = node;
                    return;
                }
            }
            for (const auto& child : node->get_children()) visit(child.get());
        };
        visit(root.get());
        return found;
    }

    // Where the box actually lands on screen, which is the only question worth
    // asking about either of these two values.
    //
    // Optional on purpose: a box scrolled off screen is culled and painted
    // nowhere, and a helper that returned a zeroed rect for that would report it
    // as sitting at the origin — which is exactly the answer a stuck sticky
    // header gives, so the two would be indistinguishable.
    std::optional<Rect> painted(const std::string& id) const {
        for (const auto& entry : Stacking::build_paint_order(*root, &viewport)) {
            if (entry.kind != Stacking::PaintEntry::Kind::Box || !entry.node) continue;
            if (const auto* el = dynamic_cast<const Element*>(entry.node->get_dom_node())) {
                if (const auto* attr = el->find_attribute("id"); attr && *attr == id) {
                    return entry.absolute;
                }
            }
        }
        return std::nullopt;
    }

    // Shorthand for the common case; fails loudly rather than returning 0.
    float painted_y(const std::string& id) const {
        auto rect = painted(id);
        EXPECT_TRUE(rect.has_value()) << "#" << id << " was not painted at all";
        return rect ? rect->y : std::numeric_limits<float>::quiet_NaN();
    }

    int paint_index(const std::string& id) const {
        int index = 0;
        for (const auto& entry : Stacking::build_paint_order(*root, &viewport)) {
            if (entry.kind != Stacking::PaintEntry::Kind::Box || !entry.node) continue;
            if (const auto* el = dynamic_cast<const Element*>(entry.node->get_dom_node())) {
                if (const auto* attr = el->find_attribute("id"); attr && *attr == id) {
                    return index;
                }
            }
            ++index;
        }
        return -1;
    }

    std::string hit(float x, float y) const {
        auto found = Hummingbird::Engine::HitTest::hit_test_z_order<std::string>(
            root.get(), Point{x, y}, viewport,
            [](const RenderObject& node, const Rect&) -> std::optional<std::string> {
                if (const auto* el = dynamic_cast<const Element*>(node.get_dom_node())) {
                    if (const auto* id = el->find_attribute("id")) return *id;
                }
                return std::nullopt;
            });
        return found.value_or("<none>");
    }
};

}  // namespace

// --- the values compute at all ------------------------------------------------

TEST(FixedPositionTest, TheIdentifiersComputeInsteadOfFallingBackToStatic) {
    using Style = Hummingbird::Css::ComputedStyle;
    ScrollingPageFixture fixture;
    fixture.build("<div id='f'></div><div id='s'></div>", "#f { position: fixed; } #s { position: sticky; }");

    ASSERT_NE(fixture.find("f"), nullptr);
    ASSERT_NE(fixture.find("s"), nullptr);
    EXPECT_EQ(fixture.find("f")->get_computed_style()->position, Style::Position::Fixed);
    EXPECT_EQ(fixture.find("s")->get_computed_style()->position, Style::Position::Sticky);
}

// --- fixed --------------------------------------------------------------------

// The acceptance case, reduced: the header must not move when the page does.
TEST(FixedPositionTest, AFixedHeaderStaysPutWhileThePageScrolls) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='header'>nav</div><div id='article'></div>",
                  "#header { position: fixed; top: 0; left: 0; width: 800px; height: 50px; } "
                  "#article { height: 4000px; }");

    const Rect before = *fixture.painted("header");
    EXPECT_FLOAT_EQ(before.y, 0.0f);

    fixture.scroll_to(1200.0f);
    const Rect after = *fixture.painted("header");
    EXPECT_FLOAT_EQ(after.y, 0.0f) << "the fixed header scrolled away with the page";
    EXPECT_FLOAT_EQ(after.x, before.x);

    // ...and the article underneath it did move, or the assertion above proves
    // only that nothing scrolled at all.
    EXPECT_LT(fixture.painted_y("article"), 0.0f);
}

// Half of "works" is that it still takes clicks where it is drawn. A header that
// paints in the right place but hit-tests at its scrolled position is worse than
// one that does not render, because it looks correct.
TEST(FixedPositionTest, AFixedHeaderIsStillClickableAfterScrolling) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='header'>nav</div><div id='article'></div>",
                  "#header { position: fixed; top: 0; left: 0; width: 800px; height: 50px; } "
                  "#article { height: 4000px; }");

    fixture.scroll_to(1200.0f);
    EXPECT_EQ(fixture.hit(400.0f, 25.0f), "header");
}

// Out of flow: it reserves no space, so what follows starts at the top of the
// page rather than below the header.
TEST(FixedPositionTest, AFixedBoxIsOutOfFlowAndReservesNoSpace) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='header'></div><div id='after'></div>",
                  "#header { position: fixed; top: 0; height: 50px; width: 800px; } "
                  "#after { height: 100px; }");

    EXPECT_FLOAT_EQ(fixture.painted_y("after"), 0.0f) << "the fixed box still reserved its line in flow";
}

// Its containing block is the viewport, NOT the nearest positioned ancestor —
// the one rule that separates it from `absolute`.
TEST(FixedPositionTest, AFixedBoxIgnoresAPositionedAncestorAndUsesTheViewport) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='spacer'></div><div id='wrap'><div id='box'></div></div>",
                  "#spacer { height: 120px; } "
                  "#wrap { position: relative; height: 300px; } "
                  "#box { position: fixed; top: 10px; left: 20px; width: 40px; height: 40px; }");

    const Rect box = *fixture.painted("box");
    EXPECT_FLOAT_EQ(box.x, 20.0f);
    EXPECT_FLOAT_EQ(box.y, 10.0f) << "the fixed box anchored to its relative ancestor instead of the viewport";
}

// It always establishes a stacking context, so it paints above in-flow content
// without needing a z-index. A header that scrolls correctly but paints beneath
// the article is indistinguishable from one that does not work at all.
TEST(FixedPositionTest, AFixedBoxPaintsAboveInFlowContentWithoutAZIndex) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='header'></div><div id='article'></div>",
                  "#header { position: fixed; top: 0; height: 50px; width: 800px; } "
                  "#article { height: 4000px; }");

    EXPECT_GT(fixture.paint_index("header"), fixture.paint_index("article"));
}

// An overflow clip between it and the viewport is not on the path to its
// containing block, so it does not apply.
TEST(FixedPositionTest, AFixedBoxIsNotClippedByAnAncestorsOverflow) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='pane'><div id='box'></div></div>",
                  "#pane { overflow: hidden; height: 40px; width: 200px; } "
                  "#box { position: fixed; top: 300px; left: 0; width: 100px; height: 100px; }");

    EXPECT_EQ(fixture.hit(50.0f, 350.0f), "box") << "an ancestor's overflow clipped a fixed box away";
}

// --- sticky: the three states -------------------------------------------------

namespace {
// A sticky header inside a tall section, which is the shape every real use of
// the value takes. The section spans y=100 to y=1100 in document space.
const char* kStickyMarkup =
    "<div id='lead'></div><div id='section'><div id='head'>h</div><div id='body'></div></div>"
    "<div id='tail'></div>";
const char* kStickyCss =
    "#lead { height: 100px; } "
    "#section { height: 1000px; } "
    "#head { position: sticky; top: 0; height: 40px; } "
    "#body { height: 960px; } "
    "#tail { height: 2000px; }";
}  // namespace

// Before: not scrolled to it yet, so it sits exactly where flow put it. An
// implementation that pins it immediately passes the "stuck" test and fails here.
TEST(StickyPositionTest, BeforeItsThresholdAStickyBoxSitsWhereFlowPutIt) {
    ScrollingPageFixture fixture;
    fixture.build(kStickyMarkup, kStickyCss);

    EXPECT_FLOAT_EQ(fixture.painted_y("head"), 100.0f);

    fixture.scroll_to(40.0f);
    EXPECT_FLOAT_EQ(fixture.painted_y("head"), 60.0f) << "it stuck early, before reaching its threshold";
}

// Stuck: pinned to the scrollport edge while its section scrolls past behind it.
TEST(StickyPositionTest, StuckItHoldsTheScrollportEdge) {
    ScrollingPageFixture fixture;
    fixture.build(kStickyMarkup, kStickyCss);

    fixture.scroll_to(300.0f);
    EXPECT_FLOAT_EQ(fixture.painted_y("head"), 0.0f);

    fixture.scroll_to(600.0f);
    EXPECT_FLOAT_EQ(fixture.painted_y("head"), 0.0f) << "it came unstuck mid-section";

    // And it takes clicks where it is drawn, not where flow left it.
    EXPECT_EQ(fixture.hit(10.0f, 20.0f), "head");
}

// Released: the section ends and the header goes with it, rather than following
// the reader down the rest of the page. This is the state implementations skip,
// and the one that makes stacked sticky headers behave.
TEST(StickyPositionTest, ReleasedItLeavesWithTheEndOfItsContainingBlock) {
    ScrollingPageFixture fixture;
    fixture.build(kStickyMarkup, kStickyCss);

    // The section runs 100..1100, so the last document-space position a 40px
    // header may hold is y=1060. Scrolled to 1080 that is y=-20 on screen.
    fixture.scroll_to(1080.0f);
    EXPECT_FLOAT_EQ(fixture.painted_y("head"), -20.0f) << "the header stayed stuck past the end of its section";

    // Further still, and it keeps travelling with the section rather than
    // holding. Stopping just short of fully off-screen, so the assertion is
    // about a painted position rather than about the box being culled.
    fixture.scroll_to(1090.0f);
    EXPECT_FLOAT_EQ(fixture.painted_y("head"), -30.0f);
}

// Sticky keeps its flow space: unlike fixed, the boxes around it do not close up,
// and sticking must not relayout anything.
TEST(StickyPositionTest, AStickyBoxKeepsTheSpaceItReservesInFlow) {
    ScrollingPageFixture fixture;
    fixture.build(kStickyMarkup, kStickyCss);

    EXPECT_FLOAT_EQ(fixture.painted_y("body"), 140.0f) << "the sticky box gave up its flow space";

    fixture.scroll_to(600.0f);
    EXPECT_FLOAT_EQ(fixture.painted_y("body"), 140.0f - 600.0f);
}

// It sticks to its nearest SCROLL CONTAINER, not to the window, so a header
// inside a scrolling pane holds that pane's edge.
TEST(StickyPositionTest, ItSticksToItsScrollContainerNotTheWindow) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='spacer'></div><div id='pane'><div id='head'>h</div><div id='fill'></div></div>",
                  "#spacer { height: 200px; } "
                  "#pane { overflow: auto; height: 300px; } "
                  "#head { position: sticky; top: 0; height: 30px; } "
                  "#fill { height: 2000px; }");

    RenderObject* pane = fixture.find("pane");
    ASSERT_NE(pane, nullptr);
    EXPECT_FLOAT_EQ(fixture.painted_y("head"), 200.0f);

    // Scroll the PANE, not the page: the header must hold the pane's top edge.
    pane->set_scroll_offset(Point{0.0f, 500.0f});
    EXPECT_FLOAT_EQ(fixture.painted_y("head"), 200.0f) << "the sticky header scrolled away inside its own pane";
}

// --- shrink-to-fit for out-of-flow boxes --------------------------------------
//
// An out-of-flow box with `width: auto` and only ONE inset on an axis is sized
// shrink-to-fit, not stretched to its containing block (CSS 2.1 §10.3.7). Found
// 2026-08-07 from the M10 demo: a `position: fixed; right: 16px` badge with no
// width came out 1024px wide and was then placed at x=-16, hanging off the left
// edge of the window, because `right` was measured back from a box that had
// already filled the viewport.
TEST(OutOfFlowSizingTest, AFixedBoxWithOneInsetShrinksToFitInsteadOfFilling) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='badge'>hi</div>", "#badge { position: fixed; right: 16px; bottom: 16px; }");

    auto badge = fixture.painted("badge");
    ASSERT_TRUE(badge.has_value());
    EXPECT_LT(badge->width, 400.0f) << "the badge filled the viewport instead of shrinking to its text";
    EXPECT_GT(badge->x, 0.0f) << "the badge was placed off the left edge of the window";
    EXPECT_FLOAT_EQ(badge->x + badge->width, fixture.viewport.width - 16.0f)
        << "its right edge must sit 16px from the viewport's right edge";
}

// The same rule, and the same bug, for `absolute` — this predates `fixed` and is
// why the demo's badge was only the first place it was noticed.
TEST(OutOfFlowSizingTest, AnAbsoluteBoxWithOneInsetShrinksToFitToo) {
    ScrollingPageFixture fixture;
    fixture.build("<div id='wrap'><div id='tag'>hi</div></div>",
                  "#wrap { position: relative; height: 200px; } "
                  "#tag { position: absolute; right: 10px; top: 0; }");

    auto tag = fixture.painted("tag");
    ASSERT_TRUE(tag.has_value());
    EXPECT_LT(tag->width, 400.0f) << "the absolute box filled its containing block instead of shrinking";
    EXPECT_FLOAT_EQ(tag->x + tag->width, fixture.viewport.width - 10.0f);
}
