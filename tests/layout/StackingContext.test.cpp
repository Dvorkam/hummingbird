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

// --- T-SEZNAM-RIGHT-COLUMN-OVERLAP-1: which absolutes switch a clip off --------
//
// A static `overflow: hidden` box does not clip an absolute whose containing
// block is ABOVE it, and since one clip rectangle cannot say "all but that
// subtree" such a box declines to clip at all (T-PAINT-ABSOLUTE-ESCAPES-CLIP-1).
// The flag that decided it said "any out-of-flow box below, at any depth", so
// the clip also went for absolutes positioned against something INSIDE the box.

namespace {

struct Painted {
    Rect absolute;
    std::optional<Rect> clip;

    // How much of the box survives its clip.
    float visible_area() const {
        if (!clip.has_value()) {
            return absolute.width * absolute.height;
        }
        const float left = std::max(absolute.x, clip->x);
        const float top = std::max(absolute.y, clip->y);
        const float right = std::min(absolute.x + absolute.width, clip->x + clip->width);
        const float bottom = std::min(absolute.y + absolute.height, clip->y + clip->height);
        return std::max(0.0f, right - left) * std::max(0.0f, bottom - top);
    }
};

bool has_token(const Element& element, const std::string& attribute, const std::string& value) {
    const auto* found = element.find_attribute(attribute);
    return found && (" " + *found + " ").find(" " + value + " ") != std::string::npos;
}

// Every painted box carrying `value` as a class or as its id.
std::vector<Painted> painted_with(const PaintOrderFixture& fixture, const std::string& value) {
    std::vector<Painted> found;
    for (const auto& entry : Stacking::build_paint_order(*fixture.root, &fixture.viewport)) {
        if (entry.kind != Stacking::PaintEntry::Kind::Box || !entry.node) {
            continue;
        }
        const auto* element = dynamic_cast<const Element*>(entry.node->get_dom_node());
        if (element && (has_token(*element, "class", value) || has_token(*element, "id", value))) {
            found.push_back({entry.absolute, entry.clip});
        }
    }
    return found;
}

// The class attribute of whatever a click at this point lands on.
std::string class_hit(const PaintOrderFixture& fixture, float x, float y) {
    auto found = Hummingbird::Engine::HitTest::hit_test_z_order<std::string>(
        fixture.root.get(), Point{x, y}, fixture.viewport,
        [](const RenderObject& node, const Rect&) -> std::optional<std::string> {
            if (const auto* element = dynamic_cast<const Element*>(node.get_dom_node())) {
                if (const auto* value = element->find_attribute("class")) {
                    return *value;
                }
            }
            return std::nullopt;
        });
    return found.value_or("<none>");
}

// seznam.cz's "TV program" box as Albers rebuilt it for S064 (scratchpad
// `albers-rc-fix/clip2.html`, `clip3.html`): the page's markup, and the rules
// of the page's `<noscript>` skin verbatim. Printed on the live page: the
// `.atm-collapsible-content--with-preview` box is 482.641x0 with
// `overflow: hidden`, position static, around a 270px child of 26px rows.
const char* const kTvProgramCss =
    "html{font-size:16px}body{font:14px/19px Arial}"
    ".col{width:300px;float:left;margin-right:20px}"
    ".atm-collapsible .atm-collapsible-content{min-height:0;max-height:0;overflow:hidden;transition:max-height "
    ".25s ease-in-out 0s,opacity .25s ease-in-out 0s,visibility 0s ease-in-out .25s;visibility:hidden;opacity:0}"
    ".atm-collapsible .atm-collapsible-content--with-preview{transition-delay:0s;visibility:visible;opacity:1}"
    ".blind{position:absolute;left:-312.5rem;top:auto;width:.0625rem;height:.0625rem;overflow:hidden}"
    ".d-inline-block{display:inline-block}"
    ".position-relative{position:relative}"
    ".position-absolute{position:absolute}"
    ".text-ellipsis{overflow:hidden;text-overflow:ellipsis}"
    ".font-14{font-size:.875rem}"
    ".line-height-24{line-height:1.5rem}"
    ".mt-1{margin-top:.25rem}"
    ".mr-2{margin-right:.5rem}"
    ".mr-3{margin-right:.75rem}"
    ".gadget-container{position:relative;flex:0 0 auto}"
    ".gadget{padding-bottom:1.5rem;width:100%;line-height:1.1875rem;text-align:left}"
    ".mol-tv-program-running-item{padding-right:2.875rem;height:1.625rem}"
    ".mol-tv-program-running-item__image-wrapper{right:.25rem;top:0;width:1.625rem;height:1.625rem;background:#99f}"
    ".mol-tv-program-running-item__progress{margin-right:.4375rem;width:4rem;height:.5rem;background-color:#ddd}"
    ".mol-tv-program-running-item__progress--percent{left:0;top:0;bottom:0;background-color:#fa0}"
    ".next{background:#dfd;height:50px}";

const char* const kTvRowClasses = "mt-1 position-relative font-14 line-height-24 text-ellipsis mol-tv-program-running-item";

// A row as the page serves it: three absolutes, each positioned against the
// `relative` row or the `relative` progress bar inside it.
std::string tv_row_from_the_page(const std::string& title) {
    return std::string("<div class=\"") + kTvRowClasses +
           "\"><span class=\"d-inline-block mr-2\"><span class=\"blind\">od</span> <!-- -->19:10</span>"
           "<span class=\"d-inline-block position-relative mol-tv-program-running-item__progress\">"
           "<span class=\"position-absolute mol-tv-program-running-item__progress--percent\" style=\"width:40%\">"
           "</span></span><span class=\"mr-3 mol-tv-program-running-item__end\"><span class=\"blind\">do</span> "
           "<!-- -->20:10</span><a href=\"#\">" +
           title + "</a><span class=\"position-absolute mol-tv-program-running-item__image-wrapper\"></span></div>";
}

std::string tv_rows(const std::string& before_text, const std::string& after_text) {
    std::string rows;
    for (const char* title : {"JAG X (7)", "Udalosti", "Zazracna planeta"}) {
        rows += std::string("<div class=\"") + kTvRowClasses + "\">" + before_text + "19:10 20:10 " + title +
                after_text + "</div>";
    }
    return rows;
}

// The page's nesting around the rows (clip2.html). `outer` is the class of the
// box that is `position: relative` on the page.
std::string tv_box(const std::string& outer, const std::string& rows) {
    return "<div class=\"col\"><div class=\"" + outer +
           "\"><div class=\"animated-height\"><div class=\"gadget\"><div class=\"gadget__content\"><div>"
           "<div class=\"atm-collapsible\"><input type=\"checkbox\" id=\"cA\" hidden=\"\"/>"
           "<div class=\"atm-collapsible-content atm-collapsible-content--with-preview\" style=\""
           "--collapsible-content-height:270px;--collapsible-content-preview-height:120px\"><div>" +
           rows +
           "</div></div><label for=\"cA\">Zobrazit vsechny vase stanice</label></div></div></div></div></div></div>"
           "<div class=\"next\">next box</div></div>";
}

}  // namespace

