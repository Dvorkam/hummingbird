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
