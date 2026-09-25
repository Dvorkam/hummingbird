#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/dom/Text.h"
#include "core/platform_api/IImageDecoder.h"
#include "html/HtmlParser.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/paint/StackingContext.h"
#include "layout/replaced/RenderImage.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/LayoutInvariants.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Layout;
using Hummingbird::ImageBitmap;
using Hummingbird::PixelFormat;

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

// --- the shipped demo page ---------------------------------------------------
//
// example.dev/m10 is the acceptance case a person actually looks at, so it is
// pinned here by LOADING IT, not by copying snippets of it.
//
// The copy-a-snippet approach was tried first and drifted within a single
// commit: the page moved to a 210px host and a solid border while the test kept
// a 150px host and a dashed one, so a test whose whole claim was "the demo
// works" was pinning markup that no longer existed. The stacking demo tests in
// StackingContext.test.cpp have the same weakness and predate this helper.
namespace {
struct ShippedDemoPage {
    Hummingbird::Core::ArenaAllocator arena{1 << 22, 32};
    Hummingbird::Test::TestGraphicsContext context;
    std::string source;  // outlives the parser: Tokenizer borrows a view over it
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, 1024, 768};

    // Returns false when the asset is missing, so the test says which page it
    // could not find rather than dying on a null tree.
    bool load(const std::string& page) {
        std::ifstream file(std::string(HB_DEMO_PAGES_DIR) + "/" + page, std::ios::binary);
        if (!file) return false;
        std::ostringstream buffer;
        buffer << file.rdbuf();
        source = buffer.str();
        if (source.empty()) return false;

        Hummingbird::Html::Parser parser(arena, source);
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);

        // The page's OWN stylesheet, exactly as the browser would apply it.
        // Copying a trimmed version here is what let the last attempt drift.
        std::string css;
        for (const auto& block : parsed.style_blocks) css += block;
        Parser css_parser(css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());

        TreeBuilder builder;
        root = builder.build(dom.get());
        if (!root) return false;
        root->layout(context, viewport);
        Positioning::apply_positioning(*root, context, viewport);
        return true;
    }

    RenderObject* by_class(std::string_view wanted) const {
        RenderObject* found = nullptr;
        std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
            if (!node || found) return;
            if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
                if (const auto* value = element->find_attribute("class")) {
                    std::string_view haystack(*value);
                    size_t at = haystack.find(wanted);
                    // Whole-token match, so `.fit-column` does not match
                    // `.fit-columns`.
                    if (at != std::string_view::npos) {
                        const bool left = at == 0 || haystack[at - 1] == ' ';
                        const size_t end = at + wanted.size();
                        const bool right = end == haystack.size() || haystack[end] == ' ';
                        if (left && right) {
                            found = node;
                            return;
                        }
                    }
                }
            }
            for (const auto& kid : node->get_children()) visit(kid.get());
        };
        visit(root.get());
        return found;
    }
};
}  // namespace

// Card: "A shrink-to-fit box sizes what is inside it". Its visible claim is
// that each column is only as wide as its content and every row's stripe stops
// at its own column's edge.
TEST(PositioningLayoutTest, ShippedDemoFitColumnsDoNotLeakTheProbe) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    auto* column = page.by_class("fit-column");
    ASSERT_NE(column, nullptr) << "the fit-columns card is gone from the demo page";
    ASSERT_LT(column->get_rect().width, 400.0f) << "the column failed to shrink to fit: " << column->get_rect().width;

    float widest_row = 0.0f;
    std::function<void(const RenderObject*)> visit = [&](const RenderObject* node) {
        if (!node) return;
        widest_row = std::max(widest_row, node->get_rect().width);
        for (const auto& kid : node->get_children()) visit(kid.get());
    };
    for (const auto& kid : column->get_children()) visit(kid.get());
    EXPECT_LE(widest_row, column->get_rect().width) << "a row would paint past its column at " << widest_row << "px";
}

// Card: "A stretched box re-wraps what is inside it". Its visible claim is that
// the blue bar is half the outlined box and the text stays inside it.
TEST(PositioningLayoutTest, ShippedDemoStretchBannerRewrapsAndHalvesCorrectly) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    auto* banner = page.by_class("stretch-banner");
    auto* half = page.by_class("stretch-half");
    ASSERT_NE(banner, nullptr) << "the stretch card is gone from the demo page";
    ASSERT_NE(half, nullptr);

    // Deliberately not asserting an exact banner width: that is a function of
    // the page's own `.page { max-width }` and padding, and pinning it here
    // would make every unrelated styling tweak fail this test. The RELATIONSHIP
    // is what the card claims, and what the bug broke.
    const float banner_width = banner->get_rect().width;
    ASSERT_GT(banner_width, 0.0f);

    const auto* banner_style = banner->get_computed_style();
    ASSERT_NE(banner_style, nullptr);
    const float content = banner_width - banner_style->border_width.left - banner_style->border_width.right -
                          banner_style->padding.left - banner_style->padding.right;
    const auto* half_style = half->get_computed_style();
    ASSERT_NE(half_style, nullptr);
    // `width: 50%` under content-box sizing is 50% of the CONTENT box, and the
    // bar's own padding and border sit outside that. Reading these from the
    // computed style rather than hard-coding them is the point of loading the
    // real page: the first version of this assertion ignored the bar's 4px
    // padding and failed at 258 against 250 — the test was wrong, not the
    // engine, and a copied snippet would have hidden that by not having the
    // padding at all.
    const float half_insets = half_style->padding.left + half_style->padding.right + half_style->border_width.left +
                              half_style->border_width.right;
    const float half_border_box = content * 0.5f + half_insets;
    EXPECT_NEAR(half->get_rect().width, half_border_box, 0.5f)
        << "the 50% bar resolved against the pre-stretch width: " << half->get_rect().width << " against a " << content
        << "px content box";

    // And the paragraph re-wrapped inside the narrower box rather than keeping
    // the line breaks it was given at the containing block's full width.
    float furthest_right = 0.0f;
    std::function<void(const RenderObject*)> visit = [&](const RenderObject* node) {
        if (!node) return;
        furthest_right = std::max(furthest_right, node->get_rect().x + node->get_rect().width);
        for (const auto& kid : node->get_children()) visit(kid.get());
    };
    visit(banner);
    EXPECT_LE(furthest_right, banner->get_rect().x + banner_width + 0.5f)
        << "content ran past the stretched box to " << furthest_right << "px";
}

