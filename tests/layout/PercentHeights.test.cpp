// Percentage HEIGHTS (story 10.4.2 -- T-CSS-PERCENT-HEIGHT-PROPAGATE-1).
//
// A percentage width resolves because the containing block's width is always
// known at layout time -- it is the space the box is being laid out into. A
// percentage HEIGHT is the missing half: the containing block's height is only
// known when the author stated it, and until this story nothing carried it down.
// `FlowLayout::layout_block_child` handed every block child a bounds height of
// zero, so `height: 50%` inside `height: 200px` had nothing to resolve against
// and fell through to auto.
//
// For a REPLACED element that is not a small error. `auto` means "derive the
// height from the used width through the intrinsic ratio", so a 44x100 icon
// asked to be `width:100%; height:100%` inside a 44x44 box came out 44x100 --
// the reported symptom this story was filed from.
//
// The rule that has to survive every fixture here: a percentage height resolves
// ONLY against a definite height, and a height derived from content is not
// definite (CSS 2.1 10.5). Resolving it anyway is how a box ends up thousands of
// pixels tall or thousands of pixels off-screen -- the same failure
// T-LAYOUT-WIKIPEDIA-CONTAINER-1 produced from the offset direction.

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "html/HtmlParser.h"
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/PositioningUtils.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Css;

namespace {

RenderObject* find_by_id(RenderObject* node, std::string_view id) {
    if (!node) return nullptr;
    if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
        if (const auto* attr = element->find_attribute("id")) {
            if (*attr == id) return node;
        }
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = find_by_id(child.get(), id)) return found;
    }
    return nullptr;
}

class PercentHeightTest : public ::testing::Test {
protected:
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, 800, 600};

    void build(std::string_view html, const std::string& css) {
        Hummingbird::Html::Parser parser(arena, html);
        dom = std::move(parser.parse().dom);
        Parser styles("html, body, div, p, table, tr, td { margin:0; padding:0; } " + css);
        auto sheet = styles.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());
        TreeBuilder builder;
        root = builder.build(dom.get());
        // The viewport is the initial containing block and is definite on BOTH
        // axes, which is exactly how `DocumentRenderer::relayout` states it. The
        // harness has to match: a percentage height resolves only against a
        // basis someone supplied, and the root is the one box with no parent to
        // supply it.
        root->layout(context, {viewport, SizeConstraint::Definite, viewport.width, viewport.height});
        Positioning::apply_positioning(*root, context, viewport);
    }

    Rect rect(std::string_view id) {
        auto* found = find_by_id(root.get(), id);
        EXPECT_NE(found, nullptr) << id;
        return found ? found->get_rect() : Rect{};
    }
};

}  // namespace

// The story's first acceptance case, and the smallest statement of the whole
// change: the parent states a height, so the child's percentage has something
// to resolve against.
TEST_F(PercentHeightTest, APercentageHeightResolvesAgainstADefiniteParent) {
    build("<div id='outer'><div id='inner'></div></div>", "#outer { height:200px; } #inner { height:50%; }");
    EXPECT_FLOAT_EQ(rect("inner").height, 100.0f)
        << "the child is " << rect("inner").height << "px; 0 means the parent's height never reached it";
}

// Definiteness is a property of the CHAIN, not of one box. A percentage height
// that resolved is itself definite, so it can be resolved against in turn --
// which is what makes the ubiquitous `html, body, #app { height: 100% }` ladder
// work at all.
TEST_F(PercentHeightTest, DefinitenessPropagatesThroughAChainOfPercentageHeights) {
    build("<div id='outer'><div id='mid'><div id='inner'></div></div></div>",
          "#outer { height:200px; } #mid { height:50%; } #inner { height:50%; }");
    ASSERT_FLOAT_EQ(rect("mid").height, 100.0f) << "the middle box must resolve first";
    EXPECT_FLOAT_EQ(rect("inner").height, 50.0f)
        << "the innermost box is " << rect("inner").height
        << "px; 0 means a resolved percentage height was not itself treated as definite";
}

// The other half of the rule, and the one that keeps this from becoming the
// Wikipedia bug: a height that came from CONTENT is not definite, so a
// percentage against it does not resolve at all. It falls back to auto -- the
// child's own content height -- rather than to some fraction of a number that
// only exists because of what is inside it.
TEST_F(PercentHeightTest, APercentageHeightAgainstAnAutoHeightParentStaysIndefinite) {
    build("<div id='outer'><div id='inner'><div id='content'></div></div></div>",
          "#outer { } #inner { height:50%; } #content { height:30px; }");
    EXPECT_FLOAT_EQ(rect("inner").height, 30.0f)
        << "the child is " << rect("inner").height
        << "px; anything derived from the parent means a content height was treated as definite";
}

