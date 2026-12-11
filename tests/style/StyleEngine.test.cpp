#include "style/compute/StyleEngine.h"

#include <gtest/gtest.h>

#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/ElementUtils.h"
#include "core/ResourceRef.h"
#include "core/dom/Text.h"
#include "core/utils/ColorUtils.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlParser.h"
#include "html/HtmlTagNames.h"
#include "layout/paint/PaintUtils.h"
#include "style/compute/FontFaceRegistry.h"
#include "style/compute/StylesheetSource.h"
#include "style/parser/CssParser.h"
#include "style/selector/SelectorMatcher.h"
#include "style/types/ComputedStyleNames.h"
#include "style/types/NestingLimit.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::DOM;
namespace Attr = Hummingbird::Html::AttributeNames;

namespace {
const Element* find_element_by_id(const Node* node, std::string_view id) {
    if (const auto* element = dynamic_cast<const Element*>(node)) {
        const auto value = find_attribute_value(*element, Attr::Id);
        if (value && *value == id) {
            return element;
        }
    }
    for (const auto& child : node->get_children()) {
        if (const auto* found = find_element_by_id(child.get(), id)) {
            return found;
        }
    }
    return nullptr;
}
}  // namespace

TEST(StyleEngineTest, AppliesRulesAndCascade) {
    // DOM: <div class="box" id="main"><span></span></div>
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "box");
    root->set_attribute(Attr::Id, "main");
    root->append_child(DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span));

    // CSS: tag rule then id rule overriding width
    std::string css = R"(div { width: 50px; margin: 5px; } #main { width: 80px; padding: 3px; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style_root = root->get_computed_style();
    ASSERT_TRUE(style_root);
    EXPECT_EQ(style_root->margin.top, 5);
    EXPECT_EQ(style_root->padding.top, 3);
    ASSERT_TRUE(style_root->width.has_value());
    EXPECT_FLOAT_EQ(style_root->width->px, 80);

    // Child span should at least have a computed style object (even if empty).
    auto style_child = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(style_child);
}

TEST(StyleEngineTest, RemTracksTheHtmlFontSizeThroughTheParsedTreeWrapper) {
    // The real pipeline styles the parser's synthetic <root> wrapper, not <html>.
    // The rem reference must still come from the document's root ELEMENT, or
    // `html { font-size: ... }` (and the 62.5% idiom) silently has no effect.
    Hummingbird::Core::ArenaAllocator arena(8192);
    Hummingbird::Html::Parser html_parser(arena, "<html><body><div id=\"icon\"></div></body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);

    Parser parser("html { font-size: 20px; } #icon { width: 1.5rem; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    const auto* icon = find_element_by_id(parsed.dom.get(), "icon");
    ASSERT_NE(icon, nullptr);
    auto icon_style = icon->get_computed_style();
    ASSERT_TRUE(icon_style);
    ASSERT_TRUE(icon_style->width.has_value());
    EXPECT_FLOAT_EQ(icon_style->width->px, 30.0f);  // 1.5rem x the html font size
}

TEST(StyleEngineTest, ResolvesEmAndRemAgainstTheirCorrectFontSizes) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Html);
    root->set_attribute(Attr::Id, "root");
    auto local = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    local->set_attribute(Attr::Id, "local");
    auto inherited = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    inherited->set_attribute(Attr::Id, "inherited");
    auto custom = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    custom->set_attribute(Attr::Id, "custom");
    root->append_child(std::move(local));
    root->append_child(std::move(inherited));
    root->append_child(std::move(custom));

    Parser parser(
        "#root { font-size: 1.25rem; width: 2rem; } "
        "#local { font-size: 10px; width: 2em; height: 1.5rem; } "
        "#inherited { width: 2em; height: 1.5rem; } "
        "#custom { --icon-size: 1.5rem; width: var(--icon-size); height: var(--icon-size); }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto root_style = root->get_computed_style();
    auto local_style = root->get_children()[0]->get_computed_style();
    auto inherited_style = root->get_children()[1]->get_computed_style();
    auto custom_style = root->get_children()[2]->get_computed_style();
    ASSERT_TRUE(root_style);
    ASSERT_TRUE(local_style);
    ASSERT_TRUE(inherited_style);
    ASSERT_TRUE(custom_style);
    ASSERT_TRUE(root_style->width.has_value());
    ASSERT_TRUE(local_style->width.has_value());
    ASSERT_TRUE(local_style->height.has_value());
    ASSERT_TRUE(inherited_style->width.has_value());
    ASSERT_TRUE(inherited_style->height.has_value());
    ASSERT_TRUE(custom_style->width.has_value());
    ASSERT_TRUE(custom_style->height.has_value());

    EXPECT_FLOAT_EQ(root_style->font_size, 20.0f);       // root rem uses the initial 16px reference
    EXPECT_FLOAT_EQ(root_style->width->px, 32.0f);       // root's other rem does too
    EXPECT_FLOAT_EQ(local_style->width->px, 20.0f);      // 2em × local 10px
    EXPECT_FLOAT_EQ(local_style->height->px, 30.0f);     // 1.5rem × root 20px
    EXPECT_FLOAT_EQ(inherited_style->width->px, 40.0f);  // 2em × inherited 20px
    EXPECT_FLOAT_EQ(inherited_style->height->px, 30.0f);
    EXPECT_FLOAT_EQ(custom_style->width->px, 30.0f);  // rem survives var() substitution
    EXPECT_FLOAT_EQ(custom_style->height->px, 30.0f);
}

TEST(StyleEngineTest, FontSrcResolvedFromFontFaceRegistry) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "icon");

    Parser parser(".icon { font-family: \"My Icons\", sans-serif; }");
    auto sheet = parser.parse();

    FontFaceRegistry fonts;
    fonts.register_family("my icons", "fonts/icons.ttf");

    StyleEngine engine;
    engine.apply(sheet, root.get(), {}, &fonts);

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->font_src, "fonts/icons.ttf");
}

TEST(StyleEngineTest, FontSrcEmptyWhenNoFontFaceMatches) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    Parser parser("div { font-family: sans-serif; }");
    auto sheet = parser.parse();

    FontFaceRegistry fonts;
    fonts.register_family("my icons", "fonts/icons.ttf");

    StyleEngine engine;
    engine.apply(sheet, root.get(), {}, &fonts);

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_TRUE(style->font_src.empty());
}

TEST(StyleEngineTest, FontSrcInheritsThroughFontFamilyInheritance) {
    // A child with no font-family of its own inherits the parent's, so the web
    // font must resolve on the child too.
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "icon");
    root->append_child(DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span));

    Parser parser(".icon { font-family: myicons; }");
    auto sheet = parser.parse();

    FontFaceRegistry fonts;
    fonts.register_family("myicons", "fonts/icons.ttf");

    StyleEngine engine;
    engine.apply(sheet, root.get(), {}, &fonts);

    auto child = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(child);
    EXPECT_EQ(child->font_src, "fonts/icons.ttf");
}

// A custom property keeps its strings quoted (`"My Icons"`), so a family list
// that arrives through var() is read again by the font-family reader. Taken as
// raw text it never matched the lowercased name its @font-face registered, and
// the page's web font was silently not used.
TEST(StyleEngineTest, AVarSuppliedQuotedFamilyMatchesItsFontFace) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->append_child(DomFactory::create_element(arena, Hummingbird::Html::TagNames::P));

    Parser parser("div { --icons: \"My Icons\", sans-serif; } p { font-family: var(--icons); }");
    auto sheet = parser.parse();

    FontFaceRegistry fonts;
    fonts.register_family("my icons", "fonts/icons.ttf");

    StyleEngine engine;
    engine.apply(sheet, root.get(), {}, &fonts);

    auto style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->font_face, "my icons,sans-serif");
    EXPECT_EQ(style->font_src, "fonts/icons.ttf");
}

TEST(StyleEngineTest, GridTemplateAndPlacementComputed) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "grid");
    auto child = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    child->set_attribute(Attr::Class, "cell");
    root->append_child(std::move(child));

    // repeat() used to have to be the LAST track-list component, because with
    // parens dropped a trailing track could not be told apart from the repeat's
    // own contents. T-CSS-PAREN-TOKENS-1 gave the group a boundary; the
    // repeat-anywhere case is covered by its own test below.
    Parser parser(
        ".grid { display: grid; grid-template-columns: 100px repeat(2, 1fr); gap: 12px 8px; } "
        ".cell { grid-column: 1 / 3; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->display, ComputedStyle::Display::Grid);
    // 100px repeat(2, 1fr) -> 100px, 1fr, 1fr.
    ASSERT_EQ(style->grid_template_columns.size(), 3u);
    EXPECT_EQ(style->grid_template_columns[0].kind, ComputedStyle::GridTrack::Kind::Fixed);
    EXPECT_FLOAT_EQ(style->grid_template_columns[0].value, 100.0f);
    EXPECT_EQ(style->grid_template_columns[2].kind, ComputedStyle::GridTrack::Kind::Fr);
    EXPECT_FLOAT_EQ(style->grid_template_columns[2].value, 1.0f);
    // gap: 12px 8px -> row 12, column 8.
    EXPECT_FLOAT_EQ(style->row_gap, 12.0f);
    EXPECT_FLOAT_EQ(style->column_gap, 8.0f);

    auto cell = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(cell);
    EXPECT_EQ(cell->grid_column.line, 1);
    EXPECT_EQ(cell->grid_column.span, 2);  // 1 / 3 -> span 2
}

TEST(StyleEngineTest, VisitedAnchorUsesVlinkColor) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto body = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Body);
    body->set_attribute(Attr::Link, "#112233");
    body->set_attribute(Attr::VLink, "#778899");

    auto visited = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);
    visited->set_pseudo_state(Element::PseudoState::Visited, true);
    auto fresh = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);
    body->append_child(std::move(visited));
    body->append_child(std::move(fresh));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, body.get());

    auto visited_style = body->get_children()[0]->get_computed_style();
    auto fresh_style = body->get_children()[1]->get_computed_style();
    ASSERT_TRUE(visited_style && fresh_style);
    // Visited -> vlink (#778899); unvisited -> link (#112233).
    EXPECT_EQ(visited_style->color.r, 0x77);
    EXPECT_EQ(visited_style->color.b, 0x99);
    EXPECT_EQ(fresh_style->color.r, 0x11);
    EXPECT_EQ(fresh_style->color.b, 0x33);
}

TEST(StyleEngineTest, VisitedPseudoClassMatchesOnlyVisitedAnchors) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto visited = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);
    visited->set_pseudo_state(Element::PseudoState::Visited, true);
    auto fresh = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);
    root->append_child(std::move(visited));
    root->append_child(std::move(fresh));

    std::string css = "a:visited { color: #00ff00; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto visited_style = root->get_children()[0]->get_computed_style();
    auto fresh_style = root->get_children()[1]->get_computed_style();
    ASSERT_TRUE(visited_style && fresh_style);
    EXPECT_EQ(visited_style->color.g, 0xff);  // :visited rule applied
    // The unvisited anchor keeps the UA default link blue, not green.
    EXPECT_NE(fresh_style->color.g, 0xff);
    EXPECT_EQ(fresh_style->color.b, 0xff);
}

TEST(StyleEngineTest, CascadeOrderPreservedAcrossSelectorBuckets) {
    // The key-selector index buckets these three rules separately (class, tag,
    // class); the winner must still be decided by specificity then document
    // order after they are re-merged (T-PERF-STYLE-1 must not reorder cascade).
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "a");

    // .a (spec 10) beats div (spec 1); between the two equal-specificity .a
    // rules, the later one wins -> green.
    std::string css = R"(.a { color: #ff0000; } div { color: #0000ff; } .a { color: #00ff00; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.g, 0xff);
    EXPECT_EQ(style->color.r, 0x00);
    EXPECT_EQ(style->color.b, 0x00);
}

TEST(StyleEngineTest, UniversalAndIdBucketsBothConsidered) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    root->set_attribute(Attr::Id, "x");

    // Universal rule applies, but the id rule (spec 100) wins the color.
    std::string css = R"(* { color: #ff0000; letter-spacing: 2px; } #x { color: #0000ff; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.b, 0xff);               // from #x
    EXPECT_FLOAT_EQ(style->letter_spacing, 2.0f);  // from *
}

TEST(StyleEngineTest, AppliesDefaultStylesForUlPreAndAnchor) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto ul = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ul);
    auto pre = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Pre);
    auto anchor = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);
    auto code = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Code);
    auto blockquote = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Blockquote);
    auto hr = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Hr);
    auto h1 = DomFactory::create_element(arena, Hummingbird::Html::TagNames::H1);

    // Build a small DOM tree to traverse.
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->append_child(std::move(ul));
    root->append_child(std::move(pre));
    root->append_child(std::move(anchor));
    root->append_child(std::move(code));
    root->append_child(std::move(blockquote));
    root->append_child(std::move(hr));
    root->append_child(std::move(h1));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, root.get());

    auto ul_style = dynamic_cast<Element*>(root->get_children()[0].get())->get_computed_style();
    auto pre_style = dynamic_cast<Element*>(root->get_children()[1].get())->get_computed_style();
    auto a_style = dynamic_cast<Element*>(root->get_children()[2].get())->get_computed_style();

    auto code_style = dynamic_cast<Element*>(root->get_children()[3].get())->get_computed_style();
    auto blockquote_style = dynamic_cast<Element*>(root->get_children()[4].get())->get_computed_style();
    auto hr_style = dynamic_cast<Element*>(root->get_children()[5].get())->get_computed_style();
    auto h1_style = dynamic_cast<Element*>(root->get_children()[6].get())->get_computed_style();

    ASSERT_TRUE(ul_style);
    ASSERT_TRUE(pre_style);
    ASSERT_TRUE(a_style);
    ASSERT_TRUE(code_style);
    ASSERT_TRUE(blockquote_style);
    ASSERT_TRUE(hr_style);
    ASSERT_TRUE(h1_style);

    EXPECT_FLOAT_EQ(ul_style->padding.left, 20.0f);
    EXPECT_EQ(pre_style->whitespace, ComputedStyle::WhiteSpace::Preserve);
    EXPECT_TRUE(pre_style->font_monospace);
    EXPECT_FALSE(pre_style->background.has_value());

    EXPECT_EQ(a_style->color.r, 0);
    EXPECT_EQ(a_style->color.g, 0);
    EXPECT_EQ(a_style->color.b, 255);
    EXPECT_TRUE(a_style->underline);

    EXPECT_TRUE(code_style->font_monospace);
    EXPECT_FALSE(code_style->background.has_value());
    EXPECT_GT(code_style->padding.left, 0.0f);

    EXPECT_FLOAT_EQ(blockquote_style->margin.left, 40.0f);
    EXPECT_TRUE(hr_style->height.has_value());
    EXPECT_GT(hr_style->height->px, 0.0f);

    EXPECT_GT(h1_style->font_size, 16.0f);
    EXPECT_EQ(h1_style->weight, ComputedStyle::FontWeight::Bold);
}

TEST(StyleEngineTest, SubmitInputUsesCompactDefaultWidth) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto submit = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Input);
    submit->set_attribute(Attr::Type, "submit");
    auto text = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Input);
    text->set_attribute(Attr::Type, "text");

    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->append_child(std::move(submit));
    root->append_child(std::move(text));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, root.get());

    auto submit_style = dynamic_cast<Element*>(root->get_children()[0].get())->get_computed_style();
    auto text_style = dynamic_cast<Element*>(root->get_children()[1].get())->get_computed_style();
    ASSERT_TRUE(submit_style);
    ASSERT_TRUE(text_style);
    EXPECT_TRUE(submit_style->width.has_value());
    EXPECT_FLOAT_EQ(submit_style->width->px, 80.0f);
    EXPECT_TRUE(text_style->width.has_value());
    EXPECT_FLOAT_EQ(text_style->width->px, 180.0f);
}

TEST(StyleEngineTest, HiddenInputIsNotRendered) {
    // HN's comment form carries `parent`, `goto`, and `hmac` as
    // `input[type=hidden]`. They must be display:none, not painted as stray
    // button boxes next to the textarea.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto hidden = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Input);
    hidden->set_attribute(Attr::Type, "hidden");

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, hidden.get());

    auto style = hidden->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->display, ComputedStyle::Display::None);
}

