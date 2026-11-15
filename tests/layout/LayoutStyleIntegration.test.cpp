#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>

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