// Card: "Every border style draws a border". Its visible claim is that eight of
// the ten swatches show a box and two do not.
TEST(PositioningLayoutTest, ShippedDemoBorderSwatchesPaintExceptNoneAndHidden) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    struct Expect {
        const char* cls;
        bool paints;
    };
    const Expect swatches[] = {
        {"bs-solid", true}, {"bs-dashed", true}, {"bs-dotted", true}, {"bs-double", true},  {"bs-groove", true},
        {"bs-ridge", true}, {"bs-inset", true},  {"bs-outset", true}, {"bs-hidden", false}, {"bs-none", false},
    };
    for (const auto& swatch : swatches) {
        auto* box = page.by_class(swatch.cls);
        ASSERT_NE(box, nullptr) << swatch.cls << " is gone from the demo page";
        const auto* style = box->get_computed_style();
        ASSERT_NE(style, nullptr) << swatch.cls;
        EXPECT_EQ(Hummingbird::Css::ComputedStyle::border_style_paints(style->border_style), swatch.paints)
            << swatch.cls << " paints the wrong way";
        // A painting style keeps its declared width, or the swatch shifts by
        // 3px on every edge and still draws nothing — the original bug. `none`
        // and `hidden` compute their width to ZERO (CSS 2.1 border-width), so
        // they take no layout space either.
        EXPECT_FLOAT_EQ(style->border_width.top, swatch.paints ? 3.0f : 0.0f)
            << swatch.cls << " has the wrong border width";
    }
}

// Card: "A shorthand can reach a layout mode the longhands already had".
TEST(PositioningLayoutTest, ShippedDemoFlexFlowStacksAndWraps) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    auto* column = page.by_class("ff-col");
    ASSERT_NE(column, nullptr) << "the flex-flow card is gone from the demo page";
    ASSERT_GE(column->get_children().size(), 2u);
    const auto& first = column->get_children()[0]->get_rect();
    const auto& second = column->get_children()[1]->get_rect();
    EXPECT_GT(second.y, first.y) << "flex-flow: column did not stack its items";

    auto* wrapper = page.by_class("ff-wrap");
    ASSERT_NE(wrapper, nullptr);
    float lowest = 0.0f;
    for (const auto& kid : wrapper->get_children()) lowest = std::max(lowest, kid->get_rect().y);
    EXPECT_GT(lowest, 0.0f) << "flex-flow: row wrap kept every item on one line";
}

TEST(PositioningLayoutTest, ShippedDemoFlexShrinkingFillsItsRow) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html"));
    auto* fixed = page.by_class("shrink-fixed");
    auto* rest = page.by_class("shrink-rest");
    ASSERT_NE(fixed, nullptr);
    ASSERT_NE(rest, nullptr);
    EXPECT_FLOAT_EQ(fixed->get_rect().width, 100.0f);
    EXPECT_FLOAT_EQ(rest->get_rect().width, 50.0f);
    EXPECT_FLOAT_EQ(rest->get_rect().x, fixed->get_rect().x + fixed->get_rect().width);
}

// Card: "`transparent` means invisible, not black". Its visible claims are that
// the first chip shows no border, that it is nonetheless the same size as the
// chip that does show one, and that the yellow block has no readable text.
TEST(PositioningLayoutTest, ShippedDemoTransparentChipsAreInvisibleButStillOccupyTheirWidth) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    auto* hidden = page.by_class("tr-chip");
    auto* shown = page.by_class("tr-chip-shown");
    ASSERT_NE(hidden, nullptr) << "the transparent card is gone from the demo page";
    ASSERT_NE(shown, nullptr);
    ASSERT_NE(hidden, shown) << "by_class matched the same chip twice";

    const auto* hidden_style = hidden->get_computed_style();
    const auto* shown_style = shown->get_computed_style();
    ASSERT_NE(hidden_style, nullptr);
    ASSERT_NE(shown_style, nullptr);
    EXPECT_EQ(hidden_style->border_color.a, 0) << "the transparent border is painting";
    EXPECT_EQ(shown_style->border_color.a, 255) << "the visible chip lost its border colour";
    // The idiom's whole purpose: the invisible border still takes its space, so
    // revealing it on hover does not move anything.
    EXPECT_FLOAT_EQ(hidden_style->border_width.top, shown_style->border_width.top)
        << "the transparent border did not reserve its space";

    auto* outlined = page.by_class("tr-out");
    ASSERT_NE(outlined, nullptr);
    EXPECT_EQ(outlined->get_computed_style()->outline_color.a, 0) << "the transparent outline is painting";

    auto* text = page.by_class("tr-text");
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->get_computed_style()->color.a, 0) << "color: transparent is still opaque";
}