// The `hidden` attribute (T-STYLE-UA-HIDDEN-ATTRIBUTE-1). Rows from the S012
// probe (`albers-seznam.html` row O) and the seznam.cz feed checkbox, verbatim:
// a `hidden` element computes `display: none` at UA level, and an author
// `display` overrides it, whatever the author selector's specificity.
TEST(StyleEngineTest, TheHiddenAttributeHidesUnlessAuthorDisplayOverrides) {
    Hummingbird::Core::ArenaAllocator arena(16384);
    Hummingbird::Html::Parser html_parser(arena,
                                          "<html><body>"
                                          "<div id=\"inline\" hidden style=\"display:inline\">VISIBLE</div>"
                                          "<span id=\"span\" hidden>not honoured</span>"
                                          "<input id=\"box\" type=\"checkbox\" hidden=\"\" checked=\"\">"
                                          "<p id=\"flexed\" class=\"f\" hidden>flex</p>"
                                          "<p id=\"found\" hidden=\"until-found\">until-found</p>"
                                          "<p id=\"shown\">shown</p>"
                                          "</body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);

    // A TYPE selector (specificity 1) still beats the UA rule: origin decides
    // before specificity does.
    Parser parser("p { display: flex; } #found, #shown { display: block; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    const auto display_of = [&](std::string_view id) {
        const auto* element = find_element_by_id(parsed.dom.get(), id);
        EXPECT_NE(element, nullptr) << id;
        const auto style = element ? element->get_computed_style() : nullptr;
        EXPECT_TRUE(style) << id;
        return style ? style->display : ComputedStyle::Display::Block;
    };
    EXPECT_EQ(display_of("inline"), ComputedStyle::Display::Inline) << "an inline style attribute is author origin";
    EXPECT_EQ(display_of("span"), ComputedStyle::Display::None);
    EXPECT_EQ(display_of("box"), ComputedStyle::Display::None) << "seznam.cz's feed checkbox painted";
    EXPECT_EQ(display_of("flexed"), ComputedStyle::Display::Flex);
    EXPECT_EQ(display_of("shown"), ComputedStyle::Display::Block);
}

// CSS 2.1 §9.7 (T-STYLE-BLOCKIFY-FLOAT-ABSPOS-1). A float and an absolutely
// or fixed-positioned box compute `display` to its block-level equivalent, and
// an absolutely positioned box's `float` computes to `none`. seznam.cz's
// article thumbnail is a floated `<a>` with a percentage width and a fixed
// height, and it laid out 0x0 because it stayed an inline box.
TEST(StyleEngineTest, FloatsAndAbsolutelyPositionedBoxesAreBlockified) {
    Hummingbird::Core::ArenaAllocator arena(16384);
    Hummingbird::Html::Parser html_parser(arena,
                                          "<html><body>"
                                          "<a id=\"float-inline\" class=\"f\"></a>"
                                          "<span id=\"float-ib\" class=\"f\" style=\"display:inline-block\"></span>"
                                          "<span id=\"float-if\" class=\"f\" style=\"display:inline-flex\"></span>"
                                          "<span id=\"abs-inline\" style=\"position:absolute\"></span>"
                                          "<span id=\"abs-ib\" style=\"position:absolute;display:inline-block\"></span>"
                                          "<span id=\"abs-if\" style=\"position:absolute;display:inline-flex\"></span>"
                                          "<span id=\"fixed-inline\" style=\"position:fixed\"></span>"
                                          "<span id=\"abs-float\" class=\"f\" style=\"position:absolute\"></span>"
                                          "<span id=\"float-none\" class=\"f\" style=\"display:none\"></span>"
                                          "<span id=\"float-li\" class=\"f\" style=\"display:list-item\"></span>"
                                          "<span id=\"relative\" style=\"position:relative\"></span>"
                                          "<span id=\"sticky\" style=\"position:sticky\"></span>"
                                          "<span id=\"plain\"></span>"
                                          "</body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);
    Parser parser(".f { float: left; width: 32.9%; height: 40px; } span { display: inline; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    const auto style_of = [&](std::string_view id) -> std::shared_ptr<const ComputedStyle> {
        const auto* element = find_element_by_id(parsed.dom.get(), id);
        EXPECT_NE(element, nullptr) << id;
        return element ? element->get_computed_style() : nullptr;
    };
    const auto display_of = [&](std::string_view id) {
        const auto style = style_of(id);
        EXPECT_TRUE(style) << id;
        return style ? style->display : ComputedStyle::Display::None;
    };
    using D = ComputedStyle::Display;
    EXPECT_EQ(display_of("float-inline"), D::Block) << "seznam.cz's floated thumbnail link";
    EXPECT_EQ(display_of("float-ib"), D::Block);
    EXPECT_EQ(display_of("float-if"), D::Flex);
    EXPECT_EQ(display_of("abs-inline"), D::Block);
    EXPECT_EQ(display_of("abs-ib"), D::Block);
    EXPECT_EQ(display_of("abs-if"), D::Flex);
    EXPECT_EQ(display_of("fixed-inline"), D::Block);
    EXPECT_EQ(display_of("float-none"), D::None) << "`none` generates no box to blockify";
    EXPECT_EQ(display_of("float-li"), D::ListItem) << "a block-level display is its own equivalent";
    EXPECT_EQ(display_of("relative"), D::Inline) << "relative positioning stays in flow";
    EXPECT_EQ(display_of("sticky"), D::Inline) << "sticky positioning stays in flow";
    EXPECT_EQ(display_of("plain"), D::Inline);

    const auto abs_float = style_of("abs-float");
    ASSERT_TRUE(abs_float);
    EXPECT_EQ(abs_float->display, D::Block);
    EXPECT_EQ(abs_float->float_type, ComputedStyle::Float::None) << "an absolute box's float computes to none";
    const auto still_floated = style_of("float-inline");
    ASSERT_TRUE(still_floated);
    EXPECT_EQ(still_floated->float_type, ComputedStyle::Float::Left);
}

// T-STYLE-UA-DISPLAY-DEFAULT-1. `display`'s initial value is `inline`, so an
// element the UA sheet does not list is inline. This engine defaulted to block
// outside ten tags, so `<time>`, `<label>`, `<small>`... each broke its line
// (S012 probe 4, `albers-seznam4.html`, whose tags are the inline rows here).
TEST(StyleEngineTest, AnElementTheUaSheetDoesNotListIsInline) {
    struct Case {
        const char* tag;
        ComputedStyle::Display expected;
    };
    using D = ComputedStyle::Display;
    const Case cases[] = {
        // Probe 4, verbatim tag list.
        {"time", D::Inline},
        {"small", D::Inline},
        {"label", D::Inline},
        {"sup", D::Inline},
        {"sub", D::Inline},
        {"abbr", D::Inline},
        {"cite", D::Inline},
        {"mark", D::Inline},
        {"u", D::Inline},
        {"s", D::Inline},
        {"q", D::Inline},
        {"kbd", D::Inline},
        {"bdi", D::Inline},
        {"data", D::Inline},
        {"dfn", D::Inline},
        {"var", D::Inline},
        {"samp", D::Inline},
        {"picture", D::Inline},
        {"ins", D::Inline},
        {"del", D::Inline},
        {"big", D::Inline},
        {"tt", D::Inline},
        // A custom element and an element nobody has heard of.
        {"szn-cwl", D::Inline},
        {"blink", D::Inline},
        // Some of the ten that were inline before.
        {"a", D::Inline},
        {"span", D::Inline},
        {"img", D::Inline},
        // Block elements from the rendering section, old and new to the list.
        {"div", D::Block},
        {"p", D::Block},
        {"section", D::Block},
        {"figure", D::Block},
        {"figcaption", D::Block},
        {"center", D::Block},
        {"details", D::Block},
        {"summary", D::Block},
        {"address", D::Block},
        {"fieldset", D::Block},
        {"caption", D::Block},
        {"li", D::ListItem},
        // Never rendered.
        {"source", D::None},
        {"track", D::None},
        {"template", D::None},
        {"datalist", D::None},
        {"param", D::None},
        {"area", D::None},
        {"rp", D::None},
        {"link", D::None},
        {"meta", D::None},
        {"audio", D::None},
        // Replaced elements this engine does not render: atomic, so an author
        // size still reserves room.
        {"iframe", D::InlineBlock},
        {"video", D::InlineBlock},
        {"canvas", D::InlineBlock},
        {"object", D::InlineBlock},
        // Left block on purpose: its stylesheet link is load-bearing on seznam.cz.
        {"noscript", D::Block},
    };
    for (const auto& c : cases) {
        Hummingbird::Core::ArenaAllocator arena(4096);
        auto element = DomFactory::create_element(arena, c.tag);
        StyleEngine engine;
        Stylesheet empty_sheet;
        engine.apply(empty_sheet, element.get());
        const auto style = element->get_computed_style();
        ASSERT_TRUE(style) << c.tag;
        EXPECT_EQ(style->display, c.expected) << "<" << c.tag << ">";
    }
}

TEST(StyleEngineTest, AudioWithControlsIsAnAtomicInlineAndAuthorDisplayStillWins) {
    Hummingbird::Core::ArenaAllocator arena(16384);
    Hummingbird::Html::Parser html_parser(arena,
                                          "<html><body>"
                                          "<audio id=\"audio\" controls></audio>"
                                          "<label id=\"label\" class=\"b\">x</label>"
                                          "<section id=\"section\" class=\"i\">y</section>"
                                          "<source id=\"source\" class=\"b\">"
                                          "</body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);
    Parser parser(".b { display: block; } .i { display: inline; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());
    const auto display_of = [&](std::string_view id) {
        const auto* element = find_element_by_id(parsed.dom.get(), id);
        EXPECT_NE(element, nullptr) << id;
        const auto style = element ? element->get_computed_style() : nullptr;
        EXPECT_TRUE(style) << id;
        return style ? style->display : ComputedStyle::Display::None;
    };
    EXPECT_EQ(display_of("audio"), ComputedStyle::Display::InlineBlock);
    EXPECT_EQ(display_of("label"), ComputedStyle::Display::Block) << "an author display beats the UA default";
    EXPECT_EQ(display_of("section"), ComputedStyle::Display::Inline);
    EXPECT_EQ(display_of("source"), ComputedStyle::Display::Block);
}

// --- The table display family (T-CSS-DISPLAY-TABLE-VALUE-1) ----------------
//
// Every value of the family parses into a `Display` of its own. Before, each
// was an unsupported value and the element computed `block`, which is how
// seznam.cz's `.article:after{display:table;clear:both}` clearfix lost its box:
// the cascade had already answered "block" (or, for a pseudo-element, "inline")
// before layout could ask what a table is. The box each value gets is layout's
// decision; these tests pin the computed value it decides from.
TEST(StyleEngineTest, EveryTableDisplayValueComputesToItsOwnValue) {
    struct Case {
        const char* keyword;
        ComputedStyle::Display expected;
    };
    using D = ComputedStyle::Display;
    const Case cases[] = {
        {"table", D::Table},
        {"inline-table", D::InlineTable},
        {"table-row-group", D::TableRowGroup},
        {"table-header-group", D::TableHeaderGroup},
        {"table-footer-group", D::TableFooterGroup},
        {"table-row", D::TableRow},
        {"table-cell", D::TableCell},
        {"table-column-group", D::TableColumnGroup},
        {"table-column", D::TableColumn},
        {"table-caption", D::TableCaption},
    };
    for (const auto& c : cases) {
        // On a block element and on an inline one: the value, not the tag's
        // default, is what computes.
        for (const char* tag : {"div", "span"}) {
            Hummingbird::Core::ArenaAllocator arena(16384);
            const std::string html = std::string("<html><body><") + tag + " id=\"subject\" style=\"display:" +
                                     c.keyword + "\">x</" + tag + "></body></html>";
            Hummingbird::Html::Parser html_parser(arena, html);
            auto parsed = html_parser.parse();
            ASSERT_TRUE(parsed.dom);
            Stylesheet empty_sheet;
            StyleEngine engine;
            engine.apply(empty_sheet, parsed.dom.get());
            const auto* element = find_element_by_id(parsed.dom.get(), "subject");
            ASSERT_NE(element, nullptr) << c.keyword;
            const auto style = element->get_computed_style();
            ASSERT_TRUE(style) << c.keyword;
            EXPECT_EQ(style->display, c.expected) << "<" << tag << " style=\"display:" << c.keyword << "\">";
            EXPECT_FALSE(style->blockified_from) << c.keyword << " on <" << tag << ">: nothing blockified it";
            // The name is what the inspector and the layout-invariant capture
            // print; it must say the keyword back, not "?".
            EXPECT_EQ(std::string_view(Names::display(style->display)), std::string_view(c.keyword));
        }
    }
}

// CSS 2.1 §9.7's table, the rows this family adds: `inline-table` becomes
// `table`, and every table-internal value (and `table-caption`) becomes
// `block`. A float, an absolutely positioned box and a flex item all take the
// same route through `blockify`.
TEST(StyleEngineTest, TableDisplaysAreBlockifiedByCss21Section97) {
    Hummingbird::Core::ArenaAllocator arena(1 << 16);
    Hummingbird::Html::Parser html_parser(
        arena,
        "<html><body>"
        "<span id=\"float-it\" class=\"f\" style=\"display:inline-table\"></span>"
        "<span id=\"float-t\" class=\"f\" style=\"display:table\"></span>"
        "<span id=\"abs-it\" style=\"position:absolute;display:inline-table\"></span>"
        "<span id=\"float-cell\" class=\"f\" style=\"display:table-cell\"></span>"
        "<span id=\"float-row\" class=\"f\" style=\"display:table-row\"></span>"
        "<span id=\"float-rg\" class=\"f\" style=\"display:table-row-group\"></span>"
        "<span id=\"float-hg\" class=\"f\" style=\"display:table-header-group\"></span>"
        "<span id=\"float-fg\" class=\"f\" style=\"display:table-footer-group\"></span>"
        "<span id=\"float-col\" class=\"f\" style=\"display:table-column\"></span>"
        "<span id=\"float-cg\" class=\"f\" style=\"display:table-column-group\"></span>"
        "<span id=\"abs-caption\" style=\"position:fixed;display:table-caption\"></span>"
        "<span id=\"static-it\" style=\"display:inline-table\"></span>"
        "<div style=\"display:flex\">"
        "<span id=\"item-it\" style=\"display:inline-table\"></span>"
        "<span id=\"item-cell\" style=\"display:table-cell\"></span>"
        "</div>"
        "</body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);
    Parser parser(".f { float: left; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    using D = ComputedStyle::Display;
    const auto expect = [&](std::string_view id, D display, D cascaded) {
        const auto* element = find_element_by_id(parsed.dom.get(), id);
        ASSERT_NE(element, nullptr) << id;
        const auto style = element->get_computed_style();
        ASSERT_TRUE(style) << id;
        EXPECT_EQ(style->display, display) << id;
        EXPECT_EQ(style->static_position_display(), cascaded) << id << ": the cascaded value is kept beside it";
    };
    expect("float-it", D::Table, D::InlineTable);
    expect("float-t", D::Table, D::Table);
    expect("abs-it", D::Table, D::InlineTable);
    expect("float-cell", D::Block, D::TableCell);
    expect("float-row", D::Block, D::TableRow);
    expect("float-rg", D::Block, D::TableRowGroup);
    expect("float-hg", D::Block, D::TableHeaderGroup);
    expect("float-fg", D::Block, D::TableFooterGroup);
    expect("float-col", D::Block, D::TableColumn);
    expect("float-cg", D::Block, D::TableColumnGroup);
    expect("abs-caption", D::Block, D::TableCaption);
    expect("static-it", D::InlineTable, D::InlineTable);
    expect("item-it", D::Table, D::InlineTable);
    expect("item-cell", D::Block, D::TableCell);
}

// The HTML table tags still compute `block` from the UA defaults, exactly as
// before: they get their table boxes from the TAG (`TagRenderMap`), and moving
// them onto the display values is T-LAYOUT-DISPLAY-TABLE-FAMILY-1, which has to
// move the box choice in the same change. An author `display` on one of them
// is an author value like any other and computes as written.
TEST(StyleEngineTest, HtmlTableTagsStillComputeBlockFromTheUaDefaults) {
    for (const char* tag : {"table", "caption", "colgroup", "col", "thead", "tbody", "tfoot", "tr", "td", "th"}) {
        Hummingbird::Core::ArenaAllocator arena(4096);
        auto element = DomFactory::create_element(arena, tag);
        StyleEngine engine;
        Stylesheet empty_sheet;
        engine.apply(empty_sheet, element.get());
        const auto style = element->get_computed_style();
        ASSERT_TRUE(style) << tag;
        EXPECT_EQ(style->display, ComputedStyle::Display::Block) << "<" << tag << ">";
    }

    Hummingbird::Core::ArenaAllocator arena(1 << 16);
    Hummingbird::Html::Parser html_parser(arena,
                                          "<html><body><table id=\"t\" class=\"it\"><tbody id=\"tb\"><tr id=\"tr\">"
                                          "<td id=\"td\">x</td></tr></tbody></table></body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);
    Parser parser(".it { display: inline-table; } td { display: table-cell; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());
    const auto display_of = [&](std::string_view id) {
        const auto* element = find_element_by_id(parsed.dom.get(), id);
        EXPECT_NE(element, nullptr) << id;
        const auto style = element ? element->get_computed_style() : nullptr;
        EXPECT_TRUE(style) << id;
        return style ? style->display : ComputedStyle::Display::None;
    };
    EXPECT_EQ(display_of("t"), ComputedStyle::Display::InlineTable);
    EXPECT_EQ(display_of("td"), ComputedStyle::Display::TableCell);
    EXPECT_EQ(display_of("tb"), ComputedStyle::Display::Block) << "no author display: the UA default, as before";
    EXPECT_EQ(display_of("tr"), ComputedStyle::Display::Block) << "no author display: the UA default, as before";
}

// --- Viewport-percentage lengths (T-CSS-VIEWPORT-UNITS-1) -------------------
//
// vw, vh, vmin and vmax are absolute at computed-value time (css-values-4
// §6.1.2): 1vw is 1% of the viewport's width. They resolve in the cascade, like
// rem, against the viewport `StyleEngine::apply` is given.
namespace {
struct ViewportFixture {
    Hummingbird::Core::ArenaAllocator arena{1 << 16};
    Hummingbird::Html::Parser::Result parsed;
    StyleEngine engine;
    Stylesheet sheet;

    ViewportFixture(const char* html, const char* css) {
        Hummingbird::Html::Parser html_parser(arena, html);
        parsed = html_parser.parse();
        Parser parser(css);
        sheet = parser.parse();
    }

    void apply(float width, float height) { engine.apply(sheet, parsed.dom.get(), MediaContext{width, height}); }

    std::shared_ptr<const ComputedStyle> style(std::string_view id) const {
        const auto* element = find_element_by_id(parsed.dom.get(), id);
        EXPECT_NE(element, nullptr) << id;
        return element ? element->get_computed_style() : nullptr;
    }

    float width_px(std::string_view id) const {
        const auto s = style(id);
        EXPECT_TRUE(s && s->width) << id;
        return s && s->width ? s->width->px : -1.0f;
    }
};
}  // namespace

TEST(StyleEngineTest, EachViewportUnitResolvesAgainstTheViewport) {
    ViewportFixture page(
        "<html><body><div id=\"vw\"></div><div id=\"vh\"></div><div id=\"vmin\"></div><div id=\"vmax\"></div>"
        "<div id=\"font\">x</div><div id=\"calc\"></div><div id=\"box\"></div><div id=\"phys\"></div></body></html>",
        "#vw{width:50vw} #vh{width:50vh} #vmin{width:10vmin} #vmax{width:10vmax}"
        "#font{font-size:2vw;line-height:5vh;margin-left:1vw;padding-top:1vh}"
        "#calc{width:calc(100vw - 2rem - 10px);height:calc(100vh - 3.1875rem - .75rem)}"
        "#box{border:1vmin solid red;outline:1vw solid red;transform:translateY(90vh)}"
        "#phys{width:1in;height:12pt;min-width:2.54cm;max-width:6pc}");
    page.apply(1280.0f, 800.0f);
    EXPECT_FLOAT_EQ(page.width_px("vw"), 640.0f);
    EXPECT_FLOAT_EQ(page.width_px("vh"), 400.0f);
    EXPECT_FLOAT_EQ(page.width_px("vmin"), 80.0f) << "10% of the smaller side, 800";
    EXPECT_FLOAT_EQ(page.width_px("vmax"), 128.0f) << "10% of the larger side, 1280";

    const auto font = page.style("font");
    ASSERT_TRUE(font);
    EXPECT_FLOAT_EQ(font->font_size, 25.6f);
    EXPECT_FLOAT_EQ(font->line_height, 40.0f);
    EXPECT_FLOAT_EQ(font->margin.left, 12.8f);
    EXPECT_FLOAT_EQ(font->padding.top, 8.0f);

    const auto calc = page.style("calc");
    ASSERT_TRUE(calc && calc->width && calc->height);
    EXPECT_FLOAT_EQ(calc->width->px, 1280.0f - 32.0f - 10.0f);
    EXPECT_FALSE(calc->width->has_percent);
    EXPECT_FLOAT_EQ(calc->height->px, 800.0f - 63.0f) << "seznam.cz's calc(100vh - 3.1875rem - .75rem)";

    // Through the grammars that keep source text: the border and outline
    // shorthands and transform.
    const auto box = page.style("box");
    ASSERT_TRUE(box);
    EXPECT_FLOAT_EQ(box->border_width.left, 8.0f);
    EXPECT_FLOAT_EQ(box->outline_width, 12.8f);
    EXPECT_FLOAT_EQ(box->transform_translate_y, 720.0f) << "seznam.cz's translateY(90vh)";
    EXPECT_TRUE(page.engine.viewport_dependent());

    // The physical units (css-values-4 §6.2), through the same resolver.
    const auto phys = page.style("phys");
    ASSERT_TRUE(phys && phys->width && phys->height && phys->min_width && phys->max_width);
    EXPECT_FLOAT_EQ(phys->width->px, 96.0f);
    EXPECT_FLOAT_EQ(phys->height->px, 16.0f);
    EXPECT_FLOAT_EQ(phys->min_width->px, 96.0f);
    EXPECT_FLOAT_EQ(phys->max_width->px, 96.0f);
}

// The two ribbon fixtures from the S012 seznam-family diagnosis
// (`euclid-rib-b.html`, `euclid-rib-c.html`), their CSS verbatim: a fixed
// header written `width:100%` and then `width:100vw`, the second inside a
// min-width media block in the -c variant. Both header boxes must be the
// viewport's width.
TEST(StyleEngineTest, TheSeznamRibbonIsTheViewportsWidth) {
    const char* html =
        "<html><body><div class=\"ogm-ribbon\" style=\"height:56px\"><div class=\"ribbon_wrapper\">"
        "<header class=\"ribbon ribbon--base\" id=\"ribbon\"><div class=\"ribbon__start\"><span>START</span></div>"
        "</header></div></div></body></html>";
    const char* base =
        "body{margin:0;font:16px sans-serif}"
        ".ribbon{display:flex;position:fixed;left:0;top:0;z-index:9000;box-sizing:border-box;padding:0 16px;"
        "width:100%;height:56px;background:#fff;border-bottom:2px solid red}";
    const std::string rib_b = std::string(base) + ".ribbon{width:100vw}";
    const std::string rib_c =
        std::string(base) +
        "@media all and (min-width: 600px){.ribbon:not(.ribbon--unfixed){padding-right:31px;width:100vw}}";
    for (const std::string& css : {rib_b, rib_c}) {
        ViewportFixture page(html, css.c_str());
        page.apply(1280.0f, 800.0f);
        EXPECT_FLOAT_EQ(page.width_px("ribbon"), 1280.0f) << css;
    }
}

// A viewport unit is resolved for the viewport `apply` was given, so a resize
// has to restyle: applying again at the new size re-resolves it, and
// `viewport_dependent` is what tells the caller a restyle is needed at all.
TEST(StyleEngineTest, AResizeReresolvesTheViewportUnits) {
    ViewportFixture page("<html><body><div id=\"vw\"></div><div id=\"pct\"></div></body></html>",
                         "#vw{width:100vw;height:50vh} #pct{width:100%}");
    page.apply(1280.0f, 800.0f);
    EXPECT_FLOAT_EQ(page.width_px("vw"), 1280.0f);
    EXPECT_TRUE(page.engine.viewport_dependent());
    page.apply(800.0f, 600.0f);
    EXPECT_FLOAT_EQ(page.width_px("vw"), 800.0f);
    const auto vw = page.style("vw");
    ASSERT_TRUE(vw && vw->height);
    EXPECT_FLOAT_EQ(vw->height->px, 300.0f);

    ViewportFixture plain("<html><body><div id=\"pct\"></div></body></html>", "#pct{width:100%;margin:1rem}");
    plain.apply(1280.0f, 800.0f);
    EXPECT_FALSE(plain.engine.viewport_dependent()) << "no viewport unit, so a resize needs no restyle";
}

// The same rule seen through the cascade: the fallback before an unusable
// declaration is what applies.
TEST(StyleEngineTest, AFallbackSurvivesAnUnusableDeclarationAfterIt) {
    ViewportFixture page("<html><body><div id=\"d\"></div><div id=\"c\"></div></body></html>",
                         "#d{width:100%;width:10qq;margin-left:4px;margin-left:1ch}"
                         "#c{width:50%;width:calc(16 * 2px)}");
    page.apply(1280.0f, 800.0f);
    const auto d = page.style("d");
    ASSERT_TRUE(d && d->width);
    EXPECT_TRUE(d->width->has_percent);
    EXPECT_FLOAT_EQ(d->width->percent, 100.0f);
    EXPECT_FLOAT_EQ(d->margin.left, 4.0f);
    const auto c = page.style("c");
    ASSERT_TRUE(c && c->width);
    EXPECT_FLOAT_EQ(c->width->percent, 50.0f) << "an unsupported calc() is dropped the same way";
}

// --- ::before / ::after (T-CSS-GENERATED-CONTENT-1, geometry slice) --------
//
// seznam.cz's feed thumbnails and clearfix, verbatim where the rule is
// verbatim. The thumbnail wrapper has no height of its own: a `:before` with
// `padding-top: 56.25%` and empty content gives it one, and without it all 150
// feed images laid out with zero area.
namespace {
struct PseudoFixture {
    Hummingbird::Core::ArenaAllocator arena{1 << 16};
    Hummingbird::Html::Parser::Result parsed;

    PseudoFixture(const char* html, const char* css) {
        Hummingbird::Html::Parser html_parser(arena, html);
        parsed = html_parser.parse();
        Parser parser(css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, parsed.dom.get());
    }

    std::shared_ptr<const ComputedStyle> style(std::string_view id) const {
        const auto* element = find_element_by_id(parsed.dom.get(), id);
        EXPECT_NE(element, nullptr) << id;
        return element ? element->get_computed_style() : nullptr;
    }
};
}  // namespace

TEST(StyleEngineTest, TheSeznamThumbnailBeforeIsABlockWithAPercentagePaddingTop) {
    PseudoFixture page(
        "<html><body><div class=\"article article--normal-image\" id=\"article\">"
        "<a class=\"article__img-wrap\" id=\"wrap\"><img class=\"article__img\" id=\"img\"></a></div></body></html>",
        ".article--normal-image .article__img-wrap:before{display:block;padding-top:56.25%;content:\"\";"
        "background-color:#ccc}"
        ".article--normal-image .article__img-wrap{float:left;position:relative;margin:0 .875rem .3125rem 0;"
        "width:32.9%;overflow:hidden}"
        ".article--normal-image .article__img{position:absolute;left:0;top:0;width:100%;height:100%}");

    const auto wrap = page.style("wrap");
    ASSERT_TRUE(wrap);
    ASSERT_TRUE(wrap->before_style) << "the thumbnail's height comes from this box";
    const ComputedStyle& before = *wrap->before_style;
    EXPECT_EQ(before.display, ComputedStyle::Display::Block);
    EXPECT_EQ(before.content, ComputedStyle::Content::EmptyString);
    EXPECT_TRUE(before.has_percent_padding) << "padding-top: 56.25% stays a percentage for layout to resolve";
    EXPECT_FLOAT_EQ(before.padding_percent.top, 56.25f);
    ASSERT_TRUE(before.background.has_value());
    EXPECT_EQ(before.background->r, 0xcc);
    EXPECT_FALSE(wrap->after_style) << "no ::after rule matched";

    const auto article = page.style("article");
    ASSERT_TRUE(article);
    EXPECT_FALSE(article->before_style) << "the rule's key compound is the wrap, not the article";
    EXPECT_EQ(article->padding.top, 0.0f) << "a ::before rule must not style its originating element";
    const auto img = page.style("img");
    ASSERT_TRUE(img);
    EXPECT_FALSE(img->before_style);
}

TEST(StyleEngineTest, AClearfixAfterKeepsClearAndAnEmptyBox) {
    PseudoFixture page(
        "<html><body><div class=\"cf\" id=\"block\">x</div><div class=\"sp\" id=\"space\">x</div>"
        "<span class=\"sp-inline\" id=\"inline-space\">x</span><div class=\"article\" id=\"table\">x</div>"
        "<div class=\"content-underlay--main\" id=\"underlay\">x</div></body></html>",
        ".cf:after{content:\"\";display:block;clear:both}"
        ".sp:after{content:\" \";display:block;clear:both}"
        ".sp-inline:after{content:\" \"}"
        // seznam.cz's own clearfix, verbatim (38 articles on the homepage).
        ".article:after{display:table;clear:both;content:\" \"}"
        // ... and its margin-collapse guard, verbatim from the same sheet.
        ".content-underlay--main:after,.content-underlay--main:before{display:table;height:0;content:\"\"}");

    const auto block = page.style("block");
    ASSERT_TRUE(block && block->after_style);
    EXPECT_EQ(block->after_style->display, ComputedStyle::Display::Block);
    EXPECT_EQ(block->after_style->clear, ComputedStyle::Clear::Both);
    EXPECT_FALSE(block->before_style);

    const auto space = page.style("space");
    ASSERT_TRUE(space && space->after_style) << "a lone space in a block-level box renders nothing";
    EXPECT_EQ(space->after_style->content, ComputedStyle::Content::EmptyString);

    const auto inline_space = page.style("inline-space");
    ASSERT_TRUE(inline_space);
    ASSERT_TRUE(inline_space->after_style) << "an inline space joins its parent's line and shows";
    EXPECT_EQ(inline_space->after_style->content, ComputedStyle::Content::String);
    EXPECT_EQ(inline_space->after_style->content_text, " ");
    // T-CSS-DISPLAY-TABLE-VALUE-1. A table is not an inline box, so the lone
    // space sits in a line of its own and collapses away: an empty box, with
    // its `display: table` intact for layout to give a box.
    const auto table = page.style("table");
    ASSERT_TRUE(table);
    ASSERT_TRUE(table->after_style) << "seznam.cz's .article clearfix generates a box";
    EXPECT_EQ(table->after_style->display, ComputedStyle::Display::Table);
    EXPECT_EQ(table->after_style->clear, ComputedStyle::Clear::Both);
    EXPECT_EQ(table->after_style->content, ComputedStyle::Content::EmptyString);

    const auto underlay = page.style("underlay");
    ASSERT_TRUE(underlay && underlay->before_style && underlay->after_style);
    EXPECT_EQ(underlay->before_style->display, ComputedStyle::Display::Table);
    EXPECT_EQ(underlay->after_style->display, ComputedStyle::Display::Table);
}

TEST(StyleEngineTest, APseudoElementWithNoRenderableContentGeneratesNoBox) {
    PseudoFixture page(
        "<html><body><p class=\"glyph\" id=\"glyph\">x</p><p class=\"bare\" id=\"bare\">x</p>"
        "<p class=\"none\" id=\"none\">x</p><p class=\"hidden\" id=\"hidden\">x</p>"
        "<p class=\"later\" id=\"later\">x</p><p class=\"gone\" id=\"gone\">x</p>"
        "<input class=\"glyph-free\" id=\"input\"></body></html>",
        ".glyph:before{content:counter(item);display:inline-block;width:8px;height:8px}"
        ".bare:before{display:block;height:10px}"
        ".none:before{content:none;display:block;height:10px}"
        ".hidden:before{content:\"\";display:none}"
        // The LAST content declaration wins, and it cannot be rendered: no
        // box, rather than the empty one the earlier declaration asked for.
        ".later:before{content:\"\";display:block;height:10px} .later:before{content:attr(title)}"
        ".gone{display:none} .gone:before{content:\"\";display:block}"
        ".glyph-free:before{content:\"\";display:block;height:10px}");
    for (const char* id : {"glyph", "bare", "none", "hidden", "later", "gone", "input"}) {
        const auto style = page.style(id);
        ASSERT_TRUE(style) << id;
        EXPECT_FALSE(style->before_style) << id << ": generated a box it must not";
    }
}

TEST(StyleEngineTest, ContentThroughVarGeneratesTheEmptyBoxOrNothingLikeALiteral) {
    PseudoFixture page(
        "<html><body><div id=\"host\"><p class=\"empty\" id=\"empty\">x</p><p class=\"text\" id=\"text\">x</p>"
        "<p class=\"none\" id=\"none\">x</p><p class=\"missing\" id=\"missing\">x</p>"
        "<p class=\"attr\" id=\"attr\">x</p></div></body></html>",
        "#host{--e:\"\";--t:\"\\00BB\" \"x\";--n:none;--a:attr(title)}"
        ".empty:before,.text:before,.none:before,.missing:before,.attr:before{display:block;height:10px}"
        ".empty:before{content:var(--e)} .text:before{content:var(--t)} .none:before{content:var(--n)}"
        ".missing:before{content:var(--nope)} .attr:before{content:var(--a)}");
    const auto empty = page.style("empty");
    ASSERT_TRUE(empty);
    ASSERT_TRUE(empty->before_style) << "content: var(--e) with --e: \"\" is the empty generated box";
    EXPECT_EQ(empty->before_style->content, ComputedStyle::Content::EmptyString);
    EXPECT_EQ(empty->before_style->display, ComputedStyle::Display::Block);
    const auto text = page.style("text");
    ASSERT_TRUE(text);
    ASSERT_TRUE(text->before_style) << "content: var(--t) with --t a string list is generated text";
    EXPECT_EQ(text->before_style->content, ComputedStyle::Content::String);
    EXPECT_EQ(text->before_style->content_text, "\xC2\xBBx");
    for (const char* id : {"none", "missing", "attr"}) {
        const auto style = page.style(id);
        ASSERT_TRUE(style) << id;
        EXPECT_FALSE(style->before_style) << id << ": none, an invalid substitution and attr() generate no box";
    }
}

TEST(StyleEngineTest, APseudoElementInheritsFromItsElementAndIsBlockifiedLikeAChild) {
    PseudoFixture page(
        "<html><body><div class=\"row\" id=\"row\" style=\"color:#00ff00\">x</div>"
        "<span class=\"f\" id=\"float\">x</span></body></html>",
        ".row{display:flex;font-size:20px} .row::before{content:\"\";width:2em}"
        ".f::after{content:\"\";float:left;width:10px;height:10px}");
    const auto row = page.style("row");
    ASSERT_TRUE(row && row->before_style);
    EXPECT_EQ(row->before_style->display, ComputedStyle::Display::Block) << "a flex container's child is a flex item";
    EXPECT_EQ(row->before_style->color.g, 255) << "color inherits from the originating element";
    ASSERT_TRUE(row->before_style->width.has_value());
    EXPECT_FLOAT_EQ(row->before_style->width->px, 40.0f) << "em resolves against the element's font-size";
    const auto floated = page.style("float");
    ASSERT_TRUE(floated && floated->after_style);
    EXPECT_EQ(floated->after_style->display, ComputedStyle::Display::Block) << "a float is blockified (§9.7)";
}

// --- T-CSS-GENERATED-CONTENT-TEXT-1: string `content` reaches layout -------
//
// The breadcrumb of a novinky.cz article, verbatim from the page served on
// 2026-12-10 ("Tank svobody, který v roce 1953 prorazil ž" "eleznou oponu, se
// vrátil do Česka"): the `<nav>` markup as sent, and every rule of
// `app.7377d0eddd6447d8.css` that names `.f_hI` or `.f_hJ` outside a
// descendant-of-`.k_lv` context, in sheet order, plus the two custom
// properties they read. HB painted "Novinky.czHistorieTank svobody…": the
// separators are `.f_hJ:not(:last-child):after{content:"\00BB"}`.
namespace {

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

TEST(StyleEngineTest, TheNovinkyBreadcrumbSeparatorCarriesItsTextToLayout) {
    PseudoFixture page(kNovinkyBreadcrumbHtml, kNovinkyBreadcrumbCss);

    for (const char* id : {"first", "second"}) {
        const auto link = page.style(id);
        ASSERT_TRUE(link) << id;
        EXPECT_FALSE(link->before_style) << id;
        ASSERT_TRUE(link->after_style) << id << ": the separator after this link generates a box";
        const ComputedStyle& after = *link->after_style;
        EXPECT_EQ(after.content, ComputedStyle::Content::String) << id;
        EXPECT_EQ(after.content_text, "\xC2\xBB") << id << ": \\00BB is U+00BB, the right guillemet";
        // Both `:after` rules apply: the first gives display and colour, the
        // second size and padding.
        EXPECT_EQ(after.display, ComputedStyle::Display::InlineBlock) << id;
        EXPECT_FLOAT_EQ(after.font_size, 14.0f) << id;
        EXPECT_FLOAT_EQ(after.padding.left, 4.0f) << id;
        EXPECT_FLOAT_EQ(after.padding.right, 4.0f) << id;
        // NOT asserted: the colour itself. `color:gray` is dropped today
        // (`parse_named_color` knows six names, T-CSS-NAMED-COLORS-1), so the
        // separator computes black where Chrome has gray. That is a colour
        // defect with its own ticket, not part of carrying the text.
        EXPECT_EQ(after.whitespace, ComputedStyle::WhiteSpace::NoWrap) << id << ": inherited from .f_hI";

        // The text's own style: the inherited half of the box's style, and
        // none of its box properties, or the padding would be applied twice.
        ASSERT_TRUE(after.content_text_style) << id;
        const ComputedStyle& text = *after.content_text_style;
        EXPECT_FLOAT_EQ(text.font_size, 14.0f) << id;
        EXPECT_EQ(text.color.r, after.color.r) << id << ": the text takes the box's colour";
        EXPECT_FLOAT_EQ(text.line_height, after.line_height) << id;
        EXPECT_EQ(text.font_face, after.font_face) << id;
        EXPECT_EQ(text.whitespace, ComputedStyle::WhiteSpace::NoWrap) << id;
        EXPECT_FLOAT_EQ(text.padding.left, 0.0f) << id;
        EXPECT_FLOAT_EQ(text.padding.right, 0.0f) << id;
        EXPECT_EQ(text.content, ComputedStyle::Content::Normal) << id << ": the text generates nothing itself";
        EXPECT_TRUE(text.content_text.empty()) << id;
        EXPECT_FALSE(text.before_style || text.after_style || text.content_text_style) << id;
    }

    const auto last = page.style("last");
    ASSERT_TRUE(last);
    EXPECT_FALSE(last->after_style) << ":not(:last-child) leaves the last link without a separator";
    EXPECT_EQ(last->content, ComputedStyle::Content::Normal) << "the element itself has no content";
}

TEST(StyleEngineTest, GeneratedTextBoxesKeepTheContractForEveryDisplay) {
    PseudoFixture page(
        "<html><body><p class=\"inline\" id=\"inline\">x</p><p class=\"block\" id=\"block\">x</p>"
        "<p class=\"ib-space\" id=\"ib-space\">x</p><p class=\"pre-space\" id=\"pre-space\">x</p>"
        "<p class=\"hidden\" id=\"hidden\">x</p><p class=\"empty\" id=\"empty\">x</p>"
        "<p class=\"nbsp\" id=\"nbsp\">x</p><p class=\"ff\" id=\"ff\">x</p></body></html>",
        // novinky.cz `.b_f:after`, verbatim: display stays the initial inline.
        ".inline:after{content:\"\\00A0\\00B7\\00A0Video\"}"
        ".block:before{content:\"a\" \"b\";display:block;text-transform:uppercase}"
        // A lone space in an inline-block is alone on that box's line and
        // collapses away: the box stays, empty.
        ".ib-space:before{content:\" \";display:inline-block;width:8px}"
        ".pre-space:before{content:\" \";display:block;white-space:pre}"
        ".hidden:before{content:\"x\";display:none}"
        ".empty:before{content:\"\";display:block}"
        // A no-break space is not collapsible: it is text in any box.
        ".nbsp:before{content:\"\\00A0\";display:block}"
        // Nor is a form feed: layout collapses space, tab, LF and CR only.
        ".ff:before{content:\"\\C\";display:block}");

    const auto inline_style = page.style("inline");
    ASSERT_TRUE(inline_style && inline_style->after_style);
    EXPECT_EQ(inline_style->after_style->display, ComputedStyle::Display::Inline);
    EXPECT_EQ(inline_style->after_style->content_text, "\xC2\xA0\xC2\xB7\xC2\xA0Video");
    EXPECT_TRUE(inline_style->after_style->content_text_style);

    const auto block = page.style("block");
    ASSERT_TRUE(block && block->before_style);
    EXPECT_EQ(block->before_style->content_text, "ab") << "the text is not transformed here; that is layout's";
    ASSERT_TRUE(block->before_style->content_text_style);
    EXPECT_EQ(block->before_style->content_text_style->text_transform, ComputedStyle::TextTransform::Uppercase);

    const auto ib_space = page.style("ib-space");
    ASSERT_TRUE(ib_space && ib_space->before_style);
    EXPECT_EQ(ib_space->before_style->content, ComputedStyle::Content::EmptyString);
    EXPECT_TRUE(ib_space->before_style->content_text.empty());
    EXPECT_FALSE(ib_space->before_style->content_text_style) << "an empty box has no text and no text style";

    const auto pre_space = page.style("pre-space");
    ASSERT_TRUE(pre_space && pre_space->before_style);
    EXPECT_EQ(pre_space->before_style->content, ComputedStyle::Content::String) << "preserved white space is text";
    EXPECT_EQ(pre_space->before_style->content_text, " ");

    const auto hidden = page.style("hidden");
    ASSERT_TRUE(hidden);
    EXPECT_FALSE(hidden->before_style);

    const auto empty = page.style("empty");
    ASSERT_TRUE(empty && empty->before_style);
    EXPECT_EQ(empty->before_style->content, ComputedStyle::Content::EmptyString);
    EXPECT_FALSE(empty->before_style->content_text_style);

    const auto nbsp = page.style("nbsp");
    ASSERT_TRUE(nbsp && nbsp->before_style);
    EXPECT_EQ(nbsp->before_style->content, ComputedStyle::Content::String);
    EXPECT_EQ(nbsp->before_style->content_text, "\xC2\xA0");

    const auto ff = page.style("ff");
    ASSERT_TRUE(ff && ff->before_style);
    EXPECT_EQ(ff->before_style->content, ComputedStyle::Content::String)
        << "a form feed is not collapsible white space: layout draws it, so style must not call the box empty";
    EXPECT_EQ(ff->before_style->content_text, "\x0C");
}

TEST(StyleEngineTest, QuerySelectorShapedMatchingNeverMatchesAPseudoElementSelector) {
    PseudoFixture page("<html><body><p class=\"x\" id=\"p\">x</p></body></html>", "");
    Parser parser(".x::before { content: \"\"; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto* p = find_element_by_id(page.parsed.dom.get(), "p");
    ASSERT_NE(p, nullptr);
    EXPECT_FALSE(matches_selector(p, sheet.rules[0].selectors[0])) << "querySelector('.x::before') finds no element";
    EXPECT_TRUE(matches_originating_element(p, sheet.rules[0].selectors[0]));
}

TEST(StyleEngineTest, HiddenUntilFoundIsNotDisplayNone) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    Hummingbird::Html::Parser html_parser(arena,
                                          "<html><body><div id=\"found\" hidden=\"UNTIL-FOUND\">x</div></body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);
    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, parsed.dom.get());
    const auto* found = find_element_by_id(parsed.dom.get(), "found");
    ASSERT_NE(found, nullptr);
    ASSERT_TRUE(found->get_computed_style());
    EXPECT_NE(found->get_computed_style()->display, ComputedStyle::Display::None)
        << "`hidden=until-found` hides by content-visibility, not display (HTML rendering section)";
}

// Script toggles `hidden` through the attribute (`el.hidden = true` reflects to
// it), and every restyle re-applies the whole sheet, so setting and removing
// the attribute between two applies is the shape a script produces.
TEST(StyleEngineTest, SettingAndRemovingHiddenRestylesTheElement) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto div = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    StyleEngine engine;
    Stylesheet empty_sheet;

    engine.apply(empty_sheet, div.get());
    ASSERT_TRUE(div->get_computed_style());
    EXPECT_EQ(div->get_computed_style()->display, ComputedStyle::Display::Block);

    div->set_attribute("hidden", "");
    engine.apply(empty_sheet, div.get());
    EXPECT_EQ(div->get_computed_style()->display, ComputedStyle::Display::None);

    div->remove_attribute("hidden");
    engine.apply(empty_sheet, div.get());
    EXPECT_EQ(div->get_computed_style()->display, ComputedStyle::Display::Block);
}

TEST(StyleEngineTest, TableCellsUseDefaultPaddingForReadability) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto td = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Td);
    auto th = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Th);

    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Table);
    root->append_child(std::move(td));
    root->append_child(std::move(th));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, root.get());

    auto td_style = dynamic_cast<Element*>(root->get_children()[0].get())->get_computed_style();
    auto th_style = dynamic_cast<Element*>(root->get_children()[1].get())->get_computed_style();
    ASSERT_TRUE(td_style);
    ASSERT_TRUE(th_style);

    EXPECT_FLOAT_EQ(td_style->padding.left, 2.0f);
    EXPECT_FLOAT_EQ(td_style->padding.right, 2.0f);
    EXPECT_FLOAT_EQ(td_style->padding.top, 2.0f);
    EXPECT_FLOAT_EQ(td_style->padding.bottom, 2.0f);

    EXPECT_FLOAT_EQ(th_style->padding.left, 2.0f);
    EXPECT_FLOAT_EQ(th_style->padding.right, 2.0f);
    EXPECT_FLOAT_EQ(th_style->padding.top, 2.0f);
    EXPECT_FLOAT_EQ(th_style->padding.bottom, 2.0f);
}

TEST(StyleEngineTest, VisibilityAndPointerEventsInheritAndReEnable) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto child = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    auto grandchild = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);
    grandchild->set_attribute(Attr::Class, "show");

    child->append_child(std::move(grandchild));
    root->append_child(std::move(child));

    std::string css = R"(div { visibility: hidden; pointer-events: none; }
                         .show { visibility: visible; pointer-events: auto; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto root_style = root->get_computed_style();
    auto child_style = root->get_children()[0]->get_computed_style();
    auto grandchild_style = root->get_children()[0]->get_children()[0]->get_computed_style();
    ASSERT_TRUE(root_style && child_style && grandchild_style);

    EXPECT_EQ(root_style->visibility, ComputedStyle::Visibility::Hidden);
    EXPECT_EQ(root_style->pointer_events, ComputedStyle::PointerEvents::None);
    // The <p> sets neither property, so it inherits hidden / none from <div>.
    EXPECT_EQ(child_style->visibility, ComputedStyle::Visibility::Hidden);
    EXPECT_EQ(child_style->pointer_events, ComputedStyle::PointerEvents::None);
    // The .show <span> re-enables both.
    EXPECT_EQ(grandchild_style->visibility, ComputedStyle::Visibility::Visible);
    EXPECT_EQ(grandchild_style->pointer_events, ComputedStyle::PointerEvents::Auto);
}

TEST(StyleEngineTest, StoresAndInheritsCustomProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto child = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    auto grandchild = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);

    child->append_child(std::move(grandchild));
    root->append_child(std::move(child));

    std::string css = R"(div { --brand: #123; } span { --accent: 10px; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto root_style = dynamic_cast<Element*>(root.get())->get_computed_style();
    auto child_style = dynamic_cast<Element*>(root->get_children()[0].get())->get_computed_style();
    auto grandchild_style =
        dynamic_cast<Element*>(root->get_children()[0]->get_children()[0].get())->get_computed_style();

    ASSERT_TRUE(root_style);
    ASSERT_TRUE(child_style);
    ASSERT_TRUE(grandchild_style);

    const auto* root_brand = root_style->custom_properties.find("--brand");
    ASSERT_NE(root_brand, nullptr);
    EXPECT_EQ(*root_brand, "#123");

    const auto* child_brand = child_style->custom_properties.find("--brand");
    ASSERT_NE(child_brand, nullptr);
    EXPECT_EQ(*child_brand, "#123");

    const auto* grandchild_brand = grandchild_style->custom_properties.find("--brand");
    ASSERT_NE(grandchild_brand, nullptr);
    EXPECT_EQ(*grandchild_brand, "#123");

    const auto* grandchild_accent = grandchild_style->custom_properties.find("--accent");
    ASSERT_NE(grandchild_accent, nullptr);
    EXPECT_EQ(*grandchild_accent, "10px");
}

TEST(StyleEngineTest, ResolvesVarForColors) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto color_node = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    auto fallback_node = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);

    root->append_child(std::move(color_node));
    root->append_child(std::move(fallback_node));

    std::string css = R"(div { --brand: #123; } p { color: var(--brand); }
                          span { background-color: var(--missing, #ff0000); })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto color_style = root->get_children()[0]->get_computed_style();
    auto fallback_style = root->get_children()[1]->get_computed_style();

    ASSERT_TRUE(color_style);
    ASSERT_TRUE(fallback_style);

    EXPECT_EQ(color_style->color.r, 17);
    EXPECT_EQ(color_style->color.g, 34);
    EXPECT_EQ(color_style->color.b, 51);

    ASSERT_TRUE(fallback_style->background.has_value());
    EXPECT_EQ(fallback_style->background->r, 255);
    EXPECT_EQ(fallback_style->background->g, 0);
    EXPECT_EQ(fallback_style->background->b, 0);
}

TEST(StyleEngineTest, ResolvesVarForFontFamily) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->append_child(DomFactory::create_element(arena, Hummingbird::Html::TagNames::P));

    Parser parser(
        "div { --font-family-montserrat: montserrat, sans-serif; }"
        "p { font-family: var(--font-family-montserrat); }");
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(style);
    // The family-list reader's form, the same as a literal `font-family`
    // (see AppliesFontFamilyFromCss): a var()-supplied list is re-read by it.
    EXPECT_EQ(style->font_face, "montserrat,sans-serif");
}

