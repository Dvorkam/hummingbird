#include <gtest/gtest.h>

#include <string_view>
#include <utility>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/LayoutInvariants.h"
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

struct FlexFixture {
    Hummingbird::Core::ArenaAllocator arena{8192};
    Hummingbird::Core::ArenaPtr<Element> body;
    std::unique_ptr<RenderObject> render_root;
    Hummingbird::Test::TestGraphicsContext context;

    // Builds <body><div id="c"><div id="a"/><div id="b"/>[<div id="d"/>]</div></body>,
    // applies the given CSS, and lays out at an 800x600 viewport.
    void build(const std::string& css, bool third_item = false) {
        body = DomFactory::create_element(arena, "body");
        auto container = DomFactory::create_element(arena, "div");
        container->set_attribute("id", "c");
        auto a = DomFactory::create_element(arena, "div");
        a->set_attribute("id", "a");
        auto b = DomFactory::create_element(arena, "div");
        b->set_attribute("id", "b");
        container->append_child(std::move(a));
        container->append_child(std::move(b));
        if (third_item) {
            auto d = DomFactory::create_element(arena, "div");
            d->set_attribute("id", "d");
            container->append_child(std::move(d));
        }
        body->append_child(std::move(container));

        std::string full_css = "body, div { margin: 0; padding: 0; } " + css;
        Parser parser(full_css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());

        TreeBuilder builder;
        render_root = builder.build(body.get());
        ASSERT_NE(render_root, nullptr);
        Rect viewport{0, 0, 800, 600};
        render_root->layout(context, viewport);
        // Every flex fixture is now also a balloon detector, for one line in
        // the shared harness rather than one per test (story 10.11.3). This is
        // where most of the invariant helper's value is: the checks run over
        // trees nobody wrote them for.
        EXPECT_LAYOUT_INVARIANTS(*render_root, viewport);
    }
};

}  // namespace

TEST(FlexLayoutTest, RowPlacesItemsSideBySide) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; }
        #a { width: 50px; height: 20px; }
        #b { width: 70px; height: 30px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    auto* c = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);

    EXPECT_FLOAT_EQ(a->get_rect().x, 0.0f);
    EXPECT_FLOAT_EQ(a->get_rect().y, 0.0f);
    EXPECT_FLOAT_EQ(a->get_rect().width, 50.0f);
    EXPECT_FLOAT_EQ(a->get_rect().height, 20.0f);
    EXPECT_FLOAT_EQ(b->get_rect().x, 50.0f);
    EXPECT_FLOAT_EQ(b->get_rect().y, 0.0f);
    EXPECT_FLOAT_EQ(b->get_rect().width, 70.0f);
    // Container hugs the tallest item.
    EXPECT_FLOAT_EQ(c->get_rect().height, 30.0f);
}

TEST(FlexLayoutTest, FlexGrowDistributesFreeSpaceProportionally) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; }
        #a { flex: 1; height: 10px; }
        #b { flex: 2; height: 10px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    EXPECT_NEAR(a->get_rect().width, 100.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().width, 200.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().x, 100.0f, 0.5f);
}

TEST(FlexLayoutTest, FlexShrinkResolvesOverflowProportionally) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; }
        #a { width: 200px; height: 10px; }
        #b { width: 200px; height: 10px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    EXPECT_NEAR(a->get_rect().width, 150.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().width, 150.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().x, 150.0f, 0.5f);
}

TEST(FlexLayoutTest, JustifyContentCenterAndSpaceBetween) {
    FlexFixture centered;
    centered.build(R"(
        #c { display: flex; width: 300px; justify-content: center; }
        #a { width: 50px; height: 10px; }
        #b { width: 50px; height: 10px; }
    )");
    auto* a = find_by_id(centered.render_root.get(), "a");
    auto* b = find_by_id(centered.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_NEAR(a->get_rect().x, 100.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().x, 150.0f, 0.5f);

    FlexFixture spaced;
    spaced.build(R"(
        #c { display: flex; width: 300px; justify-content: space-between; }
        #a { width: 50px; height: 10px; }
        #b { width: 50px; height: 10px; }
    )");
    a = find_by_id(spaced.render_root.get(), "a");
    b = find_by_id(spaced.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_NEAR(a->get_rect().x, 0.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().x, 250.0f, 0.5f);
}

TEST(FlexLayoutTest, AlignItemsCenterInDefiniteHeightContainer) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; height: 100px; align-items: center; }
        #a { width: 50px; height: 20px; }
        #b { width: 50px; height: 40px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    auto* c = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);

    EXPECT_NEAR(a->get_rect().y, 40.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().y, 30.0f, 0.5f);
    EXPECT_FLOAT_EQ(c->get_rect().height, 100.0f);
}

TEST(FlexLayoutTest, ColumnStacksItemsAndStretchesWidth) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; flex-direction: column; width: 300px; }
        #a { height: 20px; }
        #b { height: 30px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    auto* c = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);

    EXPECT_FLOAT_EQ(a->get_rect().y, 0.0f);
    EXPECT_FLOAT_EQ(a->get_rect().height, 20.0f);
    EXPECT_FLOAT_EQ(b->get_rect().y, 20.0f);
    EXPECT_FLOAT_EQ(b->get_rect().height, 30.0f);
    // Stretch: items fill the cross axis (container width).
    EXPECT_FLOAT_EQ(a->get_rect().width, 300.0f);
    EXPECT_FLOAT_EQ(b->get_rect().width, 300.0f);
    EXPECT_FLOAT_EQ(c->get_rect().height, 50.0f);
}

TEST(FlexLayoutTest, OrderControlsVisualPlacement) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; }
        #a { width: 50px; height: 10px; order: 2; }
        #b { width: 50px; height: 10px; order: 1; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    EXPECT_NEAR(b->get_rect().x, 0.0f, 0.5f);
    EXPECT_NEAR(a->get_rect().x, 50.0f, 0.5f);
}

TEST(FlexLayoutTest, RowReverseReversesVisualOrder) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; flex-direction: row-reverse; width: 300px; justify-content: flex-start; }
        #a { width: 50px; height: 10px; }
        #b { width: 50px; height: 10px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    // Visual order flips: b first, then a.
    EXPECT_NEAR(b->get_rect().x, 0.0f, 0.5f);
    EXPECT_NEAR(a->get_rect().x, 50.0f, 0.5f);
}

TEST(FlexLayoutTest, FlexShorthandExpandsToGrowShrinkBasis) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; }
        #a { flex: 2; height: 10px; }
        #b { flex: 0 0 80px; height: 10px; }
    )");

    auto* a_node = find_by_id(fixture.render_root.get(), "a");
    auto* b_node = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a_node, nullptr);
    ASSERT_NE(b_node, nullptr);

    const auto* a_style = a_node->get_computed_style();
    const auto* b_style = b_node->get_computed_style();
    ASSERT_NE(a_style, nullptr);
    ASSERT_NE(b_style, nullptr);

    EXPECT_FLOAT_EQ(a_style->flex_grow, 2.0f);
    EXPECT_FLOAT_EQ(a_style->flex_shrink, 1.0f);
    ASSERT_TRUE(a_style->flex_basis.has_value());
    EXPECT_FLOAT_EQ(a_style->flex_basis->px, 0.0f);

    EXPECT_FLOAT_EQ(b_style->flex_grow, 0.0f);
    EXPECT_FLOAT_EQ(b_style->flex_shrink, 0.0f);
    ASSERT_TRUE(b_style->flex_basis.has_value());
    EXPECT_FLOAT_EQ(b_style->flex_basis->px, 80.0f);

    // Layout consequence: a takes the remaining 220px, b keeps its 80px basis.
    EXPECT_NEAR(a_node->get_rect().width, 220.0f, 0.5f);
    EXPECT_NEAR(b_node->get_rect().width, 80.0f, 0.5f);
}