// A percentage height resolves against the containing block's CONTENT box, so
// `box-sizing: border-box` on the parent changes the answer: the stated 200px
// is the border box, and 40px of it is padding.
TEST_F(PercentHeightTest, APercentageHeightResolvesAgainstTheParentsContentHeight) {
    build("<div id='outer'><div id='inner'></div></div>",
          "#outer { height:200px; padding:20px; box-sizing:border-box; } #inner { height:50%; }");
    EXPECT_FLOAT_EQ(rect("inner").height, 80.0f)
        << "the child is " << rect("inner").height << "px; 100 means the padding was left in the basis";
}

// The reported symptom, verbatim in shape: a 44x44 icon slot holding an image
// whose intrinsic ratio is nothing like square.
//
// `height: 100%` degrading to auto is invisible on a box -- auto is the content
// height and there is no content -- but on a REPLACED element auto means "take
// the height from the used width through the intrinsic ratio". So the icon came
// out 44x100 and pushed everything after it down by 56px.
TEST_F(PercentHeightTest, AReplacedElementFillsItsBoxRatherThanFallingBackToItsRatio) {
    build("<div id='slot'><img id='icon' width='44' height='100'></div>",
          "#slot { width:44px; height:44px; } #icon { display:block; width:100%; height:100%; }");
    EXPECT_FLOAT_EQ(rect("icon").width, 44.0f) << "the width was already resolving";
    EXPECT_FLOAT_EQ(rect("icon").height, 44.0f)
        << "the icon is " << rect("icon").height
        << "px tall; 100 is the intrinsic ratio deciding, which is what `height:100%` was supposed to prevent";
}

// `min-height` and `max-height` take percentages too, and against the same
// basis. `max-height` is the one that shows the defect, because it is the only
// one of the three that clamps DOWN: an unresolved `min-height` leaves the box
// at its content height, which is often the right answer by accident.
TEST_F(PercentHeightTest, PercentageMinAndMaxHeightsResolveAgainstTheSameBasis) {
    build("<div id='outer'><div id='inner'><div id='content'></div></div></div>",
          "#outer { height:200px; } #inner { max-height:25%; } #content { height:120px; }");
    EXPECT_FLOAT_EQ(rect("inner").height, 50.0f)
        << "the box is " << rect("inner").height << "px; 120 means the percentage maximum never resolved";

    build("<div id='outer'><div id='inner'><div id='content'></div></div></div>",
          "#outer { height:200px; } #inner { min-height:75%; } #content { height:20px; }");
    EXPECT_FLOAT_EQ(rect("inner").height, 150.0f)
        << "the box is " << rect("inner").height << "px; 20 means the percentage minimum never resolved";
}

// A table cell is stretched to its row's height AFTER its children were laid
// out, which makes any percentage height inside it stale by construction. The
// row is 80px tall because of the first cell; the second cell's `height: 100%`
// child has to end up 80px, not 0 and not 20.
TEST_F(PercentHeightTest, APercentageHeightInsideATableCellSeesTheStretchedRowHeight) {
    build("<table><tr><td id='tall'><div id='spacer'></div></td><td id='short'><div id='fill'></div></td></tr></table>",
          "#spacer { height:80px; } #fill { height:100%; background:red; }");
    ASSERT_FLOAT_EQ(rect("short").height, 80.0f) << "the short cell must already stretch to the row";
    EXPECT_FLOAT_EQ(rect("fill").height, 80.0f)
        << "the child is " << rect("fill").height
        << "px; 0 means the cell's height was decided after its children were laid out and never handed back";
}

// A box stretched between opposing insets has a definite height even though it
// never states one -- the insets supplied it. `PositioningUtils` deliberately
// re-entered layout for the WIDTH only, on the reasoning that a height does not
// feed back into flow; a percentage height inside it is exactly the feedback
// that makes that no longer true.
TEST_F(PercentHeightTest, APercentageHeightInsideAnInsetStretchedBoxResolves) {
    build("<div id='frame'><div id='panel'><div id='fill'></div></div></div>",
          "#frame { position:relative; height:300px; } "
          "#panel { position:absolute; top:50px; bottom:50px; left:0; width:100px; } "
          "#fill { height:50%; }");
    ASSERT_FLOAT_EQ(rect("panel").height, 200.0f) << "300 less the two 50px insets";
    EXPECT_FLOAT_EQ(rect("fill").height, 100.0f)
        << "the child is " << rect("fill").height
        << "px; 0 means the height the insets supplied never reached the child";
}

