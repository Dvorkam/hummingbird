#include "test_utils/LayoutInvariants.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "html/HtmlParser.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "layout/replaced/RenderImage.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::Layout;

// Story 10.11.3: fixtures built from REAL page markup, checked against
// tree-wide invariants rather than against specific numbers.
//
// The fixtures matter because real markup combines declarations hand-written
// ones do not — a `width: 100%` table holding a `width: 1%` cell beside a
// `width: 100%` cell, with an unwrappable inline list inside. Every one of the
// width-family defects needed exactly that combination, which is why they were
// all found by browsing and none by the suite.
//
// The invariants matter more. A wrong number needs someone to have predicted
// it; a balloon violates a property, and a property catches the case nobody
// thought to write down.
namespace {

struct PageFixture {
    Hummingbird::Core::ArenaAllocator arena{1 << 22, 32};
    Hummingbird::Test::TestGraphicsContext context;
    std::string source;  // outlives the parser: Tokenizer borrows a view over it
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, 1024, 712};

    void build(const std::string& body_html, const std::string& css) {
        source = "<html><body>" + body_html + "</body></html>";
        Hummingbird::Html::Parser parser(arena, source);
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);

        Parser css_parser("html, body { margin: 0; padding: 0; } " + css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());

        TreeBuilder builder;
        root = builder.build(dom.get());
        ASSERT_NE(root, nullptr);
        root->layout(context, viewport);
        Positioning::apply_positioning(*root, context, viewport);
    }
};

// Wikipedia's navbox: the shape behind T-LAYOUT-TABLE-CELL-DOUBLE-WIDTH-1,
// T-LAYOUT-ALIGN-INFLATES-INTRINSIC-1 and the percent-hint-as-floor defect. A
// `width: 1%` right-aligned group label beside a `width: 100%` list cell, with
// an unwrappable run of links inside it.
const char* kNavboxHtml = R"HTML(
<table class="navbox"><tbody>
  <tr><th class="navbox-title" colspan="2">Adele</th></tr>
  <tr>
    <th class="navbox-group">Studio albums</th>
    <td class="navbox-list"><div class="hlist"><ul>
      <li><a href="/19">19</a></li><li><a href="/21">21</a></li>
      <li><a href="/25">25</a></li><li><a href="/30">30</a></li>
    </ul></div></td>
  </tr>
  <tr>
    <th class="navbox-group">Singles</th>
    <td class="navbox-list"><div class="hlist"><ul>
      <li><a href="/a">Chasing Pavements</a></li><li><a href="/b">Rolling in the Deep</a></li>
      <li><a href="/c">Someone Like You</a></li><li><a href="/d">Set Fire to the Rain</a></li>
      <li><a href="/e">Hello</a></li><li><a href="/f">Easy on Me</a></li>
    </ul></div></td>
  </tr>
</tbody></table>
)HTML";

const char* kNavboxCss = R"CSS(
  table, tbody, tr, th, td, div, ul, li, a { margin: 0; padding: 0; }
  .navbox { width: 100%; border-spacing: 0; }
  .navbox-title { text-align: center; }
  .navbox-group { width: 1%; text-align: right; padding: 0 10px; white-space: nowrap; }
  .navbox-list { width: 100%; padding: 0 6px; text-align: left; }
  .hlist ul { list-style: none; }
  .hlist li { display: inline-block; padding: 0 8px; }
)CSS";

// Hacker News' comment tree: a deeply nested, border-less table whose cells
// carry indentation images. The shape behind T-LAYOUT-TABLE-INTRINSIC-BLOCK-1
// and the original ~22000px `<td>`.
const char* kCommentTableHtml = R"HTML(
<table class="comment-tree"><tbody>
  <tr class="comtr"><td>
    <table><tbody><tr>
      <td class="ind"><img src="s.gif" width="0"></td>
      <td class="votelinks"><a href="#">vote</a></td>
      <td class="default"><div class="comment">A first comment with a fair amount of text in it.</div></td>
    </tr></tbody></table>
  </td></tr>
  <tr class="comtr"><td>
    <table><tbody><tr>
      <td class="ind"><img src="s.gif" width="40"></td>
      <td class="votelinks"><a href="#">vote</a></td>
      <td class="default"><div class="comment">A reply, indented, also with text that has to wrap somewhere sensible.</div></td>
    </tr></tbody></table>
  </td></tr>
</tbody></table>
)HTML";