TEST(FlexLayoutTest, PercentBasisResolvesAgainstContainerMainSize) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 400px; }
        #a { flex-basis: 25%; height: 10px; }
        #b { flex-basis: 50%; height: 10px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    EXPECT_NEAR(a->get_rect().width, 100.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().width, 200.0f, 0.5f);
    EXPECT_NEAR(b->get_rect().x, 100.0f, 0.5f);
}

TEST(FlexLayoutTest, FlexWrapMovesOverflowingItemToNextLine) {
    FlexFixture fixture;
    // a(60)+b(60)=120 fit in 130; d(60) overflows and wraps to a second line.
    fixture.build(R"(
        #c { display: flex; flex-wrap: wrap; width: 130px; }
        #a { width: 60px; height: 20px; flex-shrink: 0; }
        #b { width: 60px; height: 20px; flex-shrink: 0; }
        #d { width: 60px; height: 30px; flex-shrink: 0; }
    )",
                  /*third_item=*/true);

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    auto* d = find_by_id(fixture.render_root.get(), "d");
    auto* c = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_NE(d, nullptr);
    ASSERT_NE(c, nullptr);

    // Line 1: a and b side by side at the top.
    EXPECT_FLOAT_EQ(a->get_rect().y, 0.0f);
    EXPECT_FLOAT_EQ(b->get_rect().x, 60.0f);
    EXPECT_FLOAT_EQ(b->get_rect().y, 0.0f);
    // Line 2: d drops below line 1 (whose cross height is 20).
    EXPECT_FLOAT_EQ(d->get_rect().x, 0.0f);
    EXPECT_FLOAT_EQ(d->get_rect().y, 20.0f);
    // Container height spans both lines: 20 + 30.
    EXPECT_FLOAT_EQ(c->get_rect().height, 50.0f);
}

TEST(FlexLayoutTest, FlexWrapReverseStacksLinesFromOppositeSide) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; flex-wrap: wrap-reverse; width: 130px; }
        #a { width: 60px; height: 20px; flex-shrink: 0; }
        #b { width: 60px; height: 20px; flex-shrink: 0; }
        #d { width: 60px; height: 30px; flex-shrink: 0; }
    )",
                  /*third_item=*/true);

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* d = find_by_id(fixture.render_root.get(), "d");
    auto* c = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(d, nullptr);
    ASSERT_NE(c, nullptr);

    // wrap-reverse puts the last line (d) at the top and the first line (a,b) below.
    EXPECT_FLOAT_EQ(d->get_rect().y, 0.0f);
    EXPECT_FLOAT_EQ(a->get_rect().y, 30.0f);
    EXPECT_FLOAT_EQ(c->get_rect().height, 50.0f);
}

TEST(FlexLayoutTest, AlignItemsBaselineAlignsFirstLineBaselines) {
    FlexFixture fixture;
    // Same box height, very different font sizes -> different ascents. Baseline
    // alignment keeps the larger-text item at the top and pushes the smaller-text
    // item down so their text baselines line up.
    fixture.build(R"(
        #c { display: flex; align-items: baseline; width: 300px; }
        #a { width: 40px; height: 50px; font-size: 40px; }
        #b { width: 40px; height: 50px; font-size: 10px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    EXPECT_NEAR(a->get_rect().y, 0.0f, 1.0f);
    // b is shifted down by roughly (ascent_a - ascent_b) ~ (32 - 8) = 24px.
    EXPECT_GT(b->get_rect().y, 10.0f);
    EXPECT_NEAR(b->get_rect().y, 24.0f, 3.0f);
}

TEST(FlexLayoutTest, CheckboxInputIsFixedSquareInFlexRow) {
    Hummingbird::Core::ArenaAllocator arena{8192};
    Hummingbird::Test::TestGraphicsContext context;

    auto body = DomFactory::create_element(arena, "body");
    auto li = DomFactory::create_element(arena, "li");
    li->set_attribute("id", "li");
    auto box = DomFactory::create_element(arena, "input");
    box->set_attribute("id", "box");
    box->set_attribute("type", "checkbox");
    auto label = DomFactory::create_element(arena, "span");
    label->set_attribute("id", "lbl");
    label->append_child(DomFactory::create_text(arena, "a task"));
    li->append_child(std::move(box));
    li->append_child(std::move(label));
    body->append_child(std::move(li));

    std::string css =
        "body { margin: 0; padding: 0; } "
        "li { display: flex; flex-direction: row; align-items: center; width: 590px; } "
        "#box { flex: none; margin: 0; } "
        "#lbl { flex: 1; margin: 0 12px; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    Rect viewport{0, 0, 800, 600};
    root->layout(context, viewport);

    // A checkbox must stay a fixed square, not stretch to a text-input rectangle
    // just because it sits in a flex row (the UA default gives it width==height).
    auto* box_box = find_by_id(root.get(), "box");
    ASSERT_NE(box_box, nullptr);
    const auto& r = box_box->get_rect();
    EXPECT_NEAR(r.width, 16.0f, 0.5f);
    EXPECT_NEAR(r.height, 16.0f, 0.5f);
}

TEST(FlexLayoutTest, BlockDescendantDoesNotBalloonRowItemShrinkToFitWidth) {
    // Regression for T-LAYOUT-SHRINK-TO-FIT-1: same root cause as
    // T-LAYOUT-TABLE-INTRINSIC-BLOCK-1, but for a flex row item instead of a
    // table cell. A row-direction flex item with no explicit width/basis is
    // measured by laying it out at an oversized probe width; if it contains an
    // auto-width display:block descendant, that descendant stretches to fill
    // the probe unless the shrink-to-fit width is derived recursively from
    // content.
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "c");

    auto item_a = DomFactory::create_element(arena, "div");
    item_a->set_attribute("id", "a");
    auto nested_block = DomFactory::create_element(arena, "div");
    nested_block->append_child(DomFactory::create_text(arena, "x"));
    item_a->append_child(std::move(nested_block));
    container->append_child(std::move(item_a));

    auto item_b = DomFactory::create_element(arena, "div");
    item_b->set_attribute("id", "b");
    item_b->append_child(DomFactory::create_text(arena, "y"));
    container->append_child(std::move(item_b));

    body->append_child(std::move(container));

    Parser parser("body, div { margin: 0; padding: 0; } #c { display: flex; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    root->layout(context, viewport);

    auto* a = find_by_id(root.get(), "a");
    auto* b = find_by_id(root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    // Item "a" must shrink to its (short) text content, not the ~100000px
    // measurement probe, and item "b" must sit right beside it.
    EXPECT_LT(a->get_rect().width, 200.0f) << "flex item ballooned to " << a->get_rect().width;
    EXPECT_FLOAT_EQ(b->get_rect().x, a->get_rect().width);
}

// --- T-LAYOUT-AUTO-WIDTH-BALLOON-1 -------------------------------------------
//
// A flex item with `flex-shrink: 0` and an auto width is measured by laying it
// out at a 100000px probe and then deriving a sane width from its content
// (`Metrics::max_content_width`). That derivation walked the children and took
// `child.rect.x + max_content_width(child)` — the child's laid-out POSITION plus
// its width.
//
// The position is only meaningful when the measurement layout encoded a running
// sum in it, which is true of inline siblings advancing rightward. It is NOT
// true of a block child CENTERED by `margin: 0 auto`: under a 100000px probe
// such a child sits at x ≈ 50000, and adding that to its width reports a
// max-content width of ~50000 + w/2 for a box whose content is `w` wide.
//
// Reported live as `<h1 class='flex-shrink-0 …'> rect=(36,130 50082x100)`, which
// is exactly 50000 + 164/2 for a 164px-wide centred child.
TEST(FlexLayoutTest, ACentredChildDoesNotBalloonItsFlexItemsBasis) {
    Hummingbird::Core::ArenaAllocator arena{8192};
    Hummingbird::Test::TestGraphicsContext context;

    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "c");
    auto item = DomFactory::create_element(arena, "div");
    item->set_attribute("id", "item");
    auto centred = DomFactory::create_element(arena, "div");
    centred->set_attribute("id", "centred");
    item->append_child(std::move(centred));
    container->append_child(std::move(item));
    body->append_child(std::move(container));

    const std::string css =
        "body, div { margin: 0; padding: 0; }"
        "#c { display: flex; width: 800px; }"
        // `flex-shrink: 0` is what makes the bad basis stick: the item keeps
        // whatever size it was given rather than being squeezed back.
        "#item { flex-shrink: 0; height: 100px; }"
        "#centred { width: 164px; height: 100px; margin: 0 auto; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    render_root->layout(context, Rect{0, 0, 800, 600});

    auto* laid_out = find_by_id(render_root.get(), "item");
    ASSERT_NE(laid_out, nullptr);
    // The item's content is 164px wide. Anything in the tens of thousands is the
    // probe width leaking through the centring offset.
    EXPECT_LE(laid_out->get_rect().width, 800.0f)
        << "the flex item ballooned to " << laid_out->get_rect().width << "px from a 164px child";
}

// The other half of T-LAYOUT-AUTO-WIDTH-BALLOON-1: content centred by
// `text-align: center` rather than by auto margins. The reported case was a
// Wikipedia `<th class='navbox-title'>` at 303014px wide.
//
// Inline children's x IS trusted by the measurement (it encodes their running
// sum along the line), so if alignment also shifts them, the same probe offset
// rides in through a different door.
TEST(FlexLayoutTest, CentredTextDoesNotBalloonItsFlexItemsBasis) {
    Hummingbird::Core::ArenaAllocator arena{8192};
    Hummingbird::Test::TestGraphicsContext context;

    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "c");
    auto item = DomFactory::create_element(arena, "div");
    item->set_attribute("id", "item");
    item->append_child(DomFactory::create_text(arena, "Navbox title"));
    container->append_child(std::move(item));
    body->append_child(std::move(container));

    const std::string css =
        "body, div { margin: 0; padding: 0; }"
        "#c { display: flex; width: 800px; }"
        "#item { flex-shrink: 0; height: 32px; text-align: center; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    render_root->layout(context, Rect{0, 0, 800, 600});

    auto* laid_out = find_by_id(render_root.get(), "item");
    ASSERT_NE(laid_out, nullptr);
    EXPECT_LE(laid_out->get_rect().width, 800.0f)
        << "the flex item ballooned to " << laid_out->get_rect().width << "px from one short line of text";
}

