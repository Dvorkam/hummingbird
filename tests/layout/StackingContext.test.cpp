// Story 10.3.1 — CSS 2.1 Appendix E painting order.
//
// Every test here asserts on the ORDER of the built list, because the order is
// the whole feature: a z-index that sorts correctly but paints in the wrong pass
// is indistinguishable from a z-index that does nothing. Ids are read out of the
// list in sequence and compared by index, which is the same thing the eye does
// with overlapping boxes and the same thing hit-testing does in reverse.

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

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

constexpr float kViewportWidth = 800.0f;
constexpr float kViewportHeight = 600.0f;

// A real document through the real parser: the paint order is decided by the box
// tree the pipeline actually builds, so a hand-assembled DOM would be testing a
// tree the browser never sees.
struct PaintOrderFixture {
    Hummingbird::Core::ArenaAllocator arena{32768, 16};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, kViewportWidth, kViewportHeight};

    void build(const std::string& body_html, const std::string& css) {
        const std::string html = "<html><body>" + body_html + "</body></html>";
        Hummingbird::Html::Parser parser(arena, html);
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);

        // Zeroed margins keep every box where the test put it; the default
        // body margin would shift boxes out from under the coordinates the
        // hit-test cases probe.
        Parser css_parser("html, body, div, p, span { margin: 0; padding: 0; } " + css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());

        TreeBuilder builder;
        root = builder.build(dom.get());
        root->layout(context, viewport);
        // Absolutely-positioned boxes get their coordinates here, not from
        // layout. Without this every `position: absolute` case sits at the
        // origin with no size and is culled before paint order matters.
        Positioning::apply_positioning(*root, context, viewport);
    }

    // The ids of the boxes that get painted, back to front. Boxes without an id
    // are skipped so a test reads as the sequence it cares about.
    std::vector<std::string> painted_ids() const {
        std::vector<std::string> ids;
        for (const auto& entry : Stacking::build_paint_order(*root, &viewport)) {
            if (entry.kind != Stacking::PaintEntry::Kind::Box || !entry.node) {
                continue;
            }
            if (const auto* element = dynamic_cast<const Element*>(entry.node->get_dom_node())) {
                if (const auto* id = element->find_attribute("id")) {
                    ids.push_back(*id);
                }
            }
        }
        return ids;
    }

    // Position of `id` in the paint order; -1 when it was not painted at all.
    int index_of(const std::string& id) const {
        const auto ids = painted_ids();
        const auto it = std::find(ids.begin(), ids.end(), id);
        return it == ids.end() ? -1 : static_cast<int>(it - ids.begin());
    }

    std::string hit(float x, float y) const {
        auto found = Hummingbird::Engine::HitTest::hit_test_z_order<std::string>(
            root.get(), Point{x, y}, viewport,
            [](const RenderObject& node, const Rect&) -> std::optional<std::string> {
                if (const auto* element = dynamic_cast<const Element*>(node.get_dom_node())) {
                    if (const auto* id = element->find_attribute("id")) {
                        return *id;
                    }
                }
                return std::nullopt;
            });
        return found.value_or("<none>");
    }
};

// Boxes stacked on the same spot, so paint order is the only thing separating
// them and the topmost one is also the one a click resolves to.
const char* kOverlap = "#a, #b, #c { position: absolute; top: 0; left: 0; width: 100px; height: 100px; } ";

}  // namespace

// --- step 7: positive z-index -----------------------------------------------

TEST(StackingContextTest, HigherZIndexPaintsLater) {
    PaintOrderFixture fixture;
    fixture.build("<div id='a'></div><div id='b'></div>",
                  std::string(kOverlap) + "#a { z-index: 5; } #b { z-index: 1; }");

    EXPECT_GT(fixture.index_of("a"), fixture.index_of("b")) << "z-index 5 must paint above z-index 1";
    EXPECT_EQ(fixture.hit(50.0f, 50.0f), "a") << "the click must land on the box that is drawn on top";
}