const char* kCommentTableCss = R"CSS(
  table, tbody, tr, td, div, a, img { margin: 0; padding: 0; }
  .comment-tree { width: 100%; }
  .ind { width: 1%; }
  .votelinks { width: 1%; vertical-align: top; }
  .default { width: 100%; }
  .comment { font-size: 13px; }
)CSS";

RenderObject* find_first_div(RenderObject* node) {
    if (!node) return nullptr;
    if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node())) {
        if (element->get_tag_name() == "div") return node;
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = find_first_div(child.get())) return found;
    }
    return nullptr;
}

RenderObject* page_by_class(const PageFixture& fixture, std::string_view wanted) {
    RenderObject* found = nullptr;
    std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
        if (!node || found) return;
        if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node())) {
            if (const auto* value = element->find_attribute("class")) {
                if (std::string(*value).find(std::string(wanted)) != std::string::npos) {
                    found = node;
                    return;
                }
            }
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(fixture.root.get());
    return found;
}

}  // namespace

TEST(LayoutInvariantsTest, AWikipediaNavboxSatisfiesEveryInvariant) {
    PageFixture fixture;
    fixture.build(kNavboxHtml, kNavboxCss);
    EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
}

TEST(LayoutInvariantsTest, AHackerNewsCommentTreeSatisfiesEveryInvariant) {
    PageFixture fixture;
    fixture.build(kCommentTableHtml, kCommentTableCss);
    EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
}

// A shrink-to-fit column of lists — the old.reddit footer shape that produced
// six `<li>` rects at 99969px (T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1).
TEST(LayoutInvariantsTest, AnInlineBlockColumnSatisfiesEveryInvariant) {
    PageFixture fixture;
    fixture.build(
        "<div class='footer'>"
        "<div class='col'><ul><li>Alpha</li><li>A rather longer entry</li></ul></div>"
        "<div class='col'><ul><li>Short</li></ul></div>"
        "</div>",
        "div, ul, li { margin: 0; padding: 0; } .col { display: inline-block; vertical-align: top; padding: 0 10px; }"
        " ul { padding-left: 18px; }");
    EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
}

// --- the invariants must FAIL on the defects they were written for ------------
//
// A check that has never failed is a check nobody has tested. These reproduce
// the two shapes that reached users, using markup rather than by reverting the
// engine, so they keep working as the engine changes.

// The balloon: a box far wider than the document with no explicit width. Built
// by hand here because the engine no longer produces one — which is the point.
TEST(LayoutInvariantsTest, TheWidthInvariantCatchesABalloon) {
    PageFixture fixture;
    fixture.build("<div id='wide'>x</div>", "div { margin: 0; padding: 0; }");
    auto* wide = find_first_div(fixture.root.get());
    ASSERT_NE(wide, nullptr);
    // 99969px is the exact width six old.reddit <li> elements had: the 100000px
    // measurement probe minus 31px of ancestor insets.
    Rect ballooned = wide->get_rect();
    ballooned.width = 99969.0f;
    wide->set_rect(ballooned);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    ASSERT_EQ(violations.size(), 1u) << Hummingbird::Test::describe(violations);
    EXPECT_EQ(violations[0].invariant, "box wider than the document");
}

// The unreachable box: y far above the document origin, the shape of
// `.mw-page-container` at -11994 (T-LAYOUT-WIKIPEDIA-CONTAINER-1).
TEST(LayoutInvariantsTest, TheOriginInvariantCatchesAnUnreachableBox) {
    PageFixture fixture;
    fixture.build("<div id='lifted'>x</div>", "div { margin: 0; padding: 0; }");
    auto* lifted = find_first_div(fixture.root.get());
    ASSERT_NE(lifted, nullptr);
    Rect raised = lifted->get_rect();
    raised.y = -11994.0f;
    lifted->set_rect(raised);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    ASSERT_EQ(violations.size(), 1u) << Hummingbird::Test::describe(violations);
    EXPECT_EQ(violations[0].invariant, "box above document origin");
}