// T-LAYOUT-FLEX-PERCENT-INTRINSIC-1.
//
// A percentage needs a definite containing block. During an intrinsic pass there
// is none — the "container width" is a ~100000px probe — so a percentage does
// not constrain and the box falls back to auto. Story 10.4.1 established that in
// `Metrics::length_constrains`; the flex basis path resolved `width` without it,
// so a `width: 50%` item measured under the probe took half of THAT as its
// basis. Same shape as the 22129px `<td>` 10.4.1 was written to fix.
//
// The flex container is itself inside a shrink-to-fit box, which is what forces
// the intrinsic measurement to happen at all.
TEST(FlexLayoutTest, APercentWidthFlexItemDoesNotResolveAgainstTheMeasurementProbe) {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;

    auto body = DomFactory::create_element(arena, "body");
    auto shrink = DomFactory::create_element(arena, "div");
    shrink->set_attribute("id", "shrink");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "c");
    auto item = DomFactory::create_element(arena, "div");
    item->set_attribute("id", "item");
    item->append_child(DomFactory::create_text(arena, "half"));
    container->append_child(std::move(item));
    shrink->append_child(std::move(container));
    body->append_child(std::move(shrink));

    const std::string css =
        "body, div { margin: 0; padding: 0; }"
        // inline-block forces a shrink-to-fit measurement of the subtree.
        "#shrink { display: inline-block; }"
        "#c { display: flex; }"
        "#item { width: 50%; height: 20px; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    render_root->layout(context, Rect{0, 0, 800, 600});

    auto* laid_out = find_by_id(render_root.get(), "item");
    ASSERT_NE(laid_out, nullptr);
    EXPECT_LE(laid_out->get_rect().width, 800.0f)
        << "the item resolved 50% against the measurement probe: " << laid_out->get_rect().width << "px";
}

// T-LAYOUT-FLEX-JUSTIFY-BALLOON-1 — the third door into
// T-LAYOUT-AUTO-WIDTH-BALLOON-1, after `margin: 0 auto` and `text-align:
// center` above.
//
// `intrinsic_content_right` trusts a child's laid-out x where it encodes a
// running sum, and asked "is the CHILD inline-level?". But what makes x a
// running sum belongs to the CONTAINER: an inline formatting context advances
// its children along a line, while a flex container PLACES them by
// `justify-content` against the measurement width. So an inline-level item
// centred in an inline-flex box sat at x ≈ 50000 under the 100000px probe and
// carried the probe straight into the measured width — the same shape as the
// two above, through a door neither of them closed.
//
// Reported live on lemonde.fr as <div id='live' class='ds-tag ds-card__tag …'>
// at 24982.4px: a red LIVE badge on a live-blog card, `display: inline-flex`
// holding a 7px icon and a text run. 24982 rather than ~100000 because
// `measure_atomic_inline` measures and then lays out again at what it measured,
// and centring halves the offset each time.
//
// The assertion is the PROPERTY, not the number: `justify-content` distributes
// space inside a box whose size is already decided, so it cannot change that
// box's intrinsic width. Three values must give one answer.
TEST(FlexLayoutTest, JustifyContentDoesNotChangeAnInlineFlexBoxsIntrinsicWidth) {
    const auto measure = [](const char* justify) {
        Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
        Hummingbird::Test::TestGraphicsContext context;

        auto body = DomFactory::create_element(arena, "body");
        auto host = DomFactory::create_element(arena, "div");
        host->set_attribute("id", "host");
        auto tag = DomFactory::create_element(arena, "div");
        tag->set_attribute("id", "tag");
        // An inline-level child, so the old guard trusted its x, and a block
        // child, so the atomic-inline measure runs its second pass.
        auto icon = DomFactory::create_element(arena, "span");
        icon->set_attribute("id", "icon");
        auto label = DomFactory::create_element(arena, "p");
        label->append_child(DomFactory::create_text(arena, "Live"));
        tag->append_child(std::move(icon));
        tag->append_child(std::move(label));
        host->append_child(std::move(tag));
        body->append_child(std::move(host));

        const std::string css = std::string("body, div, span, p { margin: 0; padding: 0; }") +
                                "#host { display: block; }" +
                                "#tag { display: inline-flex; padding: 0 10px; justify-content: " + justify + "; }" +
                                "#icon { display: inline-block; width: 7px; height: 7px; }" + "p { display: block; }";
        Parser parser(css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());

        TreeBuilder builder;
        auto render_root = builder.build(body.get());
        EXPECT_NE(render_root, nullptr);
        render_root->layout(context, Rect{0, 0, 800, 600});
        auto* laid_out = find_by_id(render_root.get(), "tag");
        EXPECT_NE(laid_out, nullptr);
        return laid_out ? laid_out->get_rect().width : -1.0f;
    };

    const float start = measure("flex-start");
    const float centre = measure("center");
    const float end = measure("flex-end");

    // Both bounds, and the lower one is not decoration. "Did not balloon" is
    // satisfied by ZERO, and three zeroes agree with each other as happily as
    // three right answers — so an upper bound plus equality would accept a fix
    // that replaced the balloon with invisible content. That is the precise
    // failure this change had to avoid, so the fixture has to be able to see it.
    //
    // 10px padding either side, a 7px icon and the label "Live" side by side on
    // one flex line. The test font is deterministic, so the sum is exact.
    EXPECT_FLOAT_EQ(start, 10.0f + 7.0f + 32.0f + 10.0f)
        << "flex-start measured " << start << "px, not its padding + icon + label";
    EXPECT_FLOAT_EQ(centre, start) << "justify-content: center changed the intrinsic width to " << centre << "px, from "
                                   << start << "px — a justification offset reached the measurement";
    EXPECT_FLOAT_EQ(end, start) << "justify-content: flex-end changed the intrinsic width to " << end << "px, from "
                                << start << "px — a justification offset reached the measurement";
}