// A grid item's containing block is its grid AREA, so a percentage height
// resolves against the ROW it occupies -- not against the grid. The grid states
// a height of its own so the two numbers differ and one of them cannot stand in
// for the other: half of the 60px first row is 30, half of the container is 100.
TEST_F(PercentHeightTest, AGridItemsPercentageHeightResolvesAgainstItsRowNotTheContainer) {
    build("<div id='grid'><div id='a'></div><div id='b'></div></div>",
          "#grid { display:grid; grid-template-rows:60px 140px; height:200px; width:200px; } #a { height:50%; }");
    EXPECT_FLOAT_EQ(rect("a").height, 30.0f)
        << "the item is " << rect("a").height << "px; 100 is half the container rather than half its own row";
}

// A percentage ROW TRACK needs a definite grid height, which the grid had no way
// to know before this story and fell back to content sizing for. Percentage
// COLUMNS have always resolved against the container's width; this is the
// missing axis.
TEST_F(PercentHeightTest, APercentageRowTrackResolvesAgainstADefiniteGridHeight) {
    build("<div id='grid'><div id='a'></div><div id='b'></div></div>",
          "#grid { display:grid; grid-template-rows:25% 75%; height:400px; width:200px; }");
    EXPECT_FLOAT_EQ(rect("a").height, 100.0f) << "the first row is " << rect("a").height << "px; 25% of 400";
    EXPECT_FLOAT_EQ(rect("b").y, 100.0f) << "the second row starts after the first";
    EXPECT_FLOAT_EQ(rect("b").height, 300.0f) << "75% of 400";
}

// `align-self: stretch` is the grid's own stale-height site: the item is grown
// to its row AFTER its children were laid out. The row is 80px because of the
// first item, so the second item's `height: 100%` child has to be 80 as well.
TEST_F(PercentHeightTest, APercentageHeightInsideAStretchedGridItemResolves) {
    build(
        "<div id='grid'><div id='tall'><div id='spacer'></div></div><div id='short'><div id='fill'></div></div></div>",
        "#grid { display:grid; grid-template-columns:100px 100px; width:200px; } "
        "#spacer { height:80px; } #fill { height:100%; }");
    ASSERT_FLOAT_EQ(rect("short").height, 80.0f) << "the short item must already stretch to the row";
    EXPECT_FLOAT_EQ(rect("fill").height, 80.0f)
        << "the child is " << rect("fill").height << "px; 0 means the stretch never reached what was inside it";
}

// A flex item's containing block is the flex container's CONTENT box, so a
// percentage height on the item resolves against the container's definite
// height less its padding.
TEST_F(PercentHeightTest, AFlexItemsPercentageHeightResolvesAgainstTheContainersContentBox) {
    build("<div id='flex'><div id='item'></div></div>",
          "#flex { display:flex; height:200px; padding:25px 0; width:200px; } #item { height:50%; width:50px; }");
    EXPECT_FLOAT_EQ(rect("item").height, 100.0f)
        << "the item is " << rect("item").height << "px; 125 would mean the container's padding stayed in the basis";
}

// `align-items: stretch` is the default, so this is the shape most real pages
// are made of -- and flex's own stale-height site. The line is 80px because of
// the first item, the second item is grown to match AFTER its children were laid
// out, and the child asking for `height: 100%` came out zero.
TEST_F(PercentHeightTest, APercentageHeightInsideAStretchedFlexItemResolves) {
    build(
        "<div id='flex'><div id='tall'><div id='spacer'></div></div><div id='short'><div id='fill'></div></div></div>",
        "#flex { display:flex; width:200px; } #spacer { height:80px; } #fill { height:100%; }");
    ASSERT_FLOAT_EQ(rect("short").height, 80.0f) << "the short item must already stretch to the line";
    EXPECT_FLOAT_EQ(rect("fill").height, 80.0f)
        << "the child is " << rect("fill").height << "px; 0 means the stretch never reached what was inside it";
}