// Card: "An image is the same size whether or not it is inline". Its visible
// claims are that the two framed images match, and that the clamped image is as
// wide as the ruler beneath it.
TEST(PositioningLayoutTest, ShippedDemoInlineAndBlockImagesAgree) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    auto* inline_frame = page.by_class("img-frame");
    auto* block_frame = page.by_class("img-frame-block");
    ASSERT_NE(inline_frame, nullptr) << "the replaced-sizing card is gone from the demo page";
    ASSERT_NE(block_frame, nullptr);
    ASSERT_NE(inline_frame, block_frame) << "by_class matched the same frame twice";
    ASSERT_FALSE(inline_frame->get_children().empty());
    ASSERT_FALSE(block_frame->get_children().empty());

    const auto& inline_rect = inline_frame->get_children()[0]->get_rect();
    const auto& block_rect = block_frame->get_children()[0]->get_rect();
    EXPECT_FLOAT_EQ(inline_rect.width, block_rect.width) << "display changed the image's width: " << inline_rect.width
                                                         << " inline against " << block_rect.width << " as a block";
    EXPECT_FLOAT_EQ(inline_rect.height, block_rect.height);
    // Not just equal — equal at the RIGHT value. Two images both clamped to
    // 100px would satisfy the equality above and be exactly the reported bug.
    EXPECT_GT(block_rect.width, 150.0f) << "both images took the bare-magnitude 100px";

    // The ruler is a plain block at the declared 200px, so it measures the
    // image rather than restating the constant the image was styled with.
    auto* clamped = page.by_class("img-clamp");
    auto* ruler = page.by_class("img-ruler");
    ASSERT_NE(clamped, nullptr);
    ASSERT_NE(ruler, nullptr);
    EXPECT_FLOAT_EQ(clamped->get_rect().width, ruler->get_rect().width)
        << "min-width lost the conflict to max-width: " << clamped->get_rect().width;
}

// Card: "A block inside a link is still a link". Its visible claims are that
// the link is split into a fragment above and below the block, and that the
// icon in the second demo is actually there.
TEST(PositioningLayoutTest, ShippedDemoLinkIsSplitAroundItsBlockChild) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    // ONE `<a class="bii-link">` in the markup, TWO boxes on the page. That is
    // the split, and counting is the only way to see it — every other assertion
    // here would pass with the block still nested inside a single link box.
    int fragments = 0;
    const RenderObject* block = nullptr;
    std::function<void(const RenderObject*)> visit = [&](const RenderObject* node) {
        if (!node) return;
        if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
            if (const auto* value = element->find_attribute("class")) {
                const std::string classes(*value);
                if (classes.find("bii-link") != std::string::npos) ++fragments;
                if (classes.find("bii-block") != std::string::npos) block = node;
            }
        }
        for (const auto& kid : node->get_children()) visit(kid.get());
    };
    visit(page.root.get());

    EXPECT_EQ(fragments, 2) << "the link was not split around its block child";
    ASSERT_NE(block, nullptr) << "the block-in-inline card is gone from the demo page";
    EXPECT_GT(block->get_rect().width, 0.0f) << "the block child was never laid out";

    // The block is a SIBLING of the fragments, not inside one: hoisted to the
    // nearest block container, which is what §9.2.1.1 asks for.
    ASSERT_NE(block->get_parent(), nullptr);
    const auto* parent_element = dynamic_cast<const Element*>(block->get_parent()->get_dom_node());
    ASSERT_NE(parent_element, nullptr);
    EXPECT_NE(parent_element->get_tag_name(), "a") << "the block is still nested inside the link";

    // And the seznam shape: link > block wrapper > image. This is the one that
    // was 193 blank boxes.
    auto* icon = page.by_class("bii-icon");
    ASSERT_NE(icon, nullptr);
    ASSERT_FALSE(icon->get_children().empty()) << "the icon wrapper has no image in it";
    const auto& image_rect = icon->get_children()[0]->get_rect();
    EXPECT_GT(image_rect.width, 0.0f) << "the icon inside the link laid out to nothing";
    EXPECT_GT(image_rect.height, 0.0f);
}

// The whole shipped demo page, against every layout invariant.
//
// Worth more than the sum of the per-card tests above: those assert what each
// card claims, and this asserts that nothing ELSE broke while a card was being
// added. The page is the largest piece of markup in the repository that the
// project controls, so it is also the cheapest broad net available — and the
// four invariants are exactly the properties that no per-card assertion thinks
// to check.