// The reported case and its three variants, all of which Chrome shows with no
// rows at all (`clip2-chrome.png`, `clip3-chrome.png`).
TEST(StackingContextTest, ACollapsedBoxClipsRowsWhoseAbsolutesArePositionedInsideIt) {
    struct Case {
        const char* name;
        std::string html;
    };
    const std::string page_rows = tv_row_from_the_page("JAG X (7)") + tv_row_from_the_page("Udalosti") +
                                  tv_row_from_the_page("Zazracna planeta");
    const std::vector<Case> cases = {
        {"A: the page", tv_box("gadget-container", page_rows)},
        {"B: no positioned ancestor", tv_box("x", page_rows)},
        {"F: plain relative rows, one .blind absolute each",
         tv_box("gadget-container", tv_rows("<span class=\"blind\">od</span>", ""))},
        {"G: plain relative rows, the absolute logo in each",
         tv_box("gadget-container",
                tv_rows("", "<span class=\"position-absolute mol-tv-program-running-item__image-wrapper\"></span>"))},
    };
    for (const auto& test_case : cases) {
        SCOPED_TRACE(test_case.name);
        PaintOrderFixture fixture;
        fixture.build(test_case.html, kTvProgramCss);

        for (const auto& row : painted_with(fixture, "mol-tv-program-running-item")) {
            EXPECT_FLOAT_EQ(row.visible_area(), 0.0f) << "a row of the collapsed list is painted";
        }
        for (const auto& logo : painted_with(fixture, "mol-tv-program-running-item__image-wrapper")) {
            EXPECT_FLOAT_EQ(logo.visible_area(), 0.0f) << "a row's logo is painted";
        }
        // And what the reader saw: the rows lay over the box that follows.
        const auto next = painted_with(fixture, "next");
        ASSERT_EQ(next.size(), 1u);
        EXPECT_EQ(class_hit(fixture, next[0].absolute.x + 150.0f, next[0].absolute.y + 25.0f), "next")
            << "a click on the next box lands on a hidden row";
    }
}

