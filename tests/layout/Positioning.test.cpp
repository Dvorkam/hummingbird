#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <string_view>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/dom/Text.h"
#include "html/HtmlParser.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/PositioningUtils.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Layout;

namespace {
RenderObject* find_by_id(RenderObject* node, std::string_view id) {
    if (!node) return nullptr;
    if (auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
        if (const auto* attr = element->find_attribute("id")) {
            if (*attr == id) {
                return node;
            }
        }
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = find_by_id(child.get(), id)) {
            return found;
        }
    }
    return nullptr;
}
}  // namespace

TEST(PositioningLayoutTest, PositionsAbsoluteChildrenRelativeToContainingBlock) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "container");
    auto flow = DomFactory::create_element(arena, "div");
    flow->set_attribute("id", "flow");
    auto abs = DomFactory::create_element(arena, "div");
    abs->set_attribute("id", "abs");
    container->append_child(std::move(flow));
    container->append_child(std::move(abs));
    body->append_child(std::move(container));

    std::string css = R"(
        #container { position: relative; width: 200px; margin: 0; padding: 0; }
        #flow { height: 20px; margin: 0; padding: 0; }
        #abs { position: absolute; top: 5px; left: 10px; width: 50px; height: 10px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* container_render = find_by_id(render_root.get(), "container");
    auto* flow_render = find_by_id(render_root.get(), "flow");
    auto* abs_render = find_by_id(render_root.get(), "abs");
    ASSERT_NE(container_render, nullptr);
    ASSERT_NE(flow_render, nullptr);
    ASSERT_NE(abs_render, nullptr);

    EXPECT_FLOAT_EQ(abs_render->get_rect().x, 10.0f);
    EXPECT_FLOAT_EQ(abs_render->get_rect().y, 5.0f);
    EXPECT_FLOAT_EQ(container_render->get_rect().height, flow_render->get_rect().height);
}

TEST(PositioningLayoutTest, ExplicitMarginsShiftAbsoluteBoxFromInsets) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "container");
    auto abs = DomFactory::create_element(arena, "div");
    abs->set_attribute("id", "abs");
    container->append_child(std::move(abs));
    body->append_child(std::move(container));

    // DDG search button shape: `right:2px; margin-right:-3px` pulls the box
    // 3px past its inset, and the containing block is the padding box (inside
    // the 1px border), so the button lands flush against the border.
    std::string css = R"(
        #container { position: relative; width: 200px; height: 100px; margin: 0; padding: 0;
                     border: 1px solid black; }
        #abs { position: absolute; top: 10px; right: 2px; margin-right: -3px; margin-top: 4px;
               width: 50px; height: 10px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* container_render = find_by_id(render_root.get(), "container");
    auto* abs_render = find_by_id(render_root.get(), "abs");
    ASSERT_NE(container_render, nullptr);
    ASSERT_NE(abs_render, nullptr);

    const Rect container_rect = container_render->get_rect();
    // The abs child's rect is container-relative. Padding box right edge in
    // that space: container width minus the 1px right border. right:2px puts
    // the box 2px inside it; margin-right:-3px pulls it 3px back out; net:
    // 1px past the padding edge = flush with the container's outer edge.
    const Rect abs_rect = abs_render->get_rect();
    EXPECT_FLOAT_EQ(abs_rect.x + abs_rect.width, container_rect.width);
    // top:10px from the padding box (1px border) plus margin-top:4px.
    EXPECT_FLOAT_EQ(abs_rect.y, 1.0f + 10.0f + 4.0f);
}

TEST(PositioningLayoutTest, AutoMarginsCenterBoxBetweenOpposingInsets) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "container");
    auto dot = DomFactory::create_element(arena, "div");
    dot->set_attribute("id", "dot");
    container->append_child(std::move(dot));
    body->append_child(std::move(container));

    // top:0;bottom:0;left:0;right:0;margin:auto centers in both axes.
    std::string css = R"(
        #container { position: relative; width: 200px; height: 100px; margin: 0; padding: 0; }
        #dot { position: absolute; top: 0; bottom: 0; left: 0; right: 0; margin: auto;
               width: 40px; height: 20px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* dot_render = find_by_id(render_root.get(), "dot");
    ASSERT_NE(dot_render, nullptr);
    EXPECT_FLOAT_EQ(dot_render->get_rect().x, 80.0f);  // (200 - 40) / 2
    EXPECT_FLOAT_EQ(dot_render->get_rect().y, 40.0f);  // (100 - 20) / 2
}

