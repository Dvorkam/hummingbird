#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "html/HtmlParser.h"
#include "layout/TreeBuilder.h"
#include "layout/block/BlockBox.h"
#include "layout/flow/TextBox.h"
#include "layout/geometry/PositioningUtils.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/LayoutInvariants.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Css;

TEST(LayoutStyleIntegrationTest, AppliesMarginPaddingAndWidth) {
    // DOM: <body><p>Hello</p><p>World</p></body>
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto p1 = DomFactory::create_element(arena, "p");
    p1->append_child(DomFactory::create_text(arena, "Hello"));
    auto p2 = DomFactory::create_element(arena, "p");
    p2->append_child(DomFactory::create_text(arena, "World"));
    dom_root->append_child(std::move(p1));
    dom_root->append_child(std::move(p2));

    // CSS
    std::string css = R"(
        body { padding: 5px; }
        p { margin: 3px; padding: 2px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& children = render_root->get_children();
    ASSERT_EQ(children.size(), 2u);

    const auto& rect1 = children[0]->get_rect();
    EXPECT_FLOAT_EQ(rect1.x, 8);        // padding 5 + margin 3
    EXPECT_FLOAT_EQ(rect1.y, 8);        // padding 5 + margin 3
    EXPECT_FLOAT_EQ(rect1.width, 784);  // 800 - padding*2 - margin*2
    EXPECT_FLOAT_EQ(rect1.height, 20);  // child height (16) + padding*2

    const auto& rect2 = children[1]->get_rect();
    EXPECT_FLOAT_EQ(rect2.x, 8);
    EXPECT_FLOAT_EQ(rect2.y, 34);  // previous y (8) + height 20 + margin bottom 3 + margin top 3
    EXPECT_FLOAT_EQ(rect2.width, 784);
    EXPECT_FLOAT_EQ(rect2.height, 20);

    // Check inner text boxes for padding offsets.
    const auto& text_rect1 = children[0]->get_children()[0]->get_rect();
    EXPECT_FLOAT_EQ(text_rect1.x, 2);       // padding-left
    EXPECT_FLOAT_EQ(text_rect1.y, 2);       // padding-top
    EXPECT_FLOAT_EQ(text_rect1.width, 40);  // 5 chars * 8 width
    EXPECT_FLOAT_EQ(text_rect1.height, 16);

    EXPECT_FLOAT_EQ(render_root->get_rect().height, 62);  // padding top 5 + margins/paddings + children
}

// End-to-end (parse -> style -> build -> layout): a block with `clear: left`
// drops below a preceding left float instead of flowing beside it.
TEST(LayoutStyleIntegrationTest, ClearLeftDropsBlockBelowFloatEndToEnd) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "div");
    auto floated = DomFactory::create_element(arena, "div");
    floated->set_attribute("class", "f");
    auto cleared = DomFactory::create_element(arena, "div");
    cleared->set_attribute("class", "c");
    dom_root->append_child(std::move(floated));
    dom_root->append_child(std::move(cleared));

    std::string css = R"(
        .f { float: left; width: 60px; height: 50px; }
        .c { clear: left; height: 10px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 600};
    render_root->layout(context, viewport);

    const auto& children = render_root->get_children();
    ASSERT_EQ(children.size(), 2u);
    // The cleared block must start at or below the float's 50px bottom edge.
    EXPECT_GE(children[1]->get_rect().y, 50.0f);
}

TEST(LayoutStyleIntegrationTest, IncludesBorderInInlineBoxSizing) {
    // DOM: <body><p><span>Hi</span></p></body>
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto span = DomFactory::create_element(arena, "span");
    span->append_child(DomFactory::create_text(arena, "Hi"));
    p->append_child(std::move(span));
    dom_root->append_child(std::move(p));

    std::string css = R"(
        span { border-width: 2px; border-style: solid; padding: 3px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& body_children = render_root->get_children();
    ASSERT_EQ(body_children.size(), 1u);
    const auto& p_children = body_children[0]->get_children();
    ASSERT_EQ(p_children.size(), 1u);
    const auto& span_render = p_children[0];

    const auto& rect = span_render->get_rect();
    // Text "Hi" is 2 chars -> 16px width; padding 3px each side, border 2px each side.
    EXPECT_FLOAT_EQ(rect.width, 16.0f + 2.0f * (3.0f + 2.0f));
    EXPECT_FLOAT_EQ(rect.height, 16.0f + 2.0f * (3.0f + 2.0f));
}

TEST(LayoutStyleIntegrationTest, HonorsBorderBoxSizingOnBlocks) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto div = DomFactory::create_element(arena, "div");
    div->append_child(DomFactory::create_text(arena, "Hello"));
    dom_root->append_child(std::move(div));

    std::string css = R"(
        div { width: 100px; padding: 10px; border-width: 5px; border-style: solid; box-sizing: border-box; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& children = render_root->get_children();
    ASSERT_EQ(children.size(), 1u);
    const auto& rect = children[0]->get_rect();
    EXPECT_FLOAT_EQ(rect.width, 100.0f);
}

TEST(LayoutStyleIntegrationTest, HonorsMinMaxSizes) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto div = DomFactory::create_element(arena, "div");
    div->append_child(DomFactory::create_text(arena, "Hi"));
    dom_root->append_child(std::move(div));

    std::string css = R"(
        div { width: 50px; min-width: 120px; max-width: 140px; min-height: 30px; max-height: 40px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& children = render_root->get_children();
    ASSERT_EQ(children.size(), 1u);
    const auto& rect = children[0]->get_rect();
    EXPECT_FLOAT_EQ(rect.width, 120.0f);
    EXPECT_GE(rect.height, 30.0f);
    EXPECT_LE(rect.height, 40.0f);
}

TEST(LayoutStyleIntegrationTest, LaysOutInlineBlockInFlow) {
    // DOM: <body><p><span>A</span><span>B</span></p></body>
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto p = DomFactory::create_element(arena, "p");
    auto span1 = DomFactory::create_element(arena, "span");
    span1->append_child(DomFactory::create_text(arena, "A"));
    auto span2 = DomFactory::create_element(arena, "span");
    span2->append_child(DomFactory::create_text(arena, "B"));
    p->append_child(std::move(span1));
    p->append_child(std::move(span2));
    dom_root->append_child(std::move(p));

    std::string css = R"(
        span { display: inline-block; border-width: 1px; border-style: solid; padding: 2px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& para = render_root->get_children()[0];
    ASSERT_EQ(para->get_children().size(), 2u);
    const auto& first = para->get_children()[0]->get_rect();
    const auto& second = para->get_children()[1]->get_rect();

    EXPECT_FLOAT_EQ(first.y, second.y);
    EXPECT_GT(second.x, first.x + first.width - 0.1f);
    EXPECT_FLOAT_EQ(first.width, 8.0f + 2.0f * (2.0f + 1.0f));
    EXPECT_FLOAT_EQ(second.width, 8.0f + 2.0f * (2.0f + 1.0f));
}

TEST(LayoutStyleIntegrationTest, AppliesInputDefaultSizing) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto input = DomFactory::create_element(arena, "input");
    dom_root->append_child(std::move(input));

    Parser parser("");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& children = render_root->get_children();
    ASSERT_EQ(children.size(), 1u);
    const auto& rect = children[0]->get_rect();
    EXPECT_FLOAT_EQ(rect.width, 180.0f + 2.0f * (8.0f + 1.0f));
    EXPECT_FLOAT_EQ(rect.height, 24.0f + 2.0f * (4.0f + 1.0f));
}

TEST(LayoutStyleIntegrationTest, ResolvesPercentWidthsAgainstContainingBlock) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto parent = DomFactory::create_element(arena, "div");
    parent->set_attribute("class", "parent");
    auto child = DomFactory::create_element(arena, "div");
    child->set_attribute("class", "child");
    parent->append_child(std::move(child));
    dom_root->append_child(std::move(parent));

    std::string css = R"(
        body { margin: 0; padding: 0; }
        .parent { width: 400px; margin: 0; padding: 0; }
        .child { width: 70%; margin: 0; padding: 0; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& children = render_root->get_children();
    ASSERT_EQ(children.size(), 1u);
    const auto& parent_rect = children[0]->get_rect();
    ASSERT_EQ(children[0]->get_children().size(), 1u);
    const auto& child_rect = children[0]->get_children()[0]->get_rect();

    EXPECT_FLOAT_EQ(parent_rect.width, 400.0f);
    EXPECT_FLOAT_EQ(child_rect.width, 280.0f);
}

TEST(LayoutStyleIntegrationTest, InputKeepsMinimumContentBoxUnderBorderBoxConstraints) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto input = DomFactory::create_element(arena, "input");
    input->set_attribute("type", "text");
    dom_root->append_child(std::move(input));

    std::string css = R"(
        input {
            width: 20px;
            height: 10px;
            box-sizing: border-box;
            padding: 5px 7px;
            border: 1px solid #666;
        }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& children = render_root->get_children();
    ASSERT_EQ(children.size(), 1u);
    const auto& rect = children[0]->get_rect();

    // 8+8 horizontal and 6+6 vertical insets + minimum content box (8x12).
    EXPECT_FLOAT_EQ(rect.width, 24.0f);
    EXPECT_FLOAT_EQ(rect.height, 24.0f);
}

TEST(LayoutStyleIntegrationTest, ResolvesPercentMaxHeightAgainstDefiniteContainingHeight) {
    Hummingbird::Core::ArenaAllocator arena(32768);
    auto dom_root = DomFactory::create_element(arena, "body");
    for (int i = 0; i < 40; ++i) {
        auto row = DomFactory::create_element(arena, "div");
        row->append_child(DomFactory::create_text(arena, "row"));
        dom_root->append_child(std::move(row));
    }

    std::string css = R"(
        body { margin: 0; padding: 0; max-height: 50%; }
        div { margin: 0; padding: 0; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    // The viewport is the initial containing block, and it is definite on both
    // axes -- which is the whole reason a percentage maximum resolves here at
    // all. Stated rather than inferred from the bounds: since story 10.4.2 a
    // percentage height resolves only against a basis a caller supplied, and the
    // root is the one box with no parent to supply it.
    render_root->layout(context, {viewport, SizeConstraint::Definite, viewport.width, viewport.height});

    EXPECT_FLOAT_EQ(render_root->get_rect().height, 300.0f);
}

TEST(LayoutStyleIntegrationTest, IgnoresPercentMaxHeightWithoutDefiniteContainingHeight) {
    Hummingbird::Core::ArenaAllocator arena(32768);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto parent = DomFactory::create_element(arena, "div");
    parent->set_attribute("class", "parent");
    for (int i = 0; i < 20; ++i) {
        auto row = DomFactory::create_element(arena, "div");
        row->append_child(DomFactory::create_text(arena, "row"));
        parent->append_child(std::move(row));
    }
    dom_root->append_child(std::move(parent));

    std::string css = R"(
        body { margin: 0; padding: 0; }
        .parent { max-height: 50%; margin: 0; padding: 0; }
        .parent div { margin: 0; padding: 0; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom_root.get());

    TreeBuilder builder;
    auto render_root = builder.build(dom_root.get());
    ASSERT_NE(render_root, nullptr);
    ASSERT_EQ(render_root->get_children().size(), 1u);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    render_root->layout(context, viewport);

    const auto& parent_rect = render_root->get_children()[0]->get_rect();
    EXPECT_GT(parent_rect.height, 200.0f);
}

// T-STYLE-BLOCKIFY-FLOAT-ABSPOS-1: Euclid's `euclid-float-inline.html` (S012),
// cases 1, 2 and 5 verbatim. A floated or absolutely positioned `display:
// inline` box is blockified (CSS 2.1 §9.7), so it honours its width and
// height. Before, it stayed an `InlineBox`, which has neither: the floated `<a>`
// and the absolute `<span>` both laid out with no area and painted nothing,
// which is how every seznam.cz article thumbnail came out 0x0. Case 2 is the
// control, the same float declared `display: block`; blockification is the
// claim that cases 1 and 2 are the same box.
namespace {
const RenderObject* find_render_by_id(const RenderObject* node, std::string_view id) {
    if (!node) return nullptr;
    if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
        if (const auto* attr = element->find_attribute("id"); attr && *attr == id) return node;
    }
    for (const auto& child : node->get_children()) {
        if (const auto* found = find_render_by_id(child.get(), id)) return found;
    }
    return nullptr;
}
}  // namespace

