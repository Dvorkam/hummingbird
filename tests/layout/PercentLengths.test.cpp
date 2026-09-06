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
        root->layout(context, viewport);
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

// A percentage padding is live: it re-resolves when the containing block
// changes width, which is the entire reason a page uses one.
TEST_F(PercentLengthTest, TheReservedHeightFollowsTheContainingBlockAcrossAReflow) {
    build("<div id='column'><div id='frame'></div></div>", "#column { width:588px; } #frame { padding-top:56.25%; }");
    ASSERT_FLOAT_EQ(rect("frame").height, 330.75f);

    viewport.width = 300;
    root->layout(context, viewport);
    Positioning::apply_positioning(*root, context, viewport);
    // The column is still 588px wide -- an authored width does not follow the
    // viewport -- so the reserved height must not move either.
    EXPECT_FLOAT_EQ(rect("frame").height, 330.75f) << "a narrower viewport moved a box whose containing block did not";
}

// A percentage of an INDEFINITE width is not a number, and the intrinsic probe
// is not a containing block. The probe measures at a 100000px sentinel, so
// resolving `padding-top: 56.25%` against it would claim 56250px of intrinsic
// height -- the same balloon this engine has already met from three other
// directions. A percentage contributes nothing to an intrinsic pass.
TEST_F(PercentLengthTest, APercentagePaddingContributesNothingToAnIntrinsicPass) {
    // Shrink-to-fit measures its subtree at a 100000px PROBE width, then lays it
    // out again at the width it chose. A percentage resolved against the probe
    // makes `padding-left: 50%` into 50000px of measured width -- the same
    // balloon this engine has already met from three other directions.
    // Horizontal, because the vertical answer is recomputed by the second pass
    // and so cannot show the bug; the measured WIDTH is what survives.
    build("<div id='column'><span id='shrink'>x</span></div>",
          "#column { width:400px; } #shrink { display:inline-block; padding-left:50%; }");
    EXPECT_LT(rect("shrink").width, 1000.0f)
        << "the shrink-to-fit box measured " << rect("shrink").width
        << "px wide; 50000 means the percentage resolved against the intrinsic probe width";
}

// A padding declaration replaces whatever the last one left, in BOTH
// directions. The px and the percentage are stored apart, so an applier that
// writes only its own half leaves the other standing and the two add up: a
// `padding-top: 4px` after a `padding-top: 50%` would be 4px PLUS half the
// column. The shorthand carries a percentage to all four sides the same way.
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

// A margin is measured from the containing block, and a percentage one has to
// follow it across a reflow exactly as a percentage padding does.
TEST_F(PercentLengthTest, APercentageMarginFollowsTheContainingBlockAcrossAReflow) {
    build("<div id='column'><div id='box'>x</div></div>", "#column { width:400px; } #box { margin-left:25%; }");
    ASSERT_FLOAT_EQ(rect("box").x, 100.0f);
    viewport.width = 300;
    root->layout(context, viewport);
    Positioning::apply_positioning(*root, context, viewport);
    EXPECT_FLOAT_EQ(rect("box").x, 100.0f) << "a narrower viewport moved a box whose containing block did not";
}