// The COLUMN half of the same defect, and the reason the position guard earns
// its place. A row container returns the item sum and never consults a laid-out
// x at all, so the guard is dead code there — it is the cross axis that still
// reads positions, and in a column the cross axis IS the width. `align-items:
// center` places an item at x ≈ 50000 under the probe exactly as
// `justify-content: center` does along a row.
//
// Without this the guard would have shipped untested behind the sum, which is
// how a second door stays open after the first is closed.
TEST(FlexLayoutTest, AlignItemsDoesNotChangeAColumnFlexBoxsIntrinsicWidth) {
    const auto measure = [](const char* align) {
        Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
        Hummingbird::Test::TestGraphicsContext context;

        auto body = DomFactory::create_element(arena, "body");
        auto host = DomFactory::create_element(arena, "div");
        host->set_attribute("id", "host");
        auto tag = DomFactory::create_element(arena, "div");
        tag->set_attribute("id", "tag");
        auto icon = DomFactory::create_element(arena, "span");
        icon->set_attribute("id", "icon");
        auto label = DomFactory::create_element(arena, "p");
        label->append_child(DomFactory::create_text(arena, "Live"));
        tag->append_child(std::move(icon));
        tag->append_child(std::move(label));
        host->append_child(std::move(tag));
        body->append_child(std::move(host));

        const std::string css =
            std::string("body, div, span, p { margin: 0; padding: 0; }") + "#host { display: block; }" +
            "#tag { display: inline-flex; flex-direction: column; padding: 0 10px; align-items: " + align + "; }" +
            "#icon { display: inline-block; width: 7px; height: 7px; }" + "p { display: block; }";
        Parser parser(css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());

        TreeBuilder builder;
        auto render_root = builder.build(body.get());
        EXPECT_NE(render_root, nullptr);
        render_root->layout(context, Rect{0, 0, 800, 600});
        auto* laid_out = find_by_id(render_root.get(), "tag");
        EXPECT_NE(laid_out, nullptr);
        return laid_out ? laid_out->get_rect().width : -1.0f;
    };

    const float start = measure("flex-start");
    const float centre = measure("center");
    const float end = measure("flex-end");

    // As above, a lower bound as well as an upper one: three collapsed boxes
    // agree with each other just as neatly as three correct ones. A COLUMN
    // stacks its items, so the width is the widest of them — the 32px label —
    // inside 20px of padding, rather than the row's sum.
    EXPECT_FLOAT_EQ(start, 10.0f + 32.0f + 10.0f)
        << "flex-start measured " << start << "px, not its padding + widest item";
    EXPECT_FLOAT_EQ(centre, start) << "align-items: center changed the intrinsic width to " << centre << "px, from "
                                   << start << "px — an alignment offset reached the measurement";
    EXPECT_FLOAT_EQ(end, start) << "align-items: flex-end changed the intrinsic width to " << end << "px, from "
                                << start << "px — an alignment offset reached the measurement";
}

// The other half of the same fix, and the reason rejecting the position was not
// enough on its own. A row flex container's max-content main size is the SUM of
// its items' outer sizes, where a block's is its widest child — so falling back
// to "widest child" would have cured the balloon by making the box too NARROW,
// which is the same defect wearing the opposite sign and would have shipped
// looking like a fix.
TEST(FlexLayoutTest, ARowFlexBoxMeasuresTheSumOfItsItemsNotTheWidest) {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;

    auto body = DomFactory::create_element(arena, "body");
    auto host = DomFactory::create_element(arena, "div");
    host->set_attribute("id", "host");
    auto tag = DomFactory::create_element(arena, "div");
    tag->set_attribute("id", "tag");
    for (int i = 0; i < 3; ++i) {
        auto cell = DomFactory::create_element(arena, "span");
        cell->set_attribute("id", i == 0 ? "first" : "other");
        tag->append_child(std::move(cell));
    }
    host->append_child(std::move(tag));
    body->append_child(std::move(host));

    const std::string css =
        "body, div, span { margin: 0; padding: 0; }"
        "#host { display: block; }"
        "#tag { display: inline-flex; }"
        "span { display: inline-block; width: 30px; height: 10px; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    render_root->layout(context, Rect{0, 0, 800, 600});

    auto* laid_out = find_by_id(render_root.get(), "tag");
    ASSERT_NE(laid_out, nullptr);
    EXPECT_FLOAT_EQ(laid_out->get_rect().width, 90.0f)
        << "three 30px items side by side measured " << laid_out->get_rect().width
        << "px; 30 would mean the widest item rather than the sum, and the content would be clipped";
}

// T-LAYOUT-FLEX-GROW-PROBE-SUM-1: the sum must add CONTRIBUTIONS, not laid-out
// widths.
//
// `flex-grow` resizes an item against the space available, and in a measurement
// that space is the 100000px probe — so a `width: 30px; flex-grow: 1` item ends
// the probe pass ~100000px wide. `intrinsic_width` hands that rect straight
// back, because an explicit width normally means "the box was laid out to it",
// and here it was laid out to something else entirely.
//
// Growing needs free space and an intrinsic measurement has none by definition,
// so the specified width IS the contribution. Predates the justify fix — the
// old max-over-children reported the same 100000 — but the sum inherited it, so
// it is fixed here rather than carried forward.
TEST(FlexLayoutTest, AGrowableItemDoesNotCarryTheProbeIntoTheMeasuredWidth) {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;

    auto body = DomFactory::create_element(arena, "body");
    auto host = DomFactory::create_element(arena, "div");
    host->set_attribute("id", "host");
    auto tag = DomFactory::create_element(arena, "div");
    tag->set_attribute("id", "tag");
    auto item = DomFactory::create_element(arena, "span");
    item->set_attribute("id", "item");
    tag->append_child(std::move(item));
    host->append_child(std::move(tag));
    body->append_child(std::move(host));

    const std::string css =
        "body, div, span { margin: 0; padding: 0; }"
        "#host { display: block; }"
        "#tag { display: inline-flex; }"
        "#item { display: inline-block; width: 30px; height: 10px; flex-grow: 1; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    render_root->layout(context, Rect{0, 0, 800, 600});

    auto* laid_out = find_by_id(render_root.get(), "tag");
    ASSERT_NE(laid_out, nullptr);
    EXPECT_FLOAT_EQ(laid_out->get_rect().width, 30.0f)
        << "the container measured " << laid_out->get_rect().width
        << "px around a 30px item; ~100000 is the probe arriving through flex-grow";
}

