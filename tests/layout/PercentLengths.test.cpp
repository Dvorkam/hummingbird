// Percentage padding and margins (story 10.4.5 -- T-CSS-PERCENT-PADDING-1 and
// T-CSS-PERCENT-MARGIN-1). Both follow the same CSS rule and are tested
// together because the rule is the interesting part, not the property.
//
// The rule that makes this worth its own file: a percentage padding resolves
// against the containing block's WIDTH on every side, `padding-top` and
// `padding-bottom` included. That is not a quirk to be tolerated -- it is the
// whole mechanism behind the aspect-ratio box, which is how every video player
// and most responsive embeds reserve their space:
//
//     .frame { position: relative; padding-top: 56.25% }   /* 9 / 16 */
//     .frame > img { position: absolute; width: 100%; height: 100% }
//
// The container holds no content at all; the padding is the only thing giving
// it height, and the absolutely-positioned child fills what the padding
// reserved. Resolve the vertical sides against the HEIGHT instead and the box
// collapses to nothing, which is the reported bug: on a novinky.cz article the
// video poster painted straight over three paragraphs.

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

class PercentLengthTest : public ::testing::Test {
protected:
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, 800, 600};

    void build(std::string_view html, const std::string& css) {
        Hummingbird::Html::Parser parser(arena, html);
        dom = std::move(parser.parse().dom);
        Parser styles("html, body, div, p { margin:0; padding:0; } " + css);
        auto sheet = styles.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());
        TreeBuilder builder;
        root = builder.build(dom.get());
        root->layout(context, {viewport, SizeConstraint::Definite, viewport.width});
        Positioning::apply_positioning(*root, context, viewport);
    }

    Rect rect(std::string_view id) {
        auto* found = find_by_id(root.get(), id);
        EXPECT_NE(found, nullptr) << id;
        return found ? found->get_rect() : Rect{};
    }
};

}  // namespace

// The story's acceptance case, with its numbers: 588 x 9/16 = 330.75 exactly.
// A container with NO content is the point -- nothing but the padding can give
// it height, so a collapsed box cannot hide behind a stray line of text.
TEST_F(PercentLengthTest, AnAspectRatioBoxReservesItsHeightAndTheFollowingTextClearsIt) {
    build(
        "<div id='column'><div id='frame'><div id='fill'></div></div><p id='after'>the article "
        "continues</p></div>",
        "#column { width:588px; } #frame { position:relative; padding-top:56.25%; }"
        "#fill { position:absolute; width:100%; height:100%; }");

    EXPECT_FLOAT_EQ(rect("frame").height, 330.75f)
        << "the padding did not reserve the 16:9 box; 0 means the percentage was dropped, and a "
           "height-derived answer means it resolved against the wrong axis";
    EXPECT_FLOAT_EQ(rect("fill").height, 330.75f) << "the absolute child did not fill what the padding reserved";
    EXPECT_FLOAT_EQ(rect("after").y, 330.75f)
        << "the following text starts at " << rect("after").y
        << "; anything less means the frame reserved nothing and the player paints over the article";
}

// Every side resolves against the containing block's WIDTH -- top and bottom
// included, which is the half that is easy to get wrong. A non-square
// containing block is what makes the two axes tell different stories.
TEST_F(PercentLengthTest, EverySideResolvesAgainstTheContainingBlockWidth) {
    build("<div id='column'><div id='box'><div id='inner'></div></div></div>",
          "#column { width:400px; height:100px; } #box { padding:10% 25% 5% 50%; } #inner { height:7px; }");

    // 400px is the reference on all four sides. Asserted through where the
    // child lands rather than by reading the style back, because the resolved
    // number is a USED value: the computed style still says 10%, and has to,
    // or the box could never be laid out again at another width.
    EXPECT_FLOAT_EQ(rect("inner").x, 200.0f) << "padding-left: 50% of 400";
    EXPECT_FLOAT_EQ(rect("inner").y, 40.0f)
        << "padding-top must resolve against the WIDTH, not the height -- 10% of the 100px height would be 10";
    EXPECT_FLOAT_EQ(rect("inner").width, 100.0f) << "content width is 400 - 200 (left) - 100 (right)";
    EXPECT_FLOAT_EQ(rect("box").height, 67.0f)
        << "40 (top) + 7 (content) + 20 (bottom); a height-resolved bottom would make this 52";
}

// A percentage padding is live: it RE-RESOLVES when the containing block
// changes width, which is the entire reason a page uses one.
//
// The containing block has to actually change for that to be worth asserting.
// An earlier version of this test resized the viewport under an authored
// `width: 588px` parent, which proved only that a box whose containing block
// stayed put stayed put -- true, and not the claim in the title.
TEST_F(PercentLengthTest, TheReservedHeightFollowsTheContainingBlockAcrossAReflow) {
    build("<div id='column'><div id='frame'></div></div>", "#column { width:50%; } #frame { padding-top:50%; }");
    ASSERT_FLOAT_EQ(rect("column").width, 400.0f) << "half of the 800px viewport";
    ASSERT_FLOAT_EQ(rect("frame").height, 200.0f) << "half of the column";

    viewport.width = 400;
    root->layout(context, {viewport, SizeConstraint::Definite, viewport.width});
    Positioning::apply_positioning(*root, context, viewport);
    ASSERT_FLOAT_EQ(rect("column").width, 200.0f) << "the containing block must have halved for this to test anything";
    EXPECT_FLOAT_EQ(rect("frame").height, 100.0f)
        << "the reserved height is " << rect("frame").height
        << "; 200 means it kept the number it resolved the first time instead of re-resolving";
}

// The same, for a margin.
TEST_F(PercentLengthTest, APercentageMarginFollowsTheContainingBlockAcrossAReflow) {
    build("<div id='column'><div id='box'>x</div></div>", "#column { width:50%; } #box { margin-left:25%; }");
    ASSERT_FLOAT_EQ(rect("column").width, 400.0f);
    ASSERT_FLOAT_EQ(rect("box").x, 100.0f);

    viewport.width = 400;
    root->layout(context, {viewport, SizeConstraint::Definite, viewport.width});
    Positioning::apply_positioning(*root, context, viewport);
    ASSERT_FLOAT_EQ(rect("column").width, 200.0f) << "the containing block must have halved for this to test anything";
    EXPECT_FLOAT_EQ(rect("box").x, 50.0f) << "the offset is " << rect("box").x << "; 100 means it never re-resolved";
}