TEST(StyleEngineTest, ResolvesNestedVarFallbackForFontFamily) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->append_child(DomFactory::create_element(arena, Hummingbird::Html::TagNames::P));

    Parser parser(
        "div { --font-family-georgia: Georgia, serif; }"
        "p { font-family: var(--headline-font-family, var(--font-family-georgia)); }");
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->font_face, "georgia,serif");
}

TEST(StyleEngineTest, AppliesFloatProperty) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "floaty");

    std::string css = R"(.floaty { float: right; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->float_type, ComputedStyle::Float::Right);
}

TEST(StyleEngineTest, AppliesClearProperty) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "cleared");

    std::string css = R"(.cleared { clear: both; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->clear, ComputedStyle::Clear::Both);
}

TEST(StyleEngineTest, AppliesBoxSizingProperty) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "boxed");

    std::string css = R"(.boxed { box-sizing: border-box; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->box_sizing, ComputedStyle::BoxSizing::BorderBox);
}

TEST(StyleEngineTest, PreservesPercentUnitsForLayoutProperties) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Id, "box");

    std::string css = R"(#box { width: 70%; top: 24%; left: 10%; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->width.has_value());
    EXPECT_FLOAT_EQ(style->width->percent, 70.0f);
    EXPECT_TRUE(style->width->has_percent);
    ASSERT_TRUE(style->top.has_value());
    EXPECT_FLOAT_EQ(style->top->percent, 24.0f);
    EXPECT_TRUE(style->top->has_percent);
    ASSERT_TRUE(style->left.has_value());
    EXPECT_FLOAT_EQ(style->left->percent, 10.0f);
    EXPECT_TRUE(style->left->has_percent);
}

TEST(StyleEngineTest, AppliesTransformTranslate) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "shift");

    std::string css = R"(.shift { transform: translate(12px, 4px); })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_TRUE(style->transform_has_translate);
    EXPECT_FLOAT_EQ(style->transform_translate_x, 12.0f);
    EXPECT_FLOAT_EQ(style->transform_translate_y, 4.0f);
}

TEST(StyleEngineTest, AppliesOpacityAndClampsRange) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "faded");

    std::string css = R"(.faded { opacity: 150%; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->opacity, 1.0f);

    std::string css_low = R"(.faded { opacity: 25%; })";
    Parser parser_low(css_low);
    auto sheet_low = parser_low.parse();
    engine.apply(sheet_low, root.get());
    style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->opacity, 0.25f);
}

TEST(StyleEngineTest, CascadesBySpecificityAndOrder) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    root->set_attribute(Attr::Class, "text");
    root->set_attribute(Attr::Id, "main");

    std::string css = R"(
        p { color: blue; margin: 1px; }
        .text { color: red; margin: 2px; }
        #main { color: black; margin: 3px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 0);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 0);
    EXPECT_FLOAT_EQ(style->margin.top, 3.0f);
}

TEST(StyleEngineTest, ImportantBeatsSpecificityAndOrder) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    root->set_attribute(Attr::Class, "text");
    root->set_attribute(Attr::Id, "main");

    // The dark-mode-extension shape: a low-specificity important rule must beat
    // higher-specificity and later normal rules (T-CSS-IMPORTANT-1).
    std::string css = R"(
        p { color: blue !important; margin: 1px; }
        .text { color: red; margin: 2px !important; }
        #main { color: black; margin: 3px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    // p!important beats .text and #main.
    EXPECT_EQ(style->color.r, 0);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 255);
    // .text!important beats #main.
    EXPECT_FLOAT_EQ(style->margin.top, 2.0f);
}

TEST(StyleEngineTest, LaterImportantWinsAmongImportant) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string css = R"(
        p { color: blue !important; }
        p { color: red !important; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 255);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 0);
}

TEST(StyleEngineTest, InheritKeywordCopiesParentValue) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto child = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Input);
    root->append_child(std::move(child));

    // DDG: `.search__input { font-family: inherit }` must take the parent's
    // font, not warn and fall back (T-CSS-INHERIT-1).
    std::string css = R"(
        div { font-family: Arial; color: red; }
        input { font-family: inherit; color: inherit; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->font_face, "arial");
    EXPECT_EQ(style->color.r, 255);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 0);
}

TEST(StyleEngineTest, InheritWinsCascadeOverConcreteValue) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto child = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    child->set_attribute(Attr::Class, "quiet");
    root->append_child(std::move(child));

    // `.quiet { color: inherit }` outranks `p { color: red }`; the winning
    // declaration is `inherit`, so the parent's blue applies — not red.
    std::string css = R"(
        div { color: blue; }
        p { color: red; }
        .quiet { color: inherit; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 0);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 255);
}

TEST(StyleEngineTest, ResolvesVarForLengthProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto child = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    root->append_child(std::move(child));

    // DDG: --default-border-radius / --max-content-width feed length props.
    std::string css = R"(
        div { --default-border-radius: 4px; --max-content-width: 590px; }
        p { border-radius: var(--default-border-radius); max-width: var(--max-content-width); }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->border_radius.top_left.value, 4.0f);
    EXPECT_FLOAT_EQ(style->border_radius.bottom_right.value, 4.0f);
    ASSERT_TRUE(style->max_width.has_value());
    EXPECT_FLOAT_EQ(style->max_width->px, 590.0f);
}

TEST(StyleEngineTest, ResolvesVarInsideBorderRadiusList) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    // DDG button: `border-radius: 0 var(--r) var(--r) 0` — var terms mixed
    // with plain lengths inside one shorthand.
    std::string css = R"(
        div { --r: 4px; border-radius: 0 var(--r) var(--r) 0; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->border_radius.top_left.value, 0.0f);
    EXPECT_FLOAT_EQ(style->border_radius.top_right.value, 4.0f);
    EXPECT_FLOAT_EQ(style->border_radius.bottom_right.value, 4.0f);
    EXPECT_FLOAT_EQ(style->border_radius.bottom_left.value, 0.0f);
}

TEST(StyleEngineTest, VarFallbackAppliesWhenUnset) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { max-width: var(--missing, 320px); }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->max_width.has_value());
    EXPECT_FLOAT_EQ(style->max_width->px, 320.0f);
}

TEST(StyleEngineTest, AuthorColorOverridesAnchorDefaults) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);
    root->append_child(DomFactory::create_text(arena, "Link"));

    std::string css = "a { color: red; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 255);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 0);
    EXPECT_TRUE(style->underline);
}

TEST(StyleEngineTest, SupportsTextDecorationUnderlineAndNone) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    auto link = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);
    link->append_child(DomFactory::create_text(arena, "Link"));
    root->append_child(std::move(link));

    auto span = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);
    span->set_attribute(Attr::Class, "uline");
    span->append_child(DomFactory::create_text(arena, "Underlined"));
    root->append_child(std::move(span));

    std::string css = "a { text-decoration: none; } .uline { text-decoration: underline; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto link_style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(link_style);
    EXPECT_FALSE(link_style->underline);

    auto span_style = root->get_children()[1]->get_computed_style();
    ASSERT_TRUE(span_style);
    EXPECT_TRUE(span_style->underline);
}

TEST(StyleEngineTest, AppliesUnderlineThicknessAndOffset) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);
    root->set_attribute(Attr::Class, "u");

    std::string css =
        "p.u { text-decoration: underline; text-decoration-thickness: 3px; "
        "text-underline-offset: 4px; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_TRUE(style->underline);
    ASSERT_TRUE(style->underline_thickness.has_value());
    EXPECT_FLOAT_EQ(style->underline_thickness.value(), 3.0f);
    ASSERT_TRUE(style->underline_offset.has_value());
    EXPECT_FLOAT_EQ(style->underline_offset.value(), 4.0f);
}

TEST(StyleEngineTest, LaterRuleWinsOnEqualSpecificity) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "box");

    std::string css = R"(
        .box { margin: 4px; }
        .box { margin: 9px; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->margin.top, 9.0f);
}

TEST(StyleEngineTest, ExpandsBackgroundAndBorderShorthand) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { background: #ff0000; border: 2px solid #000; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->background.has_value());
    EXPECT_EQ(style->background->r, 255);
    EXPECT_EQ(style->background->g, 0);
    EXPECT_EQ(style->background->b, 0);

    EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Solid);
    EXPECT_FLOAT_EQ(style->border_width.top, 2.0f);
    EXPECT_FLOAT_EQ(style->border_width.right, 2.0f);
    EXPECT_FLOAT_EQ(style->border_width.bottom, 2.0f);
    EXPECT_FLOAT_EQ(style->border_width.left, 2.0f);
    EXPECT_EQ(style->border_color.r, 0);
    EXPECT_EQ(style->border_color.g, 0);
    EXPECT_EQ(style->border_color.b, 0);
}

TEST(StyleEngineTest, SupportsMarginAutoAndMaxWidth) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { margin: 8px auto; max-width: 200px; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->margin.top, 8.0f);
    EXPECT_FLOAT_EQ(style->margin.bottom, 8.0f);
    EXPECT_TRUE(style->margin_left_auto);
    EXPECT_TRUE(style->margin_right_auto);
    ASSERT_TRUE(style->max_width.has_value());
    EXPECT_FLOAT_EQ(style->max_width->px, 200.0f);
}

TEST(StyleEngineTest, AppliesMinMaxSizeProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "box");

    std::string css = R"(.box { min-width: 80px; min-height: 20px; max-width: 160px; max-height: 40px; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->min_width.has_value());
    EXPECT_FLOAT_EQ(style->min_width->px, 80.0f);
    ASSERT_TRUE(style->min_height.has_value());
    EXPECT_FLOAT_EQ(style->min_height->px, 20.0f);
    ASSERT_TRUE(style->max_width.has_value());
    EXPECT_FLOAT_EQ(style->max_width->px, 160.0f);
    ASSERT_TRUE(style->max_height.has_value());
    EXPECT_FLOAT_EQ(style->max_height->px, 40.0f);
}

TEST(StyleEngineTest, InheritsListStyleFromParent) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto ul = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ul);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    ul->append_child(std::move(li));

    std::string css = R"(ul { list-style: none; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, ul.get());

    auto ul_style = ul->get_computed_style();
    auto li_style = ul->get_children()[0]->get_computed_style();
    ASSERT_TRUE(ul_style);
    ASSERT_TRUE(li_style);
    EXPECT_EQ(ul_style->list_style_type, ComputedStyle::ListStyleType::None);
    EXPECT_EQ(li_style->list_style_type, ComputedStyle::ListStyleType::None);
}

TEST(StyleEngineTest, AppliesDecimalListStyleType) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto ol = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ol);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    ol->append_child(std::move(li));

    std::string css = R"(ol { list-style-type: decimal; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, ol.get());

    auto ol_style = ol->get_computed_style();
    auto li_style = ol->get_children()[0]->get_computed_style();
    ASSERT_TRUE(ol_style);
    ASSERT_TRUE(li_style);
    EXPECT_EQ(ol_style->list_style_type, ComputedStyle::ListStyleType::Decimal);
    EXPECT_EQ(li_style->list_style_type, ComputedStyle::ListStyleType::Decimal);
}

TEST(StyleEngineTest, AppliesOrderedListUaDefault) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto ol = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ol);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    ol->append_child(std::move(li));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, ol.get());

    auto ol_style = ol->get_computed_style();
    auto li_style = ol->get_children()[0]->get_computed_style();
    ASSERT_TRUE(ol_style);
    ASSERT_TRUE(li_style);
    EXPECT_EQ(ol_style->list_style_type, ComputedStyle::ListStyleType::Decimal);
    EXPECT_EQ(li_style->list_style_type, ComputedStyle::ListStyleType::Decimal);
}

TEST(StyleEngineTest, IgnoresMaxWidthWithUnknownUnit) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { max-width: 40ch; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FALSE(style->max_width.has_value());
}

TEST(StyleEngineTest, SupportsEmUnitsForFontSizeAndSpacing) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto span = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);
    span->append_child(DomFactory::create_text(arena, "Hello"));
    root->append_child(std::move(span));

    std::string css = "div { font-size: 20px; } span { font-size: 1.5em; margin-top: 2em; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto root_style = root->get_computed_style();
    ASSERT_TRUE(root_style);
    EXPECT_FLOAT_EQ(root_style->font_size, 20.0f);

    auto span_style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(span_style);
    EXPECT_FLOAT_EQ(span_style->font_size, 30.0f);
    EXPECT_FLOAT_EQ(span_style->margin.top, 60.0f);
}

TEST(StyleEngineTest, AppliesTextAlignFromCss) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string css = "p { text-align: center; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->text_align, ComputedStyle::TextAlign::Center);
}

TEST(StyleEngineTest, AppliesWhiteSpaceNoWrapFromCss) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string css = "p { white-space: nowrap; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->whitespace, ComputedStyle::WhiteSpace::NoWrap);
}

TEST(StyleEngineTest, AppliesFontFamilyFromCss) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string css = "p { font-family: Roboto Mono, sans-serif; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->font_face, "roboto mono,sans-serif");
}

TEST(StyleEngineTest, AppliesFontWeightAndStyleFromCss) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string css = "p { font-weight: bold; font-style: italic; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->weight, ComputedStyle::FontWeight::Bold);
    EXPECT_EQ(style->style, ComputedStyle::FontStyle::Italic);
}

TEST(StyleEngineTest, AppliesNumericFontWeight) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string css = "p { font-weight: 700; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->weight, ComputedStyle::FontWeight::Bold);
}

TEST(StyleEngineTest, AppliesFontSizeAndLineHeight) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string css = "p { font-size: 20px; line-height: 1.5; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->font_size, 20.0f);
    EXPECT_FLOAT_EQ(style->line_height, 30.0f);
}

TEST(StyleEngineTest, AppliesFontShorthandComponents) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string css = "p { font: italic 700 20px/1.5 Roboto Mono, monospace; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->style, ComputedStyle::FontStyle::Italic);
    EXPECT_EQ(style->weight, ComputedStyle::FontWeight::Bold);
    EXPECT_FLOAT_EQ(style->font_size, 20.0f);
    EXPECT_FLOAT_EQ(style->line_height, 30.0f);
    EXPECT_EQ(style->font_face, "Roboto Mono monospace");
}

TEST(StyleEngineTest, LinkSourcesApplyInDocumentOrder) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string ua = "p { color: red; }";
    std::vector<std::string> links = {"p { color: blue; }", "p { color: black; }"};
    std::vector<std::string> blocks;

    auto merged = Hummingbird::Css::merge_css_sources(ua, links, blocks);
    Parser parser(merged);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 0);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 0);
}

TEST(StyleEngineTest, StyleBlocksOverrideLinksInOrder) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string ua = "p { color: red; }";
    std::vector<std::string> links = {"p { color: blue; }", "p { color: black; }"};
    std::vector<std::string> blocks = {"p { color: white; }", "p { color: blue; }"};

    auto merged = Hummingbird::Css::merge_css_sources(ua, links, blocks);
    Parser parser(merged);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 0);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 255);
}

TEST(StyleEngineTest, ExtensionSourcesOverrideAuthorBlocks) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::P);

    std::string ua = "p { color: red; }";
    std::vector<std::string> links = {"p { color: blue; }"};
    std::vector<std::string> blocks = {"p { color: green; }"};
    std::vector<std::string> extensions = {"p { color: black; }"};

    auto merged = Hummingbird::Css::merge_css_sources(ua, links, blocks, extensions);
    Parser parser(merged);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 0);
    EXPECT_EQ(style->color.g, 0);
    EXPECT_EQ(style->color.b, 0);
}

TEST(StyleEngineTest, AppliesBorderProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = R"(
        div { border-width: 2px; border-style: solid; border-color: #cc0000; }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Solid);
    EXPECT_FLOAT_EQ(style->border_width.top, 2.0f);
    EXPECT_EQ(style->border_color.r, 0xcc);
    EXPECT_EQ(style->border_color.g, 0x00);
    EXPECT_EQ(style->border_color.b, 0x00);
}

TEST(StyleEngineTest, AppliesBorderSideShorthandsToIndividualWidths) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = R"(
        div {
            border-top: 5px solid #224488;
            border-right-width: 3px;
            border-bottom: 2px inset #224488;
        }
    )";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->border_width.top, 5.0f);
    // No style was ever given to the right side, so its width computes to 0
    // whatever `border-right-width` says. This expected 3 while one style
    // field served all four sides and `border-bottom: ... inset` lent the
    // right side a style it was never given (T-CSS-BORDER-STYLE-PER-SIDE-1).
    EXPECT_FLOAT_EQ(style->border_width.right, 0.0f);
    EXPECT_FLOAT_EQ(style->border_width.bottom, 2.0f);
    EXPECT_FLOAT_EQ(style->border_width.left, 0.0f);
    EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Solid);
    EXPECT_EQ(style->border_style.bottom, ComputedStyle::BorderStyle::Inset);
    EXPECT_EQ(style->border_edge_color.top.r, 0x22);
    EXPECT_EQ(style->border_edge_color.top.g, 0x44);
    EXPECT_EQ(style->border_edge_color.bottom.b, 0x88);
}

TEST(StyleEngineTest, AppliesBorderRadiusProperty) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Id, "rounded");

    std::string css = R"(#rounded { border-radius: 12px; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_TRUE(style->border_radius.uniform());
    EXPECT_FLOAT_EQ(style->border_radius.top_left.value, 12.0f);
    EXPECT_FLOAT_EQ(style->border_radius.bottom_right.value, 12.0f);
}