// The visually-hidden idiom: `position: absolute` with a large negative offset
// keeps content for screen readers while removing it from sight. It is correct,
// it is everywhere, and the origin check fired on it 167 times in a single
// novinky.cz load before out-of-flow boxes were exempted.
//
// The distinction that makes the invariant work: an out-of-flow box is placed
// exactly where the author asked, while an IN-FLOW box is placed by the flow —
// so only the second landing far above the origin means something went wrong.
TEST(LayoutInvariantsTest, TheOriginInvariantIgnoresDeliberatelyOffscreenBoxes) {
    PageFixture fixture;
    fixture.build("<div id='host'><h6 id='sr-only'>Navigation</h6></div>",
                  "div, h6 { margin: 0; padding: 0; } #host { position: relative; }"
                  " #sr-only { position: absolute; top: -9999px; }");
    EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport)
        << "a screen-reader-only box hidden off-screen is correct layout, not a defect";
}

// ...but an IN-FLOW box that ends up there is still caught, which is the case
// the invariant exists for (all four real ones were `position: relative`).
TEST(LayoutInvariantsTest, TheOriginInvariantStillCatchesADisplacedInFlowBox) {
    PageFixture fixture;
    fixture.build("<div id='shifted'>x</div>", "div { margin: 0; padding: 0; }");
    auto* shifted = find_first_div(fixture.root.get());
    ASSERT_NE(shifted, nullptr);
    Rect raised = shifted->get_rect();
    raised.y = -4662.0f;  // an `#accessibility-*` offset, but on a static box
    shifted->set_rect(raised);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    ASSERT_EQ(violations.size(), 1u) << Hummingbird::Test::describe(violations);
    EXPECT_EQ(violations[0].invariant, "box above document origin");
    // The message must name the position, or classifying a real log means
    // guessing — which is exactly what it cost the first time.
    EXPECT_NE(violations[0].box.find("position=static"), std::string::npos) << violations[0].box;
}

// And it must NOT fire on the other legitimate cases, or every fixture that
// opts in starts lying. A small negative offset is a real technique; an
// explicit width wider than its parent is CSS 2.1 §10.3.3 working as specified.
TEST(LayoutInvariantsTest, TheInvariantsAllowLegitimateOverflowAndSmallNegativeOffsets) {
    {
        PageFixture fixture;
        fixture.build("<div id='parent'><div id='child'>x</div></div>",
                      "div { margin: 0; padding: 0; } #parent { width: 100px; } #child { width: 4000px; }");
        EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport)
            << "an explicit width wider than its parent is legal and must not trip the net";
    }
    {
        PageFixture fixture;
        fixture.build("<div id='nudged'>x</div>", "div { margin: 0; padding: 0; } #nudged { margin-top: -1px; }");
        EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport)
            << "a 1px negative margin is border-collapsing, not a layout bug";
    }
    {
        // Overflow inside a scroll container is reachable, so it is not a balloon.
        PageFixture fixture;
        fixture.build("<div id='pane'><div id='wide'>x</div></div>",
                      "div { margin: 0; padding: 0; } #pane { width: 200px; overflow: auto; }"
                      " #wide { width: 4000px; }");
        EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
    }
}

// The blanket-exemption trap. Exempting an out-of-flow box's whole SUBTREE is
// the easy version of the accessibility fix and it is wrong: one absolutely
// positioned wrapper high in a page switches the check off for everything below
// it, which on a portal is most of the document.
//
// It shipped that way for one commit, and the tell was an inspector line
// showing a `position: relative` box at y = -5433 on seznam.cz that the checker
// had reported nothing about. Measuring from the nearest positioning origin
// keeps the accessibility case quiet without creating the hole.
TEST(LayoutInvariantsTest, ADisplacedInFlowBoxIsCaughtInsideAnAbsoluteAncestor) {
    PageFixture fixture;
    fixture.build("<div id='abs'><div id='inner'>x</div></div>",
                  "div { margin: 0; padding: 0; } #abs { position: absolute; top: 100px; }");

    RenderObject* inner = nullptr;
    std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
        if (!node || inner) return;
        if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node())) {
            if (const auto* id = element->find_attribute("id"); id && *id == "inner") {
                inner = node;
                return;
            }
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(fixture.root.get());
    ASSERT_NE(inner, nullptr);

    Rect displaced = inner->get_rect();
    displaced.y = -5433.0f;
    inner->set_rect(displaced);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    ASSERT_EQ(violations.size(), 1u) << Hummingbird::Test::describe(violations);
    EXPECT_EQ(violations[0].invariant, "box above document origin");
}