// The tie-break. Two elements that name the same z-index are separated only by
// document order, which is what a stack of same-z overlays relies on.
TEST(StackingContextTest, EqualZIndexKeepsDocumentOrder) {
    PaintOrderFixture fixture;
    fixture.build("<div id='a'></div><div id='b'></div>",
                  std::string(kOverlap) + "#a { z-index: 2; } #b { z-index: 2; }");

    EXPECT_LT(fixture.index_of("a"), fixture.index_of("b"));
    EXPECT_EQ(fixture.hit(50.0f, 50.0f), "b");
}

// --- step 2: negative z-index ------------------------------------------------

// The classic case, and the one the sibling sort could not express at all: the
// child hoists to the nearest stacking context (here the root) and lands in step
// 2, which is BEFORE the parent's own background in step 3.
TEST(StackingContextTest, NegativeZIndexPaintsBehindAnUnpositionedParentsBackground) {
    PaintOrderFixture fixture;
    fixture.build("<div id='parent'><div id='child'></div></div>",
                  "#parent { width: 200px; height: 200px; background: white; } "
                  "#child { position: relative; z-index: -1; width: 100px; height: 100px; }");

    ASSERT_GE(fixture.index_of("child"), 0) << "the child was not painted at all";
    EXPECT_LT(fixture.index_of("child"), fixture.index_of("parent"))
        << "a z-index:-1 child must paint behind its parent's background";
}

// --- z-index: auto is not z-index: 0 -----------------------------------------

// `position: relative` with no z-index does NOT establish a context, so the
// z-index:1 inside it is sorted against the OUTER elements — where 1 loses to 2.
// Conflating auto with 0 walls the inner element off and lets it win, which is
// the single most common way a z-index implementation goes wrong.
TEST(StackingContextTest, ZIndexAutoDoesNotTrapDescendantsInItsOwnContext) {
    PaintOrderFixture fixture;
    fixture.build("<div id='auto'><div id='inner'></div></div><div id='sibling'></div>",
                  "#auto { position: relative; width: 200px; height: 200px; } "
                  "#inner { position: absolute; top: 0; left: 0; z-index: 1; width: 100px; height: 100px; } "
                  "#sibling { position: absolute; top: 0; left: 0; z-index: 2; width: 100px; height: 100px; }");

    EXPECT_LT(fixture.index_of("inner"), fixture.index_of("sibling"))
        << "z-index:1 nested in a z-index:auto parent must not jump above an outer z-index:2";
    EXPECT_EQ(fixture.hit(50.0f, 50.0f), "sibling");
}

// The counterpart: naming z-index: 0 DOES establish a context, so the same inner
// element is now sealed inside it and cannot outrank the outer sibling however
// large its z-index is.
TEST(StackingContextTest, ZIndexZeroSealsItsDescendants) {
    PaintOrderFixture fixture;
    fixture.build("<div id='ctx'><div id='inner'></div></div><div id='sibling'></div>",
                  "#ctx { position: relative; z-index: 0; width: 200px; height: 200px; } "
                  "#inner { position: absolute; top: 0; left: 0; z-index: 99; width: 100px; height: 100px; } "
                  "#sibling { position: absolute; top: 0; left: 0; z-index: 1; width: 100px; height: 100px; }");

    EXPECT_LT(fixture.index_of("inner"), fixture.index_of("sibling"))
        << "z-index:99 inside a z-index:0 context must still lose to the context's own sibling";
}

// --- step 6: positioned, z-index auto ---------------------------------------

// A positioned box paints above ALL non-positioned content in its stacking
// context, not merely above the content that precedes it in the document. This
// is the rule that makes "position: relative to bring it forward" work.
TEST(StackingContextTest, PositionedContentPaintsAboveEveryInFlowBox) {
    PaintOrderFixture fixture;
    fixture.build("<div id='floaty'></div><div id='later'></div>",
                  "#floaty { position: relative; width: 100px; height: 100px; } "
                  "#later { width: 100px; height: 100px; }");

    EXPECT_GT(fixture.index_of("floaty"), fixture.index_of("later"))
        << "a positioned box must paint above an in-flow box that follows it";
}