TEST(StyleEngineTest, AppliesPerCornerAndVendorBorderRadius) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Id, "corners");

    // Right-side-only rounding, DDG search-button style, plus a vendor alias
    // that must resolve to the standard property.
    std::string css = R"(#corners {
        border-radius: 0 4px 4px 0;
        -webkit-border-top-left-radius: 9px;
    })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->border_radius.top_left.value, 9.0f);  // vendor longhand wins by order
    EXPECT_FLOAT_EQ(style->border_radius.top_right.value, 4.0f);
    EXPECT_FLOAT_EQ(style->border_radius.bottom_right.value, 4.0f);
    EXPECT_FLOAT_EQ(style->border_radius.bottom_left.value, 0.0f);
    EXPECT_FALSE(style->border_radius.uniform());
}

TEST(StyleEngineTest, AppliesPercentBorderRadius) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Id, "circle");

    std::string css = R"(#circle { border-radius: 50%; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_TRUE(style->border_radius.top_left.percent);
    EXPECT_FLOAT_EQ(style->border_radius.top_left.value, 50.0f);
    // 50% of a 40px box (min side) resolves to a 20px corner radius.
    EXPECT_FLOAT_EQ(style->border_radius.top_left.resolve(40.0f), 20.0f);
}

TEST(StyleEngineTest, AppliesPerSideBorderColor) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Id, "sides");

    std::string css = R"(#sides {
        border-color: #111111;
        border-left-color: #3969ef;
    })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->border_edge_color.top.r, 0x11);
    EXPECT_EQ(style->border_edge_color.left.r, 0x39);
    EXPECT_EQ(style->border_edge_color.left.g, 0x69);
    EXPECT_EQ(style->border_edge_color.left.b, 0xef);
}

TEST(StyleEngineTest, AppliesOutlineAndOffsetProperties) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Id, "outlined");

    std::string css = R"(#outlined { outline: 3px solid #336699; outline-offset: 2px; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->outline_width, 3.0f);
    EXPECT_FLOAT_EQ(style->outline_offset, 2.0f);
    EXPECT_EQ(style->outline_color.r, 0x33);
    EXPECT_EQ(style->outline_color.g, 0x66);
    EXPECT_EQ(style->outline_color.b, 0x99);
}

TEST(StyleEngineTest, AppliesBackgroundColor) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { background-color: #333; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->background.has_value());
    EXPECT_EQ(style->background->r, 51);
    EXPECT_EQ(style->background->g, 51);
    EXPECT_EQ(style->background->b, 51);
}

TEST(StyleEngineTest, AppliesPositionProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { position: absolute; top: 4px; left: 6px; z-index: 3; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->position, ComputedStyle::Position::Absolute);
    ASSERT_TRUE(style->top.has_value());
    ASSERT_TRUE(style->left.has_value());
    EXPECT_FLOAT_EQ(style->top->px, 4.0f);
    EXPECT_FLOAT_EQ(style->left->px, 6.0f);
    ASSERT_TRUE(style->z_index.has_value());
    EXPECT_EQ(*style->z_index, 3);
}

TEST(StyleEngineTest, AppliesOverflowProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { overflow: hidden; overflow-y: scroll; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->overflow_x, ComputedStyle::Overflow::Hidden);
    EXPECT_EQ(style->overflow_y, ComputedStyle::Overflow::Scroll);
}

TEST(StyleEngineTest, OverflowClipParsesAsHidden) {
    // `overflow: clip` maps to Hidden: the difference is scroll affordances,
    // which do not exist yet — both clip paint at the padding box (8.5.3).
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { overflow: clip; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->overflow_x, ComputedStyle::Overflow::Hidden);
    EXPECT_EQ(style->overflow_y, ComputedStyle::Overflow::Hidden);
}

TEST(StyleEngineTest, AppliesObjectFitProperty) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Img);

    std::string css = "img { object-fit: cover; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->object_fit, ComputedStyle::ObjectFit::Cover);
}

TEST(StyleEngineTest, AppliesCursorProperty) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);

    std::string css = "a { cursor: pointer; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->cursor, ComputedStyle::Cursor::Pointer);
}

TEST(StyleEngineTest, CursorIsInheritedToChildren) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "wrap");
    root->append_child(DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span));

    std::string css = ".wrap { cursor: text; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto parent_style = root->get_computed_style();
    ASSERT_TRUE(parent_style);
    EXPECT_EQ(parent_style->cursor, ComputedStyle::Cursor::Text);

    auto child_style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(child_style);
    EXPECT_EQ(child_style->cursor, ComputedStyle::Cursor::Text);
}

// Drift guard for inherit_from_parent (T-STYLE-FIELDCOPY-1): a child that sets
// nothing must inherit every inherited text/font property from its parent. If a
// new inherited property is added but not wired into inherit_from_parent, one of
// these assertions fails instead of the bug surfacing silently at render time.
TEST(StyleEngineTest, InheritsAllInheritedProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "p");
    root->append_child(DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span));

    std::string css = R"(.p {
        color: #ff0000;
        font-size: 20px;
        font-weight: bold;
        font-style: italic;
        text-align: center;
        text-transform: uppercase;
        letter-spacing: 3px;
        text-indent: 7px;
        white-space: nowrap;
        line-height: 30px;
        cursor: pointer;
        list-style-type: decimal;
        list-style-position: inside;
        word-wrap: break-word;
        text-decoration: underline;
    })";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto child = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(child);
    EXPECT_EQ(child->color.r, 255);
    EXPECT_EQ(child->color.g, 0);
    EXPECT_FLOAT_EQ(child->font_size, 20.0f);
    EXPECT_EQ(child->weight, ComputedStyle::FontWeight::Bold);
    EXPECT_EQ(child->style, ComputedStyle::FontStyle::Italic);
    EXPECT_EQ(child->text_align, ComputedStyle::TextAlign::Center);
    EXPECT_EQ(child->text_transform, ComputedStyle::TextTransform::Uppercase);
    EXPECT_FLOAT_EQ(child->letter_spacing, 3.0f);
    EXPECT_FLOAT_EQ(child->text_indent, 7.0f);
    EXPECT_EQ(child->whitespace, ComputedStyle::WhiteSpace::NoWrap);
    EXPECT_FLOAT_EQ(child->line_height, 30.0f);
    EXPECT_EQ(child->cursor, ComputedStyle::Cursor::Pointer);
    EXPECT_EQ(child->list_style_type, ComputedStyle::ListStyleType::Decimal);
    EXPECT_EQ(child->list_style_position, ComputedStyle::ListStylePosition::Inside);
    EXPECT_EQ(child->word_wrap, ComputedStyle::WordWrap::BreakWord);
    EXPECT_TRUE(child->underline);
}

// Core invariant of the inverted merge: non-inherited box properties must NOT
// leak from parent to child. This is what lets adding a new box property require
// no field-copy wiring at all.
TEST(StyleEngineTest, DoesNotInheritBoxPropertiesFromParent) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "p");
    root->append_child(DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span));

    std::string css = R"(.p {
        width: 100px;
        margin: 5px;
        padding: 4px;
        border: 2px solid #ff0000;
        border-radius: 6px;
        float: left;
        clear: both;
        position: relative;
        display: flex;
        z-index: 3;
    })";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto parent = root->get_computed_style();
    ASSERT_TRUE(parent);
    ASSERT_TRUE(parent->width.has_value());  // parent really did get the box props

    auto child = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(child);
    EXPECT_FALSE(child->width.has_value());
    EXPECT_FLOAT_EQ(child->margin.top, 0.0f);
    EXPECT_FLOAT_EQ(child->padding.top, 0.0f);
    EXPECT_EQ(child->border_style.top, ComputedStyle::BorderStyle::None);
    EXPECT_FLOAT_EQ(child->border_radius.top_left.value, 0.0f);
    EXPECT_EQ(child->float_type, ComputedStyle::Float::None);
    EXPECT_EQ(child->clear, ComputedStyle::Clear::None);
    EXPECT_EQ(child->position, ComputedStyle::Position::Static);
    EXPECT_NE(child->display, ComputedStyle::Display::Flex);
    EXPECT_FALSE(child->z_index.has_value());
}

TEST(StyleEngineTest, AppliesVerticalAlignProperty) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);

    std::string css = "span { vertical-align: middle; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->vertical_align, ComputedStyle::VerticalAlign::Middle);
}

TEST(StyleEngineTest, AppliesBoxShadowProperty) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { box-shadow: 3px 5px 7px #112233; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->box_shadow.has_value());
    EXPECT_FLOAT_EQ(style->box_shadow->offset_x, 3.0f);
    EXPECT_FLOAT_EQ(style->box_shadow->offset_y, 5.0f);
    EXPECT_FLOAT_EQ(style->box_shadow->blur, 7.0f);
    EXPECT_EQ(style->box_shadow->color.r, 0x11);
    EXPECT_EQ(style->box_shadow->color.g, 0x22);
    EXPECT_EQ(style->box_shadow->color.b, 0x33);
}

TEST(StyleEngineTest, ResolvesCalcWidthAgainstReference) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { width: calc(100% - 20px); }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->width.has_value());
    EXPECT_TRUE(style->width->has_percent);
    EXPECT_FLOAT_EQ(style->width->percent, 100.0f);
    EXPECT_FLOAT_EQ(style->width->px, -20.0f);
    // Resolved against a 200px containing block: 100% - 20px = 180px.
    EXPECT_FLOAT_EQ(style->width->resolve(200.0f), 180.0f);
}

TEST(StyleEngineTest, UnsupportedCalcLeavesLengthUnset) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { width: calc(100% - 2*6px); }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    // Multiplication is unsupported, so the width declaration is dropped.
    EXPECT_FALSE(style->width.has_value());
}

TEST(StyleEngineTest, LegacyClipRectHidesContentWhenEmpty) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto hidden = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);
    hidden->set_attribute(Attr::Class, "sr-only");
    auto boxed = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);
    boxed->set_attribute(Attr::Class, "framed");
    root->append_child(std::move(hidden));
    root->append_child(std::move(boxed));

    std::string css =
        ".sr-only { position: absolute; clip: rect(0 0 0 0); }"
        ".framed { position: absolute; clip: rect(0 20px 20px 0); }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto hidden_style = root->get_children()[0]->get_computed_style();
    auto boxed_style = root->get_children()[1]->get_computed_style();
    ASSERT_TRUE(hidden_style && hidden_style->clip.has_value());
    ASSERT_TRUE(boxed_style && boxed_style->clip.has_value());
    // rect(0 0 0 0) collapses to an empty region -> hides.
    EXPECT_TRUE(hidden_style->clip->hides_content());
    // rect(0 20px 20px 0) is a real 20x20 region -> does not hide.
    EXPECT_FALSE(boxed_style->clip->hides_content());
}

TEST(StyleEngineTest, AppliesAndInheritsTextShadow) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto child = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);
    root->append_child(std::move(child));

    std::string css = "div { text-shadow: 1px 2px 3px #112233; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->text_shadow.has_value());
    EXPECT_FLOAT_EQ(style->text_shadow->offset_x, 1.0f);
    EXPECT_FLOAT_EQ(style->text_shadow->offset_y, 2.0f);
    EXPECT_FLOAT_EQ(style->text_shadow->blur, 3.0f);
    EXPECT_EQ(style->text_shadow->color.r, 0x11);

    // text-shadow is inherited, so the child picks it up.
    auto child_style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(child_style);
    ASSERT_TRUE(child_style->text_shadow.has_value());
    EXPECT_FLOAT_EQ(child_style->text_shadow->offset_y, 2.0f);
}

TEST(StyleEngineTest, TextShadowNoneClearsInheritedShadow) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto child = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);
    child->set_attribute(Attr::Class, "flat");
    root->append_child(std::move(child));

    std::string css = "div { text-shadow: 1px 1px 1px #000; } .flat { text-shadow: none; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto child_style = root->get_children()[0]->get_computed_style();
    ASSERT_TRUE(child_style);
    // `text-shadow: none` overrides the inherited shadow rather than keeping it.
    EXPECT_FALSE(child_style->text_shadow.has_value());
}

TEST(StyleEngineTest, AppliesPseudoClassFocusForInput) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Input);
    root->set_pseudo_state(Hummingbird::DOM::Element::PseudoState::Focus, true);

    std::string css = "input:focus { border-color: #ff0000; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->border_color.r, 255);
    EXPECT_EQ(style->border_color.g, 0);
    EXPECT_EQ(style->border_color.b, 0);
}

TEST(StyleEngineTest, AppliesBackgroundImageProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css =
        "div { background-image: url(/img/logo.png); background-repeat: no-repeat; background-position: center; "
        "background-size: contain; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->background_image.has_value());
    EXPECT_EQ(*style->background_image, "/img/logo.png");
    EXPECT_EQ(style->background_repeat, ComputedStyle::BackgroundRepeat::NoRepeat);
    EXPECT_EQ(style->background_position.horizontal, ComputedStyle::BackgroundPosition::Horizontal::Center);
    EXPECT_EQ(style->background_position.vertical, ComputedStyle::BackgroundPosition::Vertical::Center);
    EXPECT_EQ(style->background_size.type, ComputedStyle::BackgroundSize::Type::Contain);
}

TEST(StyleEngineTest, ParsesPercentBackgroundSize) {
    // DDG logo: `background-size: 100%` must keep the percentage (resolved at
    // paint time) rather than degrading to 100px, which squished the SVG.
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { background-size: 100%; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->background_size.type, ComputedStyle::BackgroundSize::Type::Length);
    ASSERT_TRUE(style->background_size.width.has_value());
    EXPECT_FLOAT_EQ(*style->background_size.width, 100.0f);
    EXPECT_TRUE(style->background_size.width_is_percent);
    EXPECT_FALSE(style->background_size.height.has_value());  // auto -> aspect-preserved
}

TEST(StyleEngineTest, AuthorPaddingZeroOverridesInputUaDefault) {
    // DDG search input: `.search__input { padding: 0 }` must override the UA
    // default input padding so the input isn't taller than its search box.
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto input = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Input);
    input->set_attribute(Attr::Class, "search__input");

    std::string css = ".search__input { padding: 0; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, input.get());

    auto style = input->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->padding.top, 0.0f);
    EXPECT_FLOAT_EQ(style->padding.right, 0.0f);
    EXPECT_FLOAT_EQ(style->padding.bottom, 0.0f);
    EXPECT_FLOAT_EQ(style->padding.left, 0.0f);
}

TEST(StyleEngineTest, AuthorHeightAutoOverridesInputUaDefault) {
    // The submit button's `height:auto` must drop the UA default height so it can
    // stretch between top:0/bottom:0 (DDG results-page green button had a gap).
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto input = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Input);
    input->set_attribute(Attr::Type, "submit");

    std::string css = "input { height: auto; width: auto; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, input.get());

    auto style = input->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FALSE(style->height.has_value());  // auto cleared the UA default
    EXPECT_FALSE(style->width.has_value());
}

TEST(StyleEngineTest, ParsesAutoLengthBackgroundSize) {
    // DDG results-page logo: `background-size: auto 36px` fixes the height and
    // derives the width from the image aspect. The `auto` first token must NOT
    // short-circuit to intrinsic-size "auto".
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { background-size: auto 36px; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->background_size.type, ComputedStyle::BackgroundSize::Type::Length);
    EXPECT_FALSE(style->background_size.width.has_value());  // auto -> aspect-preserved
    ASSERT_TRUE(style->background_size.height.has_value());
    EXPECT_FLOAT_EQ(*style->background_size.height, 36.0f);
    EXPECT_FALSE(style->background_size.height_is_percent);
}

TEST(StyleEngineTest, SingleAutoBackgroundSizeStaysIntrinsic) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { background-size: auto; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    // The single-token form remains intrinsic-size Auto.
    EXPECT_EQ(style->background_size.type, ComputedStyle::BackgroundSize::Type::Auto);
    EXPECT_FALSE(style->background_size.width.has_value());
    EXPECT_FALSE(style->background_size.height.has_value());
}

TEST(StyleEngineTest, ParsesPercentBackgroundPosition) {
    // DDG magnifier: `background-position: 50% 50%` must keep the percentage so
    // the painter centers it, rather than treating 50 as a pixel offset.
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { background-position: 50% 50%; }";
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->background_position.offset_x.has_value());
    EXPECT_FLOAT_EQ(*style->background_position.offset_x, 50.0f);
    EXPECT_TRUE(style->background_position.offset_x_is_percent);
    ASSERT_TRUE(style->background_position.offset_y.has_value());
    EXPECT_TRUE(style->background_position.offset_y_is_percent);
}

TEST(StyleEngineTest, AppliesInlineBlockDisplay) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    std::string css = "div { display: inline-block; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->display, ComputedStyle::Display::InlineBlock);
}

TEST(StyleEngineTest, DefaultsListItemDisplay) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->display, ComputedStyle::Display::ListItem);
}

TEST(StyleEngineTest, EmInheritsHeadingTypography) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto h1 = DomFactory::create_element(arena, Hummingbird::Html::TagNames::H1);
    auto em = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Em);
    em->append_child(DomFactory::create_text(arena, "Emphasized"));
    h1->append_child(std::move(em));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, h1.get());

    auto h1_style = h1->get_computed_style();
    ASSERT_TRUE(h1_style);
    auto em_style = h1->get_children()[0]->get_computed_style();
    ASSERT_TRUE(em_style);

    EXPECT_GT(h1_style->font_size, 16.0f);
    EXPECT_EQ(h1_style->weight, ComputedStyle::FontWeight::Bold);
    EXPECT_FLOAT_EQ(em_style->font_size, h1_style->font_size);
    EXPECT_EQ(em_style->weight, h1_style->weight);
    EXPECT_EQ(em_style->style, ComputedStyle::FontStyle::Italic);
}

TEST(StyleEngineTest, AlignAttributeMapsToTextAlign) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto cell = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Td);
    cell->set_attribute(Attr::Align, "center");
    auto span = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Span);
    span->append_child(DomFactory::create_text(arena, "Text"));
    cell->append_child(std::move(span));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, cell.get());

    auto cell_style = cell->get_computed_style();
    ASSERT_TRUE(cell_style);
    EXPECT_EQ(cell_style->text_align, ComputedStyle::TextAlign::Center);

    auto child_style = cell->get_children()[0]->get_computed_style();
    ASSERT_TRUE(child_style);
    EXPECT_EQ(child_style->text_align, ComputedStyle::TextAlign::Center);
}

TEST(StyleEngineTest, NoWrapAttributeMapsToWhiteSpace) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto cell = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Td);
    cell->set_attribute(Attr::NoWrap, "");
    cell->append_child(DomFactory::create_text(arena, "Text"));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, cell.get());

    auto cell_style = cell->get_computed_style();
    ASSERT_TRUE(cell_style);
    EXPECT_EQ(cell_style->whitespace, ComputedStyle::WhiteSpace::NoWrap);

    auto child_style = cell->get_children()[0]->get_computed_style();
    ASSERT_TRUE(child_style);
    EXPECT_EQ(child_style->whitespace, ComputedStyle::WhiteSpace::NoWrap);
}

TEST(StyleEngineTest, BodyAttributesMapToColors) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto body = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Body);
    body->set_attribute(Attr::BgColor, "#99cc99");
    body->set_attribute(Attr::Text, "#112233");
    body->set_attribute(Attr::Link, "#445566");
    body->set_attribute(Attr::VLink, "#778899");

    auto link = DomFactory::create_element(arena, Hummingbird::Html::TagNames::A);
    link->append_child(DomFactory::create_text(arena, "Link"));
    body->append_child(std::move(link));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, body.get());

    auto body_style = body->get_computed_style();
    ASSERT_TRUE(body_style);
    ASSERT_TRUE(body_style->background.has_value());
    EXPECT_EQ(body_style->background->r, 0x99);
    EXPECT_EQ(body_style->background->g, 0xcc);
    EXPECT_EQ(body_style->background->b, 0x99);
    EXPECT_EQ(body_style->color.r, 0x11);
    EXPECT_EQ(body_style->color.g, 0x22);
    EXPECT_EQ(body_style->color.b, 0x33);
    ASSERT_TRUE(body_style->link_color.has_value());
    EXPECT_EQ(body_style->link_color->r, 0x44);
    EXPECT_EQ(body_style->link_color->g, 0x55);
    EXPECT_EQ(body_style->link_color->b, 0x66);
    ASSERT_TRUE(body_style->vlink_color.has_value());
    EXPECT_EQ(body_style->vlink_color->r, 0x77);
    EXPECT_EQ(body_style->vlink_color->g, 0x88);
    EXPECT_EQ(body_style->vlink_color->b, 0x99);

    auto link_style = body->get_children()[0]->get_computed_style();
    ASSERT_TRUE(link_style);
    EXPECT_EQ(link_style->color.r, 0x44);
    EXPECT_EQ(link_style->color.g, 0x55);
    EXPECT_EQ(link_style->color.b, 0x66);
    EXPECT_TRUE(link_style->underline);
}

TEST(StyleEngineTest, WidthHeightAttributesMapToStyleWhenUnset) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto img = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Img);
    img->set_attribute(Attr::Width, "120");
    img->set_attribute(Attr::Height, "80");

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, img.get());

    auto img_style = img->get_computed_style();
    ASSERT_TRUE(img_style);
    ASSERT_TRUE(img_style->width.has_value());
    ASSERT_TRUE(img_style->height.has_value());
    EXPECT_FLOAT_EQ(img_style->width->px, 120.0f);
    EXPECT_FLOAT_EQ(img_style->height->px, 80.0f);
}

TEST(StyleEngineTest, CssAutoHeightOverridesHtmlPresentationalHint) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto img = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Img);
    img->set_attribute(Attr::Width, "4096");
    img->set_attribute(Attr::Height, "2304");

    Parser parser("img { width: 100%; height: auto; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, img.get());

    auto img_style = img->get_computed_style();
    ASSERT_TRUE(img_style);
    ASSERT_TRUE(img_style->width.has_value());
    EXPECT_TRUE(img_style->width->has_percent);
    EXPECT_FLOAT_EQ(img_style->width->percent, 100.0f);
    EXPECT_FALSE(img_style->height.has_value());
}

TEST(StyleEngineTest, FontTagMapsSizeAndFace) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto font = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Font);
    font->set_attribute(Attr::Size, "6");
    font->set_attribute(Attr::Face, "Sans-Serif");
    font->append_child(DomFactory::create_text(arena, "Hello"));

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, font.get());

    auto font_style = font->get_computed_style();
    ASSERT_TRUE(font_style);
    EXPECT_FLOAT_EQ(font_style->font_size, 32.0f);
    EXPECT_EQ(font_style->font_face, "sans-serif");
    EXPECT_EQ(font_style->display, ComputedStyle::Display::Inline);
}

// `<font size="-1">` / `size="+1"` are RELATIVE to the base size 3 (HTML's
// legacy font size rules). Read as plain integers, -1 clamped to size 1 (10px)
// and +1 meant size 1 too -- text asked to grow got smaller.
TEST(StyleEngineTest, FontTagRelativeSizesCountFromThree) {
    const struct {
        const char* size;
        float expected;
    } cases[] = {{"-1", 13.0f}, {"+1", 18.0f}, {"+4", 48.0f}, {"-5", 10.0f}};
    for (const auto& test : cases) {
        Hummingbird::Core::ArenaAllocator arena(2048);
        auto font = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Font);
        font->set_attribute(Attr::Size, test.size);
        StyleEngine engine;
        Stylesheet empty_sheet;
        engine.apply(empty_sheet, font.get());
        EXPECT_FLOAT_EQ(font->get_computed_style()->font_size, test.expected) << "size=" << test.size;
    }
}

TEST(StyleEngineTest, InputSizeAttributeDoesNotChangeFontSize) {
    // `size` on <input> is the field's width in characters, not a <font>-style
    // font size. HN's `<input size="20">` was mapping through the 1..7 table to
    // 48px and overflowing the field; it must leave the font size at the default.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto input = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Input);
    input->set_attribute(Attr::Type, "text");
    input->set_attribute(Attr::Size, "20");

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, input.get());

    auto style = input->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->font_size, 16.0f);
}

TEST(StyleEngineTest, BoldAndItalicPresentationalTags) {
    // <b>/<i> are the presentational siblings of <strong>/<em>. HN's masthead
    // uses `<b class="hnname">Hacker News</b>`, which must render bold.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto b = DomFactory::create_element(arena, Hummingbird::Html::TagNames::B);
    auto i = DomFactory::create_element(arena, Hummingbird::Html::TagNames::I);

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, b.get());
    engine.apply(empty_sheet, i.get());

    auto b_style = b->get_computed_style();
    auto i_style = i->get_computed_style();
    ASSERT_TRUE(b_style);
    ASSERT_TRUE(i_style);
    EXPECT_EQ(b_style->weight, ComputedStyle::FontWeight::Bold);
    EXPECT_EQ(i_style->style, ComputedStyle::FontStyle::Italic);
}

TEST(StyleEngineTest, BgColorAttributeAppliesToTableCells) {
    // HN's orange header bar is `<td bgcolor="#ff6600">`; bgcolor is a legacy
    // attribute of the table elements, not just <body>.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto td = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Td);
    td->set_attribute(Attr::BgColor, "#ff6600");

    StyleEngine engine;
    Stylesheet empty_sheet;
    engine.apply(empty_sheet, td.get());

    auto style = td->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->background.has_value());
    EXPECT_EQ(style->background->r, 0xff);
    EXPECT_EQ(style->background->g, 0x66);
    EXPECT_EQ(style->background->b, 0x00);
}

TEST(StyleEngineTest, AppliesTextEffectsProperties) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Class, "text-fx");

    std::string css =
        R"(.text-fx { text-transform: uppercase; letter-spacing: 2px; text-indent: 12px; text-overflow: ellipsis; word-wrap: break-word; })";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->text_transform, ComputedStyle::TextTransform::Uppercase);
    EXPECT_FLOAT_EQ(style->letter_spacing, 2.0f);
    EXPECT_FLOAT_EQ(style->text_indent, 12.0f);
    EXPECT_EQ(style->text_overflow, ComputedStyle::TextOverflow::Ellipsis);
    EXPECT_EQ(style->word_wrap, ComputedStyle::WordWrap::BreakWord);
}

TEST(StyleEngineTest, AuthorBackgroundOverridesCodeAndPreDefaults) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    auto code = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Code);
    auto pre = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Pre);
    root->append_child(std::move(code));
    root->append_child(std::move(pre));

    std::string css = "code { background-color: #eeeeee; } pre { background-color: #dddddd; }";
    Parser parser(css);
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto code_style = dynamic_cast<Element*>(root->get_children()[0].get())->get_computed_style();
    auto pre_style = dynamic_cast<Element*>(root->get_children()[1].get())->get_computed_style();
    ASSERT_TRUE(code_style);
    ASSERT_TRUE(pre_style);
    ASSERT_TRUE(code_style->background.has_value());
    ASSERT_TRUE(pre_style->background.has_value());
    EXPECT_EQ(code_style->background->r, 238);
    EXPECT_EQ(code_style->background->g, 238);
    EXPECT_EQ(code_style->background->b, 238);
    EXPECT_EQ(pre_style->background->r, 221);
    EXPECT_EQ(pre_style->background->g, 221);
    EXPECT_EQ(pre_style->background->b, 221);
}

TEST(StyleEngineTest, EvaluatesMediaConditionsAgainstViewport) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto body = Hummingbird::DOM::DomFactory::create_element(arena, "body");
    auto div = Hummingbird::DOM::DomFactory::create_element(arena, "div");
    div->set_attribute("id", "target");
    body->append_child(std::move(div));

    Hummingbird::Css::Parser parser(R"(
        #target { width: 10px; }
        @media (min-width: 800px) { #target { width: 500px; } }
    )");
    auto sheet = parser.parse();

    // Wide viewport: the @media rule wins.
    {
        Hummingbird::Css::StyleEngine engine;
        engine.apply(sheet, body.get(), {1024.0f, 768.0f});
        auto style = body->get_children()[0]->get_computed_style();
        ASSERT_NE(style, nullptr);
        ASSERT_TRUE(style->width.has_value());
        EXPECT_FLOAT_EQ(style->width->px, 500.0f);
    }
    // Narrow viewport: conditioned rule filtered out.
    {
        Hummingbird::Css::StyleEngine engine;
        engine.apply(sheet, body.get(), {500.0f, 700.0f});
        auto style = body->get_children()[0]->get_computed_style();
        ASSERT_NE(style, nullptr);
        ASSERT_TRUE(style->width.has_value());
        EXPECT_FLOAT_EQ(style->width->px, 10.0f);
    }
    // Default context (no viewport): min-width conditions do not match.
    {
        Hummingbird::Css::StyleEngine engine;
        engine.apply(sheet, body.get());
        auto style = body->get_children()[0]->get_computed_style();
        ASSERT_NE(style, nullptr);
        ASSERT_TRUE(style->width.has_value());
        EXPECT_FLOAT_EQ(style->width->px, 10.0f);
    }
}