// Card: "An image takes up its space before it arrives". Its visible claim is
// that three placeholders in equal-width slots have three different heights,
// each following the attributes on its own <img>.
//
// TWO ratios, not one. A single ratio would pass with the number hard-coded
// anywhere in the sizing path; two different ones prove it is being read from
// the page. The third slot pins the other half of the rule — one attribute is
// not a ratio, and nothing is invented from it.
TEST(PositioningLayoutTest, ShippedDemoImagesReserveSpaceFromTheirAttributes) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    auto* wide = page.by_class("res-16x9");
    auto* tall = page.by_class("res-2x3");
    auto* bare = page.by_class("res-none");
    ASSERT_NE(wide, nullptr) << "the space-reservation card is gone from the demo page";
    ASSERT_NE(tall, nullptr);
    ASSERT_NE(bare, nullptr);

    // The src is deliberately unresolvable, so nothing has decoded and what is
    // being measured is only the reserved box.
    const float slot = wide->get_rect().width;
    ASSERT_GT(slot, 0.0f);
    EXPECT_FLOAT_EQ(tall->get_rect().width, slot) << "the slots are not the same width; the comparison is void";

    EXPECT_NEAR(wide->get_rect().height, slot * 900.0f / 1600.0f, 0.5f) << "the 16:9 image did not reserve its shape";
    EXPECT_NEAR(tall->get_rect().height, slot * 600.0f / 400.0f, 0.5f) << "the 2:3 image did not reserve its shape";
    EXPECT_NEAR(bare->get_rect().height, 150.0f, 0.5f) << "a ratio was invented for an image whose page never gave one";
}

// Card: "A badge on the line, not below it". Its visible claims are that the
// inline-flex badge stays in the sentence, that its two halves sit side by side,
// and that a real block child still breaks the sentence.
//
// The last of those is the one that matters most. A "fix" that made every
// unrecognised display inline would satisfy the first two and be exactly as
// wrong as the bug — so the card carries both paragraphs and so does this test.
// Card: "A percentage height needs a height to be a percentage of". Every
// number the card's prose states is checked here, so the page cannot go on
// claiming them after the code stops producing them (story 10.4.2).
TEST(PositioningLayoutTest, ShippedDemoPercentageHeightsResolveAsTheCardClaims) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    // "the blue box is 100px and the pink box inside it is 50px" -- and the
    // second step is the load-bearing one: a percentage height that resolved has
    // to be definite in its turn.
    auto* half = page.by_class("ph-half");
    auto* quarter = page.by_class("ph-quarter");
    ASSERT_NE(half, nullptr) << "the percentage-height card is gone from the demo page";
    ASSERT_NE(quarter, nullptr);
    EXPECT_FLOAT_EQ(half->get_rect().height, 100.0f) << "50% of the frame's 200px content height";
    EXPECT_FLOAT_EQ(quarter->get_rect().height, 50.0f) << "50% of the blue box, which itself resolved";

    // "The grey box must stay exactly as tall as its own line of text": against
    // a container with no stated height the percentage does not resolve at all.
    // The two answers it must not give are far outside this range -- 0 if an
    // absent basis were read as zero, and half the card's own height if a
    // content height were treated as definite.
    auto* auto_child = page.by_class("ph-auto-child");
    ASSERT_NE(auto_child, nullptr);
    EXPECT_GT(auto_child->get_rect().height, 0.0f) << "an unresolved percentage height collapsed the box";
    EXPECT_LT(auto_child->get_rect().height, 40.0f)
        << "the grey box is " << auto_child->get_rect().height << "px, so a content height was treated as definite";

    // "this square used to render 100px tall": the image's own shape is 44x100
    // and the slot is 44x44.
    auto* icon = page.by_class("ph-icon");
    ASSERT_NE(icon, nullptr);
    EXPECT_FLOAT_EQ(icon->get_rect().width, 44.0f);
    EXPECT_FLOAT_EQ(icon->get_rect().height, 44.0f)
        << "the icon is " << icon->get_rect().height << "px tall; 100 is its intrinsic ratio deciding instead";

    // "The blue box asking for height: 100% has to be the full 90px" -- the
    // stretched flex item's height reaching what is inside it.
    auto* fill = page.by_class("ph-fill");
    ASSERT_NE(fill, nullptr);
    EXPECT_FLOAT_EQ(fill->get_rect().height, 90.0f)
        << "the fill is " << fill->get_rect().height
        << "px; anything short of 90 means the stretch never reached what was inside the item, leaving the box at "
           "its own content height";
}

TEST(PositioningLayoutTest, ShippedDemoInlineFlexBadgeStaysOnTheLine) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";

    auto* badge = page.by_class("ifx-badge");
    ASSERT_NE(badge, nullptr) << "the inline-flex card is gone from the demo page";
    ASSERT_EQ(badge->get_children().size(), 2u);

    // A flex row: the two halves sit side by side rather than stacking.
    const auto& first = badge->get_children()[0]->get_rect();
    const auto& second = badge->get_children()[1]->get_rect();
    EXPECT_GT(second.x, first.x) << "the badge's halves stacked; it is not laying out as flex";
    EXPECT_FLOAT_EQ(second.y, first.y);

    // The badge sits INSIDE its paragraph's first line rather than taking one of
    // its own: a one-line paragraph is about a line-height tall, and the badge's
    // own height is the giveaway if it has been blockified.
    ASSERT_NE(badge->get_parent(), nullptr);
    const float badge_bottom = badge->get_rect().y + badge->get_rect().height;
    EXPECT_GT(badge->get_rect().width, 0.0f);
    EXPECT_LT(badge->get_rect().height, 40.0f) << "the badge is a block spanning its own line";
    EXPECT_GT(badge_bottom, 0.0f);

    // And the control: a genuine block child still breaks its sentence, so the
    // paragraph containing it is taller than the one containing the badge.
    auto* block = page.by_class("ifx-block");
    ASSERT_NE(block, nullptr);
    const RenderObject* badge_para = badge->get_parent();
    const RenderObject* block_para = block->get_parent();
    ASSERT_NE(badge_para, nullptr);
    ASSERT_NE(block_para, nullptr);
    EXPECT_GT(block_para->get_rect().height, badge_para->get_rect().height)
        << "the block child did not break its sentence; §9.2.1.1 has stopped working";
}
TEST(PositioningLayoutTest, TheShippedDemoPageSatisfiesEveryLayoutInvariant) {
    ShippedDemoPage page;
    ASSERT_TRUE(page.load("m10.html")) << "could not load the shipped m10 demo page";
    EXPECT_LAYOUT_INVARIANTS(*page.root, page.viewport);
}