// A percentage of an INDEFINITE width is not a number, and the intrinsic probe
// is not a containing block. Shrink-to-fit measures at a 100000px sentinel, so
// a percentage resolved there makes `padding-left: 50%` into 50000px of
// measured width -- the balloon this engine has met from three other
// directions. The exact answer is asserted rather than a bound: 208 catches
// both the balloon and the zero an earlier `< 1000` check let through.
TEST_F(PercentLengthTest, APercentagePaddingContributesNothingToAnIntrinsicPass) {
    build("<div id='column'><span id='shrink'>x</span></div>",
          "#column { width:400px; } #shrink { display:inline-block; padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("shrink").width, 208.0f)
        << "the shrink-to-fit box measured " << rect("shrink").width
        << "px; 50008 means the percentage resolved against the probe, and 8 means it was never resolved at all";
}

// --- percentage margins (T-CSS-PERCENT-MARGIN-1) ------------------------------
//
// Same rule as padding, different consumer: a margin is resolved by the box's
// PARENT, before the child is laid out, and it has to interact with the auto
// flags that padding has no equivalent of.

TEST_F(PercentLengthTest, EveryMarginSideResolvesAgainstTheContainingBlockWidth) {
    build("<div id='column'><div id='box'>x</div></div>",
          "#column { width:400px; height:100px; } #box { margin:10% 25% 5% 50%; height:7px; }");

    // 400px on all four sides. The vertical pair against the 100px height would
    // put the box at y=10 and leave the column 27px of content rather than 67.
    EXPECT_FLOAT_EQ(rect("box").x, 200.0f) << "margin-left: 50% of 400";
    EXPECT_FLOAT_EQ(rect("box").y, 40.0f)
        << "margin-top must resolve against the WIDTH, not the height -- 10% of the 100px height would be 10";
    EXPECT_FLOAT_EQ(rect("box").width, 100.0f) << "the box gets 400 - 200 (left) - 100 (right)";
}

// A percentage is a value, so a box that would otherwise be centred by a
// lower-specificity `margin-left: auto` takes its own offset instead.
//
// What this pins is the outcome -- the percentage is applied and the box is not
// centred. It does NOT isolate the line that clears the auto flag: the cascade
// resolves to one winning declaration per property, so the `auto` under this
// percentage never reaches an applier at all.
TEST_F(PercentLengthTest, APercentageMarginBeatsAnAutoUnderIt) {
    build("<div id='column'><div id='box' class='centred'>x</div></div>",
          "#column { width:400px; }"
          ".centred { margin-left:auto; margin-right:auto; width:100px; }"
          "#box { margin-left:25%; }");
    EXPECT_FLOAT_EQ(rect("box").x, 100.0f)
        << "the box is at " << rect("box").x << "; 150 means the auto centring survived the percentage over it";
}

// --- the basis is the CONTAINING BLOCK, in every formatting context ----------
//
// Each of these was wrong in the first cut, and each was wrong the same way:
// `LayoutInput` defaulted its percentage basis to `bounds.width`, and every one
// of these callers hands down a width it has already taken something out of.
// The answers were plausible rather than absurd, which is why only exact
// numbers catch them.

// A float's basis is the block's content box, not what is left of it after the
// float's own margins: 400, not 400 - 40. Reported as 180 where 200 was due.
TEST_F(PercentLengthTest, AFloatResolvesAgainstTheBlockNotWhatIsLeftAfterItsOwnMargins) {
    build("<div id='column'><div id='f'><div id='kid'>x</div></div></div>",
          "#column { width:400px; } #f { float:left; margin:0 20px; padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("kid").x, 200.0f)
        << "the float's padding came to " << rect("kid").x << "; 180 is 50% of the 360 left after its own margins";
}

// A flex item's basis is the flex container's content box (Flexbox 4), not the
// main size the item was flexed to -- which here is the width of one character.
TEST_F(PercentLengthTest, AFlexItemResolvesAgainstTheFlexContainersContentBox) {
    build("<div id='column'><div id='item'><div id='kid'>x</div></div></div>",
          "#column { display:flex; width:400px; } #item { margin:0 20px; padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("kid").x, 200.0f)
        << "the item's padding came to " << rect("kid").x << "; a few px means it resolved against its own flexed size";
}

// ...and the item's own SIZE has to include that padding, or the geometry is
// merely self-consistent inside the item and wrong outside it.
//
// The first cut placed the child correctly and then `force_rect_main` pinned
// the item back to the ~8px it had been flex-sized to, because flex sizing
// measured its insets with the percentage at zero. The next item was laid out
// after those 8px and sat on top of 200px of padding, which no assertion on the
// child's position could see.
TEST_F(PercentLengthTest, AFlexItemsOwnWidthIncludesItsPercentagePaddingSoTheNextItemClearsIt) {
    build("<div id='column'><div id='a'>x</div><div id='b'>y</div></div>",
          "#column { display:flex; width:400px; } #a { padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("a").width, 208.0f)
        << "the item is " << rect("a").width << "px wide; 8 means its own size left the padding out";
    EXPECT_FLOAT_EQ(rect("b").x, 208.0f) << "the next item starts at " << rect("b").x
                                         << ", overlapping the padding of the one before it";
}

// A grid item's basis is its grid AREA, so the cell width -- not the cell less
// this item's margins.
TEST_F(PercentLengthTest, AGridItemResolvesAgainstItsGridAreaNotTheCellLessItsMargins) {
    build("<div id='column'><div id='item'><div id='kid'>x</div></div></div>",
          "#column { display:grid; grid-template-columns:400px; } #item { margin:0 20px; padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("kid").x, 200.0f)
        << "the item's padding came to " << rect("kid").x << "; 180 is 50% of the cell less its own margins";
}

// An atomic inline shrink-to-fits, but a percentage padding on it is a fraction
// of the block it sits in, not of the width it shrank to. Nothing resolved it
// at all in the first cut: the definite pass that could have is skipped for a
// box whose children are all inline, which is the ordinary case.
TEST_F(PercentLengthTest, AnInlineBlockResolvesAgainstItsContainingBlockNotItsOwnWidth) {
    build("<div id='column'><span id='ib'><span id='kid'>x</span></span></div>",
          "#column { width:400px; } #ib { display:inline-block; padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("kid").x, 200.0f)
        << "the inline-block's padding came to " << rect("kid").x
        << "; 0 means nothing resolved it, and a handful of px means it resolved against itself";
    EXPECT_FLOAT_EQ(rect("ib").width, 208.0f) << "200 of padding plus the 8px the content came to";
}

// A plain inline gets padding too. `has_insets` read only the px half, so a
// span whose padding was entirely a percentage did not even count as inset and
// was laid out as bare text.
TEST_F(PercentLengthTest, APlainInlineResolvesItsPercentagePadding) {
    build("<div id='column'><span id='a'>A</span><span id='b'>B</span></div>",
          "#column { width:400px; font-size:20px; } #b { padding-left:25%; }");
    ASSERT_FLOAT_EQ(rect("a").width, 10.0f) << "the fixture font must give a 10px glyph for the numbers below";
    // The padding is INSIDE the box, so it widens `b` rather than moving it.
    EXPECT_FLOAT_EQ(rect("b").x, 10.0f) << "the padding must not push the box along, only pad it";
    EXPECT_FLOAT_EQ(rect("b").width, 110.0f)
        << "the span is " << rect("b").width << "px wide; 10 means its percentage padding was never seen at all";
}

// A replaced element's padding counts towards its outer size like anyone
// else's, and towards where its bitmap is drawn inside that box.
TEST_F(PercentLengthTest, AReplacedElementIncludesPercentagePaddingInItsSize) {
    build("<div id='column'><img id='img' width='40' height='20'></div>",
          "#column { width:400px; } #img { padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("img").width, 240.0f)
        << "the image is " << rect("img").width << "px wide; 40 means its percentage padding was left out entirely";
}

// A table cell's basis is its own column width.
TEST_F(PercentLengthTest, ATableCellResolvesAgainstItsColumnWidth) {
    build("<div id='column'><table><tr><td id='cell'><div id='kid'>x</div></td></tr></table></div>",
          "#column { width:400px; } table { width:400px; } #cell { width:400px; padding-left:50%; }");
    EXPECT_GT(rect("kid").x, 100.0f) << "the cell's percentage padding came to " << rect("kid").x;
}

// A percentage REPLACES the pixels under it rather than adding to them.
//
// The px and the percentage are stored apart, so a percentage that does not
// clear the px half leaves the two to add up. The cascade cannot show this --
// it resolves to a single winning declaration per property, so only one
// applier call ever runs -- but the user-agent sheet is written straight onto
// the style before any author rule, and `<ul>` carries a 20px list indent.
// Without the clear, `padding-left: 10%` on a list is 20 + 40 = 60px.
TEST_F(PercentLengthTest, APercentageReplacesAUserAgentPixelPaddingRatherThanAddingToIt) {
    build("<div id='column'><ul id='list'><li id='item'>x</li></ul></div>",
          "#column { width:400px; } #list { padding-left:10%; margin:0; } #item { list-style-type:none; }");
    EXPECT_FLOAT_EQ(rect("item").x, 40.0f)
        << "the list indent is " << rect("item").x
        << "px; 60 means the user-agent's 20px survived underneath the percentage that replaced it";
}

// The shorthand carries a percentage to all four sides.
TEST_F(PercentLengthTest, TheShorthandCarriesAPercentageToEverySide) {
    build("<div id='column'><div id='box'><div id='inner'></div></div></div>",
          "#column { width:400px; } #box { padding:10%; }");
    EXPECT_FLOAT_EQ(rect("inner").x, 40.0f) << "left";
    EXPECT_FLOAT_EQ(rect("inner").y, 40.0f) << "top";
    EXPECT_FLOAT_EQ(rect("inner").width, 320.0f) << "right: 400 - 40 - 40";
    EXPECT_FLOAT_EQ(rect("box").height, 80.0f) << "top + bottom";
}

// --- out of flow, and the passes that bypass `layout()` ---------------------

// An out-of-flow box's containing block is `base` -- the viewport for `fixed`,
// the nearest positioned ancestor's padding box for `absolute` -- and the
// positioning path laid every one of them out without saying so. With the
// unstated basis now zero, that lost the padding outright.
TEST_F(PercentLengthTest, AnAbsoluteBoxResolvesAgainstItsContainingBlock) {
    build("<div id='column'><div id='abs'><div id='kid'>x</div></div></div>",
          "#column { width:400px; position:relative; } #abs { position:absolute; padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("kid").x, 200.0f)
        << "the absolute box's padding came to " << rect("kid").x << "; 0 means nothing resolved it";
    EXPECT_FLOAT_EQ(rect("abs").width, 208.0f)
        << "shrink-to-fit must count the padding it is about to resolve, or the content overflows the box";
}

// The same path read margins from the pixel fields only, so a percentage margin
// on an out-of-flow box was a no-op rather than an offset.
TEST_F(PercentLengthTest, AnAbsoluteBoxResolvesItsPercentageMargin) {
    build("<div id='column'><div id='abs'>x</div></div>",
          "#column { width:400px; position:relative; } #abs { position:absolute; margin-left:25%; }");
    EXPECT_FLOAT_EQ(rect("abs").x, 100.0f)
        << "the absolute box sits at " << rect("abs").x << "; 0 means its percentage margin was never read";
}

// An inline replaced element is measured by the line it sits on and never
// passes through `layout()`, so nothing recorded its used padding and painting
// -- which reads exactly that -- drew the bitmap from the border edge straight
// across it. The outer size was right the whole time, which is why a width
// assertion alone could not see it.
TEST_F(PercentLengthTest, AnInlineImageRecordsItsUsedPaddingForPainting) {
    build("<div id='column'><span><img id='img' width='40' height='20'></span></div>",
          "#column { width:400px; } #img { padding-left:50%; }");
    auto* img = find_by_id(root.get(), "img");
    ASSERT_NE(img, nullptr);
    EXPECT_FLOAT_EQ(rect("img").width, 240.0f) << "200 of padding plus the 40px image";
    // `paint_self` positions the bitmap from this, so a zero here is a picture
    // drawn across its own padding.
    EXPECT_FLOAT_EQ(img->used_padding().left, 200.0f)
        << "the used padding painting will read is " << img->used_padding().left;
}

// A table cell re-measures itself by calling `layout_impl` directly, which does
// not pass through `layout()` and so used to inherit whatever padding the last
// DEFINITE pass had resolved. That fed straight into the column width, so the
// table grew on every reflow rather than merely being wrong once: measured at
// 34px, then 51, 59.5, 63.8, converging on a number nobody asked for.
TEST_F(PercentLengthTest, ATablesIntrinsicPassDoesNotInheritTheDefinitePassesPadding) {
    build("<div id='column'><table id='t'><tr><td id='cell'>xxxx</td></tr></table></div>",
          "#column { width:400px; } #cell { padding-left:50%; }");
    const float first = rect("t").width;
    ASSERT_GT(first, 0.0f);
    for (int pass = 0; pass < 3; ++pass) {
        root->layout(context, {viewport, SizeConstraint::Definite, viewport.width});
        Positioning::apply_positioning(*root, context, viewport);
        EXPECT_FLOAT_EQ(rect("t").width, first)
            << "reflow " << pass << " widened the table to " << rect("t").width << " from " << first
            << "; laying the same tree out twice must give the same answer";
    }
}

// --- the paths reached only under pressure, or through another box ----------

// Flex SHRINKING, which the fixtures above never reached because they all had
// free space. The automatic minimum is a border-box floor, so it has to count
// the padding it exists to protect: measured with the percentage at zero the
// floor came in under it, and `force_rect_main` then collapsed a 300px item to
// 114px in a 200px row -- narrower than its own padding, with its content
// pushed outside itself.
TEST_F(PercentLengthTest, AShrinkingFlexItemIsNotSqueezedBelowItsPercentagePadding) {
    build("<div id='column'><div id='a'>xxxx</div><div id='b'>yyyy</div></div>",
          "#column { display:flex; width:200px; } #a { width:300px; padding-left:50%; } #b { width:300px; }");
    // 50% of the 200px container is 100px of padding, and the word underneath
    // it cannot be squeezed away either.
    EXPECT_GE(rect("a").width, 100.0f) << "the item shrank to " << rect("a").width
                                       << ", which is narrower than its own 100px padding";
    EXPECT_FLOAT_EQ(rect("a").width, 132.0f) << "100 of padding plus the 32px the word needs";
}

// A block-level replaced element sizes against its CONTAINING BLOCK. It used
// `bounds.width` -- the space left after its own margins -- so sizing said 180
// while the padding the same box records and paints said 200: a 220px box with
// its picture squeezed into 20px.
TEST_F(PercentLengthTest, AFloatedImageSizesAgainstTheBlockNotWhatIsLeftAfterItsMargins) {
    build("<div id='column'><img id='img' width='40' height='20'></div>",
          "#column { width:400px; } #img { float:left; margin:0 20px; padding-left:50%; display:block; }");
    auto* img = find_by_id(root.get(), "img");
    ASSERT_NE(img, nullptr);
    EXPECT_FLOAT_EQ(rect("img").width, 240.0f)
        << "the image box is " << rect("img").width << "px; 220 is 50% of the 360 left after its margins";
    EXPECT_FLOAT_EQ(img->used_padding().left, 200.0f) << "sizing and painting must agree on the same number";
}

// An inline box establishes no containing block, so a span nested inside an
// inset-bearing span resolves against the same block the outer one does. Two
// things were needed: the basis has to reach `InlineBox::layout_impl` at all,
// and the outer box has to run the definite pass that resolves it -- which it
// skips unless something under it needs one.
TEST_F(PercentLengthTest, APercentagePaddedSpanNestedInsideAnInsetSpanStillResolves) {
    build("<div id='column'><span id='outer'><span id='inner'>x</span></span></div>",
          "#column { width:400px; } #outer { padding-left:10px; } #inner { padding-left:25%; }");
    EXPECT_FLOAT_EQ(rect("inner").width, 108.0f)
        << "the inner span is " << rect("inner").width << "px; 8 means its padding never resolved";
    EXPECT_FLOAT_EQ(rect("outer").width, 118.0f) << "the outer span has to grow around it";
}

// An out-of-flow child of a flex or grid container anchors at the parent's USED
// padding edge. That branch read the parent's style directly, so a
// percentage-padded container put the child on its border edge instead.
//
// Note the parent's own percentage resolves against ITS containing block -- the
// 800px viewport here, not its own 400px width -- which is why this is 200.
TEST_F(PercentLengthTest, AnAbsoluteChildOfAPercentagePaddedFlexContainerAnchorsAtThePaddingEdge) {
    build("<div id='column'><div id='abs'>x</div></div>",
          "#column { display:flex; width:400px; padding-left:25%; position:relative; }"
          "#abs { position:absolute; }");
    EXPECT_FLOAT_EQ(rect("abs").x, 200.0f)
        << "the child sits at " << rect("abs").x << "; 0 means it anchored on the border rather than the padding";
}

// --- the right-hand side, margins under inlines, and a basis of zero --------

// The same inline-block, padded on the RIGHT. The left-side fixture passes for
// a reason that does not generalise: its child's 200px x pins the width, so a
// later shrink-wrap cannot take it away. Nothing pins it here, and
// `apply_atomic_inline_sizing` recomputed the insets from the style -- where
// percentages are zero -- after the definite pass had resolved them, wrapping a
// 208px box back to its 8px content with the next inline laid over the padding.
TEST_F(PercentLengthTest, AnInlineBlockPaddedOnTheRightKeepsTheWidthItResolved) {
    build("<div id='column'><span id='ib'>x</span><span id='next'>n</span></div>",
          "#column { width:400px; } #ib { display:inline-block; padding-right:50%; }");
    EXPECT_FLOAT_EQ(rect("ib").width, 208.0f)
        << "the inline-block is " << rect("ib").width << "px; 8 means it was shrink-wrapped back to its content";
    EXPECT_FLOAT_EQ(rect("next").x, 208.0f)
        << "the next inline starts at " << rect("next").x << ", on top of the padding before it";
}

// A percentage MARGIN on a child of an inline resolves against the block, like
// its padding does. Two separate defects met here: the margin was resolved
// against the inline's own content width -- the width of its text -- and the
// definite pass that would resolve it at all only ran when a percentage PADDING
// was somewhere in the subtree, never a margin.
TEST_F(PercentLengthTest, APercentageMarginUnderAnInlineResolvesAgainstTheBlock) {
    build("<div id='column'><span id='outer'><span id='inner'>x</span></span></div>",
          "#column { width:400px; } #outer { padding-left:10px; } #inner { margin-left:25%; }");
    EXPECT_FLOAT_EQ(rect("inner").x, 110.0f)
        << "the inner span is at " << rect("inner").x
        << "; 10 means the margin vanished, and a couple of px means it resolved against the outer span's text";
    EXPECT_FLOAT_EQ(rect("outer").width, 118.0f) << "the outer span grows around the margin";
}

// `align-items: baseline` lines items up by their first text baseline, measured
// from the border-box top -- so it has to clear whatever padding is above the
// text. Read from the style, a percentage top padding was zero and the
// neighbour sat that far too high.
TEST_F(PercentLengthTest, AFlexBaselineClearsAPercentageTopPadding) {
    build("<div id='column'><div id='a'>x</div><div id='b'>y</div></div>",
          "#column { display:flex; align-items:baseline; width:400px; } #a { padding-top:25%; }");
    ASSERT_FLOAT_EQ(rect("a").height, 116.0f) << "100 of padding above a 16px line";
    EXPECT_FLOAT_EQ(rect("b").y, 100.0f) << "the neighbour sits at " << rect("b").y
                                         << "; 0 means the baseline ignored the padding above the text";
}

// Zero is a REAL containing-block width, and a percentage of it is nothing.
//
// It is not the same question as the one the dimensions ask: a collapsed
// container is deliberately read as indefinite for `max-width: 100%`, because
// clamping to zero makes the image disappear on exactly the broken pages where
// that compounds (InlineImageIgnoresAZeroWidthContainingBlock). Padding has no
// such failure mode, so the two now take separate bases -- and substituting the
// available bounds for a zero basis resolved against the wrong box entirely.
// The negative margin is what makes the two numbers differ: it leaves 50px of
// bounds inside a container that is 0px wide.
TEST_F(PercentLengthTest, AZeroWidthContainingBlockGivesZeroPercentagePadding) {
    build("<div id='column'><div id='zero'><img id='img' width='40' height='20'></div></div>",
          "#column { width:400px; } #zero { width:0px; } "
          "#img { display:block; margin-left:-50px; padding-left:50%; }");
    EXPECT_FLOAT_EQ(rect("img").width, 40.0f)
        << "the image is " << rect("img").width
        << "px; 65 means the padding resolved against the 50px of bounds the negative margin opened up";
}

// The vertical analogue of the right-padding bug, and the last of the three
// inset reads in `apply_atomic_inline_sizing` to be migrated.
//
// `max-height` is the only one of the three that clamps DOWN, which is why it
// was the only one to show the defect: `height` and `min-height` only ever
// raise the box, so a target computed with the padding missing was too small to
// bind and the right answer survived by luck. All three are asserted here so
// the next person to touch one has the other two pinned.
TEST_F(PercentLengthTest, AnAtomicInlinesHeightConstraintsCountItsPercentagePadding) {
    build("<div id='column'><span id='ib'>x</span></div>",
          "#column { width:400px; } #ib { display:inline-block; max-height:10px; padding-top:50%; }");
    EXPECT_FLOAT_EQ(rect("ib").height, 210.0f)
        << "the inline-block is " << rect("ib").height
        << "px tall; 10 means `max-height` was resolved with no padding and clamped the box back onto it";
    EXPECT_GT(rect("column").height, 200.0f)
        << "the line box is " << rect("column").height << "px, sitting over the padding rather than around it";

    build("<div id='column'><span id='ib'>x</span></div>",
          "#column { width:400px; } #ib { display:inline-block; min-height:300px; padding-top:50%; }");
    EXPECT_FLOAT_EQ(rect("ib").height, 500.0f) << "200 of padding plus the 300px minimum";

    build("<div id='column'><span id='ib'>x</span></div>",
          "#column { width:400px; } #ib { display:inline-block; height:30px; padding-top:50%; }");
    EXPECT_FLOAT_EQ(rect("ib").height, 230.0f) << "200 of padding plus the 30px height";
}

// A grid item's containing block is its GRID AREA, not the grid container.
//
// The existing grid fixture cannot tell the two apart -- it has a single 400px
// column, so the area and the container are the same number. Two unequal tracks
// separate them: half of the first track is 50px, half of the container is 200,
// and the wrong one pushes the item clean out of its own cell and on top of its
// neighbour. The margins are resolved after placement and track sizing for the
// simple reason that until both have run there is no area to measure.
TEST_F(PercentLengthTest, AGridItemsPercentageMarginResolvesAgainstItsTrackNotTheContainer) {
    build("<div id='column'><div id='a'>x</div><div id='b'>y</div></div>",
          "#column { display:grid; grid-template-columns:100px 300px; width:400px; } #a { margin-left:50%; }");
    EXPECT_FLOAT_EQ(rect("a").x, 50.0f) << "the item is at " << rect("a").x
                                        << "; 200 is half the container and puts it outside its own 100px track";
    ASSERT_FLOAT_EQ(rect("b").x, 100.0f) << "the second track starts here, so anything past it is an overlap";
    EXPECT_LT(rect("a").x, rect("b").x) << "the item was pushed on top of its neighbour";
}

// A spanning item's area is the tracks it covers AND the gaps between them.
// Sized so the container and the span disagree: the span is 100+20+300 = 420
// inside a 520px container, so half of each is 210 against 260.
TEST_F(PercentLengthTest, ASpanningGridItemsAreaIncludesTheGapsItCovers) {
    build("<div id='column'><div id='s'>x</div></div>",
          "#column { display:grid; grid-template-columns:100px 300px; column-gap:20px; width:520px; } "
          "#s { grid-column: 1 / span 2; margin-left:50%; }");
    EXPECT_FLOAT_EQ(rect("s").x, 210.0f)
        << "the spanning item is at " << rect("s").x
        << "; 260 is half the container, and 200 is the two tracks without the gap between them";
}

// --- T-LAYOUT-PERCENT-WIDTH-BASIS-1 -----------------------------------------
//
// A percentage WIDTH is a fraction of the containing block. It used to resolve
// against `bounds.width` -- the space handed to the box, which every
// interesting caller had already reduced: by the box's own margins, by a float
// band, or, for a flex item, to the item's FLEXED size, so the item resolved
// its own `width: X%` a second time and laid its content out at X% of X%.
// Found on seznam.cz, whose 51.55% left column held 305.6px of content in a
// 592.8px box (Chrome: about 576). Fixtures are the S012 diagnosis files
// `euclid-flex-pct-item.html` and `euclid-block-pct-margin.html`, verbatim
// where it matters.

// Fixture A: a block flex item `width: 50%` in a 1000px row.
TEST_F(PercentLengthTest, APercentageFlexItemsContentFillsTheItem) {
    build("<div id='row'><div id='item'><div id='fill'></div></div></div>",
          "#row { display:flex; flex-wrap:wrap; width:1000px; } #item { width:50%; } #fill { height:30px; }");

    EXPECT_FLOAT_EQ(rect("item").width, 500.0f);
    EXPECT_FLOAT_EQ(rect("fill").width, 500.0f)
        << "250 is 50% of 50%: the item resolved its percentage again against its own flexed size";
}

// Fixture B, the seznam.cz shape with the reported number: a COLUMN flex
// container that is itself a 51.55% item of a wrapping row.
TEST_F(PercentLengthTest, TheSeznamColumnShapeLaysItsContentOutAtTheColumnsWidth) {
    build(
        "<div id='row'><div id='column'><div id='wrap'><div id='fill'></div></div></div>"
        "<div id='right'></div></div>",
        "#row { display:flex; flex-wrap:wrap; width:1000px; }"
        "#column { width:51.55%; display:flex; flex-direction:column; } #right { width:48.45%; }"
        "#fill { height:30px; }");

    EXPECT_NEAR(rect("column").width, 515.5f, 0.01f);
    EXPECT_NEAR(rect("fill").width, 515.5f, 0.01f) << "265.7 is 51.55% of 51.55% of the row";
    EXPECT_NEAR(rect("right").width, 484.5f, 0.01f);
}

// Fixture C: `flex-basis` was always right. Kept as the guard that the item's
// own width is not resolved on top of a basis either.
TEST_F(PercentLengthTest, APercentageFlexBasisItemsContentFillsTheItem) {
    build("<div id='row'><div id='item'><div id='fill'></div></div></div>",
          "#row { display:flex; flex-wrap:wrap; width:1000px; } #item { flex:0 0 50%; } #fill { height:30px; }");

    EXPECT_FLOAT_EQ(rect("item").width, 500.0f);
    EXPECT_FLOAT_EQ(rect("fill").width, 500.0f);
}

// Percentages nested through flex levels compound only as the author wrote
// them: 50% of 50% of 1000 is 250, not 50%^4 of it.
TEST_F(PercentLengthTest, NestedPercentageFlexItemsCompoundOncePerLevel) {
    build("<div id='row'><div id='outer'><div id='inner'><div id='fill'></div></div></div></div>",
          "#row { display:flex; width:1000px; } #outer { display:flex; width:50%; } #inner { width:50%; }"
          "#fill { height:10px; }");

    EXPECT_FLOAT_EQ(rect("outer").width, 500.0f);
    EXPECT_FLOAT_EQ(rect("inner").width, 250.0f);
    EXPECT_FLOAT_EQ(rect("fill").width, 250.0f) << "62.5 is the old 50%^4";
}

// The same defect with no percentage in it: a flex item's own `width` is its
// flex BASE size, and growing it past that left its content laid out at the
// declared width inside the grown box.
TEST_F(PercentLengthTest, AGrownFlexItemLaysItsContentOutAtTheGrownWidth) {
    build("<div id='row'><div id='item'><div id='fill'></div></div></div>",
          "#row { display:flex; width:1000px; } #item { width:300px; flex-grow:1; } #fill { height:10px; }");

    EXPECT_FLOAT_EQ(rect("item").width, 1000.0f);
    EXPECT_FLOAT_EQ(rect("fill").width, 1000.0f) << "300 is the item's base size, not its used width";
}

// `euclid-block-pct-margin.html`: the margin is space the box does not get,
// not a smaller containing block.
TEST_F(PercentLengthTest, ABlocksPercentageWidthIgnoresItsOwnMargin) {
    build("<div id='cb'><div id='a'></div><div id='b'></div></div>",
          "#cb { width:1000px; } #a { width:50%; margin-left:200px; height:30px; } #b { width:50%; height:30px; }");

    EXPECT_FLOAT_EQ(rect("a").width, 500.0f) << "400 is 50% of the 800px left after the margin";
    EXPECT_FLOAT_EQ(rect("a").x, 200.0f);
    EXPECT_FLOAT_EQ(rect("b").width, 500.0f);
}

TEST_F(PercentLengthTest, AFloatsPercentageWidthIgnoresItsOwnMargin) {
    build("<div id='cb'><div id='f'></div></div>",
          "#cb { width:1000px; overflow:hidden; } #f { float:left; width:50%; margin-left:200px; height:30px; }");

    EXPECT_FLOAT_EQ(rect("f").width, 500.0f) << "400 is 50% of the 800px left after the margin";
}

// A block beside a float is laid out in the band the float leaves, but the band
// is space, not a containing block: 50% is still half of the block.
TEST_F(PercentLengthTest, APercentageWidthBesideAFloatResolvesAgainstTheBlock) {
    build("<div id='cb'><div id='f'></div><div id='beside'></div></div>",
          "#cb { width:1000px; } #f { float:left; width:200px; height:100px; }"
          "#beside { width:50%; max-width:60%; height:10px; }");

    EXPECT_FLOAT_EQ(rect("beside").width, 500.0f) << "400 is 50% of the 800px band beside the float";
}

// Percentage min/max-width share the basis: a 40% minimum of a 1000px block is
// 400 even when margins leave 600 of space.
TEST_F(PercentLengthTest, PercentageMinAndMaxWidthResolveAgainstTheContainingBlock) {
    build("<div id='cb'><div id='min'></div><div id='max'></div></div>",
          "#cb { width:1000px; } #min { margin-left:400px; min-width:70%; height:10px; }"
          "#max { margin-left:400px; max-width:50%; height:10px; }");

    EXPECT_FLOAT_EQ(rect("min").width, 700.0f) << "a 70% minimum of the block, overflowing the 600px left";
    EXPECT_FLOAT_EQ(rect("max").width, 500.0f) << "a 50% maximum of the block; 300 is 50% of the space left";
}

// An inline-block with a block child is laid out a second time at its chosen
// width, and that pass now states the containing block: `width: 50%` is half
// the block it sits in, not half of its own content (part of
// T-LAYOUT-ATOMIC-INLINE-PERCENT-BASIS-1; the text-only case is
// `APercentageMinWidthSizesAnInlineBlockHoldingOnlyText` below).
TEST_F(PercentLengthTest, AnInlineBlockWithABlockChildResolvesItsPercentageAgainstTheBlock) {
    build("<div id='cb'><span id='ib'><div id='fill'>hi</div></span></div>",
          "#cb { width:400px; } #ib { display:inline-block; width:50%; }");

    EXPECT_FLOAT_EQ(rect("ib").width, 200.0f) << "a few px is 50% of the inline-block's own content";
    EXPECT_FLOAT_EQ(rect("fill").width, 200.0f);
}

// A grid item's containing block is its grid AREA. Its own layout and the
// `justify-self: stretch` clamp after it must agree on that, or the clamp pulls
// the item back to a percentage of the area less its margins.
TEST_F(PercentLengthTest, AGridItemsPercentageMaxWidthResolvesAgainstItsArea) {
    build("<div id='grid'><div id='item'></div></div>",
          "#grid { display:grid; grid-template-columns:400px; } #item { margin-left:100px; max-width:50%; "
          "height:10px; }");

    EXPECT_FLOAT_EQ(rect("item").width, 200.0f) << "150 is 50% of the 300px left after the margin";
}

// `<hr>` sizes itself outside the shared resolver, and resolved its percentage
// against the space after its margins the same way.
TEST_F(PercentLengthTest, ARulesPercentageWidthIgnoresItsOwnMargin) {
    build("<div id='cb'><hr id='rule'></div>", "#cb { width:1000px; } #rule { width:50%; margin:0 0 0 200px; }");

    EXPECT_FLOAT_EQ(rect("rule").width, 500.0f) << "400 is 50% of the 800px left after the margin";
}

// --- T-LAYOUT-INPUT-PERCENT-SIZE-1, the half the basis fix closes -----------
//
// Gutenberg's `pct.html` (S012), verbatim: a text input in a 600x48 block,
// `border: 3px solid blue`. seznam.cz's search field is
// `.search-form__input { width: 100%; height: 100%; padding: 0 1.5rem }` and
// laid out about 54x6. A percentage HEIGHT arms the input's definite pass,
// and that pass resolved `width: 100%` against the input's own probe width;
// with the containing block as the basis it is the block's width. The UA
// input padding here is 4px 8px (StyleDefaults), so a content-box input is
// 600 + 16 + 6 wide.
class PercentSizedInputTest : public PercentLengthTest {
protected:
    void build_in_box(const std::string& input_style) {
        build("<div class='w'><input id='in' style='" + input_style + "'></div>",
              ".w { width:600px; height:48px; } input { border:3px solid blue; }");
    }
};

TEST_F(PercentSizedInputTest, CaseAWidthAndHeight100Percent) {
    build_in_box("width:100%;height:100%");
    EXPECT_FLOAT_EQ(rect("in").width, 622.0f) << "600 content + 16 padding + 6 border; ~30 is the probe width";
    EXPECT_FLOAT_EQ(rect("in").height, 62.0f) << "48 content + 8 padding + 6 border";
}

TEST_F(PercentSizedInputTest, CaseBWithSidePadding) {
    build_in_box("width:100%;height:100%;padding:0 24px");
    EXPECT_FLOAT_EQ(rect("in").width, 654.0f);
    EXPECT_FLOAT_EQ(rect("in").height, 54.0f);
}

TEST_F(PercentSizedInputTest, CaseDBorderBoxFillsTheBlockExactly) {
    build_in_box("box-sizing:border-box;position:relative;left:0;top:0;width:100%;height:100%;padding:0 24px");
    EXPECT_FLOAT_EQ(rect("in").width, 600.0f);
    EXPECT_FLOAT_EQ(rect("in").height, 48.0f);
}

TEST_F(PercentSizedInputTest, CaseFPixelWidthWasAlwaysRight) {
    build_in_box("width:300px;height:40px");
    EXPECT_FLOAT_EQ(rect("in").width, 322.0f);
    EXPECT_FLOAT_EQ(rect("in").height, 54.0f);
}

// The seznam.cz search form with its stylesheet rules verbatim, and the
// `<label>` given the `display: inline` every browser's UA sheet gives it.
// This engine still defaults `<label>` to block (T-STYLE-UA-DISPLAY-DEFAULT-1,
// Albers); once it does not, this is the live page's shape.
TEST_F(PercentLengthTest, TheSeznamSearchInputFillsItsFormInsideAnInlineLabel) {
    build(
        "<form style='width:600px;height:48px'><div class='search-form__input-wrap'><label style='display:inline'>"
        "<input id='q' class='search-form__input'></label></div></form>",
        ".search-form__input-wrap{display:block;position:static;margin:0 6rem 0 0;height:100%}"
        ".search-form__input{position:relative;left:0;top:0;border-right:none;border-radius:28px 0 0 28px;"
        "padding:0 1.5rem;width:100%;height:100%;font-size:1.125rem;line-height:1.5rem}");

    // 504 (the wrap) + 48 (padding) + the UA's 1px left border, as in Chrome:
    // `border-right: none` removes the right border only (it took all four
    // while one border-style served every side, T-CSS-BORDER-STYLE-PER-SIDE-1).
    // The height is the wrap's 100% of the 48px form plus the 1px top and
    // bottom borders (content-box).
    EXPECT_FLOAT_EQ(rect("q").width, 553.0f);
    EXPECT_FLOAT_EQ(rect("q").height, 50.0f) << "the wrap's 100% of the 48px form, plus two 1px borders";
}

// --- T-LAYOUT-INPUT-PERCENT-SIZE-1, the half that needed a pass -------------
//
// A percentage on the box's OWN width does not arm the atomic inline's
// definite pass by itself, so with no percentage height beside it the box
// kept the width its probe measured: the input's placeholder width, not its
// block's (T-LAYOUT-ATOMIC-INLINE-PERCENT-BASIS-1).
TEST_F(PercentSizedInputTest, APercentageWidthAloneSizesTheInput) {
    build_in_box("width:100%");
    EXPECT_FLOAT_EQ(rect("in").width, 622.0f) << "~30 is the input's own content width";
}

TEST_F(PercentLengthTest, APercentageWidthAloneSizesAButton) {
    build("<div class='w'><button id='b' style='box-sizing:border-box;width:100%'>Go</button></div>",
          ".w { width:600px; }");
    EXPECT_FLOAT_EQ(rect("b").width, 600.0f);
}

TEST_F(PercentLengthTest, APercentageMinWidthSizesAnInlineBlockHoldingOnlyText) {
    build("<div id='cb'><span id='ib'>hi</span></div>",
          "#cb { width:400px; } #ib { display:inline-block; min-width:50%; }");
    EXPECT_FLOAT_EQ(rect("ib").width, 200.0f) << "a few px is the text alone";
}

// `<select>` sizes itself outside the shared resolver (T-FORM-SELECT-SIZING-
// RULES-1) and resolved its percentage against the space after its margin.
// Its UA insets are 8px padding and a 1px border on each side.
TEST_F(PercentLengthTest, ASelectsPercentageWidthIgnoresItsOwnMargin) {
    build("<div class='w'><select id='s' style='width:100%;margin-left:100px'><option>x</option></select></div>",
          ".w { width:600px; }");
    EXPECT_FLOAT_EQ(rect("s").width, 618.0f) << "518 is 100% of the 500px left after the margin, plus insets";
}

// The live shape, with the `<label>` at its UA default. That default was
// block until T-STYLE-UA-DISPLAY-DEFAULT-1, which made the label the input's
// containing block: one with no definite height, so `height: 100%` resolved to
// nothing and the field laid out a few px tall. `<label>` is inline now, as in
// every browser, so the containing block is the wrap and this matches the
// explicitly inline case above this section.
TEST_F(PercentLengthTest, TheSeznamSearchInputFillsItsFormInsideADefaultLabel) {
    build(
        "<form style='width:600px;height:48px'><div class='search-form__input-wrap'><label>"
        "<input id='q' class='search-form__input'></label></div></form>",
        ".search-form__input-wrap{display:block;position:static;margin:0 6rem 0 0;height:100%}"
        ".search-form__input{position:relative;left:0;top:0;border-right:none;border-radius:28px 0 0 28px;"
        "padding:0 1.5rem;width:100%;height:100%;font-size:1.125rem;line-height:1.5rem}");

    // 504 + 48 padding + the 1px left border `border-right: none` leaves, and
    // 48 + the 1px top and bottom borders, as in Chrome (it took all four
    // sides while one border-style served every side,
    // T-CSS-BORDER-STYLE-PER-SIDE-1).
    EXPECT_FLOAT_EQ(rect("q").width, 553.0f) << "about 54 is the input's probe width";
    EXPECT_FLOAT_EQ(rect("q").height, 50.0f) << "the wrap's 100% of the 48px form, plus two 1px borders";
}

// `box-sizing: border-box` with a declared size SMALLER than the padding: the
// content size floors at zero, so the box is its padding (CSS Box Sizing 3
// §3.1). seznam.cz's thumbnail frame is exactly `height: 0; padding-top:
// 56.25%` under a universal `border-box`, and it laid out zero tall because the
// declared 0 was taken as the border box. Both axes, block and replaced.
TEST_F(PercentLengthTest, ABorderBoxDeclaredSmallerThanItsPaddingIsItsPadding) {
    build("<div style='width:200px'><div id='frame'></div><div id='wide'></div><img id='img'></div>",
          "#frame { box-sizing:border-box; height:0; padding-top:50%; }"
          "#wide { box-sizing:border-box; width:0; height:5px; padding:0 10px; }"
          "#img { display:block; box-sizing:border-box; width:0; height:0; padding:4px 6px; }");

    EXPECT_FLOAT_EQ(rect("frame").height, 100.0f) << "50% of the 200px containing block";
    EXPECT_FLOAT_EQ(rect("wide").width, 20.0f);
    EXPECT_FLOAT_EQ(rect("img").width, 12.0f);
    EXPECT_FLOAT_EQ(rect("img").height, 8.0f);
}