// The capture tool must produce something a fixture can be built FROM. Asserting
// it runs is not enough — the point is the content.
TEST(LayoutInvariantsTest, CaptureDumpsTheFailingSubtreeWithItsStyles) {
    PageFixture fixture;
    fixture.build("<div id='host'><div id='wide'>x</div></div>", "div { margin: 0; padding: 0; }");
    RenderObject* wide = nullptr;
    std::function<void(RenderObject*)> visit = [&](RenderObject* n) {
        if (!n || wide) return;
        if (const auto* e = dynamic_cast<const Hummingbird::DOM::Element*>(n->get_dom_node())) {
            if (const auto* id = e->find_attribute("id"); id && *id == "wide") {
                wide = n;
                return;
            }
        }
        for (const auto& c : n->get_children()) visit(c.get());
    };
    visit(fixture.root.get());
    ASSERT_NE(wide, nullptr);
    Rect r = wide->get_rect();
    r.width = 99969.0f;
    wide->set_rect(r);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    ASSERT_FALSE(violations.empty());
    // The violation itself must name the box and carry the chain, which is what
    // makes the capture navigable.
    EXPECT_NE(violations[0].box.find("id='wide'"), std::string::npos) << violations[0].box;
    EXPECT_NE(violations[0].detail.find("chain:"), std::string::npos) << violations[0].detail;
    EXPECT_NE(violations[0].detail.find("host"), std::string::npos)
        << "the chain must name the ancestors, or the capture has nothing to anchor to: " << violations[0].detail;
}

// The capture fires ONCE per process, so which violation it spends itself on is
// the whole of its usefulness. Aimed at the 24982px seznam.cz tag, it captured
// an unrelated zero-area `<svg>` that happened to be reported four boxes
// earlier, and the browsing session it cost bought nothing
// (T-LAYOUT-FLEX-COLUMN-SKIP-BALLOON-1).
//
// Ordered so the wanted violation is NOT first, because a fixture where the
// filter and "take the front one" agree cannot tell the two apart — which is
// exactly how the defect survived.
TEST(LayoutInvariantsTest, CaptureSelectionPicksTheInvariantBeingHunted) {
    const std::vector<Hummingbird::Test::InvariantViolation> violations = {
        {"replaced element with content laid out to zero area", "<svg>", "0x12"},
        {"replaced element with content laid out to zero area", "<svg>", "0x89"},
        {"box wider than the document", "<div id='live'>", "24982.4px"},
        {"box above document origin", "<div>", "-11994px"},
    };

    const auto* wanted = Invariants::select_violation_to_capture(violations, "wider");
    ASSERT_NE(wanted, nullptr);
    EXPECT_EQ(wanted->box, "<div id='live'>")
        << "the filter picked " << wanted->invariant << ", not the balloon it was aimed at";

    // No filter keeps the original behaviour, so an unaimed capture is unchanged.
    const auto* unfiltered = Invariants::select_violation_to_capture(violations, "");
    ASSERT_NE(unfiltered, nullptr);
    EXPECT_EQ(unfiltered->invariant, "replaced element with content laid out to zero area");

    // Nothing matching means "not in THIS layout" — the single shot has to
    // survive for a later one, so the answer is null rather than a fallback to
    // the front. A fallback would reintroduce the bug under a longer name.
    EXPECT_EQ(Invariants::select_violation_to_capture(violations, "narrower"), nullptr);
    EXPECT_EQ(Invariants::select_violation_to_capture({}, "wider"), nullptr);
}

// A violation has to name WHICH box, not just describe one.
//
// Pages are built from templates, so `describe_box` is not an identity: a card
// list yields dozens of boxes reading `<div> class='card__title'
// position=static`. The capture re-found its target by comparing that string and
// stopped at the first match, so a correctly-sized twin earlier in the tree
// could absorb the one-shot dump.
TEST(LayoutInvariantsTest, AViolationNamesTheBoxItselfNotJustItsDescription) {
    PageFixture fixture;
    // Three identical twins; only the last one is broken, so a description match
    // finds the wrong box and a pointer match finds the right one.
    fixture.build(
        "<div id='host'>"
        "<div class='card__title'>a</div><div class='card__title'>b</div><div class='card__title'>c</div>"
        "</div>",
        "div { margin: 0; padding: 0; }");

    std::vector<RenderObject*> twins;
    std::function<void(RenderObject*)> visit = [&](RenderObject* n) {
        if (!n) return;
        if (const auto* e = dynamic_cast<const Hummingbird::DOM::Element*>(n->get_dom_node())) {
            if (const auto* c = e->find_attribute("class"); c && *c == "card__title") twins.push_back(n);
        }
        for (const auto& child : n->get_children()) visit(child.get());
    };
    visit(fixture.root.get());
    ASSERT_EQ(twins.size(), 3u);

    Rect broken = twins.back()->get_rect();
    broken.width = 99969.0f;
    twins.back()->set_rect(broken);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    ASSERT_EQ(violations.size(), 1u) << Hummingbird::Test::describe(violations);
    EXPECT_EQ(violations[0].node, twins.back())
        << "the violation points at a different box than the one that violates; a capture following it would dump "
           "a correctly-sized twin and spend its single shot on it";
    // The three carry no id and the same class, so `describe_box` returns one
    // string for all of them — the pointer is what distinguishes, and a walk
    // matching on the description would stop at the first twin, which is two
    // boxes early.
    EXPECT_NE(violations[0].box.find("card__title"), std::string::npos) << violations[0].box;
    EXPECT_NE(violations[0].node, twins.front());
}