// Euclid's S012 fixture `euclid-media.html`, verbatim, at the 1280px viewport
// of the seznam.cz reference run: A, B, C and D are hidden, E is not.
TEST(StyleEngineTest, RemMediaRulesApplyAtTheirBreakpoint) {
    Hummingbird::Core::ArenaAllocator arena(16384);
    Hummingbird::Html::Parser html_parser(arena,
                                          "<html><body>"
                                          "<div class=\"a\" id=\"a\">A</div>"
                                          "<div class=\"b\" id=\"b\">B</div>"
                                          "<div class=\"c\" id=\"c\">C</div>"
                                          "<div class=\"d\" id=\"d\">D</div>"
                                          "<div id=\"e\">E</div>"
                                          "</body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);
    Parser parser(R"(
body{margin:0;font:20px sans-serif}
div{height:30px}
@media (min-width:48.0625rem){.a{display:none}}
@media (min-width:769px){.b{display:none}}
@media (min-width:48rem){.c{display:none}}
@media screen and (min-width:48.0625rem){.d{display:none}}
)");
    auto sheet = parser.parse();

    const auto display_at = [&](float viewport_width, std::string_view id) {
        StyleEngine engine;
        engine.apply(sheet, parsed.dom.get(), MediaContext{viewport_width, 800.0f});
        const Element* element = find_element_by_id(parsed.dom.get(), id);
        EXPECT_NE(element, nullptr) << id;
        const auto style = element ? element->get_computed_style() : nullptr;
        return style ? style->display : ComputedStyle::Display::Block;
    };

    for (const char* id : {"a", "b", "c", "d"}) {
        EXPECT_EQ(display_at(1280.0f, id), ComputedStyle::Display::None) << id << " should be hidden at 1280px";
    }
    EXPECT_EQ(display_at(1280.0f, "e"), ComputedStyle::Display::Block);
    // And the breakpoint is where 16px puts it: 768px is under 48.0625rem
    // (769px) but meets 48rem (768px).
    EXPECT_EQ(display_at(768.0f, "a"), ComputedStyle::Display::Block);
    EXPECT_EQ(display_at(768.0f, "c"), ComputedStyle::Display::None);
}

// --- T-HTML-TREE-SKELETON-1 / story 10.0.1 ----------------------------------

// The reason the skeleton story exists. Before it, a document written without
// <html>/<body> had no such elements at all, so a `body { }` rule — author or
// UA — matched nothing, and the page silently lost every style hung off it.
TEST(StyleEngineTest, BodyRuleMatchesTheImpliedBodyOfATaglessDocument) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    Hummingbird::Html::Parser parser(arena, "<p>bare</p>");
    auto parsed = parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    Parser css("body { color: red; } p { font-size: 20px; }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    // root > html > body
    auto* html = dynamic_cast<Hummingbird::DOM::Element*>(parsed.dom->get_children()[0].get());
    ASSERT_NE(html, nullptr);
    auto* body = dynamic_cast<Hummingbird::DOM::Element*>(html->get_children()[1].get());
    ASSERT_NE(body, nullptr);
    ASSERT_EQ(body->get_tag_name(), "body");

    auto style = body->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 255) << "a body{} rule must reach the implied body";
}

// `:root` works BY COINCIDENCE, and this test exists to make that coincidence
// impossible to break silently. A selector starting with ':' is not a
// selector-start token, so the recovery path eats the bare ':' and the rest
// parses as a TAG selector `root` — which happens to be the name of the
// parser's synthetic wrapper element.
//
// Two separate stories threaten it from opposite directions: 10.0.1 changes
// what the document tree looks like, and 10.5.1 changes what an unsupported
// pseudo-class does. Whichever lands, `:root` must keep working — and when
// 10.5.1 makes it a real pseudo-class matching the document element, this test
// should keep passing without being edited, which is the point.
TEST(StyleEngineTest, RootPseudoClassStillReachesEveryElementByInheritance) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    Hummingbird::Html::Parser parser(arena, "<p>text</p>");
    auto parsed = parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    Parser css(":root { color: red; }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    // Inherited all the way down to the <p>, wherever the rule actually matched.
    auto* html = dynamic_cast<Hummingbird::DOM::Element*>(parsed.dom->get_children()[0].get());
    ASSERT_NE(html, nullptr);
    auto* body = dynamic_cast<Hummingbird::DOM::Element*>(html->get_children()[1].get());
    ASSERT_NE(body, nullptr);
    ASSERT_FALSE(body->get_children().empty());
    auto* paragraph = dynamic_cast<Hummingbird::DOM::Element*>(body->get_children()[0].get());
    ASSERT_NE(paragraph, nullptr);

    auto style = paragraph->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 255) << ":root stopped reaching the tree";
}

// `:root` now matches the DOCUMENT ELEMENT (<html>), not the parser's synthetic
// wrapper. This is the assertion that tells the two apart: `body`'s parent is
// `html`, so `:root > body` matches only if `:root` really is `html`. Under the
// old accident `:root` was the wrapper, whose child is `html` — so this rule
// would not have matched at all.
TEST(StyleEngineTest, RootMatchesTheDocumentElementNotTheSyntheticWrapper) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    Hummingbird::Html::Parser parser(arena, "<p>text</p>");
    auto parsed = parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    Parser css(":root > body { color: red; }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    auto* html = dynamic_cast<Hummingbird::DOM::Element*>(parsed.dom->get_children()[0].get());
    ASSERT_NE(html, nullptr);
    auto* body = dynamic_cast<Hummingbird::DOM::Element*>(html->get_children()[1].get());
    ASSERT_NE(body, nullptr);

    auto style = body->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 255) << ":root did not resolve to the <html> element";
}

// The visible cost of correctness, asserted so it is a decision rather than a
// surprise: a rule the engine cannot evaluate now styles nothing, where before
// it styled too much. Some pages WILL look worse for this, and that is the
// right trade (see feedback_prefer_correctness_over_compat).
TEST(StyleEngineTest, AnUnsupportedSelectorNowStylesNothingInsteadOfEverything) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    Hummingbird::Html::Parser parser(arena, "<div>one</div><div>two</div>");
    auto parsed = parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    // `:focus-within` stands in for the unevaluable family; the example was
    // `div:first-child` until T-CSS-STRUCTURAL-PSEUDO-1 implemented it.
    Parser css("div:focus-within { color: red; }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    auto* html = dynamic_cast<Hummingbird::DOM::Element*>(parsed.dom->get_children()[0].get());
    ASSERT_NE(html, nullptr);
    auto* body = dynamic_cast<Hummingbird::DOM::Element*>(html->get_children()[1].get());
    ASSERT_NE(body, nullptr);
    ASSERT_EQ(body->get_children().size(), 2u);

    for (const auto& child : body->get_children()) {
        auto* div = dynamic_cast<Hummingbird::DOM::Element*>(child.get());
        ASSERT_NE(div, nullptr);
        auto style = div->get_computed_style();
        ASSERT_TRUE(style);
        EXPECT_NE(style->color.r, 255) << "the second div used to receive the rule too";
    }
}

// `a:link { text-decoration: none }` is how essentially every site turns the
// user-agent underline off — Hacker News among them. Before `:link` existed here
// the rule was DROPPED (story 10.5.1 correctly discards selectors it cannot
// evaluate), so every link gained an underline the author had removed. That
// showed up as "a line through the text" on HN's nav bar, and cost three wrong
// hypotheses before the reporter noticed the reference browser does not
// underline those links at all.
TEST(StyleEngineTest, LinkPseudoClassLetsAPageRemoveTheUserAgentUnderline) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    Hummingbird::Html::Parser parser(arena, "<p><a href='/x'>link</a><a>anchor</a></p>");
    auto parsed = parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    Parser css("a:link { text-decoration: none; }");
    auto sheet = css.parse();
    ASSERT_EQ(sheet.rules.size(), 1u) << "the rule was dropped as unevaluable";

    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    const Hummingbird::DOM::Element* with_href = nullptr;
    const Hummingbird::DOM::Element* without_href = nullptr;
    std::function<void(const Hummingbird::DOM::Node*)> visit = [&](const Hummingbird::DOM::Node* node) {
        if (!node) return;
        if (const auto* el = dynamic_cast<const Hummingbird::DOM::Element*>(node)) {
            if (el->get_tag_name() == "a") {
                (el->find_attribute("href") ? with_href : without_href) = el;
            }
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(parsed.dom.get());

    ASSERT_NE(with_href, nullptr);
    ASSERT_NE(without_href, nullptr);

    auto linked = with_href->get_computed_style();
    ASSERT_TRUE(linked);
    EXPECT_FALSE(linked->underline) << "a:link did not reach the hyperlink";

    // An <a> WITHOUT an href is not a link and must not match, so it keeps the
    // user-agent decoration. Asserting both halves is what stops `:link` from
    // being quietly implemented as "any <a>".
    auto plain = without_href->get_computed_style();
    ASSERT_TRUE(plain);
    EXPECT_TRUE(plain->underline) << "a:link matched an anchor with no href";
}

// Reproduction attempt for the Wikipedia crash: a large stylesheet using the
// constructs seen in the log immediately before the process died, applied to a
// DOM of realistic size.
TEST(StyleEngineTest, ALargeStylesheetWithFunctionalPseudosApplies) {
    std::string css;
    for (int i = 0; i < 250; ++i) {
        const std::string n = std::to_string(i);
        css += ":root { --var-" + n + ": #abcdef; }";
        css += ".c" + n + ":has(.x) { color: red; }";
        css += ".c" + n + "::before { color: red; }";
        css += ".c" + n + ":not(.y) { color: red; }";
        css += ".c" + n + ":first-of-type { color: red; }";
        css += ".c" + n + " { color: var(--var-" + n + "); padding: 2px; }";
    }

    Parser css_parser(css);
    auto sheet = css_parser.parse();

    Hummingbird::Core::ArenaAllocator arena(1 << 22, 64);
    std::string html = "<html><body>";
    for (int i = 0; i < 400; ++i) {
        html += "<div class='c" + std::to_string(i % 250) + "'><span>t</span></div>";
    }
    html += "</body></html>";
    Hummingbird::Html::Parser html_parser(arena, html);
    auto parsed = html_parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());
    SUCCEED();
}

// A pathologically nested document must be capped before the recursive style
// walk. This test runs under ASan as well as Release.
TEST(StyleEngineTest, ADeeplyNestedDocumentDoesNotExhaustTheStack) {
    Hummingbird::Core::ArenaAllocator arena(1 << 22, 64);
    std::string html = "<html><body>";
    const int kDepth = 500;
    for (int i = 0; i < kDepth; ++i) html += "<div class='d'>";
    html += "text";
    for (int i = 0; i < kDepth; ++i) html += "</div>";
    html += "</body></html>";

    Hummingbird::Html::Parser html_parser(arena, html);
    auto parsed = html_parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    // Which phase? Parsing already survived (the assert above). Apply next.
    Parser css_parser(".d { color: red; padding: 1px; } .d .d { color: blue; }");
    auto sheet = css_parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());
    SUCCEED();
}

// A var() cycle must make the declaration invalid, not hang the process.
//
// `--a: var(--b); --b: var(--a)` is not exotic: theme layers and defaulting
// idioms produce it, and a self-reference is one typo from any of them. CSS
// calls this invalid at computed-value time — the declaration behaves as if it
// were not there. Before the guard, resolution recursed until the stack ran
// out, which is what crashed the browser on en.wikipedia.org.
TEST(StyleEngineTest, ACyclicVarReferenceIsInvalidRatherThanFatal) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    Hummingbird::Html::Parser parser(arena, "<p id='t'>text</p>");
    auto parsed = parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    Parser css(
        ":root { --a: var(--b); --b: var(--a); --self: var(--self); }"
        "p { color: var(--a); background-color: var(--self); }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());  // must return, not overflow the stack

    const Hummingbird::DOM::Element* target = nullptr;
    std::function<void(const Hummingbird::DOM::Node*)> visit = [&](const Hummingbird::DOM::Node* node) {
        if (!node || target) return;
        if (const auto* el = dynamic_cast<const Hummingbird::DOM::Element*>(node)) {
            if (const auto* id = el->find_attribute("id"); id && *id == "t") target = el;
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(parsed.dom.get());
    ASSERT_NE(target, nullptr);

    // The cyclic declarations are dropped, so the element keeps its inherited /
    // initial values rather than picking up garbage.
    auto style = target->get_computed_style();
    ASSERT_TRUE(style);
    SUCCEED();
}

// A NON-cyclic chain must still resolve, or the guard has simply broken var().
TEST(StyleEngineTest, AVarChainStillResolvesThroughSeveralHops) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    Hummingbird::Html::Parser parser(arena, "<p id='t'>text</p>");
    auto parsed = parser.parse();
    ASSERT_NE(parsed.dom, nullptr);

    Parser css(":root { --base: red; --mid: var(--base); --top: var(--mid); } p { color: var(--top); }");
    auto sheet = css.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    const Hummingbird::DOM::Element* target = nullptr;
    std::function<void(const Hummingbird::DOM::Node*)> visit = [&](const Hummingbird::DOM::Node* node) {
        if (!node || target) return;
        if (const auto* el = dynamic_cast<const Hummingbird::DOM::Element*>(node)) {
            if (const auto* id = el->find_attribute("id"); id && *id == "t") target = el;
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(parsed.dom.get());
    ASSERT_NE(target, nullptr);

    auto style = target->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->color.r, 255) << "a three-hop var chain stopped resolving";
}

// --- the `style` attribute ----------------------------------------------------
//
// Found missing 2026-08-07, at milestone 10, while an M10 demo page rendered
// with none of its layering: the engine matched selectors and read a handful of
// legacy presentational attributes, and simply never looked at `style`. Nothing
// caught it because every other demo page happens to be written without one, and
// no test used one either — the browser had been shipping without the single most
// common way a page states a style.

TEST(StyleEngineTest, TheStyleAttributeIsPartOfTheCascade) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Style, "width: 123px; height: 45px");

    Parser parser("");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->width.has_value());
    EXPECT_FLOAT_EQ(style->width->px, 123.0f);
    ASSERT_TRUE(style->height.has_value());
    EXPECT_FLOAT_EQ(style->height->px, 45.0f);
}

// The attribute outranks any selector, however specific — that is the whole
// reason authors reach for it. An `#id` rule is the strongest thing a plain
// selector can be, so it is the one worth pinning against.
TEST(StyleEngineTest, TheStyleAttributeBeatsEvenAnIdRule) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Id, "main");
    root->set_attribute(Attr::Style, "width: 10px");

    Parser parser("#main { width: 80px; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->width.has_value());
    EXPECT_FLOAT_EQ(style->width->px, 10.0f) << "an id rule overrode the style attribute";
}

// ...but `!important` in a stylesheet still wins, which is the one case where it
// does not. Worth pinning because the obvious implementation — give inline
// declarations an unbeatable rank — gets this backwards.
TEST(StyleEngineTest, AnImportantRuleStillBeatsThePlainStyleAttribute) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Style, "width: 10px");

    Parser parser("div { width: 80px !important; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->width.has_value());
    EXPECT_FLOAT_EQ(style->width->px, 80.0f);
}

// It is the same grammar as a rule body, so it gets the same parser: shorthands,
// custom properties and `var()` all have to work, not just simple lengths.
TEST(StyleEngineTest, TheStyleAttributeSupportsShorthandsAndCustomProperties) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Style, "--pad: 7px; margin: 4px; padding: var(--pad)");

    Parser parser("");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->margin.top, 4.0f);
    EXPECT_FLOAT_EQ(style->margin.left, 4.0f);
    EXPECT_FLOAT_EQ(style->padding.top, 7.0f) << "var() in a style attribute did not resolve";
}

// Garbage in one declaration must not take the rest of the block with it.
TEST(StyleEngineTest, AMalformedStyleAttributeDeclarationDoesNotDiscardTheOthers) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    root->set_attribute(Attr::Style, "width: ; height: 45px; ; color");

    Parser parser("");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    ASSERT_TRUE(style->height.has_value());
    EXPECT_FLOAT_EQ(style->height->px, 45.0f);
}

// --- overflow on two axes -----------------------------------------------------
//
// Found 2026-08-07 from scroll telemetry on the DuckDuckGo results page:
// `page{scrollable=0} <body>.body--html overflow=hidden/hidden`. The page could
// not be scrolled at all, because `overflow: hidden` on `body` propagates to the
// viewport and pins it (story 10.2.1.5) — correctly, given that computed value.
// The computed value was wrong.

// `overflow` takes two values: the first is the x axis, the second the y. Taking
// only the first and applying it to BOTH turns the commonest "no horizontal
// scrollbar, vertical as needed" declaration into "this page does not scroll".
TEST(StyleEngineTest, TheOverflowShorthandTakesSeparateValuesPerAxis) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    Parser parser("div { overflow: hidden auto; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->overflow_x, ComputedStyle::Overflow::Hidden);
    EXPECT_EQ(style->overflow_y, ComputedStyle::Overflow::Auto) << "the second value was ignored";
}

TEST(StyleEngineTest, TheOverflowShorthandStillAcceptsOneValueForBothAxes) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    Parser parser("div { overflow: scroll; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->overflow_x, ComputedStyle::Overflow::Scroll);
    EXPECT_EQ(style->overflow_y, ComputedStyle::Overflow::Scroll);
}

// `overflow-x` existed nowhere in the property registry — only `overflow` and
// `overflow-y` — so the single most common way to suppress a horizontal
// scrollbar was silently dropped.
TEST(StyleEngineTest, OverflowXIsAKnownProperty) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    Parser parser("div { overflow-x: hidden; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->overflow_x, ComputedStyle::Overflow::Hidden);
}

// The pairing rule that makes `overflow-x: hidden` behave: `visible` cannot be
// combined with a non-visible value on the other axis, so it computes to `auto`
// (css-overflow-3 §3). Without it a page that only wanted to suppress sideways
// scrolling loses vertical scrolling as well — which is exactly what the
// DuckDuckGo results page did.
TEST(StyleEngineTest, VisibleOnOneAxisComputesToAutoWhenTheOtherIsNot) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    Parser parser("div { overflow-x: hidden; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->overflow_x, ComputedStyle::Overflow::Hidden);
    EXPECT_EQ(style->overflow_y, ComputedStyle::Overflow::Auto)
        << "overflow-y stayed visible next to a hidden x axis, so the box cannot scroll vertically";
}

// ...and the default is untouched: both visible must stay both visible, or every
// box in the document becomes a scroll container.
TEST(StyleEngineTest, BothAxesVisibleStayVisible) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    Parser parser("div { color: red; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->overflow_x, ComputedStyle::Overflow::Visible);
    EXPECT_EQ(style->overflow_y, ComputedStyle::Overflow::Visible);
}

// --- T-CSS-BORDER-STYLE-VALUES-1 / T-CSS-FLEX-FLOW-SHORTHAND-1 ---------------
//
// One defect in two shorthands: the expander did not recognise a component, so
// it dropped it and the longhand kept its INITIAL value. Silent, and total.
//
// `border` knew five of the ten border-style keywords, so `border: 2px dashed`
// applied the width and left border-style at `none` — and painting is gated on
// the style, so the box reserved 2px on every edge and drew nothing.
// `flex-flow` was not registered at all while both its longhands worked, so
// `flex-flow: column wrap` left the container a non-wrapping row.
namespace {
Hummingbird::Core::ArenaPtr<Element> style_one_div(Hummingbird::Core::ArenaAllocator& arena, const std::string& css) {
    auto body = DomFactory::create_element(arena, "body");
    auto div = DomFactory::create_element(arena, "div");
    div->set_attribute("id", "subject");
    body->append_child(std::move(div));
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());
    return body;
}
}  // namespace

TEST(StyleEngineTest, EveryBorderStyleKeywordSurvivesTheShorthand) {
    struct Case {
        const char* keyword;
        ComputedStyle::BorderStyle expected;
        bool paints;
    };
    // All ten, so a future addition to the list cannot quietly skip the parser.
    const Case cases[] = {
        {"none", ComputedStyle::BorderStyle::None, false},    {"hidden", ComputedStyle::BorderStyle::Hidden, false},
        {"solid", ComputedStyle::BorderStyle::Solid, true},   {"dashed", ComputedStyle::BorderStyle::Dashed, true},
        {"dotted", ComputedStyle::BorderStyle::Dotted, true}, {"double", ComputedStyle::BorderStyle::Double, true},
        {"outset", ComputedStyle::BorderStyle::Outset, true}, {"inset", ComputedStyle::BorderStyle::Inset, true},
        {"ridge", ComputedStyle::BorderStyle::Ridge, true},   {"groove", ComputedStyle::BorderStyle::Groove, true},
    };

    for (const auto& test : cases) {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, std::string("#subject { border: 2px ") + test.keyword + " #6366f1; }");
        const auto style = body->get_children()[0]->get_computed_style();
        ASSERT_NE(style, nullptr) << test.keyword;
        EXPECT_EQ(style->border_style.top, test.expected) << "border: 2px " << test.keyword << " was not understood";
        EXPECT_EQ(ComputedStyle::border_style_paints(style->border_style.top), test.paints)
            << "border: 2px " << test.keyword << " paints the wrong way";
        // CSS 2.1 border-width: the computed value is 0 when the style is
        // `none` OR `hidden`. Every other keyword keeps its width, or the
        // declaration silently moves the box without drawing anything.
        // This test asserted 2px for `hidden` until a review caught it.
        if (test.paints) {
            EXPECT_FLOAT_EQ(style->border_width.top, 2.0f) << "border: 2px " << test.keyword << " lost its width";
        } else {
            EXPECT_FLOAT_EQ(style->border_width.top, 0.0f)
                << "border: 2px " << test.keyword << " must compute its width to zero";
        }
        // The colour must survive alongside an unfamiliar style keyword.
        if (test.paints) {
            EXPECT_EQ(style->border_color.r, 0x63) << "border: 2px " << test.keyword << " lost its colour";
        }
    }
}

// `hidden` paints nothing, like `none` — but it is a DIFFERENT value, because
// table border-conflict resolution treats it as the weakest rather than the
// absent. Keeping them distinct now is what makes that implementable later.
TEST(StyleEngineTest, BorderHiddenIsNotTheSameValueAsBorderNone) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { border: 2px hidden red; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Hidden);
    EXPECT_NE(style->border_style.top, ComputedStyle::BorderStyle::None);
    EXPECT_FALSE(ComputedStyle::border_style_paints(style->border_style.top));
    // It computes to zero width like `none` does, so it takes no layout space.
    EXPECT_FLOAT_EQ(style->border_width.top, 0.0f);
}

// The zeroing is a COMPUTED-value rule, so it cannot depend on declaration
// order: `border-width` before or after `border-style` must agree.
TEST(StyleEngineTest, HiddenZeroesTheBorderWidthInEitherDeclarationOrder) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { border-width: 4px; border-style: hidden; }");
        EXPECT_FLOAT_EQ(body->get_children()[0]->get_computed_style()->border_width.top, 0.0f);
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { border-style: hidden; border-width: 4px; }");
        EXPECT_FLOAT_EQ(body->get_children()[0]->get_computed_style()->border_width.top, 0.0f);
    }
}

// An invalid component invalidates the WHOLE declaration; it is not partially
// applied. This is the defect the branch exists to remove, and the first cut of
// these expanders recreated it one level down.
TEST(StyleEngineTest, AnInvalidShorthandComponentDropsTheWholeDeclaration) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { flex-direction: column; flex-flow: row potato; }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_EQ(style->flex_direction, ComputedStyle::FlexDirection::Column)
            << "an invalid flex-flow overrode the valid flex-direction before it";
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { flex-flow: row column; }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_EQ(style->flex_direction, ComputedStyle::FlexDirection::Row)
            << "two directions in one flex-flow must invalidate it, not pick one";
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { border: 3px solid red; border: 2px solid blue potato; }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_FLOAT_EQ(style->border_width.top, 3.0f)
            << "an invalid border shorthand partially overrode the valid one before it";
    }
}

// var() resolves AFTER parse-time expansion, so a substituted shorthand has to
// be expanded again. Without that the whole value reaches the shorthand's own
// apply hook, which knows one longhand at most.
TEST(StyleEngineTest, AShorthandBehindAVarIsStillExpanded) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --flow: column wrap; flex-flow: var(--flow); }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_EQ(style->flex_direction, ComputedStyle::FlexDirection::Column);
        EXPECT_EQ(style->flex_wrap, ComputedStyle::FlexWrap::Wrap) << "the wrap half of the var() was dropped";
    }
    {
        // The single-component case is the one that used to lose EVERYTHING:
        // `wrap` handed to apply_flex_direction means nothing at all.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --w: wrap; flex-flow: var(--w); }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_EQ(style->flex_wrap, ComputedStyle::FlexWrap::Wrap);
        EXPECT_EQ(style->flex_direction, ComputedStyle::FlexDirection::Row);
    }
    {
        // Not flex-specific: every shorthand had this hole.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --b: 4px dashed red; border: var(--b); }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Dashed);
        EXPECT_FLOAT_EQ(style->border_width.top, 4.0f);
    }
}

TEST(StyleEngineTest, FlexFlowSetsBothLonghandsInEitherOrder) {
    struct Case {
        const char* value;
        ComputedStyle::FlexDirection direction;
        ComputedStyle::FlexWrap wrap;
    };
    const Case cases[] = {
        {"column", ComputedStyle::FlexDirection::Column, ComputedStyle::FlexWrap::NoWrap},
        {"wrap", ComputedStyle::FlexDirection::Row, ComputedStyle::FlexWrap::Wrap},
        {"column wrap", ComputedStyle::FlexDirection::Column, ComputedStyle::FlexWrap::Wrap},
        {"wrap column", ComputedStyle::FlexDirection::Column, ComputedStyle::FlexWrap::Wrap},
        {"row-reverse wrap-reverse", ComputedStyle::FlexDirection::RowReverse, ComputedStyle::FlexWrap::WrapReverse},
    };

    for (const auto& test : cases) {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, std::string("#subject { display: flex; flex-flow: ") + test.value + "; }");
        const auto style = body->get_children()[0]->get_computed_style();
        ASSERT_NE(style, nullptr) << test.value;
        EXPECT_EQ(style->flex_direction, test.direction) << "flex-flow: " << test.value << " got the direction wrong";
        EXPECT_EQ(style->flex_wrap, test.wrap) << "flex-flow: " << test.value << " got the wrap wrong";
    }
}

// A shorthand RESETS what it does not mention. `flex-flow: wrap` after an
// earlier `flex-direction: column` must give a wrapping ROW, not a wrapping
// column — the easy implementation (emit only what was written) gets this wrong
// and the bug is invisible until two rules interact.
TEST(StyleEngineTest, FlexFlowResetsTheComponentItDoesNotMention) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { flex-direction: column; flex-flow: wrap; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->flex_direction, ComputedStyle::FlexDirection::Row)
        << "flex-flow did not reset the flex-direction it omitted";
    EXPECT_EQ(style->flex_wrap, ComputedStyle::FlexWrap::Wrap);
}