// An out-of-flow child is not a flex item, so it contributes nothing to the
// container's intrinsic width (CSS Flexbox §4: absolutely positioned children of
// a flex container do not participate in flex layout).
//
// The sum had to learn this explicitly. Before it, only a MAX was taken, and an
// out-of-flow child has not been laid out when the measurement runs — its rect
// is empty, so it contributed nothing by accident. The contribution override
// reads the DECLARED width instead of the rect, which resurrected it: a
// `position: absolute; width: 500px` badge added a full 500px to a
// shrink-to-fit flex row it was never part of.
//
// `fixed` as well as `absolute`, because `FlexBox` used to exclude only the
// latter and grew a fixed child as an item; both now ask one shared predicate,
// so the measurement cannot describe a set of items the layout does not have.
TEST(FlexLayoutTest, AnOutOfFlowChildDoesNotContributeToTheMeasuredWidth) {
    const auto measure = [](const char* position) {
        Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
        Hummingbird::Test::TestGraphicsContext context;

        auto body = DomFactory::create_element(arena, "body");
        auto host = DomFactory::create_element(arena, "div");
        host->set_attribute("id", "host");
        auto row = DomFactory::create_element(arena, "div");
        row->set_attribute("id", "row");
        auto real = DomFactory::create_element(arena, "span");
        real->set_attribute("id", "real");
        auto badge = DomFactory::create_element(arena, "span");
        badge->set_attribute("id", "badge");
        row->append_child(std::move(real));
        row->append_child(std::move(badge));
        host->append_child(std::move(row));
        body->append_child(std::move(host));

        const std::string css =
            std::string("body, div, span { margin: 0; padding: 0; }") + "#host { display: inline-block; }" +
            "#row { display: flex; }" + "#real { display: inline-block; width: 20px; height: 10px; }" +
            "#badge { display: inline-block; width: 500px; height: 10px; position: " + position + "; }";
        Parser parser(css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());

        TreeBuilder builder;
        auto render_root = builder.build(body.get());
        EXPECT_NE(render_root, nullptr);
        render_root->layout(context, Rect{0, 0, 800, 600});
        auto* laid_out = find_by_id(render_root.get(), "row");
        EXPECT_NE(laid_out, nullptr);
        return laid_out ? laid_out->get_rect().width : -1.0f;
    };

    EXPECT_FLOAT_EQ(measure("absolute"), 20.0f)
        << "an absolutely positioned 500px child was counted into the row's intrinsic width";
    EXPECT_FLOAT_EQ(measure("fixed"), 20.0f) << "a fixed 500px child was counted into the row's intrinsic width";
    // The control, so the fixture cannot pass by measuring nothing at all: the
    // same child IN FLOW must be counted, and counted as a sum.
    EXPECT_FLOAT_EQ(measure("static"), 520.0f)
        << "an in-flow 500px child beside a 20px one measured " << measure("static") << "px, not their sum";
}

// The LAYOUT half of the same rule, which the measurement above cannot see.
//
// Excluding out-of-flow children from the measurement makes the container
// measure right whether or not `FlexBox` also excludes them, so a fixture that
// only measures leaves the layout untested — the same way the row sum hid the
// position guard until a column case was written for it. What a fixed child
// being an item actually changes is the space left for everyone else: it takes
// a share of the free space and pushes its siblings along the line.
TEST(FlexLayoutTest, AFixedChildTakesNoSpaceFromItsFlexSiblings) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; }
        #a { flex: 1; height: 10px; }
        #b { position: fixed; width: 100px; height: 10px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    ASSERT_NE(a, nullptr);
    EXPECT_FLOAT_EQ(a->get_rect().width, 300.0f)
        << "the growable item got " << a->get_rect().width
        << "px of a 300px row; 200 means the fixed sibling was laid out as an item and took 100 of it";
    EXPECT_FLOAT_EQ(a->get_rect().x, 0.0f) << "the growable item was pushed along the line by an out-of-flow sibling";
}

// T-CSS-FLEX-FLOW-SHORTHAND-1.
//
// The engine could already stack a column and wrap a line — `flex-direction`
// and `flex-wrap` are both implemented and tested above. What it could not do
// was be ASKED through the shorthand: `flex-flow` was absent from the property
// registry, so the whole declaration was dropped and the container silently
// stayed a non-wrapping row.
//
// That is worse than an unimplemented feature: the capability exists and is
// unreachable through the spelling most authors use. Reported from seznam.cz,
// where a service grid meant to wrap to five-per-row rendered as one long row.
TEST(FlexLayoutTest, FlexFlowShorthandReachesTheLayout) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; flex-flow: column; width: 300px; }
        #a { height: 20px; }
        #b { height: 30px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    // Stacked, not side by side. Asserting on y rather than on the computed
    // style is the point: the longhand path already had coverage, and what was
    // broken was everything between the declaration and the box.
    EXPECT_FLOAT_EQ(a->get_rect().y, 0.0f);
    EXPECT_FLOAT_EQ(b->get_rect().y, 20.0f) << "flex-flow: column laid the items out in a row";
}

// The seznam shape: more items than fit, expected to wrap onto a second line.
TEST(FlexLayoutTest, FlexFlowRowWrapMovesOverflowingItemsToTheNextLine) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; flex-flow: row wrap; width: 100px; }
        #a { width: 60px; height: 10px; }
        #b { width: 60px; height: 10px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    EXPECT_FLOAT_EQ(a->get_rect().y, 0.0f);
    EXPECT_GT(b->get_rect().y, 0.0f) << "flex-flow: row wrap did not wrap; both items sat on one line";
    EXPECT_FLOAT_EQ(b->get_rect().x, a->get_rect().x) << "the wrapped item did not start a new line";
}

// --- automatic minimum size, gaps, and min-content ---------------------------

namespace {

// A row of links too wide for its container, which is what every crowded
// masthead is.
struct NavFixture {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Core::ArenaPtr<Element> body;
    std::unique_ptr<RenderObject> render_root;
    Hummingbird::Test::TestGraphicsContext context;

    void build(const std::string& extra_css, float viewport_width) {
        body = DomFactory::create_element(arena, "body");
        auto nav = DomFactory::create_element(arena, "nav");
        nav->set_attribute("id", "nav");
        const char* labels[] = {"International", "Planete", "Economie", "Culture"};
        int index = 0;
        for (const char* label : labels) {
            auto link = DomFactory::create_element(arena, "a");
            link->set_attribute("id", "l" + std::to_string(index++));
            link->append_child(DomFactory::create_text(arena, label));
            nav->append_child(std::move(link));
        }
        body->append_child(std::move(nav));

        const std::string css =
            "body, nav, a { margin: 0; padding: 0; } #nav { display: flex; } a { display: inline-block; }" + extra_css;
        Parser parser(css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());

        TreeBuilder builder;
        render_root = builder.build(body.get());
        ASSERT_NE(render_root, nullptr);
        render_root->layout(context, Rect{0, 0, viewport_width, 300});
    }

    float width_of(const std::string& id) {
        auto* node = find_by_id(render_root.get(), id);
        return node ? node->get_rect().width : -1.0f;
    }
};

}  // namespace