// The same mechanism from the other direction: a single line stretches to fill
// the container's definite height, so the item is 200px even though nothing in
// it is, and a percentage height inside it resolves against that.
TEST_F(PercentHeightTest, AStretchedFlexItemCarriesItsHeightToItsChildren) {
    build("<div id='flex'><div id='item'><div id='fill'></div></div></div>",
          "#flex { display:flex; height:200px; width:200px; } #item { width:50px; } #fill { height:50%; }");
    ASSERT_FLOAT_EQ(rect("item").height, 200.0f) << "the item stretches to the container's definite height";
    EXPECT_FLOAT_EQ(rect("fill").height, 100.0f)
        << "the child is " << rect("fill").height << "px; half of 200 is the whole point of the stretch being definite";
}

// The ladder every layout on the web is built on, from its FIRST rung.
//
// Every fixture above starts beneath an explicit `height: 200px`, which is the
// easy half: someone stated a number in pixels. Here nothing is stated in
// pixels at all -- each rung is a percentage of the one above it, so if the
// first does not resolve none of them do. `<html>`'s containing block is the
// viewport (CSS 2.1 10.1), and the box that has to say so is the document
// container the parser wraps it in: a synthetic `<root>` element that carries a
// computed style like any other element but is NOT a CSS box -- it stands in for
// the initial containing block, states no height, and establishes no containing
// block of its own. It answered "indefinite" rather than passing the viewport
// on, and the whole ladder came out ZERO -- a blank page, not a mis-sized one,
// and no fixture rooted under a pixel height could see it.
TEST_F(PercentHeightTest, TheFullHeightLadderResolvesFromTheViewportDown) {
    build("<div id='app'><div id='inner'></div></div>", "html, body, #app { height:100%; } #inner { height:50%; }");
    EXPECT_FLOAT_EQ(rect("app").height, 600.0f)
        << "#app is " << rect("app").height << "px; 0 means the chain never started at the root";
    EXPECT_FLOAT_EQ(rect("inner").height, 300.0f) << "half the viewport, four percentages deep";
}

// A percentage ROW TRACK is a vertical size this box cannot resolve without a
// definite height -- but it is not a `LengthValue` on the box, so it was missing
// from the predicate that decides whether a stretched subtree is worth laying
// out again. The grid states no height; the flex line makes it 200px tall after
// its tracks were already sized against nothing.
TEST_F(PercentHeightTest, PercentageRowTracksAreResizedWhenTheGridIsStretchedToAHeight) {
    build("<div id='flex'><div id='tall'></div><div id='grid'><div id='a'></div><div id='b'></div></div></div>",
          "#flex { display:flex; width:400px; } #tall { height:200px; width:100px; } "
          "#grid { display:grid; grid-template-rows:25% 75%; width:100px; }");
    ASSERT_FLOAT_EQ(rect("grid").height, 200.0f) << "the grid must already stretch to its neighbour";
    EXPECT_FLOAT_EQ(rect("a").height, 50.0f)
        << "the first row is " << rect("a").height
        << "px; 0 means the tracks kept the content-sized geometry they had before the grid had a height";
    EXPECT_FLOAT_EQ(rect("b").height, 150.0f) << "75% of the 200px the stretch supplied";
}

// Zero is a DEFINITE height, and a percentage of it is nothing.
//
// This is the distinction the optional exists for, and the reason the basis is
// not a float: every consumer used to read `bounds.height` and treat `<= 0` as
// "indefinite", which conflates a container that really is 0px tall with one
// that never stated a height at all. The two answers differ by the whole content
// height, and only a fixture can stop a future `> 0` guard from quietly putting
// the sentinel back.
TEST_F(PercentHeightTest, AZeroHeightContainingBlockIsDefiniteAndGivesZero) {
    build("<div id='outer'><div id='inner'><div id='content'></div></div></div>",
          "#outer { height:0px; } #inner { height:50%; } #content { height:30px; }");
    EXPECT_FLOAT_EQ(rect("inner").height, 0.0f)
        << "the child is " << rect("inner").height
        << "px; 30 is its own content height, which is what an INDEFINITE basis would have given -- a real zero is a "
           "containing block like any other";
}