TEST(PositioningLayoutTest, AutoMarginVerticallyCentersRightAlignedButton) {
    // DDG search button: top:0;bottom:0;right:2px;left:auto;margin:auto ->
    // vertically centered, pinned near the right edge.
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "container");
    auto btn = DomFactory::create_element(arena, "div");
    btn->set_attribute("id", "btn");
    container->append_child(std::move(btn));
    body->append_child(std::move(container));

    std::string css = R"(
        #container { position: relative; width: 200px; height: 40px; margin: 0; padding: 0; }
        #btn { position: absolute; top: 0; bottom: 0; right: 2px; left: auto; margin: auto;
               width: 24px; height: 20px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* btn_render = find_by_id(render_root.get(), "btn");
    ASSERT_NE(btn_render, nullptr);
    EXPECT_FLOAT_EQ(btn_render->get_rect().x, 174.0f);  // 200 - 2 - 24 (right-aligned, left:auto)
    EXPECT_FLOAT_EQ(btn_render->get_rect().y, 10.0f);   // (40 - 20) / 2 (vertically centered)
}

TEST(PositioningLayoutTest, AutoHeightStretchesAbsoluteBoxBetweenOpposingInsets) {
    // DDG magnifier: top:0;bottom:0;height:auto -> the button fills the search
    // box's height (rather than sitting at the top with its content height).
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "container");
    auto btn = DomFactory::create_element(arena, "div");
    btn->set_attribute("id", "btn");
    container->append_child(std::move(btn));
    body->append_child(std::move(container));

    std::string css = R"(
        #container { position: relative; width: 200px; height: 44px; margin: 0; padding: 0; }
        #btn { position: absolute; top: 0; bottom: 0; right: 2px; left: auto; width: 24px; margin: 0; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* btn_render = find_by_id(render_root.get(), "btn");
    ASSERT_NE(btn_render, nullptr);
    EXPECT_FLOAT_EQ(btn_render->get_rect().height, 44.0f);  // stretched to fill the container height
    EXPECT_FLOAT_EQ(btn_render->get_rect().y, 0.0f);        // top:0
    EXPECT_FLOAT_EQ(btn_render->get_rect().x, 174.0f);      // 200 - 2 - 24
}

TEST(PositioningLayoutTest, RelativeOffsetsShiftVisualRectWithoutAffectingFlow) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto rel = DomFactory::create_element(arena, "div");
    rel->set_attribute("id", "rel");
    body->append_child(std::move(rel));

    std::string css = R"(
        #rel { position: relative; top: 6px; left: 12px; width: 40px; height: 10px; margin: 0; padding: 0; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* rel_render = find_by_id(render_root.get(), "rel");
    ASSERT_NE(rel_render, nullptr);
    EXPECT_FLOAT_EQ(rel_render->get_rect().x, 12.0f);
    EXPECT_FLOAT_EQ(rel_render->get_rect().y, 6.0f);
}

// The z-index ordering tests moved to layout/StackingContext.test.cpp with story
// 10.3.1: paint order is no longer a property of this traversal.

TEST(PositioningLayoutTest, ResolvesPercentOffsetsAgainstContainingBlock) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto abs = DomFactory::create_element(arena, "div");
    abs->set_attribute("id", "abs");
    body->append_child(std::move(abs));

    std::string css = R"(
        #abs { position: absolute; top: 25%; left: 10%; width: 20px; height: 10px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 100};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* abs_render = find_by_id(render_root.get(), "abs");
    ASSERT_NE(abs_render, nullptr);
    EXPECT_FLOAT_EQ(abs_render->get_rect().x, 20.0f);
    EXPECT_FLOAT_EQ(abs_render->get_rect().y, 25.0f);
}