// T-LAYOUT-FLEX-AUTO-MIN-SIZE-1.
//
// CSS Flexbox 4.5: a flex item whose `overflow` is `visible` has an automatic
// minimum main size equal to its content-based minimum, so shrinking STOPS at
// the longest unbreakable word and the row overflows instead of crushing it.
//
// `FlexBox` had no floor at all. The basis clamp applied `min_main` only when
// `min-width` HAD a value, and `auto` is `nullopt`, so nothing was applied; the
// shrink loop then floored at a literal `0.0f`. lemonde.fr rendered its masthead
// as Interna/tional, Pla/nete, Eco/nomie, and its left rail one character per
// line. Measured before the fix: an `<a>` 44.4px wide holding a 104px word.
TEST(FlexLayoutTest, AShrinkingRowDoesNotSqueezeAnItemBelowItsLongestWord) {
    NavFixture fixture;
    // Far too narrow for four labels, so shrinking has to bite hard.
    fixture.build("", 120.0f);

    // "International" is the longest label; its item may not end up narrower
    // than the word it holds, whatever the container does.
    const float longest = fixture.width_of("l0");
    EXPECT_FLOAT_EQ(longest, 104.0f) << "the item holding 'International' shrank to " << longest
                                     << "px, narrower than the 104px word inside it, so the text breaks mid-word";
    // Each keeps its OWN word, rather than all of them collapsing to one width.
    EXPECT_FLOAT_EQ(fixture.width_of("l1"), 56.0f) << "'Planete' was squeezed below its own width";
}

// The two opt-outs the spec gives an author who WANTS a crushable item. Both
// must still shrink freely, or the fix has replaced one wrong answer with its
// opposite - which is how this family keeps regenerating.
TEST(FlexLayoutTest, TheAutomaticMinimumHasBothOfItsOptOuts) {
    NavFixture overflow_hidden;
    overflow_hidden.build("a { overflow: hidden; }", 120.0f);
    EXPECT_LT(overflow_hidden.width_of("l0"), 104.0f)
        << "`overflow: hidden` must switch the automatic minimum off, but the item held at "
        << overflow_hidden.width_of("l0") << "px";

    NavFixture explicit_zero;
    explicit_zero.build("a { min-width: 0; }", 120.0f);
    EXPECT_LT(explicit_zero.width_of("l0"), 104.0f)
        << "an explicit `min-width: 0` must win over the automatic minimum, but the item held at "
        << explicit_zero.width_of("l0") << "px";
}

// An authored `min-width` was honoured while SIZING an item and then ignored
// while squeezing it, because the shrink loop floored at a literal zero. Found
// while giving `auto` its own floor: the explicit case runs through the same
// line and was equally unprotected.
TEST(FlexLayoutTest, AnAuthoredMinWidthSurvivesShrinking) {
    NavFixture fixture;
    fixture.build("a { min-width: 90px; }", 120.0f);
    EXPECT_FLOAT_EQ(fixture.width_of("l1"), 90.0f)
        << "an item with `min-width: 90px` shrank to " << fixture.width_of("l1") << "px";
}

// T-LAYOUT-FLEX-GAP-1: `gap` reached `ComputedStyle` and `GridBox` used it, but
// `FlexBox` never read either field - so every gapped flex row on the web drew
// tighter than its author asked, silently, with no warning to say so.
TEST(FlexLayoutTest, ColumnGapSeparatesItemsAlongARow) {
    FlexFixture without;
    without.build(R"(
        #c { display: flex; width: 300px; }
        #a { width: 50px; height: 10px; }
        #b { width: 50px; height: 10px; }
    )");
    FlexFixture with;
    with.build(R"(
        #c { display: flex; width: 300px; gap: 20px; }
        #a { width: 50px; height: 10px; }
        #b { width: 50px; height: 10px; }
    )");

    auto* plain = find_by_id(without.render_root.get(), "b");
    auto* gapped = find_by_id(with.render_root.get(), "b");
    ASSERT_NE(plain, nullptr);
    ASSERT_NE(gapped, nullptr);
    EXPECT_FLOAT_EQ(plain->get_rect().x, 50.0f);
    EXPECT_FLOAT_EQ(gapped->get_rect().x, 70.0f)
        << "a 20px gap left the second item at " << gapped->get_rect().x << "px instead of 70";
}

// Gaps are space that is already spent, so `justify-content` may not hand it out
// a second time. Distributing it twice is the ordinary way a gap implementation
// goes wrong, and it looks correct until the container has room to spare.
TEST(FlexLayoutTest, JustifyContentDoesNotRedistributeTheGap) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; gap: 20px; justify-content: flex-end; }
        #a { width: 50px; height: 10px; }
        #b { width: 50px; height: 10px; }
    )");
    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    // 300 - (50 + 20 + 50) = 180 of free space, all of it ahead of the items.
    EXPECT_FLOAT_EQ(a->get_rect().x, 180.0f);
    EXPECT_FLOAT_EQ(b->get_rect().x, 250.0f);
}

// A row gap separates the LINES of a wrapping container, and the container's own
// height has to include it or the last line hangs outside its parent.
TEST(FlexLayoutTest, RowGapSeparatesWrappedLines) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; flex-wrap: wrap; width: 100px; row-gap: 30px; }
        #a { width: 60px; height: 10px; }
        #b { width: 60px; height: 10px; }
    )");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    auto* c = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);
    EXPECT_FLOAT_EQ(b->get_rect().y, 40.0f) << "the wrapped line ignored the 30px row gap";
    EXPECT_FLOAT_EQ(c->get_rect().height, 50.0f) << "the container's height left the row gap out";
}

// A gap also makes items wrap SOONER, because it is part of what an item costs
// to add to a line that is already occupied.
TEST(FlexLayoutTest, AGapMakesAWrappingRowBreakEarlier) {
    FlexFixture snug;
    snug.build(R"(
        #c { display: flex; flex-wrap: wrap; width: 100px; }
        #a { width: 50px; height: 10px; }
        #b { width: 50px; height: 10px; }
    )");
    FlexFixture gapped;
    // `column-gap`, not `gap`: the shorthand sets the cross-axis gutter too, and
    // this is about the MAIN axis deciding where the line breaks.
    gapped.build(R"(
        #c { display: flex; flex-wrap: wrap; width: 100px; column-gap: 20px; }
        #a { width: 50px; height: 10px; }
        #b { width: 50px; height: 10px; }
    )");

    auto* snug_b = find_by_id(snug.render_root.get(), "b");
    auto* gapped_b = find_by_id(gapped.render_root.get(), "b");
    ASSERT_NE(snug_b, nullptr);
    ASSERT_NE(gapped_b, nullptr);
    EXPECT_FLOAT_EQ(snug_b->get_rect().y, 0.0f) << "two 50px items fit exactly in 100px and must share a line";
    EXPECT_FLOAT_EQ(gapped_b->get_rect().y, 10.0f)
        << "50 + 20 + 50 does not fit in 100px, so the second item must wrap";
}

// T-LAYOUT-FLEX-MIN-CONTENT-SUM-1: a NOWRAP row cannot stack its items, so the
// narrowest it can be is the sum of the narrowest they can be - the same
// argument that makes its max-content size a sum. A table cell holding such a
// row is what reads this: automatic table layout asks every cell for a
// min-content width, and was told the widest item instead of the sum.
TEST(FlexLayoutTest, ANowrapRowsMinContentWidthIsTheSumOfItsItems) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 300px; }
        #a { width: 40px; height: 10px; }
        #b { width: 70px; height: 10px; }
    )");
    auto* container = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(container, nullptr);
    EXPECT_FLOAT_EQ(Metrics::probe_min_content(fixture.context, *container), 110.0f)
        << "a nowrap row of 40px and 70px items reported a min-content width of "
        << Metrics::probe_min_content(fixture.context, *container)
        << "px; 70 would be the widest item rather than the sum";
}