// A percentage `flex-basis` is the third size that does not look like one, and
// the second to be missed: its axis belongs to the PARENT, so in a column
// container it is a fraction of the container's HEIGHT. The column states no
// height of its own; the outer row makes it 200px after its items were already
// sized against nothing, and without the retry they stay at their content size.
TEST_F(PercentHeightTest, PercentageFlexBasesAreResizedWhenTheColumnIsStretchedToAHeight) {
    build("<div id='row'><div id='tall'></div><div id='col'><div id='a'></div><div id='b'></div></div></div>",
          "#row { display:flex; width:400px; } #tall { height:200px; width:100px; } "
          "#col { display:flex; flex-direction:column; width:100px; } #a, #b { flex-basis:50%; }");
    ASSERT_FLOAT_EQ(rect("col").height, 200.0f) << "the column must already stretch to its neighbour";
    EXPECT_FLOAT_EQ(rect("a").height, 100.0f)
        << "the first item is " << rect("a").height
        << "px; 0 means the basis kept the content size it took while the column still had no height";
    EXPECT_FLOAT_EQ(rect("b").height, 100.0f) << "50% of the 200px the stretch supplied";
    EXPECT_FLOAT_EQ(rect("b").y, 100.0f) << "the second item starts where the first ends";
}

// --- explicit heights on flex and grid containers --------------------------
//
// An authored `height` IS the used height (CSS 2.1 10.6.3; flexbox and grid
// defer to it): content taller than the box overflows it. A block always did
// this, and so did a COLUMN flex container. A row flex container and a grid
// treated the height as a FLOOR and grew to their content instead, so a
// `height: 50px` header holding a 200px item pushed the page down by 150px.
TEST_F(PercentHeightTest, AnExplicitHeightOnARowFlexContainerIsItsUsedHeight) {
    build("<div id='row'><div id='tall'></div></div><div id='after'></div>",
          "#row { display:flex; height:50px; } #tall { height:200px; width:10px; } #after { height:10px; }");
    EXPECT_FLOAT_EQ(rect("row").height, 50.0f) << "the row grew to its content instead of overflowing";
    EXPECT_FLOAT_EQ(rect("after").y, 50.0f) << "the next block starts where the row's box ends";
}

TEST_F(PercentHeightTest, AnExplicitHeightOnAWrappingFlexContainerIsItsUsedHeight) {
    build("<div id='row'><div class='i'></div><div class='i'></div></div>",
          "#row { display:flex; flex-wrap:wrap; width:100px; height:50px; } .i { width:100px; height:40px; }");
    EXPECT_FLOAT_EQ(rect("row").height, 50.0f) << "two 40px lines overflow a 50px container; they do not grow it";
}

TEST_F(PercentHeightTest, AnExplicitHeightOnAGridContainerIsItsUsedHeight) {
    build("<div id='grid'><div id='tall'></div></div>", "#grid { display:grid; height:50px; } #tall { height:200px; }");
    EXPECT_FLOAT_EQ(rect("grid").height, 50.0f) << "the grid grew to its content instead of overflowing";
}

// A box between opposing insets is stretched to the gap, and that stretch is a
// TENTATIVE height like any other: `max-height` clamps it (CSS 2.1 10.6.4, then
// 10.7). The imposed height used to overrule the box's own clamp, so a
// `top:0; bottom:0; max-height:200px` dialog filled its whole containing block.
TEST_F(PercentHeightTest, AnInsetStretchedBoxStillStopsAtItsMaxHeight) {
    build("<div id='cb'><div id='dialog'></div></div>",
          "#cb { position:relative; height:600px; } "
          "#dialog { position:absolute; top:0; bottom:0; max-height:200px; padding:10px 0; }");
    EXPECT_FLOAT_EQ(rect("dialog").height, 220.0f) << "max-height is content-box here, so the border box is 220px";
}

TEST_F(PercentHeightTest, AnInsetStretchedBoxWithAutoMarginsCentresAtItsMaxHeight) {
    build("<div id='cb'><div id='dialog'></div></div>",
          "#cb { position:relative; height:600px; } "
          "#dialog { position:absolute; top:0; bottom:0; margin:auto; max-height:200px; }");
    EXPECT_FLOAT_EQ(rect("dialog").height, 200.0f);
    EXPECT_FLOAT_EQ(rect("dialog").y, 200.0f) << "the auto margins share what the clamp left over";
}

// And `min-height` wins over the stretch the other way, in the same units.
TEST_F(PercentHeightTest, AnInsetStretchedBoxStillGrowsToItsMinHeight) {
    build("<div id='cb'><div id='dialog'></div></div>",
          "#cb { position:relative; height:100px; } "
          "#dialog { position:absolute; top:0; bottom:0; min-height:300px; padding:10px 0; }");
    EXPECT_FLOAT_EQ(rect("dialog").height, 320.0f) << "min-height is content-box here, so the border box is 320px";
}