// --- steps 3-5: block backgrounds, then floats, then inline content ----------

// Text belongs above every block background in its stacking context. In tree
// order the second block's background would cover the first block's text, which
// is exactly the artefact Appendix E's split exists to prevent.
TEST(StackingContextTest, InlineContentPaintsAboveEveryBlockBackground) {
    PaintOrderFixture fixture;
    fixture.build("<p id='first'><span id='text'>hello</span></p><div id='second'></div>",
                  "#first { width: 200px; height: 40px; } "
                  "#second { width: 200px; height: 40px; background: white; }");

    ASSERT_GE(fixture.index_of("text"), 0);
    EXPECT_GT(fixture.index_of("text"), fixture.index_of("second"))
        << "inline content must paint after every block background in its context";
}

// A float sits between the two: above block backgrounds, below inline content.
TEST(StackingContextTest, FloatsPaintBetweenBlockBackgroundsAndInlineContent) {
    PaintOrderFixture fixture;
    fixture.build("<div id='floated'></div><p id='block'><span id='text'>hello</span></p>",
                  "#floated { float: left; width: 50px; height: 50px; } "
                  "#block { width: 200px; height: 40px; }");

    EXPECT_GT(fixture.index_of("floated"), fixture.index_of("block"))
        << "a float must paint above block backgrounds";
    EXPECT_LT(fixture.index_of("floated"), fixture.index_of("text"))
        << "a float must paint below inline content";
}

// --- stacking contexts made by things other than z-index ---------------------

TEST(StackingContextTest, OpacityAndTransformEstablishContextsWithoutLiftingTheBox) {
    using Style = Hummingbird::Css::ComputedStyle;
    Style plain;
    EXPECT_FALSE(Stacking::establishes_stacking_context(&plain));

    Style transparent;
    transparent.opacity = 0.5f;
    EXPECT_TRUE(Stacking::establishes_stacking_context(&transparent));

    Style moved;
    moved.transform_has_translate = true;
    EXPECT_TRUE(Stacking::establishes_stacking_context(&moved));

    // Positioned, but `z-index: auto` — the case that must NOT be a context.
    Style relative;
    relative.position = Style::Position::Relative;
    EXPECT_FALSE(Stacking::establishes_stacking_context(&relative));

    relative.z_index = 0;
    EXPECT_TRUE(Stacking::establishes_stacking_context(&relative));
}

// An opacity group is atomic but stays where it was: it must not be hoisted
// above in-flow content the way a positioned box is.
TEST(StackingContextTest, AnOpacityGroupPaintsInPlace) {
    PaintOrderFixture fixture;
    fixture.build("<div id='faded'></div><div id='after'></div>",
                  "#faded { opacity: 0.5; width: 100px; height: 100px; } "
                  "#after { width: 100px; height: 100px; }");

    EXPECT_LT(fixture.index_of("faded"), fixture.index_of("after"))
        << "opacity must not lift a box out of the flow";
}

// Opacity multiplies down the ancestor chain, and the entry carries the product
// rather than a stack the painter has to keep balanced.
TEST(StackingContextTest, NestedOpacityMultipliesOntoTheEntry) {
    PaintOrderFixture fixture;
    fixture.build("<div id='outer'><div id='inner'></div></div>",
                  "#outer { opacity: 0.5; width: 100px; height: 100px; } "
                  "#inner { opacity: 0.5; width: 50px; height: 50px; }");

    float inner_alpha = -1.0f;
    for (const auto& entry : Stacking::build_paint_order(*fixture.root, &fixture.viewport)) {
        if (const auto* element = dynamic_cast<const Element*>(entry.node->get_dom_node())) {
            if (const auto* id = element->find_attribute("id"); id && *id == "inner") {
                inner_alpha = entry.alpha;
            }
        }
    }
    EXPECT_FLOAT_EQ(inner_alpha, 0.25f);
}

// --- hit-testing walks the same list -----------------------------------------