// The horizontal twin of the origin check. A user reported the Wikipedia Los
// Angeles page "exploding leftward" while the checker said nothing, because
// every invariant it had looked only at y. A 100238px box floated right in a
// 960px container lands at x = -99246, and that content is as unreachable as
// content above the origin: scrollable overflow does not extend negatively.
TEST(LayoutInvariantsTest, TheOriginInvariantCatchesABoxLeftOfTheDocument) {
    PageFixture fixture;
    fixture.build("<div id='shoved'>x</div>", "div { margin: 0; padding: 0; }");
    auto* shoved = find_first_div(fixture.root.get());
    ASSERT_NE(shoved, nullptr);
    Rect pushed = shoved->get_rect();
    pushed.x = -99246.0f;
    shoved->set_rect(pushed);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    ASSERT_EQ(violations.size(), 1u) << Hummingbird::Test::describe(violations);
    EXPECT_EQ(violations[0].invariant, "box left of document origin");
}

// And it must stay quiet for the horizontal equivalents of the legitimate
// cases: a deliberately off-screen absolute box, and a small negative margin.
TEST(LayoutInvariantsTest, TheLeftInvariantAllowsOffscreenAbsolutesAndSmallNudges) {
    {
        PageFixture fixture;
        fixture.build("<div id='host'><span id='sr'>Skip</span></div>",
                      "div, span { margin: 0; padding: 0; } #host { position: relative; }"
                      " #sr { position: absolute; left: -9999px; }");
        EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
    }
    {
        PageFixture fixture;
        fixture.build("<div id='nudged'>x</div>", "div { margin: 0; padding: 0; } #nudged { margin-left: -2px; }");
        EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
    }
}

// T-LAYOUT-TABLE-PROBE-WIDTH-1, located by per-cell tracing after six failed
// reconstructions:
//
//   CELL min-content=100079 <td class='infobox-data'> children=1
//     culprit child min=100060 rect_w=100060 <span> inline=1
//
// An inline <span> whose own rect is the probe. InlineBox::layout_impl builds
// its width from a content cursor, and a BLOCK-level child stretched to fill
// the probe puts the probe into that cursor. Metrics::intrinsic_width then
// trusts the number because the box is inline.
//
// The table grew past its declared 368px to 100238 and, floated right, landed
// at x = -99278: the leftward explosion.
TEST(LayoutInvariantsTest, AnInlineWithABlockChildDoesNotReportTheProbe) {
    PageFixture fixture;
    fixture.build(
        "<table class='infobox'><tbody><tr>"
        "<td class='infobox-data'><span class='wrap'><div class='b'>City of Angels</div></span></td>"
        "</tr></tbody></table>",
        "table, tbody, tr, td, div, span { margin: 0; padding: 0; }"
        ".infobox { width: 368px; float: right; }"
        ".infobox-data { padding: 6.4px 9.6px; }"
        ".wrap { padding: 2px; }"
        ".b { display: block; }");

    auto* table = page_by_class(fixture, "infobox");
    ASSERT_NE(table, nullptr);
    EXPECT_LT(table->get_rect().width, 1024.0f)
        << "the table grew to " << table->get_rect().width << "px past its declared 368px";
    EXPECT_GE(table->get_rect().x, 0.0f) << "a table that wide, floated right, lands off the left of the document";
    EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
}