// And the boundary, which is why the change had to branch on wrapping rather
// than apply everywhere: let the row WRAP and the argument fails outright,
// because items may fold onto later lines. Then the narrowest it can be really
// is its widest single item.
TEST(FlexLayoutTest, AWrappingRowsMinContentWidthIsItsWidestItem) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; flex-wrap: wrap; width: 300px; }
        #a { width: 40px; height: 10px; }
        #b { width: 70px; height: 10px; }
    )");
    auto* container = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(container, nullptr);
    EXPECT_FLOAT_EQ(Metrics::probe_min_content(fixture.context, *container), 70.0f)
        << "a wrapping row reported " << Metrics::probe_min_content(fixture.context, *container)
        << "px; it can put each item on its own line, so its minimum is the widest item";
}

// CSS Flexbox 9.7: shrinking freezes each item that hits its floor and
// redistributes what is left over the rest.
//
// Distributing once and clamping independently does not add up. Two 100px items
// in a 150px container, the first with `min-width: 100px`: one pass gives each
// 75, the first clamps back to 100, and the line is 175px wide inside a 150px
// box. The 50px the first item refused to give has to come out of the second.
TEST(FlexLayoutTest, ShrinkingRedistributesWhatAClampedItemRefusedToGive) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 150px; }
        #a { width: 100px; height: 10px; min-width: 100px; }
        #b { width: 100px; height: 10px; }
    )");

    auto* a = find_by_id(fixture.render_root.get(), "a");
    auto* b = find_by_id(fixture.render_root.get(), "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_FLOAT_EQ(a->get_rect().width, 100.0f) << "the floored item did not keep its minimum";
    EXPECT_FLOAT_EQ(b->get_rect().width, 50.0f)
        << "the unfloored item is " << b->get_rect().width << "px; 75 means the shrink its neighbour refused was "
        << "never redistributed, and the two items overflow their own container";
    EXPECT_FLOAT_EQ(a->get_rect().width + b->get_rect().width, 150.0f) << "the line does not add up to its container";

    const Rect first_a = a->get_rect();
    const Rect first_b = b->get_rect();
    fixture.render_root->layout(fixture.context, Rect{0, 0, 800, 600});
    for (const auto& [box, first] : {std::pair{a, first_a}, std::pair{b, first_b}}) {
        EXPECT_FLOAT_EQ(box->get_rect().x, first.x);
        EXPECT_FLOAT_EQ(box->get_rect().y, first.y);
        EXPECT_FLOAT_EQ(box->get_rect().width, first.width);
        EXPECT_FLOAT_EQ(box->get_rect().height, first.height);
    }
}