// --- T-LAYOUT-WIKIPEDIA-CONTAINER-1 ------------------------------------------
//
// Reported 2026-08-06: `.mw-page-container` on en.wikipedia.org laid out at
// y = -11994 in a 712px viewport. Three more boxes in the logs had the same
// shape, and every one of them was `position: relative` — which is the whole
// clue, because relative is the only path that moves a box by an offset.
//
// CSS 2.1 §9.4.3: a percentage `top`/`bottom` on a relatively positioned box
// refers to the CONTAINING BLOCK'S HEIGHT. When that height comes from content
// rather than from the author, the percentage cannot resolve, and the offset is
// treated as auto — which for relative positioning means zero. Resolving it
// against the laid-out height instead scales the shift with the document, so
// the taller the page the further off-screen the box goes.
namespace {
struct RelativeOffsetFixture {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Element> body;
    std::unique_ptr<RenderObject> root;

    void build(const std::string& css) {
        body = DomFactory::create_element(arena, "body");
        auto parent = DomFactory::create_element(arena, "div");
        parent->set_attribute("id", "parent");
        auto shifted = DomFactory::create_element(arena, "div");
        shifted->set_attribute("id", "shifted");
        auto filler = DomFactory::create_element(arena, "div");
        filler->set_attribute("id", "filler");
        parent->append_child(std::move(shifted));
        parent->append_child(std::move(filler));
        body->append_child(std::move(parent));

        Parser parser("body, div { margin: 0; padding: 0; } " + css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());
        TreeBuilder builder;
        root = builder.build(body.get());
        ASSERT_NE(root, nullptr);
        Rect viewport{0, 0, 800, 600};
        root->layout(context, viewport);
        Positioning::apply_positioning(*root, context, viewport);
    }

    float y_of(std::string_view id) {
        auto* node = find_by_id(root.get(), id);
        return node ? node->get_rect().y : -1.0f;
    }
};
}  // namespace

TEST(PositioningLayoutTest, APercentOffsetAgainstAnAutoHeightParentDoesNotMove) {
    RelativeOffsetFixture fixture;
    fixture.build(
        "#filler { height: 8000px; }"
        "#shifted { position: relative; bottom: 50%; height: 20px; }");

    // The parent is 8020px tall from content alone. Before the fix this box
    // sat at -4010 — half of that, and the same shape as Wikipedia's -11994.
    EXPECT_FLOAT_EQ(fixture.y_of("shifted"), 0.0f) << "a percentage offset resolved against a content-derived height";
}

// The counterpart: when the containing block's height IS authored, the
// percentage resolves normally. Without this the fix could be "ignore
// percentages", which would be a different bug.
TEST(PositioningLayoutTest, APercentOffsetAgainstADefiniteHeightStillResolves) {
    RelativeOffsetFixture fixture;
    fixture.build(
        "#parent { height: 400px; }"
        "#filler { height: 100px; }"
        "#shifted { position: relative; top: 25%; height: 20px; }");

    EXPECT_FLOAT_EQ(fixture.y_of("shifted"), 100.0f) << "25% of a definite 400px parent is 100px";
}

// A pixel offset never depended on the containing block, and must not start to.
TEST(PositioningLayoutTest, APixelOffsetIsUnaffectedByTheParentsHeight) {
    RelativeOffsetFixture fixture;
    fixture.build(
        "#filler { height: 8000px; }"
        "#shifted { position: relative; top: 30px; height: 20px; }");

    EXPECT_FLOAT_EQ(fixture.y_of("shifted"), 30.0f);
}

// Definiteness is inherited down the chain: a percentage height on the parent
// is definite only if what IT resolves against is. Otherwise `height: 100%`
// everywhere would quietly re-enable the bug.
TEST(PositioningLayoutTest, APercentHeightParentIsOnlyDefiniteIfItsOwnParentIs) {
    RelativeOffsetFixture fixture;
    fixture.build(
        "#parent { height: 100%; }"
        "#filler { height: 8000px; }"
        "#shifted { position: relative; bottom: 50%; height: 20px; }");

    EXPECT_FLOAT_EQ(fixture.y_of("shifted"), 0.0f)
        << "a percentage height parent was treated as definite without a definite basis";
}