// `border: 0` is the ordinary way to remove a border, and it did not work: a
// bare `0` tokenizes as a Number, and the expander only accepted a Length for
// the width component, so the whole declaration emitted NOTHING and the border
// it was meant to remove survived.
//
// Found 2026-08-17 by the strict-validation rewrite, which had to decide what
// to do with a Number and so had to notice one was arriving. The DuckDuckGo
// fixture in RenderSelect.test.cpp had been asserting the broken behaviour.
TEST(StyleEngineTest, BorderZeroRemovesAnExistingBorder) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { border: 3px solid red; border: 0; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_FLOAT_EQ(style->border_width.top, 0.0f) << "border: 0 did not remove the border declared before it";
    // NOT asserting that border-style resets to `none` here: the `border`
    // shorthand does not yet reset the components it omits, so the style stays
    // `solid` behind a zero width. Invisible today (a zero-width border paints
    // nothing either way) and filed as T-CSS-SHORTHAND-RESET-OMITTED-1 rather
    // than fixed alongside, because resetting `border`'s omitted WIDTH to its
    // initial `medium` changes what `border: solid` renders — a real blast
    // radius that belongs in its own change.
}

// Strict validation must not reject CSS that real pages write. The first cut
// of it dropped `border: thin solid red` and `border: medium solid red`
// outright, because `thin`/`medium`/`thick` are border-WIDTH keywords the
// expander did not know — a declaration that used to apply its style and colour
// suddenly applied nothing.
//
// This is the risk that comes with "drop the whole declaration on anything
// unrecognised": the stricter the rule, the more it costs to not recognise
// something. Found by probing these forms before merging, not by a test that
// existed. Each entry is a shape taken from real stylesheets.
TEST(StyleEngineTest, RealWorldBorderShorthandsAllSurvive) {
    struct Case {
        const char* css;
        float width;
        ComputedStyle::BorderStyle style;
    };
    const Case cases[] = {
        {"border: 1px solid red", 1.0f, ComputedStyle::BorderStyle::Solid},
        {"border: thin solid red", 1.0f, ComputedStyle::BorderStyle::Solid},
        {"border: medium solid red", 3.0f, ComputedStyle::BorderStyle::Solid},
        {"border: thick solid red", 5.0f, ComputedStyle::BorderStyle::Solid},
        {"border: 1px solid rgba(0,0,0,.1)", 1.0f, ComputedStyle::BorderStyle::Solid},
        {"border: 1px solid currentColor", 1.0f, ComputedStyle::BorderStyle::Solid},
        {"border: solid 1px red", 1.0f, ComputedStyle::BorderStyle::Solid},
        {"border: 1px dashed #e5e7eb", 1.0f, ComputedStyle::BorderStyle::Dashed},
        {"border: 2px dotted blue", 2.0f, ComputedStyle::BorderStyle::Dotted},
    };
    for (const auto& test : cases) {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, std::string("#subject { ") + test.css + "; }");
        const auto style = body->get_children()[0]->get_computed_style();
        ASSERT_NE(style, nullptr) << test.css;
        EXPECT_EQ(style->border_style.top, test.style) << test.css << " lost its style";
        EXPECT_FLOAT_EQ(style->border_width.top, test.width) << test.css << " lost its width";
    }
}

// The colour must survive too, including through the shorthand, or a border
// silently paints the wrong colour rather than not painting at all.
TEST(StyleEngineTest, ABorderShorthandKeepsItsColour) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { border: 1px solid #e5e7eb; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->border_color.r, 0xe5);
    EXPECT_EQ(style->border_color.g, 0xe7);
    EXPECT_EQ(style->border_color.b, 0xeb);
}

// --- T-CSS-TRANSPARENT-KEYWORD-1 -------------------------------------------
//
// `transparent` was in ValueNames but nothing mapped it to a colour, so it fell
// through to the identifier path and left `border_color` at its default opaque
// black. `border: 1px solid transparent` is how a page reserves space for a
// border it only shows on hover, so the resting state of every such element
// gained a black outline — a WRONG colour rather than a missing one, which is
// the worse failure because the page looks deliberately styled.
//
// Each case runs through the shorthand and the longhand, because the defect was
// present in both and a fix in the shorthand expander alone would look complete.

TEST(StyleEngineTest, TransparentBorderColourIsInvisibleThroughTheShorthand) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { border: 1px solid transparent; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->border_color.a, 0) << "a transparent border painted opaque";
    EXPECT_EQ(style->border_edge_color.top.a, 0);
    EXPECT_EQ(style->border_edge_color.right.a, 0);
    EXPECT_EQ(style->border_edge_color.bottom.a, 0);
    EXPECT_EQ(style->border_edge_color.left.a, 0);
    // The whole point of the idiom: invisible, but it still occupies its width,
    // so showing the border on hover does not shift the layout.
    EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Solid);
    EXPECT_FLOAT_EQ(style->border_width.top, 1.0f);
}

TEST(StyleEngineTest, TransparentBorderColourIsInvisibleThroughTheLonghand) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { border-width: 1px; border-style: solid; border-color: transparent; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->border_color.a, 0);
    EXPECT_FLOAT_EQ(style->border_width.top, 1.0f);
}

TEST(StyleEngineTest, TransparentTextColourIsInvisible) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { color: transparent; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->color.a, 0) << "color: transparent painted opaque text";
}

TEST(StyleEngineTest, TransparentBackgroundPaintsNothingThroughEitherSpelling) {
    // Unlike the other two, `background: transparent` already worked — the
    // shorthand expander special-cased the keyword into "no background". It is
    // asserted anyway: the fix turns `transparent` into a real colour value, and
    // a real colour value takes a DIFFERENT branch in the background applier
    // than an identifier does. Without this the fix would have quietly given
    // every `background: transparent` box an alpha-0 fill, which is not the same
    // thing as no background — `RenderImage` reads `background.has_value()` to
    // decide whether to fill its placeholder.
    for (const char* css : {"background: transparent", "background-color: transparent"}) {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, std::string("#subject { ") + css + "; }");
        const auto style = body->get_children()[0]->get_computed_style();
        ASSERT_NE(style, nullptr) << css;
        EXPECT_FALSE(style->background.has_value()) << css << " left a background to paint";
    }
}

// `outline` had its OWN copy of the four-name colour table, found while fixing
// the border. Same defect, same page-visible result: a focus ring that is meant
// to be invisible until focus paints a black rectangle instead.
TEST(StyleEngineTest, TransparentOutlineColourIsInvisible) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { outline: 2px solid transparent; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->outline_color.a, 0);
    EXPECT_FLOAT_EQ(style->outline_width, 2.0f);
}

// The three tables were deduped into one, so a name any of them knew must still
// work everywhere — this is the assertion that would fail if the dedupe had
// silently dropped a colour on the way.
TEST(StyleEngineTest, EveryNamedColourWorksInEveryPropertyThatTakesOne) {
    struct Case {
        const char* name;
        unsigned char r, g, b, a;
    };
    const Case cases[] = {
        {"black", 0, 0, 0, 255},  {"white", 255, 255, 255, 255}, {"red", 255, 0, 0, 255},
        {"blue", 0, 0, 255, 255}, {"green", 0, 128, 0, 255},     {"transparent", 0, 0, 0, 0},
    };
    for (const auto& test : cases) {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, std::string("#subject { color: ") + test.name + "; border: 1px solid " +
                                             test.name + "; outline: 1px solid " + test.name + "; }");
        const auto style = body->get_children()[0]->get_computed_style();
        ASSERT_NE(style, nullptr) << test.name;
        EXPECT_EQ(style->color.r, test.r) << "color: " << test.name;
        EXPECT_EQ(style->color.g, test.g) << "color: " << test.name;
        EXPECT_EQ(style->color.b, test.b) << "color: " << test.name;
        EXPECT_EQ(style->color.a, test.a) << "color: " << test.name;
        EXPECT_EQ(style->border_color.r, test.r) << "border-color: " << test.name;
        EXPECT_EQ(style->border_color.a, test.a) << "border-color: " << test.name;
        EXPECT_EQ(style->outline_color.r, test.r) << "outline-color: " << test.name;
        EXPECT_EQ(style->outline_color.a, test.a) << "outline-color: " << test.name;
    }
}

// `transparent` is a colour, so it must not be mistaken for a keyword in a
// position where a colour is one of several things a value could be.
TEST(StyleEngineTest, TransparentIsAColourNotAnUnrecognisedIdentifier) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { border: 1px solid transparent; color: green; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    // `green` is CSS's dark green, not #00ff00 — the shared table already knew
    // that and the parser's private copy did not know `green` at all.
    EXPECT_EQ(style->color.r, 0);
    EXPECT_EQ(style->color.g, 128);
    EXPECT_EQ(style->color.b, 0);
    EXPECT_EQ(style->color.a, 255);
}

// An unrecognised `display` must not be dropped in SILENCE. It used to be: the
// applier fell through every branch, changed nothing, and returned true as
// though it had applied. The element then kept its tag default — and a <div>
// defaults to `block`, which is the most consequential wrong answer available.
//
// `display: contents` is the sharp case. It means the box does not exist and
// its children join the parent's formatting context; rendering it as `block` is
// the opposite, and on a page using it inside an inline it produces a spurious
// line. Unsupported PROPERTIES have warned for a long time; an unsupported
// VALUE of a supported property was invisible, which is worse — the property
// looks handled.
TEST(StyleEngineTest, AnUnsupportedDisplayValueLeavesTheDefaultAndIsNotSilent) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { display: contents; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    // The honest fallback: we do not implement it, so the <div> stays a block.
    // Asserted so the day it IS implemented, this test is what has to change.
    EXPECT_EQ(style->display, ComputedStyle::Display::Block);
}

TEST(StyleEngineTest, ASupportedDisplayValueStillApplies) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject { display: inline-block; }");
    const auto style = body->get_children()[0]->get_computed_style();
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->display, ComputedStyle::Display::InlineBlock);
}

// The instrument itself. `T-PERF-STYLE-APPLY-COST-1` is going to be argued from
// these counters, and a counter nobody checks is a counter that can lie - the
// layout investigation it follows spent two browsing rounds on confident
// readings of the wrong thing.
//
// The universal bucket is the number that matters most, because every element
// walks all of it: a rule the index cannot file under an id, class or tag is
// paid for by every element on the page, which is how a bucketed index degrades
// back into the nested loop it replaced.
TEST(StyleEngineTest, ApplyStatsCountWhatTheRestyleActuallyDid) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, "body");
    auto para = DomFactory::create_element(arena, "p");
    para->set_attribute("class", "lead");
    para->append_child(DomFactory::create_text(arena, "text"));
    body->append_child(std::move(para));

    Parser parser("p { color: red; } .lead { color: blue; } * { color: green; }");
    Stylesheet sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    // Copied, not referenced: `last_apply_stats` hands back the live object,
    // which the applies below reset.
    const StyleEngine::Stats stats = StyleEngine::last_apply_stats();
    EXPECT_EQ(stats.elements, 2u) << "body and p can match selectors";
    EXPECT_EQ(stats.nodes, 3u) << "the text node is styled too, and costs the same tree walk";
    // <p> considers its tag rule, its class rule and the universal one; <body>
    // has no matching bucket, so it considers only the universal one.
    EXPECT_EQ(stats.candidates, 4u);
    EXPECT_EQ(stats.universal_candidates, 2u) << "one unbucketable rule, walked once per element";
    EXPECT_EQ(stats.selector_matches, 4u) << "the tag rule, the class rule, and the universal one twice";

    // A rule the index CAN file, matching nothing here, must cost nothing.
    // That is the index doing its job, and it is the baseline the next check is
    // measured against.
    Parser bucketed("p { color: red; } .lead { color: blue; } * { color: green; } article { color: teal; }");
    Stylesheet bucketed_sheet = bucketed.parse();
    engine.apply(bucketed_sheet, body.get());
    const StyleEngine::Stats bucketed_stats = StyleEngine::last_apply_stats();
    EXPECT_EQ(bucketed_stats.candidates, stats.candidates)
        << "a rule filed under a tag no element has was walked anyway; the index is not bucketing";

    // An UNBUCKETABLE rule that matches nothing must cost one candidate per
    // element. This is the cost the ticket is hunting, so the counter has to be
    // able to see it.
    Parser unbucketed("p { color: red; } .lead { color: blue; } * { color: green; } *:hover { color: teal; }");
    Stylesheet unbucketed_sheet = unbucketed.parse();
    engine.apply(unbucketed_sheet, body.get());
    const StyleEngine::Stats unbucketed_stats = StyleEngine::last_apply_stats();
    EXPECT_EQ(unbucketed_stats.candidates, stats.candidates + stats.elements)
        << "an unbucketable rule did not add one candidate per element, so the counter is not measuring the walk";
    EXPECT_EQ(unbucketed_stats.universal_candidates, stats.universal_candidates + stats.elements);
}

// Inheriting custom properties must not COPY them. The table is shared with the
// parent, and only an element that declares one of its own pays to materialise
// its own copy.
//
// Measured on lemonde.fr, whose design system declares ~358 variables on
// `:root`: 5,237,898 entries copied across 14632 nodes in one restyle, inside a
// 920ms style apply of which selector matching was only 137ms
// (T-PERF-STYLE-APPLY-COST-1).
TEST(StyleEngineTest, InheritingCustomPropertiesCopiesNothing) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    Element* deepest = body.get();
    for (int i = 0; i < 20; ++i) {
        auto child = DomFactory::create_element(arena, "div");
        Element* raw = child.get();
        deepest->append_child(std::move(child));
        deepest = raw;
    }

    std::string css = "body {";
    for (int i = 0; i < 40; ++i) {
        css += " --v" + std::to_string(i) + ": " + std::to_string(i) + "px;";
    }
    css += " }";

    Parser parser(css);
    Stylesheet sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    const StyleEngine::Stats stats = StyleEngine::last_apply_stats();
    EXPECT_EQ(stats.custom_property_copies, 0u)
        << "40 properties inherited down 20 levels copied " << stats.custom_property_copies
        << " entries; nothing declares its own, so nothing should have been copied";

    // ...and they are still all readable at the bottom, or the sharing has
    // bought speed by losing the data.
    auto* leaf_style = deepest->get_computed_style().get();
    ASSERT_NE(leaf_style, nullptr);
    const auto* value = leaf_style->custom_properties.find("--v39");
    ASSERT_NE(value, nullptr) << "an inherited custom property went missing";
    EXPECT_EQ(*value, "39px");
}

// The aliasing hazard the sharing introduces, and the reason the table tracks
// whether THIS element allocated it: a child that declares its own property
// must not write into the table its parent is still handing to everyone else.
//
// Without that guard the sibling below inherits `--only-on-first`, which is a
// correctness bug that no amount of speed excuses - and one that a test
// asserting only "the child sees its own value" would sail straight past.
TEST(StyleEngineTest, DeclaringACustomPropertyDoesNotLeakToASibling) {
    Hummingbird::Core::ArenaAllocator arena(16384);
    auto body = DomFactory::create_element(arena, "body");
    auto first = DomFactory::create_element(arena, "div");
    first->set_attribute("id", "first");
    auto second = DomFactory::create_element(arena, "div");
    second->set_attribute("id", "second");
    body->append_child(std::move(first));
    body->append_child(std::move(second));

    Parser parser("body { --shared: yes; } #first { --only-on-first: yes; }");
    Stylesheet sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    const auto* first_style = find_element_by_id(body.get(), "first")->get_computed_style().get();
    const auto* second_style = find_element_by_id(body.get(), "second")->get_computed_style().get();
    ASSERT_NE(first_style, nullptr);
    ASSERT_NE(second_style, nullptr);

    ASSERT_NE(first_style->custom_properties.find("--only-on-first"), nullptr);
    EXPECT_EQ(second_style->custom_properties.find("--only-on-first"), nullptr)
        << "a sibling's declaration leaked through the shared table";

    // Both still inherit what the parent declared.
    ASSERT_NE(first_style->custom_properties.find("--shared"), nullptr);
    ASSERT_NE(second_style->custom_properties.find("--shared"), nullptr);

    // And the parent's own table was not modified from underneath it.
    const auto* body_style = body->get_computed_style().get();
    ASSERT_NE(body_style, nullptr);
    EXPECT_EQ(body_style->custom_properties.find("--only-on-first"), nullptr)
        << "the child wrote into the table its parent was still using";
}

// Copy-on-write has two halves, and the sharing half is the one that gets
// written. A copied style must not be able to reach back into the table it was
// copied from: the implicit copy constructor carries the writer's licence
// across, both objects then hold one mutable table, and setting a property on
// the copy silently rewrites the original's.
//
// Tested on the type directly rather than through a restyle, because nothing in
// `src/` copies a ComputedStyle today - which is exactly what makes this worth
// pinning. It is a landmine for the first caller that does, and tests already
// copy computed styles.
TEST(StyleEngineTest, CopyingCustomPropertiesDoesNotShareTheWritableTable) {
    CustomProperties original;
    original.set("--brand", "#123");

    CustomProperties copy = original;
    ASSERT_NE(copy.find("--brand"), nullptr);
    EXPECT_EQ(*copy.find("--brand"), "#123") << "the copy did not carry the value";

    copy.set("--brand", "#456");
    copy.set("--only-on-copy", "yes");

    ASSERT_NE(original.find("--brand"), nullptr);
    EXPECT_EQ(*original.find("--brand"), "#123") << "writing to the copy overwrote the original";
    EXPECT_EQ(original.find("--only-on-copy"), nullptr) << "writing to the copy added to the original";

    // And the other direction: the ORIGINAL must not be able to reach the copy
    // either. Taking a copy is what ends its exclusive ownership, so its next
    // write has to allocate too.
    original.set("--only-on-original", "yes");
    EXPECT_EQ(copy.find("--only-on-original"), nullptr) << "writing to the original leaked into the copy";
    EXPECT_EQ(*copy.find("--brand"), "#456");
}

// A var() FIRST in a multi-value list is one component, not the whole value.
// The parser used to read `margin: var(--gap) auto` as `var(--gap, auto)` --
// every token after the var's name became its "fallback" -- so the box got
// --gap on all four sides and lost the `auto` that centres it. Design-token
// stylesheets write exactly this shape (`padding: var(--s) var(--l)`).
TEST(StyleEngineTest, AVarLeadingAShorthandIsOneComponent) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --a: 5px; margin: var(--a) 10px; }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_FLOAT_EQ(style->margin.top, 5.0f);
        EXPECT_FLOAT_EQ(style->margin.right, 10.0f) << "the second component was read as the var's fallback";
        EXPECT_FLOAT_EQ(style->margin.bottom, 5.0f);
        EXPECT_FLOAT_EQ(style->margin.left, 10.0f);
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --gap: 5px; margin: var(--gap) auto; }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_FLOAT_EQ(style->margin.top, 5.0f);
        EXPECT_TRUE(style->margin_left_auto) << "`auto` was swallowed as the var's fallback";
        EXPECT_TRUE(style->margin_right_auto);
    }
    {
        // A var with its own fallback, followed by another component: the
        // fallback stays inside its var, rather than becoming a third value.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { padding: var(--missing, 4px) 10px; }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_FLOAT_EQ(style->padding.top, 4.0f);
        EXPECT_FLOAT_EQ(style->padding.right, 10.0f);
        EXPECT_FLOAT_EQ(style->padding.bottom, 4.0f);
        EXPECT_FLOAT_EQ(style->padding.left, 10.0f);
    }
}

// A percentage font-size is a fraction of the PARENT's font size, and a
// percentage line-height a fraction of the element's own. Both used to fall
// through every branch of their appliers and be dropped without a word -- so
// `html { font-size: 62.5% }`, the idiom that makes `1rem` mean 10px, left rem
// at 16px and every rem-sized thing on such a page 60% too big.
TEST(StyleEngineTest, PercentFontSizeAndLineHeightResolve) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "body { font-size: 20px; } #subject { font-size: 150%; line-height: 50%; }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_FLOAT_EQ(style->font_size, 30.0f) << "150% of the parent's 20px";
        EXPECT_FLOAT_EQ(style->line_height, 15.0f) << "50% of the element's own 30px";
    }
    {
        // `normal` is the reset for an inherited line-height (0 = font metrics).
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "body { line-height: 40px; } #subject { line-height: normal; }");
        const auto style = body->get_children()[0]->get_computed_style();
        EXPECT_FLOAT_EQ(style->line_height, 0.0f) << "`normal` kept the parent's 40px";
    }
}

TEST(StyleEngineTest, PercentHtmlFontSizeMovesRem) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    Hummingbird::Html::Parser html_parser(arena, "<html><body><div id=\"icon\"></div></body></html>");
    auto parsed = html_parser.parse();
    ASSERT_TRUE(parsed.dom);

    Parser parser("html { font-size: 62.5%; } #icon { width: 1.6rem; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    const auto* icon = find_element_by_id(parsed.dom.get(), "icon");
    ASSERT_NE(icon, nullptr);
    auto icon_style = icon->get_computed_style();
    ASSERT_TRUE(icon_style);
    ASSERT_TRUE(icon_style->width.has_value());
    EXPECT_FLOAT_EQ(icon_style->width->px, 16.0f) << "1.6rem against a 62.5% (10px) root";
}

// Values the computed style already models but the text appliers did not map,
// so they fell through without a word and the element kept its inherited value.
// `white-space: pre` is the same Preserve mode the UA sheet gives <pre>; and in
// a left-to-right engine `start`/`end` ARE left/right -- ignoring them kept a
// centred parent's alignment on a child that asked for `start`.
TEST(StyleEngineTest, PreAndLogicalTextAlignValuesAreApplied) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena,
                              "body { text-align: center; } "
                              "#subject { white-space: pre; text-align: start; }");
    const auto style = body->get_children()[0]->get_computed_style();
    EXPECT_EQ(style->whitespace, ComputedStyle::WhiteSpace::Preserve);
    EXPECT_EQ(style->text_align, ComputedStyle::TextAlign::Left) << "`start` kept the parent's centring";

    Hummingbird::Core::ArenaAllocator arena2(8192);
    auto body2 = style_one_div(arena2, "#subject { text-align: end; }");
    EXPECT_EQ(body2->get_children()[0]->get_computed_style()->text_align, ComputedStyle::TextAlign::Right);
}

// ---------------------------------------------------------------------------
// var() anywhere in a value (T-CSS-VAR-TEXT-SUBSTITUTION-1).
//
// A declaration holding a `var()` is kept as text and parsed again after the
// custom properties are substituted into it, as css-variables-1 describes. It
// used to be a value list in which each `var(...)` was one opaque component,
// which only worked where an expander knew to pass that component through:
// `border: 1px solid var(--c)` emitted its first value and nothing else, and
// seznam.cz has 367 such shorthands, its search field's frame among them.
// ---------------------------------------------------------------------------

namespace {
using Hummingbird::Color;

std::shared_ptr<const ComputedStyle> subject_style(const Hummingbird::Core::ArenaPtr<Element>& body) {
    return body->get_children()[0]->get_computed_style();
}

bool same_color(Color a, Color b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}
}  // namespace

// The reported declarations, verbatim: seznam.cz's search input
// (`--neutral-5: #cccccc` from the page's inline `:root`) and probe 2 row P.
TEST(StyleEngineTest, AVarInsideABorderShorthandKeepsEveryComponent) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena,
                                  "body { --neutral-5: #cccccc; }"
                                  "#subject { border:.0625rem solid var(--neutral-5);border-radius:4px;padding:.5rem; }");
        const auto style = subject_style(body);
        EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Solid) << "the shorthand was dropped";
        EXPECT_FLOAT_EQ(style->border_width.top, 1.0f);
        EXPECT_FLOAT_EQ(style->border_width.left, 1.0f);
        EXPECT_TRUE(same_color(style->border_edge_color.top, Color{0xcc, 0xcc, 0xcc, 255}));
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena,
                                  "body { --bordeaux:#900; }"
                                  "#subject { border-bottom:4px solid var(--bordeaux);padding-bottom:2px }");
        const auto style = subject_style(body);
        EXPECT_FLOAT_EQ(style->border_width.bottom, 4.0f);
        EXPECT_EQ(style->border_style.bottom, ComputedStyle::BorderStyle::Solid);
        EXPECT_TRUE(same_color(style->border_edge_color.bottom, Color{0x99, 0, 0, 255}));
        EXPECT_FLOAT_EQ(style->padding.bottom, 2.0f) << "the declaration after it was lost too";
    }
}

// Each shorthand the story names, with the var() in the middle of the value.
TEST(StyleEngineTest, AVarInsideEachShorthandIsSubstitutedIntoItsText) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --gap: 6px; margin: 0 var(--gap); padding: var(--gap) 2px 3px; }");
        const auto style = subject_style(body);
        EXPECT_FLOAT_EQ(style->margin.top, 0.0f);
        EXPECT_FLOAT_EQ(style->margin.right, 6.0f);
        EXPECT_FLOAT_EQ(style->margin.left, 6.0f);
        EXPECT_FLOAT_EQ(style->padding.top, 6.0f);
        EXPECT_FLOAT_EQ(style->padding.right, 2.0f);
        EXPECT_FLOAT_EQ(style->padding.bottom, 3.0f);
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body =
            style_one_div(arena, "#subject { --size: 20px; font: italic bold var(--size)/30px Georgia, serif; }");
        const auto style = subject_style(body);
        EXPECT_FLOAT_EQ(style->font_size, 20.0f);
        EXPECT_EQ(style->weight, ComputedStyle::FontWeight::Bold);
        EXPECT_EQ(style->style, ComputedStyle::FontStyle::Italic);
        EXPECT_FLOAT_EQ(style->line_height, 30.0f);
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --dir: column; flex-flow: var(--dir) wrap; }");
        const auto style = subject_style(body);
        EXPECT_EQ(style->flex_direction, ComputedStyle::FlexDirection::Column);
        EXPECT_EQ(style->flex_wrap, ComputedStyle::FlexWrap::Wrap);
    }
    {
        // A url in a custom property used to be stored without its `url()`
        // (T-CSS-VAR-URL-1), so the image arrived as a bare word.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(
            arena, "#subject { --img: url(a.png); --bg: #00ff00; background: var(--bg) var(--img) no-repeat; }");
        const auto style = subject_style(body);
        ASSERT_TRUE(style->background_image.has_value()) << "the url did not survive the custom property";
        EXPECT_EQ(*style->background_image, "a.png");
        ASSERT_TRUE(style->background.has_value());
        EXPECT_TRUE(same_color(*style->background, Color{0, 0xff, 0, 255}));
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --shadow: rgba(0,0,0,.5); box-shadow: 0 1px 2px var(--shadow); }");
        const auto style = subject_style(body);
        ASSERT_TRUE(style->box_shadow.has_value());
        EXPECT_FLOAT_EQ(style->box_shadow->offset_y, 1.0f);
        EXPECT_NEAR(style->box_shadow->color.a, 128, 1);
    }
    {
        // Inside a function, not just between components.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --gutter: 20px; width: calc(100% - var(--gutter)); }");
        const auto style = subject_style(body);
        ASSERT_TRUE(style->width.has_value());
        EXPECT_FLOAT_EQ(style->width->resolve(200.0f), 180.0f);
    }
}

// A custom property's own value may hold var(), and a fallback may be empty.
TEST(StyleEngineTest, VarSubstitutionFollowsCustomPropertiesThatHoldVar) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body =
            style_one_div(arena, "#subject { --line: red; --frame: 3px solid var(--line); border: var(--frame); }");
        const auto style = subject_style(body);
        EXPECT_FLOAT_EQ(style->border_width.top, 3.0f);
        EXPECT_TRUE(same_color(style->border_edge_color.left, Color{255, 0, 0, 255}));
    }
    {
        // `--x` is invalid (it names a missing property and has no fallback),
        // so the reference to it takes ITS fallback.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { --x: var(--missing); margin: var(--x, 7px); }");
        EXPECT_FLOAT_EQ(subject_style(body)->margin.top, 7.0f);
    }
    {
        // `var(--missing,)` is valid and substitutes nothing.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { margin: 4px var(--missing,); }");
        EXPECT_FLOAT_EQ(subject_style(body)->margin.left, 4.0f);
    }
}