// --- The collapse invariants ------------------------------------------------
//
// The three checks above all catch BALLOONING, because the three defects that
// motivated them were balloons. That left the opposite failure unwatched, and
// it arrived within days: a percentage basis of zero clamped `max-width: 100%`
// images to nothing, and the engine's own telemetry called the page healthy —
// `discovered image sources: 231`, `decoded_images=104`. Every image line the
// engine prints reports on fetching and decoding, the two stages that were
// never broken.
namespace {
// A `<img>` that the resource store has handed a decoded image, in a paragraph.
// The ref is what `holds_decoded_content` reads; the fixture does not need real
// pixels, because the invariant is about the box, not the bitmap.
RenderImage* first_image(RenderObject* node) {
    if (!node) return nullptr;
    if (auto* image = dynamic_cast<RenderImage*>(node)) return image;
    for (const auto& child : node->get_children()) {
        if (auto* found = first_image(child.get())) return found;
    }
    return nullptr;
}
}  // namespace

TEST(LayoutInvariantsTest, TheCollapseInvariantCatchesAZeroSizedImageThatHasPixels) {
    PageFixture fixture;
    fixture.build("<p><img src='x.png'></p>", "p, img { margin: 0; padding: 0; }");
    auto* image = first_image(fixture.root.get());
    ASSERT_NE(image, nullptr);
    image->set_image(Hummingbird::ResourceRef{1, 1});

    // The exact shape of the regression: `max-width: 100%` resolved against a
    // collapsed container, so the box is zero while the image behind it is fine.
    Rect collapsed = image->get_rect();
    collapsed.width = 0.0f;
    image->set_rect(collapsed);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    ASSERT_EQ(violations.size(), 1u) << Hummingbird::Test::describe(violations);
    EXPECT_EQ(violations[0].invariant, "replaced element with content laid out to zero area");
    // The chain is the point: a collapsed image is a symptom of an ancestor, and
    // the class name alone does not say which one.
    EXPECT_NE(violations[0].detail.find("chain:"), std::string::npos);
}

TEST(LayoutInvariantsTest, TheCollapseInvariantIgnoresAnImageThatNeverLoaded) {
    // An image with no pixels and no box is the ORDINARY case — a src that 404ed,
    // already reported by the resource layer. Firing here would bury the real
    // signal under every broken link on the page, which is how a diagnostic
    // becomes something people switch off.
    PageFixture fixture;
    fixture.build("<p><img src='missing.png'></p>", "p, img { margin: 0; padding: 0; }");
    auto* image = first_image(fixture.root.get());
    ASSERT_NE(image, nullptr);
    Rect collapsed = image->get_rect();
    collapsed.width = 0.0f;
    collapsed.height = 0.0f;
    image->set_rect(collapsed);

    EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
}

TEST(LayoutInvariantsTest, TheCollapseInvariantAllowsAnAuthorToAskForZero) {
    // `width: 0` on an image with a real src is how a tracking pixel is hidden.
    // The invariant is about a box that was given content and got no room
    // WITHOUT being asked to have none.
    PageFixture fixture;
    fixture.build("<p><img src='beacon.gif'></p>", "p { margin: 0; padding: 0; } img { width: 0; height: 0; }");
    auto* image = first_image(fixture.root.get());
    ASSERT_NE(image, nullptr);
    image->set_image(Hummingbird::ResourceRef{1, 1});

    EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
}

TEST(LayoutInvariantsTest, TheCollapseInvariantIsQuietOnAnOrdinaryImage) {
    PageFixture fixture;
    fixture.build("<p><img src='x.png'></p>", "p, img { margin: 0; padding: 0; }");
    auto* image = first_image(fixture.root.get());
    ASSERT_NE(image, nullptr);
    image->set_image(Hummingbird::ResourceRef{1, 1});
    ASSERT_GT(image->get_rect().width, 0.0f) << "the fixture itself collapsed; the no-fire case proves nothing";

    EXPECT_LAYOUT_INVARIANTS(*fixture.root, fixture.viewport);
}