TEST(LayoutStyleIntegrationTest, AFloatedOrAbsoluteInlineIsBlockifiedAndHonoursItsSize) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20);
    Hummingbird::Html::Parser html_parser(
        arena,
        "<html><body>"
        "<div class=\"box\"><a id=\"case1\" class=\"f\"></a>1: float:left on display:inline a</div>"
        "<div class=\"box\"><a id=\"case2\" class=\"f\" style=\"display:block\"></a>2: same, display:block</div>"
        "<div class=\"box\" style=\"position:relative;height:30px\">5: <span id=\"case5\" class=\"abs\"></span>"
        " abspos inline span</div>"
        "</body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);
    Parser parser(
        "body{margin:10px;font:14px sans-serif}"
        ".box{width:306px;border:1px solid #888;margin-bottom:10px;overflow:hidden}"
        ".f{float:left;width:32.9%;height:40px;background:red;margin-right:14px}"
        ".abs{position:absolute;width:50px;height:20px;background:green}");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    TreeBuilder builder;
    auto render_root = builder.build(parsed.dom.get());
    ASSERT_NE(render_root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    const Rect viewport{0, 0, 800, 600};
    render_root->layout(context, {viewport, SizeConstraint::Definite, viewport.width});
    Positioning::apply_positioning(*render_root, context, viewport);

    const auto* case1 = find_render_by_id(render_root.get(), "case1");
    const auto* case2 = find_render_by_id(render_root.get(), "case2");
    const auto* case5 = find_render_by_id(render_root.get(), "case5");
    ASSERT_NE(case1, nullptr);
    ASSERT_NE(case2, nullptr);
    ASSERT_NE(case5, nullptr);

    // 32.9% of the 306px box is 100.674px.
    EXPECT_NEAR(case1->get_rect().width, 100.674f, 0.01f) << "the floated inline <a> kept an inline box's width";
    EXPECT_FLOAT_EQ(case1->get_rect().height, 40.0f) << "the floated inline <a> kept an inline box's height";
    EXPECT_FLOAT_EQ(case1->get_rect().width, case2->get_rect().width);
    EXPECT_FLOAT_EQ(case1->get_rect().height, case2->get_rect().height);

    EXPECT_FLOAT_EQ(case5->get_rect().width, 50.0f) << "the absolute inline <span> kept an inline box's width";
    EXPECT_FLOAT_EQ(case5->get_rect().height, 20.0f) << "the absolute inline <span> kept an inline box's height";
}

// T-STYLE-UA-DISPLAY-DEFAULT-1: S012 probe 4 (`albers-seznam4.html`), verbatim.
// Every paragraph is a single short line in a browser, because every tag in it
// is inline by default. Each one used to be a block here and broke the line
// around itself, which is how novinky.cz's "Dnes 17:32" `<time>` came to sit on
// a line of its own. Asserted against a paragraph of plain text, so the test
// does not depend on the line height.
TEST(LayoutStyleIntegrationTest, PhrasingElementsTheUaSheetDoesNotListStayOnTheirLine) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20);
    Hummingbird::Html::Parser html_parser(
        arena,
        "<!doctype html><html><head><title>albers probe 4</title></head><body>"
        "<p id=\"plain\">A B</p>"
        "<p id=\"r1\">A <time>time</time> B</p>"
        "<p id=\"r2\">A <small>small</small> B</p>"
        "<p id=\"r3\">A <label>label</label> B</p>"
        "<p id=\"r4\">A <sup>sup</sup> B <sub>sub</sub> C</p>"
        "<p id=\"r5\">A <abbr>abbr</abbr> B <cite>cite</cite> C <mark>mark</mark> D</p>"
        "<p id=\"r6\">A <u>u</u> B <s>s</s> C <q>q</q> D <kbd>kbd</kbd> E</p>"
        "<p id=\"r7\">A <bdi>bdi</bdi> B <data>data</data> C <dfn>dfn</dfn> D <var>var</var> E <samp>samp</samp> F</p>"
        "<p id=\"r8\">A <picture>picture</picture> B <ins>ins</ins> C <del>del</del> D <big>big</big> E <tt>tt</tt> "
        "F</p>"
        "</body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);
    Parser parser("body{margin:8px;font-family:Arial,sans-serif;font-size:16px} p{margin:4px 0}");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    TreeBuilder builder;
    auto render_root = builder.build(parsed.dom.get());
    ASSERT_NE(render_root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    const Rect viewport{0, 0, 1000, 600};
    render_root->layout(context, {viewport, SizeConstraint::Definite, viewport.width});

    const auto* plain = find_render_by_id(render_root.get(), "plain");
    ASSERT_NE(plain, nullptr);
    const float one_line = plain->get_rect().height;
    ASSERT_GT(one_line, 0.0f);
    for (int row = 1; row <= 8; ++row) {
        const std::string id = "r" + std::to_string(row);
        const auto* paragraph = find_render_by_id(render_root.get(), id);
        ASSERT_NE(paragraph, nullptr) << id;
        EXPECT_FLOAT_EQ(paragraph->get_rect().height, one_line)
            << "probe 4 row " << row << " broke its line: one of its tags laid out as a block";
    }
}

// --- Generated boxes: `::before` / `::after` with `content: ""` -------------
//
// T-CSS-GENERATED-CONTENT-1, geometry slice. The cascade hands layout a
// `before_style` / `after_style` (Albers's contract on those fields); layout
// builds a box from its `display` as the first / last child of the element's
// box. The box has no DOM node: `get_dom_node()` is null and
// `originating_element()` names the element.
namespace {

class GeneratedBoxTest : public ::testing::Test {
protected:
    Hummingbird::Core::ArenaAllocator arena{1 << 20};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Node> dom;
    std::unique_ptr<RenderObject> root;
    Rect viewport{0, 0, 800, 600};

    void build(std::string_view html, const std::string& css) {
        Hummingbird::Html::Parser html_parser(arena, html);
        dom = std::move(html_parser.parse().dom);
        apply_styles(css);
        TreeBuilder builder;
        root = builder.build(dom.get());
        lay_out();
    }

    void apply_styles(const std::string& css) {
        Parser parser(css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());
    }

    void lay_out() {
        root->layout(context, {viewport, SizeConstraint::Definite, viewport.width});
        Positioning::apply_positioning(*root, context, viewport);
    }

    const RenderObject* box(std::string_view id) {
        const auto* found = find_render_by_id(root.get(), id);
        EXPECT_NE(found, nullptr) << id;
        return found;
    }

    // The generated children of `parent`, in tree order.
    static std::vector<const RenderObject*> generated_children(const RenderObject* parent) {
        std::vector<const RenderObject*> out;
        if (!parent) return out;
        for (const auto& child : parent->get_children()) {
            if (child->generated_box() != RenderObject::GeneratedBox::None) out.push_back(child.get());
        }
        return out;
    }
};

}  // namespace

// The reported case: `euclid-float-inline.html` (S012, E3) cases 3 and 4,
// declarations verbatim. seznam.cz's `.article__img-wrap:before{display:block;
// padding-top:56.25%;content:""}` is the ONLY thing that gives the thumbnail
// wrapper a height; the picture inside is absolute at 100% x 100% of it. With
// the rule dropped the wrapper was 0 tall and so was every thumbnail on the
// page (the zero-area invariant's 150 feed-card images). Chrome: 100.67 x 56.63.
TEST_F(GeneratedBoxTest, TheSeznamThumbnailWrapperTakesItsHeightFromItsBeforeBox) {
    build(
        "<html><body>"
        "<div class=\"box\"><span id=\"w3\" class=\"wrap\"><span id=\"p3\" class=\"pic\"></span></span>3: span</div>"
        "<div class=\"box\"><div id=\"w4\" class=\"wrap\"><span id=\"p4\" class=\"pic\"></span></div>4: div</div>"
        "</body></html>",
        "body{margin:10px;font:14px sans-serif}"
        ".box{width:306px;border:1px solid #888;margin-bottom:10px;overflow:hidden}"
        ".wrap{float:left;position:relative;width:32.9%;overflow:hidden;margin-right:14px}"
        ".wrap::before{display:block;padding-top:56.25%;content:\"\";background:#ccc}"
        ".pic{display:block;position:absolute;top:0;left:0;width:100%;height:100%;background:blue}");

    for (const char* id : {"w3", "w4"}) {
        const RenderObject* wrap = box(id);
        ASSERT_NE(wrap, nullptr);
        EXPECT_NEAR(wrap->get_rect().width, 100.674f, 0.01f) << id;
        EXPECT_NEAR(wrap->get_rect().height, 56.629f, 0.01f) << id << ": 56.25% of the 100.674px wrapper's width";
        const auto generated = generated_children(wrap);
        ASSERT_EQ(generated.size(), 1u) << id;
        EXPECT_EQ(generated[0], wrap->get_children().front().get()) << id << ": ::before is the FIRST child";
    }
    ASSERT_NE(box("p3"), nullptr);
    ASSERT_NE(box("p4"), nullptr);
    EXPECT_NEAR(box("p3")->get_rect().height, 56.629f, 0.01f) << "the picture fills what the ::before reserved";
    EXPECT_NEAR(box("p4")->get_rect().width, 100.674f, 0.01f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The LIVE shape (seznam.cz, 2026-11-15 capture), which is not the S012 one:
// the thumbnail is now a flex ITEM of a column flex wrapper, and the frame is
// the `<a>` itself. Declarations from homepage.min.css and the capture
// verbatim: `.mol-article-content__image-wrap{width:32.9%;flex:0 0 32.9%}` in a
// `d-flex flex-wrap` row, the wrapper `d-flex flex-column position-relative`,
// the link `d-block position-relative` with `{float:left;width:100%}` and
// `:before{display:block;padding-top:56.25%;width:100%;height:0;content:""}`,
// the picture `d-block position-absolute` with `{left:0;top:0;width:100%;
// height:100%}`. Capture: wrapper 189.612 wide, link and picture 189.612 x 0.
TEST_F(GeneratedBoxTest, TheLiveSeznamThumbnailInAColumnFlexWrapperKeepsItsBeforeHeight) {
    build(
        "<div class=\"content\"><div id=\"wrap\" class=\"image-wrap\"><a id=\"link\" class=\"link\">"
        "<picture id=\"pic\" class=\"pic\"></picture></a></div><div>headline</div></div>",
        "*,:after,:before{box-sizing:border-box}"
        "body,div{margin:0;padding:0}"
        ".content{display:flex;flex-wrap:wrap;position:relative;width:576.329px}"
        ".image-wrap{display:flex;flex-direction:column;position:relative;margin-right:.75rem;width:32.9%;"
        "flex:0 0 32.9%}"
        ".link{display:block;position:relative;float:left;width:100%}"
        ".link:before{display:block;padding-top:56.25%;width:100%;height:0;content:\"\";"
        "background-color:rgba(0,0,0,.05)}"
        ".pic{display:block;position:absolute;left:0;top:0;width:100%;height:100%}");

    ASSERT_NE(box("wrap"), nullptr);
    ASSERT_NE(box("link"), nullptr);
    ASSERT_NE(box("pic"), nullptr);
    EXPECT_NEAR(box("wrap")->get_rect().width, 189.612f, 0.01f);
    ASSERT_EQ(generated_children(box("link")).size(), 1u);
    EXPECT_NEAR(box("link")->get_rect().height, 106.657f, 0.01f) << "56.25% of the 189.612px link";
    EXPECT_NEAR(box("pic")->get_rect().height, 106.657f, 0.01f) << "the picture fills the link";
}

// Order, identity and contribution: ::before first, ::after last, both block
// boxes stacking with the element's own content, neither carrying a DOM node.
TEST_F(GeneratedBoxTest, BeforeAndAfterAreTheFirstAndLastChildAndHaveNoDomNode) {
    build("<div id=\"d\"><p id=\"p\" style=\"height:5px\"></p></div>",
          "body,div,p{margin:0;padding:0}"
          "#d::before{content:\"\";display:block;height:10px}"
          "#d::after{content:\"\";display:block;height:20px}");

    const RenderObject* d = box("d");
    ASSERT_NE(d, nullptr);
    ASSERT_EQ(d->get_children().size(), 3u);
    const auto& before = *d->get_children().front();
    const auto& after = *d->get_children().back();
    EXPECT_EQ(before.generated_box(), RenderObject::GeneratedBox::Before);
    EXPECT_EQ(after.generated_box(), RenderObject::GeneratedBox::After);
    EXPECT_EQ(before.get_dom_node(), nullptr) << "a generated box must not pass for its element";
    EXPECT_EQ(before.originating_element(), d->get_dom_node());
    EXPECT_EQ(after.originating_element(), d->get_dom_node());
    ASSERT_NE(before.get_computed_style(), nullptr);
    EXPECT_NE(before.get_computed_style(), d->get_computed_style()) << "reads the pseudo-element's own style";

    EXPECT_FLOAT_EQ(before.get_rect().height, 10.0f);
    EXPECT_FLOAT_EQ(box("p")->get_rect().y - d->get_rect().y, 10.0f);
    EXPECT_FLOAT_EQ(after.get_rect().y - d->get_rect().y, 15.0f);
    EXPECT_FLOAT_EQ(d->get_rect().height, 35.0f);
}

// An inline-block `::before` (the icon shape) is an atomic inline at the start
// of its element's line content, so what follows starts after it.
TEST_F(GeneratedBoxTest, AnInlineBlockBeforeTakesItsPlaceAtTheStartOfTheLine) {
    build("<div id=\"line\"><span class=\"icon\"></span><i id=\"next\"></i></div>",
          "body,div{margin:0;padding:0}"
          ".icon::before{content:\"\";display:inline-block;width:30px;height:10px}"
          "#next{display:inline-block;width:5px;height:5px}");

    ASSERT_NE(box("line"), nullptr);
    ASSERT_NE(box("next"), nullptr);
    EXPECT_NEAR(box("next")->get_rect().x - box("line")->get_rect().x, 30.0f, 0.01f)
        << "the element after the span starts where the 30px ::before ends";
}

// A block-level `::before` inside an inline is a block child of it, so it
// splits the inline like any block (CSS 2.1 §9.2.1.1): the link's text goes
// on the line after the 12px block, not beside it.
TEST_F(GeneratedBoxTest, ABlockBeforeInsideAnInlineSplitsIt) {
    build("<div id=\"d\"><a id=\"a\">text</a></div>",
          "body,div{margin:0;padding:0}"
          "#a::before{content:\"\";display:block;height:12px}");

    const RenderObject* d = box("d");
    ASSERT_NE(d, nullptr);
    ASSERT_GE(d->get_children().size(), 2u);
    EXPECT_EQ(d->get_children().front()->generated_box(), RenderObject::GeneratedBox::Before)
        << "hoisted out of the inline to the block container";
    EXPECT_FLOAT_EQ(d->get_children().front()->get_rect().height, 12.0f);
    ASSERT_NE(box("a"), nullptr);
    EXPECT_GE(box("a")->get_rect().y - d->get_rect().y, 12.0f) << "the link's text is below the block";
}

// The clearfix shape with `display: block`: a `clear: both` `::after` is
// placed below the float, so the container encloses it. (seznam.cz's own
// clearfix is `display: table`; see `DisplayTableTest` below.)
//
// The guard is the generated box's POSITION, not the container's height: this
// engine already makes a plain block grow around a float it does not own
// (Chrome gives the same container without the clearfix a height of 0), so the
// height is 40 with or without the `::after`. That is a separate defect,
// T-LAYOUT-FLOAT-CONTAINMENT-1.
TEST_F(GeneratedBoxTest, ABlockClearfixAfterIsPlacedBelowTheFloat) {
    build("<div id=\"c\"><div style=\"float:left;width:50px;height:40px\"></div></div>",
          "body,div{margin:0;padding:0}"
          "#c::after{content:\"\";display:block;clear:both}");

    ASSERT_NE(box("c"), nullptr);
    const auto generated = generated_children(box("c"));
    ASSERT_EQ(generated.size(), 1u);
    EXPECT_FLOAT_EQ(generated[0]->get_rect().y - box("c")->get_rect().y, 40.0f) << "cleared below the float";
    EXPECT_FLOAT_EQ(box("c")->get_rect().height, 40.0f);
}

// No box where there must be none: `display: none` (the cascade's null), and
// a table or row, whose children the layout picks by type (no anonymous table
// objects yet). A cell is an ordinary block container and does get one.
TEST_F(GeneratedBoxTest, NoBoxForDisplayNoneOrATableOrRowButACellHasOne) {
    build("<div id=\"n\"></div><table id=\"t\"><tr id=\"r\"><td id=\"td\">x</td></tr></table>",
          "#n::before{content:\"\";display:none;height:10px}"
          "#t::before,#r::before,#td::before{content:\"\";display:block;height:10px}");

    EXPECT_TRUE(generated_children(box("n")).empty());
    EXPECT_TRUE(generated_children(box("t")).empty());
    EXPECT_TRUE(generated_children(box("r")).empty());
    EXPECT_EQ(generated_children(box("td")).size(), 1u);
}

// A style re-applied WITHOUT a rebuild replaces the element's ComputedStyle,
// and with it the pseudo style. The generated box reads it through the node,
// so it sees the new one (here: none, the rule is gone) rather than a pointer
// into the freed old style; under ASan the cached-pointer version is a
// use-after-free.
TEST_F(GeneratedBoxTest, ARestyleWithoutARebuildDoesNotLeaveTheBoxReadingAFreedStyle) {
    build("<div id=\"d\"></div>", "body,div{margin:0}#d::before{content:\"\";display:block;height:10px}");
    ASSERT_NE(box("d"), nullptr);
    ASSERT_FLOAT_EQ(box("d")->get_rect().height, 10.0f);

    ASSERT_EQ(generated_children(box("d")).size(), 1u);
    apply_styles("body,div{margin:0}");
    const auto& before = *box("d")->get_children().front();
    EXPECT_EQ(before.get_computed_style(), nullptr) << "the element no longer has a ::before style";
    lay_out();
    EXPECT_FLOAT_EQ(box("d")->get_rect().height, 0.0f);
}

// --- Generated TEXT: `::before` / `::after` with a string `content` ----------
//
// T-CSS-GENERATED-CONTENT-TEXT-1, layout half. For `content: "<string>"` the
// cascade hands layout `content_text` and `content_text_style` on the pseudo
// style (Albers's contract); layout gives the generated box ONE child, a
// `TextBox` that has no DOM text node and reads its text from there. It is an
// ordinary text box in every other respect, so these tests go through the same
// line layout and painting as any text.
namespace {

class GeneratedTextTest : public GeneratedBoxTest {
protected:
    static const RenderObject* find_generated(const RenderObject* node, std::string_view id,
                                              RenderObject::GeneratedBox which) {
        if (!node) return nullptr;
        if (node->generated_box() == which) {
            const auto* element = dynamic_cast<const Element*>(node->originating_element());
            const auto* attr = element ? element->find_attribute("id") : nullptr;
            if (attr && *attr == id) return node;
        }
        for (const auto& child : node->get_children()) {
            if (const auto* found = find_generated(child.get(), id, which)) return found;
        }
        return nullptr;
    }

    // The `::before` / `::after` box of the element with this id.
    const RenderObject* pseudo(std::string_view id, RenderObject::GeneratedBox which) {
        return find_generated(root.get(), id, which);
    }

    // The text box inside it (`which` is BeforeText or AfterText).
    const TextBox* pseudo_text(std::string_view id, RenderObject::GeneratedBox which) {
        return dynamic_cast<const TextBox*>(find_generated(root.get(), id, which));
    }

    std::vector<std::string> painted() {
        context.drawn_texts.clear();
        root->paint(context, {0.0f, 0.0f});
        return context.drawn_texts;
    }

    static std::string joined(const std::vector<std::string>& parts) {
        std::string out;
        for (const auto& part : parts) out += part;
        return out;
    }
};

// The breadcrumb of a novinky.cz article as served on 2026-12-10 ("Tank
// svobody, ktery v roce 1953 prorazil zeleznou oponu, se vratil do Ceska"):
// the `<nav>` markup as sent (plus an id on each link, to find it), and every
// rule of `app.7377d0eddd6447d8.css` that names `.f_hI` or `.f_hJ`, in sheet
// order, with the two custom properties they read. The same fixture as
// `tests/style/StyleEngine.test.cpp`
// (`TheNovinkyBreadcrumbSeparatorCarriesItsTextToLayout`), which stops at the
// computed style; this one starts there.
constexpr const char* kNovinkyBreadcrumbHtml =
    "<html><body><nav aria-labelledby=\"id-623096af20969a139a7e3d9d\" role=\"navigation\">"
    "<h6 id=\"id-623096af20969a139a7e3d9d\" class=\"c_br c_bv c_C\">Drobe\xC4\x8Dkov\xC3\xA1 navigace</h6>"
    "<div class=\"f_hI\" data-dot=\"ogm-breadcrumb-navigation\">"
    "<a data-dot=\"ogm-breadcrumb-navigation-item\" data-dot-data=\"{&quot;position&quot;:&quot;0&quot;}\" "
    "href=\"https://www.novinky.cz/\" class=\"c_N f_hJ\" id=\"first\"><span>Novinky.cz</span></a>"
    "<a data-dot=\"ogm-breadcrumb-navigation-item\" data-dot-data=\"{&quot;position&quot;:&quot;1&quot;}\" "
    "href=\"https://www.novinky.cz/sekce/historie-326\" class=\"c_N f_hJ\" id=\"second\"><span>Historie</span></a>"
    "<a data-dot=\"ogm-breadcrumb-navigation-item\" data-dot-data=\"{&quot;position&quot;:&quot;2&quot;}\" "
    "href=\"https://www.novinky.cz/clanek/historie-tank-svobody-ktery-v-roce-1953-prorazil-zeleznou-oponu-se-"
    "vratil-do-ceska-40613164\" class=\"c_N f_hJ\" id=\"last\"><span>Tank svobody, kter\xC3\xBD v roce 1953 "
    "prorazil \xC5\xBE" "eleznou oponu, se vr\xC3\xA1til do \xC4\x8C"
    "eska</span></a></div></nav></body></html>";

constexpr const char* kNovinkyBreadcrumbCss =
    ":root{--color-gray-neutral:gray;--font-family-arial:Arial,sans-serif}"
    ".c_N{-webkit-text-decoration:none;text-decoration:none}"
    ".c_N:focus,.c_N:hover{-webkit-text-decoration:underline;text-decoration:underline}"
    ".f_hJ{color:gray;-webkit-text-decoration:none;text-decoration:none}"
    ".f_hJ:not(:last-child):after{color:gray;content:\"\\00BB\";display:inline-block}"
    ".f_hI{overflow:hidden;position:relative;text-overflow:ellipsis;white-space:nowrap}"
    ".f_hI{font-family:var(--font-family-arial);line-height:1;margin-bottom:1.5rem;padding-top:1.5rem}"
    ".f_hJ{color:var(--color-gray-neutral);font-size:.875rem;line-height:.875rem;vertical-align:baseline}"
    ".f_hJ:hover{-webkit-text-decoration:underline;text-decoration:underline}"
    ".f_hJ:after{font-size:14px;padding:0 4px}";

}  // namespace

// The reported case. HB painted "Novinky.czHistorieTank svobody...": each
// separator is `.f_hJ:not(:last-child):after{content:"\00BB"}`, a string, and
// no text was generated for it. Now the `::after` box of the first two links
// holds the guillemet, is as wide as it plus the rule's 4px padding each side,
// and the next link starts after it.
TEST_F(GeneratedTextTest, TheNovinkyBreadcrumbPaintsItsSeparators) {
    build(kNovinkyBreadcrumbHtml, kNovinkyBreadcrumbCss);
    using Generated = RenderObject::GeneratedBox;

    // The test font is half an em per BYTE: U+00BB is two bytes at 14px.
    const float glyph = 14.0f;
    for (const char* id : {"first", "second"}) {
        const RenderObject* after = pseudo(id, Generated::After);
        ASSERT_NE(after, nullptr) << id;
        ASSERT_EQ(after->get_children().size(), 1u) << id << ": one child, the text";
        const TextBox* text = pseudo_text(id, Generated::AfterText);
        ASSERT_NE(text, nullptr) << id;
        EXPECT_EQ(text, after->get_children().front().get()) << id;
        EXPECT_EQ(text->rendered_text(), "\xC2\xBB") << id;
        EXPECT_EQ(text->source_text(), "\xC2\xBB") << id;
        EXPECT_EQ(text->get_dom_node(), nullptr) << id << ": generated text has no DOM text node";
        EXPECT_EQ(text->originating_element(), box(id)->get_dom_node()) << id;
        ASSERT_NE(text->get_computed_style(), nullptr) << id;
        EXPECT_FLOAT_EQ(text->get_computed_style()->padding.left, 0.0f)
            << id << ": the padding is the box's, not the text's";
        EXPECT_NEAR(after->get_rect().width, glyph + 8.0f, 0.01f) << id << ": glyph + padding 0 4px";
        EXPECT_GT(after->get_rect().height, 0.0f) << id;
    }

    // "Novinky.cz" is 10 bytes at 14px: 70px. Then the 22px separator.
    ASSERT_NE(box("first"), nullptr);
    ASSERT_NE(box("second"), nullptr);
    ASSERT_NE(box("last"), nullptr);
    const float x0 = box("first")->get_rect().x;
    EXPECT_NEAR(box("second")->get_rect().x - x0, 70.0f + 22.0f, 0.01f) << "the second link starts after the separator";
    EXPECT_NEAR(box("last")->get_rect().x - x0, 92.0f + 56.0f + 22.0f, 0.01f);
    EXPECT_EQ(pseudo("last", Generated::After), nullptr) << ":not(:last-child): no separator after the last link";
    EXPECT_FLOAT_EQ(box("first")->get_rect().y, box("last")->get_rect().y) << "white-space: nowrap, one line";

    // What reaches the screen, in order (text is drawn a word at a time).
    const std::string drawn = joined(painted());
    const std::string expected =
        "Drobe\xC4\x8Dkov\xC3\xA1 navigace"
        "Novinky.cz\xC2\xBBHistorie\xC2\xBB"
        "Tank svobody, kter\xC3\xBD v roce 1953 prorazil \xC5\xBE"
        "eleznou oponu, se vr\xC3\xA1til do \xC4\x8C"
        "eska";
    EXPECT_EQ(drawn, expected);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// Generated text is text: white space collapses, `text-transform` and
// letter-spacing apply (inherited from the element through the pseudo style),
// and `white-space: pre` keeps what `\A` wrote.
TEST_F(GeneratedTextTest, WhiteSpaceTextTransformAndLetterSpacingApplyAsToAnyText) {
    build("<p id=\"up\">x</p><p id=\"plain\">x</p><p id=\"pre\">x</p><p id=\"dom\">a b</p>",
          "body,p{margin:0;padding:0;font-size:10px}"
          "#up{text-transform:uppercase;letter-spacing:2px}"
          "#up::before{content:\"a   b\"}"
          "#plain::before{content:\"a \\A  b\"}"
          "#pre::before{content:\"a \\A  b\";white-space:pre}"
          "#dom{text-transform:uppercase;letter-spacing:2px}");
    using Generated = RenderObject::GeneratedBox;

    const TextBox* up = pseudo_text("up", Generated::BeforeText);
    ASSERT_NE(up, nullptr);
    EXPECT_EQ(up->rendered_text(), "A B") << "collapsed, then uppercased";
    // The same three characters as a DOM text node, same style: same width.
    const RenderObject* dom_p = box("dom");
    ASSERT_NE(dom_p, nullptr);
    ASSERT_EQ(dom_p->get_children().size(), 1u);
    EXPECT_FLOAT_EQ(pseudo("up", Generated::Before)->get_rect().width, dom_p->get_children()[0]->get_rect().width)
        << "letter-spacing is added exactly as for DOM text";
    EXPECT_GT(pseudo("up", Generated::Before)->get_rect().width, 15.0f) << "wider than three bare 5px glyphs";

    const TextBox* plain = pseudo_text("plain", Generated::BeforeText);
    ASSERT_NE(plain, nullptr);
    EXPECT_EQ(plain->rendered_text(), "a b") << "a newline is collapsible white space";

    const TextBox* pre = pseudo_text("pre", Generated::BeforeText);
    ASSERT_NE(pre, nullptr);
    // One space after `\A` ends the escape (CSS Syntax 3 §4.3.7); one is text.
    EXPECT_EQ(pre->rendered_text(), "a \n b") << "white-space: pre keeps it";
    EXPECT_GT(box("pre")->get_rect().height, box("plain")->get_rect().height) << "and the newline breaks the line";
}

// It wraps with the line it is on: an inline `::after` is part of its parent's
// line content, so a long string breaks at its spaces like the text before it.
TEST_F(GeneratedTextTest, AnInlineAfterWrapsWithItsLine) {
    build("<div id=\"narrow\"><span id=\"s\">aaaa</span></div><div id=\"wide\"><span id=\"t\">aaaa</span></div>",
          "body,div{margin:0;padding:0;font-size:10px;line-height:10px}"
          "#narrow{width:60px}#wide{width:600px}"
          "#s::after,#t::after{content:\" bbbb cccc dddd\"}");

    EXPECT_FLOAT_EQ(box("wide")->get_rect().height, 10.0f) << "19 glyphs of 5px fit in 600px";
    EXPECT_FLOAT_EQ(box("narrow")->get_rect().height, 20.0f) << "\"aaaa bbbb\" / \"cccc dddd\" in 60px";
    EXPECT_EQ(joined(painted()).find("dddd") != std::string::npos, true);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// A string of one space in an INLINE pseudo-element is a word space on the
// parent's line (in any other display the cascade makes it the empty box).
TEST_F(GeneratedTextTest, AnInlineSpaceSeparatesTwoWords) {
    build("<div><span id=\"a\">aa</span><span id=\"b\">bb</span></div>"
          "<div><span id=\"c\">aa</span><span id=\"d\">bb</span></div>",
          "body,div{margin:0;padding:0;font-size:10px}"
          "#a::after{content:\" \"}");

    EXPECT_NEAR(box("d")->get_rect().x - box("c")->get_rect().x, 10.0f, 0.01f) << "no pseudo: the words touch";
    EXPECT_NEAR(box("b")->get_rect().x - box("a")->get_rect().x, 15.0f, 0.01f) << "one 5px space between them";
}

// With the space between two inline elements (T-TEXT-MISSING-SPACES-1 cause
// (a)): a generated box is a box on the line like any other, so the white
// space after it in the markup is a word space, and a generated string that
// ENDS in a space followed by such a space is one space, not two (the line
// builder removes a space that follows a space, whichever box it came from).
TEST_F(GeneratedTextTest, GeneratedTextAndTheSpaceBetweenElementsCollapseTogether) {
    build("<div><span id=\"a\">aa</span> <span id=\"b\">bb</span></div>"
          "<div><span id=\"c\">aa</span> <span id=\"d\">bb</span></div>"
          "<div><span id=\"e\">aa</span><span id=\"f\">bb</span></div>",
          "body,div{margin:0;padding:0;font-size:10px}"
          "#a::after{content:\"|\"}"
          "#c::after{content:\"| \"}"
          "#e::after{content:\" | \"}");

    // 5px per byte. "aa" "|" " " "bb": the markup's space is kept after the box.
    EXPECT_NEAR(box("b")->get_rect().x - box("a")->get_rect().x, 20.0f, 0.01f);
    // "aa" "| " " " "bb": the second space is removed.
    EXPECT_NEAR(box("d")->get_rect().x - box("c")->get_rect().x, 20.0f, 0.01f);
    // "aa" " | " "bb": both of the string's own spaces show.
    EXPECT_NEAR(box("f")->get_rect().x - box("e")->get_rect().x, 25.0f, 0.01f);
}

// `content: ""` still has no child at all, and a value this engine does not
// render (`attr()`, a counter) still generates no box: no text box appears
// that draws nothing or the wrong thing.
TEST_F(GeneratedTextTest, OnlyAStringGeneratesAText) {
    build("<p id=\"empty\">x</p><p id=\"attr\" title=\"t\">x</p><p id=\"counter\">x</p>",
          "#empty::before{content:\"\"}"
          "#attr::before{content:attr(title)}"
          "#counter::before{content:counter(li)}");
    using Generated = RenderObject::GeneratedBox;

    ASSERT_NE(pseudo("empty", Generated::Before), nullptr);
    EXPECT_TRUE(pseudo("empty", Generated::Before)->get_children().empty());
    EXPECT_EQ(pseudo("attr", Generated::Before), nullptr);
    EXPECT_EQ(pseudo("counter", Generated::Before), nullptr);
    const std::vector<std::string> expected = {"x", "x", "x"};
    EXPECT_EQ(painted(), expected);
}

// A restyle without a rebuild that changes or removes the string: the text
// box reads it through the element each time, so it draws the new string, and
// nothing once the rule is gone (under ASan a cached pointer is a
// use-after-free).
TEST_F(GeneratedTextTest, ARestyleWithoutARebuildChangesOrRemovesTheText) {
    build("<div id=\"d\"></div>", "body,div{margin:0;font-size:10px}#d::before{content:\"old\"}");
    using Generated = RenderObject::GeneratedBox;
    const TextBox* text = pseudo_text("d", Generated::BeforeText);
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->rendered_text(), "old");

    apply_styles("body,div{margin:0;font-size:10px}#d::before{content:\"newer\"}");
    lay_out();
    EXPECT_EQ(text->rendered_text(), "newer");
    EXPECT_EQ(joined(painted()), "newer");

    apply_styles("body,div{margin:0;font-size:10px}");
    EXPECT_EQ(text->get_computed_style(), nullptr);
    EXPECT_TRUE(text->source_text().empty());
    // The pseudo box has no style left and is a stray styleless box until
    // the rebuild drops it (it still takes a default line's height). What is
    // asserted is that the string that is gone is not drawn.
    lay_out();
    EXPECT_EQ(joined(painted()).find("newer"), std::string::npos);
}

// --- The CSS table display values: which box each one gets -----------------
//
// T-CSS-DISPLAY-TABLE-VALUE-1, layout half. `display: table` on an element that
// is not an HTML table tag (and on a generated box) is a BLOCK-LEVEL box that
// establishes its own block formatting context and takes a SHRINK-TO-FIT width:
// what CSS 2.1 §17.2.1's anonymous table wrapper gives a table whose only
// content is one anonymous cell. `inline-table` is the same box inline-level.
// Real table layout for these values is T-LAYOUT-DISPLAY-TABLE-FAMILY-1.
namespace {
class DisplayTableTest : public GeneratedBoxTest {};
}  // namespace

// The reported case, verbatim from seznam.cz's stylesheet:
// `.article:after{content:" ";display:table;clear:both}`. The `::after` gets a
// box, is placed below the float (it clears), and — a table with nothing in
// it — is no wider than its content, which is nothing. A block box in its
// place would also clear, but would fill the article's width; the width is
// what tells the table box from the stand-in it replaced.
TEST_F(DisplayTableTest, TheSeznamClearfixAfterGetsAnEmptyTableBoxThatClears) {
    build("<div id=\"a\" class=\"article\"><div style=\"float:left;width:50px;height:40px\"></div>x</div>",
          "body,div{margin:0;padding:0}"
          ".article{width:300px}"
          ".article:after{content:\" \";display:table;clear:both}");

    ASSERT_NE(box("a"), nullptr);
    const auto generated = generated_children(box("a"));
    ASSERT_EQ(generated.size(), 1u) << "display: table generates a box";
    EXPECT_EQ(generated[0]->generated_box(), RenderObject::GeneratedBox::After);
    EXPECT_FLOAT_EQ(generated[0]->get_rect().y - box("a")->get_rect().y, 40.0f) << "cleared below the float";
    EXPECT_FLOAT_EQ(generated[0]->get_rect().width, 0.0f) << "an empty table shrink-wraps to nothing";
    EXPECT_FALSE(generated[0]->is_inline_level());
    EXPECT_FLOAT_EQ(box("a")->get_rect().height, 40.0f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// `display: table` on a `<div>`: as wide as its content (a 60px float and the
// 40px word beside it), not as wide as its 400px container, and tall enough to
// hold the float, so the paragraph after it starts below the float.
TEST_F(DisplayTableTest, ADivWithDisplayTableShrinkWrapsAndContainsItsFloat) {
    build("<div id=\"outer\"><div id=\"t\"><div style=\"float:left;width:60px;height:50px\"></div>hello</div>"
          "<p id=\"after\">x</p></div>",
          "body,div,p{margin:0;padding:0}"
          "#outer{width:400px}"
          "#t{display:table}");

    ASSERT_NE(box("t"), nullptr);
    ASSERT_NE(box("after"), nullptr);
    EXPECT_FLOAT_EQ(box("t")->get_rect().width, 100.0f) << "60px float + 'hello' (5 x 8px)";
    EXPECT_FLOAT_EQ(box("t")->get_rect().height, 50.0f) << "contains its float";
    EXPECT_FLOAT_EQ(box("after")->get_rect().y - box("t")->get_rect().y, 50.0f);
    EXPECT_FALSE(box("t")->is_inline_level());
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The way pages centre a box of unknown width: `display: table; margin: 0
// auto`. Only a shrink-wrapped box has anything left over to centre.
TEST_F(DisplayTableTest, AutoMarginsCentreTheShrinkWrappedTable) {
    build("<div id=\"outer\"><div id=\"t\">hello</div></div>",
          "body,div{margin:0;padding:0}"
          "#outer{width:400px}"
          "#t{display:table;margin:0 auto;padding:0 10px}");

    ASSERT_NE(box("t"), nullptr);
    EXPECT_FLOAT_EQ(box("t")->get_rect().width, 60.0f) << "'hello' plus 10px padding each side";
    EXPECT_FLOAT_EQ(box("t")->get_rect().x - box("outer")->get_rect().x, 170.0f) << "(400 - 60) / 2";
}

// Percentage padding on a shrink-wrapped table. The width probes run through
// `layout()` with no containing block, so they resolve the percentage to zero
// and leave that zero on the box; the definite pass has to resolve it again
// before laying out (`begin_direct_layout_pass`). Without that the box kept
// its horizontal padding (re-added to the probed width) and silently lost the
// vertical one, and a percentage padding under a percentage min-width was lost
// outright. Numbers from Albers's probe in the S031 review: 11 characters are
// 88px, 5% of the 800px body is 40px, 10% of a 300px parent is 30px.
TEST_F(DisplayTableTest, PercentagePaddingIsResolvedAgainstTheContainingBlock) {
    build("<div id=\"all\">hello world</div><p id=\"after\">x</p>"
          "<div id=\"parent\"><div id=\"min\">x</div></div>",
          "body,div,p{margin:0;padding:0}"
          "#all{display:table;padding:5%}"
          "#parent{width:300px}"
          "#min{display:table;padding-left:10%;min-width:50%}");

    ASSERT_NE(box("all"), nullptr);
    ASSERT_NE(box("after"), nullptr);
    ASSERT_NE(box("min"), nullptr);
    EXPECT_FLOAT_EQ(box("all")->get_rect().width, 168.0f) << "88 + 2 x 40";
    EXPECT_FLOAT_EQ(box("all")->get_rect().height, 96.0f) << "16 + 2 x 40: the vertical padding is there too";
    EXPECT_FLOAT_EQ(box("after")->get_rect().y - box("all")->get_rect().y, 96.0f);
    EXPECT_FLOAT_EQ(box("min")->get_rect().width, 180.0f) << "min-width 150 + padding-left 30";
}

// Shrink-to-fit is min(max(min-content, available), max-content) (CSS 2.1
// §10.3.5). Content wider than the space takes ALL the space and wraps in it;
// it does not take the width of its widest wrapped line. And an author width
// is the width, percentage included.
TEST_F(DisplayTableTest, WiderContentTakesTheAvailableWidthAndAnAuthorWidthWins) {
    build("<div id=\"outer\"><div id=\"wide\">aaaa bbbb cccc</div><div id=\"full\">x</div></div>",
          "body,div{margin:0;padding:0}"
          "#outer{width:100px}"
          "#wide{display:table}"
          "#full{display:table;width:100%}");

    ASSERT_NE(box("wide"), nullptr);
    ASSERT_NE(box("full"), nullptr);
    EXPECT_FLOAT_EQ(box("wide")->get_rect().width, 100.0f) << "max-content 112 > 100 available";
    EXPECT_FLOAT_EQ(box("wide")->get_rect().height, 32.0f) << "wrapped onto two lines";
    EXPECT_FLOAT_EQ(box("full")->get_rect().width, 100.0f);
}

// `inline-table` is inline-level: it sits on the line between the text around
// it, as an atomic inline that shrink-wraps.
TEST_F(DisplayTableTest, InlineTableSitsOnTheLine) {
    build("<div id=\"line\">ab<div id=\"it\">cd</div><span id=\"next\">ef</span></div>",
          "body,div{margin:0;padding:0}"
          "#it{display:inline-table}");

    ASSERT_NE(box("line"), nullptr);
    ASSERT_NE(box("it"), nullptr);
    ASSERT_NE(box("next"), nullptr);
    EXPECT_TRUE(box("it")->is_inline_level());
    EXPECT_FLOAT_EQ(box("it")->get_rect().x - box("line")->get_rect().x, 16.0f) << "after 'ab'";
    EXPECT_FLOAT_EQ(box("it")->get_rect().width, 16.0f) << "shrink-wrapped to 'cd'";
    EXPECT_FLOAT_EQ(box("it")->get_rect().y, box("line")->get_rect().y) << "on the first line";
    EXPECT_FLOAT_EQ(box("next")->get_rect().x - box("line")->get_rect().x, 32.0f);
    EXPECT_FLOAT_EQ(box("line")->get_rect().height, 16.0f) << "one line";
}

// A REAL `<table>` keeps its tag-built `RenderTable` whatever `display` it
// computes — reset stylesheets write `table{display:table}`, and
// `display:inline-table` on a `<table>` is laid out block-level until
// T-LAYOUT-DISPLAY-TABLE-FAMILY-1. Such a table must not claim to be
// inline-level, or an inline around it would keep it as a child it never lays
// out instead of splitting around it.
TEST_F(DisplayTableTest, ARealTableIsLaidOutTheSameWhateverTableDisplayItComputes) {
    const auto table_rect = [&](const std::string& css) {
        build("<div><span id=\"s\">a<table id=\"t\"><tr><td>xyz</td></tr></table>b</span></div>",
              "body,div,table,td{margin:0;padding:0}" + css);
        const RenderObject* t = box("t");
        EXPECT_NE(t, nullptr);
        if (!t) return Rect{};
        EXPECT_FALSE(t->is_inline_level()) << css;
        return t->get_rect();
    };
    const Rect plain = table_rect("");
    EXPECT_GT(plain.width, 0.0f);
    EXPECT_GT(plain.height, 0.0f);
    for (const std::string css : {"table{display:table}", "table{display:inline-table}"}) {
        const Rect rect = table_rect(css);
        EXPECT_FLOAT_EQ(rect.x, plain.x) << css;
        EXPECT_FLOAT_EQ(rect.y, plain.y) << css;
        EXPECT_FLOAT_EQ(rect.width, plain.width) << css;
        EXPECT_FLOAT_EQ(rect.height, plain.height) << css;
    }
}

// The table-INTERNAL values keep the block box they had (and warn, which a
// test cannot see): a `display: table-cell` `<div>` fills its container rather
// than shrink-wrapping like a cell would.
TEST_F(DisplayTableTest, TableInternalValuesKeepABlockBoxUntilTheTableLayoutServesThem) {
    build("<div id=\"outer\"><div id=\"c\">x</div><span id=\"r\">y</span></div>",
          "body,div{margin:0;padding:0}"
          "#outer{width:300px}"
          "#c{display:table-cell}"
          "#r{display:table-row}");

    ASSERT_NE(box("c"), nullptr);
    ASSERT_NE(box("r"), nullptr);
    EXPECT_FLOAT_EQ(box("c")->get_rect().width, 300.0f);
    EXPECT_FLOAT_EQ(box("r")->get_rect().width, 300.0f) << "a span too: the value decides the box, not the tag";
    EXPECT_FALSE(box("r")->is_inline_level());
}

// --- Margins of atomic inlines take room on the line ------------------------
//
// T-LAYOUT-ATOMIC-INLINE-MARGIN-1 (and T-LAYOUT-INLINE-BLOCK-MARGIN-GAP-1, the
// same defect seen on the demo page). An inline-block, an inline-flex, an
// inline image and an inline with padding each put their BORDER box on the
// line, so their margins took no room.
namespace {

class AtomicInlineMarginTest : public GeneratedBoxTest {
protected:
    // The first box whose element has `name` among its classes.
    static const RenderObject* find_by_class(const RenderObject* node, std::string_view name) {
        if (!node) return nullptr;
        if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
            const auto* classes = element->find_attribute("class");
            if (classes && (" " + *classes + " ").find(" " + std::string(name) + " ") != std::string::npos) return node;
        }
        for (const auto& child : node->get_children()) {
            if (const auto* found = find_by_class(child.get(), name)) return found;
        }
        return nullptr;
    }
};

// The "Související témata:" row of a novinky.cz article as served on 2026-12-10
// ("Tank svobody..."), markup verbatim inside a 664px column (the width of its
// containing block on the live page), with every rule of the page's
// `app.002aaa10d86be231.css` that names `.f_jg`, `.f_iw`, `.f_ix` or `.f_iy`,
// in sheet order, and the two custom properties they read. HB painted
// "Související témata:Vojenský historický ústav Praha (VHÚ)Československo...":
// label and tags touching, and the two lines 16px apart.
//
// The engine's own print of the live page (`HB_DEBUG_LAYOUT_DUMP=f_jg`), which
// this fixture is asserted against first:
//   <span> class='f_iw' rect=(0,0 120.641x16) display=inline-block marg=(0,8,12,0)
//   <div>  class='f_ix' rect=(120.641,0 248.885x16) display=inline-block marg=(0,8,12,0)
//   <a>    class='c_N f_iy' display=inline pad=(0,8,0,0)
// The tag starts where the label ENDS (120.641), not 8px after it.
constexpr const char* kNovinkyRelatedTagsHtml =
    "<html><body><div id=\"col\" class=\"col\"><div class=\"f_jg\" data-dot=\"ogm-related-tags\"><span "
    "class=\"f_iw\">Souvisej\xC3\xAD"
    "c\xC3\xAD t\xC3\xA9mata:</span><div class=\"f_ix\"><a data-dot=\"atm-link\" href=\"https://www.nov"
    "inky.cz/tag/vojensky-historicky-ustav-praha-vhu-119998\" class=\"c_N f_iy\">Vojensk\xC3\xBD histor"
    "ick\xC3\xBD \xC3\xBAstav Praha (VH\xC3\x9A)</a></div><div class=\"f_ix\"><a data-dot=\"atm-link\" "
    "href=\"https://www.novinky.cz/tag/ceskoslovensko-3550\" class=\"c_N f_iy\">\xC4\x8C"
    "eskoslovensko</a></div><div class=\"f_ix\"><a data-dot=\"atm-link\" href=\"https://www.novinky.cz/"
    "tag/studena-valka-46273\" class=\"c_N f_iy\">Studen\xC3\xA1 v\xC3\xA1lka</a></div><div class=\"f_i"
    "x\"><a data-dot=\"atm-link\" href=\"https://www.novinky.cz/tag/zelezna-opona-9064\" class=\"c_N f_"
    "iy\">\xC5\xBD"
    "elezn\xC3\xA1 opona</a></div><div class=\"f_ix\"><a data-dot=\"atm-link\" href=\"https://www.novin"
    "ky.cz/tag/historie-31261\" class=\"c_N f_iy\">Historie</a></div><div class=\"f_ix\"><a data-dot=\""
    "atm-link\" href=\"https://www.novinky.cz/tag/usa-7003\" class=\"c_N f_iy\">USA</a></div></div></di"
    "v></body></html>";

constexpr const char* kNovinkyRelatedTagsCss =
    ":root{--color-gray-neutral:gray;--color-brick-base:#c00;--font-family-arial:Arial,sans-serif}"
    "body{margin:0}.col{width:664px}"
    ".c_N{-webkit-text-decoration:none;text-decoration:none}"
    ".f_iw{font-weight:700}"
    ".f_iw,.f_ix{display:inline-block;margin-bottom:.75rem;margin-right:.5rem}"
    ".f_iw{color:var(--color-brick-base)}"
    ".f_ix:not(:last-child):after{content:\"|\";display:inline-block}"
    ".f_ix{color:var(--color-gray-neutral)}"
    ".f_ix .c_N{color:var(--color-brick-base)}"
    ".f_iy{padding-right:.5rem}"
    ".f_jg{font-family:var(--font-family-arial);font-size:.875rem;line-height:1rem;margin-bottom:.75rem;"
    "padding:0 .75rem}"
    ".f_jg{margin-bottom:1.75rem;padding:0 1rem}"
    ".f_jg{padding:0}";

}  // namespace

TEST_F(AtomicInlineMarginTest, TheNovinkyRelatedTagsAreSpacedByTheirMargins) {
    build(kNovinkyRelatedTagsHtml, kNovinkyRelatedTagsCss);

    const RenderObject* row = find_by_class(root.get(), "f_jg");
    ASSERT_NE(row, nullptr);
    std::vector<const RenderObject*> items;
    for (const auto& child : row->get_children()) {
        if (dynamic_cast<const Element*>(child->get_dom_node())) items.push_back(child.get());
    }
    ASSERT_EQ(items.size(), 7u) << "the label and six tags";

    // The reported computed values, so the fixture IS the reported case.
    for (const RenderObject* item : items) {
        const auto* style = item->get_computed_style();
        ASSERT_NE(style, nullptr);
        EXPECT_EQ(style->display, ComputedStyle::Display::InlineBlock);
        EXPECT_FLOAT_EQ(style->margin.right, 8.0f);
        EXPECT_FLOAT_EQ(style->margin.bottom, 12.0f);
        EXPECT_FLOAT_EQ(style->margin.left, 0.0f);
        EXPECT_FLOAT_EQ(style->margin.top, 0.0f);
    }

    // On a line, each box starts 8px after the one before it ends; a box that
    // wrapped starts at the row's left edge, one MARGIN box (16 + 12) lower.
    size_t lines = 1;
    for (size_t i = 1; i < items.size(); ++i) {
        const Rect& prev = items[i - 1]->get_rect();
        const Rect& cur = items[i]->get_rect();
        if (cur.y == prev.y) {
            EXPECT_NEAR(cur.x, prev.x + prev.width + 8.0f, 0.01f) << "item " << i << ": margin-right of the one before";
        } else {
            ++lines;
            EXPECT_NEAR(cur.x, 0.0f, 0.01f) << "item " << i << " starts its line";
            EXPECT_NEAR(cur.y - prev.y, 28.0f, 0.01f) << "item " << i << ": the line above is 16px + 12px margin-bottom";
        }
        EXPECT_FLOAT_EQ(cur.height, 16.0f) << "item " << i << ": the margin is outside the box";
    }
    EXPECT_GE(lines, 2u) << "the fixture must wrap, as the live row does";
    EXPECT_NEAR(row->get_rect().height, 28.0f * static_cast<float>(lines), 0.01f);
    // Nothing reaches past the column because a margin was left out of a width.
    for (const RenderObject* item : items) {
        EXPECT_LE(item->get_rect().x + item->get_rect().width, 664.0f + 0.01f);
    }
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The backlog's two probes: "adjacent inline-block spans with margin-right:6px
// render touching" and "next box at x=30, not 36". Plus the left margin, a
// negative one, and a percentage (of the containing block's width).
TEST_F(AtomicInlineMarginTest, HorizontalMarginsOfInlineBlocksSeparateThem) {
    build("<div id=\"line\"><span id=\"a\" class=\"chip\"></span><span id=\"b\" class=\"chip\"></span>"
          "<span id=\"c\" class=\"chip left\"></span><span id=\"d\" class=\"chip back\"></span>"
          "<span id=\"e\" class=\"chip pct\"></span><span id=\"f\" class=\"chip\"></span></div>",
          "body,div{margin:0;padding:0}#line{width:400px}"
          ".chip{display:inline-block;width:30px;height:10px;margin-right:6px}"
          ".left{margin-left:4px}.back{margin-left:-10px}.pct{margin-left:10%;margin-right:5%}");

    EXPECT_NEAR(box("a")->get_rect().x, 0.0f, 0.01f);
    EXPECT_NEAR(box("b")->get_rect().x, 36.0f, 0.01f) << "30 + margin-right 6";
    EXPECT_NEAR(box("c")->get_rect().x, 76.0f, 0.01f) << "72 + its own margin-left 4";
    EXPECT_NEAR(box("d")->get_rect().x, 102.0f, 0.01f) << "112 pulled back by margin-left -10";
    EXPECT_NEAR(box("e")->get_rect().x, 178.0f, 0.01f) << "138 + 10% of 400";
    EXPECT_NEAR(box("f")->get_rect().x, 228.0f, 0.01f) << "208 + 5% of 400";
    for (const char* id : {"a", "b", "c", "d", "e", "f"}) {
        EXPECT_FLOAT_EQ(box(id)->get_rect().width, 30.0f) << id << ": a margin is not part of the box";
    }
}

// Vertical margins of an inline-block are part of the line (CSS 2.1 §10.8.1:
// the margin box), and its box sits inside them.
TEST_F(AtomicInlineMarginTest, VerticalMarginsOfAnInlineBlockMakeTheLineTaller) {
    build("<div id=\"plain\"><span class=\"chip\"></span></div>"
          "<div id=\"tall\"><span id=\"m\" class=\"chip v\"></span></div>",
          "body,div{margin:0;padding:0;line-height:0}"
          ".chip{display:inline-block;width:30px;height:10px}.v{margin-top:5px;margin-bottom:7px}");

    EXPECT_FLOAT_EQ(box("plain")->get_rect().height, 10.0f);
    EXPECT_FLOAT_EQ(box("tall")->get_rect().height, 22.0f) << "5 + 10 + 7";
    EXPECT_NEAR(box("m")->get_rect().y, 5.0f, 0.01f) << "below its margin-top (rects are parent-relative)";
    EXPECT_FLOAT_EQ(box("m")->get_rect().height, 10.0f);
}

// A shrink-to-fit parent is as wide as the margin boxes of what is on its
// line. The sizing code already counted a child's right margin from its x, so
// with the margin missing from x the parent was right and the children
// overlapped; this pins the two agreeing.
TEST_F(AtomicInlineMarginTest, AShrinkToFitParentHoldsTheMarginBoxesOnOneLine) {
    build("<div id=\"f\"><span id=\"a\" class=\"chip\"></span><span id=\"b\" class=\"chip\"></span></div>",
          "body,div{margin:0;padding:0}#f{display:inline-block}"
          ".chip{display:inline-block;width:30px;height:10px;margin-left:2px;margin-right:6px}");

    EXPECT_NEAR(box("f")->get_rect().width, 76.0f, 0.01f) << "2 x (2 + 30 + 6)";
    EXPECT_FLOAT_EQ(box("a")->get_rect().y, box("b")->get_rect().y) << "both fit on the one line";
    EXPECT_NEAR(box("a")->get_rect().x, 2.0f, 0.01f);
    EXPECT_NEAR(box("b")->get_rect().x, 40.0f, 0.01f);
}

// The other atomic inlines share the one helper: an inline-flex, an image, and
// an inline with padding (whose VERTICAL margins do nothing, CSS 2.1 §8.3).
TEST_F(AtomicInlineMarginTest, InlineFlexImagesAndPaddedInlinesKeepTheirMarginsToo) {
    build("<div id=\"flex\"><span id=\"x\" class=\"fx\"></span><span id=\"after-x\" class=\"chip\"></span></div>"
          "<div id=\"img\"><img id=\"i\" width=\"20\" height=\"10\"><span id=\"after-i\" class=\"chip\"></span></div>"
          "<div id=\"pad\"><span id=\"p\" class=\"padded\">ab</span><span id=\"after-p\" class=\"chip\"></span></div>"
          "<div id=\"pad0\"><span class=\"padded0\">ab</span><span class=\"chip\"></span></div>",
          "body,div{margin:0;padding:0;font-size:10px;line-height:10px}"
          ".chip{display:inline-block;width:30px;height:10px}"
          ".fx{display:inline-flex;width:20px;height:10px;margin:0 5px 0 3px}"
          "img{margin:0 5px 7px 3px}"
          ".padded{padding:0 4px;margin:20px 6px}.padded0{padding:0 4px}");

    EXPECT_NEAR(box("x")->get_rect().x, 3.0f, 0.01f);
    EXPECT_NEAR(box("after-x")->get_rect().x, 28.0f, 0.01f) << "3 + 20 + 5";

    EXPECT_NEAR(box("i")->get_rect().x, 3.0f, 0.01f);
    EXPECT_NEAR(box("after-i")->get_rect().x, 28.0f, 0.01f) << "3 + 20 + 5";
    EXPECT_FLOAT_EQ(box("i")->get_rect().width, 20.0f);
    EXPECT_GE(box("img")->get_rect().height, 17.0f) << "the image's margin-bottom is in the line";

    EXPECT_NEAR(box("p")->get_rect().x, 6.0f, 0.01f);
    EXPECT_NEAR(box("after-p")->get_rect().x, 6.0f + 18.0f + 6.0f, 0.01f) << "margin + (4 + 2 glyphs + 4) + margin";
    EXPECT_FLOAT_EQ(box("pad")->get_rect().height, box("pad0")->get_rect().height)
        << "a non-replaced inline's vertical margins take no room";
}

namespace {
class FlexItemBaseSizeTest : public GeneratedBoxTest {
protected:
    // The first box whose element carries `name` as one of its classes. The
    // live markup these fixtures are copied from has classes and no ids.
    static const RenderObject* find_by_class(const RenderObject* node, std::string_view name) {
        if (!node) return nullptr;
        if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
            if (const auto* attr = element->find_attribute("class")) {
                const std::string padded = " " + *attr + " ";
                if (padded.find(" " + std::string(name) + " ") != std::string::npos) return node;
            }
        }
        for (const auto& child : node->get_children()) {
            if (const auto* found = find_by_class(child.get(), name)) return found;
        }
        return nullptr;
    }

    const RenderObject* by_class(std::string_view name) {
        const auto* found = find_by_class(root.get(), name);
        EXPECT_NE(found, nullptr) << name;
        return found;
    }
};
}  // namespace

// The reported case (T-LAYOUT-FLEX-ITEM-NARROW-TEXT-1): the weather card on
// search.seznam.cz/?q=po%C4%8Das%C3%AD+praha, markup verbatim from the served page (the
// `<picture>`'s two `<source>`s left out: they make no box). Rules verbatim as
// reported: `.def944`, `.def944:after`, `.c8168c`, `.c8168c>span`, html at
// 10px. The rest is the computed style `HB_DEBUG_LAYOUT_DUMP=def944` printed
// on the live page: the card column 670 wide with padding (12,16,12,12), the
// icon box `display:flex; position:relative; overflow:hidden; width:168px;
// min-width:128px` around a 128x128 image, the temperature column
// `display:flex; flex-direction:column; min-width:100px; max-width:100px;
// margin:0 24px`.
//
// What `HB_DEBUG_FLEX=c8168c` printed there, definite pass, 642px row:
//   <div> class='c8168c' ... main_available=365
//     <span> basis_from=max-content-probe base=12.2773 ... final=12.2773
// with base=941.869 for the same span one pass earlier. The row is over-full,
// so `.def944` measures each item's automatic minimum, which lays `.c8168c`'s
// subtree out at 1px; `.c8168c` then asked the max-content probe for its
// span's base size, the probe was a cache hit, and the width was read off the
// 1px layout. The sentence came out one character per line, 12px wide and
// 2060px tall. Chrome: the span takes the 365px and wraps to three lines.
TEST_F(FlexItemBaseSizeTest, TheSeznamWeatherSentenceTakesTheWidthItsFlexContainerHas) {
    viewport = {0, 0, 1280, 800};
    build(
        "<div id=\"col\"><div class=\"fd9c6d e8b593\"><div class=\"def944\"><div class=\"c430f6 c78a8b\">"
        "<picture><img alt=\"Zata\xC5\xBE" "eno, d\xC3\xA9\xC5\xA1\xC5\xA5\" loading=\"lazy\" src=\"//d55"
        "-a.sdn.cz/d_55/c_data_gT_V/TmeH.png\"/></picture><span class=\"feff7f\"></span></div><div class="
        "\"d81a2c\"><span class=\"fbc892\">Aktu\xC3\xA1ln\xC3\xAD teplota</span><span class=\"f24082\">4\xC2\xB0<"
        "/span></div><div class=\"c8168c\"><span>Skoro zata\xC5\xBE" "eno, <b class=sec>siln\xC3\xBD d\xC3\xA9\xC5\xA1\xC5\xA5<"
        "/b>, denn\xC3\xAD teploty v rozmez\xC3\xAD <b class=sec>4 a\xC5\xBE 5 \xC2\xB0" "C</b>. Od jihoz\xC3\xA1p"
        "adu bude foukat <b class=sec>dosti \xC4\x8D" "erstv\xC3\xBD v\xC3\xADtr</b>. Bio p\xC5\x99" "edp"
        "ov\xC4\x9B\xC4\x8F hl\xC3\xA1s\xC3\xAD <b class=sec>stupe\xC5\x88 1</b> - m\xC3\xADrnou z\xC3\xA1t\xC4\x9B\xC5\xBE."
        "</span></div></div></div></div>",
        "html{font-size:10px}body{margin:0}"
        "#col{width:670px}"
        ".fd9c6d{padding:12px 16px 12px 12px}"
        ".def944{align-items:center;display:flex;min-height:14.4rem}"
        ".def944:after{content:\"\";min-height:inherit}"
        ".c430f6{display:flex;position:relative;overflow:hidden;width:168px;min-width:128px;"
        "justify-content:center;align-items:center}"
        ".c430f6 img{width:128px;height:128px}"
        ".feff7f{display:block;position:absolute;width:100%;height:100%}"
        ".d81a2c{display:flex;flex-direction:column;min-width:100px;max-width:100px;margin:0 24px}"
        ".fbc892{margin-bottom:8px}"
        ".c8168c{display:flex}"
        ".c8168c>span{word-wrap:break-word;font-size:1.4rem;line-height:2rem;white-space:normal}");

    const RenderObject* row = by_class("def944");
    const RenderObject* text_column = by_class("c8168c");
    ASSERT_NE(row, nullptr);
    ASSERT_NE(text_column, nullptr);
    ASSERT_EQ(text_column->get_children().size(), 1u);
    const RenderObject* sentence = text_column->get_children().front().get();

    EXPECT_FLOAT_EQ(row->get_rect().width, 642.0f);
    // 642 - the icon at its 128px floor - the 100px column and its 48px of
    // margin = 366. One pixel of slack for the empty `::after` item.
    EXPECT_NEAR(text_column->get_rect().width, 366.0f, 1.5f);
    EXPECT_FLOAT_EQ(sentence->get_rect().width, text_column->get_rect().width)
        << "the sentence is the only item of its flex container: its max-content width does not fit, so it "
           "shrinks to the container, not to its own narrowest";
    EXPECT_LE(sentence->get_rect().height, 100.0f) << "a few 20px lines, not one per character";
    EXPECT_FLOAT_EQ(row->get_rect().height, 144.0f) << "the row is as tall as its `min-height: 14.4rem`";
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// T-LAYOUT-SEZNAM-PODCAST-LIST-NARROW-1, the same defect one level up: the
// podcast list ("Poslechnete si") on seznam.cz. Markup of the column chain and of
// the second list item verbatim from the served page (wrappers that carry no
// declaration left out). Computed styles as `HB_DEBUG_FLEX` and
// `HB_DEBUG_LAYOUT_DUMP` printed them on the live page: `.ogm-columns` a
// wrapping flex row 1118 wide; its columns sized by an authored width, 576.329
// and 482.641; the column a column flex container; `<li>` a flex row with
// `box-sizing: border-box` and a 5px bottom margin; `__content` a column flex
// container.
//
// Nothing in this row shrinks. The column has an AUTHORED width, so its
// automatic minimum is measured when its base size is resolved, and that is
// what leaves the whole column laid out at 1px. Printed before the fix:
//   <li> class='mol-gadget-podcast-tab-item' row ... main_available=482.641
//     <div> class='..__content' basis_from=max-content-probe base=81.5117
// and after: base=563.221 floor=81.5117 final=482.641.
TEST_F(FlexItemBaseSizeTest, TheSeznamPodcastTitleTakesItsColumnWidth) {
    viewport = {0, 0, 1280, 800};
    build(
        "<div class=\"d-flex flex-wrap ogm-columns\"><div class=\"ogm-columns__column--1 ogm-columns__col"
        "umn\"></div><div class=\"draggable-content d-flex flex-column position-relative ogm-columns__col"
        "umn--2 ogm-columns__column ogm-columns__column--last\"><div class=\"gadget__content\"><ul class="
        "\"ogm-gadget-podcast-tab\"><li class=\"mol-gadget-podcast-tab-item\"><div class=\"mol-gadget-pod"
        "cast-tab-item__content\"><h3><a href=\"#\" title=\"Z\xC3\xA1kulis\xC3\xAD n\xC3\xA1rodn\xC3\xADh"
        "o t\xC3\xBDmu\" target=\"_blank\" class=\"atm-link mol-gadget-podcast-tab-item__title\" rel=\"no"
        "opener\">Z\xC3\xA1kulis\xC3\xAD n\xC3\xA1rodn\xC3\xADho t\xC3\xBDmu a jak\xC3\xBD odkaz zanechal"
        "i nov\xC3\xAD \xC4\x8Dlenov\xC3\xA9 S\xC3\xADn\xC4\x9B sl\xC3\xA1vy? | Hokej bez \xC4\x8D" "erve"
        "n\xC3\xA9</a>  <a href=\"#\" title=\"Fokus podcast \xC4\x8CT sport\" target=\"_blank\" class=\"a"
        "tm-link mol-gadget-podcast-tab-item__source\" rel=\"noopener\">Fokus podcast \xC4\x8CT sport</a>"
        "</h3></div></li></ul></div></div></div>",
        "body{margin:0}ul{margin:0;padding:0;list-style:none}h3{margin:0;font-size:16px}"
        ".d-flex{display:flex}.flex-wrap{flex-wrap:wrap}.flex-column{flex-direction:column}"
        ".position-relative{position:relative}"
        ".ogm-columns{width:1118px}"
        ".ogm-columns__column--1{width:576.329px}"
        ".ogm-columns__column--last{width:482.641px}"
        ".ogm-gadget-podcast-tab{position:relative;margin-top:12px}"
        ".mol-gadget-podcast-tab-item{display:flex;box-sizing:border-box;margin-bottom:5px}"
        ".mol-gadget-podcast-tab-item__content{display:flex;flex-direction:column;box-sizing:border-box}");

    const RenderObject* item = by_class("mol-gadget-podcast-tab-item");
    const RenderObject* content = by_class("mol-gadget-podcast-tab-item__content");
    ASSERT_NE(item, nullptr);
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->get_children().size(), 1u);
    const RenderObject* heading = content->get_children().front().get();

    EXPECT_NEAR(item->get_rect().width, 482.641f, 0.01f);
    EXPECT_NEAR(content->get_rect().width, 482.641f, 0.01f)
        << "the title is wider than the column, so its box shrinks to the column and wraps there";
    EXPECT_NEAR(heading->get_rect().width, 482.641f, 0.01f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The mechanism on its own, in both directions that asked the probe and then
// read the tree. `#col` has an authored width, so the row measures its
// automatic minimum and leaves `#col`'s subtree laid out at 1px. `#col` is
// then laid out for real and needs its item's max-content width: as the flex
// base size in a row, and as the shrink-to-fit cross size in a column that
// does not stretch. Twelve 4-letter words at 8px a letter are 472px, the
// longest word 32px, the container 200px.
TEST_F(FlexItemBaseSizeTest, AnItemMeasuredAfterAnAncestorMeasuredItsMinimumStillGetsItsMaxContentSize) {
    const std::string words = "aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll";
    for (const std::string direction : {"row", "column"}) {
        build("<div id=\"row\"><div id=\"col\"><div id=\"item\">" + words + "</div></div></div>",
              "body{margin:0;font-size:16px}"
              "#row{display:flex;width:400px}"
              "#col{display:flex;width:50%;align-items:flex-start;flex-direction:" +
                  direction + "}");
        ASSERT_NE(box("item"), nullptr);
        EXPECT_FLOAT_EQ(box("col")->get_rect().width, 200.0f) << direction;
        EXPECT_FLOAT_EQ(box("item")->get_rect().width, 200.0f)
            << direction << ": 472px of text in a 200px container takes the 200px, not its longest word";
        EXPECT_LAYOUT_INVARIANTS(*root, viewport);
    }
}

// A third reader, which needs no outer flex row at all (Albers's probe, S055#2):
// a table cell holding a flex row. The cell measures its minimum and then its
// maximum, and the maximum was read off the rects the minimum pass had left,
// so the column was as wide as the longest word and the table was 36px wide in
// a 300px block (one 32px word plus the cell's padding). Chrome: the table
// takes the 300px and the text wraps in it. Fixed by the FLEX half of S055 (the
// item's recorded probe), not by the `intrinsic_width` half: with only that
// half reverted this test still passes. Pinned here because no test named a
// table. The same 472px of text as above; the table is left with its
// default cell padding and border spacing, as in the probe.
TEST_F(FlexItemBaseSizeTest, ATableCellHoldingAFlexRowIsAsWideAsItsBlockNotItsLongestWord) {
    const std::string words = "aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll";
    build("<div id=\"block\"><table id=\"table\"><tr><td id=\"cell\"><div id=\"row\"><span id=\"item\">" + words +
              "</span></div></td></tr></table></div>",
          "body{margin:0;font-size:16px}"
          "#block{width:300px}"
          "#row{display:flex}");
    ASSERT_NE(box("item"), nullptr);
    EXPECT_FLOAT_EQ(box("table")->get_rect().width, 300.0f)
        << "472px of text: the table fills its 300px block and the text wraps";
    EXPECT_GT(box("item")->get_rect().width, 250.0f) << "the item has the cell's width, not one 32px word";
    EXPECT_LE(box("item")->get_rect().width, 300.0f);
    EXPECT_GT(box("item")->get_rect().height, box("row")->get_rect().height * 0.99f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The second reader of the same stale rects, one level up, and the
// novinky.cz half of T-LAYOUT-SEZNAM-PODCAST-LIST-NARROW-1: the article
// byline. Markup verbatim from the served article (the `<svg>` contents left
// out), computed styles as `HB_DEBUG_LAYOUT_DUMP=f_g8` / `=g_ds` printed them
// on the live page: `.f_g5` a column flex container 664 wide, `.f_g8` a column
// with `align-items: flex-start`, `.f_hc` a row, `.g_gi` a block, `.g_ds` a row
// of the avatars (`.g_dv`: 48px high, 12px right padding, two 36px
// inline-blocks holding 48px icons) and `.g_dt`, a column holding the names
// and the "vybrat autory" button. The 664px article column is stood in for by
// a flex item with that width, which is what makes a row measure its minimum.
//
// `.f_g8` does not stretch its item, so it asks for `.f_hc`'s max-content
// width, and that is derived by walking down through `.g_gi` and `.g_ds` to
// the two items. Both had been probed, so the pass measuring `.f_hc` skipped
// laying them out again, and their rects were still the 1px layout an
// ancestor's minimum had left. Printed by `HB_DEBUG_FLEX` on the live page:
//   <div> class='f_hc' row constraint=definite main_available=138.087
//     <div> class='g_gi' basis_from=max-content-probe base=266.746 ...
// 138.087 is 84 + 0.5 + 53.587, the avatars and the longest NAME. The names
// then overlapped the second avatar. Chrome: one line, "Jaroslav Soukup, Jan
// Sponar", beside both avatars.
TEST_F(FlexItemBaseSizeTest, TheNovinkyBylineIsMeasuredFromItsItemsProbesNotTheirCurrentRects) {
    viewport = {0, 0, 1280, 800};
    build(
        "<div id=\"page\"><div id=\"article\"><div class=\"f_g5 ogm-article-author-header--with-tts f_g6"
        "\" data-dot=\"ogm-article-author-header\"><div class=\"f_g8 f_g9 f_hb\"><div class=\"f_hc\"><div"
        " class=\"g_gi\" data-dot=\"mol-author\"><div class=\"g_ds g_hm\" data-dot=\"mol-author_content\""
        "><div class=\"g_dv\" data-dot=\"mol-author_photos\"><div class=\"c_G g_dw\"><svg class=\"c_hA c_"
        "E atm-avatar__icon--placeholder\"></svg></div><div class=\"c_G g_dw\"><svg class=\"c_hA c_E\"></"
        "svg></div></div><div class=\"g_dt\"><div class=\"mol-author_names\" data-dot=\"mol-author_names"
        "\"><span class=\"g_gh\"><a data-dot=\"atm-link\" href=\"#\" class=\"c_N\">Jaroslav Soukup</a><sp"
        "an>, </span></span><span class=\"g_gh\"><a data-dot=\"atm-link\" href=\"#\" class=\"c_N\">Jan \xC5\xA0p"
        "onar</a></span></div><div class=\"g_dx\" data-dot=\"mol-author_subscribe-btn-modal\"><button ari"
        "a-controls=\"subscribe-modal-2\" aria-expanded=\"false\" class=\"g_dy\" id=\"subscribe-modal-tog"
        "gle-2\" type=\"button\">vybrat autory ke sledov\xC3\xA1n\xC3\xAD<svg aria-label=\"rozbalit\" cla"
        "ss=\"c_L atm-icon__atoms-expand g_dz\" viewBox=\"0 0 16 16\"></svg></button></div></div></div></"
        "div></div></div></div></div></div>",
        "body{margin:0;font-size:14px}button{border:0;padding:0;margin:0;font-size:12px}"
        "#page{display:flex}#article{width:664px}"
        ".f_g5{display:flex;flex-direction:column;justify-content:space-between;gap:0.5px;margin-bottom:16px}"
        ".f_g8{display:flex;flex-direction:column;justify-content:center;align-items:flex-start;gap:1px}"
        ".f_hc{display:flex;align-items:center;gap:1px}"
        ".g_ds{display:flex;gap:0.5px}"
        ".g_dv{height:48px;padding-right:12px}"
        ".g_dw{display:inline-block;position:relative;width:36px}"
        ".c_hA{width:48px;height:48px}"
        ".g_dt{display:flex;flex-direction:column;justify-content:center}"
        ".g_dx{position:relative;margin-top:4px}"
        ".g_dy{display:flex;align-items:center}"
        ".g_dz{width:16px;height:16px}");

    const RenderObject* line = by_class("f_hc");
    const RenderObject* avatars = by_class("g_dv");
    const RenderObject* text = by_class("g_dt");
    const RenderObject* names = by_class("mol-author_names");
    ASSERT_NE(line, nullptr);
    ASSERT_NE(avatars, nullptr);
    ASSERT_NE(text, nullptr);
    ASSERT_NE(names, nullptr);

    // "Jaroslav Soukup" + ", " + "Jan Sponar" (the S with caron is two bytes
    // to the test font): 28 units of 7px.
    const float names_width = 28.0f * 7.0f;
    EXPECT_FLOAT_EQ(avatars->get_rect().width, 84.0f) << "both avatars: 36 + 36 + 12 of padding";
    EXPECT_FLOAT_EQ(text->get_rect().width, names_width) << "as wide as the names on one line";
    EXPECT_FLOAT_EQ(text->get_rect().x, 84.5f) << "beside the avatars, not over the second one";
    EXPECT_FLOAT_EQ(line->get_rect().width, 84.0f + 0.5f + names_width);
    EXPECT_LE(names->get_rect().height, 20.0f) << "one line";
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// T-LAYOUT-FLOAT-SHRINK-TO-FIT-1 (and T-LAYOUT-FLOAT-EMPTY-PSEUDO-WIDTH-1, the
// report that made it a release stop). CSS 2.1 §10.3.5: a float with `width:
// auto` is shrink-to-fit, min(max(preferred minimum, available), preferred).
// Every auto-width float that is a block container used to be as wide as its
// containing block. The expected numbers are Chrome's for the same markup
// (headless, 2026-12-11) wherever they do not depend on a font.
namespace {
class FloatShrinkToFitTest : public GeneratedBoxTest {
protected:
    // `.p` is the 200px containing block, `.f` the float, `.ib` a 60x20 word.
    void build_case(std::string_view body, const std::string& extra_css = {}) {
        build(body, "body,div,ul,li,p{margin:0;padding:0}"
                    ".p{width:200px}"
                    ".f{float:left}"
                    ".ib{display:inline-block;width:60px;height:20px;vertical-align:top}" +
                        extra_css);
    }
    float x(std::string_view id) { return box(id)->get_rect().x; }
    float y(std::string_view id) { return box(id)->get_rect().y; }
    float width(std::string_view id) { return box(id)->get_rect().width; }
    float height(std::string_view id) { return box(id)->get_rect().height; }
};
}  // namespace

// The reported case: DuckDuckGo's bot-check page, captured 2026-12-11. Two of
// its nine tiles as served, and every rule that reaches them, verbatim. The
// tile is made square by an EMPTY float whose `padding-top: 100%` is the
// tile's width; the float must be 0 wide, or the `<label>` holding the picture
// has no room beside it, drops below it, and `overflow: hidden` on the 100px
// tile cuts the picture off. Reported (Albers, `HB_DEBUG_LAYOUT_DUMP`):
// `<::before> rect=(3,3 99x99) float=1 width=auto`, `<label> rect=(3,102 ...)`.
TEST_F(FloatShrinkToFitTest, TheDuckDuckGoTileFloatIsZeroWideAndThePictureStaysInTheTile) {
    build("<div class=\"anomaly-modal__puzzle-margins\"><div class=\"anomaly-modal__puzzle\">"
          "<div class=\"anomaly-modal__box\" id=\"t0\" data-index=\"0\">"
          "<label class=\"\" id=\"l0\" for=\"image-check_80dbb8e3c60214dd0db866219aa08550\" "
          "data-testid=\"anomaly-modal-tile-0\">"
          "<input type=\"checkbox\" class=\"anomaly-modal__check\" "
          "name=\"image-check_80dbb8e3c60214dd0db866219aa08550\" id=\"image-check_80dbb8e3c60214dd0db866219aa08550\">"
          "<img class=\"anomaly-modal__image\" alt=\" \" id=\"i0\" "
          "src=\"../assets/anomaly/images/challenge/80dbb8e3c60214dd0db866219aa08550.jpg\" "
          "data-id=\"80dbb8e3c60214dd0db866219aa08550.jpg\" data-testid=\"anomaly-modal-image-0\"></img>"
          "</label></div>"
          "<div class=\"anomaly-modal__box\" id=\"t1\" data-index=\"1\">"
          "<label class=\"\" id=\"l1\" for=\"image-check_b264fb3be3d9c41eb2f49e653a8b27e7\" "
          "data-testid=\"anomaly-modal-tile-1\">"
          "<input type=\"checkbox\" class=\"anomaly-modal__check\" "
          "name=\"image-check_b264fb3be3d9c41eb2f49e653a8b27e7\" id=\"image-check_b264fb3be3d9c41eb2f49e653a8b27e7\">"
          "<img class=\"anomaly-modal__image\" alt=\" \" id=\"i1\" "
          "src=\"../assets/anomaly/images/challenge/b264fb3be3d9c41eb2f49e653a8b27e7.jpg\" "
          "data-id=\"b264fb3be3d9c41eb2f49e653a8b27e7.jpg\" data-testid=\"anomaly-modal-image-1\"></img>"
          "</label></div>"
          "</div></div>",
          "body{margin:0}"
          ".anomaly-modal__puzzle{display:flex;display:-webkit-flex;flex-direction:row;-webkit-flex-direction:row;"
          "flex-wrap:wrap;-webkit-flex-wrap:wrap;margin:0 -2.5px}"
          ".anomaly-modal__puzzle-margins{max-width:310px;margin:14px auto 20px auto}"
          ".anomaly-modal__puzzle-margins{width:310px}"
          ".anomaly-modal__box{position:relative;flex-grow:1;-webkit-flex-grow:1;width:100px;height:100px;"
          "flex-basis:30%;-webkit-flex-basis:30%;box-sizing:border-box;-webkit-box-sizing:border-box;"
          "overflow:hidden;padding:1px}"
          ".anomaly-modal__box{padding:3px}"
          ".anomaly-modal__box:before{content:\"\";display:block;padding-top:100%;float:left}"
          ".anomaly-modal__box label::before{display:block;content:\"\\2588\";font-size:1000px;position:absolute;"
          "color:rgba(0,0,0,0)}"
          ".anomaly-modal__image{width:100%;height:100%;background-size:cover;-webkit-background-size:cover;"
          "background-position:center;border-radius:8px;padding:0;flex-grow:1;max-width:100%;z-index:-1}"
          ".anomaly-modal__check{display:none;top:12px;left:12px}");

    for (const char* id : {"t0", "t1"}) {
        const RenderObject* tile = box(id);
        ASSERT_NE(tile, nullptr);
        const auto generated = generated_children(tile);
        ASSERT_EQ(generated.size(), 1u) << id;
        const Rect square = generated[0]->get_rect();
        // The tile's content width, whichever way the row sized the tile: the
        // tile is 100px wide as a block and wider as a flex item, and this test
        // is about the float inside it either way.
        const float content_width = tile->get_rect().width - 6.0f;
        EXPECT_FLOAT_EQ(square.width, 0.0f) << id << ": an empty float is as wide as its content, which is nothing";
        EXPECT_FLOAT_EQ(square.height, content_width) << id << ": padding-top 100% of the tile's content width";
        EXPECT_FLOAT_EQ(square.x, 3.0f) << id;
        EXPECT_FLOAT_EQ(square.y, 3.0f) << id;
    }
    for (const char* id : {"l0", "l1"}) {
        ASSERT_NE(box(id), nullptr);
        EXPECT_FLOAT_EQ(y(id), 3.0f) << id << ": the label starts beside the float, at the top of the tile";
        EXPECT_FLOAT_EQ(x(id), 3.0f) << id;
    }
    for (const char* id : {"i0", "i1"}) {
        ASSERT_NE(box(id), nullptr);
        EXPECT_GT(width(id), 90.0f) << id << ": the picture fills the tile";
        EXPECT_FLOAT_EQ(y(id), 0.0f) << id << ": on the label's first line, inside the tile's 100px";
    }
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The shape the ticket was filed with (Albers, 2026-12-10): `::before {
// content: "F"; float: left }` was 195px wide in a 200px block, "the same as
// a DOM float". One 8px character in the test font (Chrome: 8.8px in its own),
// and the text after it starts beside it on the same line.
TEST_F(FloatShrinkToFitTest, AFloatedLetterIsOneLetterWideGeneratedOrNot) {
    build_case("<div class=\"p pf\" id=\"pf\">text after</div>"
               "<div class=\"p\" id=\"dom\"><div class=\"f\" id=\"f\">F</div>after</div>",
               ".pf::before{content:\"F\";float:left}");

    const auto generated = generated_children(box("pf"));
    ASSERT_EQ(generated.size(), 1u);
    EXPECT_FLOAT_EQ(generated[0]->get_rect().width, 8.0f) << "the generated float";
    EXPECT_FLOAT_EQ(height("pf"), 16.0f) << "one line: the text sits beside the float, not under it";
    EXPECT_FLOAT_EQ(width("f"), 8.0f) << "the DOM float";
    EXPECT_FLOAT_EQ(height("dom"), 16.0f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The oldest float idiom there is: `li { float: left }` for a horizontal menu.
// Chrome: three 60px items at x = 0, 60, 120 on one row. Each used to be 200px
// wide, so the menu was a column.
TEST_F(FloatShrinkToFitTest, FloatedListItemsSitSideBySide) {
    build_case("<ul class=\"p\" style=\"list-style:none\">"
               "<li class=\"f\" id=\"a\"><i class=\"ib\"></i></li>"
               "<li class=\"f\" id=\"b\"><i class=\"ib\"></i></li>"
               "<li class=\"f\" id=\"c\"><i class=\"ib\"></i></li></ul>");

    EXPECT_FLOAT_EQ(width("a"), 60.0f);
    EXPECT_FLOAT_EQ(width("b"), 60.0f);
    EXPECT_FLOAT_EQ(width("c"), 60.0f);
    EXPECT_FLOAT_EQ(x("b") - x("a"), 60.0f);
    EXPECT_FLOAT_EQ(x("c") - x("a"), 120.0f);
    EXPECT_FLOAT_EQ(y("b"), y("a")) << "one row";
    EXPECT_FLOAT_EQ(y("c"), y("a"));
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// `float: right` with an auto width goes to the right edge only if it is
// narrower than the block. Chrome: x = 140.
TEST_F(FloatShrinkToFitTest, ARightFloatReachesTheRightEdge) {
    build_case("<div class=\"p\"><div class=\"f\" id=\"r\" style=\"float:right\"><i class=\"ib\"></i></div></div>");

    EXPECT_FLOAT_EQ(width("r"), 60.0f);
    EXPECT_FLOAT_EQ(x("r"), 140.0f);
}

// The three terms of min(max(preferred minimum, available), preferred), one
// float each. Chrome: 120 (content fits: preferred), 200 with two lines
// (content does not fit: available, and it wraps inside), 260 (an unbreakable
// 260px word: the preferred minimum, overflowing the block).
TEST_F(FloatShrinkToFitTest, TheWidthIsPreferredThenAvailableThenPreferredMinimum) {
    build_case("<div class=\"p\"><div class=\"f\" id=\"fits\"><i class=\"ib\"></i><i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"wraps\"><i class=\"ib\"></i><i class=\"ib\"></i>"
               "<i class=\"ib\"></i><i class=\"ib\"></i><i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"wide\"><i class=\"ib\" style=\"width:260px\"></i></div></div>");

    EXPECT_FLOAT_EQ(width("fits"), 120.0f);
    EXPECT_FLOAT_EQ(height("fits"), 20.0f);
    EXPECT_FLOAT_EQ(width("wraps"), 200.0f);
    EXPECT_FLOAT_EQ(height("wraps"), 40.0f) << "three words on the first line, two on the second";
    EXPECT_FLOAT_EQ(width("wide"), 260.0f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The fitted width is a border-box width with the float's own padding and
// border in it, its margins come out of the available width, and min-/max-width
// clamp it. Chrome: 84, 180 at x = 10, 150, 50, and 80 for a `padding-left:
// 10%` float (10% of the 200px block, which the probes cannot see).
TEST_F(FloatShrinkToFitTest, PaddingBorderMarginAndMinMaxWidthAllCount) {
    build_case("<div class=\"p\"><div class=\"f\" id=\"pb\" style=\"padding:10px;border:2px solid #333\">"
               "<i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"m\" style=\"margin:0 10px\"><i class=\"ib\"></i>"
               "<i class=\"ib\"></i><i class=\"ib\"></i><i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"min\" style=\"min-width:150px\"><i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"max\" style=\"max-width:50px\"><i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"pct\" style=\"padding-left:10%\"><i class=\"ib\"></i></div></div>");

    EXPECT_FLOAT_EQ(width("pb"), 84.0f);
    EXPECT_FLOAT_EQ(width("m"), 180.0f);
    EXPECT_FLOAT_EQ(x("m"), 10.0f);
    EXPECT_FLOAT_EQ(width("min"), 150.0f);
    EXPECT_FLOAT_EQ(width("max"), 50.0f);
    EXPECT_FLOAT_EQ(width("pct"), 80.0f);
}

// What is INSIDE the float is laid out at the fitted width, not at the width
// the float was measured at: a block child fills it (Chrome: 120, the wider
// sibling's two words), a `width: 50%` child is half of it (30 of 60), and a
// floated flex row is the sum of its items (100).
TEST_F(FloatShrinkToFitTest, TheContentIsLaidOutAtTheFittedWidth) {
    build_case("<div class=\"p\"><div class=\"f\" id=\"blocks\"><div id=\"one\"><i class=\"ib\"></i></div>"
               "<div id=\"two\"><i class=\"ib\"></i><i class=\"ib\"></i></div></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"half\"><div id=\"inner\" style=\"width:50%;height:10px\"></div>"
               "<i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"row\" style=\"display:flex\">"
               "<div style=\"width:50px;height:20px\"></div><div style=\"width:50px;height:20px\"></div></div></div>");

    EXPECT_FLOAT_EQ(width("blocks"), 120.0f);
    EXPECT_FLOAT_EQ(width("one"), 120.0f);
    EXPECT_FLOAT_EQ(width("two"), 120.0f);
    EXPECT_FLOAT_EQ(width("half"), 60.0f);
    EXPECT_FLOAT_EQ(width("inner"), 30.0f);
    EXPECT_FLOAT_EQ(width("row"), 100.0f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// A width somebody stated is not fitted: Chrome 70 and 100 (50% of 200), as
// before. And several auto floats in a row wrap as floats do: three fit in
// 200px, the fourth goes under the first.
TEST_F(FloatShrinkToFitTest, AStatedWidthStandsAndFittedFloatsWrapAsFloats) {
    build_case("<div class=\"p\"><div class=\"f\" id=\"px\" style=\"width:70px\"><i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"pc\" style=\"width:50%\"><i class=\"ib\"></i></div></div>"
               "<div class=\"p\"><div class=\"f\" id=\"a\"><i class=\"ib\"></i></div>"
               "<div class=\"f\" id=\"b\"><i class=\"ib\"></i></div><div class=\"f\" id=\"c\"><i class=\"ib\"></i></div>"
               "<div class=\"f\" id=\"d\"><i class=\"ib\"></i></div></div>");

    EXPECT_FLOAT_EQ(width("px"), 70.0f);
    EXPECT_FLOAT_EQ(width("pc"), 100.0f);
    EXPECT_FLOAT_EQ(x("b"), 60.0f);
    EXPECT_FLOAT_EQ(x("c"), 120.0f);
    EXPECT_FLOAT_EQ(y("c"), y("a"));
    EXPECT_FLOAT_EQ(x("d"), 0.0f);
    EXPECT_FLOAT_EQ(y("d") - y("a"), 20.0f);
}

// S084, Albers's review of the change above: three shapes it made worse, and
// the same defects where they were already wrong. Built from his probe page
// verbatim (`albers-fl-probe/gen.py`): each case sits in a `.host` of the
// stated width, words are fixed-width inline-blocks so no number depends on a
// font, and the expected numbers are headless Chrome's for that page.
namespace {
class FloatIntrinsicReviewTest : public FloatShrinkToFitTest {
protected:
    // `<i>` word `px` wide and 10 tall, as `w()` in the generator.
    static std::string w(int px) {
        return "<i style=\"display:inline-block;width:" + std::to_string(px) + "px;height:10px;background:#48c\"></i>";
    }
    static std::string host(int width, const std::string& html) {
        return "<div class=host style=\"width:" + std::to_string(width) + "px\">" + html + "</div>";
    }
    void build_probe(const std::string& body) {
        build(body,
              "body{margin:0;font:16px/1 sans-serif} .host{margin:0 0 30px "
              "0;background:#f4f4f4;overflow:hidden;display:flow-root}"
              ".f{float:left;background:rgba(0,128,0,.25)} i{vertical-align:top}");
    }
};
}  // namespace

// Must-fix 1. Floats inside an auto-width float sit side by side, so the outer
// float's max-content is their SUM; it was the widest one, and the menu was
// laid out as a column at that width. Chrome: 180 with the items at 0/60/120 on
// one row (zq10); 110 for a float beside a 70px word (zq11); the Cat page's
// `ul#footer-icons` shape, a right float holding two left floats, 200 at
// x = 200 with the items at 0 and 100 (zq40); a right float beside the word,
// 110 (zq41); a left and a right float, 90 (zq47). And where they do NOT sit
// side by side, they do not add: a block after two floats, 80 (zq43), and a
// cleared float, 40 (zq44).
TEST_F(FloatIntrinsicReviewTest, FloatsInsideAFloatAreSummedWhereTheySitSideBySide) {
    build_probe(
        host(400, "<div id=zq10 class=f><div id=zq10a class=f>" + w(60) + "</div><div id=zq10b class=f>" + w(60) +
                      "</div><div id=zq10c class=f>" + w(60) + "</div></div>") +
        host(400, "<div id=zq11 class=f><div class=f>" + w(40) + "</div>" + w(70) + "</div>") +
        host(400,
             "<ul id=zq40 class=f style=\"float:right;list-style:none;margin:0;padding:0\"><li id=zq40a "
             "class=f>" +
                 w(100) + "</li><li id=zq40b class=f>" + w(100) + "</li></ul>") +
        host(400, "<div id=zq41 class=f><div class=f style=\"float:right\">" + w(40) + "</div>" + w(70) + "</div>") +
        host(400, "<div id=zq47 class=f><div class=f>" + w(40) + "</div><div class=f style=\"float:right\">" + w(50) +
                      "</div></div>") +
        host(400, "<div id=zq43 class=f><div class=f>" + w(40) + "</div><div class=f>" + w(40) + "</div><div>" + w(50) +
                      "</div></div>") +
        host(400, "<div id=zq44 class=f><div class=f>" + w(40) + "</div><div class=f style=\"clear:left\">" + w(40) +
                      "</div></div>"));

    EXPECT_FLOAT_EQ(width("zq10"), 180.0f);
    EXPECT_FLOAT_EQ(x("zq10a"), 0.0f);
    EXPECT_FLOAT_EQ(x("zq10b"), 60.0f);
    EXPECT_FLOAT_EQ(x("zq10c"), 120.0f);
    EXPECT_FLOAT_EQ(y("zq10c"), y("zq10a")) << "one row";
    EXPECT_FLOAT_EQ(width("zq11"), 110.0f);
    EXPECT_FLOAT_EQ(width("zq40"), 200.0f);
    EXPECT_FLOAT_EQ(x("zq40"), 200.0f);
    EXPECT_FLOAT_EQ(x("zq40a"), 0.0f);
    EXPECT_FLOAT_EQ(x("zq40b"), 100.0f);
    EXPECT_FLOAT_EQ(y("zq40b"), y("zq40a")) << "side by side, not stacked";
    EXPECT_FLOAT_EQ(width("zq41"), 110.0f);
    EXPECT_FLOAT_EQ(width("zq47"), 90.0f);
    EXPECT_FLOAT_EQ(width("zq43"), 80.0f);
    EXPECT_FLOAT_EQ(width("zq44"), 40.0f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The same sum, measured for an inline-block and a table cell, where it was
// already wrong before floats were fitted: the inline float filled the probe and
// the word went under it. Chrome: an inline-block holding a float of 80 and a
// 30px word, 110 (zq12h); a right float in a cell beside the word, cell 110 with
// the float at x = 30 (zq13); an inline-block holding two 40px floats, 80
// (zq28).
TEST_F(FloatIntrinsicReviewTest, FloatsInsideAnInlineBlockOrATableCellAreSummed) {
    build_probe(host(400, "<span id=zq12h style=\"display:inline-block;background:#eee\"><div id=zq12 class=f>" +
                              w(80) + "</div>" + w(30) + "</span>") +
                host(400,
                     "<table id=zq13t style=\"border-collapse:collapse\"><tr><td style=\"padding:0\"><div id=zq13 "
                     "class=f style=\"float:right\">" +
                         w(80) + "</div>" + w(30) + "</td></tr></table>") +
                host(400, "<span id=zq28 style=\"display:inline-block;background:#eee\"><span class=f>" + w(40) +
                              "</span><span class=f>" + w(40) + "</span></span>"));

    EXPECT_FLOAT_EQ(width("zq12h"), 110.0f);
    EXPECT_FLOAT_EQ(width("zq12"), 80.0f);
    EXPECT_FLOAT_EQ(width("zq13t"), 110.0f);
    EXPECT_FLOAT_EQ(x("zq13"), 30.0f);
    EXPECT_FLOAT_EQ(width("zq28"), 80.0f);
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// Must-fix 2. A box's own `max-width` clamps its measured width; it must not
// make the content wrap before it is measured. Chrome: a `max-width: 80px`
// float around 50+50, 80 (zq31); `min-width: 50px; max-width: 150px` around
// three 60px words, 150 (zq32); border-box, `padding: 0 20px`, `max-width:
// 100px` around 50+50, 100 as a float (zq6), an inline-block (zq29) and a
// `display: table` box (zq30). The words wrap INSIDE that width: two lines.
TEST_F(FloatIntrinsicReviewTest, MaxWidthClampsTheMeasuredWidthNotTheContentItIsMeasuredFrom) {
    const std::string two = w(50) + w(50);
    const std::string bb = "box-sizing:border-box;padding:0 20px;max-width:100px";
    build_probe(
        host(400, "<div id=zq31 class=f style=\"max-width:80px\">" + two + "</div>") +
        host(400, "<div id=zq32 class=f style=\"min-width:50px;max-width:150px\">" + w(60) + " " + w(60) + " " + w(60) +
                      "</div>") +
        host(400, "<div id=zq6 class=f style=\"" + bb + "\">" + two + "</div>") +
        host(400, "<span id=zq29 style=\"display:inline-block;" + bb + ";background:#cfc\">" + two + "</span>") +
        host(400, "<div id=zq30 style=\"display:table;" + bb + ";background:#cfc\">" + two + "</div>"));

    EXPECT_FLOAT_EQ(width("zq31"), 80.0f);
    EXPECT_FLOAT_EQ(width("zq32"), 150.0f);
    EXPECT_FLOAT_EQ(width("zq6"), 100.0f);
    EXPECT_FLOAT_EQ(width("zq29"), 100.0f);
    EXPECT_FLOAT_EQ(width("zq30"), 100.0f);
    for (const char* id : {"zq31", "zq6", "zq29", "zq30"}) {
        EXPECT_GE(height(id), 20.0f) << id << ": the two words wrap inside the clamped width";
    }
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// T-LAYOUT-COMPRESSIBLE-REPLACED-MIN-CONTENT-1, the flex half: free space is
// shared out from each item's flex BASE size, and the min/max clamp the result
// (CSS Flexbox §9.7). The minimum used to be folded into the base first, so an
// item holding a longer word started ahead and stayed ahead.
//
// The reported case: novinky.cz's top-stories row, `.f_kZ > *` (scripts off,
// 2026-12-11), with every rule that sizes the row and its cards as served
// (`.r_kt` at the computed `width: 12.5rem` its `min-width: 541px` media rule
// gives at 1280). The headlines are fixed-width words: the cards' minimums,
// printed by `HB_DEBUG_FLEX=f_kZ` on the page, were 100 / 106.4 / 100, the 100s
// being the picture (`width: 100%` taken as 100px in a measurement). Before:
// 309.9 / 316.3 / 309.9; Chrome 312 each, (1016 - 80) / 3.
namespace {
class FlexSharesFromTheBaseTest : public FloatIntrinsicReviewTest {
protected:
    FlexSharesFromTheBaseTest() { viewport = Rect{0, 0, 1280, 800}; }
};

std::string novinky_card(const std::string& headline) {
    return "<article class=\"r_kg r_kz f_k3 f_k5\"><div class=\"r_kv\"><a class=\"c_N r_ku\" href=\"#\">"
           "<div class=\"c_T r_kt\"><div class=\"c_bw\" role=\"button\">"
           "<img height=\"480\" width=\"720\" class=\"c_t c_r c_l\"></div></div></a></div>"
           "<div class=\"r_ko\"><h3 class=\"c_br c_bu r_ki\"><a class=\"c_N\" href=\"#\">" +
           headline + "</a></h3></div></article>";
}
}  // namespace

TEST_F(FlexSharesFromTheBaseTest, NovinkyTopStoryCardsShareTheRowEqually) {
    build("<div class=\"ogm-container\" style=\"width:1016px\"><div class=\"f_kY f_kZ f_k-\" id=\"row\">"
          "<article class=\"r_kg r_k6 f_k3 f_k5 f_k4\" id=\"lead\"><div class=\"r_ko\">lead</div></article>" +
              novinky_card(w(80)) + novinky_card(w(106)) + novinky_card(w(80)) + "</div></div>",
          "body{margin:0;font:16px/1 sans-serif} i{vertical-align:top}"
          ".f_kY{display:flex;flex-flow:row wrap;margin-bottom:1.5rem}"
          ".f_kY>*{flex:1 1 100%}"
          ".f_kZ>*{flex:1 1;margin:0 1.25rem}"
          ".f_kZ>:first-child{flex:1 1 100%;margin:0 0 2.5rem}"
          ".f_kZ>:nth-child(2){margin-left:0}"
          ".f_kZ>:last-child{margin-right:0}"
          ".f_kZ .r_kg,.f_kZ .r_kg .r_ko{padding:0}"
          ".r_kg{display:flex;flex-direction:row;padding:.75rem}"
          ".r_kA,.r_kz{border:0;padding:.75rem 0}"
          ".r_kz{flex-direction:column;padding-top:0}"
          ".r_kt{flex-shrink:0;margin-right:.75rem;width:12.5rem}"
          ".r_kA .r_kt,.r_kz .r_kt{margin-right:0;width:100%}"
          ".r_kz .r_kt{margin-bottom:.75rem}"
          ".r_kv{align-self:baseline;position:relative}"
          ".r_kA .r_kv,.r_kz .r_kv{align-self:stretch}"
          ".r_ku{display:block}"
          ".c_T{position:relative}"
          ".c_t{display:block;object-fit:fill}"
          ".c_r{height:auto}"
          ".c_r,.c_s{width:100%}"
          ".r_ko{display:flex;flex-direction:column;flex-grow:1;line-height:1;min-width:1px}");

    const auto* row = box("row");
    ASSERT_NE(row, nullptr);
    ASSERT_EQ(row->get_children().size(), 4u);
    EXPECT_FLOAT_EQ(row->get_children()[0]->get_rect().width, 1016.0f) << "the lead story has a line of its own";
    for (size_t i = 1; i < 4; ++i) {
        EXPECT_NEAR(row->get_children()[i]->get_rect().width, 312.0f, 0.01f) << "card " << i;
    }
    EXPECT_LAYOUT_INVARIANTS(*root, viewport);
}

// The same rule on Euclid's probe page (`euclid-cr-probe/gen.py`), headless
// Chrome's numbers. Basis 0 with `min-width: 300px` beside a plain item in
// 600: 300 / 300, was 449.5 / 150.5 (zf2); `min-width: 400px`: 400 / 200, was
// 499.5 / 100.5 (zf3); `flex: 1 1 20px` around a 104px word beside a 10px one
// in 400: 200 / 200, was 242 / 158 (zf8); the 20px basis with no grow still
// holds its word: 104 / 296 (zf7). Growing respects `max-width`, handing the
// rest on: 100 / 500, was 300 / 300 (zf4). Grow factors summing to 0.5 share
// half the space: 300, was 600 (zf5). Shrinking from a 500px basis held at
// `max-width: 200px` beside a 200px basis in 300: 200 / 100, was 150 / 150
// (zf6). And the automatic minimum stays under the item's own `max-width`: a
// 300px picture with `max-width: 100%` in a 200px row is 200 with its 300px
// sibling squeezed to 0, was 300, overflowing (zr9; the test has no pixels, so
// the picture is the 300px placeholder where Chrome's had a 300px PNG). With a
// `width=300` attribute instead, the picture has no content floor of its own
// and both shrink alike: 100 / 100, was 80 / 120 (zr8).
TEST_F(FlexSharesFromTheBaseTest, FreeSpaceIsSharedFromTheBaseAndClampedAfterwards) {
    const auto pair = [](const std::string& id, const std::string& a, const std::string& b, const std::string& ca = {},
                         const std::string& cb = {}) {
        return "<div style=display:flex><div id=" + id + "a style='" + a + "'>" + ca + "</div><div id=" + id +
               "b style='" + b + "'>" + cb + "</div></div>";
    };
    build_probe(host(600, pair("zf2", "flex:1 1 0;min-width:300px;height:10px", "flex:1 1 0;height:10px")) +
                host(600, pair("zf3", "flex:1 1 0;min-width:400px;height:10px", "flex:1 1 0;height:10px")) +
                host(400, pair("zf8", "flex:1 1 20px", "flex:1 1 20px", w(104), w(10))) +
                host(400, pair("zf7", "flex-basis:20px", "flex:1 1 0", w(104), w(10))) +
                host(600, pair("zf4", "flex-grow:1;max-width:100px", "flex-grow:1", w(50), w(50))) +
                host(600, "<div style=display:flex><div id=zf5a style='flex:0.5 1 0;height:10px'></div></div>") +
                host(300, pair("zf6", "flex:0 1 500px;max-width:200px;height:10px", "flex:0 1 200px;height:10px")) +
                host(200,
                     "<div id=zr9 style='display:flex;width:200px'><img id=zr9i style='max-width:100%'>"
                     "<div id=zr9b style='width:300px;height:10px'></div></div>") +
                host(200,
                     "<div id=zr8 style='display:flex;width:200px'><img id=zr8i width=300 height=10 "
                     "style='max-width:100%'><div id=zr8b style='width:300px;height:10px'></div></div>"));

    EXPECT_FLOAT_EQ(width("zf2a"), 300.0f);
    EXPECT_FLOAT_EQ(width("zf2b"), 300.0f);
    EXPECT_FLOAT_EQ(width("zf3a"), 400.0f);
    EXPECT_FLOAT_EQ(width("zf3b"), 200.0f);
    EXPECT_FLOAT_EQ(width("zf8a"), 200.0f);
    EXPECT_FLOAT_EQ(width("zf8b"), 200.0f);
    EXPECT_FLOAT_EQ(width("zf7a"), 104.0f);
    EXPECT_FLOAT_EQ(width("zf7b"), 296.0f);
    EXPECT_FLOAT_EQ(width("zf4a"), 100.0f);
    EXPECT_FLOAT_EQ(width("zf4b"), 500.0f);
    EXPECT_FLOAT_EQ(width("zf5a"), 300.0f);
    EXPECT_FLOAT_EQ(width("zf6a"), 200.0f);
    EXPECT_FLOAT_EQ(width("zf6b"), 100.0f);
    EXPECT_FLOAT_EQ(width("zr9i"), 200.0f);
    EXPECT_FLOAT_EQ(width("zr9b"), 0.0f);
    EXPECT_FLOAT_EQ(width("zr8i"), 100.0f);
    EXPECT_FLOAT_EQ(width("zr8b"), 100.0f);
}

// T-LAYOUT-COMPRESSIBLE-REPLACED-MIN-CONTENT-1: a picture with a percentage
// `width` or `max-width` contributes only its insets to a min-content
// measurement (CSS Sizing 3 §5.2.2), so the box around it fits the space it is
// given and the picture fits the box. The reported case verbatim (ids added),
// in a 200px block: Chrome 200, was 300 and overflowing (zr1). The picture
// inside a link, which the first attempt missed: 200, was 300 (zr2). Beside an
// 80px word, wrapping under it: 200 (zr6). In an auto-width table: 200, was 304
// (zr3; the picture 196 here and 194 in Chrome, whose cells have a 1px UA
// padding). And the control: a plain `width=300` picture is not compressible
// and still holds its float open, 300 in both (zr7).
TEST_F(FloatIntrinsicReviewTest, APercentageMaxWidthPictureDoesNotHoldItsBoxOpen) {
    build_probe(
        host(200, "<div id=zr1 style=float:left><img id=zr1i width=300 style='max-width:100%;display:block'></div>") +
        host(200, "<div id=zr2 style=float:left><a href=#><img id=zr2i width=300 style='max-width:100%'></a></div>") +
        host(200, "<div id=zr6 style=float:left>" + w(80) +
                      "<img id=zr6i width=300 height=10 style='max-width:100%;vertical-align:top'></div>") +
        host(200, "<table id=zr3><tr><td><img id=zr3i width=300 style='max-width:100%;display:block'></td></tr></table>") +
        host(200, "<div id=zr7 style=float:left><img id=zr7i width=300 height=10 style='display:block'></div>"));

    EXPECT_FLOAT_EQ(width("zr1"), 200.0f);
    EXPECT_FLOAT_EQ(width("zr1i"), 200.0f);
    EXPECT_FLOAT_EQ(width("zr2"), 200.0f);
    EXPECT_FLOAT_EQ(width("zr2i"), 200.0f);
    EXPECT_FLOAT_EQ(width("zr6"), 200.0f);
    EXPECT_FLOAT_EQ(width("zr6i"), 200.0f);
    EXPECT_GT(y("zr6i"), 0.0f) << "the picture wraps under the word";
    EXPECT_FLOAT_EQ(width("zr3"), 200.0f);
    EXPECT_LE(width("zr3i"), 200.0f);
    EXPECT_FLOAT_EQ(width("zr7"), 300.0f);
    EXPECT_FLOAT_EQ(width("zr7i"), 300.0f);
}