// Paint and hit-test agreement is the property this rewrite buys, so it gets an
// assertion of its own: whatever the list says is last under the point is what a
// click resolves to, with no separate traversal to drift out of step.
TEST(StackingContextTest, TheTopmostPaintedBoxIsTheOneHit) {
    PaintOrderFixture fixture;
    fixture.build("<div id='under'></div><div id='over'></div>",
                  "#under, #over { position: absolute; top: 0; left: 0; width: 100px; height: 100px; } "
                  "#under { z-index: 1; } #over { z-index: 3; }");

    const auto ids = fixture.painted_ids();
    std::string topmost;
    for (const auto& id : ids) {
        if (id == "under" || id == "over") {
            topmost = id;
        }
    }
    EXPECT_EQ(topmost, "over");
    EXPECT_EQ(fixture.hit(50.0f, 50.0f), topmost);
}

// A hoisted box must carry the clip its DOM ancestors imposed. It is painted
// nowhere near them, so nothing else can apply it — and a positioned box
// escaping a scroll container's clip is how content ends up drawn outside the
// pane it lives in.
TEST(StackingContextTest, AHoistedBoxKeepsItsAncestorsClip) {
    PaintOrderFixture fixture;
    fixture.build("<div id='pane'><div id='tall'></div></div>",
                  "#pane { overflow: hidden; width: 200px; height: 100px; } "
                  "#tall { position: relative; z-index: 4; width: 100px; height: 400px; }");

    std::optional<Rect> clip;
    for (const auto& entry : Stacking::build_paint_order(*fixture.root, &fixture.viewport)) {
        if (const auto* element = dynamic_cast<const Element*>(entry.node->get_dom_node())) {
            if (const auto* id = element->find_attribute("id"); id && *id == "tall") {
                clip = entry.clip;
            }
        }
    }
    ASSERT_TRUE(clip.has_value()) << "the hoisted box escaped its container's clip entirely";
    EXPECT_FLOAT_EQ(clip->height, 100.0f) << "the clip must be the pane, not the box";

    // And the same clip is what stops a click landing on the part scrolled out
    // of sight.
    EXPECT_NE(fixture.hit(50.0f, 300.0f), "tall") << "clipped-away content must not be clickable";
}

// --- the demo page's own cards ------------------------------------------------
//
// example.dev/m10 is the acceptance case a person actually looks at, so its
// markup is pinned here verbatim. These went in after the demo shipped LOOKING
// broken while every test above passed: the page is written with `style="..."`
// attributes, and the engine did not support them at all, so the cards were
// rendering with no z-index, no position and no size. The ordering was right the
// whole time and nothing here could tell. A demo that exercises a path the
// suite does not is a demo that can only be checked by eye.

namespace {
// The demo's stylesheet, trimmed to what decides geometry and layering.
const char* kDemoCss =
    ".stage { height: 150px; position: relative; background-color: #eef1f8; } "
    ".sq { position: absolute; height: 90px; width: 90px; } "
    ".red { background-color: #c1121f; left: 20px; top: 20px; } "
    ".green { background-color: #2a9d3f; left: 60px; top: 40px; } "
    ".blue { background-color: #1b5fbf; left: 100px; top: 20px; }";
}  // namespace

TEST(StackingContextDemoTest, CardOneSortsThreeSquaresByZIndex) {
    PaintOrderFixture fixture;
    fixture.build(
        "<div class='stage'><div class='sq blue' id='blue' style='z-index: 3'>b</div>"
        "<div class='sq green' id='green' style='z-index: 2'>g</div>"
        "<div class='sq red' id='red' style='z-index: 1'>r</div></div>",
        kDemoCss);

    EXPECT_EQ(fixture.painted_ids(), (std::vector<std::string>{"red", "green", "blue"}))
        << "the squares must layer by z-index, not by the order they are written in";
}