// --- T-POSITION-STRETCH-RELAYOUT-1 -------------------------------------------
//
// `left:0; right:0; width:auto` stretches a positioned box to fill the gap. The
// stretch used to be `rect.width = stretched; node.set_rect(rect)` — it resized
// the BOX and left the contents laid out for the width the box had before, which
// for an out-of-flow box is its shrink-to-fit width.
//
// Same defect as T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1: geometry decided
// after the children were laid out, without laying them out again. The two were
// filed nine days apart from separate reviews and fixed together.
//
// THE INSETS MUST BE NON-ZERO. With `left:0; right:0` the first layout pass
// already used the full containing-block width, so the stretch computes the
// same number it started with and nothing is ever stale — the first version of
// these tests did exactly that and passed with the fix reverted.
TEST(PositioningLayoutTest, AStretchedBoxLaysOutItsContentsAtTheStretchedWidth) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "container");
    auto banner = DomFactory::create_element(arena, "div");
    banner->set_attribute("id", "banner");
    auto child = DomFactory::create_element(arena, "div");
    child->set_attribute("id", "child");
    banner->append_child(std::move(child));
    container->append_child(std::move(banner));
    body->append_child(std::move(container));

    const char* css = R"(
        body, div { margin: 0; padding: 0; }
        #container { position: relative; width: 600px; height: 200px; }
        #banner { position: absolute; left: 100px; right: 100px; }
        #child { width: 50%; height: 10px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 400};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* banner_box = find_by_id(render_root.get(), "banner");
    auto* child_box = find_by_id(render_root.get(), "child");
    ASSERT_NE(banner_box, nullptr);
    ASSERT_NE(child_box, nullptr);

    // The box itself always stretched correctly — that half was never broken,
    // so assert it, or the child assertion could pass for the wrong reason.
    ASSERT_FLOAT_EQ(banner_box->get_rect().width, 400.0f);
    EXPECT_FLOAT_EQ(child_box->get_rect().width, 200.0f)
        << "the percentage child resolved against the pre-stretch width, not the stretched one";
}

// The wrapping half of the same defect: an auto-width out-of-flow box is
// shrink-to-fit, so before the stretch its text is on one long line. Stretching
// without re-laying-out keeps those line breaks inside the new, wider box.
TEST(PositioningLayoutTest, AStretchedBoxRewrapsItsText) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "container");
    auto banner = DomFactory::create_element(arena, "div");
    banner->set_attribute("id", "banner");
    banner->append_child(DomFactory::create_text(
        arena, "one two three four five six seven eight nine ten eleven twelve thirteen fourteen"));
    container->append_child(std::move(banner));
    body->append_child(std::move(container));

    const char* css = R"(
        body, div { margin: 0; padding: 0; }
        #container { position: relative; width: 440px; height: 400px; }
        #banner { position: absolute; left: 100px; right: 100px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);
    Positioning::apply_positioning(*render_root, context, viewport);

    auto* banner_box = find_by_id(render_root.get(), "banner");
    ASSERT_NE(banner_box, nullptr);
    ASSERT_FLOAT_EQ(banner_box->get_rect().width, 240.0f);  // 440 - 100 - 100

    // No text fragment may extend past the box that now contains it. Asserting
    // on the fragments rather than on a line count keeps this about the
    // observable: text outside its own box is what a reader sees.
    float furthest_right = 0.0f;
    std::function<void(const RenderObject*)> visit = [&](const RenderObject* node) {
        if (!node) return;
        furthest_right = std::max(furthest_right, node->get_rect().x + node->get_rect().width);
        for (const auto& kid : node->get_children()) visit(kid.get());
    };
    for (const auto& kid : banner_box->get_children()) visit(kid.get());

    EXPECT_LE(furthest_right, 240.0f) << "text kept its pre-stretch line breaks and ran to " << furthest_right << "px";
    EXPECT_GT(banner_box->get_rect().height, 20.0f) << "the text did not wrap onto multiple lines at all";
}