// A percentage height on an OUT-OF-FLOW box resolves against its containing
// block, and an out-of-flow box always has a definite one: the viewport for
// `fixed`, the nearest positioned ancestor's padding box for `absolute`
// (CSS 2.1 §10.5, §10.1). Nothing about it is indefinite.
//
// `apply_positioning_recursive` laid every such box out with `{0, 0, base.width,
// 0.0f}` — the width from the containing block and the height hard-coded to
// ZERO — so `height: 100%` had nothing to resolve against and fell through to
// auto. For a replaced element that then means the intrinsic RATIO decides the
// height from the used width, which is not a small error when the used width is
// the whole viewport.
//
// Reported from super.cz 2026-08-22: a full-screen overlay `<img
// style="position:fixed; width:100%; height:100%">` laid out **1024x1536** in a
// 768px-tall viewport — twice the screen, covering the article.
TEST(PositioningLayoutTest, APercentageHeightResolvesAgainstAFixedBoxsViewport) {
    Hummingbird::Core::ArenaAllocator arena(1 << 16);
    const std::string html = "<html><body><img id='overlay' src='x.png'></body></html>";
    Hummingbird::Html::Parser parser(arena, html);
    auto parsed = parser.parse();

    Parser css(
        "html, body { margin: 0; padding: 0; } "
        "#overlay { position: fixed; top: 0; left: 0; width: 100%; height: 100%; }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    TreeBuilder builder;
    auto root = builder.build(parsed.dom.get());
    ASSERT_NE(root, nullptr);

    // A portrait image, so a ratio-derived height is unmistakably wrong: 2:3 at
    // 1024 wide would be 1536, exactly what super.cz produced.
    ImageBitmap bitmap;
    bitmap.width = 1024;
    bitmap.height = 1536;
    bitmap.stride = 4096;
    bitmap.format = PixelFormat::PRGB32;
    bitmap.pixels.resize(static_cast<size_t>(bitmap.stride) * 4);
    const Hummingbird::ResourceRef ref{1, 1};

    RenderImage* image = nullptr;
    std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
        if (!node || image) return;
        if (auto* found = dynamic_cast<RenderImage*>(node)) {
            image = found;
            return;
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(root.get());
    ASSERT_NE(image, nullptr);
    image->set_image(ref);

    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Test::StubImageResolver resolver(ref, &bitmap);
    context.set_resource_resolver(&resolver);
    const Rect viewport{0, 0, 1024, 768};
    root->layout(context, viewport);
    Positioning::apply_positioning(*root, context, viewport);

    EXPECT_FLOAT_EQ(image->get_rect().width, 1024.0f);
    EXPECT_FLOAT_EQ(image->get_rect().height, 768.0f)
        << "height:100% on a fixed box resolved to " << image->get_rect().height
        << " rather than the viewport's 768 — an out-of-flow box always has a definite containing block";
}

// A fixed box does not move when the page scrolls, INCLUDING one nested inside
// an inline several levels down. The existing coverage uses a fixed box that is
// a direct child of the body; super.cz's full-screen backdrop is
// `<div><a><img style="position:fixed"></a></div>`, and the report was that it
// "scrolls as I scroll the page".
//
// Written to settle that outright rather than reason about it: if this passes,
// the backdrop is a STACKING problem (we paint it over the article, the
// reference paints it behind), and no amount of looking at scroll code will
// help.
TEST(PositioningLayoutTest, AFixedBoxNestedInAnInlineDoesNotScroll) {
    Hummingbird::Core::ArenaAllocator arena(1 << 16);
    const std::string html =
        "<html><body><div class='wrap'><a class='link'><span id='backdrop'>x</span></a></div>"
        "<div class='tall'>tall</div></body></html>";
    Hummingbird::Html::Parser parser(arena, html);
    auto parsed = parser.parse();

    Parser css(
        "html, body, div, a, span { margin: 0; padding: 0; } "
        ".wrap { position: relative; } "
        "#backdrop { position: fixed; top: 0; left: 0; width: 100px; height: 50px; } "
        ".tall { height: 3000px; }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    TreeBuilder builder;
    auto root = builder.build(parsed.dom.get());
    ASSERT_NE(root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    const Rect viewport{0, 0, 800, 600};
    root->layout(context, viewport);
    Positioning::apply_positioning(*root, context, viewport);

    auto* backdrop = find_by_id(root.get(), "backdrop");
    ASSERT_NE(backdrop, nullptr);

    // The painted position is what "does it scroll" means, and it is decided by
    // the stacking walk rather than by the rect — a fixed box starts from the
    // offset with no scrolling folded into it.
    const auto unscrolled = Stacking::build_paint_order(*root, &viewport);
    Rect at_top{};
    Rect at_bottom{};
    for (const auto& entry : unscrolled) {
        if (entry.node == backdrop) at_top = entry.absolute;
    }
    Rect scrolled_viewport = viewport;
    scrolled_viewport.y = 900.0f;
    const auto scrolled = Stacking::build_paint_order(*root, &scrolled_viewport);
    for (const auto& entry : scrolled) {
        if (entry.node == backdrop) at_bottom = entry.absolute;
    }

    EXPECT_FLOAT_EQ(at_top.y, at_bottom.y)
        << "the fixed box moved from " << at_top.y << " to " << at_bottom.y << " when the page scrolled";
}

namespace {
class AbsoluteStaticPositionTest : public ::testing::Test {
protected:
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, 400, 300};

    void build(std::string_view html, const std::string& css) {
        Hummingbird::Html::Parser parser(arena, html);
        dom = std::move(parser.parse().dom);
        Parser styles("html, body, div, p, ul, li { margin:0; padding:0; } " + css);
        auto sheet = styles.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());
        TreeBuilder builder;
        root = builder.build(dom.get());
        layout();
    }
    void layout() {
        ASSERT_NE(root, nullptr);
        root->layout(context, viewport);
        Positioning::apply_positioning(*root, context, viewport);
    }
    RenderObject* box(std::string_view id) { return find_by_id(root.get(), id); }
    Rect rect(std::string_view id) {
        auto* found = box(id);
        EXPECT_NE(found, nullptr) << id;
        return found ? found->get_rect() : Rect{};
    }
    Rect painted(std::string_view id, const Rect& view) {
        for (const auto& entry : Stacking::build_paint_order(*root, &view)) {
            if (entry.node == box(id)) return entry.absolute;
        }
        ADD_FAILURE() << "missing painted box " << id;
        return {};
    }
};
}  // namespace

TEST_F(AbsoluteStaticPositionTest, BlockAnchorPreservesFlowAndMarginsAcrossReflow) {
    build("<div id='parent'><div id='before'></div><div id='abs'></div><div id='after'></div></div>",
          "#parent { position:relative; padding:10px; border:2px solid black; }"
          "#before { height:30px; margin-bottom:7px; } #after { height:20px; }"
          "#abs { position:absolute; top:auto; left:auto; width:60px; height:90px; margin: -8px 0 0 5px; }");
    EXPECT_FLOAT_EQ(rect("abs").x, 17);
    EXPECT_FLOAT_EQ(rect("abs").y, 41);
    EXPECT_FLOAT_EQ(rect("after").y, 49);
    EXPECT_FLOAT_EQ(rect("parent").height, 81);
    viewport.width = 260;
    layout();
    EXPECT_FLOAT_EQ(rect("abs").x, 17);
    EXPECT_FLOAT_EQ(rect("abs").y, 41);
    EXPECT_FLOAT_EQ(rect("after").y, 49);
}

TEST_F(AbsoluteStaticPositionTest, DdgLogoAutoTopUsesHeaderFlowAndNegativeMargin) {
    build("<div id='header'><a id='logo' class='header__logo-wrap'>Logo</a></div>",
          "#header { position:relative; padding:17px 12px; }"
          ".header__logo-wrap { position:absolute; margin-top:-8px; top:auto; }");
    EXPECT_FLOAT_EQ(rect("logo").x, 12);
    EXPECT_FLOAT_EQ(rect("logo").y, 9);
    EXPECT_FLOAT_EQ(rect("header").height, 34);
}

TEST_F(AbsoluteStaticPositionTest, OppositeInsetsWinAndAutoAxesStayIndependent) {
    build("<div id='parent'><div id='before'></div><div id='right'></div><div id='bottom'></div></div>",
          "#parent { position:relative; width:200px; height:100px; padding:10px; border:2px solid black; }"
          "#before { height:30px; } #right, #bottom { position:absolute; width:40px; height:20px; }"
          "#right { right:5px; margin-right:3px; margin-top:4px; }"
          "#bottom { bottom:6px; margin-bottom:2px; margin-left:7px; }");
    EXPECT_FLOAT_EQ(rect("right").x, 174);
    EXPECT_FLOAT_EQ(rect("right").y, 46);
    EXPECT_FLOAT_EQ(rect("bottom").x, 19);
    EXPECT_FLOAT_EQ(rect("bottom").y, 94);
}

TEST_F(AbsoluteStaticPositionTest, InlineAnchorDoesNotBreakOrEnlargeTheLine) {
    build("<div id='parent'><span id='before'>AB</span><span id='abs'>large</span><span id='after'>CD</span></div>",
          "#parent { position:relative; font-size:20px; } #abs { position:absolute; width:180px; height:100px; }");
    EXPECT_FLOAT_EQ(rect("abs").x, rect("before").x + rect("before").width);
    EXPECT_FLOAT_EQ(rect("after").x, rect("abs").x);
    EXPECT_FLOAT_EQ(rect("after").y, rect("before").y);
    EXPECT_FLOAT_EQ(rect("abs").y, 0);
    EXPECT_LT(rect("parent").height, 40);
}

// A BLOCK-level out-of-flow box interrupting a line does not sit in that line:
// had it been in flow it would have broken the line and started a new one, so
// its static position is the start of the NEXT line (CSS 2.1 10.6.4). An
// inline-level one keeps its place in the line, which the test above pins --
// this is the other half, and the two differ only when inline content precedes.
TEST_F(AbsoluteStaticPositionTest, ABlockLevelOutOfFlowBoxAnchorsToTheNextLine) {
    build("<div id='parent'><span id='before'>AB</span><div id='abs'>x</div><span id='after'>CD</span></div>",
          "#parent { position:relative; padding:10px; font-size:20px; }"
          "#abs { position:absolute; width:30px; height:15px; }");
    // The out-of-flow box took no room, so the parent is exactly one line tall
    // and `after` never left the line `before` is on.
    EXPECT_FLOAT_EQ(painted("after", viewport).y, painted("before", viewport).y);
    const float line_height = rect("parent").height - 20.0f;
    ASSERT_GT(line_height, 0.0f) << "the parent must have a line for this to test anything";
    EXPECT_FLOAT_EQ(rect("abs").x, 10) << "a block-level box starts at the content edge, not mid-line";
    EXPECT_FLOAT_EQ(rect("abs").y, 10 + line_height)
        << "a block-level box anchors one line box down, not to the top of the line it interrupted";
}

TEST_F(AbsoluteStaticPositionTest, NestedInlineAnchorsUseTheFormattingContextThenBecomeLocal) {
    build(
        "<div id='parent'><span>prefix </span><span id='wrap'><span>AB</span><span id='abs'>X</span><span "
        "id='after'>CD</span></span></div>",
        "#parent { position:relative; padding:12px; font-size:20px; } #abs { position:absolute; }");
    const auto abs = painted("abs", viewport);
    const auto after = painted("after", viewport);
    EXPECT_FLOAT_EQ(abs.x, after.x);
    EXPECT_FLOAT_EQ(abs.y, 12);
    viewport.width = 90;
    layout();
    EXPECT_GE(painted("abs", viewport).y, 12);
    EXPECT_LT(painted("abs", viewport).x, 90);
}

TEST_F(AbsoluteStaticPositionTest, EmptyInlineWrapperRetainsItsAnchor) {
    build(
        "<div id='parent'><span id='before'>AB</span><span id='wrap'><span id='abs'>X</span></span><span "
        "id='after'>CD</span></div>",
        "#parent { position:relative; padding:12px; font-size:20px; } #abs { position:absolute; }");
    EXPECT_FLOAT_EQ(painted("abs", viewport).x, painted("after", viewport).x);
    EXPECT_FLOAT_EQ(painted("abs", viewport).y, 12);
    EXPECT_FLOAT_EQ(rect("wrap").width, 0);
}

// An inline wrapper whose only child is out of flow keeps a real position, and
// the case that proves it is the tooltip idiom: `position:relative` on the
// wrapper makes it the CONTAINING BLOCK, so its origin is what the child's
// `left`/`top` are measured from. Collapsed to the line's origin instead, the
// tooltip appears at the start of the line rather than beside its own word --
// and a static-position-only test cannot see the difference, because the two
// errors cancel when the child is anchored to that same collapsed origin.
TEST_F(AbsoluteStaticPositionTest, ARelativeEmptyWrapperIsTheContainingBlockAtItsAnchor) {
    build(
        "<div id='parent'><span id='before'>ABAB</span><span id='wrap'><span id='tip'>T</span></span>"
        "<span id='after'>CD</span></div>",
        "#parent { padding:12px; font-size:20px; } #wrap { position:relative; }"
        "#tip { position:absolute; left:5px; top:4px; }");
    // `after` follows a zero-width wrapper, so its left edge IS the anchor.
    const float anchor_x = painted("after", viewport).x;
    ASSERT_GT(anchor_x, 12.0f) << "the wrapper must sit past the padding for this to test anything";
    EXPECT_FLOAT_EQ(painted("tip", viewport).x, anchor_x + 5);
    EXPECT_FLOAT_EQ(painted("tip", viewport).y, 16);
}

TEST_F(AbsoluteStaticPositionTest, NestedAbsoluteParentRelayoutRefreshesChildAnchor) {
    build(
        "<div id='outer'><div id='before'></div><div id='abs'><div id='filler'></div><div "
        "id='inner'></div></div></div>",
        "#outer { position:relative; padding:10px; } #before { height:30px; }"
        "#abs { position:absolute; width:100px; padding:5px; } #filler { height:20px; }"
        "#inner { position:absolute; width:10px; height:10px; }");
    EXPECT_FLOAT_EQ(rect("abs").y, 40);
    EXPECT_FLOAT_EQ(rect("inner").x, 5);
    EXPECT_FLOAT_EQ(rect("inner").y, 25);
    EXPECT_FLOAT_EQ(painted("inner", viewport).y, 65);
    layout();
    EXPECT_FLOAT_EQ(painted("inner", viewport).y, 65);
}

TEST_F(AbsoluteStaticPositionTest, FlexAnchorUsesSoleItemAlignmentNotOtherSiblings) {
    build("<div id='parent'><div id='flow'></div><div id='abs'></div></div>",
          "#parent { display:flex; position:relative; width:200px; height:100px; padding:10px; justify-content:center; "
          "align-items:center; }"
          "#flow { width:120px; height:20px; } #abs { position:absolute; width:40px; height:20px; }");
    EXPECT_FLOAT_EQ(rect("abs").x, 90);
    EXPECT_FLOAT_EQ(rect("abs").y, 50);
    EXPECT_FLOAT_EQ(rect("flow").x, 50);
}

TEST_F(AbsoluteStaticPositionTest, FixedGridAndListChildrenReserveNoSpace) {
    build(
        "<div id='grid'><div id='fixed'></div><div id='cell'></div></div><ul><li id='li'><div id='flow'></div><div "
        "id='abs'></div></li></ul>",
        "#grid { display:grid; grid-template-columns:100px; padding:10px; }"
        "#fixed { position:fixed; width:40px; height:80px; } #cell, #flow { height:20px; }"
        "#li { position:relative; list-style-type:none; padding:7px; } #abs { position:absolute; width:20px; "
        "height:90px; }");
    EXPECT_FLOAT_EQ(rect("grid").height, 40);
    EXPECT_FLOAT_EQ(rect("fixed").y, 10);
    EXPECT_FLOAT_EQ(rect("li").height, 34);
    EXPECT_FLOAT_EQ(rect("abs").y, 27);
    Rect scrolled = viewport;
    scrolled.y = 100;
    EXPECT_FLOAT_EQ(painted("fixed", viewport).y, painted("fixed", scrolled).y);
}