// Every collapsed image is reported, not just the first. A page where one image
// broke and a page where all of them did are different diagnoses, and the COUNT
// is what separates them — which is why this check is deliberately not
// suppressed the way a displaced subtree is.
TEST(LayoutInvariantsTest, TheCollapseInvariantCountsEveryCollapsedImage) {
    PageFixture fixture;
    fixture.build("<p><img src='a.png'><img src='b.png'><img src='c.png'></p>", "p, img { margin: 0; padding: 0; }");

    int collapsed = 0;
    std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
        if (!node) return;
        if (auto* image = dynamic_cast<RenderImage*>(node)) {
            image->set_image(Hummingbird::ResourceRef{1, 1});
            Rect rect = image->get_rect();
            rect.width = 0.0f;
            image->set_rect(rect);
            ++collapsed;
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(fixture.root.get());
    ASSERT_EQ(collapsed, 3);

    auto violations = Hummingbird::Test::check_layout_invariants(*fixture.root, fixture.viewport);
    EXPECT_EQ(violations.size(), 3u) << Hummingbird::Test::describe(violations);
}

// Does the measurement probe ever reach final geometry? Enumerated rather than
// guessed: the seznam.cz report (T-LAYOUT-FLEX-ITEM-PROBE-LEAK-1) is a flex
// item that is itself a flex container, and a fixture written from its class
// list PASSED - so the shape that leaks is some combination of wrapper, axis
// and child type, and picking one by hand had already failed once.
//
// `force_rect_main` overwrites a ROW item's width from the flex algorithm, so a
// row item cannot keep the probe. Only a COLUMN item wears whatever layout left
// it, which is why the axis is one of the permuted dimensions.
TEST(LayoutInvariantsTest, NoNestingOfFlexLeavesTheMeasurementProbeInFinalGeometry) {
    std::vector<std::string> leaks;
    const auto check = [&leaks](const char* name, const char* html, const char* css) {
        PageFixture fixture;
        fixture.build(html, css);
        if (!fixture.root) return;
        const auto widest = [](const RenderObject& box, auto&& self) -> float {
            float worst = box.get_rect().width;
            for (const auto& child : box.get_children()) {
                if (child) worst = std::max(worst, self(*child, self));
            }
            return worst;
        };
        const float worst = widest(*fixture.root, widest);
        if (worst >= Hummingbird::Layout::Metrics::kIntrinsicProbeWidth) {
            leaks.push_back(std::string(name) + " (" + std::to_string(worst) + "px)");
        }
    };

    check("block_col_block", "<div class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></div>",
          ".w { display: block; } .i { display: flex; flex-direction: column; } .i2 { display: flex; flex-direction: "
          "column; } div, span, a { margin: 0; padding: 0; }");
    check("block_col_inline", "<div class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></div>",
          ".w { display: block; } .i { display: flex; flex-direction: column; } .i2 { display: flex; flex-direction: "
          "column; } div, span, a { margin: 0; padding: 0; }");
    check("block_row_block", "<div class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></div>",
          ".w { display: block; } .i { display: flex; } .i2 { display: flex; flex-direction: column; } div, span, a { "
          "margin: 0; padding: 0; }");
    check("block_row_inline", "<div class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></div>",
          ".w { display: block; } .i { display: flex; } .i2 { display: flex; flex-direction: column; } div, span, a { "
          "margin: 0; padding: 0; }");
    check("inlineflex_col_block",
          "<span class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></span>",
          ".w { display: inline-flex; } .i { display: flex; flex-direction: column; } .i2 { display: flex; "
          "flex-direction: column; } div, span, a { margin: 0; padding: 0; }");
    check("inlineflex_col_inline",
          "<span class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></span>",
          ".w { display: inline-flex; } .i { display: flex; flex-direction: column; } .i2 { display: flex; "
          "flex-direction: column; } div, span, a { margin: 0; padding: 0; }");
    check("inlineflex_row_block",
          "<span class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></span>",
          ".w { display: inline-flex; } .i { display: flex; } .i2 { display: flex; flex-direction: column; } div, "
          "span, a { margin: 0; padding: 0; }");
    check("inlineflex_row_inline",
          "<span class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></span>",
          ".w { display: inline-flex; } .i { display: flex; } .i2 { display: flex; flex-direction: column; } div, "
          "span, a { margin: 0; padding: 0; }");
    check("inlineblk_col_block",
          "<span class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></span>",
          ".w { display: inline-block; } .i { display: flex; flex-direction: column; } .i2 { display: flex; "
          "flex-direction: column; } div, span, a { margin: 0; padding: 0; }");
    check("inlineblk_col_inline",
          "<span class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></span>",
          ".w { display: inline-block; } .i { display: flex; flex-direction: column; } .i2 { display: flex; "
          "flex-direction: column; } div, span, a { margin: 0; padding: 0; }");
    check("inlineblk_row_block",
          "<span class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></span>",
          ".w { display: inline-block; } .i { display: flex; } .i2 { display: flex; flex-direction: column; } div, "
          "span, a { margin: 0; padding: 0; }");
    check("inlineblk_row_inline",
          "<span class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></span>",
          ".w { display: inline-block; } .i { display: flex; } .i2 { display: flex; flex-direction: column; } div, "
          "span, a { margin: 0; padding: 0; }");
    check("flexrow_col_block", "<div class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></div>",
          ".w { display: flex; } .i { display: flex; flex-direction: column; } .i2 { display: flex; flex-direction: "
          "column; } div, span, a { margin: 0; padding: 0; }");
    check("flexrow_col_inline",
          "<div class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></div>",
          ".w { display: flex; } .i { display: flex; flex-direction: column; } .i2 { display: flex; flex-direction: "
          "column; } div, span, a { margin: 0; padding: 0; }");
    check("flexrow_row_block", "<div class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></div>",
          ".w { display: flex; } .i { display: flex; } .i2 { display: flex; flex-direction: column; } div, span, a { "
          "margin: 0; padding: 0; }");
    check("flexrow_row_inline",
          "<div class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></div>",
          ".w { display: flex; } .i { display: flex; } .i2 { display: flex; flex-direction: column; } div, span, a { "
          "margin: 0; padding: 0; }");
    check("flexcol_col_block", "<div class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></div>",
          ".w { display: flex; flex-direction: column; } .i { display: flex; flex-direction: column; } .i2 { display: "
          "flex; flex-direction: column; } div, span, a { margin: 0; padding: 0; }");
    check("flexcol_col_inline",
          "<div class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></div>",
          ".w { display: flex; flex-direction: column; } .i { display: flex; flex-direction: column; } .i2 { display: "
          "flex; flex-direction: column; } div, span, a { margin: 0; padding: 0; }");
    check("flexcol_row_block", "<div class='w'><div class='i'><a class='i2'><div class='l'>text</div></a></div></div>",
          ".w { display: flex; flex-direction: column; } .i { display: flex; } .i2 { display: flex; flex-direction: "
          "column; } div, span, a { margin: 0; padding: 0; }");
    check("flexcol_row_inline",
          "<div class='w'><div class='i'><a class='i2'><span class='l'>text</span></a></div></div>",
          ".w { display: flex; flex-direction: column; } .i { display: flex; } .i2 { display: flex; flex-direction: "
          "column; } div, span, a { margin: 0; padding: 0; }");

    std::string report;
    for (const auto& leak : leaks) {
        report += "; " + leak;
    }
    EXPECT_TRUE(leaks.empty()) << "the probe width reached final geometry in " << leaks.size()
                               << " nesting(s):" << report;
}

// The seznam.cz login button (T-LAYOUT-FLEX-ITEM-PROBE-LEAK-1), reproduced from
// the mechanism rather than the markup - four attempts at the markup all came
// back clean.
//
// Every ingredient is load-bearing. A COLUMN container, because
// `force_rect_main` overwrites a row item's width and a row item therefore
// cannot keep the probe. `align-items` NOT stretch, because that is what makes
// the cross pass probe the item at ~100000px. An item with no explicit width
// and content WIDER than the container, so the width the cross pass computes
// still equals the one the basis pass measured at - which is what made the
// final layout look redundant and skippable.
//
// `align-items` is precisely the dimension the twenty-permutation sweep above
// does not vary, which is why that sweep passed while the real page ballooned.
TEST(LayoutInvariantsTest, ANonStretchColumnFlexItemDoesNotKeepTheProbeWidth) {
    PageFixture fixture;
    fixture.build(
        "<div class='col'><a class='item'><span class='wide'>"
        "a line of text that is considerably wider than the narrow column holding it</span></a></div>",
        "div, a, span { margin: 0; padding: 0; }"
        " .col { display: flex; flex-direction: column; align-items: center; width: 120px; }"
        " .item { display: flex; flex-direction: column; }");

    const auto widest = [](const RenderObject& box, auto&& self) -> float {
        float worst = box.get_rect().width;
        for (const auto& child : box.get_children()) {
            if (child) worst = std::max(worst, self(*child, self));
        }
        return worst;
    };
    EXPECT_LT(widest(*fixture.root, widest), Hummingbird::Layout::Metrics::kIntrinsicProbeWidth)
        << "a flex item kept the measurement probe: " << widest(*fixture.root, widest) << "px";
}