// --- the demo page's own cards -----------------------------------------------
//
// example.dev/m10 is the acceptance case a person actually looks at, and the
// M10 stacking cards are pinned in StackingContext.test.cpp for a reason worth
// repeating: that demo once shipped LOOKING broken while every unit test
// passed, because the page exercised a path (inline style attributes) the suite
// did not. These two cards are the visual claim for the stale-geometry fixes,
// so the claim is asserted rather than left to the eye.
namespace {
struct DemoCardFixture {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, 900, 600};

    void build(const std::string& body_html, const std::string& css) {
        Hummingbird::Html::Parser parser(arena, "<html><body>" + body_html + "</body></html>");
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);
        Parser css_parser("html, body, div, p, ul, li { margin: 0; padding: 0; } " + css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());
        TreeBuilder builder;
        root = builder.build(dom.get());
        root->layout(context, viewport);
        Positioning::apply_positioning(*root, context, viewport);
    }

    // The furthest right edge anything in the tree reaches.
    float furthest_right() const {
        float furthest = 0.0f;
        std::function<void(const RenderObject*)> visit = [&](const RenderObject* node) {
            if (!node) return;
            furthest = std::max(furthest, node->get_rect().x + node->get_rect().width);
            for (const auto& kid : node->get_children()) visit(kid.get());
        };
        visit(root.get());
        return furthest;
    }
};
}  // namespace

// Card: "A shrink-to-fit box sizes what is inside it". The demo's claim is that
// each column is only as wide as its longest entry and every row's background
// stops at its own column's edge.
TEST(PositioningLayoutTest, DemoFitColumnsDoNotLeakTheProbe) {
    DemoCardFixture fixture;
    fixture.build(
        "<div class='fit-columns'>"
        "<div class='fit-column' id='c1'><ul><li id='r1'>Alpha</li>"
        "<li>A rather longer entry</li></ul></div>"
        "<div class='fit-column' id='c2'><ul><li>Short</li></ul></div>"
        "</div>",
        ".fit-column { display: inline-block; vertical-align: top; margin-right: 18px; "
        "              border: 1px solid #cbd5e1; padding: 6px 10px; } "
        ".fit-column ul { padding-left: 18px; } "
        ".fit-column li { padding: 2px 4px; margin-bottom: 2px; }");

    auto* column = find_by_id(fixture.root.get(), "c1");
    auto* row = find_by_id(fixture.root.get(), "r1");
    ASSERT_NE(column, nullptr);
    ASSERT_NE(row, nullptr);
    ASSERT_LT(column->get_rect().width, 900.0f) << "the column itself failed to shrink to fit";
    EXPECT_LE(row->get_rect().width, column->get_rect().width)
        << "a row's stripe would paint past its column: " << row->get_rect().width;
    EXPECT_LE(fixture.furthest_right(), 900.0f) << "the card ran off the page to " << fixture.furthest_right() << "px";
}

// Card: "A stretched box re-wraps what is inside it". The demo's claim is that
// the blue bar is exactly half the dashed box.
TEST(PositioningLayoutTest, DemoStretchBannerHalfIsHalfOfTheStretchedBox) {
    DemoCardFixture fixture;
    fixture.build(
        "<div class='stretch-host'><div class='stretch-banner' id='banner'>"
        "<p>This paragraph should wrap inside the dashed box.</p>"
        "<div class='stretch-half' id='half'>half</div></div></div>",
        ".stretch-host { position: relative; height: 150px; width: 600px; } "
        ".stretch-banner { position: absolute; left: 100px; right: 100px; top: 12px; padding: 8px; } "
        ".stretch-half { width: 50%; }");

    auto* banner = find_by_id(fixture.root.get(), "banner");
    auto* half = find_by_id(fixture.root.get(), "half");
    ASSERT_NE(banner, nullptr);
    ASSERT_NE(half, nullptr);
    // 600 - 100 - 100 = 400 border box; padding 8 each side leaves 384 of content.
    ASSERT_FLOAT_EQ(banner->get_rect().width, 400.0f);
    EXPECT_FLOAT_EQ(half->get_rect().width, 192.0f)
        << "the 50% bar resolved against the pre-stretch width, not the stretched one";
}