// A direct probe is a complete pass, including the cache writes AFTER layout.
// Previously those writes outlived layout's scope and retained raw pointers to
// destroyed trees. An allocator reusing a 70px row's address could then floor
// the shrinking item above at 70px. Check the lifetime boundary directly so the
// regression needs neither heap-address reuse nor a lucky test order.
TEST(FlexLayoutTest, StandaloneMinimumProbesDoNotShareCachedResults) {
    FlexFixture fixture;
    fixture.build("#c { display: flex; flex-wrap: wrap; width: 300px; } #a { width: 40px; } #b { width: 70px; }");
    auto* box = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(box, nullptr);
    for (int pass = 0; pass < 2; ++pass) {
        bool laid_out = false;
        EXPECT_FLOAT_EQ(Metrics::probe_min_content(fixture.context, *box, &laid_out), 70.0f);
        EXPECT_TRUE(laid_out) << "a standalone probe reused a previous pass's result";
    }
    Parser parser(
        "body, div { margin: 0; padding: 0; } #c { display: flex; flex-wrap: wrap; width: 300px; } "
        "#a { width: 40px; } #b { width: 90px; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, fixture.body.get());
    EXPECT_FLOAT_EQ(Metrics::probe_min_content(fixture.context, *box), 90.0f);
}

TEST(FlexLayoutTest, StandaloneMaximumProbeDoesNotLeaveCachedGeometry) {
    FlexFixture fixture;
    fixture.build("#c { display: flex; width: 300px; } #a { width: 40px; } #b { width: 70px; }");
    auto* box = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(box, nullptr);
    EXPECT_FLOAT_EQ(Metrics::probe_max_content(fixture.context, *box).width, 300.0f);
    EXPECT_FALSE(Metrics::has_probe_geometry(*box));
    Parser parser(
        "body, div { margin: 0; padding: 0; } #c { display: flex; width: 400px; } "
        "#a { width: 40px; } #b { width: 70px; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, fixture.body.get());
    EXPECT_FLOAT_EQ(Metrics::probe_max_content(fixture.context, *box).width, 400.0f);
}

TEST(FlexLayoutTest, ProbesWithinOnePassStillShareCachedResults) {
    FlexFixture fixture;
    fixture.build("#c { display: flex; flex-wrap: wrap; width: 300px; } #a { width: 40px; } #b { width: 70px; }");
    auto* box = find_by_id(fixture.render_root.get(), "c");
    ASSERT_NE(box, nullptr);
    {
        Metrics::ProbePassScope pass;
        bool laid_out = false;
        EXPECT_FLOAT_EQ(Metrics::probe_min_content(fixture.context, *box, &laid_out), 70.0f);
        EXPECT_TRUE(laid_out);
        EXPECT_FLOAT_EQ(Metrics::probe_min_content(fixture.context, *box, &laid_out), 70.0f);
        EXPECT_FALSE(laid_out);
        EXPECT_FLOAT_EQ(Metrics::probe_max_content(fixture.context, *box).width, 300.0f);
        const auto calls = RenderObject::layout_call_count();
        EXPECT_FLOAT_EQ(Metrics::probe_max_content(fixture.context, *box).width, 300.0f);
        EXPECT_EQ(RenderObject::layout_call_count(), calls);
        EXPECT_TRUE(Metrics::has_probe_geometry(*box));
    }
    EXPECT_FALSE(Metrics::has_probe_geometry(*box));
}

// The automatic minimum floors the HYPOTHETICAL main size, not merely how far
// shrinking may go, and the cap on it is the item's authored `width` -- NOT its
// flex base size.
//
// Capping by the base made `flex-basis: 20px` its own minimum, so a basis
// silently overrode the rule meant to constrain it and the text broke mid-word
// again for any item that had one. There is room to spare here on purpose: an
// item is floored at its content whether or not anything is shrinking.
TEST(FlexLayoutTest, AFlexBasisSmallerThanTheContentDoesNotBecomeTheMinimum) {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;

    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "c");
    auto item = DomFactory::create_element(arena, "div");
    item->set_attribute("id", "item");
    item->append_child(DomFactory::create_text(arena, "International"));
    container->append_child(std::move(item));
    body->append_child(std::move(container));

    const std::string css =
        "body, div { margin: 0; padding: 0; }"
        "#c { display: flex; width: 400px; }"
        "#item { flex-basis: 20px; flex-grow: 0; height: 10px; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    render_root->layout(context, Rect{0, 0, 400, 300});

    auto* laid_out = find_by_id(render_root.get(), "item");
    ASSERT_NE(laid_out, nullptr);
    EXPECT_FLOAT_EQ(laid_out->get_rect().width, 104.0f)
        << "the item is " << laid_out->get_rect().width
        << "px; 20 means its flex-basis was taken as its minimum, and the 104px word inside it overflows";
}

// An authored `width` IS a statement about the box, so it still caps the
// minimum: an empty `width: 200px` item has no content and may be squeezed to
// nothing. The pair matters -- without this, "do not cap by the basis" turns
// into "never cap", and every explicit width becomes an immovable floor.
TEST(FlexLayoutTest, AnAuthoredWidthStillCapsTheAutomaticMinimum) {
    FlexFixture fixture;
    fixture.build(R"(
        #c { display: flex; width: 100px; }
        #a { width: 200px; height: 10px; }
        #b { width: 200px; height: 10px; }
    )");
    auto* a = find_by_id(fixture.render_root.get(), "a");
    ASSERT_NE(a, nullptr);
    EXPECT_FLOAT_EQ(a->get_rect().width, 50.0f) << "an empty 200px item would not shrink past " << a->get_rect().width
                                                << "px; it has no content, so nothing should stop it";
}

// A LEAF flex item -- text placed straight into the container, with no element
// around it -- gets the same floor as a wrapped one.
//
// `probe_min_content` decomposes a box into its children, and a box with no
// children decomposed into its insets: zero. So a bare text run and a replaced
// element both reported that they could be squeezed to nothing, which is exactly
// what the automatic minimum exists to prevent. Every fixture written for it
// wrapped its text in an element and missed the case entirely.
TEST(FlexLayoutTest, ALeafTextItemIsFlooredAtItsOwnWord) {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;

    auto body = DomFactory::create_element(arena, "body");
    auto container = DomFactory::create_element(arena, "div");
    container->set_attribute("id", "c");
    // No wrapper: the text is a direct child of the flex container.
    container->append_child(DomFactory::create_text(arena, "International"));
    auto filler = DomFactory::create_element(arena, "div");
    filler->set_attribute("id", "filler");
    container->append_child(std::move(filler));
    body->append_child(std::move(container));

    const std::string css =
        "body, div { margin: 0; padding: 0; }"
        "#c { display: flex; width: 60px; }"
        "#filler { width: 200px; height: 10px; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    render_root->layout(context, Rect{0, 0, 400, 300});

    auto* container_box = find_by_id(render_root.get(), "c");
    ASSERT_NE(container_box, nullptr);
    ASSERT_FALSE(container_box->get_children().empty());
    const float text_width = container_box->get_children().front()->get_rect().width;
    EXPECT_FLOAT_EQ(text_width, 104.0f) << "the bare text item is " << text_width
                                        << "px wide around a 104px word; a leaf reported no minimum at all";
}

// T-LAYOUT-FLEX-BLOCKIFY-ITEMS-1: a flex item is blockified, so `display:
// inline` on one computes to `block` (CSS Display 2.7).
//
// The engine did not blockify anywhere, so an `<a>` item stayed inline-level and
// went down the inline path. The difference hides while an item is wide enough
// for its text and appears the moment one is not: an item crushed narrower than
// its own word grew extra lines that the same item declared `block` did not.
// Found by the demo card added for the automatic minimum, whose two rows came
// out 22px and 54px tall for reasons that had nothing to do with what it was
// demonstrating.
//
// Asserted as EQUALITY between the three displays rather than against a number:
// blockification is precisely the claim that they are the same box.
TEST(FlexLayoutTest, AnInlineFlexItemIsBlockifiedLikeItsBlockTwin) {
    const auto measure = [](const char* item_display) {
        Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
        Hummingbird::Test::TestGraphicsContext context;

        auto body = DomFactory::create_element(arena, "body");
        auto container = DomFactory::create_element(arena, "div");
        container->set_attribute("id", "c");
        auto item = DomFactory::create_element(arena, "a");
        item->set_attribute("id", "item");
        item->append_child(DomFactory::create_text(arena, "International"));
        container->append_child(std::move(item));
        // A second item so the first is forced narrower than its own word.
        auto filler = DomFactory::create_element(arena, "div");
        filler->set_attribute("id", "filler");
        container->append_child(std::move(filler));
        body->append_child(std::move(container));

        const std::string css = std::string("body, div, a { margin: 0; padding: 0; }") +
                                "#c { display: flex; width: 120px; }" + "#filler { width: 200px; height: 10px; }" +
                                "#item { overflow: hidden; display: " + item_display + "; }";
        Parser parser(css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());

        TreeBuilder builder;
        auto render_root = builder.build(body.get());
        EXPECT_NE(render_root, nullptr);
        render_root->layout(context, Rect{0, 0, 400, 300});
        auto* laid_out = find_by_id(render_root.get(), "item");
        EXPECT_NE(laid_out, nullptr);
        return laid_out ? laid_out->get_rect().height : -1.0f;
    };

    const float as_block = measure("block");
    EXPECT_FLOAT_EQ(measure("inline"), as_block)
        << "a `display: inline` flex item laid out " << measure("inline") << "px tall against the block twin's "
        << as_block << "px; it was not blockified, so it went down the inline path";
    EXPECT_FLOAT_EQ(measure("inline-block"), as_block)
        << "a `display: inline-block` flex item laid out " << measure("inline-block") << "px tall against " << as_block
        << "px";
}

// CSS Flexbox 4.5 defines the specified size suggestion by DEFINITENESS, not by
// spelling. `width: 10%` of a definite 400px container is a definite 40px and
// caps a 104px word exactly as `width: 40px` does.
//
// Testing `!has_percent` instead let the two disagree: the percentage item
// floored at 104 where its pixel twin floored at 40, for the same used width.
// Asserted as EQUALITY between the two spellings, because that is the claim.
TEST(FlexLayoutTest, ADefinitePercentageWidthCapsTheAutomaticMinimum) {
    const auto measure = [](const char* item_width) {
        Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
        Hummingbird::Test::TestGraphicsContext context;

        auto body = DomFactory::create_element(arena, "body");
        auto container = DomFactory::create_element(arena, "div");
        container->set_attribute("id", "c");
        auto item = DomFactory::create_element(arena, "div");
        item->set_attribute("id", "item");
        item->append_child(DomFactory::create_text(arena, "International"));
        auto filler = DomFactory::create_element(arena, "div");
        filler->set_attribute("id", "filler");
        container->append_child(std::move(item));
        container->append_child(std::move(filler));
        body->append_child(std::move(container));

        const std::string css = std::string("body, div { margin: 0; padding: 0; }") +
                                "#c { display: flex; width: 400px; }" + "#filler { width: 600px; }" +
                                "#item { width: " + item_width + "; }";
        Parser parser(css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());

        TreeBuilder builder;
        auto render_root = builder.build(body.get());
        EXPECT_NE(render_root, nullptr);
        render_root->layout(context, Rect{0, 0, 800, 600});
        auto* laid_out = find_by_id(render_root.get(), "item");
        EXPECT_NE(laid_out, nullptr);
        return laid_out ? laid_out->get_rect().width : -1.0f;
    };

    // 10% of the 400px container is 40px, so both spellings are the same box.
    EXPECT_FLOAT_EQ(measure("10%"), measure("40px"))
        << "`width: 10%` floored at " << measure("10%") << "px and `width: 40px` at " << measure("40px")
        << "px; the percentage was not recognised as a definite specified size";
    // And the cap is real rather than both being uncapped at the 104px word.
    EXPECT_FLOAT_EQ(measure("40px"), 40.0f);
}