TEST(StackingContextDemoTest, CardThreeHidesANegativeZIndexBehindItsPanel) {
    PaintOrderFixture fixture;
    fixture.build(
        "<div class='stage'>"
        "<div id='panel' style='background-color: #ffffff; height: 110px; margin: 20px;'>"
        "<div class='sq red' id='red' style='z-index: -1; left: 60px; top: 40px;'>hidden</div>"
        "<p id='ptext'>covered</p></div></div>",
        kDemoCss);

    EXPECT_LT(fixture.index_of("red"), fixture.index_of("panel"))
        << "the square must hoist past its static panel and paint behind that panel's background";
}

// The pair the demo shows side by side, which is the clearest statement of the
// rule: one declaration on the WRAPPER decides which square wins, and the two
// halves must disagree or the demo proves nothing.
TEST(StackingContextDemoTest, CardFourTurnsOnWhetherTheWrapperNamesAZIndex) {
    const char* markup_head = "<div class='stage'><div id='wrap' style='position: relative;";
    const char* markup_tail =
        "'><div class='sq green' id='green' style='z-index: 9'>g</div></div>"
        "<div class='sq blue' id='blue' style='z-index: 2'>b</div></div>";
    {
        // z-index: auto — green's 9 competes with blue's 2 and wins.
        PaintOrderFixture fixture;
        fixture.build(std::string(markup_head) + markup_tail, kDemoCss);
        EXPECT_GT(fixture.index_of("green"), fixture.index_of("blue"));
    }
    {
        // z-index: 0 — the wrapper is now a context, so green is sealed inside it
        // and the whole wrapper sorts at 0, below blue's 2.
        PaintOrderFixture fixture;
        fixture.build(std::string(markup_head) + " z-index: 0;" + markup_tail, kDemoCss);
        EXPECT_LT(fixture.index_of("green"), fixture.index_of("blue"));
    }
}

TEST(StackingContextDemoTest, CardFiveLiftsARelativeBoxAboveALaterBlock) {
    PaintOrderFixture fixture;
    fixture.build(
        "<div id='outer' style='height: 90px; position: relative;'>"
        "<div id='tinted' style='background-color: #fca311; height: 60px; left: 30px; position: relative;"
        " top: 20px; width: 200px;'>rel</div>"
        "<div id='plain' style='background-color: #9aa7bd; height: 60px; margin-top: -50px;"
        " margin-left: 120px; width: 200px;'>later</div></div>",
        "");

    EXPECT_GT(fixture.index_of("tinted"), fixture.index_of("plain"))
        << "position:relative alone must lift the box above an in-flow block written after it";
    // And the boxes have to overlap, or the ordering above is unobservable.
    EXPECT_TRUE(rect_intersects(Rect{30, 20, 200, 60}, Rect{120, 60, 200, 60}));
}

// A box may be culled only when nothing it COVERS is on screen, and a box covers
// its descendants' overflow as well as its own border box. A `height: 0`
// wrapper around visible content is an ordinary way to write a collapsing
// panel; its own rect has no area, so testing that rect alone against the
// viewport dropped the wrapper AND every descendant from painting.
TEST(StackingContextTest, AZeroHeightBoxStillPaintsTheContentThatOverflowsIt) {
    PaintOrderFixture fixture;
    fixture.build("<div id='wrap'><div id='kid'>visible</div></div>", "#wrap { height: 0; } #kid { height: 40px; }");
    EXPECT_GE(fixture.index_of("kid"), 0) << "the overflowing child was culled with its zero-height parent";
    EXPECT_EQ(fixture.hit(10.0f, 20.0f), "kid") << "and a click on it found nothing";
}

// The other direction: a box scrolled clean off the top still drops, subtree
// and all, once nothing under it reaches the screen either.
TEST(StackingContextTest, ABoxWhoseOverflowIsAlsoOffScreenIsStillCulled) {
    PaintOrderFixture fixture;
    fixture.build("<div id='spacer'></div><div id='gone'><div id='kid'>x</div></div>",
                  "#spacer { height: 2000px; } #gone { height: 0; } #kid { height: 40px; }");
    EXPECT_EQ(fixture.index_of("kid"), -1) << "a subtree entirely below the viewport was painted";
}