// What must NOT change: an absolute whose containing block is above the static
// clipping box is not clipped by it.
TEST(StackingContextTest, AnAbsoluteThatEscapesAStaticClipStillPaints) {
    PaintOrderFixture fixture;
    fixture.build("<div id='rel'><div id='clipper'><div id='escapee'></div></div></div>",
                  "#rel { position: relative; width: 200px; } "
                  "#clipper { overflow: hidden; height: 20px; } "
                  "#escapee { position: absolute; top: 50px; left: 0; width: 50px; height: 50px; }");
    const auto escapee = painted_with(fixture, "escapee");
    ASSERT_EQ(escapee.size(), 1u);
    EXPECT_FLOAT_EQ(escapee[0].visible_area(), 2500.0f);
    EXPECT_EQ(fixture.hit(10.0f, 60.0f), "escapee");
}

// The decision is made per clipping box, against where each absolute's
// containing block is.
TEST(StackingContextTest, AnAbsoluteEscapesOnlyTheClipsBelowItsContainingBlock) {
    // The containing block (`#rel`) is inside the clipping box: clipped.
    {
        PaintOrderFixture fixture;
        fixture.build("<div id='clipper'><div id='rel'><div id='inside'></div></div></div>",
                      "#clipper { overflow: hidden; width: 200px; height: 20px; } "
                      "#rel { position: relative; } "
                      "#inside { position: absolute; top: 50px; left: 0; width: 50px; height: 50px; }");
        for (const auto& inside : painted_with(fixture, "inside")) {
            EXPECT_FLOAT_EQ(inside.visible_area(), 0.0f);
        }
        EXPECT_NE(fixture.hit(10.0f, 60.0f), "inside");
    }
    // Two clipping boxes with the containing block between them: the inner one
    // lets the absolute out, the outer one cuts it at 80px.
    {
        PaintOrderFixture fixture;
        fixture.build("<div id='outer'><div id='rel'><div id='inner'><div id='box'></div></div></div></div>",
                      "#outer { overflow: hidden; width: 200px; height: 80px; } "
                      "#rel { position: relative; } "
                      "#inner { overflow: hidden; height: 20px; } "
                      "#box { position: absolute; top: 50px; left: 0; width: 50px; height: 50px; }");
        const auto box = painted_with(fixture, "box");
        ASSERT_EQ(box.size(), 1u);
        EXPECT_FLOAT_EQ(box[0].visible_area(), 50.0f * 30.0f);
        EXPECT_EQ(fixture.hit(10.0f, 60.0f), "box");
        EXPECT_NE(fixture.hit(10.0f, 90.0f), "box");
    }
}

// A fixed box leaves every ancestor clip by its own rule, so holding one is no
// reason for a box to stop clipping the rest of its content.
TEST(StackingContextTest, AFixedDescendantDoesNotSwitchAClipOff) {
    PaintOrderFixture fixture;
    fixture.build("<div id='clipper'><div id='pinned'></div><div id='tall'></div></div>",
                  "#clipper { overflow: hidden; width: 200px; height: 20px; } "
                  "#pinned { position: fixed; top: 400px; left: 0; width: 50px; height: 50px; } "
                  "#tall { height: 300px; }");
    EXPECT_EQ(fixture.hit(10.0f, 410.0f), "pinned");
    EXPECT_NE(fixture.hit(10.0f, 200.0f), "tall") << "the in-flow overflow is no longer clipped";
    const auto tall = painted_with(fixture, "tall");
    ASSERT_EQ(tall.size(), 1u);
    EXPECT_FLOAT_EQ(tall[0].visible_area(), 200.0f * 20.0f);
}