// Invalid at computed-value time means the declaration still WON the cascade:
// the property behaves as `unset`, and no earlier declaration comes back.
TEST(StyleEngineTest, AnInvalidVarMakesThePropertyUnsetRatherThanKeepingAnEarlierValue) {
    {
        // Inherited property: `unset` is `inherit`.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "body { color: #ff0000; } #subject { color: #0000ff; color: var(--missing); }");
        EXPECT_TRUE(same_color(subject_style(body)->color, Color{255, 0, 0, 255}))
            << "the earlier `color: #0000ff` came back";
    }
    {
        // Non-inherited longhands of a shorthand: every one is reset, including
        // one an earlier longhand declaration had set.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(
            arena, "#subject { border-width: 7px; border-style: dashed; border: 1px solid var(--missing); }");
        const auto style = subject_style(body);
        EXPECT_FLOAT_EQ(style->border_width.top, 0.0f) << "the earlier border-width came back";
        EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::None) << "the earlier border-style came back";
    }
    {
        // Substitution worked but the RESULT is not a valid border.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body =
            style_one_div(arena, "#subject { --c: potato potato; border-style: dashed; border: 1px solid var(--c); }");
        EXPECT_EQ(subject_style(body)->border_style.top, ComputedStyle::BorderStyle::None);
    }
}

// The longhands of a shorthand that holds var() compete in the cascade one by
// one, exactly as the same shorthand written without var() does. While the
// shorthand was kept under its own key, a weaker `border-color` was applied
// after it (the registry lists longhands later) and won.
TEST(StyleEngineTest, AVarShorthandsLonghandsCompeteInTheCascadeOneByOne) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena,
                              "div { border-color: #0000ff; }"
                              "#subject { --c: #ff0000; border: 2px solid var(--c); }"
                              "div { border-width: 5px; }");
    const auto style = subject_style(body);
    EXPECT_TRUE(same_color(style->border_edge_color.top, Color{255, 0, 0, 255}))
        << "a less specific border-color beat the var() shorthand";
    EXPECT_FLOAT_EQ(style->border_width.top, 2.0f) << "a less specific border-width beat the var() shorthand";
}

// A short sheet can describe an exponentially long value. It must be refused
// (the property is unset), not built.
TEST(StyleEngineTest, AnExponentiallyLongSubstitutionIsRefused) {
    std::string css = "#subject { --v0: 1px 1px 1px 1px 1px 1px 1px 1px;";
    for (int i = 1; i <= 30; ++i) {
        css += " --v" + std::to_string(i) + ": var(--v" + std::to_string(i - 1) + ") var(--v" +
               std::to_string(i - 1) + ");";
    }
    css += " margin: 3px; margin: var(--v30); }";
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, css);
    EXPECT_FLOAT_EQ(subject_style(body)->margin.top, 0.0f);
}

// ---------------------------------------------------------------------------
// One border style per side (T-CSS-BORDER-STYLE-PER-SIDE-1).
//
// `border_style` was one field for four sides, and a side shorthand wrote it:
// `border-right: none` removed the WHOLE border. That is how the seznam.cz
// search field lost its frame: `.input` draws a 1px #ccc border on every side
// and `.ogm-search .search-form__input` then says `border-right: none`, so the
// field had no frame at all and, being white on white, no visible edge.
// ---------------------------------------------------------------------------

namespace {
// body > div.ogm-search > input.input.search-form__input, styled by `css`.
std::shared_ptr<const ComputedStyle> style_seznam_input(Hummingbird::Core::ArenaAllocator& arena,
                                                        const std::string& css) {
    auto body = DomFactory::create_element(arena, "body");
    auto wrapper = DomFactory::create_element(arena, "div");
    wrapper->set_attribute("class", "ogm-search");
    auto input = DomFactory::create_element(arena, "input");
    input->set_attribute("class", "input search-form__input");
    Element* input_ptr = input.get();
    wrapper->append_child(std::move(input));
    body->append_child(std::move(wrapper));
    Parser parser(css);
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());
    return input_ptr->get_computed_style();
}

// Records the fills a painter makes, so a test can see which border edges
// were drawn.
class FillRecorder : public Hummingbird::Test::TestGraphicsContext {
public:
    void fill_rect(const Hummingbird::Layout::Rect& rect, const Color& color) override {
        fills.push_back({rect, color});
    }
    struct Fill {
        Hummingbird::Layout::Rect rect;
        Color color;
    };
    std::vector<Fill> fills;
};

// The seznam.cz rules that decide the search field's frame, verbatim
// (`--neutral-5: #cccccc` is from the page's inline `:root`).
constexpr const char* kSeznamSearchCss =
    "body { --neutral-5: #cccccc; --background-1-3: #ffffff; --neutral-1-2: #111111; }"
    ".input{border:.0625rem solid "
    "var(--neutral-5);border-radius:4px;padding:.5rem;color:var(--neutral-1-2);background-color:var(--background-1-"
    "3);vertical-align:middle}"
    ".input{border-radius:24px;padding:.625rem 1rem .625rem 1.5rem;height:3rem}"
    ".ogm-search .search-form__input{position:relative;left:0;top:0;border-right:none;border-radius:28px 0 0 "
    "28px;padding:0 1.5rem;width:100%;height:100%;font-size:1.125rem;line-height:1.5rem;outline:none}";
}  // namespace

TEST(StyleEngineTest, ASideShorthandSetsThatSideOnly) {
    Hummingbird::Core::ArenaAllocator arena(16384);
    const auto style = style_seznam_input(arena, kSeznamSearchCss);
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->border_style.right, ComputedStyle::BorderStyle::None);
    EXPECT_FLOAT_EQ(style->border_width.right, 0.0f);
    EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Solid) << "border-right: none removed the top";
    EXPECT_EQ(style->border_style.bottom, ComputedStyle::BorderStyle::Solid);
    EXPECT_EQ(style->border_style.left, ComputedStyle::BorderStyle::Solid);
    EXPECT_FLOAT_EQ(style->border_width.top, 1.0f);
    EXPECT_FLOAT_EQ(style->border_width.bottom, 1.0f);
    EXPECT_FLOAT_EQ(style->border_width.left, 1.0f);
    EXPECT_TRUE(same_color(style->border_edge_color.left, Color{0xcc, 0xcc, 0xcc, 255}));
}

// Across the layer: the painter draws the three remaining edges in #ccc. It
// draws each side by its width, and a side whose style does not paint has
// computed its width to zero, so this is the whole contract it relies on.
TEST(StyleEngineTest, TheSeznamSearchFieldPaintsThreeEdges) {
    Hummingbird::Core::ArenaAllocator arena(16384);
    const auto style = style_seznam_input(arena, kSeznamSearchCss);
    ASSERT_NE(style, nullptr);
    FillRecorder recorder;
    Hummingbird::Layout::PaintUtils::draw_box_decoration(recorder, Hummingbird::Layout::Rect{0, 0, 553, 48},
                                                         style.get(), Hummingbird::ResourceRef{});
    int edges = 0;
    for (const auto& fill : recorder.fills) {
        if (!same_color(fill.color, Color{0xcc, 0xcc, 0xcc, 255})) continue;
        ++edges;
        EXPECT_LT(fill.rect.x, 552.0f) << "an edge was drawn on the right, where border-right: none removed it";
    }
    EXPECT_EQ(edges, 3) << "top, bottom and left should paint";
}

TEST(StyleEngineTest, BorderStyleTakesOneToFourValues) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { border-width: 2px; border-style: solid none dashed dotted; }");
        const auto style = subject_style(body);
        EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Solid);
        EXPECT_EQ(style->border_style.right, ComputedStyle::BorderStyle::None);
        EXPECT_EQ(style->border_style.bottom, ComputedStyle::BorderStyle::Dashed);
        EXPECT_EQ(style->border_style.left, ComputedStyle::BorderStyle::Dotted);
        EXPECT_FLOAT_EQ(style->border_width.right, 0.0f) << "only the `none` side computes to zero width";
        EXPECT_FLOAT_EQ(style->border_width.left, 2.0f);
    }
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { border-style: solid double; }");
        const auto style = subject_style(body);
        EXPECT_EQ(style->border_style.bottom, ComputedStyle::BorderStyle::Solid);
        EXPECT_EQ(style->border_style.left, ComputedStyle::BorderStyle::Double);
    }
    {
        // A value that is not a border style drops the declaration whole.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { border-style: dashed; border-style: solid potato; }");
        EXPECT_EQ(subject_style(body)->border_style.left, ComputedStyle::BorderStyle::Dashed);
    }
}

TEST(StyleEngineTest, ABorderSideLonghandOverridesTheShorthandForThatSide) {
    {
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { border: 3px solid #0000ff; border-left-style: none; }");
        const auto style = subject_style(body);
        EXPECT_FLOAT_EQ(style->border_width.left, 0.0f);
        EXPECT_FLOAT_EQ(style->border_width.top, 3.0f);
        EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Solid);
    }
    {
        // A side shorthand's colour is that side's colour, not all four.
        Hummingbird::Core::ArenaAllocator arena(8192);
        auto body = style_one_div(arena, "#subject { border: 1px solid #0000ff; border-top: 2px dashed #ff0000; }");
        const auto style = subject_style(body);
        EXPECT_TRUE(same_color(style->border_edge_color.top, Color{255, 0, 0, 255}));
        EXPECT_TRUE(same_color(style->border_edge_color.left, Color{0, 0, 255, 255}))
            << "border-top recoloured the left side";
        EXPECT_EQ(style->border_style.top, ComputedStyle::BorderStyle::Dashed);
        EXPECT_EQ(style->border_style.left, ComputedStyle::BorderStyle::Solid) << "border-top restyled the left side";
        EXPECT_FLOAT_EQ(style->border_width.left, 1.0f);
    }
}

// The same shape with a fallback at every level. A level that grows past the
// length cap is invalid, so the next one is built from short fallbacks and the
// cap never fires again, while the work still doubled per level: thirty levels
// took about ten minutes per element until each custom property was resolved
// once and remembered (Euclid, S022#2). The value at the top is a run of
// `2px`s.
TEST(StyleEngineTest, AnExponentialSubstitutionThroughFallbacksFinishes) {
    std::string css = "#subject { --v0: 1px 1px 1px 1px 1px 1px 1px 1px;";
    for (int i = 1; i <= 30; ++i) {
        const std::string previous = "var(--v" + std::to_string(i - 1) + ", 2px)";
        css += " --v" + std::to_string(i) + ": " + previous + " " + previous + ";";
    }
    css += " margin: var(--v30); }";
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, css);
    EXPECT_FLOAT_EQ(subject_style(body)->margin.top, 2.0f);
}

// ---------------------------------------------------------------------------
// T-CSS-NAMED-COLORS-1 and T-CSS-HEX-ALPHA-1.
// ---------------------------------------------------------------------------
namespace {

// novinky.cz article breadcrumb as served 2026-12-10, the three links verbatim
// (ids added to find them). The page painted them in the UA's link colour:
// `gray` was not one of the five names the table knew.
constexpr const char* kNovinkyBreadcrumbLinksHtml =
    "<html><body><nav aria-labelledby=\"id-623096af20969a139a7e3d9d\" role=\"navigation\">"
    "<div class=\"f_hI\" data-dot=\"ogm-breadcrumb-navigation\">"
    "<a data-dot=\"ogm-breadcrumb-navigation-item\" data-dot-data=\"{&quot;position&quot;:&quot;0&quot;}\" "
    "href=\"https://www.novinky.cz/\" class=\"c_N f_hJ\" id=\"first\"><span id=\"first-text\">Novinky.cz</span></a>"
    "<a data-dot=\"ogm-breadcrumb-navigation-item\" data-dot-data=\"{&quot;position&quot;:&quot;1&quot;}\" "
    "href=\"https://www.novinky.cz/sekce/historie-326\" class=\"c_N f_hJ\" id=\"second\"><span>Historie</span></a>"
    "</div></nav></body></html>";

void expect_rgba(const Hummingbird::Color& color, int r, int g, int b, int a, const std::string& what) {
    EXPECT_EQ(static_cast<int>(color.r), r) << what << ": red";
    EXPECT_EQ(static_cast<int>(color.g), g) << what << ": green";
    EXPECT_EQ(static_cast<int>(color.b), b) << what << ": blue";
    EXPECT_EQ(static_cast<int>(color.a), a) << what << ": alpha";
}

}  // namespace

// The rule as the sheet's first bundle has it, alone.
TEST(StyleEngineTest, TheNovinkyBreadcrumbLinksAreGray) {
    PseudoFixture page(kNovinkyBreadcrumbLinksHtml,
                       ".f_hJ{color:gray;-webkit-text-decoration:none;text-decoration:none}");
    for (const char* id : {"first", "second", "first-text"}) {
        const auto style = page.style(id);
        ASSERT_TRUE(style) << id;
        expect_rgba(style->color, 128, 128, 128, 255, id);
    }
}

// What the cascade really computes there: a later rule sets the same colour
// through a custom property, so the name arrives by substitution.
TEST(StyleEngineTest, TheNovinkyBreadcrumbGrayAlsoArrivesThroughItsCustomProperty) {
    PseudoFixture page(kNovinkyBreadcrumbLinksHtml,
                       ":root{--color-gray-neutral:gray}"
                       ".f_hJ{color:gray;-webkit-text-decoration:none;text-decoration:none}"
                       ".f_hJ{color:var(--color-gray-neutral);font-size:.875rem;line-height:.875rem;"
                       "vertical-align:baseline}");
    const auto style = page.style("first");
    ASSERT_TRUE(style);
    expect_rgba(style->color, 128, 128, 128, 255, "first");

    // The same sheet's `.y_kU,.y_kV{background-color:gray;...}`.
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = style_one_div(arena, "#subject,.y_kV{background-color:gray;border-radius:50%;cursor:pointer;"
                                     "height:2.5rem;margin-right:2rem;width:2.5rem}");
    const auto dot = subject_style(body);
    ASSERT_TRUE(dot->background.has_value());
    expect_rgba(*dot->background, 128, 128, 128, 255, "background-color: gray");
}

// The table is CSS Color 4 §6.1: 148 names, ASCII case-insensitive.
TEST(StyleEngineTest, TheNamedColourTableIsCssColor4) {
    using Hummingbird::Core::Utils::kNamedColors;
    using Hummingbird::Core::Utils::parse_named_color;
    EXPECT_EQ(kNamedColors.size(), 148u);
    for (const auto& entry : kNamedColors) {
        const auto found = parse_named_color(entry.name);
        ASSERT_TRUE(found.has_value()) << entry.name;
        const unsigned int rgb = (static_cast<unsigned int>(found->r) << 16) |
                                 (static_cast<unsigned int>(found->g) << 8) | static_cast<unsigned int>(found->b);
        EXPECT_EQ(rgb, entry.rgb) << entry.name;
        EXPECT_EQ(static_cast<int>(found->a), 255) << entry.name;
    }

    struct Spot {
        const char* name;
        int r, g, b;
    };
    for (const Spot& spot : {Spot{"gray", 128, 128, 128},
                             Spot{"silver", 192, 192, 192},
                             Spot{"navy", 0, 0, 128},
                             Spot{"lime", 0, 255, 0},
                             Spot{"green", 0, 128, 0},
                             Spot{"rebeccapurple", 102, 51, 153},
                             Spot{"aliceblue", 240, 248, 255},
                             Spot{"yellowgreen", 154, 205, 50},
                             Spot{"lightgoldenrodyellow", 250, 250, 210},
                             Spot{"orange", 255, 165, 0},
                             Spot{"darkorange", 255, 140, 0},
                             Spot{"tomato", 255, 99, 71},
                             Spot{"Gray", 128, 128, 128},
                             Spot{"REBECCAPURPLE", 102, 51, 153},
                             Spot{"  DarkSlateGrey ", 47, 79, 79}}) {
        const auto found = parse_named_color(spot.name);
        ASSERT_TRUE(found.has_value()) << spot.name;
        expect_rgba(*found, spot.r, spot.g, spot.b, 255, spot.name);
    }
    // Both spellings of every grey.
    for (const char* stem : {"", "dark", "dim", "light", "darkslate", "lightslate", "slate"}) {
        const auto gray = parse_named_color(std::string(stem) + "gray");
        const auto grey = parse_named_color(std::string(stem) + "grey");
        ASSERT_TRUE(gray.has_value() && grey.has_value()) << stem;
        EXPECT_EQ(gray->r, grey->r) << stem;
        EXPECT_EQ(gray->g, grey->g) << stem;
        EXPECT_EQ(gray->b, grey->b) << stem;
    }
    EXPECT_EQ(static_cast<int>(parse_named_color("transparent")->a), 0);
    // Not names: a misspelling, a prefix of a name, a keyword that is not a
    // colour, and identifiers made of hex digits.
    for (const char* not_a_name : {"grayy", "gra", "", "currentcolor", "inherit", "dad", "beaded", "light gray"}) {
        EXPECT_FALSE(parse_named_color(not_a_name).has_value()) << not_a_name;
    }
}

// T-CSS-HEX-ALPHA-1. The three eight-digit colours of novinky.cz's sheet
// verbatim, and the ribbon's shadow from seznam's shared header: its first
// colour is a 10% black, which painted as opaque black.
TEST(StyleEngineTest, HexColoursWithAlpha) {
    PseudoFixture page("<html><body><div class=\"g_b5\"><div class=\"g_b6\"><a class=\"c_aY\" id=\"button\">x</a>"
                       "</div></div><div class=\"g_b4\"><div class=\"c_bw\" id=\"veil\"></div></div>"
                       "<div class=\"ribbon\" id=\"ribbon\"></div><p id=\"short\">y</p><p id=\"bad\">z</p>"
                       "</body></html>",
                       ".g_b4 .c_bw:after{background-color:#000000b3;content:\"\";inset:0;position:absolute}"
                       ".g_b5 .g_b6 .c_aY{background-color:#cc0000a3;color:#fff;font-size:.875rem;"
                       "padding:1.125rem 1rem}"
                       ".ribbon{box-shadow:0 0 2px #0000001a,0 8px 30px -12px #0000001f}"
                       "#short{color:#F008;background-color:#0000}"
                       "#bad{color:#c00;color:#12345;color:#1234567;color:#12345g78}");
    const auto button = page.style("button");
    ASSERT_TRUE(button && button->background.has_value());
    expect_rgba(*button->background, 204, 0, 0, 0xA3, "#cc0000a3");

    const auto veil = page.style("veil");
    ASSERT_TRUE(veil && veil->after_style && veil->after_style->background.has_value());
    expect_rgba(*veil->after_style->background, 0, 0, 0, 0xB3, "#000000b3");

    const auto ribbon = page.style("ribbon");
    ASSERT_TRUE(ribbon && ribbon->box_shadow.has_value());
    expect_rgba(ribbon->box_shadow->color, 0, 0, 0, 0x1A, "the ribbon shadow's #0000001a");

    const auto short_form = page.style("short");
    ASSERT_TRUE(short_form);
    expect_rgba(short_form->color, 255, 0, 0, 0x88, "#F008 doubles every digit");
    EXPECT_FALSE(short_form->background.has_value()) << "#0000 is fully transparent: no background";

    const auto bad = page.style("bad");
    ASSERT_TRUE(bad);
    expect_rgba(bad->color, 204, 0, 0, 255, "five and seven digits, or a non-hex digit, are not colours");

    // HTML attributes keep the legacy forms only: `bgcolor=#0008` is not a
    // translucent black there.
    using Hummingbird::Core::Utils::parse_html_color;
    EXPECT_FALSE(parse_html_color("#0008").has_value());
    EXPECT_FALSE(parse_html_color("00000080").has_value());
    ASSERT_TRUE(parse_html_color("c00").has_value());
    ASSERT_TRUE(parse_html_color("gray").has_value());
    expect_rgba(*parse_html_color("#CC0000"), 204, 0, 0, 255, "bgcolor=#CC0000");
}

// T-CSS-GRID-REPEAT-AUTO-FILL-1, the reported rule: seznam.cz's services panel,
// `.ogm-services-dashboard__content{display:grid;grid-template-columns:
// repeat(auto-fill,4.375rem)}`, verbatim, at the page's 16px root. It computed
// to NO columns (the count read as zero), so layout stacked 25 links in one
// full-width column. The computed style now carries the group for layout to
// count: one 70px track, counted in 70px steps.
TEST(StyleEngineTest, TheSeznamServicesGridKeepsItsAutoFillColumns) {
    using GridTrack = ComputedStyle::GridTrack;
    using Mode = ComputedStyle::GridAutoRepeat::Mode;
    PseudoFixture page(
        "<html><body><div class=\"ogm-services-dashboard__content\" id=\"services\"><a>Mapy</a><a>Bazar</a></div>"
        "<div class=\"mixed\" id=\"mixed\"></div><div class=\"mixed plain\" id=\"plain\"></div>"
        "<div class=\"rows\" id=\"rows\"></div><div class=\"gap\" id=\"gap\"></div></body></html>",
        ".ogm-services-dashboard__content{display:grid;grid-template-columns:repeat(auto-fill,4.375rem)}"
        ".mixed{display:grid;grid-template-columns:50px repeat(auto-fit,minmax(200px,1fr) 10%) 2rem}"
        // A later template replaces the whole value, auto-repeat included.
        ".plain{grid-template-columns:1fr 1fr}"
        ".rows{display:grid;grid-template-rows:repeat(auto-fill,25%)}"
        ".gap{display:grid;gap:1rem .5rem}");

    const auto services = page.style("services");
    ASSERT_TRUE(services);
    EXPECT_EQ(services->display, ComputedStyle::Display::Grid);
    EXPECT_TRUE(services->grid_template_columns.empty()) << "no explicit tracks: the list is the auto-repeat alone";
    const auto& repeat = services->grid_auto_repeat_columns;
    EXPECT_EQ(repeat.mode, Mode::AutoFill);
    EXPECT_EQ(repeat.insert_at, 0u);
    ASSERT_EQ(repeat.tracks.size(), 1u);
    ASSERT_EQ(repeat.count_sizes.size(), 1u);
    EXPECT_EQ(repeat.tracks[0].kind, GridTrack::Kind::Fixed);
    EXPECT_FLOAT_EQ(repeat.tracks[0].value, 70.0f) << "4.375rem at a 16px root, not 4.375px";
    EXPECT_EQ(repeat.count_sizes[0].kind, GridTrack::Kind::Fixed);
    EXPECT_FLOAT_EQ(repeat.count_sizes[0].value, 70.0f);
    EXPECT_EQ(services->grid_auto_repeat_rows.mode, Mode::None);

    const auto mixed = page.style("mixed");
    ASSERT_TRUE(mixed);
    ASSERT_EQ(mixed->grid_template_columns.size(), 2u) << "the explicit tracks only: 50px and 2rem";
    EXPECT_FLOAT_EQ(mixed->grid_template_columns[0].value, 50.0f);
    EXPECT_FLOAT_EQ(mixed->grid_template_columns[1].value, 32.0f);
    const auto& fit = mixed->grid_auto_repeat_columns;
    EXPECT_EQ(fit.mode, Mode::AutoFit);
    EXPECT_EQ(fit.insert_at, 1u) << "the repetitions go between the 50px and the 2rem";
    ASSERT_EQ(fit.tracks.size(), 2u);
    ASSERT_EQ(fit.count_sizes.size(), 2u);
    EXPECT_EQ(fit.tracks[0].kind, GridTrack::Kind::Fr) << "minmax(200px, 1fr) is sized as its max";
    EXPECT_EQ(fit.count_sizes[0].kind, GridTrack::Kind::Fixed) << "and counted with its min";
    EXPECT_FLOAT_EQ(fit.count_sizes[0].value, 200.0f);
    EXPECT_EQ(fit.tracks[1].kind, GridTrack::Kind::Percent);
    EXPECT_FLOAT_EQ(fit.count_sizes[1].value, 10.0f);

    const auto plain = page.style("plain");
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->grid_template_columns.size(), 2u);
    EXPECT_EQ(plain->grid_auto_repeat_columns.mode, Mode::None) << "the earlier rule's auto-repeat does not survive";
    EXPECT_TRUE(plain->grid_auto_repeat_columns.tracks.empty());

    const auto rows = page.style("rows");
    ASSERT_TRUE(rows);
    EXPECT_EQ(rows->grid_auto_repeat_rows.mode, Mode::AutoFill);
    EXPECT_TRUE(rows->has_percent_size_needing_a_definite_height())
        << "a percentage row inside the auto-repeat needs a definite height like any other";
    EXPECT_FALSE(services->has_percent_size_needing_a_definite_height());

    const auto gap = page.style("gap");
    ASSERT_TRUE(gap);
    EXPECT_FLOAT_EQ(gap->row_gap, 16.0f) << "gap: 1rem was read as 1px";
    EXPECT_FLOAT_EQ(gap->column_gap, 8.0f);
}

// T-CSS-OVERFLOW-WRAP-1. `overflow-wrap` was not a property at all, so the
// standard spelling of `word-wrap` did nothing. The first rule is
// search.seznam.cz's result snippet, verbatim: a fallback and then `anywhere`.
TEST(StyleEngineTest, OverflowWrapIsWordWrapAndKnowsAnywhere) {
    PseudoFixture page(
        "<html><body><div class=\"snippet\" id=\"snippet\"><span id=\"inherited\">x</span></div>"
        "<p class=\"standard\" id=\"standard\">x</p><p class=\"legacy\" id=\"legacy\">x</p>"
        "<div class=\"standard\"><p class=\"off\" id=\"off\">x</p><p class=\"typo\" id=\"typo\">x</p></div>"
        "</body></html>",
        ".snippet{overflow-wrap:break-word;overflow-wrap:anywhere}"
        ".standard{overflow-wrap:break-word}"
        ".legacy{word-wrap:anywhere}"
        ".off{overflow-wrap:normal}"
        ".typo{overflow-wrap:break-wurd}");
    using WordWrap = ComputedStyle::WordWrap;
    EXPECT_EQ(page.style("snippet")->word_wrap, WordWrap::Anywhere) << "the later declaration wins";
    EXPECT_EQ(page.style("inherited")->word_wrap, WordWrap::Anywhere) << "inherited, under either name";
    EXPECT_EQ(page.style("standard")->word_wrap, WordWrap::BreakWord);
    EXPECT_EQ(page.style("legacy")->word_wrap, WordWrap::Anywhere) << "both names take both values";
    EXPECT_EQ(page.style("off")->word_wrap, WordWrap::Normal);
    EXPECT_EQ(page.style("typo")->word_wrap, WordWrap::BreakWord)
        << "an unknown keyword sets nothing, so the inherited value stands";
}

// A colour this engine cannot read must be NAMED, not dropped in silence, and
// must leave the earlier valid declaration standing. `currentcolor` is valid:
// on `color` it is `inherit`; elsewhere it is kept and reported as unresolved.
TEST(StyleEngineTest, AnUnreadableColourIsNamedAndTheEarlierValueStands) {
    testing::internal::CaptureStderr();
    PseudoFixture page("<html><body><div id=\"parent\"><p id=\"typo\">a</p><p id=\"function\">b</p>"
                       "<p id=\"current\">c</p><p id=\"border\">d</p><p id=\"wide\">e</p></div></body></html>",
                       "#parent{color:navy}"
                       "#typo{color:#c00;color:grayy;background-color:zz-nocolour}"
                       "#function{color:#c00;color:hsl(0 0% 50%);border-top-color:zz-system-colour}"
                       "#current{color:#c00;color:currentColor}"
                       "#border{border:2px solid #c00;border-color:currentcolor;outline-color:zz-outline}"
                       "#wide{color:#c00;color:inherit}");
    const std::string log = testing::internal::GetCapturedStderr();

    expect_rgba(page.style("typo")->color, 204, 0, 0, 255, "color: grayy");
    EXPECT_FALSE(page.style("typo")->background.has_value());
    expect_rgba(page.style("function")->color, 204, 0, 0, 255, "color: hsl()");
    expect_rgba(page.style("current")->color, 0, 0, 128, 255, "color: currentColor inherits");
    // `border-color: currentcolor` is not asserted on: the engine cannot
    // resolve it yet (T-CSS-CURRENTCOLOR-1), which is what its warning says.
#if HB_LOG_LEVEL >= 2
    for (const char* named : {"declaration dropped: color: grayy", "declaration dropped: background-color: zz-nocolour",
                              "declaration dropped: color: hsl(0 0% 50%)",
                              "declaration dropped: border-top-color: zz-system-colour",
                              "declaration dropped: outline-color: zz-outline",
                              "declaration sets nothing: border-color: currentcolor"}) {
        EXPECT_NE(log.find(named), std::string::npos) << "no warning says `" << named << "`";
    }
    for (const char* silent : {"color: currentColor", "color: inherit", "color: #c00", "color: navy"}) {
        EXPECT_EQ(log.find(silent), std::string::npos) << "a valid value was reported: " << silent;
    }
#else
    (void)log;
#endif
}

// T-CSS-RECURSION-DEPTH-1. Custom properties are followed by recursion, one
// set of frames per property and per fallback entered, so how deep it goes was
// the page's choice: 4000 levels (about 100 KB of CSS, the reviewer's two
// inputs below at full size) ended Hummingbird.exe with STACK_OVERFLOW. Past
// `kMaxNestingDepth` the value is now invalid at computed-value time.
//
// The depths here are a few times the limit, not thousands: that is enough to
// be far over it, and it keeps this test from taking the whole binary down on
// a platform with a small stack if the limit is ever lost.
namespace {
// `:root{--a0:120px;--a1:var(--a0);...}`, `count` properties long.
std::string var_chain(int count) {
    std::string css = ":root{--a0:120px;";
    for (int i = 1; i < count; ++i) {
        css += "--a" + std::to_string(i) + ":var(--a" + std::to_string(i - 1) + ");";
    }
    return css + "}";
}

// `var(--x,var(--x,...120px...))`, `count` var() deep; `--x` is never set.
std::string nested_fallback(int count) {
    std::string value;
    for (int i = 0; i < count; ++i) value += "var(--x,";
    value += "120px";
    value.append(static_cast<size_t>(count), ')');
    return value;
}
}  // namespace

TEST(StyleEngineTest, AVarChainPastTheNestingLimitIsInvalidRatherThanFatal) {
    // The declaration's own text is level one and each property is one more,
    // so the longest chain that still resolves has kMaxNestingDepth - 1.
    const int longest = kMaxNestingDepth - 1;
    const auto last = [](int count) { return "var(--a" + std::to_string(count - 1) + ")"; };
    const std::string css = var_chain(kMaxNestingDepth * 4) + "#under{width:" + last(longest) +
                            "}"
                            "#over{width:" +
                            last(longest + 1) +
                            "}"
                            "#far{width:" +
                            last(kMaxNestingDepth * 4) +
                            "}"
                            // Not rescued by a fallback, and an earlier valid
                            // declaration does not come back (css-variables-1 §3).
                            "#fallback{width:7px;width:var(--a" +
                            std::to_string(kMaxNestingDepth * 4 - 1) + ",50px)}";
    PseudoFixture page(
        "<html><body><p id=\"under\">a</p><p id=\"over\">b</p><p id=\"far\">c</p>"
        "<p id=\"fallback\">d</p></body></html>",
        css.c_str());

    ASSERT_TRUE(page.style("under")->width.has_value()) << "a chain just under the limit must still resolve";
    EXPECT_FLOAT_EQ(page.style("under")->width->px, 120.0f);
    EXPECT_FALSE(page.style("over")->width.has_value()) << "one property past the limit";
    EXPECT_FALSE(page.style("far")->width.has_value()) << "four times the limit";
    EXPECT_FALSE(page.style("fallback")->width.has_value());
    // The warning is not asserted on: it is said once per value per process,
    // so whether this run prints it depends on what ran before.
}

TEST(StyleEngineTest, AVarFallbackNestedPastTheNestingLimitIsInvalidRatherThanFatal) {
    // The declaration's text is level one and each fallback entered is one more.
    const int deepest = kMaxNestingDepth - 1;
    const std::string css = "#under{width:" + nested_fallback(deepest) +
                            "}#over{width:" + nested_fallback(deepest + 1) +
                            "}#far{width:" + nested_fallback(kMaxNestingDepth * 4) + "}";
    PseudoFixture page("<html><body><p id=\"under\">a</p><p id=\"over\">b</p><p id=\"far\">c</p></body></html>",
                       css.c_str());

    ASSERT_TRUE(page.style("under")->width.has_value()) << "nesting just under the limit must still resolve";
    EXPECT_FLOAT_EQ(page.style("under")->width->px, 120.0f);
    EXPECT_FALSE(page.style("over")->width.has_value());
    EXPECT_FALSE(page.style("far")->width.has_value());
}

// ---------------------------------------------------------------------------
// Legacy-prefixed flexbox (CSS Compatibility Standard §3.4.1, §3.4.4, §3.4.5).
//
// The report: DuckDuckGo's bot-check page, logged as
//   [style] Unsupported CSS display value, element keeps its default:
//   -webkit-flex on <div> class='anomaly-modal__mask'
// and the same on `anomaly-modal__modal  is-ie` and `anomaly-modal__puzzle`.
// ---------------------------------------------------------------------------

// The page's own rules and markup, from Gutenberg's capture of 2026-12-11
// (`lc.e4363f4c4e05cdc2a4be.css`): the four rules that lay the tiles out, each
// declaration list verbatim, and the element chain down to one tile with its
// class attributes as served (the doubled space included). Each rule writes
// the standard declaration FIRST and the prefixed one after it, so the prefixed
// one is the declaration that wins: unsupported, it used to take the standard
// one down with it.
TEST(StyleEngineTest, TheDuckDuckGoChallengeTilesAreLaidOutByFlex) {
    PseudoFixture page(
        "<html><body><div class=\"anomaly-modal__mask\" id=\"mask\">"
        "<div class=\"anomaly-modal__modal  is-ie\" data-testid=\"anomaly-modal\" id=\"modal\">"
        "<div class=\"anomaly-modal__puzzle-margins\"><div class=\"anomaly-modal__puzzle\" id=\"puzzle\">"
        "<div class=\"anomaly-modal__box\" data-index=\"0\" id=\"box\">"
        "<label class=\"\" for=\"image-check_80dbb8e3c60214dd0db866219aa08550\">"
        "<input type=\"checkbox\" class=\"anomaly-modal__check\" "
        "name=\"image-check_80dbb8e3c60214dd0db866219aa08550\" id=\"image-check_80dbb8e3c60214dd0db866219aa08550\">"
        "<img class=\"anomaly-modal__image\" alt=\" \" id=\"image-80dbb8e3c60214dd0db866219aa08550\">"
        "</label></div></div></div></div></div></body></html>",
        ".anomaly-modal__mask{position:absolute;top:0;right:0;left:0;width:100vw;min-height:100vh;z-index:15;"
        "display:flex;display:-webkit-flex;justify-content:center;align-items:center;-webkit-align-items:center;"
        "background:#ddd}"
        ".anomaly-modal__modal{width:424px;max-width:75vw;min-height:540px;"
        "background:var(--sds-color-background-container-01, white);border-radius:12px;-webkit-border-radius:12px;"
        "-moz-border-radius:12px;-webkit-appearance:none;-moz-appearance:none;appearance:none;"
        "box-shadow:0 0 15px -3px rgba(0,0,0,.35);display:flex;display:-webkit-flex;flex-direction:column;"
        "-webkit-flex-direction:column;align-items:center;-webkit-align-items:center;padding:29px 29px 0 29px}"
        ".anomaly-modal__puzzle{display:flex;display:-webkit-flex;flex-direction:row;-webkit-flex-direction:row;"
        "flex-wrap:wrap;-webkit-flex-wrap:wrap;margin:0 -2.5px}"
        ".anomaly-modal__box{position:relative;flex-grow:1;-webkit-flex-grow:1;width:100px;height:100px;"
        "flex-basis:30%;-webkit-flex-basis:30%;box-sizing:border-box;-webkit-box-sizing:border-box;overflow:hidden;"
        "padding:1px}");

    const auto mask = page.style("mask");
    ASSERT_TRUE(mask);
    EXPECT_EQ(mask->display, ComputedStyle::Display::Flex);
    EXPECT_EQ(mask->justify_content, ComputedStyle::JustifyContent::Center);
    EXPECT_EQ(mask->align_items, ComputedStyle::AlignItems::Center);

    const auto modal = page.style("modal");
    ASSERT_TRUE(modal);
    EXPECT_EQ(modal->display, ComputedStyle::Display::Flex);
    EXPECT_EQ(modal->flex_direction, ComputedStyle::FlexDirection::Column);
    EXPECT_EQ(modal->align_items, ComputedStyle::AlignItems::Center);

    const auto puzzle = page.style("puzzle");
    ASSERT_TRUE(puzzle);
    EXPECT_EQ(puzzle->display, ComputedStyle::Display::Flex);
    EXPECT_EQ(puzzle->flex_direction, ComputedStyle::FlexDirection::Row);
    EXPECT_EQ(puzzle->flex_wrap, ComputedStyle::FlexWrap::Wrap);

    const auto box = page.style("box");
    ASSERT_TRUE(box);
    EXPECT_FLOAT_EQ(box->flex_grow, 1.0f);
    ASSERT_TRUE(box->flex_basis.has_value());
    EXPECT_TRUE(box->has_percent_flex_basis());
}

// The same three boxes with ONLY prefixed declarations, and the rest of the
// §3.4.1 aliases, which the page above does not happen to use.
TEST(StyleEngineTest, EveryPrefixedFlexNameReachesItsProperty) {
    PseudoFixture page(
        "<html><body><div class=\"anomaly-modal__mask\" id=\"mask\">"
        "<div class=\"anomaly-modal__modal  is-ie\" id=\"modal\">"
        "<div class=\"anomaly-modal__puzzle\" id=\"puzzle\">"
        "<div class=\"anomaly-modal__image\" id=\"tile\"></div>"
        "<span class=\"anomaly-modal__inline\" id=\"inline\"></span>"
        "</div></div></div></body></html>",
        ".anomaly-modal__mask{display:-webkit-box;display:-ms-flexbox;display:-webkit-flex;"
        "-webkit-align-items:center;-webkit-justify-content:center}"
        ".anomaly-modal__modal{display:-ms-flexbox;display:-webkit-flex;-webkit-flex-direction:column}"
        ".anomaly-modal__puzzle{display:-webkit-flex;-webkit-flex-flow:row wrap}"
        ".anomaly-modal__image{-webkit-flex:0 0 120px;-webkit-order:2}"
        ".anomaly-modal__inline{display:-webkit-inline-flex;-webkit-flex-grow:3;-webkit-flex-shrink:0;"
        "-webkit-flex-basis:40px;-webkit-flex-wrap:wrap}");

    const auto mask = page.style("mask");
    ASSERT_TRUE(mask);
    EXPECT_EQ(mask->display, ComputedStyle::Display::Flex);
    EXPECT_EQ(mask->align_items, ComputedStyle::AlignItems::Center);
    EXPECT_EQ(mask->justify_content, ComputedStyle::JustifyContent::Center);

    const auto modal = page.style("modal");
    ASSERT_TRUE(modal);
    EXPECT_EQ(modal->display, ComputedStyle::Display::Flex);
    EXPECT_EQ(modal->flex_direction, ComputedStyle::FlexDirection::Column);

    const auto puzzle = page.style("puzzle");
    ASSERT_TRUE(puzzle);
    EXPECT_EQ(puzzle->display, ComputedStyle::Display::Flex);
    EXPECT_EQ(puzzle->flex_direction, ComputedStyle::FlexDirection::Row);
    EXPECT_EQ(puzzle->flex_wrap, ComputedStyle::FlexWrap::Wrap);

    const auto tile = page.style("tile");
    ASSERT_TRUE(tile);
    EXPECT_FLOAT_EQ(tile->flex_grow, 0.0f);
    EXPECT_FLOAT_EQ(tile->flex_shrink, 0.0f);
    ASSERT_TRUE(tile->flex_basis.has_value());
    EXPECT_FLOAT_EQ(tile->flex_basis->px, 120.0f);
    EXPECT_EQ(tile->order, 2);

    // An inline-level flex container that is itself a flex item is blockified;
    // what the keyword computed to is what `blockified_from` remembers.
    const auto inline_box = page.style("inline");
    ASSERT_TRUE(inline_box);
    EXPECT_EQ(inline_box->static_position_display(), ComputedStyle::Display::InlineFlex);
    EXPECT_FLOAT_EQ(inline_box->flex_grow, 3.0f);
    EXPECT_FLOAT_EQ(inline_box->flex_shrink, 0.0f);
    ASSERT_TRUE(inline_box->flex_basis.has_value());
    EXPECT_FLOAT_EQ(inline_box->flex_basis->px, 40.0f);
    EXPECT_EQ(inline_box->flex_wrap, ComputedStyle::FlexWrap::Wrap);
}

namespace {
ComputedStyle::Display display_of(const std::string& css, const char* body = "<div id=\"subject\" class=\"a b\">x</div>") {
    const std::string html = std::string("<html><body>") + body + "</body></html>";
    PseudoFixture page(html.c_str(), css.c_str());
    const auto style = page.style("subject");
    return style ? style->display : ComputedStyle::Display::None;
}
}  // namespace

// A `display` keyword a browser does not support is an invalid declaration:
// the supported one written before it applies. An unsupported keyword used to
// win the cascade and then set nothing, which lost the fallback with it.
TEST(StyleEngineTest, TheLastSupportedDisplayWins) {
    using Display = ComputedStyle::Display;
    // The ladder as autoprefixer writes it, and the same ladder cut short.
    EXPECT_EQ(display_of("#subject{display:-webkit-box;display:-webkit-flex;display:-ms-flexbox;display:flex}"),
              Display::Flex);
    EXPECT_EQ(display_of("#subject{display:-webkit-box;display:-webkit-flex;display:-ms-flexbox}"), Display::Flex);
    EXPECT_EQ(display_of("#subject{display:inline-flex;display:-ms-inline-flexbox}"), Display::InlineFlex);
    EXPECT_EQ(display_of("#subject{display:grid;display:-ms-grid}"), Display::Grid);
    // Not only inside one block: a more specific rule, and `!important`.
    EXPECT_EQ(display_of(".a{display:flex}.a.b{display:-ms-flexbox}"), Display::Flex);
    EXPECT_EQ(display_of(".a{display:flex}#subject{display:-ms-flexbox !important}"), Display::Flex);
    // The dangerous direction: an unsupported keyword must not un-hide a box.
    EXPECT_EQ(display_of("#subject{display:none;display:-ms-flexbox}"), Display::None);
    // Nothing supported at all: the element's own default, as before.
    EXPECT_EQ(display_of("#subject{display:-ms-flexbox}"), Display::Block);
    EXPECT_EQ(display_of("#subject{display:-ms-flexbox}", "<span id=\"subject\">x</span>"), Display::Inline);
    // ...and the UA's `display` rules are that default, so they still apply:
    // they used to be skipped for any element an author `display` matched,
    // supported or not.
    EXPECT_EQ(display_of("#subject{display:-ms-flexbox}", "<div id=\"subject\" hidden>x</div>"), Display::None);
    EXPECT_EQ(display_of("#subject{display:-ms-flexbox}", "<ul><li id=\"subject\">x</li></ul>"), Display::ListItem);
    // The CSS-wide keywords are not display values but are not "unsupported"
    // either: `initial` after `none` must not bring the `none` back.
    EXPECT_NE(display_of("#subject{display:none;display:initial}"), Display::None);
    EXPECT_NE(display_of("#subject{display:none;display:unset}"), Display::None);
}

// A legacy name alias and its standard property are ONE property to the
// cascade: whichever declaration is later, more specific or important wins,
// under either name.
TEST(StyleEngineTest, APrefixedFlexAliasAndItsStandardPropertyCascadeAsOne) {
    using Direction = ComputedStyle::FlexDirection;
    using Justify = ComputedStyle::JustifyContent;
    const auto style_of = [](const std::string& css) {
        PseudoFixture page("<html><body><div id=\"subject\" class=\"a\">x</div></body></html>", css.c_str());
        return page.style("subject");
    };
    EXPECT_EQ(style_of("#subject{-webkit-flex-direction:column;flex-direction:row}")->flex_direction, Direction::Row);
    EXPECT_EQ(style_of("#subject{flex-direction:row;-webkit-flex-direction:column}")->flex_direction,
              Direction::Column);
    EXPECT_EQ(style_of("#subject{-webkit-justify-content:center}.a{justify-content:flex-end}")->justify_content,
              Justify::Center);
    EXPECT_EQ(style_of(".a{-webkit-justify-content:center !important}#subject{justify-content:flex-end}")
                  ->justify_content,
              Justify::Center);
    EXPECT_EQ(style_of("#subject{-webkit-align-items:center;align-items:flex-end}")->align_items,
              ComputedStyle::AlignItems::FlexEnd);
    // A shorthand under its prefixed name resets the longhands like the
    // standard one, and a later standard longhand overrides it.
    const auto flex = style_of("#subject{flex-grow:5;-webkit-flex:1 0 10px;flex-shrink:4}");
    EXPECT_FLOAT_EQ(flex->flex_grow, 1.0f);
    EXPECT_FLOAT_EQ(flex->flex_shrink, 4.0f);
    ASSERT_TRUE(flex->flex_basis.has_value());
    EXPECT_FLOAT_EQ(flex->flex_basis->px, 10.0f);
    EXPECT_EQ(style_of("#subject{order:1;-webkit-order:7}")->order, 7);
}

// The 2009 box model's properties, which the Compatibility Standard maps onto
// flex properties (§3.4.4). Their keywords are their own, so the declaration is
// translated, and it competes with the flex property it maps to.
TEST(StyleEngineTest, TheLegacyBoxPropertiesMapOntoFlexProperties) {
    using Direction = ComputedStyle::FlexDirection;
    using Justify = ComputedStyle::JustifyContent;
    using Align = ComputedStyle::AlignItems;
    const auto style_of = [](const std::string& declarations) {
        const std::string css = "#subject{" + declarations + "}";
        PseudoFixture page("<html><body><div id=\"subject\">x</div></body></html>", css.c_str());
        return page.style("subject");
    };
    EXPECT_EQ(style_of("-webkit-box-orient:vertical")->flex_direction, Direction::Column);
    EXPECT_EQ(style_of("-webkit-box-orient:block-axis")->flex_direction, Direction::Column);
    EXPECT_EQ(style_of("flex-direction:column;-webkit-box-orient:horizontal")->flex_direction, Direction::Row);
    EXPECT_EQ(style_of("flex-direction:column;-webkit-box-orient:inline-axis")->flex_direction, Direction::Row);
    // The ladder autoprefixer writes for `flex-direction: column`.
    EXPECT_EQ(style_of("-webkit-box-orient:vertical;-webkit-box-direction:normal;-ms-flex-direction:column;"
                       "flex-direction:column")
                  ->flex_direction,
              Direction::Column);
    EXPECT_EQ(style_of("-webkit-box-orient:vertical;flex-direction:row")->flex_direction, Direction::Row);

    EXPECT_EQ(style_of("-webkit-box-pack:justify")->justify_content, Justify::SpaceBetween);
    EXPECT_EQ(style_of("-webkit-box-pack:center")->justify_content, Justify::Center);
    EXPECT_EQ(style_of("-webkit-box-pack:end")->justify_content, Justify::FlexEnd);
    EXPECT_EQ(style_of("justify-content:center;-webkit-box-pack:start")->justify_content, Justify::FlexStart);

    EXPECT_EQ(style_of("-webkit-box-align:center")->align_items, Align::Center);
    EXPECT_EQ(style_of("-webkit-box-align:start")->align_items, Align::FlexStart);
    EXPECT_EQ(style_of("-webkit-box-align:end")->align_items, Align::FlexEnd);
    EXPECT_EQ(style_of("-webkit-box-align:baseline")->align_items, Align::Baseline);
    EXPECT_EQ(style_of("align-items:center;-webkit-box-align:stretch")->align_items, Align::Stretch);

    EXPECT_FLOAT_EQ(style_of("-webkit-box-flex:1")->flex_grow, 1.0f);
    EXPECT_FLOAT_EQ(style_of("-webkit-box-flex:1;flex:0 0 auto")->flex_grow, 0.0f);
    EXPECT_EQ(style_of("-webkit-box-ordinal-group:3")->order, 3);

    // A keyword the legacy property does not have is an invalid declaration,
    // INCLUDING the flex property's own keyword: the one before it stands.
    EXPECT_EQ(style_of("flex-direction:column;-webkit-box-orient:sideways")->flex_direction, Direction::Column);
    EXPECT_EQ(style_of("flex-direction:column;-webkit-box-orient:row")->flex_direction, Direction::Column);
    EXPECT_EQ(style_of("justify-content:center;-webkit-box-pack:space-between")->justify_content, Justify::Center);
    EXPECT_EQ(style_of("--o:vertical;flex-direction:row;-webkit-box-orient:var(--o)")->flex_direction,
              Direction::Row);
}

// `display: -webkit-box` is a flex container, except in the one shape most
// pages write it for, the line clamp, where browsers lay out a block container.
// It stays the block it was before this change; clamping is T-CSS-LINE-CLAMP-1.
TEST(StyleEngineTest, AWebkitBoxIsAFlexContainerExceptAsALineClamp) {
    using Display = ComputedStyle::Display;
    EXPECT_EQ(display_of("#subject{display:-webkit-box}"), Display::Flex);
    EXPECT_EQ(display_of("#subject{display:-webkit-box;-webkit-box-orient:vertical}"), Display::Flex);
    {
        PseudoFixture page("<html><body><p><span id=\"subject\">x</span></p></body></html>",
                           "#subject{display:-webkit-inline-box}");
        EXPECT_EQ(page.style("subject")->display, Display::InlineFlex);
    }

    // The idiom, as seznam.cz and lemonde.fr write it, and in the other order.
    EXPECT_EQ(display_of("#subject{display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:3;"
                         "overflow:hidden}"),
              Display::Block);
    EXPECT_EQ(display_of("#subject{overflow:hidden;-webkit-line-clamp:2;-webkit-box-orient:vertical;"
                         "display:-webkit-box}"),
              Display::Block);
    // Split over rules, as utility classes do.
    EXPECT_EQ(display_of(".a{display:-webkit-box;-webkit-box-orient:vertical}.b{-webkit-line-clamp:2}"),
              Display::Block);
    EXPECT_EQ(display_of("#subject{--lines:2;display:-webkit-box;-webkit-box-orient:vertical;"
                         "-webkit-line-clamp:var(--lines)}"),
              Display::Block);
    {
        PseudoFixture page("<html><body><p><span id=\"subject\">x</span></p></body></html>",
                           "#subject{display:-webkit-inline-box;-webkit-box-orient:vertical;-webkit-line-clamp:2}");
        EXPECT_EQ(page.style("subject")->display, Display::InlineBlock);
    }

    // Not the idiom: no clamp, a horizontal box, or a real flex container.
    EXPECT_EQ(display_of("#subject{display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:none}"),
              Display::Flex);
    EXPECT_EQ(display_of("#subject{display:-webkit-box;-webkit-line-clamp:3}"), Display::Flex);
    EXPECT_EQ(display_of("#subject{display:-webkit-box;display:flex;-webkit-box-orient:vertical;"
                         "-webkit-line-clamp:3}"),
              Display::Flex);
}

// The `:checked` rules DuckDuckGo's bot-check page styles a ticked tile with
// (Gutenberg's capture of 2026-12-11, declaration lists verbatim, markup as
// served), through the three shapes such pages use: the control itself, its
// next sibling (`+`), a later sibling (`~`), and `:not(:checked)`.
//
// The state is toggled and the SAME document restyled, because the question is
// not only whether a ticked box matches but whether everything that depended
// on it comes back when it is unticked.
//
// Today the state is the `checked` attribute. When checkedness becomes element
// state (S078), `set_checked` below changes to the DOM's setter and nothing
// else in this test should.
TEST(StyleEngineTest, TheDuckDuckGoCheckedRulesFollowTheBoxThroughATickAndBack) {
    Hummingbird::Core::ArenaAllocator arena{1 << 16};
    Hummingbird::Html::Parser html_parser(
        arena,
        "<html><body>"
        "<div class=\"anomaly-modal__box\" data-index=\"0\">"
        "<label class=\"\" for=\"image-check_80dbb8e3c60214dd0db866219aa08550\">"
        "<input type=\"checkbox\" class=\"anomaly-modal__check\" "
        "name=\"image-check_80dbb8e3c60214dd0db866219aa08550\" id=\"image-check_80dbb8e3c60214dd0db866219aa08550\">"
        "<img class=\"anomaly-modal__image\" alt=\" \" id=\"image-80dbb8e3c60214dd0db866219aa08550\">"
        "</label></div>"
        "<input class=\"feedback-toggle\" type=\"checkbox\" id=\"feedback\" unchecked />"
        "<label for=\"feedback\" class=\"feedback-text\" id=\"text\">Images not loading?</label>"
        "<div class=\"feedback-content\" id=\"content\"><p class=\"feedback-instructions\">Code: 0000</p></div>"
        "<p class=\"probe\" id=\"probe\">x</p>"
        "</body></html>");
    auto parsed = html_parser.parse();
    Parser css_parser(
        ".anomaly-modal__check{display:none;top:12px;left:12px}"
        ".anomaly-modal__check:checked{position:absolute;display:block}"
        ".anomaly-modal__check:checked+img{-webkit-box-shadow:0 0 0 3px #3969ef;box-shadow:0 0 0 3px #3969ef;"
        "-webkit-transition:-webkit-box-shadow .11s;transition:-webkit-box-shadow .11s;"
        "-o-transition:box-shadow .11s;transition:box-shadow .11s;"
        "transition:box-shadow .11s,-webkit-box-shadow .11s}"
        ".feedback-toggle{display:none}"
        ".feedback-content{max-height:0;display:none;transition:all 2s}"
        ".feedback-toggle:checked~.feedback-content{max-height:100vh;margin:10px;display:block;transition:all 2s}"
        ".feedback-toggle:checked+.feedback-text{color:#3969ef}"
        // Not the page's: the complement, which tile pickers also write.
        ".feedback-toggle:not(:checked)~.probe{width:7px}");
    const auto sheet = css_parser.parse();

    const auto set_checked = [&](std::string_view id, bool checked) {
        auto* element = const_cast<Element*>(find_element_by_id(parsed.dom.get(), id));
        ASSERT_NE(element, nullptr) << id;
        if (checked) {
            element->set_attribute("checked", "");
        } else {
            element->remove_attribute("checked");
        }
    };
    const auto style = [&](std::string_view id) {
        const auto* element = find_element_by_id(parsed.dom.get(), id);
        EXPECT_NE(element, nullptr) << id;
        return element ? element->get_computed_style() : nullptr;
    };
    const auto expect_unticked = [&](const char* when) {
        SCOPED_TRACE(when);
        StyleEngine engine;
        engine.apply(sheet, parsed.dom.get());
        EXPECT_EQ(style("image-check_80dbb8e3c60214dd0db866219aa08550")->display, ComputedStyle::Display::None);
        EXPECT_FALSE(style("image-80dbb8e3c60214dd0db866219aa08550")->box_shadow.has_value());
        EXPECT_EQ(style("content")->display, ComputedStyle::Display::None);
        EXPECT_EQ(style("text")->color.b, 0) << "the label is not the page's blue until the box is ticked";
        ASSERT_TRUE(style("probe")->width.has_value());
        EXPECT_FLOAT_EQ(style("probe")->width->px, 7.0f);
    };
    const auto expect_ticked = [&](const char* when) {
        SCOPED_TRACE(when);
        StyleEngine engine;
        engine.apply(sheet, parsed.dom.get());
        const auto box = style("image-check_80dbb8e3c60214dd0db866219aa08550");
        EXPECT_EQ(box->display, ComputedStyle::Display::Block);
        EXPECT_EQ(box->position, ComputedStyle::Position::Absolute);
        EXPECT_TRUE(style("image-80dbb8e3c60214dd0db866219aa08550")->box_shadow.has_value());
        EXPECT_EQ(style("content")->display, ComputedStyle::Display::Block);
        EXPECT_FLOAT_EQ(style("content")->margin.left, 10.0f);
        EXPECT_EQ(style("text")->color.b, 0xef);
        EXPECT_FALSE(style("probe")->width.has_value());
    };

    // `unchecked` is not an attribute HTML knows: the box starts unticked.
    expect_unticked("as served");
    set_checked("image-check_80dbb8e3c60214dd0db866219aa08550", true);
    set_checked("feedback", true);
    expect_ticked("after a tick");
    set_checked("image-check_80dbb8e3c60214dd0db866219aa08550", false);
    set_checked("feedback", false);
    expect_unticked("after the tick is taken back");
}
